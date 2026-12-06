// Profundidade da cena 3D para passes de tela. Contrato com postfx_depth.hpp
// (depth_constants) — manter os dois em sincronia. Slots fixos: t4 profundidade
// LINEAR (distancia ao longo do forward, unidades do jogo), t5 copia pre-HUD,
// s1 point clamp, b1 DepthCB. O pass que inclui isto usa t0..t3, s0 e b0.
//
// Convencoes: mundo Z-up (Source). "rel" = posicao relativa ao olho (p - eye):
// mais precisa que a posicao absoluta para diferencas entre pixels.
#ifndef POSTFX_DEPTH_HLSLI
#define POSTFX_DEPTH_HLSLI

cbuffer DepthCB : register(b1)
{
    float4 depth_eye;      // xyz olho no mundo, w = L (clip w por unidade de distancia)
    float4 depth_ray_x;    // deslocamento no mundo por unidade de ndc x (clip w = 1)
    float4 depth_ray_y;    // idem ndc y (y pra cima)
    float4 depth_ray_c;    // raio no centro da tela (clip w = 1)
    float4 depth_row0;     // clip x = dot(row0.xyz, rel)
    float4 depth_row1;     // clip y
    float4 depth_row3;     // clip w
    float4 depth_right;    // base ortonormal da camera (mundo)
    float4 depth_up;
    float4 depth_forward;
    float4 depth_state;    // x has_depth, y reversed_z, z sky_z, w has_hud_reference
    float4 depth_screen;   // xy 1/tamanho, zw tamanho
    float4 depth_linear;   // x A, y B (d = A + B/w), z near, w far (0 = infinito)
    float4 depth_misc;     // x tempo (s), y corte do viewmodel (unidades), z visibilidade dos efeitos (0 = UI grande aberta)
};

Texture2D<float> g_depth_tex : register(t4);
Texture2D g_depth_hud_ref : register(t5);
SamplerState g_depth_point : register(s1);

bool depth_available() { return depth_state.x > 0.5; }

// Distancia linear ao longo do forward (unidades). Ceu = valor enorme.
float linear_depth(float2 uv) { return g_depth_tex.SampleLevel(g_depth_point, uv, 0); }
bool is_sky_depth(float z) { return z >= depth_state.z; }
bool is_sky(float2 uv) { return is_sky_depth(linear_depth(uv)); }
// 0 dentro do viewmodel (perto demais), 1 a partir de 1.4x o corte.
float viewmodel_fade(float z) { return smoothstep(depth_misc.y, depth_misc.y * 1.4, z); }

float2 uv_to_ndc(float2 uv) { return float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0); }
float2 ndc_to_uv(float2 ndc) { return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5); }

// Deslocamento no mundo por unidade de clip w ao longo do pixel.
float3 view_ray(float2 uv)
{
    float2 n = uv_to_ndc(uv);
    return depth_ray_c.xyz + depth_ray_x.xyz * n.x + depth_ray_y.xyz * n.y;
}
float3 rel_pos_from_depth(float2 uv, float z) { return view_ray(uv) * (z * depth_eye.w); }
float3 rel_pos(float2 uv) { return rel_pos_from_depth(uv, linear_depth(uv)); }
float3 world_pos(float2 uv) { return depth_eye.xyz + rel_pos(uv); }
// Espaco da camera: x direita, y cima, z frente (unidades).
float3 to_view(float3 rel) { return float3(dot(rel, depth_right.xyz), dot(rel, depth_up.xyz), dot(rel, depth_forward.xyz)); }
float3 view_pos(float2 uv) { return to_view(rel_pos(uv)); }

// Projeta uma posicao relativa ao olho. z = distancia linear do ponto.
// Retorna false atras da camera.
bool project_rel(float3 rel, out float2 uv, out float z)
{
    float w = dot(depth_row3.xyz, rel);
    z = w / depth_eye.w;
    uv = ndc_to_uv(float2(dot(depth_row0.xyz, rel), dot(depth_row1.xyz, rel)) / max(w, 1e-6));
    return w > 1e-4;
}

// Erro de extrapolacao de um lado: num plano 1/z e' linear na tela, entao o
// vizinho 2 deve continuar a reta (centro, vizinho 1). Lado que quebra a reta
// = outra superficie (quina parede/chao, silhueta).
float side_error(float zc, float z1, float z2)
{
    return abs(2.0 / max(z1, 1e-3) - 1.0 / max(z2, 1e-3) - 1.0 / max(zc, 1e-3)) * zc;
}

// Normal do mundo reconstruida da profundidade: em cada eixo usa o lado cuja
// profundidade continua a do pixel (sem halo nas bordas nem mistura de duas
// superficies na quina). Sempre virada pra camera.
float3 world_normal_at(float2 uv, float zc)
{
    float2 t = depth_screen.xy;
    float3 pc = rel_pos_from_depth(uv, zc);
    float2 ox = float2(t.x, 0.0), oy = float2(0.0, t.y);
    float zl = linear_depth(uv - ox), zl2 = linear_depth(uv - 2.0 * ox);
    float zr = linear_depth(uv + ox), zr2 = linear_depth(uv + 2.0 * ox);
    float zu = linear_depth(uv - oy), zu2 = linear_depth(uv - 2.0 * oy);
    float zd = linear_depth(uv + oy), zd2 = linear_depth(uv + 2.0 * oy);
    // Na borda da tela o vizinho de fora e' o proprio pixel (clamp): usa o de dentro.
    bool use_r = uv.x - 1.5 * t.x < 0.0 || ( uv.x + 1.5 * t.x <= 1.0 && side_error(zc, zr, zr2) < side_error(zc, zl, zl2) );
    bool use_d = uv.y - 1.5 * t.y < 0.0 || ( uv.y + 1.5 * t.y <= 1.0 && side_error(zc, zd, zd2) < side_error(zc, zu, zu2) );
    float3 dx = use_r ? rel_pos_from_depth(uv + ox, zr) - pc : pc - rel_pos_from_depth(uv - ox, zl);
    float3 dy = use_d ? rel_pos_from_depth(uv + oy, zd) - pc : pc - rel_pos_from_depth(uv - oy, zu);
    float3 n = cross(dx, dy);
    float len2 = dot(n, n);
    // Degenerado: normal nula (nenhum pass trata como chao).
    if (!(len2 > 1e-20)) return 0.0;
    n *= rsqrt(len2);
    return dot(n, pc) > 0.0 ? -n : n;
}
float3 world_normal(float2 uv) { return world_normal_at(uv, linear_depth(uv)); }
// 1 = pixel isolado em profundidade (lasca de 1 px: borda de MSAA, cabelo,
// grade). Os dois vizinhos de um eixo saltam > `rel` => normal nao confiavel.
float depth_sliver(float2 uv, float zc, float rel)
{
    float2 t = depth_screen.xy;
    float lim = zc * rel + 2.0;
    bool hx = abs(linear_depth(uv - float2(t.x, 0.0)) - zc) > lim && abs(linear_depth(uv + float2(t.x, 0.0)) - zc) > lim;
    bool hy = abs(linear_depth(uv - float2(0.0, t.y)) - zc) > lim && abs(linear_depth(uv + float2(0.0, t.y)) - zc) > lim;
    return (hx || hy) ? 1.0 : 0.0;
}
float3 view_normal(float2 uv) { return to_view(world_normal(uv)); }
// Quanto a superficie olha pra cima (+Z do mundo): 1 chao, 0 parede/teto.
float world_up_factor(float2 uv) { return saturate(world_normal(uv).z); }

// Visibilidade dos efeitos de profundidade: 0 com UI grande aberta (placar,
// console, pause, HUD cobrindo > 25% da tela), 1 jogando. Multiplicar o efeito.
float depth_effect_fade() { return saturate(depth_misc.z); }

bool hud_differs(float3 present_rgb, float3 ref_rgb)
{
    float3 d = abs(present_rgb - ref_rgb);
    return max(d.r, max(d.g, d.b)) > 1.5 / 255.0;
}

// 1 = pixel de HUD (difere da copia pre-HUD) ou UI grande aberta, 0 = mundo.
// DURO (0/1): pixel de UI nunca recebe efeito parcial. Sem copia: so o fade.
float hud_mask(float2 uv, float3 present_rgb)
{
    float ui = 1.0 - depth_effect_fade();
    if (depth_state.w < 0.5) return ui;
    return max(ui, hud_differs(present_rgb, g_depth_hud_ref.SampleLevel(g_depth_point, uv, 0).rgb) ? 1.0 : 0.0);
}

// Igual, mas dilatado ~2 px (borda antialiasada/sombra de texto da HUD).
// `present` = cor do Present antes de qualquer pass nosso.
float hud_mask_dilated(Texture2D present, float2 uv)
{
    float ui = 1.0 - depth_effect_fade();
    if (depth_state.w < 0.5) return ui;
    float2 t = depth_screen.xy * 2.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    [unroll] for (int x = -1; x <= 1; ++x)
    {
        float2 q = uv + float2(x, y) * t;
        if (hud_differs(present.SampleLevel(g_depth_point, q, 0).rgb, g_depth_hud_ref.SampleLevel(g_depth_point, q, 0).rgb))
            return 1.0;
    }
    return ui;
}

#endif
