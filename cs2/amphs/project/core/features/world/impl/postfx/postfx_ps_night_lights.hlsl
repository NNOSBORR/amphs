// Night lights (shader): as lampadas que NAO couberam nas 32 entradas de dlight
// do motor (night_lights.cpp). Roda NO MEIO DO FRAME (pass do postfx_depth,
// mesmo ponto da neve), no RT HDR da cena, depois do opaco e antes dos
// translucidos: tonemap/bloom/fog do jogo pegam por cima. Saida ADITIVA.
//
// Por pixel: posicao/normal reconstruidas da profundidade; por luz: queda
// suave ate o raio, N.L com wrap leve e sombra de contato em tela (marcha da
// superficie ate a luz na profundidade) — sem ela a luz atravessaria parede
// como a dlight do motor. Albedo ~ cor da cena / exposicao do frame (a cena
// a essa altura ja e' albedo * luz ambiente escura da noite), sem o tint do
// time of day (comp = 1/tint).
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"

Texture2D scene : register(t0);              // cor da cena (HDR) resolvida ate aqui
Texture2D<float> g_exposure : register(t2);  // log(exposicao) amortecida 1x1 (opcional)
SamplerState smp : register(s0);

#define MAX_LIGHTS 96

cbuffer NightCB : register(b0)
{
    float4 info;   // x count, y has_exposure, z gain, w albedo scale
    float4 comp;   // xyz 1/tint do mundo, w raio da sombra de contato (u)
    float4 glow;   // x ganho da emissao da lampada, yzw livre
    // [4i]   xyz pos da luz (mundo), w raio (0 = so emissao: a luz vem da dlight do motor)
    // [4i+1] rgb cor HDR rel. (sem fade), w forca da emissao (0..1, fade)
    // [4i+2] xyz centro da LUMINARIA, w raio da emissao (0 = sem corpo)
    // [4i+3] x fade da luz deste pass (cross-fade com a dlight), yzw livre
    float4 lights[MAX_LIGHTS * 4];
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

// 1 = caminho livre da superficie ate a luz (na tela). Pontos da marcha
// escondidos atras de geometria mais perto da camera = ocluido. Passos mais
// densos perto da superficie (sombra de quina/beiral).
float contact_shadow(float3 rel, float3 n, float3 light_rel, float z)
{
    float3 d = light_rel - rel;
    float len = length(d);
    float3 dir = d / max(len, 1e-3);
    float reach = min(len - 6.0, comp.w);
    if (reach <= 4.0) return 1.0;
    float3 start = rel + n * 1.5;
    [loop] for (int i = 1; i <= 10; ++i)
    {
        float t = reach * (i * i) / 100.0;
        float3 q = start + dir * t;
        float2 uv; float qz;
        if (!project_rel(q, uv, qz) || any(uv < 0.0) || any(uv > 1.0)) return 1.0;
        float sz = linear_depth(uv);
        if (is_sky_depth(sz)) continue;
        float behind = qz - sz;
        if (behind > max(3.0, qz * 0.012) && behind < max(48.0, qz * 0.08)) return 0.0;
    }
    return 1.0;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    int count = (int)info.x;
    if (count <= 0 || !depth_available()) discard;
    float z = linear_depth(uv);
    if (is_sky_depth(z)) discard;

    float3 rel = rel_pos_from_depth(uv, z);
    float3 n = world_normal_at(uv, z);
    if (dot(n, n) < 0.5) n = -normalize(rel);

    float3 acc = 0.0;
    float3 emit = 0.0;
    [loop] for (int i = 0; i < count; ++i)
    {
        float4 a = lights[i * 4];
        float4 b = lights[i * 4 + 1];
        float4 e = lights[i * 4 + 2];
        float fade_l = lights[i * 4 + 3].x;
        // Emissao: a propria luminaria acende de dentro pra fora (pixels do
        // corpo dela, esfera do tamanho dela; centro estoura, borda some). O
        // bloom do jogo faz o halo em volta; geometria na frente tapa sozinha.
        [branch] if (e.w > 0.0 && b.w > 0.0)
        {
            float3 dc = (e.xyz - depth_eye.xyz) - rel;
            float de2 = dot(dc, dc);
            [branch] if (de2 < e.w * e.w)
            {
                float k = 1.0 - sqrt(de2) / e.w;
                emit += b.rgb * (k * k * (3.0 - 2.0 * k)) * b.w;
            }
        }
        float3 light_rel = a.xyz - depth_eye.xyz;
        float3 d = light_rel - rel;
        float r = a.w;
        float dist2 = dot(d, d);
        [branch] if (r <= 0.0 || dist2 >= r * r) continue;
        float dist = sqrt(dist2);
        float3 l = d / max(dist, 1e-3);
        // Sem wrap: face de costas pra luz (o outro lado da parede) nao recebe nada.
        float ndl = saturate(dot(n, l));
        if (ndl <= 0.0) continue;
        // Queda: janela (1 - (d/r)^2)^2 vezes inverso do quadrado amortecido.
        float k = saturate(1.0 - dist2 / (r * r));
        // Perto da luz mais suave (0.12, era 0.05): menos "ponto quente" na
        // parede atras da lampada, a luz parece sair dela.
        float att = k * k / (1.0 + dist2 / (r * r * 0.12));
        float c = att * ndl;
        [branch] if (c < 0.002) continue;
        c *= contact_shadow(rel, n, light_rel, z);
        acc += b.rgb * (c * fade_l);
    }
    if (dot(acc, acc) + dot(emit, emit) <= 1e-8) discard;

    float3 src = scene.Load(int3(pos.xy, 0)).rgb;
    float ex = info.y > 0.5 ? exp(g_exposure.Load(int3(0, 0, 0))) : frame_exposure_now();
    ex = max(ex, 1e-4);
    // Albedo estimado: cor da cena sem o tint da noite, relativa a exposicao do frame.
    float3 alb = saturate(src * comp.xyz * info.w / ex);
    alb = max(alb, 0.04);   // superficie preta ainda pega um pouco (nao vira buraco)
    float fade = viewmodel_fade(z);
    // Corpo da lampada: metal/vidro claro pega mais (alb), mas nunca preto.
    float3 body = emit * (0.35 + 0.65 * saturate(alb * 2.0)) * ex * glow.x;
    return float4((alb * acc * ex * info.z + body) * fade, 0.0);
}
