// Exposicao da cena SUAVIZADA no tempo (10-11). Antes cada pixel de neve
// recalculava a media da tela no proprio frame: virar a camera pra parede
// clara/escura mudava o brilho da neve na hora (pisca cinza/branco). Agora
// 1 pass por frame escreve log(exposicao) num RT 1x1 R16F com mistura
// BLEND_FACTOR (k = 1 - exp(-dt/tau)): a neve le o valor ja amortecido.
// 11-13: o mesmo PS roda 2x por frame no mesmo RT — (1) mistura lenta (tau
// 4 s, a exposicao DESCE devagar) e (2) BLEND_OP_MAX (SOBE na hora). Sair de um
// lugar escuro pro claro nao deixa mais a neve cinza esperando a media subir.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"

Texture2D scene : register(t0);
SamplerState smp : register(s0);

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    // Grade 8x6 (mais estavel que 5x4), sem ceu, sem a borda da tela.
    float acc = 0.0, wsum = 0.0;
    [unroll] for (int y = 0; y < 6; ++y)
    [unroll] for (int x = 0; x < 8; ++x)
    {
        float2 q = float2((x + 0.5) / 8.0, (y + 0.5) / 6.0) * 0.84 + 0.08;
        if (is_sky_depth(linear_depth(q))) continue;
        acc += log(max(luma(scene.SampleLevel(smp, q, 0).rgb), 1e-4));
        wsum += 1.0;
    }
    if (wsum < 4.0) discard;   // quase tudo ceu: mantem o valor anterior
    return float4(acc / wsum, 0.0, 0.0, 1.0);
}
