// Color grading (procedural, sem LUT) + film grain + vinheta, tudo num pass
// so (o sharpen CAS mudou pro modo grafico, postfx_ps_gfx). Cada bloco liga pelo seu flag no cbuffer.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer GradeCB : register(b0) {
    float exposure; float contrast; float saturation; float temperature;   // grade
    float tint; float shadows; float highlights; float split;              // grade
    float glow; float preset_grain; float grade_on; float pad_grade;       // grade
    float grain_amount; float grain_size; float grain_time; float grain_on;
    float vig_strength; float vig_radius; float vig_softness; float vig_on;
    float vig_r; float vig_g; float vig_b; float time;
    float texel_x; float texel_y; float pad0; float pad1;
};
float3 sample_rgb(float2 uv) { return scene.Sample(smp, saturate(uv)).rgb; }
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float4 base = scene.Sample(smp, uv);
    float3 c = base.rgb;
    float2 texel = float2(texel_x, texel_y);
    float aspect = texel_y / max(texel_x, 1e-6);

    if (grade_on > 0.5) {
        c *= exp2(exposure);
        // Temperatura (quente = +R -B) e tint (verde / magenta).
        c.r *= 1.0 + 0.22 * temperature;
        c.b *= 1.0 - 0.22 * temperature;
        c.g *= 1.0 + 0.15 * tint;
        float l = luma(c);
        // Sombras: positivo levanta o preto (fade), negativo esmaga.
        c += shadows * 0.25 * (1.0 - smoothstep(0.0, 0.5, l));
        // Highlights: negativo = rolloff suave, positivo = estoura.
        c *= 1.0 + highlights * 0.4 * smoothstep(0.4, 1.0, l);
        // Contraste linear + S-curve quando > 1.
        c = (c - 0.5) * contrast + 0.5;
        c = lerp(c, c * c * (3.0 - 2.0 * c), saturate(contrast - 1.0) * 0.6);
        l = luma(c);
        c = lerp(l.xxx, c, saturation);
        // Split toning: sombra teal, luz laranja.
        float hi = smoothstep(0.2, 0.8, l);
        c += split * lerp(float3(-0.07, 0.03, 0.09), float3(0.11, 0.03, -0.09), hi);
        // Glow suave: 5 taps largos so do que passa de 0.6.
        if (glow > 0.0) {
            float2 o = texel * 8.0;
            float3 g = max(c - 0.6, 0.0);
            g += max(sample_rgb(uv + float2( o.x,  o.y)) - 0.6, 0.0);
            g += max(sample_rgb(uv + float2(-o.x,  o.y)) - 0.6, 0.0);
            g += max(sample_rgb(uv + float2( o.x, -o.y)) - 0.6, 0.0);
            g += max(sample_rgb(uv + float2(-o.x, -o.y)) - 0.6, 0.0);
            c += g * 0.2 * glow * 1.5;
        }
        if (preset_grain > 0.0)
            c += grain(pos.xy, 1.5, time) * preset_grain;
    }

    // Film grain: menos nas altas luzes, como negativo.
    if (grain_on > 0.5 && grain_amount > 0.0) {
        float g = grain(pos.xy, grain_size, grain_time) * grain_amount * 0.5;
        c += g * (1.0 - luma(saturate(c)) * 0.6);
    }

    if (vig_on > 0.5) {
        float m = vignette_mask(corner_radius(uv, aspect), vig_radius, vig_softness);
        c = lerp(c, float3(vig_r, vig_g, vig_b), vig_strength * (1.0 - m));
    }
    return float4(saturate(c), base.a);
}
