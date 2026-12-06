// Helpers compartilhados pelos passes de "look" (nvg, thermal, crt, grade,
// psychedelic). Incluido via #include do fxc (resolve relativo ao .hlsl).
#ifndef POSTFX_COMMON_HLSLI
#define POSTFX_COMMON_HLSLI

static const float k_tau = 6.28318530718;

float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float hash12(float2 p)
{
    float3 p3 = frac(p.xyx * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

// Grao animado em [-0.5, 0.5]. `size` = lado do bloco em pixels fisicos;
// `time` so entra pelo frac() pra nao perder precisao com uptime longo.
float grain(float2 pos, float size, float time)
{
    float2 cell = floor(pos / max(size, 1.0));
    float2 seed = float2(frac(time * 0.731) * 101.0, frac(time * 0.457) * 97.0);
    return hash12(cell + seed) - 0.5;
}

// Raio normalizado: 0 no centro, 1 no canto da tela (independe do aspect).
float corner_radius(float2 uv, float aspect)
{
    float2 d = (uv - 0.5) * float2(aspect, 1.0);
    return length(d) / length(float2(aspect, 1.0) * 0.5);
}

// Raio circular: 0 no centro, 1 na borda de cima/baixo (ocular redondo).
float edge_radius(float2 uv, float aspect)
{
    return length((uv - 0.5) * float2(aspect, 1.0)) * 2.0;
}

// 1 dentro, cai pra 0 a partir de `radius` ao longo de `softness`.
float vignette_mask(float r, float radius, float softness)
{
    return 1.0 - smoothstep(radius, radius + max(softness, 0.001), r);
}

// Rotacao de matiz em torno do eixo cinza (Rodrigues). a em radianos.
float3 hue_rotate(float3 c, float a)
{
    const float3 k = float3(0.57735027, 0.57735027, 0.57735027);
    float cs = cos(a), sn = sin(a);
    return c * cs + cross(k, c) * sn + k * dot(k, c) * (1.0 - cs);
}

#endif
