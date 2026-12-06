// Debug da profundidade capturada. mode: 0 distancia (log, ceu azul, viewmodel
// laranja), 1 normal do mundo, 2 fator "pra cima" (verde), 3 mascara de HUD
// (vermelho). Sem profundidade: borda vermelha piscando sobre a cena.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"

Texture2D scene : register(t0);
Texture2D present_orig : register(t2);
SamplerState smp : register(s0);

cbuffer DebugCB : register(b0)
{
    float mode, pad0, pad1, pad2;
};

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float4 src = scene.Load(int3(pos.xy, 0));
    if (!depth_available())
    {
        float2 px = pos.xy;
        float2 size = depth_screen.zw;
        float edge = min(min(px.x, px.y), min(size.x - px.x, size.y - px.y));
        float blink = 0.5 + 0.5 * sin(depth_misc.x * 6.0);
        return edge < 6.0 ? float4(1.0, 0.1 * blink, 0.1 * blink, 1.0) : float4(src.rgb * 0.6, src.a);
    }
    float z = linear_depth(uv);
    int m = (int)(mode + 0.5);
    if (m == 3)
    {
        float hm = hud_mask_dilated(present_orig, uv);
        return float4(lerp(src.rgb * 0.5, float3(1.0, 0.15, 0.15), hm), src.a);
    }
    if (is_sky_depth(z)) return float4(0.15, 0.35, 0.95, 1.0);
    if (viewmodel_fade(z) < 1.0) return float4(1.0, 0.55, 0.1, 1.0);
    if (m == 1) return float4(world_normal_at(uv, z) * 0.5 + 0.5, 1.0);
    if (m == 2)
    {
        float up = saturate(world_normal_at(uv, z).z);
        return float4(lerp(luma(src.rgb).xxx * 0.5, float3(0.1, 1.0, 0.25), up), 1.0);
    }
    float v = saturate(log(1.0 + z / 32.0) / log(1.0 + 8192.0 / 32.0));
    return float4((1.0 - v).xxx, 1.0);
}
