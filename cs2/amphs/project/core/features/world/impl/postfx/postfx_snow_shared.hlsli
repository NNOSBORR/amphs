// Compartilhado pelos passes de neve no meio do frame (object snow, deep snow).
// t2 = log(exposicao) suavizada (RT 1x1, postfx_ps_exposure), t3 = mapa de teto
// (deep_snow.cpp: altura do 1o hit de cima, 8 u/texel, wrap 2048).
// Precisa de postfx_common.hlsli antes.
#ifndef POSTFX_SNOW_SHARED_HLSLI
#define POSTFX_SNOW_SHARED_HLSLI

Texture2D<float> g_snow_exposure : register(t2);
Texture2D<float> g_snow_sky_map : register(t3);

// Exposicao amortecida no tempo (> 0). Chamar so com o RT 1x1 valido.
float smoothed_exposure() { return exp(g_snow_exposure.Load(int3(0, 0, 0))); }

// Luz da neve em escala HDR (11-13, "neve 3D cinza"). ex = exposicao (cinza
// medio da cena); branco depois do tonemap do CS2 ~5x ex.
// `local` = luz do lugar lida da superficie de baixo (maximo local, sem o
// desenho da textura) — mas ela carrega o ALBEDO do piso: asfalto / terra /
// grama escura no sol devolviam ~0.5x ex e a neve saia em ~2.5x = cinza, do
// lado da neve em areia clara saindo branca. Com a neve funda ligada o material
// branco do chao sai (surface_weather), entao a malha via sempre o piso cru.
// Agora a neve tem PISO proprio: 3.4x (lugar escuro/sombra) .. 4.6x (lugar
// claro); a luz local so empurra dali pra cima, ate 7x (sol em piso claro).
// rel_light: 0 no piso (sombra, tom azulado) .. 1 no sol.
float snow_light(float local, float ex, float gain, out float rel_light)
{
    float inv = 1.0 / max(ex, 1e-6);
    float lit = smoothstep(0.25, 1.5, local * inv);
    float e = max(local * gain + ex * 1.2, ex * lerp(3.4, 4.6, lit));
    e = min(e, ex * 7.0);
    rel_light = saturate((e * inv - 3.4) / 2.4);
    return e;
}

// Ceu aberto em cima do ponto do mundo: 1 aberto, 0 coberto, -1 desconhecido
// (tile ainda nao tracado / fora do raio). Celula mais proxima (8 u).
float sky_map_open(float3 wp)
{
    int2 c = (int2)floor(wp.xy / 8.0);
    float top = g_snow_sky_map.Load(int3(c.x & 2047, c.y & 2047, 0));
    if (top > 1.0e37) return -1.0;
    if (top < -1.0e37) return 1.0;
    // Topo da propria superficie (chao, tampa, telhado) bate com o 1o hit;
    // embaixo de teto/toldo/marquise fica bem abaixo dele.
    return wp.z >= top - 6.0 ? 1.0 : 0.0;
}

#endif
