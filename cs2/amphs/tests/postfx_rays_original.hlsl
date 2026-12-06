// Frozen regression reference from amphs-god-rays-cuts-before-20260922-081826.zip.
// Screen-space light shafts from visible highlights. This does not sample world depth.
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer RaysCB : register(b0) {
    float intensity; float ray_length; float decay; float threshold;
    float tint_r; float tint_g; float tint_b; float include_hud;
};
// Present already contains Panorama. These conservative screen regions protect
// the usual HUD layout; they are not semantic UI/depth detection. Horizontal
// extents use screen-height units so ultrawide output does not stretch the mask.
float hud_visibility(float2 uv, float aspect) {
    float x = uv.x * aspect;
    float pad = 0.018;
    float top = smoothstep(0.18, 0.18 + pad, uv.y);
    float bottom = 1 - smoothstep(0.82 - pad, 0.82, uv.y);
    float radar = max(smoothstep(0.43, 0.43 + pad, x), smoothstep(0.43, 0.43 + pad, uv.y));
    float feed = max(1 - smoothstep(aspect - 0.64 - pad, aspect - 0.64, x), smoothstep(0.33, 0.33 + pad, uv.y));
    float crosshair = smoothstep(0.022, 0.022 + pad, length((uv - 0.5) * float2(aspect, 1)));
    return top * bottom * radar * feed * crosshair;
}
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    uint width, height;
    scene.GetDimensions(width, height);
    float aspect = (float)width / max((float)height, 1.0);
    float destination = include_hud > 0.5 ? 1 : hud_visibility(uv, aspect);
    if (destination <= 0) return base;
    float2 step_uv = (float2(0.5, -0.15) - uv) * (ray_length / 48.0);
    // Stable subpixel phase breaks coherent rings without temporal flicker.
    float phase = frac(dot(pos.xy, float2(0.754877666, 0.569840291)));
    float2 sample_uv = uv - step_uv * phase;
    float3 shafts = 0;
    float weight = 1;
    [unroll] for (int i = 0; i < 48; ++i) {
        sample_uv += step_uv;
        float inside = step(0, sample_uv.x) * step(sample_uv.x, 1) * step(0, sample_uv.y) * step(sample_uv.y, 1);
        float3 light = scene.SampleLevel(smp, saturate(sample_uv), 0).rgb;
        float luminance = max(light.r, max(light.g, light.b));
        float gate = saturate((luminance - threshold) / max(1 - threshold, 0.001));
        // Foreground/ground highlights contribute progressively less than the upper scene.
        float upper_scene = 1 - smoothstep(0.35, 0.85, sample_uv.y);
        float source = include_hud > 0.5 ? 1 : hud_visibility(sample_uv, aspect);
        shafts += light * gate * weight * upper_scene * inside * source;
        weight *= sqrt(decay);
    }
    float3 glow = shafts * (4.0 * intensity * ray_length / 48.0) * float3(tint_r, tint_g, tint_b);
    return float4(base.rgb + glow * destination, base.a);
}
