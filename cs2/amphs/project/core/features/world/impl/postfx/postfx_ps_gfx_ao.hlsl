// Graphics enhancer — SSAO, MEIA resolucao (R16F, r = visibilidade 0..1).
// Orientado pela normal (reconstruida da profundidade), estilo HBAO-lite/
// Alchemy: 10 amostras num disco de tela (espiral de angulo aureo
// girada por pixel com ruido entrelacado; o blur bilateral seguinte apaga o
// padrao), oclusao pelo angulo do ponto real da cena acima do horizonte.
// Raio em unidades do mundo, crescendo com a distancia pra AO nao sumir
// longe. Ceu = 1 e nao oclui; viewmodel/perto da camera entram pelo peso
// suave ao_near_weight (postfx_gfx.hlsli), nunca por corte duro.
// Precisa de postfx_depth::bind( ) (t4/b1/s1).
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_gfx.hlsli"
cbuffer AoCB : register(b0) {
    float radius; float far_fade; float pad0; float pad1;
};
static const int k_samples = 10;

float ign(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

// Centro do texel full-res que o point sampler vai ler. O centro de um pixel
// de meia-res cai na QUINA de 4 texels: sem isso a posicao seria reconstruida
// com a profundidade do vizinho e o chao visto de raspao "sai do plano" (faixas
// horizontais de AO falsa).
float2 snap(float2 uv) { return (floor(uv * depth_screen.zw) + 0.5) * depth_screen.xy; }

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    uv = snap(uv);
    float z = linear_depth(uv);
    if (is_sky_depth(z)) return 1.0;
    // Pesos so suaves em profundidade (limiar duro = linha no chao).
    float fade = ao_near_weight(z) * (1.0 - smoothstep(far_fade * 0.6, far_fade, z));
    if (fade <= 0.0) return 1.0;

    float3 p = rel_pos_from_depth(uv, z);
    float3 n = world_normal_at(uv, z);
    float r = radius * lerp(1.0, 3.0, saturate(z / 3000.0));
    float noise = ign(pos.xy);
    float rot = noise * k_tau;

    // Elipse na tela = raio r no plano da camera nessa profundidade.
    float2 uv_r, uv_u; float zt;
    project_rel(p + depth_right.xyz * r, uv_r, zt);
    project_rel(p + depth_up.xyz * r, uv_u, zt);
    float2 ax = uv_r - uv, ay = uv_u - uv;

    // Disco em espaco de tela; o ponto real da cena em cada amostra (q) oclui
    // pelo angulo acima do horizonte da normal (dot(n, v)/|v|), com queda
    // pela distancia — num plano q fica no plano e da ~0 por construcao.
    float occ = 0.0;
    [unroll] for (int i = 0; i < k_samples; ++i) {
        float fi = (i + 0.5) / k_samples;
        float a = rot + i * 2.39996323;
        float l = lerp(0.1, 1.0, sqrt(frac(fi + noise * 0.37)));
        float2 suv = uv + (ax * cos(a) + ay * sin(a)) * l;
        if (any(suv < 0.0) || any(suv > 1.0)) continue;
        suv = snap(suv);
        float zd = linear_depth(suv);
        if (is_sky_depth(zd)) continue;                           // ceu nao oclui
        float3 v = rel_pos_from_depth(suv, zd) - p;
        float d2 = dot(v, v);
        float cos_h = dot(n, v) * rsqrt(max(d2, 1e-4));
        // Viewmodel/perto demais oclui com o mesmo peso suave (nunca "pula").
        occ += saturate(cos_h - 0.1) * saturate(1.0 - d2 / (4.0 * r * r)) * ao_near_weight(zd);
    }
    float ao = saturate(1.0 - occ * (1.6 / k_samples));
    return lerp(1.0, ao, fade);
}
