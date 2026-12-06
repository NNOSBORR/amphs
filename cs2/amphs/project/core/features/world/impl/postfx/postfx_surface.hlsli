// Ruido e ondulacao em coordenadas de MUNDO para os passes de superficie
// (snow cover, puddles). Precisa de postfx_common.hlsli (hash12) antes.
#ifndef POSTFX_SURFACE_HLSLI
#define POSTFX_SURFACE_HLSLI

float value_noise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i);
    float b = hash12(i + float2(1.0, 0.0));
    float c = hash12(i + float2(0.0, 1.0));
    float d = hash12(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// 3 oitavas, ~[0,1].
float fbm3(float2 p)
{
    return value_noise(p) * 0.5
         + value_noise(p * 2.03 + float2(17.1, 3.7)) * 0.3
         + value_noise(p * 4.11 + float2(5.3, 41.9)) * 0.2;
}

// Gradiente (xy) de aneis de chuva caindo numa poca. Celulas de `cell`
// unidades, um anel por celula com fase propria; 2x2 celulas vizinhas.
float2 ripple_gradient(float2 xy, float t)
{
    const float cell = 34.0;
    float2 base = floor(xy / cell - 0.5);
    float2 g = 0.0;
    [unroll] for (int oy = 0; oy < 2; ++oy)
    [unroll] for (int ox = 0; ox < 2; ++ox)
    {
        float2 c = base + float2(ox, oy);
        float h1 = hash12(c * 1.37 + 3.1);
        float h2 = hash12(c + 19.7);
        float2 center = (c + 0.25 + 0.5 * float2(h1, h2)) * cell;
        float period = 0.9 + 0.7 * h2;
        float ph = frac(t / period + h1);
        float2 dv = xy - center;
        float d = length(dv);
        float x = d - ph * cell * 0.6;
        float wave = sin(x * 0.9) * exp(-x * x * 0.025) * (1.0 - ph) * (1.0 - ph);
        g += dv / max(d, 1e-3) * wave;
    }
    return g;
}

// Corpo do jogador local (pernas/tronco/bracos) projetado em capsulas de
// tela pela CPU (postfx_depth.cpp). seg = (ax, ay, bx, by) em pixels; rng =
// (raio px, z min, z max, -). Pixel dentro da capsula E na faixa de
// profundidade dela = corpo => sem neve/poca.
cbuffer BodyCB : register(b2)
{
    float4 body_info;          // x = quantidade de capsulas
    float4 body_seg[16];
    float4 body_rng[16];
};

float body_mask(float2 px, float z)
{
    int n = (int)body_info.x;
    float m = 0.0;
    [loop] for (int i = 0; i < min(n, 16); ++i)
    {
        float2 a = body_seg[i].xy, b = body_seg[i].zw;
        float2 ab = b - a;
        float t = saturate(dot(px - a, ab) / max(dot(ab, ab), 1e-4));
        float d = length(px - (a + ab * t));
        float r = body_rng[i].x;
        float inside = 1.0 - smoothstep(r, r + 3.0, d);
        float in_depth = step(body_rng[i].y, z) * step(z, body_rng[i].z);
        m = max(m, inside * in_depth);
    }
    return m;
}

#endif
