// Night vision: luminancia -> fosforo, intensificador com ganho, glow suave
// das fontes claras, grao do tubo animado e ocular (vinheta circular).
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
// Fonte do glow: cena reconstruida sem HUD (protect) ou a propria cena.
Texture2D emitters : register(t1);
SamplerState smp : register(s0);
cbuffer NvgCB : register(b0) {
    float tint_r; float tint_g; float tint_b; float vignette;
    float grain_amount; float glow; float gain; float time;
    float texel_x; float texel_y; float pad0; float pad1;
};
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    float aspect = texel_y / max(texel_x, 1e-6);
    float3 tint = float3(tint_r, tint_g, tint_b);

    // Intensificador: ganho + curva que puxa sombra (o que faz a cena "nocturna" ler).
    float l = pow(saturate(luma(base.rgb) * gain), 0.55);

    // Glow: 9 taps largos so do que ja e' claro. Fontes muito fortes estouram
    // (halo) como no tubo real.
    float2 step_uv = float2(texel_x, texel_y) * 6.0;
    float g = 0;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
            g += luma(emitters.SampleLevel(smp, saturate(uv + float2(x, y) * step_uv), 0).rgb);
    g = smoothstep(0.30, 1.0, (g / 9.0) * gain);
    l += g * glow;

    // Ruido do tubo: mais visivel nas sombras.
    l += grain(pos.xy, 1.0, time) * grain_amount * 0.6 * (1.0 - l * 0.5);

    // Joelho suave: nada clipa duro em branco, vira "verde queimado".
    l = 1.0 - exp(-max(l, 0.0) * 1.7);

    // Fosforo nunca fica preto absoluto.
    float3 color = tint * (l * 0.96 + 0.04);

    // Ocular: circulo que fecha com o slider (0 = aberto, 1 = tubo apertado).
    float r = edge_radius(uv, aspect);
    float radius = lerp(2.4, 0.78, vignette);
    float v = vignette_mask(r, radius, lerp(0.6, 0.30, vignette));
    color *= v;
    return float4(saturate(color), base.a);
}
