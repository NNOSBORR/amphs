// Snow cover: embranquece superficies viradas pra cima (normal do mundo .z),
// com manchas de ruido no mundo, brilho fino perto, desbotando ao longe.
// Pula ceu, viewmodel (perto) e HUD (mascara pre-HUD). Players nao sao
// separaveis pela profundidade: ombro/cabeca recebem neve tambem.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_surface.hlsli"

Texture2D scene : register(t0);
Texture2D present_orig : register(t2);   // cor do Present antes dos passes (mascara de HUD)
SamplerState smp : register(s0);

cbuffer SnowCB : register(b0)
{
    float amount, sparkle, noise_scale, hud_protect;
    float4 snow_color;
    float time, fade_near, fade_far, pad0;
};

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
    float3 rel = rel_pos_from_depth(uv, z);
    float3 wp = depth_eye.xyz + rel;
    float scale = max(noise_scale, 0.05);

    // Manchas: ruido largo + fino em XY do mundo (estavel com a camera).
    float breakup = fbm3(wp.xy / (180.0 * scale)) * 0.78 + value_noise(wp.xy / (14.0 * scale)) * 0.22;
    // Inclinacao: mais amount = aceita superficies mais inclinadas.
    float thresh = lerp(0.97, 0.45, a);
    float slope = smoothstep(thresh - 0.12, thresh + 0.05, n.z + (breakup - 0.5) * 0.3);
    float patches = smoothstep(0.35, 0.6, breakup + (a - 0.5) * 1.1);
    float cover = slope * patches * smoothstep(0.0, 0.08, a);
    // Ao longe so suaviza (neve sumindo com a distancia fica falso).
    cover *= (1.0 - 0.35 * smoothstep(fade_near, fade_far, z)) * vm;
    if (cover <= 0.001) return src;

    // Mantem a luz da cena: sombra vira neve cinza-azulada, sol vira branco.
    float l = luma(src.rgb);
    float shade = clamp(0.35 + 1.25 * sqrt(max(l, 0.0)), 0.25, 1.15);
    float3 snow = snow_color.rgb * shade;
    snow = lerp(snow * float3(0.86, 0.92, 1.05), snow, saturate(l * 2.0));

    // Brilho: celulas de ~1.6 u, cintila com o angulo de visao, so perto.
    float3 cell = floor(wp / 1.6);
    float h = hash12(cell.xy + cell.z * 37.17);
    float3 vdir = rel * rsqrt(max(dot(rel, rel), 1e-6));
    float tw = frac(h * 57.3 + dot(vdir, float3(13.1, 7.7, 5.3)) * 2.0 + time * 0.15);
    float spark = step(0.990, h) * smoothstep(0.7, 1.0, tw) * (1.0 - smoothstep(250.0, 900.0, z)) * saturate(sparkle);

    float3 col = lerp(src.rgb, snow, cover) + spark * cover * 1.2;
    col = min(col, 1.0);
    // UI: mascara DURA (0/1) => pixel de UI sai bit-identico.
    if (hud_protect > 0.5 && hud_mask_dilated(present_orig, uv) > 0.5) return src;
    return float4(lerp(src.rgb, col, depth_effect_fade()), src.a);
}
