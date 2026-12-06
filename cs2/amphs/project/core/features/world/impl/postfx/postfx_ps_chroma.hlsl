// Radial lens dispersion in physical pixels, with a clear central focal region.
// So no mundo: t1 = mascara (1 cena, 0 HUD/viewmodel). Pixel de HUD/mao fica
// intacto e tap que cai em HUD/mao usa a cor do proprio pixel (sem franja
// puxando a cor da mao pro mundo).
Texture2D tex : register(t0);
Texture2D tex_mask : register(t1);
SamplerState smp : register(s0);
cbuffer PostCB : register(b0) {
    float amount; float edge_focus; float texel_x; float texel_y;
};
float world_at(float2 p) { return tex_mask.Sample(smp, p).r; }
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = tex.Sample(smp, uv);
    float world = world_at(uv);
    if (world <= 0.0) return base;
    float2 texel = float2(texel_x, texel_y);
    float2 radial = (uv - 0.5) * float2(texel_y / texel_x, 1);
    float radius = length(radial);
    float2 direction = radial * rsqrt(dot(radial, radial) + 0.0144);
    float focal = smoothstep(0.035, 0.16, radius);
    float peripheral = lerp(1.0, smoothstep(0.12, 0.65, radius), edge_focus);
    float2 offset = direction * (amount * 2.5 * focal * peripheral) * texel;
    // Three closely spaced taps soften subpixel steps without mixing an
    // undisplaced duplicate into the fringe. Green and alpha remain unchanged.
    float2 r0 = uv + offset * 0.75, r1 = uv + offset, r2 = uv + offset * 1.25;
    float2 b0 = uv - offset * 0.75, b1 = uv - offset, b2 = uv - offset * 1.25;
    float r = lerp(base.r, tex.Sample(smp, r0).r, world_at(r0)) * 0.15
            + lerp(base.r, tex.Sample(smp, r1).r, world_at(r1)) * 0.70
            + lerp(base.r, tex.Sample(smp, r2).r, world_at(r2)) * 0.15;
    float b = lerp(base.b, tex.Sample(smp, b0).b, world_at(b0)) * 0.15
            + lerp(base.b, tex.Sample(smp, b1).b, world_at(b1)) * 0.70
            + lerp(base.b, tex.Sample(smp, b2).b, world_at(b2)) * 0.15;
    return float4(lerp(base.r, r, world), base.g, lerp(base.b, b, world), base.a);
}
