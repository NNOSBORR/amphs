// Puddles v2 (11-13): POCAS de verdade em cima do chao molhado. O material
// molhado (surface_weather.cpp) so escurece e alisa o piso inteiro por igual;
// aqui entram as manchas d'agua: forma fixa no mundo (ruido), so em plano
// nivelado e ao ar livre, com reflexo da cena (marcha do raio refletido contra
// a profundidade), Fresnel de agua, ondinhas de vento e aneis de chuva.
//
// Roda NO MEIO DO FRAME (postfx_depth.cpp, mesmo ponto do object snow): RT HDR
// da cena, depois do opaco e antes dos translucidos — fumaca, molotov,
// particulas, viewmodel e HUD desenham por cima (o pass de tela antigo,
// postfx_ps_puddles.hlsl, pintava em cima de tudo isso e foi aposentado 10-06).
// Saida = (cor, cobertura), mistura alfa no RT da cena.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_surface.hlsli"
#include "postfx_snow_shared.hlsli"

Texture2D scene : register(t0);     // cor da cena (HDR) resolvida ate este ponto
SamplerState smp : register(s0);

cbuffer PuddleMidCB : register(b0)
{
    float amount, reflection, patches, raining;
    float time, has_sky_map, has_exposure, outdoor_only;
    float4 sky_tint;                 // rgb = tom do ceu em multiplos da exposicao (reserva)
    float ripple, pad0, pad1, pad2;  // forca dos aneis de chuva
};

static const int k_steps = 24;
static const float k_growth = 1.24;

bool screen_uv_ok(float2 uv) { return all(uv > 0.0) && all(uv < 1.0); }

// Ceu acima do ponto pela tela (reserva do mapa de teto): igual object snow.
bool sky_open(float3 rel)
{
    [unroll] for (int i = 1; i <= 6; ++i)
    {
        float3 q = rel + float3(0.0, 0.0, 8.0 * pow(1.8, (float)i));
        float2 uv; float rz;
        if (!project_rel(q, uv, rz) || !screen_uv_ok(uv)) return true;
        float sz = linear_depth(uv);
        if (is_sky_depth(sz)) continue;
        float behind = rz - sz;
        if (behind > max(6.0, rz * 0.02) && behind < max(32.0, rz * 0.1)) return false;
    }
    return true;
}

// Marcha do raio refletido (rel = posicao relativa ao olho): passo geometrico,
// refino binario, ponto final validado. fade = borda da tela / fim do alcance.
bool trace(float3 p0, float3 dir, out float2 hit_uv, out float fade)
{
    hit_uv = 0.0;
    fade = 0.0;
    float t0 = max(4.0, length(p0) * 0.015);
    float max_t = t0 * pow(k_growth, k_steps);
    float t = t0;
    float prev_t = 0.0;
    [loop] for (int i = 0; i < k_steps; ++i)
    {
        float2 suv; float rz;
        if (!project_rel(p0 + dir * t, suv, rz) || !screen_uv_ok(suv)) break;
        float sz = linear_depth(suv);
        float diff = rz - sz;
        float step_dz = abs((t - prev_t) * dot(depth_forward.xyz, dir));
        if (!is_sky_depth(sz) && diff > 0.0 && diff < max(10.0, step_dz * 1.5 + 2.0))
        {
            float lo = prev_t, hi = t;
            [unroll] for (int j = 0; j < 5; ++j)
            {
                float mid = (lo + hi) * 0.5;
                float2 muv; float mz;
                project_rel(p0 + dir * mid, muv, mz);
                if (mz - linear_depth(muv) > 0.0) hi = mid; else lo = mid;
            }
            float hz;
            project_rel(p0 + dir * hi, hit_uv, hz);
            float hs = linear_depth(hit_uv);
            if (is_sky_depth(hs) || abs(hz - hs) > max(8.0, hi * 0.05)) return false;
            float2 e = min(hit_uv, 1.0 - hit_uv);
            fade = saturate(min(e.x, e.y) * 12.0) * (1.0 - smoothstep(0.5 * max_t, max_t, hi));
            return true;
        }
        prev_t = t;
        t *= k_growth;
    }
    return false;
}

// Ceu que esta na tela (media de 6 amostras no terco de cima): rgb, w = quantas
// valeram. Vale so ceu ja desenhado neste ponto do frame (luma > 0). Segue ceu
// noturno / custom sem depender de tom fixo.
float4 screen_sky()
{
    float3 acc = 0.0; float cnt = 0.0;
    [unroll] for (int i = 0; i < 6; ++i)
    {
        float2 q = float2(0.1 + 0.16 * i, (i & 1) ? 0.18 : 0.06);
        if (!is_sky(q)) continue;
        float3 s = scene.SampleLevel(smp, q, 0).rgb;
        if (luma(s) <= 1e-4) continue;
        acc += s; cnt += 1.0;
    }
    return float4(cnt > 0.0 ? acc / cnt : 0.0.xxx, cnt);
}

// Gradiente de ondinhas de vento (duas camadas de ruido andando em sentidos
// diferentes). Diferenca central: 8 amostras de ruido.
float2 wind_gradient(float2 xy, float t)
{
    float2 a = xy / 9.0 + t * float2(0.33, 0.21);
    float2 b = xy / 4.1 - t * float2(0.27, 0.39);
    const float d = 0.55;
    float2 ga = float2(value_noise(a + float2(d, 0.0)) - value_noise(a - float2(d, 0.0)),
                       value_noise(a + float2(0.0, d)) - value_noise(a - float2(0.0, d)));
    float2 gb = float2(value_noise(b + float2(d, 0.0)) - value_noise(b - float2(d, 0.0)),
                       value_noise(b + float2(0.0, d)) - value_noise(b - float2(0.0, d)));
    return ga + gb * 0.6;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    if (!depth_available()) discard;
    float a = saturate(amount);
    if (a <= 0.0) discard;
    float z = linear_depth(uv);
    if (is_sky_depth(z) || z > 5200.0) discard;
    float2 px = uv * depth_screen.zw;
    // Corpo do jogador local e lascas de 1 px (borda de MSAA): sem poca.
    float vm = viewmodel_fade(z) * (1.0 - body_mask(px, z)) * (1.0 - depth_sliver(uv, z, 0.08));
    if (vm <= 0.0) discard;

    // Agua so empoca em plano quase nivelado (ate ~12 graus).
    float3 n = world_normal_at(uv, z);
    float flat_up = smoothstep(0.966, 0.990, n.z);
    if (flat_up <= 0.0) discard;

    float3 rel = rel_pos_from_depth(uv, z);
    float3 wp = depth_eye.xyz + rel;

    // Forma: manchas fixas no mundo. patches alto = muitas pocas pequenas,
    // baixo = poucas e largas. level > 0 dentro da poca e cresce pro meio.
    float freq = lerp(0.65, 1.7, saturate(patches));
    float shape = fbm3(wp.xy * freq / 170.0) * 0.78 + value_noise(wp.xy * freq / 31.0 + 11.3) * 0.22;
    float level = shape - lerp(0.70, 0.37, a);
    float dist_fade = 1.0 - smoothstep(3200.0, 5200.0, z);
    float puddle = smoothstep(0.0, 0.03, level);
    float damp = smoothstep(-0.085, 0.0, level);          // halo umido em volta
    float cover = max(puddle, damp * 0.6) * flat_up * vm * dist_fade;
    if (cover <= 0.004) discard;

    if (outdoor_only > 0.5)
    {
        float open = has_sky_map > 0.5 ? sky_map_open(wp) : -1.0;
        if (open < 0.0) open = sky_open(rel) ? 1.0 : 0.0;
        if (open <= 0.0) discard;
    }

    float3 src = scene.Load(int3(pos.xy, 0)).rgb;
    float ex = has_exposure > 0.5 ? smoothed_exposure() : 0.0;

    // Chao umido (halo): escurece e satura um pouco.
    float3 dampc = src * 0.74;
    dampc = lerp(luma(dampc).xxx, dampc, 1.12);
    if (puddle <= 0.002) return float4(dampc, cover);

    // ── agua ──
    float depth01 = saturate(level / 0.14);               // 0 borda .. 1 fundo da poca
    float near_k = 1.0 - smoothstep(350.0, 1400.0, z);    // ondulacao some ao longe (serrilha)
    float2 grad = wind_gradient(wp.xy, time) * 0.055 * near_k;
    if (raining > 0.5 && ripple > 0.0)
        grad += ripple_gradient(wp.xy, time) * (ripple * 0.30) * (1.0 - smoothstep(600.0, 2200.0, z));
    float3 N = normalize(float3(-grad, 1.0));
    float3 V = rel * rsqrt(max(dot(rel, rel), 1e-6));
    float3 R = reflect(V, N);
    R.z = abs(R.z);                                       // nunca pra baixo do plano

    // Reserva do reflexo: o ceu que esta na tela; sem ceu visivel, tom pela
    // exposicao (ou pela propria cena sem exposicao). Teto de 6x a exposicao:
    // amostra em cima do sol nao vira poca estourada.
    float3 sky = ex > 0.0 ? sky_tint.rgb * ex : max(luma(src), 0.02) * 3.0 * float3(0.9, 1.0, 1.15);
    float4 seen = screen_sky();
    if (seen.w > 0.0) sky = seen.rgb;
    if (ex > 0.0) sky *= min(1.0, ex * 6.0 / max(luma(sky), 1e-5));
    float3 refl = sky;
    // Ceu de verdade na direcao refletida, quando ele esta na tela e ja foi
    // desenhado neste ponto do frame (luma > 0); troca suave na borda.
    float2 far_uv; float far_z;
    if (project_rel(R * 1.0e4, far_uv, far_z) && screen_uv_ok(far_uv) && is_sky(far_uv))
    {
        float3 s = scene.SampleLevel(smp, far_uv, 0).rgb;
        float2 e = min(far_uv, 1.0 - far_uv);
        if (luma(s) > 1e-4) refl = lerp(refl, s, saturate(min(e.x, e.y) * 8.0));
    }
    float2 hit_uv; float hit_fade;
    if (trace(rel, R, hit_uv, hit_fade))
        refl = lerp(refl, scene.SampleLevel(smp, hit_uv, 0).rgb, hit_fade);

    // Fresnel de agua (F0 0.02): de cima ve o fundo escurecido, rasante vira espelho.
    float cosv = saturate(dot(-V, N));
    float fres = 0.02 + 0.98 * pow(1.0 - cosv, 5.0);
    float k = saturate(fres * lerp(0.7, 2.4, saturate(reflection)) + 0.10 * reflection);
    // Fundo: o piso visto pela agua (mais escuro quanto mais funda).
    float3 bed = src * lerp(0.66, 0.40, depth01);
    bed = lerp(luma(bed).xxx, bed, 1.10);
    float3 water = bed * (1.0 - k) + refl * k;
    // Borda: filete de menisco um pouco mais claro (pega o ceu).
    float rim = smoothstep(0.0, 0.012, level) * (1.0 - smoothstep(0.012, 0.035, level));
    water += sky * rim * 0.05 * near_k;

    float3 col = lerp(dampc, water, puddle);
    return float4(max(col, 0.0), cover);
}
