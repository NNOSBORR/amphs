// Graphics enhancer, passes 2/3 e 3/3 — blur gaussiano separavel em meia
// resolucao (9 taps discretos via 5 taps bilineares). Borra rgba inteiro:
// bloom (rgb) e luma local da clarity (a) saem do mesmo par de passes.
Texture2D tex : register(t0);
SamplerState smp : register(s0);
cbuffer GfxBlurCB : register(b0) {
    float dir_x; float dir_y; float pad0; float pad1;   // texel meia-res * spread, no eixo do passe
};
static const float k_w0 = 0.2270270270;
static const float k_w1 = 0.3162162162;
static const float k_w2 = 0.0702702703;
static const float k_o1 = 1.3846153846;
static const float k_o2 = 3.2307692308;
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float2 d = float2(dir_x, dir_y);
    float4 c = tex.Sample(smp, uv) * k_w0;
    c += (tex.Sample(smp, uv + d * k_o1) + tex.Sample(smp, uv - d * k_o1)) * k_w1;
    c += (tex.Sample(smp, uv + d * k_o2) + tex.Sample(smp, uv - d * k_o2)) * k_w2;
    return c;
}
