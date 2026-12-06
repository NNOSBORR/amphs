// Psychedelic (metade postfx): aberracao cromatica animada (oscila, opcional
// redemoinho), rotacao de matiz do frame inteiro, onda e caleidoscopio.
// O hue cycling dos materiais do mundo mora no world chams, nao aqui.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer PsyCB : register(b0) {
    float chroma_strength; float chroma_speed; float swirl; float hue_speed;
    float wave_amp; float wave_freq; float kaleido_segments; float time;
    float texel_x; float texel_y; float pad0; float pad1;
};
// Espelha fora de [0,1] (o sampler e' clamp; caleidoscopio/onda saem do frame).
float2 mirror_uv(float2 v) { return 1.0 - abs(frac(v * 0.5) * 2.0 - 1.0); }
float2 rotate2(float2 p, float a) { float cs = cos(a), sn = sin(a); return float2(p.x * cs - p.y * sn, p.x * sn + p.y * cs); }
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float aspect = texel_y / max(texel_x, 1e-6);
    float2 p = (uv - 0.5) * float2(aspect, 1.0);

    // Caleidoscopio: dobra o angulo em N setores espelhados, girando devagar.
    if (kaleido_segments >= 2.0) {
        float r = length(p);
        float ang = atan2(p.y, p.x) + time * 0.15;
        float seg = k_tau / kaleido_segments;
        ang -= seg * floor(ang / seg);
        ang = abs(ang - seg * 0.5);
        p = r * float2(cos(ang), sin(ang));
    }

    // Onda: deslocamento senoidal cruzado.
    if (wave_amp > 0.0) {
        p += wave_amp * float2(sin(p.y * wave_freq + time * 2.0),
                               cos(p.x * wave_freq + time * 1.7));
    }

    // Redemoinho: rotacao proporcional ao raio, pulsando.
    if (swirl > 0.0) {
        p = rotate2(p, swirl * sin(time * 0.7) * length(p) * 1.5);
    }

    float2 suv = mirror_uv(p / float2(aspect, 1.0) + 0.5);

    // Aberracao cromatica radial que respira; com swirl a direcao gira.
    float amount = chroma_strength * (0.55 + 0.45 * sin(time * chroma_speed * 3.0));
    float2 dir = (suv - 0.5) * float2(aspect, 1.0);
    if (swirl > 0.0) dir = rotate2(dir, time * 1.3);
    float2 off = dir * amount * 0.02 / float2(aspect, 1.0);
    float3 color;
    color.r = scene.Sample(smp, mirror_uv(suv + off)).r;
    color.g = scene.Sample(smp, suv).g;
    color.b = scene.Sample(smp, mirror_uv(suv - off)).b;

    // Matiz do frame inteiro girando no tempo.
    color = hue_rotate(color, time * hue_speed * k_tau);
    return float4(saturate(color), 1.0);
}
