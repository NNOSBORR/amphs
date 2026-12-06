// Screen fx: animacoes nas bordas da tela (hit effect + eventos de movimento).
// Um passe por efeito ativo; `style` escolhe a animacao (mesma ordem do combo
// do menu). Distancias em "aspect space" (uv * (aspect, 1)): d = distancia ate
// a borda mais proxima (0 na borda, 0.5 no centro), cantos arredondados.
#include "postfx_common.hlsli"
Texture2D scene : register(t0);
SamplerState smp : register(s0);
cbuffer ScreenCB : register(b0) {
    float style; float progress; float strength; float aspect;   // progress 0..1, strength 0..1
    float elapsed; float seed; float rainbow; float duration;     // elapsed em segundos
    float4 color;                                                 // rgb + brilho
    float texel_x; float texel_y; float pad0; float pad1;
};

static const float k_corner = 0.10;

float vnoise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash12(i), b = hash12(i + float2(1.0, 0.0));
    float c = hash12(i + float2(0.0, 1.0)), d = hash12(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float fbm(float2 p)
{
    float v = 0.0, amp = 0.5;
    [unroll] for (int i = 0; i < 4; ++i) { v += amp * vnoise(p); p = p * 2.03 + 17.1; amp *= 0.5; }
    return v / 0.9375;
}

float3 hsv2rgb(float h, float s, float v)
{
    float3 k = saturate(abs(frac(h + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
    return v * lerp(float3(1.0, 1.0, 1.0), k, s);
}

// Centro da tela = origem, em aspect space.
float2 centered(float2 uv) { return (uv - 0.5) * float2(aspect, 1.0); }

// Distancia ate a borda (retangulo de cantos arredondados), >= 0.
float edge_d(float2 uv)
{
    float2 hs = 0.5 * float2(aspect, 1.0);
    float2 q = abs(centered(uv)) - (hs - k_corner);
    float sdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - k_corner;
    return max(-sdf, 0.0);
}

// Direcao "pra dentro" (da borda pro centro), em uv.
float2 inward(float2 uv)
{
    float2 c = centered(uv);
    float2 hs = 0.5 * float2(aspect, 1.0);
    float2 q = abs(c) - (hs - k_corner);
    float2 n = (q.x > 0.0 && q.y > 0.0) ? normalize(q) : (q.x > q.y ? float2(1.0, 0.0) : float2(0.0, 1.0));
    float2 s = float2(c.x < 0.0 ? -1.0 : 1.0, c.y < 0.0 ? -1.0 : 1.0);
    return -n * s / float2(aspect, 1.0);
}

// Posicao ao longo do perimetro, 0..1 (horario a partir do canto sup. esq.).
float perim01(float2 uv)
{
    float2 c = centered(uv);
    float hw = 0.5 * aspect, hh = 0.5;
    float per = 4.0 * (hw + hh);
    float dx = hw - abs(c.x), dy = hh - abs(c.y);
    float s;
    if (dy < dx) s = c.y < 0.0 ? c.x + hw : 2.0 * hw + 2.0 * hh + (hw - c.x);
    else         s = c.x > 0.0 ? 2.0 * hw + (c.y + hh) : 4.0 * hw + 2.0 * hh + (hh - c.y);
    return s / per;
}

// Distancia ate cada borda (esq, dir, cima, baixo) e coordenada ao longo dela.
// Quem desenha "por borda" faz max() das 4: continuo nos cantos, sem costura.
void edge_frame(float2 uv, int e, out float de, out float a)
{
    float2 c = centered(uv);
    float hw = 0.5 * aspect, hh = 0.5;
    if (e == 0)      { de = c.x + hw; a = c.y; }
    else if (e == 1) { de = hw - c.x; a = -c.y; }
    else if (e == 2) { de = c.y + hh; a = -c.x; }
    else             { de = hh - c.y; a = c.x; }
}

float3 tint_at(float along)
{
    return rainbow > 0.5 ? hsv2rgb(frac(along + elapsed * 0.45 + seed), 0.7, 1.0) : color.rgb;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    float t = saturate(progress);
    float s = saturate(strength);
    float d = edge_d(uv);
    float2 inw = inward(uv);
    float along = perim01(uv);
    float3 tint = tint_at(along);

    float2 base = uv;           // ponto de amostra antes do offset (zoom do heartbeat)
    float2 off = 0.0;           // deslocamento da amostra (uv)
    float2 cdir = inw;          // direcao do split cromatico
    float chroma = 0.0;
    float darken = 1.0;
    float3 add = 0.0;

    [branch] if (style < 0.5)
    {
        // pulse: tres frentes de onda entrando pelas bordas, refratando a cena.
        float env = smoothstep(0.0, 0.05, t) * (1.0 - smoothstep(0.45, 1.0, t));
        float push = 0.0, glow = 0.0;
        [unroll] for (int k = 0; k < 3; ++k)
        {
            float f = (t * 1.15 - k * 0.14) * 0.62;
            float w = 0.022 + 0.035 * max(f, 0.0);
            float x = (d - f) / w;
            float wave = exp(-x * x) * step(0.0, f) * pow(saturate(1.0 - f / 0.62), 1.3) * (1.0 - 0.28 * k);
            push += wave;
            glow += wave;
        }
        float fade = 1.0 - smoothstep(0.7, 1.0, t);
        off = inw * push * fade * 0.03 * s;
        chroma = push * fade * 0.006 * s;
        add = tint * (glow * fade * 0.85 + exp(-d / 0.045) * env * 0.75) * s * 1.4;
    }
    else [branch] if (style < 1.5)
    {
        // shockwave: anel saindo da mira ate as bordas (mesmo anel do kill
        // shockwave), com eco e flash nas bordas quando a onda chega nelas.
        float2 c = centered(uv);
        float dist = length(c);
        float2 dir = dist > 1e-5 ? (c / dist) / float2(aspect, 1.0) : float2(0.0, 0.0);
        float fade = pow(1.0 - t, 0.7);
        float r = 1.1 * (1.0 - pow(1.0 - t, 1.7));
        float width = 0.04 + 0.08 * t;
        float x = (dist - r) / width;
        float ring = exp(-x * x) * fade;
        float x2 = (dist - r * 0.62) / (width * 0.8);
        float ring2 = exp(-x2 * x2) * fade * 0.45;
        float xh = (dist - r) / (width * 3.0);
        float halo = exp(-xh * xh) * fade * 0.18;
        // a mira fica limpa: o anel so acende depois de sair do centro
        float clear_center = smoothstep(0.03, 0.18, dist);
        float edge_hit = exp(-d / 0.06) * smoothstep(0.3, 0.6, t) * (1.0 - smoothstep(0.7, 1.0, t));
        float push = ring + ring2 * 0.6;
        off = -dir * push * 0.075 * s;
        cdir = dir;
        chroma = push * 0.008 * s;
        add = tint * ((ring * 0.9 + ring2 * 0.55 + halo) * clear_center + edge_hit * 0.7) * s * 1.1;
    }
    else [branch] if (style < 2.5)
    {
        // ripple: ondulacao de agua entrando pelas bordas, com brilho nas cristas.
        float env = smoothstep(0.0, 0.06, t) * (1.0 - smoothstep(0.5, 1.0, t));
        float front = 0.06 + t * 0.5;
        float reach = 1.0 - smoothstep(front, front + 0.06, d);
        float phase = d * 75.0 - elapsed * 20.0;
        float damp = exp(-d * 6.0) * env * reach;
        float wv = sin(phase) * damp;
        float crest = pow(saturate(sin(phase)), 6.0) * damp;
        off = inw * wv * 0.016 * s;
        chroma = abs(wv) * 0.004 * s;
        add = tint * (crest * 1.0 + exp(-d / 0.035) * env * 0.55) * s * 1.4;
    }
    else [branch] if (style < 3.5)
    {
        // electric: raios correndo pelas 4 bordas, piscando.
        float env = smoothstep(0.0, 0.03, t) * (1.0 - smoothstep(0.45, 1.0, t));
        float jt = floor(elapsed * 24.0);
        float bolt = 0.0, core_sum = 0.0;
        // os raios ficam a < ~0.08 da borda: o miolo da tela pula o ruido
        [branch] if (d < 0.14) [loop] for (int e = 0; e < 4; ++e)
        {
            float de, a;
            edge_frame(uv, e, de, a);
            [loop] for (int l = 0; l < 2; ++l)
            {
                float n = fbm(float2(a * 11.0 + e * 7.1 + l * 3.3 + seed * 13.0, jt * 0.37 + l * 9.0));
                float n2 = vnoise(float2(a * 38.0 + e * 2.7, jt * 0.9 + l * 4.0));
                float b = 0.018 + l * 0.026 + (n - 0.5) * 0.06 + (n2 - 0.5) * 0.012;
                float ln = abs(de - b);
                float flick = 0.45 + 0.55 * step(0.28, hash12(float2(jt + l * 17.0, e + seed * 31.0)));
                float core = exp(-ln / 0.0018) * flick;
                bolt += (core + exp(-ln / 0.013) * 0.35 * flick) * (1.0 - 0.35 * l);
                core_sum += core;
            }
        }
        float shake = (hash12(float2(jt, seed * 7.0)) - 0.5) * 0.005 * s * env;
        float near = exp(-d / 0.1);
        off = inw * shake * near;
        chroma = 0.004 * s * env * near;
        add = (lerp(tint, float3(1.0, 1.0, 1.0), saturate(core_sum * 0.5)) * bolt + tint * near * 0.22) * env * s * 1.6;
    }
    else [branch] if (style < 4.5)
    {
        // glitch: faixas deslocadas + split RGB + blocos na cor, forte nas bordas.
        float env = smoothstep(0.0, 0.03, t) * (1.0 - smoothstep(0.55, 1.0, t));
        float st = floor(elapsed * 20.0);
        float edge_m = 1.0 - smoothstep(0.0, 0.22, d);
        float row = floor(uv.y * 36.0);
        float h = hash12(float2(row, st + seed * 91.0));
        float shift = (h > 0.62 ? hash12(float2(row * 1.7, st + 3.0)) - 0.5 : 0.0)
                    * 0.09 * s * env * (0.3 + 0.7 * edge_m);
        off = float2(shift, 0.0);
        cdir = float2(1.0, 0.0);
        chroma = (0.004 + abs(shift) * 0.4) * env * s * (0.4 + 0.6 * edge_m);
        float2 cell = floor(uv * float2(64.0, 36.0));
        float hb = hash12(cell + st * 1.31 + seed * 5.0);
        float blk = step(0.955 - 0.09 * edge_m, hb) * edge_m;
        float scan = 0.5 + 0.5 * sin(pos.y * 1.6);
        darken = 1.0 - 0.18 * edge_m * env * scan;
        add = tint * (blk * 0.6 + edge_m * edge_m * 0.25) * env * s * 1.4;
    }
    else [branch] if (style < 5.5)
    {
        // heartbeat: duas batidas (tum-tum) com soco de zoom e borda pulsando.
        float t2 = t - 0.3;
        float beat = exp(-t * 12.0) * smoothstep(0.0, 0.025, t)
                   + (t2 > 0.0 ? exp(-t2 * 12.0) * smoothstep(0.0, 0.025, t2) * 0.85 : 0.0);
        beat *= 1.0 - smoothstep(0.75, 1.0, t);
        base = 0.5 + (uv - 0.5) * (1.0 - 0.035 * s * beat);
        float2 c = uv - 0.5;
        cdir = length(c) > 1e-5 ? normalize(c) : float2(0.0, 0.0);
        chroma = 0.007 * s * beat;
        float v = 1.0 - smoothstep(0.0, 0.17 + 0.13 * beat, d);
        darken = 1.0 - 0.35 * v * beat * s;
        add = tint * v * v * beat * s * 2.2;
    }
    else [branch] if (style < 6.5)
    {
        // neon: moldura de neon que acende piscando, com dois cometas
        // correndo pelo perimetro.
        float env = smoothstep(0.0, 0.03, t) * (1.0 - smoothstep(0.6, 1.0, t));
        float on = t < 0.14 ? step(0.4, hash12(float2(floor(elapsed * 40.0), seed * 11.0))) : 1.0;
        float ln = abs(d - 0.018);
        float core = exp(-ln / 0.0016);
        float glow = exp(-ln / 0.014) * 0.55 + exp(-d / 0.09) * 0.16;
        float comet = 0.0;
        [unroll] for (int k = 0; k < 2; ++k)
        {
            float head = frac(t * 1.3 + k * 0.5 + seed);
            float da = frac(head - along);
            comet += exp(-da * 12.0);
        }
        float bright = (core * (0.55 + comet * 1.6) + glow * (0.6 + comet)) * on * env;
        add = lerp(tint, float3(1.0, 1.0, 1.0), saturate(core * comet * 0.6)) * bright * s * 1.5;
    }
    else
    {
        // flames: fogo subindo das 4 bordas pra dentro, com distorcao de calor.
        float env = smoothstep(0.0, 0.08, t) * (1.0 - smoothstep(0.55, 1.0, t));
        float flame = 0.0, heat = 0.0;
        // altura maxima ~0.38 (strength 100%, ruido no pico)
        [branch] if (d < 0.4) [loop] for (int e = 0; e < 4; ++e)
        {
            float de, a;
            edge_frame(uv, e, de, a);
            float n = fbm(float2(a * 16.0 + e * 13.7 + seed * 5.0, de * 5.0 - elapsed * 6.0));
            float n2 = vnoise(float2(a * 4.0 + e * 3.1, -elapsed * 2.5));
            float height = (0.035 + 0.085 * s) * env * (0.6 + 0.8 * n2);
            float f = saturate((height * (0.35 + n * 1.1) - de) / max(height, 1e-3));
            f = f * f * (3.0 - 2.0 * f);
            flame = max(flame, f);
            heat = max(heat, n);
        }
        float2 hv = float2(heat - 0.5, vnoise(uv * 14.0 - elapsed * 3.0) - 0.5);
        off = hv * 0.009 * s * saturate(flame * 1.5 + exp(-d / 0.08) * env);
        // rampa: ponta escura na cor -> corpo na cor -> nucleo quase branco
        float3 fire = tint * (smoothstep(0.0, 0.35, flame) * 0.55 + smoothstep(0.2, 0.7, flame) * 0.7)
                    + float3(1.0, 0.93, 0.8) * smoothstep(0.7, 1.0, flame) * 0.7;
        darken = 1.0 - 0.3 * smoothstep(0.0, 0.5, flame);
        add = fire * s * 1.3;
    }

    float2 suv = saturate(base - off);
    float2 co = cdir * chroma;
    float3 col;
    col.r = scene.Sample(smp, saturate(suv + co)).r;
    col.g = scene.Sample(smp, suv).g;
    col.b = scene.Sample(smp, saturate(suv - co)).b;
    col = col * darken + add * color.a;
    return float4(col, 1.0);
}
