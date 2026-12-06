// Deep snow: VS da malha. Projecao = mesma matriz mundo->clip do jogo (linhas
// 0,1,3) e z = A*w + B, que e' exatamente o modelo de profundidade calibrado
// do postfx_depth (d = A + B/w). Assim o depth test contra o DSV da cena bate.
#include "postfx_deep_snow.hlsli"

struct vs_in
{
    float3 pos : POSITION;
    float4 nrm : NORMAL;       // snorm8: xyz normal
    float4 dat : TEXCOORD0;    // unorm8: ao, espessura/32, beirada, semente
};

deep_snow_v2p main(vs_in i)
{
    deep_snow_v2p o;
    float4 p = float4(i.pos, 1.0);
    float w = dot(ds_row3, p);
    o.pos = float4(dot(ds_row0, p), dot(ds_row1, p), ds_depth.x * w + ds_depth.y, w);
    o.wp = i.pos;
    o.n = i.nrm.xyz;
    o.dat = float4(i.dat.x, i.dat.y * 32.0, i.dat.z, i.dat.w);
    return o;
}
