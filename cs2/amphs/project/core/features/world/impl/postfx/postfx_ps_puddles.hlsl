// Puddles: chao molhado + pocas (mascara de ruido no mundo) com reflexo em
// espaco de tela (marcha do raio refletido contra a profundidade linear,
// refino binario). Sem acerto: ceu na direcao refletida se estiver na tela,
// senao cor media do ceu visivel / tom fixo. Aneis de chuva quando chove.
// Reflexo le SO a copia pre-HUD (t1). Sem ela (has_scene_ref = 0) o reflexo e'
// so tom de ceu/ambiente: nunca amostra o backbuffer do Present (tem HUD).
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_surface.hlsli"

Texture2D scene : register(t0);
Texture2D refl_src : register(t1);
Texture2D present_orig : register(t2);   // cor do Present antes dos passes (mascara de HUD)
SamplerState smp : register(s0);

cbuffer PuddleCB : register(b0)
{
    float amount, reflection, ripple, raining;
    float wet, noise_scale, hud_protect, time;
    float4 sky_tint;
    float has_scene_ref, pad0, pad1, pad2;
};

static const int k_steps = 28;
static const float k_growth = 1.22;

bool screen_uv_ok(float2 uv) { return all(uv > 0.0) && all(uv < 1.0); }

// Marcha do raio (rel = posicao relativa ao olho). Passo geometrico, refino
// binario e validacao do ponto final (ceu/viewmodel = sem acerto). O fade e'
// continuo na distancia percorrida (fade por indice de passo da faixas).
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
        bool solid = !is_sky_depth(sz) && viewmodel_fade(sz) > 0.99;
        // Espessura = quanto o raio andou em profundidade neste passo: com passo
        // geometrico o raio pula a superficie inteira entre dois passos.
        float step_dz = abs((t - prev_t) * dot(depth_forward.xyz, dir));
        if (solid && diff > 0.0 && diff < max(10.0, step_dz * 1.5 + 2.0))
        {
            float lo = prev_t, hi = t;
            [unroll] for (int j = 0; j < 6; ++j)
            {
                float mid = (lo + hi) * 0.5;
                float2 muv; float mz;
                project_rel(p0 + dir * mid, muv, mz);
                if (mz - linear_depth(muv) > 0.0) hi = mid; else lo = mid;
            }
            float hz;
            project_rel(p0 + dir * hi, hit_uv, hz);
            float hs = linear_depth(hit_uv);
            // Refino nao convergiu numa superficie (passou atras de um objeto fino): sem acerto.
            if (is_sky_depth(hs) || viewmodel_fade(hs) < 0.99 || abs(hz - hs) > max(8.0, hi * 0.05)) return false;
            float2 e = min(hit_uv, 1.0 - hit_uv);
            fade = saturate(min(e.x, e.y) * 12.0) * (1.0 - smoothstep(0.5 * max_t, max_t, hi));
            return true;
        }
        prev_t = t;
        t *= k_growth;
    }
    return false;
}

float3 sky_fallback()
{
    // Media das amostras de ceu no topo da tela; sem ceu visivel, tom fixo.
    float3 acc = 0.0; float n = 0.0;
    [unroll] for (int i = 0; i < 5; ++i)
    {
        float2 uv = float2(0.1 + 0.2 * i, 0.06);
        if (has_scene_ref > 0.5 && is_sky(uv)) { acc += refl_src.SampleLevel(smp, uv, 0).rgb; n += 1.0; }
    }
    return n > 0.0 ? acc / n : sky_tint.rgb;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float4 src = scene.Load(int3(pos.xy, 0));
    float a = saturate(amount);
    if (!depth_available() || a <= 0.0) return src;
    float z = linear_depth(uv);
    if (is_sky_depth(z)) return src;
    float vm = viewmodel_fade(z);
    // Viewmodel, corpo do jogador local e lascas de 1 px (borda de MSAA): sem efeito.
    vm *= (1.0 - body_mask(pos.xy, z)) * (1.0 - depth_sliver(uv, z, 0.08));
    if (vm <= 0.0) return src;

    float3 n = world_normal_at(uv, z);
    float flat_up = smoothstep(0.80, 0.95, n.z);
    if (flat_up <= 0.0) return src;

    float3 rel = rel_pos_from_depth(uv, z);
    float3 wp = depth_eye.xyz + rel;
    float scale = max(noise_scale, 0.05);
    // Pocas separadas (~1-3 m), borda irregular; fixas no mundo.
    float nz = fbm3(wp.xy / (150.0 * scale)) + 0.15 * value_noise(wp.xy / (22.0 * scale));
    float dist_fade = 1.0 - smoothstep(2500.0, 6000.0, z);
    // Limiar ~ cobertura: coverage 0.3 => ~15% do chao em pocas separadas, 1 => ~60%.
    float puddle = smoothstep(0.0, 0.05, nz - (0.92 - 0.36 * a)) * flat_up * dist_fade * vm;
    float wet_mask = flat_up * saturate(wet) * vm;

    // Molhado: escurece e satura um pouco; dentro da poca escurece mais.
    float3 wetc = src.rgb * (1.0 - (wet_mask * 0.22 + puddle * 0.25));
    wetc = lerp(luma(wetc).xxx, wetc, 1.0 + 0.15 * wet_mask);
    float3 col = wetc;

    if (puddle > 0.002)
    {
        float3 N = float3(0.0, 0.0, 1.0);
        if (raining > 0.5 && ripple > 0.0)
            N = normalize(float3(-ripple_gradient(wp.xy, time) * (ripple * 0.35), 1.0));
        float3 V = rel * rsqrt(max(dot(rel, rel), 1e-6));
        float3 R = reflect(V, N);

        // Ceu: media do ceu visivel, misturada SUAVE com o ceu na direcao
        // refletida conforme ela entra na tela (troca seca = rasgo na tela).
        float3 fallback = lerp(sky_fallback(), wetc, 0.35);
        float3 refl = fallback;
        if (has_scene_ref > 0.5)
        {
            float2 far_uv; float far_z;
            if (project_rel(R * 1.0e4, far_uv, far_z) && screen_uv_ok(far_uv) && is_sky(far_uv) && hud_mask_dilated(present_orig, far_uv) < 0.5)
            {
                float2 e = min(far_uv, 1.0 - far_uv);
                refl = lerp(refl, refl_src.SampleLevel(smp, far_uv, 0).rgb, saturate(min(e.x, e.y) * 8.0));
            }
            float2 hit_uv; float hit_fade;
            // Acerto em pixel coberto por UI (o quadro final difere da copia) nunca
            // e' amostrado: fica o tom de ceu.
            if (trace(rel, R, hit_uv, hit_fade) && hud_mask_dilated(present_orig, hit_uv) < 0.5)
                refl = lerp(refl, refl_src.SampleLevel(smp, hit_uv, 0).rgb, hit_fade);
        }

        float cosv = saturate(dot(-V, N));
        float fres = 0.04 + 0.96 * pow(1.0 - cosv, 5.0);
        float k = saturate(lerp(0.35, 1.0, fres) * reflection);
        float3 water = lerp(wetc * 0.75, refl, k);
        col = lerp(wetc, water, puddle);
    }

    // UI: mascara DURA (0/1) => pixel de UI sai bit-identico.
    if (hud_protect > 0.5 && hud_mask_dilated(present_orig, uv) > 0.5) return src;
    return float4(lerp(src.rgb, saturate(col), depth_effect_fade()), src.a);
}
