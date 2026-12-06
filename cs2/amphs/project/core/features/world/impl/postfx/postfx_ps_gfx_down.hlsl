// Graphics enhancer ("modo grafico"), passe 1/3 — MEIA resolucao.
// rgb = fonte do bloom (soft knee acima do threshold, media Karis anti-fagulha
// pra HUD/texto branco nao virar estrela piscando); a = luma media (base da
// clarity). 4 taps bilineares nos cantos do bloco = box 4x4 do full-res.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer GfxDownCB : register(b0) {
    float texel_x; float texel_y; float threshold; float knee;   // texel = FULL-res
};
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float2 t = float2(texel_x, texel_y);
    float3 a = scene.Sample(smp, uv + t * float2(-1.0, -1.0)).rgb;
    float3 b = scene.Sample(smp, uv + t * float2( 1.0, -1.0)).rgb;
    float3 c = scene.Sample(smp, uv + t * float2(-1.0,  1.0)).rgb;
    float3 d = scene.Sample(smp, uv + t * float2( 1.0,  1.0)).rgb;

    float3 avg = (a + b + c + d) * 0.25;
    float wa = 1.0 / (1.0 + luma(a)), wb = 1.0 / (1.0 + luma(b));
    float wc = 1.0 / (1.0 + luma(c)), wd = 1.0 / (1.0 + luma(d));
    float3 karis = (a * wa + b * wb + c * wc + d * wd) / (wa + wb + wc + wd);

    float br = max(karis.r, max(karis.g, karis.b));
    float k = max(knee, 1e-4);
    float soft = clamp(br - threshold + k, 0.0, 2.0 * k);
    soft = soft * soft / (4.0 * k);
    float contrib = max(soft, br - threshold) / max(br, 1e-4);
    return float4(karis * saturate(contrib), luma(avg));
}
