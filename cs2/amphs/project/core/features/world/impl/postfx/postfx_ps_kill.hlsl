// Kill shockwave: anel de distorcao saindo do inimigo morto (com split
// cromatico na frente da onda) + mundo dessaturado por um instante. A mascara
// (capsulas entre os ossos projetados) mantem o inimigo colorido.
// Distancias em "aspect space": uv * (aspect, 1) — o anel sai redondo.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer KillCB : register(b0) {
    float center_x; float center_y; float progress; float wave_strength;  // progress 0..1
    float wave_on; float desat; float aspect; float segment_count;        // desat ja com envelope
    float keep_enemy; float wave_radius; float pad0; float pad1;
    float4 tint;                                                          // rgb + brilho do anel
    float4 segs[16];                                                      // a.xy, b.xy em uv
    float4 radii[4];                                                      // raio por segmento (uv-y)
};

float seg_dist(float2 p, float2 a, float2 b)
{
    float2 pa = p - a, ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-8));
    return length(pa - ba * h);
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float2 sc = float2(aspect, 1.0);
    float2 p = uv * sc;
    float2 d = p - float2(center_x, center_y) * sc;
    float dist = length(d);
    float2 dir = dist > 1e-5 ? d / dist : float2(0.0, 0.0);

    // Anel: expande com ease-out suave e some devagar — antes saia da tela
    // em ~0.3 s e mal dava pra ver. Um eco atras (60%) da sensacao de onda.
    float t = saturate(progress);
    float fade = pow(1.0 - t, 0.7) * wave_on;
    float r = wave_radius * (1.0 - pow(1.0 - t, 1.6));
    float width = 0.045 + 0.08 * t;
    float x = (dist - r) / width;
    float ring = exp(-x * x) * fade;
    float r2 = r * 0.6;
    float x2 = (dist - r2) / (width * 0.8);
    float ring2 = exp(-x2 * x2) * fade * 0.45;
    // Halo largo em volta da frente (brilho, nao distorce).
    float xh = (dist - r) / (width * 3.0);
    float halo = exp(-xh * xh) * fade * 0.35;
    // Flash no ponto da morte nos primeiros ~25%.
    float flash = exp(-dist * dist / 0.004) * (1.0 - smoothstep(0.0, 0.25, t)) * wave_on;

    // Amostra "de dentro" do anel: o conteudo parece empurrado pra fora.
    float push = ring + ring2 * 0.6;
    float2 off = dir * push * wave_strength * 0.09 / sc;
    float3 col;
    col.r = scene.Sample(smp, saturate(uv - off * 1.5)).r;
    col.g = scene.Sample(smp, saturate(uv - off)).g;
    col.b = scene.Sample(smp, saturate(uv - off * 0.5)).b;
    // Mascara do inimigo: uniao das capsulas, borda suave.
    float m = 0.0;
    [unroll] for (int i = 0; i < 16; ++i) {
        float rad = radii[i / 4][i % 4];
        float sd = seg_dist(p, segs[i].xy * sc, segs[i].zw * sc);
        float inside = 1.0 - smoothstep(rad * 0.8, rad * 1.2, sd);
        m = max(m, inside * step((float)i + 0.5, segment_count));
    }
    m *= keep_enemy;

    // Mundo cinza levemente frio e escurecido; o inimigo ganha um realce.
    float g = luma(col);
    float3 gray = lerp(float3(g, g, g), g * float3(0.92, 0.96, 1.08), 0.5) * 0.94;
    float amount = desat * (1.0 - m);
    float3 outc = lerp(col, gray, amount);
    outc += col * m * desat * 0.15;
    // Brilho do anel depois do cinza: a onda fica na cor escolhida.
    float glow = (ring * 1.1 + ring2 * 0.7 + halo + flash * 1.5) * tint.a * saturate(wave_strength * 0.6 + 0.4);
    outc += tint.rgb * glow;
    return float4(outc, 1.0);
}
