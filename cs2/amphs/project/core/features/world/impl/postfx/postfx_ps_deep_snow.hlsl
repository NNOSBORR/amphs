// Deep snow: PS da malha. A luz vem da CENA embaixo do pixel (copia resolvida
// ate este ponto do frame): o chao que a neve cobre ja carrega sol, sombra dos
// predios e luz local; neve = albedo * essa luz sem a textura (maximo local),
// presa entre piso e teto pela exposicao media do frame (igual object snow).
// Silhueta contra o ceu / fundo distante: luz ambiente pela exposicao.
// Saida alfa = cobertura (alpha-to-coverage no MSAA: neve fina vira manchas).
#include "postfx_common.hlsli"
#include "postfx_depth.hlsli"
#include "postfx_surface.hlsli"
#include "postfx_deep_snow.hlsli"
#include "postfx_snow_shared.hlsli"

Texture2D scene : register(t0);
SamplerState smp : register(s0);

// Media geometrica da luma numa grade 5x4 fixa, sem ceu (reserva).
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

// Exposicao amortecida no tempo (RT 1x1) quando existe; senao a do frame.
float frame_exposure()
{
    float ex;
    [branch] if (ds_flags.x > 0.5) ex = smoothed_exposure();
    else ex = frame_exposure_now();
    return ex;
}

// Luz sem o desenho da textura: maximo da luma em volta (3 e 7 px) entre os
// pixels da mesma faixa de profundidade do pixel de baixo.
float local_light(float2 uv, float z, float l)
{
    float2 t = depth_screen.xy;
    float lim = z * 0.04 + 4.0;
    float m = l;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float ang = i * 0.785398 + 0.39;
        float r = (i & 1) ? 7.0 : 3.0;
        float2 q = uv + float2(cos(ang), sin(ang)) * r * t;
        if (abs(linear_depth(q) - z) > lim) continue;
        m = max(m, luma(scene.SampleLevel(smp, q, 0).rgb));
    }
    return lerp(l, m, 0.75);
}

float4 main(deep_snow_v2p i) : SV_Target
{
    float2 uv = i.pos.xy * depth_screen.xy;
    float3 rel = i.wp - ds_eye.xyz;
    float dist = length(rel);
    float zs = dot(rel, depth_forward.xyz);           // distancia linear da neve
    float thick = i.dat.y;
    float lip = i.dat.z;

    // Cobertura: neve fina (poeira) rala em manchas; fim do raio da malha some
    // aos poucos (sem degrau quando o tile seguinte chega).
    float a = saturate(thick * 1.4);
    float dust = saturate(ds_fog_color.w);
    if (dust > 0.0)
    {
        float patches = fbm3(i.wp.xy / 90.0) + value_noise(i.wp.xy / 11.0) * 0.25;
        a *= lerp(1.0, smoothstep(0.42, 0.62, patches + thick * 0.15), dust);
    }
    a *= 1.0 - smoothstep(ds_misc.w - 600.0, ds_misc.w, length(rel.xy));
    if (a <= 0.01) discard;

    // ── luz ──
    float zu = linear_depth(uv);
    float3 under = scene.SampleLevel(smp, uv, 0).rgb;
    float ex = frame_exposure();
    float base = ex > 0.0 ? ex : max(luma(under), 0.02);
    // Pixel de baixo e' a superficie que a neve cobre (ou a parede logo atras
    // da beirada): usa a luz dele. Ceu / fundo longe: ambiente.
    // 10-11 (print cinza): MESMA luz da neve pintada (object snow) — sem isso a
    // malha saia cinza/chapada do lado da pintura branca. Piso 1.2x exposicao:
    // neve na sombra continua clara (ceu). Beirada vista de lado pega a face da
    // parede embaixo (escura): o piso segura.
    bool same = !is_sky_depth(zu) && abs(zu - zs) < max(40.0, zs * 0.06);
    // Escala HDR (10-11, "ainda e cinza"): cinza medio da tela ~1x exposicao;
    // branco depois do tonemap do CS2 ~5x. Neve: sombra ~3.4x, sol ate ~7x.
    // 10-11 (2a): prender em [3x, 7x] a media da TELA do frame fazia a neve
    // "corrigir" sozinha ao girar a camera. A exposicao agora sobe na hora e
    // desce devagar (postfx_ps_exposure, 11-13): sair do escuro pro claro nao
    // deixa a neve cinza esperando a media subir.
    // 11-13 ("fica cinza quando ta 3D"): a luz local herdava o albedo do piso
    // cru embaixo da malha. Piso proprio da neve em snow_light (snow_shared).
    float e, rel_light;
    if (ex > 0.0)
    {
        if (same) e = snow_light(local_light(uv, zu, luma(under)), ex, ds_eye.w, rel_light);
        else { e = ex * 4.4; rel_light = 0.4; }   // beirada contra ceu / fundo longe
    }
    else { e = base * 4.5; rel_light = 1.0; }

    // ── forma ── relevo fino de neve fofa (ruido no mundo) sobre a normal da malha.
    float3 n = normalize(i.n);
    float near_detail = 1.0 - smoothstep(400.0, 1800.0, dist);
    float2 g = float2(value_noise(i.wp.xy / 5.0 + i.wp.z * 0.07) - 0.5, value_noise(i.wp.yx / 5.0 + 13.1) - 0.5);
    n = normalize(n + float3(g * 0.30 * near_detail, 0.0));
    float up = saturate(n.z);
    // So o suficiente pra ler o volume: topo 1.0, lado ~0.90, embaixo ~0.86
    // (era 0.78 x AO 0.86 x tom frio = lateral em ~58%, lida como cinza).
    float shade = lerp(0.86, 1.0, saturate(n.z * 0.6 + 0.4));
    shade *= lerp(0.92, 1.0, i.dat.x);
    shade *= 1.0 + (fbm3(i.wp.xy / 14.0) - 0.5) * 0.08 * near_detail;

    float3 col = ds_color.rgb * e * shade;
    // Sombra AZULADA, nao cinza: tira vermelho/verde e sobe o azul, sem perder
    // valor (o volume se le pela cor, nao por escurecer).
    col *= lerp(float3(0.88, 0.95, 1.08), 1.0.xxx, saturate(rel_light + up * 0.25));

    // Brilho: celulas de ~1.6 u, cintila com o angulo, so perto e no claro.
    float3 cell = floor(i.wp / 1.6);
    float h = hash12(cell.xy + cell.z * 37.17);
    float3 vdir = rel / max(dist, 1e-3);
    float tw = frac(h * 57.3 + dot(vdir, float3(13.1, 7.7, 5.3)) * 2.0 + ds_depth.w * 0.15);
    float spark = step(0.986, h) * smoothstep(0.7, 1.0, tw) * (1.0 - smoothstep(250.0, 900.0, dist)) * saturate(ds_depth.z);
    col += spark * e * 1.5 * saturate(rel_light * 1.5) * up;

    // Sem nevoa propria (10-11): a pintura do object snow nao tem, e a mistura
    // deixava a malha acinzentada ao lado dela.
    return float4(col, a);
}
