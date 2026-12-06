// Object snow: neve no TOPO de props (folha de palmeira, tampa de caixa,
// beiral, telhado). Roda NO MEIO DO FRAME do jogo (postfx_depth.cpp), no RT
// HDR da cena logo depois do opaco e antes dos translucidos (particulas,
// fumaca, molotov, efeitos) e muito antes do Panorama: tudo isso desenha por
// cima. Saida = (cor da neve, cobertura) com mistura alfa no RT da cena (MSAA:
// cada amostra mistura com a propria cor).
// Chao (z ate o pe do jogador + ~8 u) fica com o material de neve do mundo
// (surface_weather.cpp). Viewmodel ainda nao foi desenhado nesse ponto; corpo
// do jogador local sai pela mascara de capsulas.
//
// v2 (10-07): luz da neve sem herdar o albedo da textura de baixo (maximo
// local na mesma superficie + piso/teto pela exposicao media do frame),
// borda granulada em vez de alfa nebuloso, relevo fino, e "beirada": a capa
// de neve desce uns u pela face lateral logo abaixo de um topo nevado.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_surface.hlsli"
#include "postfx_snow_shared.hlsli"

Texture2D scene : register(t0);     // cor da cena (HDR) resolvida ate este ponto
Texture2D<float> prev_depth : register(t1);   // profundidade linear do pass anterior do frame (incremental)
SamplerState smp : register(s0);

cbuffer ObjSnowCB : register(b0)
{
    float amount, sparkle, noise_scale, ground_z;
    float4 snow_color;
    float time, hdr_gain, max_gain, outdoor_only;
    float incremental, lip, has_sky_map, has_exposure;   // incremental: so pixels cuja profundidade mudou; lip: espessura da beirada (u)
};

// Ceu acima do ponto: marcha pra cima (+Z) em espaco de tela. Ponto da marcha
// escondido logo atras de geometria (teto, beiral, toldo) = coberto.
bool sky_open(float3 rel)
{
    [unroll] for (int i = 1; i <= 6; ++i)
    {
        float3 q = rel + float3(0.0, 0.0, 8.0 * pow(1.8, (float)i));   // ~14 .. ~272 u
        float2 uv; float rz;
        if (!project_rel(q, uv, rz) || any(uv < 0.0) || any(uv > 1.0)) return true;  // saiu da tela: aberto
        float sz = linear_depth(uv);
        if (is_sky_depth(sz)) continue;
        float behind = rz - sz;
        if (behind > max(6.0, rz * 0.02) && behind < max(32.0, rz * 0.1)) return false;
    }
    return true;
}

// Exposicao do frame: media geometrica da luma numa grade 5x4 fixa (mesmos
// enderecos pra todos os pixels = cache), sem ceu. 0 = sem amostra valida.
float frame_exposure_now()
{
    float acc = 0.0, wsum = 0.0;
    [unroll] for (int y = 0; y < 4; ++y)
    [unroll] for (int x = 0; x < 5; ++x)
    {
        float2 q = float2((x + 0.5) / 5.0, (y + 0.5) / 4.0) * 0.8 + 0.1;
        if (is_sky_depth(linear_depth(q))) continue;
        acc += log(max(luma(scene.SampleLevel(smp, q, 0).rgb), 1e-4));
        wsum += 1.0;
    }
    return wsum > 0.0 ? exp(acc / wsum) : 0.0;
}

// Exposicao amortecida no tempo (RT 1x1) quando existe; senao a do frame.
float frame_exposure()
{
    float ex;
    [branch] if (has_exposure > 0.5) ex = smoothed_exposure();
    else ex = frame_exposure_now();
    return ex;
}

// Luz que chega no pixel sem o desenho da textura: maximo da luma em 8
// vizinhos (3 e 7 px) da MESMA superficie (profundidade continua). Madeira
// escura / rejunte nao deixam a neve suja.
float local_light(float2 uv, float z, float l)
{
    float2 t = depth_screen.xy;
    float lim = z * 0.03 + 2.0;
    float m = l;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float ang = i * 0.785398 + 0.39;
        float r = (i & 1) ? 7.0 : 3.0;
        float2 q = uv + float2(cos(ang), sin(ang)) * r * t;
        if (abs(linear_depth(q) - z) > lim) continue;
        m = max(m, luma(scene.SampleLevel(smp, q, 0).rgb));
    }
    return lerp(l, m, 0.8);
}

// Cobertura "crua" de uma superficie com normal n no ponto wp (sem ceu/fade).
float raw_cover(float3 wp, float3 n, float a, float scale, float z)
{
    float breakup = fbm3(wp.xy / (120.0 * scale)) * 0.7 + value_noise(wp.xy / (10.0 * scale)) * 0.3;
    float thresh = lerp(0.97, 0.55, a);
    float slope = smoothstep(thresh - 0.10, thresh + 0.06, n.z + (breakup - 0.5) * 0.25);
    float patches = smoothstep(0.30, 0.55, breakup + (a - 0.5) * 1.1);
    float c = slope * patches;
    // Borda granulada (po de neve): ruido fino no MUNDO afia a transicao;
    // some ao longe (serrilharia).
    float grit = value_noise(wp.xy / (1.3 * scale) + wp.z * 0.37) - 0.5;
    float amp = 0.45 * (1.0 - smoothstep(500.0, 2200.0, z));
    float lo = lerp(0.02, 0.30, amp / 0.45), hi = lerp(0.98, 0.62, amp / 0.45);
    return smoothstep(lo, hi, c + grit * amp * (0.25 + 1.6 * c * (1.0 - c)));
}

// Beirada: pixel numa face lateral logo abaixo da quina de um topo nevado.
// Sobe `th` u no mundo, projeta e le o que a tela mostra la: se for um topo
// (normal pra cima) pertinho, a quina esta dz u acima => capa ate `th` (borda
// irregular, que "escorre").
float lip_cover(float3 rel, float3 wp, float3 n, float z, float a, float scale, float th)
{
    if (th <= 0.0 || n.z > 0.55 || n.z < -0.2 || z > 1800.0) return 0.0;
    float droop = th * (0.55 + 0.9 * value_noise(float2(dot(wp.xy, float2(0.71, -0.71)), wp.z) / (3.0 * scale)));
    float3 q = rel + float3(0.0, 0.0, th * 1.6);
    float2 quv; float qz;
    if (!project_rel(q, quv, qz) || any(quv < 0.0) || any(quv > 1.0)) return 0.0;
    float sz = linear_depth(quv);
    if (is_sky_depth(sz)) return 0.0;
    float3 trel = rel_pos_from_depth(quv, sz);
    float3 d = trel - rel;
    if (d.z < 0.25 || d.z > th * 1.6) return 0.0;              // quina acima, dentro da faixa
    if (length(d.xy) > max(th * 8.0, z * 0.02)) return 0.0;      // mesmo objeto
    float3 tn = world_normal_at(quv, sz);
    if (tn.z < 0.7) return 0.0;                                  // e' um topo
    float top = raw_cover(depth_eye.xyz + trel, tn, a, scale, sz);
    return top * (1.0 - smoothstep(droop * 0.7, droop, d.z));
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    if (!depth_available()) discard;
    float z = linear_depth(uv);
    if (is_sky_depth(z)) discard;
    // Pass incremental (opaco desenhado depois do pass anterior do frame): pixel
    // com a mesma profundidade ja recebeu (ou nao) a neve; nao pinta de novo.
    if (incremental > 0.5)
    {
        float zp = prev_depth.SampleLevel(g_depth_point, uv, 0);
        if (abs(zp - z) < max(0.5, z * 0.002)) discard;
    }
    float2 px = uv * depth_screen.zw;   // pixels do backbuffer (capsulas do corpo)
    float vm = viewmodel_fade(z) * (1.0 - body_mask(px, z)) * (1.0 - depth_sliver(uv, z, 0.08));
    if (vm <= 0.0) discard;

    float3 n = world_normal_at(uv, z);
    float3 rel = rel_pos_from_depth(uv, z);
    float3 wp = depth_eye.xyz + rel;
    // 10-11: SEM corte pela altura do pe. Antes "chao do jogador e abaixo =
    // material" fazia a neve sumir do muro/caixa onde o jogador subia (e de
    // tudo abaixo dele) e da rampa perto do pe — o material so cobre piso
    // classificado. Agora toda superficie pra cima ao ar livre recebe.
    float above = 1.0;

    float a = saturate(amount);
    float scale = max(noise_scale, 0.05);
    float top = raw_cover(wp, n, a, scale, z);
    // Beirada: a face lateral desce ate ~6 u abaixo do topo, dentro da folga
    // do mapa de teto (o 1o hit da celula e' o proprio topo).
    float side = top < 0.98 ? lip_cover(rel, wp, n, z, a, scale, lip * lerp(0.6, 1.3, a)) : 0.0;
    float cover = max(top, side) * above * vm * (1.0 - 0.35 * smoothstep(1500.0, 7000.0, z));
    if (cover <= 0.004) discard;
    if (outdoor_only > 0.5)
    {
        // Mapa de teto do mundo (nao depende da camera); tela so de reserva
        // onde o tile ainda nao foi tracado.
        float open = has_sky_map > 0.5 ? sky_map_open(wp) : -1.0;
        if (open < 0.0) open = sky_open(rel) ? 1.0 : 0.0;
        if (open <= 0.0) discard;
    }

    // Luz: neve = albedo da neve * irradiancia. Irradiancia ~ luz local sem a
    // textura (local_light) / albedo medio; presa entre piso e teto pela
    // exposicao do frame (sombra nao fica preta, sol nao estoura o bloom).
    float3 src = scene.Load(int3(pos.xy, 0)).rgb;
    float l = max(luma(src), 0.0);
    // Escala HDR (10-11): branco depois do tonemap ~5x exposicao; neve na
    // sombra ~3x, no sol ate ~7x (antes 0.85..4x = neve cinza).
    // 10-11 (2a): luz do LUGAR (superficie x ganho) + luz do ceu pela exposicao
    // lenta; a media da tela so limita o teto (antes prendia em [3x,7x] e a
    // neve mudava de brilho ao girar a camera).
    // 11-13: mesma luz da malha da neve funda (snow_light, piso proprio da
    // neve) — pintura e malha lado a lado tem que dar o mesmo branco.
    float ex = frame_exposure();
    float e, rel_light;
    if (ex > 0.0) e = snow_light(local_light(uv, z, l), ex, hdr_gain, rel_light);
    else
    {
        e = min(local_light(uv, z, l) * hdr_gain, l * max_gain * 1.6);
        rel_light = saturate(l * 4.0);
    }

    // Relevo fino: normal perturbada por ruido -> +-7% de sombreado (neve fofa),
    // e a beirada fica um pouco mais escura embaixo (curva pra fora da luz).
    float bump = fbm3(wp.xy / (6.0 * scale) + wp.z * 0.11) - 0.5;
    float shade = 1.0 + bump * 0.14 * (1.0 - smoothstep(300.0, 1500.0, z));
    shade *= lerp(1.0, 0.82, saturate(side - top)) * lerp(0.9, 1.0, saturate(n.z * 1.5 + (side > top ? 0.4 : 0.0)));
    float3 snow = snow_color.rgb * e * shade;
    snow *= lerp(float3(0.88, 0.95, 1.08), 1.0.xxx, rel_light);   // sombra azulada (igual a malha)

    // Brilho fino: celulas de ~1.6 u, cintila com o angulo, so perto.
    float3 cell = floor(wp / 1.6);
    float h = hash12(cell.xy + cell.z * 37.17);
    float3 vdir = rel * rsqrt(max(dot(rel, rel), 1e-6));
    float tw = frac(h * 57.3 + dot(vdir, float3(13.1, 7.7, 5.3)) * 2.0 + time * 0.15);
    float spark = step(0.988, h) * smoothstep(0.7, 1.0, tw) * (1.0 - smoothstep(250.0, 900.0, z)) * saturate(sparkle);
    snow += spark * e * 1.4 * saturate(rel_light * 1.5);

    return float4(snow, saturate(cover));
}
