// Shader sky: pontos de entrada compilados em runtime, DEPOIS do .hlsl do pack
// (que define EvaluateSky). Entrada so com SV_Position: o mesmo PS serve na
// troca do pixel shader do draw do ceu do jogo (VS do motor) e nos nossos
// passes de tela inteira (postfx_vs).

// Pack de material (amphs_materials): nao tem ceu; stub so pras entradas de
// ceu compilarem (nunca usadas com ele).
#ifdef AMPHS_MATERIAL_PACK
float3 EvaluateSky(float3 direction, float time) { return 0.0; }
#endif

// Ceu ao vivo: avaliado por pixel na camera deste frame.
float4 amphs_ps_live(float4 pos : SV_Position) : SV_Target
{
    if (amphs_masked(pos.xy)) return float4(0.0, 0.0, 0.0, 0.0);
    float3 dw = amphs_view_dir(pos.xy);
    float3 d = amphs_rotate(dw);
    // live sky com base em gradiente: o pack nem roda (branch dinamico)
    float3 c = 0.0;
    [branch] if (live_base.x < 0.5)
        c = amphs_colorize(amphs_sanitize(EvaluateSky(d, amphs_sky.x))) * amphs_sky.y;
    // camadas na direcao do MUNDO: rotation/tilt do pack nao arrastam nuvem/astro/estrelas
    c = amphs_sanitize(amphs_live_apply(c, dw));
    return float4(c, 1.0);
}

// Uma face do cubemap (modo cached). Sem rotacao nem brilho: os dois entram na
// amostragem, entao mexer neles nao exige re-renderizar o cubemap (a cor entra
// aqui e o hash do cubemap inclui a paleta).
float4 amphs_ps_face(float4 pos : SV_Position) : SV_Target
{
    float3 d = amphs_face_dir(pos.xy);
    return float4(amphs_colorize(amphs_sanitize(EvaluateSky(d, amphs_sky.x))), 1.0);
}

// Textura de material (shader_textures.cpp): o ceu numa textura 2:1 que emenda
// nos DOIS eixos (UV do modelo costuma repetir). u = longitude (volta inteira);
// v vai do horizonte quase ao zenite e volta (espelho), entao as bordas de
// cima e de baixo sao o mesmo horizonte. Comprimido pra 0..1 (vira albedo):
// 1 - exp(-c * exposicao), exposicao por ceu em amphs_sky.y.
float4 amphs_ps_tex(float4 pos : SV_Position) : SV_Target
{
    float2 uv = pos.xy * amphs_vp.zw;
#ifdef AMPHS_MATERIAL_PACK
    // Material: cor direto da UV (ja 0..1); exposicao vira ganho linear.
    float4 m = EvaluateMaterial(uv, amphs_sky.x);
    float3 mc = amphs_colorize(amphs_sanitize(m.rgb));
    return float4(saturate(mc * amphs_sky.y), saturate(m.a));
#else
    float lon = (uv.x * 2.0 - 1.0) * 3.14159265;
    float lat = (1.0 - abs(uv.y * 2.0 - 1.0)) * 1.3;   // 0 no horizonte, ~75 graus no meio
    float cl = cos(lat);
    float3 d = float3(cl * cos(lon), cl * sin(lon), sin(lat));
    float3 c = amphs_colorize(amphs_sanitize(EvaluateSky(d, amphs_sky.x)));
    return float4(1.0 - exp(-c * amphs_sky.y), 1.0);
#endif
}
