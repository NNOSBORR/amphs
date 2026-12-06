// Shader sky, caminho de tela (fallback no Present, quando a layer de ceu do
// motor nao foi achada): poe o ceu HDR (t1, renderizado so nos pixels de ceu)
// por cima da imagem final onde a profundidade e' ceu e nao ha HUD.
// No caminho do motor o ceu entra no RT HDR da cena e o tonemap e' do jogo;
// aqui a imagem ja saiu do tonemap, entao o ceu passa por um tonemap proprio.
#include "postfx_depth.hlsli"

Texture2D scene : register(t0);      // copia do Present (antes de qualquer pass nosso)
Texture2D sky : register(t1);        // ceu HDR linear (sky_common: amphs_ps_live / cube)

cbuffer SkyCompositeCB : register(b0)
{
    float exposure, pad0, pad1, pad2;
};

float3 aces_fitted(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float3 linear_to_srgb(float3 c)
{
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1.0 / 2.4) - 0.055;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float4 src = scene.Load(int3(pos.xy, 0));
    if (!depth_available()) return src;
    if (!is_sky_depth(linear_depth(uv))) return src;
    if (hud_mask_dilated(scene, uv) > 0.5) return src;
    float3 hdr = sky.Load(int3(pos.xy, 0)).rgb * exposure;
    return float4(linear_to_srgb(aces_fitted(hdr)), src.a);
}
