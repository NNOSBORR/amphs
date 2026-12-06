// Screen-space light shafts from visible highlights. This does not sample world depth.
Texture2D scene : register(t0);
// Reconstructed source when HUD protection is enabled; original scene otherwise.
Texture2D emitters : register(t1);
SamplerState smp : register(s0);
cbuffer RaysCB : register(b0) {
    float intensity; float ray_length; float decay; float threshold;
    float tint_r; float tint_g; float tint_b; float include_hud;
};
float emitter_gate(float3 light) {
    float luminance = max(light.r, max(light.g, light.b));
    return saturate((luminance - threshold) / max(1 - threshold, 0.001));
}
// Share of the upper frame above the threshold. A sky that is bright as a whole
// (map lighting/exposure changes) would otherwise add its full sum to every pixel.
float emitter_coverage() {
    float coverage = 0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 8; ++x) {
            float2 uv = float2((x + 0.5) / 8.0, (y + 0.5) / 8.0);
            coverage += emitter_gate(emitters.SampleLevel(smp, uv, 0).rgb);
        }
    return coverage / 32.0;
}
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    float2 step_uv = (float2(0.5, -0.15) - uv) * (ray_length / 48.0);
    // Stable subpixel phase breaks coherent rings without temporal flicker.
    float phase = frac(dot(pos.xy, float2(0.754877666, 0.569840291)));
    float2 sample_uv = uv - step_uv * phase;
    float3 shafts = 0;
    float weight = 1;
    [unroll] for (int i = 0; i < 48; ++i) {
        sample_uv += step_uv;
        float inside = step(0, sample_uv.x) * step(sample_uv.x, 1) * step(0, sample_uv.y) * step(sample_uv.y, 1);
        float3 light = emitters.SampleLevel(smp, saturate(sample_uv), 0).rgb;
        float gate = emitter_gate(light);
        // Foreground/ground highlights contribute progressively less than the upper scene.
        float upper_scene = 1 - smoothstep(0.35, 0.85, sample_uv.y);
        shafts += light * gate * weight * upper_scene * inside;
        weight *= sqrt(decay);
    }
    float3 glow = shafts * (4.0 * intensity * ray_length / 48.0) * float3(tint_r, tint_g, tint_b);
    // Isolated highlights (coverage ~0) keep the original strength.
    glow /= 1 + 8 * emitter_coverage();
    // Soft knee + screen composite: bright sky/HUD cannot clip to flat white.
    const float knee = 0.6;
    float3 over = max(glow - knee, 0);
    glow = min(glow, knee) + (1 - knee) * (1 - exp(-over / (1 - knee)));
    return float4(base.rgb + glow * (1 - base.rgb), base.a);
}
