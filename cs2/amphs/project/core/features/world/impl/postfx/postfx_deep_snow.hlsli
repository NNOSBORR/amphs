// Deep snow (deep_snow.cpp): malha 3D de neve desenhada NO MEIO do frame, no
// RT HDR da cena com o DSV da cena (depth test + escrita), antes dos
// translucidos. Constantes compartilhadas pelo VS e pelo PS (b0). Espelha
// deep_snow_cb em deep_snow.cpp.
#ifndef POSTFX_DEEP_SNOW_HLSLI
#define POSTFX_DEEP_SNOW_HLSLI

cbuffer DeepSnowCB : register(b0)
{
    float4 ds_row0;       // clip x = dot(row0, float4(p, 1))  (mundo absoluto)
    float4 ds_row1;       // clip y
    float4 ds_row3;       // clip w
    float4 ds_depth;      // x A, y B (d = A + B/w, faixa do viewport embutida), z sparkle, w tempo (s)
    float4 ds_eye;        // xyz olho, w ganho HDR sobre a luz local
    float4 ds_color;      // cor da neve (linear-ish, 0..1)
    float4 ds_misc;       // x teto do ganho, y nevoa (densidade), z nevoa (distancia), w raio da malha (fade)
    float4 ds_fog_color;  // rgb nevoa, w poeira (0..1: neve fina rala em manchas)
    float4 ds_flags;      // x exposicao suavizada valida (t2)
};

struct deep_snow_v2p
{
    float4 pos : SV_POSITION;
    float3 wp : TEXCOORD0;     // mundo absoluto
    float3 n : TEXCOORD1;      // normal da malha
    float4 dat : TEXCOORD2;    // x ao, y espessura (u), z beirada (0/1), w semente
};

#endif
