// Flashlight (flashlight.cpp): cone de luz saindo da camera, no pass do meio
// do frame (RT HDR da cena, depois do opaco, antes dos translucidos; saida
// ADITIVA). Por pixel: posicao/normal reconstruidas da profundidade; dentro
// do cone (angulo entre a direcao olho->pixel e a frente da camera) a
// superficie ganha cor * albedo, com borda suave (smoothstep entre o cone
// interno e o externo), queda com a distancia e corte em 2x o alcance — nada
// de parede longe acesa. Na tela e um disco redondo em volta da mira, como a
// lanterna do primordial.
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"

Texture2D scene : register(t0);              // cor da cena (HDR) resolvida ate aqui
Texture2D<float> g_exposure : register(t2);  // log(exposicao) amortecida 1x1 (opcional)
SamplerState smp : register(s0);

cbuffer FlashCB : register(b0)
{
    float4 info;    // x has_exposure, y ganho, z cos(cone externo), w cos(cone interno)
    float4 color;   // rgb cor, w alcance (u)
    float4 origin;  // xyz origem do cone rel. ao olho (base right/up/fwd), w fade liga/desliga
};

float frame_exposure_now()
{
    float acc = 0.0, wsum = 0.0;
    [unroll] for (int y = 0; y < 4; ++y)
    [unroll] for (int x = 0; x < 5; ++x)
    {
        float2 q = float2((x + 0.5) / 5.0, (y + 0.5) / 4.0) * 0.8 + 0.1;
        if (is_sky_depth(linear_depth(q))) continue;
        acc += log(max(luma(scene.SampleLevel(smp, q, 0).rgb), 1e-4));
        wsum += 1.0;
    }
    return wsum > 0.0 ? exp(acc / wsum) : 0.0;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    if (origin.w <= 0.0 || !depth_available()) discard;
    float z = linear_depth(uv);
    if (is_sky_depth(z)) discard;

    float3 rel = rel_pos_from_depth(uv, z);
    float3 org = depth_right.xyz * origin.x + depth_up.xyz * origin.y + depth_forward.xyz * origin.z;
    float3 d = rel - org;
    float dist = length(d);
    float3 dir = d / max(dist, 1e-3);

    // eixo do cone converge no ponto que a mira bate (profundidade do centro
    // da tela): colado na parede a origem deslocada nao tira o disco da mira
    float zc = linear_depth(float2(0.5, 0.5));
    float3 axis = depth_forward.xyz;
    if (!is_sky_depth(zc))
    {
        float3 hit = rel_pos_from_depth(float2(0.5, 0.5), zc);
        axis = normalize(hit - org);
    }

    // cone: cheio ate o interno, some ate o externo
    float c = dot(dir, axis);
    float spot = smoothstep(info.z, info.w, c);
    if (spot <= 0.0) discard;

    // queda com a distancia (metade do brilho em ~0,6 x alcance) e corte duro
    // em 2 x alcance: parede muito longe nao acende
    float reach = color.w;
    float att = 1.0 / (1.0 + (dist * dist) / (reach * reach * 0.35));
    att *= saturate(1.0 - dist / (reach * 2.0));
    if (att <= 0.001) discard;

    float3 n = world_normal_at(uv, z);
    if (dot(n, n) < 0.5) n = -dir;
    // superficie de frente pega mais; wrap leve pra quina nao virar risco preto
    float ndl = saturate(dot(n, -dir) * 0.7 + 0.3);

    float3 src = scene.Load(int3(pos.xy, 0)).rgb;
    float ex = info.x > 0.5 ? exp(g_exposure.Load(int3(0, 0, 0))) : frame_exposure_now();
    ex = max(ex, 1e-4);
    // albedo estimado: cor da cena relativa a exposicao do frame
    float3 alb = saturate(src * 0.35 / ex);
    alb = max(alb, 0.04);   // superficie preta ainda pega um pouco

    float fade = viewmodel_fade(z) * origin.w;
    return float4(alb * color.rgb * (spot * att * ndl * info.y * ex) * fade, 0.0);
}
