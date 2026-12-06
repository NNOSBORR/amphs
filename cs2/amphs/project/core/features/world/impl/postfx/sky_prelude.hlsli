// Shader sky: API dos packs de ceu (formato Starline: EvaluateSky(direction,
// time) com Param/Palette/Primary/Secondary/Frame e os helpers abaixo).
// Implementacao propria do amphs — so os nomes/contrato batem com o formato,
// pra pack escrito pra la rodar aqui sem edicao. Vai na frente do .hlsl do
// pack na compilacao em runtime (sky_shader.cpp), depois do sky_common.hlsli.
#ifndef SKY_PRELUDE_HLSLI
#define SKY_PRELUDE_HLSLI

#include "sky_common.hlsli"

// Slider i do JSON do pack (valor cru, na faixa min..max dele). Ate 8.
float Param(int i)
{
    i = clamp(i, 0, 7);
    return amphs_param[i >> 2][i & 3];
}

// 0 = Primary, 1 = Secondary.
float3 Palette(float x)
{
    return lerp(Primary.rgb, Secondary.rgb, saturate(x));
}

// Hash continuo o bastante pra celulas inteiras ate ~1e5.
float Hash3(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

// Value noise 3D suave, [0, 1].
float Noise3(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);
    float a = Hash3(i);
    float b = Hash3(i + float3(1.0, 0.0, 0.0));
    float c = Hash3(i + float3(0.0, 1.0, 0.0));
    float d = Hash3(i + float3(1.0, 1.0, 0.0));
    float e = Hash3(i + float3(0.0, 0.0, 1.0));
    float g = Hash3(i + float3(1.0, 0.0, 1.0));
    float h = Hash3(i + float3(0.0, 1.0, 1.0));
    float k = Hash3(i + float3(1.0, 1.0, 1.0));
    return lerp(lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y),
                lerp(lerp(e, g, u.x), lerp(h, k, u.x), u.y), u.z);
}

// 5 oitavas normalizadas, [0, 1] (media ~0.5).
float Fbm3(float3 p)
{
    float v = 0.0, a = 0.5, n = 0.0;
    [unroll] for (int k = 0; k < 5; ++k)
    {
        v += a * Noise3(p);
        n += a;
        p = p * 2.03 + float3(17.1, 9.2, 4.7);
        a *= 0.5;
    }
    return v / n;
}

// Uma camada de estrelas: no maximo 1 estrela por celula de uma grade 3D
// cortando a esfera. A estrela so existe se o ponto dela na esfera ficar no
// miolo da propria celula (margem >= 3 raios), entao nunca e' cortada pela
// borda da celula e emenda sozinha entre as faces do cubemap.
float3 amphs_star_layer(float3 d, float cells, float density, float size_px, float bright, float time, bool fine)
{
    float3 p = d * cells;
    float3 c = floor(p);
    float h = Hash3(c);
    [branch] if (h > density) return 0.0;
    float h2 = Hash3(c + 17.31);
    float h3 = Hash3(c + 41.70);
    float h4 = Hash3(c + 73.13);
    float3 q = normalize(c + float3(h2, h3, h4) * 0.6 + 0.2) * cells;

    // Raio angular: `size_px` pixels da resolucao de detalhe (Frame.y por 90 graus).
    float px_ang = 1.5707963 / max(Frame.y, 64.0);
    float r = size_px * px_ang * (0.55 + 0.9 * h2);
    float energy = 1.0;
    if (fine)
    {
        // Estrela menor que ~1 px vira 1 px mais fraca (mesma energia): sem cintilar ao girar.
        float rmin = px_ang * 0.85;
        if (r < rmin) { energy = (r * r) / (rmin * rmin); r = rmin; }
    }
    float m = min(0.45, 3.0 * r * cells);
    float3 fq = q - c;
    if (any(fq < m) || any(fq > 1.0 - m)) return 0.0;

    float3 dir = q / cells;
    float3 dv = d - dir;
    float core = exp(-dot(dv, dv) / (r * r));
    float tw = 0.72 + 0.28 * sin(time * (1.1 + h3 * 3.3) + h4 * 6.2831853);
    float3 tint = lerp(float3(1.0, 0.80, 0.62), float3(0.72, 0.84, 1.0), h4);
    tint = lerp(float3(1.0, 1.0, 1.0), tint, 0.65);
    float mag = 0.12 + 2.6 * pow(h3, 5.0);
    return tint * (core * mag * tw * bright * energy);
}

float3 amphs_stars(float3 d, float amount, float time, bool fine)
{
    amount = saturate(amount);
    if (amount <= 0.0) return 0.0;
    float3 s = 0.0;
    s += amphs_star_layer(d,  90.0, 0.30 * amount + 0.05, 1.25, 1.00, time, fine);
    s += amphs_star_layer(d, 230.0, 0.45 * amount,        0.95, 0.45, time, fine);
    s += amphs_star_layer(d, 560.0, 0.40 * amount,        0.75, 0.18, time, fine);
    return s * (0.5 + amount);
}

float3 SkyStars(float3 direction, float amount, float time)
{
    return amphs_stars(normalize(direction), amount, time, false);
}

// Igual, filtrando as estrelas pequenas (nunca menores que ~1 px de detalhe).
float3 SkyStarsFine(float3 direction, float amount, float time)
{
    return amphs_stars(normalize(direction), amount, time, true);
}

// ─── Live sky ────────────────────────────────────────────────────────────────
// Camadas por cima do ceu do pack (menu world > live sky), constantes live_* do
// sky_common.hlsli. Aqui (antes do pack) e nao no entry: #define de pack nao
// alcanca. Tudo com prefixo amphs_live_ pra nao colidir com funcao de pack.
// Ordem: base -> horizonte/nevoa -> estrelas -> aurora -> astro -> arco-iris ->
// estrela cadente -> nuvens (tapam tudo atras) -> tempestade -> raios.

static const float amphs_live_pi = 3.14159265;

// Gradiente simples (base quando o shader sky esta desligado).
float3 amphs_live_gradient(float3 d)
{
    float h = saturate(d.z);
    float3 c = lerp(live_bottom.rgb, live_top.rgb, pow(h, 0.55));
    return d.z < 0.0 ? live_bottom.rgb * lerp(1.0, 0.35, saturate(-d.z * 3.0)) : c;
}

// Base ortonormal em volta de `a` (pra coordenadas locais no disco do astro).
void amphs_live_basis(float3 a, out float3 e1, out float3 e2)
{
    float3 up = abs(a.z) > 0.98 ? float3(1.0, 0.0, 0.0) : float3(0.0, 0.0, 1.0);
    e1 = normalize(cross(up, a));
    e2 = cross(a, e1);
}

// Relampago do quadro: 5 janelas por segundo, cada uma com chance rate/5.
// Janelas seguidas acesas viram rajada (como relampago de verdade).
float amphs_live_flash(out float3 fdir, out float seed)
{
    float rt = live_storm.z;
    float slot = floor(rt * 5.0);
    float on = step(Hash3(float3(slot, 11.3, 2.7)), live_storm.x / 5.0);
    float ph = frac(rt * 5.0);
    float flick = 0.55 + 0.45 * step(0.45, Hash3(float3(floor(rt * 28.0), 3.1, 9.4)));
    // varias janelas seguidas = mesmo ponto e mesmo canal (rajada no mesmo raio)
    float base = floor(slot / 4.0);
    seed = base;
    float az = Hash3(float3(base, 5.1, 1.9)) * 2.0 * amphs_live_pi;
    float el = 0.18 + 0.42 * Hash3(float3(base, 8.8, 4.2));
    fdir = float3(cos(az) * cos(el), sin(az) * cos(el), sin(el));
    return on * exp(-ph * 4.0) * flick;
}

// Fbm de 3 oitavas (mesma normalizacao do Fbm3): sombra das nuvens, onde detalhe fino nao aparece.
float amphs_live_fbm_lo(float3 p)
{
    float v = 0.0, a = 0.5, n = 0.0;
    [unroll] for (int k = 0; k < 3; ++k)
    {
        v += a * Noise3(p);
        n += a;
        p = p * 2.03 + float3(17.1, 9.2, 4.7);
        a *= 0.5;
    }
    return v / n;
}

// Densidade das nuvens num ponto do plano (0..1).
float amphs_live_cloud_field(float2 p, float evolve, float style)
{
    float n = Fbm3(float3(p, evolve));
    [branch] if (style > 1.5)
    {
        // layered: segunda camada mais alta e maior, por baixo da primeira
        float hi = amphs_live_fbm_lo(float3(p * 0.42 + float2(31.7, -12.3), evolve * 0.6 + 7.0));
        n = max(n, hi * 0.93);
    }
    return n;
}

// Nuvens: plano acima da camera (achatam no horizonte). Devolve a cor com alfa.
float4 amphs_live_clouds(float3 d, float storm_cover)
{
    float up = d.z;
    float cover = saturate(live_cloud.x + storm_cover);
    [branch] if (cover <= 0.0 || up <= 0.0) return 0.0;

    float style = live_misc.y;
    float2 p = d.xy / (up + 0.12) * live_cloud.y;
    [branch] if (style > 0.5 && style < 1.5)
    {
        // wispy: estica ao longo do vento (cirrus)
        float2 w = float2(cos(live_misc.z), sin(live_misc.z));
        float2 q = float2(dot(p, w), dot(p, float2(-w.y, w.x)));
        p = float2(q.x * 0.4, q.y * 1.6);
    }
    p += live_cloud.zw;
    float evolve = live_cloud2.w;

    float n = amphs_live_cloud_field(p, evolve, style);
    float soft = 0.02 + live_cloud2.x * 0.2;
    float thr = lerp(0.80, 0.24, cover);
    float a = smoothstep(thr - soft, thr + soft, n);
    a *= smoothstep(0.0, 0.03 + live_cloud2.z * 0.35, up);
    a *= live_cloud_col.w;
    [branch] if (a <= 0.001) return 0.0;

    // sombra propria: amostra deslocada pro astro (ou pra cima, sem astro)
    float2 ld = live_orb.w > 0.0 ? normalize(live_orb.xy + 1e-4) : float2(0.6, 0.8);
    float n2 = amphs_live_fbm_lo(float3(p + ld * 0.18, evolve));
    float shade = saturate(0.55 + (n - n2) * 3.5);
    float thick = saturate((n - thr) * 3.0);
    float3 col = live_cloud_col.rgb * live_cloud2.y * lerp(0.42, 1.15, shade) * lerp(1.0, 0.75, thick);
    // borda iluminada contra o astro
    [branch] if (live_orb.w > 0.0)
    {
        float facing = pow(saturate(dot(d, live_orb.xyz)), 12.0);
        col += live_orb_col.rgb * 0.06 * facing * (1.0 - thick);
    }
    return float4(col, a);
}

// Aurora: cortinas em fatias de plano empilhadas (14 passos, sem raymarch caro).
float3 amphs_live_aurora(float3 d)
{
    float up = d.z;
    [branch] if (live_aurora.x <= 0.0 || up < 0.02) return 0.0;
    float t = live_aurora.y;
    float wave = live_aurora.w;
    float3 acc = 0.0;
    [loop] for (int i = 0; i < 14; ++i)
    {
        float fi = i / 13.0;
        float h = live_aurora.z * (1.0 + fi * 0.9);
        float2 p = d.xy / up * h;
        float sway = sin(p.x * 0.45 + t * 0.15) * 0.9 + sin(p.x * 1.3 - t * 0.27) * 0.35;
        float n = Noise3(float3(p.x * 0.6, fi * 2.0, t * 0.08));
        float y = p.y - 2.2 + (sway + (n - 0.5) * 1.5) * wave;
        float y2 = p.y + 1.6 + (sway * 0.7 - (n - 0.5)) * wave;
        float band = exp(-y * y * 3.0) + 0.55 * exp(-y2 * y2 * 4.0);
        float rays = 0.4 + 0.6 * Noise3(float3(p.x * 4.0 + n * 2.0, 0.5, t * 0.35));
        acc += lerp(live_aurora_a.rgb, live_aurora_b.rgb, fi) * (band * rays * (1.0 - fi));
    }
    return acc * (live_aurora.x * 0.22) * smoothstep(0.02, 0.18, up);
}

// Astro: sol (limbo escurecido), lua (fase + crateras) ou planeta com anel.
float3 amphs_live_orb(float3 d)
{
    float r = live_orb.w;
    [branch] if (r <= 0.0) return 0.0;
    float3 od = live_orb.xyz;
    float cosang = dot(d, od);
    float ang = acos(clamp(cosang, -1.0, 1.0));
    float glow = live_orb_col.w;
    float3 col = live_orb_col.rgb;
    float style = live_orb2.x;

    float3 e1, e2;
    amphs_live_basis(od, e1, e2);
    float2 l = float2(dot(d, e1), dot(d, e2)) / r;   // disco = raio 1
    float rr = dot(l, l);
    float aa = max(0.04, 0.0015 / r);                 // borda suave ~1 px
    float disc = cosang > 0.0 ? smoothstep(1.0 + aa, 1.0 - aa, sqrt(rr)) : 0.0;
    float3 o = 0.0;

    [branch] if (style < 0.5)
    {
        float mu = sqrt(saturate(1.0 - rr));
        o += col * disc * (0.55 + 0.45 * mu);
    }
    else
    {
        float z = sqrt(saturate(1.0 - rr));
        float3 n = float3(l.x, l.y, z);
        float3 lit;
        float ph = live_orb2.y * 2.0 * amphs_live_pi;
        if (style < 1.5)
            lit = float3(sin(ph), 0.0, -cos(ph));        // lua: 0 nova, 0.5 cheia
        else
            lit = normalize(float3(0.8, 0.35, 0.45));    // planeta: luz de lado
        float diff = smoothstep(-0.05, 0.12, dot(n, lit));
        float tex = style < 1.5 ? 0.72 + 0.28 * Fbm3(n * 5.0 + 3.1)
                                : 0.8 + 0.2 * sin(n.y * 18.0 + Noise3(n * 6.0) * 3.0);
        o += col * disc * (diff * tex + 0.035);
        [branch] if (style > 1.5)
        {
            // anel inclinado: elipse 1.45..2.3 raios; metade de tras escondida pelo planeta
            float2 q = float2(l.x * 0.94 + l.y * 0.34, -l.x * 0.34 + l.y * 0.94);
            float re = length(float2(q.x, q.y * 3.6));
            float ring = smoothstep(1.4, 1.5, re) * smoothstep(2.35, 2.2, re);
            ring *= 0.65 + 0.35 * sin(re * 22.0);
            float behind = q.y > 0.0 ? 1.0 - disc : 1.0;
            o += col * 0.55 * ring * behind * (cosang > 0.0 ? 1.0 : 0.0);
        }
        col *= 0.35;   // glow da lua/planeta e' mais fraco que o do sol
    }

    // halo e brilho largo
    float halo = exp(-ang / (r * (1.2 + glow * 5.0))) * glow * 0.6;
    float wide = pow(saturate(cosang), 10.0 + 40.0 / (glow + 0.05)) * glow * 0.12;
    o += col * (halo * (1.0 - disc) + wide);
    return o;
}

// Arco-iris no ponto oposto ao astro (42 graus) + secundario fraco (51, invertido).
float3 amphs_live_rainbow(float3 d)
{
    [branch] if (live_fx.w <= 0.0) return 0.0;
    float3 anti = -normalize(live_orb.xyz + float3(0.0, 0.0, 1e-4));
    float ang = acos(clamp(dot(d, anti), -1.0, 1.0));
    // h cresce pra fora no primario (violeta dentro, vermelho fora) e pra dentro no secundario
    float h1 = (ang - 0.700) / 0.040;
    float h2 = (0.905 - ang) / 0.050;
    float3 o = 0.0;
    if (h1 > 0.0 && h1 < 1.0)
        o += saturate(abs(frac(0.25 + h1 * 0.75 + float3(0.0, 0.33, 0.67)) * 6.0 - 3.0) - 1.0) * sin(h1 * amphs_live_pi);
    if (h2 > 0.0 && h2 < 1.0)
        o += saturate(abs(frac(0.25 + h2 * 0.75 + float3(0.0, 0.33, 0.67)) * 6.0 - 3.0) - 1.0) * sin(h2 * amphs_live_pi) * 0.35;
    return o * live_fx.w * 0.5 * smoothstep(0.0, 0.08, d.z);
}

// Estrelas cadentes: 3 faixas, cada uma com 1 meteoro por periodo (3/rate s).
// Coordenadas no grande circulo do meteoro (u ao longo, v pro lado): cabeca
// quente com halo, cauda que afina e esfria (branco -> ambar -> azul), faiscas
// soltas, rastro ionizado largo e fraco. ~1 em 10 vira bola de fogo verde.
// `px` = tamanho angular do pixel (largura minima sem serrilhado).
float3 amphs_live_meteors(float3 d, float px)
{
    float rate = live_fx.x;
    [branch] if (rate <= 0.0 || d.z < -0.05) return 0.0;
    float rt = live_storm.z;
    float period = 3.0 / rate;
    float dur = min(1.15 / period, 0.95);              // ~1.15 s de vida
    float3 acc = 0.0;
    [unroll] for (int i = 0; i < 3; ++i)
    {
        float tt = rt / period + i * 0.333;
        float3 hs = float3(floor(tt), i * 7.1, 3.3);
        float ph = frac(tt);
        if (ph < dur)
        {
            float s = ph / dur;
            float fire = step(0.9, Hash3(hs + 6.6));
            float travel = (0.22 + 0.22 * Hash3(hs + 9.1)) * (1.0 + fire * 0.5);
            float az = Hash3(hs) * 2.0 * amphs_live_pi;
            float el = 0.3 + 0.75 * Hash3(hs + 1.7);
            float3 a = float3(cos(az) * cos(el), sin(az) * cos(el), sin(el));
            [branch] if (dot(d, a) > cos(travel + 0.08))
            {
                float3 e1, e2;
                amphs_live_basis(a, e1, e2);
                float ang = Hash3(hs + 4.4) * 2.0 * amphs_live_pi;
                float3 dir = e1 * cos(ang) + e2 * sin(ang);
                dir.z = -abs(dir.z) - 0.25;                    // sempre caindo
                dir = normalize(dir - a * dot(dir, a));
                float3 side = cross(a, dir);
                float u = atan2(dot(d, dir), dot(d, a));
                float v = asin(clamp(dot(d, side), -1.0, 1.0));

                float head = travel * s;
                float L = min((0.13 + 0.12 * Hash3(hs + 2.9)) * (1.0 + fire * 0.6), head + 1e-4);
                float along = head - u;                         // > 0 = atras da cabeca
                float wh = max(px * 1.1, 0.0009 * (1.0 + fire * 1.6));
                // acende, flare perto do fim, apaga
                float env = smoothstep(0.0, 0.1, s) * smoothstep(1.0, 0.9, s)
                          * (0.65 + 0.9 * exp(-(s - 0.78) * (s - 0.78) / 0.006));
                float mag = 0.6 + 0.8 * Hash3(hs + 3.3);
                float3 o = 0.0;

                [branch] if (along > 0.0 && along < L)
                {
                    float f = along / L;
                    float w = wh * pow(1.0 - f, 1.3) + px * 0.35;
                    float3 tc = fire > 0.5 ? lerp(float3(0.55, 1.0, 0.65), float3(1.0, 0.45, 0.15), f)
                                           : lerp(float3(1.0, 0.86, 0.62), float3(0.45, 0.72, 1.0), f);
                    o += tc * exp(-v * v / (w * w)) * pow(1.0 - f, 1.6) * 3.2;
                    // faiscas: celulas ao longo da cauda, piscando a 20 Hz
                    float cell = L * 0.07;
                    float k = floor(along / cell);
                    float hk = Hash3(float3(k, hs.x + i, floor(rt * 20.0)));
                    float kc = (k + 0.5) * cell;
                    float off = (Hash3(float3(k, hs.x, 5.0)) - 0.5) * wh * 4.0;
                    float sp = exp(-((along - kc) * (along - kc) + (v - off) * (v - off)) / (px * px * 1.5));
                    o += tc * sp * step(0.82, hk) * smoothstep(0.75, 0.2, f) * 2.5;
                }
                // rastro ionizado: fino e fraco no caminho ja percorrido, some nas duas pontas
                [branch] if (along > 0.0 && along < head)
                    o += float3(0.55, 0.7, 1.0) * exp(-v * v / (wh * wh * 6.0)) * exp(-along / (L * 1.5 + 1e-4))
                       * smoothstep(head, head * 0.6, along) * smoothstep(0.0, L * 0.3, along) * 0.08;
                // cabeca: nucleo + halo (alongada pra tras)
                float ah = along > 0.0 ? along : along * 1.6;
                float r2 = ah * ah + v * v;
                float3 hc = fire > 0.5 ? float3(0.8, 1.0, 0.85) : float3(0.95, 0.97, 1.0);
                o += hc * (exp(-r2 / (wh * wh * 1.2)) * 6.0 + exp(-sqrt(r2) / (wh * 2.2)) * 0.35 * (1.0 + fire * 2.0));
                acc += o * env * mag;
            }
        }
    }
    return acc * smoothstep(-0.02, 0.08, d.z);
}

// Zigue-zague do raio: 3 camadas lineares por partes (quinas secas, nao ruido
// suave). t = 0 no topo .. 1 no fim; `span` = altura angular. Devolve o desvio
// lateral (rad) e a inclinacao dx/d(el) local (pra medir distancia perpendicular).
float amphs_live_zig(float t, float seed, float span, out float slope)
{
    float x = 0.0;
    slope = 0.0;
    const float3 fq = float3(6.0, 23.0, 81.0);
    const float3 amp = float3(0.12, 0.035, 0.009);
    [unroll] for (int k = 0; k < 3; ++k)
    {
        float tk = t * fq[k];
        float ik = floor(tk);
        float a0 = Hash3(float3(ik, seed, 1.3 + k * 5.1)) - 0.5;
        float a1 = Hash3(float3(ik + 1.0, seed, 1.3 + k * 5.1)) - 0.5;
        x += lerp(a0, a1, tk - ik) * amp[k] * span;
        slope += (a1 - a0) * fq[k] * amp[k];
    }
    return x;
}

// Raio visivel: tronco do ponto do relampago ate abaixo do horizonte + 5 galhos
// (alguns quase horizontais = "rastejante" na base da nuvem). Nucleo branco de
// ~1.5 px, brilho azulado em volta e halo largo. Devolve cor (ja HDR).
float3 amphs_live_bolt(float3 d, float3 fdir, float seed, float px)
{
    float el = asin(clamp(d.z, -1.0, 1.0));
    float el_top = asin(fdir.z);
    const float el_end = -0.04;                         // o mundo tapa o pe
    float span = el_top - el_end;
    [branch] if (el > el_top + 0.03 || el < el_end) return 0.0;
    float da = atan2(d.y, d.x) - atan2(fdir.y, fdir.x);
    da -= 2.0 * amphs_live_pi * floor(da / (2.0 * amphs_live_pi) + 0.5);
    float x = da * cos(el);
    [branch] if (abs(x) > span * 0.9 + 0.05) return 0.0;

    float t = saturate((el_top - el) / span);
    float w = px * 0.8;
    float sl;
    float cx = amphs_live_zig(t, seed, span, sl);
    float dist = abs(x - cx) / sqrt(1.0 + sl * sl);
    float core = exp(-dist * dist / (w * w));
    float glow = exp(-dist / (px * 4.0)) * 0.45 + exp(-dist / (px * 28.0)) * 0.12;

    [unroll] for (int b = 0; b < 5; ++b)
    {
        float tb0 = 0.04 + 0.62 * Hash3(float3(seed, b, 3.7));
        float lenb = 0.12 + 0.28 * Hash3(float3(seed, b, 5.1));
        float sgn = Hash3(float3(seed, b, 9.2)) < 0.5 ? -1.0 : 1.0;
        // galho cedo (perto da nuvem) sai mais deitado
        float slopeb = sgn * lerp(1.8, 0.35, saturate(tb0 * 1.6)) * (0.6 + 0.8 * Hash3(float3(seed, b, 2.2)));
        float tb = (t - tb0) / lenb;
        [branch] if (tb > 0.0 && tb < 1.0)
        {
            float sl0, slb;
            float x0 = amphs_live_zig(tb0, seed, span, sl0);
            float xb = x0 + slopeb * (t - tb0) * span + amphs_live_zig(tb, seed + 17.0 + b, span * lenb * 1.8, slb);
            float s2 = slopeb + slb;
            float dd = abs(x - xb) / sqrt(1.0 + s2 * s2);
            float fade = pow(1.0 - tb, 1.5);
            float wb = px * 0.6;
            core += exp(-dd * dd / (wb * wb)) * fade * 0.55;
            glow += exp(-dd / (px * 3.5)) * 0.25 * fade;
        }
    }
    // sai de dentro da nuvem (topo apagado) e mais forte no meio
    float body = smoothstep(el_top + 0.03, el_top - 0.05, el);
    return (float3(1.0, 1.0, 1.0) * core * 6.0 + float3(0.55, 0.66, 1.0) * glow * 2.5) * body;
}

// Aplica tudo. `base` = ceu do pack ja colorido; `d` = direcao (com rotacao do menu).
float3 amphs_live_apply(float3 base, float3 d)
{
    // tamanho angular do pixel (antes de qualquer branch: derivada precisa de fluxo uniforme)
    float px = clamp(max(length(ddx(d)), length(ddy(d))), 1e-4, 0.02);
    float3 c = live_base.x > 0.5 ? amphs_live_gradient(d) * amphs_sky.y : base;
    [branch] if (live_base.y < 0.5) return c;
    float up = d.z;

    // tempestade escurece o ceu de fundo
    float storm = live_storm.w;
    float storm_mul = max(pow(saturate(1.0 - storm), 1.5), 0.04);
    c *= storm_mul;

    // horizonte e nevoa
    [branch] if (live_fx.z > 0.0 || live_fx_col.w > 0.0)
    {
        float hz = exp(-abs(up) * 7.0);
        c += live_fx_col.rgb * hz * live_fx.z * 0.6;
        c = lerp(c, live_fx_col.rgb * 0.35 + c * 0.5, saturate(live_fx_col.w * exp(-max(up, 0.0) * 2.5)));
    }

    // estrelas extras (somem com a tempestade)
    [branch] if (live_fx.y > 0.0)
        c += amphs_stars(d, live_fx.y, live_storm.z, true) * saturate(up * 10.0 + 0.2) * (1.0 - storm);

    c += amphs_live_aurora(d) * (1.0 - storm * 0.8);
    c += amphs_live_orb(d) * (1.0 - storm * 0.7);
    c += amphs_live_rainbow(d) * (1.0 - storm);
    c += amphs_live_meteors(d, px) * (1.0 - storm);

    // relampago (calculado uma vez: nuvens + ceu + raio)
    float3 fdir = float3(0.0, 0.0, 1.0);
    float seed = 0.0;
    float flash = 0.0;
    [branch] if (live_storm.x > 0.0)
        flash = amphs_live_flash(fdir, seed) * live_storm.y;
    float near = exp(-(1.0 - dot(d, fdir)) * 30.0);
    const float3 flash_col = float3(0.82, 0.88, 1.0);
    c += flash_col * flash * (0.02 + 0.25 * near) * saturate(up * 4.0 + 0.3);

    // nuvens
    float4 cl = amphs_live_clouds(d, storm > 0.0 ? live_misc.w : 0.0);
    [branch] if (cl.a > 0.0)
    {
        float3 cc = cl.rgb * storm_mul * lerp(float3(1.0, 1.0, 1.0), float3(0.86, 0.9, 1.0), storm);
        cc += flash_col * flash * (0.1 + 1.8 * near) * cl.a;
        c = lerp(c, cc, cl.a);
    }

    [branch] if (flash > 0.0 && live_misc.x > 0.5)
        c += amphs_live_bolt(d, fdir, seed, px) * flash;

    return c;
}

#endif
