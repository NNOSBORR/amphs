// Build emitters separately: HUD protection must never mask the final image.
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer RaysCB : register(b0) {
    float intensity; float ray_length; float decay; float threshold;
    float tint_r; float tint_g; float tint_b; float include_hud;
};
float3 read_scene(float2 uv) { return scene.SampleLevel(smp, saturate(uv), 0).rgb; }
float3 emitter_background(float2 uv, float aspect) {
    float protect = include_hud > 0.5 ? 0 : 1;
    // Present already contains HUD. Reconstruct its approximate background from
    // nearby scene samples instead of blacking out whole screen regions.
    float2 q = lerp(uv, float2(uv.x, clamp(uv.y, 0.21, 0.78)), protect);
    float3 light = read_scene(q);
    float center = protect * (1 - smoothstep(0.016, 0.024, length((q - 0.5) * float2(aspect, 1))));
    if (center > 0) {
        float2 dx = float2(0.035 / aspect, 0), dy = float2(0, 0.035);
        light = lerp(light, (read_scene(q + dx) + read_scene(q - dx)
                         + read_scene(q + dy) + read_scene(q - dy)) * 0.25, center);
    }
    float x = q.x * aspect;
    float radar = protect * (1 - smoothstep(0.43, 0.55, x)) * (1 - smoothstep(0.43, 0.55, q.y));
    if (radar > 0) {
        float right_distance = max(0.56 - x, 0.001);
        float below_distance = max(0.56 - q.y, 0.001);
        float3 around = lerp(read_scene(float2(q.x, 0.56)), read_scene(float2(0.56 / aspect, q.y)),
            below_distance / (right_distance + below_distance));
        light = lerp(light, around, radar);
    }
    float right = aspect - x;
    float feed = protect * (1 - smoothstep(0.64, 0.76, right)) * (1 - smoothstep(0.33, 0.45, q.y));
    if (feed > 0) {
        float left_distance = max(0.77 - right, 0.001);
        float below_distance = max(0.46 - q.y, 0.001);
        float3 around = lerp(read_scene(float2(q.x, 0.46)), read_scene(float2((aspect - 0.77) / aspect, q.y)),
            below_distance / (left_distance + below_distance));
        light = lerp(light, around, feed);
    }
    return light;
}
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    uint width, height; scene.GetDimensions(width, height);
    float aspect = (float)width / max((float)height, 1.0);
    // Preserve individual highlights at native resolution. Threshold and shaft
    // attenuation belong to the original radial kernel, after reconstruction.
    return float4(emitter_background(uv, aspect), 1);
}
