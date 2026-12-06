// Shader sky, modo cached: amostra o cubemap renderizado pelo amphs_ps_face
// (sky_entry.hlsli). Usado na troca do pixel shader do draw do ceu do jogo
// (entrada so SV_Position, casa com o VS do motor) e no caminho de tela do
// Present (postfx_vs). Rotacao e brilho entram aqui, nao no cubemap.
#include "sky_common.hlsli"

TextureCube amphs_cube : register(t0);
SamplerState amphs_linear : register(s0);

float4 main(float4 pos : SV_Position) : SV_Target
{
    if (amphs_masked(pos.xy)) return float4(0.0, 0.0, 0.0, 0.0);
    float3 d = amphs_rotate(amphs_view_dir(pos.xy));
    float3 c = amphs_cube.SampleLevel(amphs_linear, d, 0.0).rgb * amphs_sky.y;
    return float4(c, 1.0);
}
