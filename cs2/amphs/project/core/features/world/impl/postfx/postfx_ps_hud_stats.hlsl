// Estatistica da mascara de HUD numa grade pequena (lida na CPU de forma
// assincrona, postfx_depth.cpp). Cada texel cobre um bloco da tela com 4x4
// amostras. Copias pre-HUD 0/1/2 = depois da 1a/2a/3a escrita no alvo.
//   r = fracao de pixels que a escrita 2 mudou (copia 1 vs 0)
//   g = fracao que a escrita 3 mudou (copia 2 vs 1)
//   b = fracao em que o quadro final difere da copia em uso (UI na tela)
// Escrita que muda ~a tela toda = passe de cena (tonemap/pos), nao HUD: a
// copia depois dela passa a ser a referencia.
Texture2D present : register(t0);
Texture2D ref0 : register(t1);
Texture2D ref1 : register(t2);
Texture2D ref2 : register(t3);
SamplerState smp_point : register(s0);

cbuffer StatsCB : register(b0)
{
    float grid_w, grid_h, valid1, valid2;
    float sel, pad0, pad1, pad2;
};

float differs(float3 a, float3 b)
{
    float3 d = abs(a - b);
    return max(d.r, max(d.g, d.b)) > 1.5 / 255.0 ? 1.0 : 0.0;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float2 cell = floor(pos.xy);
    float3 acc = 0.0;
    int s = (int)(sel + 0.5);
    [unroll] for (int y = 0; y < 4; ++y)
    [unroll] for (int x = 0; x < 4; ++x)
    {
        float2 q = (cell + (float2(x, y) + 0.5) / 4.0) / float2(grid_w, grid_h);
        float3 f = present.SampleLevel(smp_point, q, 0).rgb;
        float3 a = ref0.SampleLevel(smp_point, q, 0).rgb;
        float3 b = ref1.SampleLevel(smp_point, q, 0).rgb;
        float3 c = ref2.SampleLevel(smp_point, q, 0).rgb;
        acc.r += valid1 > 0.5 ? differs(b, a) : 0.0;
        acc.g += valid2 > 0.5 ? differs(c, b) : 0.0;
        acc.b += differs(f, s == 2 ? c : (s == 1 ? b : a));
    }
    return float4(acc / 16.0, 1.0);
}
