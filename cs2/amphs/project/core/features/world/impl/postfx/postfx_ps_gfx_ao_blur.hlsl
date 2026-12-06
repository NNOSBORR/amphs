// Graphics enhancer — blur bilateral do SSAO (meia resolucao, separavel, 9
// taps). Peso gaussiano * semelhanca de profundidade: nao borra AO de um
// objeto pro fundo atras dele. Precisa de postfx_depth::bind( ).
#include "postfx_depth.hlsli"
Texture2D ao_tex : register(t0);
SamplerState smp : register(s0);
cbuffer AoBlurCB : register(b0) {
    float dir_x; float dir_y; float pad0; float pad1;   // 1 texel meia-res no eixo do passe
};
static const float k_w[5] = { 0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541, 0.0162162162 };
// Profundidade do texel full-res sob o centro meia-res (mesmo snap do gfx_ao).
float depth_at(float2 uv) { return linear_depth((floor(uv * depth_screen.zw) + 0.5) * depth_screen.xy); }
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float zc = depth_at(uv);
    float c = ao_tex.SampleLevel(smp, uv, 0).r;
    if (is_sky_depth(zc)) return c;
    float2 d = float2(dir_x, dir_y);
    float tol = zc * 0.04 + 1.0;
    float sum = c * k_w[0], wsum = k_w[0];
    [unroll] for (int i = 1; i < 5; ++i) {
        [unroll] for (int s = -1; s <= 1; s += 2) {
            float2 suv = uv + d * (i * s);
            float w = k_w[i] * exp(-abs(depth_at(suv) - zc) / tol);
            sum += ao_tex.SampleLevel(smp, suv, 0).r * w;
            wsum += w;
        }
    }
    return sum / wsum;
}
