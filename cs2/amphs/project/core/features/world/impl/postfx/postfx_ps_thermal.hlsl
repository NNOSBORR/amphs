// Thermal: luminancia -> gradiente de calor. Chams flat BRANCO em player =
// luma 1 = "quente". Paletas: 0 white hot, 1 black hot, 2 ironbow.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer ThermalCB : register(b0) {
    float palette; float blur; float grain_amount; float time;
    float texel_x; float texel_y; float pad0; float pad1;
};
float3 ironbow(float t)
{
    // Pontos de controle do ironbow (FLIR-like): preto -> roxo -> magenta ->
    // laranja -> amarelo -> branco.
    const float3 c0 = float3(0.00, 0.00, 0.00);
    const float3 c1 = float3(0.12, 0.00, 0.38);
    const float3 c2 = float3(0.60, 0.00, 0.62);
    const float3 c3 = float3(0.92, 0.30, 0.08);
    const float3 c4 = float3(1.00, 0.78, 0.00);
    const float3 c5 = float3(1.00, 1.00, 1.00);
    float s = saturate(t) * 5.0;
    float3 c = lerp(c0, c1, saturate(s));
    c = lerp(c, c2, saturate(s - 1.0));
    c = lerp(c, c3, saturate(s - 2.0));
    c = lerp(c, c4, saturate(s - 3.0));
    c = lerp(c, c5, saturate(s - 4.0));
    return c;
}
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    float2 texel = float2(texel_x, texel_y);

    // Blur leve (sensor de baixa resolucao): 4 taps diagonais + centro.
    float heat = luma(base.rgb);
    if (blur > 0.0) {
        float2 o = texel * blur * 2.0;
        float sum = heat;
        sum += luma(scene.Sample(smp, uv + float2( o.x,  o.y)).rgb);
        sum += luma(scene.Sample(smp, uv + float2(-o.x,  o.y)).rgb);
        sum += luma(scene.Sample(smp, uv + float2( o.x, -o.y)).rgb);
        sum += luma(scene.Sample(smp, uv + float2(-o.x, -o.y)).rgb);
        heat = sum * 0.2;
    }

    // Estica o contraste: mundo medio fica "frio", so o que e' claro esquenta.
    heat = saturate((heat - 0.08) / 0.84);
    heat = pow(heat, 1.15);
    heat += grain(pos.xy, 2.0, time) * grain_amount * 0.25;
    heat = saturate(heat);

    float3 color;
    if (palette < 0.5)      color = heat.xxx;              // white hot
    else if (palette < 1.5) color = (1.0 - heat).xxx;      // black hot
    else                    color = ironbow(heat);         // ironbow
    return float4(color, base.a);
}
