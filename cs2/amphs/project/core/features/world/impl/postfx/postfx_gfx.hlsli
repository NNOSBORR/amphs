// Pesos do SSAO do modo grafico (postfx_ps_gfx_ao / _ao_blur / postfx_ps_gfx).
// Inclui depois de postfx_depth.hlsli.
#ifndef POSTFX_GFX_HLSLI
#define POSTFX_GFX_HLSLI

// Peso por proximidade da camera, 0..1. NADA de corte duro em profundidade:
// num chao plano, profundidade constante = linha horizontal, entao qualquer
// limiar vira uma linha de tom atravessando o chao (bug em jogo 10-07). A
// rampa larga (0.5x..3x o corte do viewmodel = ~15..90 u) cobre:
//  - camada foreground do postfx_depth (z = 1, viewmodel com clear proprio): 0;
//  - viewmodel no mesmo depth do mundo (CS2: fg=0 no log), ~5..25 u: ~0;
//  - chao perto do pe olhando pra baixo (>= ~56 u em pe): AO parcial, suave.
float ao_near_weight(float z)
{
    return smoothstep(depth_misc.y * 0.5, depth_misc.y * 3.0, z);
}

#endif
