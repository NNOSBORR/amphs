// Retro / CRT: curvatura de barril (fora da tela curva = preto), pixelizacao,
// scanlines, mascara RGB (aperture grille), split cromatico e vinheta.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer CrtCB : register(b0) {
    float pixel_size; float scanlines; float scanline_count; float curvature;
    float rgb_mask; float chroma; float vignette; float width;
    float height; float time; float pad0; float pad1;
};
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float2 res = float2(width, height);
    float aspect = width / max(height, 1.0);

    // Barril: puxa os cantos pra fora da amostra -> borda do tubo curva.
    float2 c = uv * 2.0 - 1.0;
    c *= 1.0 + curvature * dot(c, c);
    float2 inside = 1.0 - abs(c);
    if (inside.x < 0.0 || inside.y < 0.0) return float4(0, 0, 0, 1);
    float2 cuv = c * 0.5 + 0.5;

    // Pixelizacao: amostra no centro do bloco.
    float ps = max(pixel_size, 1.0);
    float2 puv = (floor(cuv * res / ps) + 0.5) * ps / res;

    // Split cromatico horizontal em pixels "grandes".
    float2 off = float2(chroma * ps * 0.5 / res.x, 0.0);
    float3 color;
    color.r = scene.Sample(smp, saturate(puv + off)).r;
    color.g = scene.Sample(smp, puv).g;
    color.b = scene.Sample(smp, saturate(puv - off)).b;

    // Scanlines: cosseno por linha logica; compensa o brilho medio perdido.
    float scan = 0.5 + 0.5 * cos(cuv.y * scanline_count * k_tau);
    color *= 1.0 - scanlines * (1.0 - scan) * 0.85;
    color *= 1.0 + scanlines * 0.25;

    // Aperture grille por coluna fisica (R,G,B).
    if (rgb_mask > 0.5) {
        uint col = uint(pos.x) % 3u;
        float3 m = col == 0 ? float3(1.0, 0.65, 0.65)
                 : col == 1 ? float3(0.65, 1.0, 0.65)
                            : float3(0.65, 0.65, 1.0);
        color *= m * 1.15;
    }

    // Vinheta do tubo + borda suave anti-serrilhado na tela curva.
    float r = corner_radius(cuv, aspect);
    color *= lerp(1.0, vignette_mask(r, 0.55, 0.55), vignette);
    float2 edge = smoothstep(0.0, 0.012, inside);
    color *= edge.x * edge.y;
    return float4(saturate(color), 1.0);
}
