// Mascara "so mundo" do motion blur e da aberracao cromatica (R8, full-res):
// 1 = cena 3D, 0 = HUD/Panorama ou viewmodel (mao/arma). HUD = difere da copia
// pre-HUD (dilatada 2 px); viewmodel = profundidade abaixo do corte (dilatado
// 2 px pra borda antialiasada da mao nao arrastar). Precisa de
// postfx_depth::bind( ) (t4/t5/s1/b1). t0 = cor crua do Present.
#include "postfx_depth.hlsli"
Texture2D tex_present : register(t0);

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float hud = hud_mask_dilated(tex_present, uv);
    float vm = 1.0;
    if (depth_available()) {
        float2 t = depth_screen.xy * 2.0;
        [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
            vm = min(vm, viewmodel_fade(linear_depth(uv + float2(x, y) * t)));
    }
    return (1.0 - hud) * vm;
}
