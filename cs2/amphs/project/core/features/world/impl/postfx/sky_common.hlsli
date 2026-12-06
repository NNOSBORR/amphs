// Shader sky (sky_shader.cpp): constantes e geometria compartilhadas pelo
// prelude compilado em runtime (packs .hlsl) e pelos passes pre-compilados
// (postfx_ps_sky_cube / postfx_ps_sky_composite). Espelho exato do
// sky_constants em sky_shader.cpp — manter os dois em sincronia.
//
// Convencoes: direcao normalizada no mundo, Z pra cima (Source == Starline).
// Saida em RGB linear HDR (a exposicao/tonemap do jogo vem depois).
#ifndef SKY_COMMON_HLSLI
#define SKY_COMMON_HLSLI

cbuffer AmphsSkyCB : register(b0)
{
    float4 amphs_param[2];  // Param(0..7)
    float4 Primary;         // paleta (rgb linear)
    float4 Secondary;
    float4 Frame;           // x,y resolucao de detalhe (px por face), z 1/res, w quadro
    float4 amphs_sky;       // x tempo (s), y brilho, z 1 = so pixels de ceu (t4), w ceu a partir de (unidades)
    float4 amphs_vp;        // xy canto do viewport (px), zw 1/tamanho do viewport
    float4 amphs_ray_c;     // raio no mundo no centro da tela (ndc 0,0)
    float4 amphs_ray_x;     // + por unidade de ndc x
    float4 amphs_ray_y;     // + por unidade de ndc y (y pra cima)
    float4 amphs_rot0;      // linhas da rotacao do menu (rotation/tilt/spin)
    float4 amphs_rot1;
    float4 amphs_rot2;
    float4 amphs_face;      // x face do cubemap (0..5), y 1/lado da face

    // Live sky (sky_prelude.hlsli amphs_live_apply; so amphs_ps_live). Tudo zero = desligado.
    float4 live_base;       // x 1 = base e' o gradiente (ignora o pack), y 1 = camadas ligadas
    float4 live_top;        // rgb gradiente no zenite (linear)
    float4 live_bottom;     // rgb gradiente no horizonte
    float4 live_cloud;      // x cobertura (0 = off), y 1/tamanho, zw deslocamento do vento (acumulado)
    float4 live_cloud_col;  // rgb cor, w opacidade
    float4 live_cloud2;     // x suavidade, y brilho, z fade no horizonte, w evolucao (acumulada)
    float4 live_storm;      // x relampagos/s (0 = off), y forca do flash, z tempo real (s), w escurecer (0 = sem storm)
    float4 live_misc;       // x 1 = raios visiveis, y estilo das nuvens, z direcao do vento (rad), w cobertura extra da storm
    float4 live_orb;        // xyz direcao, w raio angular (rad, 0 = off)
    float4 live_orb_col;    // rgb cor * brilho, w glow
    float4 live_orb2;       // x estilo (0 sol, 1 lua, 2 planeta com anel), y fase da lua
    float4 live_aurora;     // x forca (0 = off), y tempo (acumulado), z altura, w ondulacao
    float4 live_aurora_a;   // rgb cor de baixo
    float4 live_aurora_b;   // rgb cor de cima
    float4 live_fx;         // x estrelas cadentes/s, y estrelas extras, z brilho do horizonte, w arco-iris
    float4 live_fx_col;     // rgb cor do horizonte, w nevoa
};

// Profundidade linear do postfx_depth (so no caminho de fallback do Present).
Texture2D<float> amphs_depth : register(t4);

// true = pixel deve ser pulado (geometria na frente do ceu).
bool amphs_masked(float2 px)
{
    bool masked = false;
    [branch] if (amphs_sky.z > 0.5)
        masked = amphs_depth.Load(int3(px, 0)) < amphs_sky.w;
    return masked;
}

// Direcao no mundo do pixel (SV_Position) com a camera deste frame.
float3 amphs_view_dir(float2 px)
{
    float2 uv = (px - amphs_vp.xy) * amphs_vp.zw;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return normalize(amphs_ray_c.xyz + amphs_ray_x.xyz * ndc.x + amphs_ray_y.xyz * ndc.y);
}

float3 amphs_rotate(float3 d)
{
    return normalize(float3(dot(amphs_rot0.xyz, d), dot(amphs_rot1.xyz, d), dot(amphs_rot2.xyz, d)));
}

// Face do cubemap (ordem D3D +X -X +Y -Y +Z -Z) -> direcao. Mesma convencao do
// TextureCube::Sample, entao amostrar com a direcao do mundo devolve o texel.
float3 amphs_face_dir(float2 px)
{
    float2 st = px * amphs_face.y * 2.0 - 1.0;
    float u = st.x, v = st.y;
    int f = (int)amphs_face.x;
    float3 d;
    if (f == 0)      d = float3( 1.0, -v, -u);
    else if (f == 1) d = float3(-1.0, -v,  u);
    else if (f == 2) d = float3( u,  1.0,  v);
    else if (f == 3) d = float3( u, -1.0, -v);
    else if (f == 4) d = float3( u, -v,  1.0);
    else             d = float3(-u, -v, -1.0);
    return normalize(d);
}

// Cores do menu em qualquer pack (a maioria dos ceus tem cor fixa e nao usa
// Palette): partes claras puxam pra Primary, escuras pra Secondary, mantendo
// o brilho do pixel. Branco/branco = ceu original.
float3 amphs_colorize(float3 c)
{
    const float3 lum = float3(0.2126, 0.7152, 0.0722);
    float l = dot(c, lum);
    float3 t = lerp(Secondary.rgb, Primary.rgb, l / (l + 0.25));
    float tl = dot(t, lum);
    return tl > 1e-4 ? c * (t / tl) : c * t;
}

// NaN/inf viram 0 (um NaN no RT HDR contamina bloom/exposicao do frame todo).
// Pelos bits: o otimizador do fxc assume IEEE "rapido" e apaga isnan()/isinf().
float3 amphs_sanitize(float3 c)
{
    uint3 e = asuint(c) & 0x7F800000u;
    if (any(e == 0x7F800000u)) return 0.0;
    return clamp(c, 0.0, 60000.0);
}

#endif
