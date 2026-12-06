// Lens rain v2 — chuva na lente da camera. Compilado offline por build_shaders.bat.
//
// Tres camadas de agua, todas como campo de altura (calota parabolica por gota):
//  - condensacao: gotinhas paradas que nascem, crescem e evaporam (tempo real);
//  - escorrendo: gotas grandes descendo em "trancos" (para/desliza), caminho
//    serpenteando, deixando rastro molhado + gotinhas presas no rastro (flow =
//    tempo ja multiplicado pela velocidade na CPU, mexer no slider nao da salto);
//  - vidro embacado entre elas (fog): o rastro e as gotas limpam o embacado.
// Reage ao jogador (CPU mede no FSN): pulo/queda aceleram o escorrimento (flow ja
// vem acelerado) e esticam a gota pra cima (rush); flick de mouse arrasta as gotas
// grandes de lado (drift/smear, as miudas ficam grudadas); pouso treme (jolt).
// Cada gota e uma lente: o gradiente da calota vira deslocamento de UV, entao
// dentro dela aparece a cena invertida e minificada, como gota de verdade.
// Implementacao propria (sem codigo do ShaderToy).
Texture2D scene_texture : register(t0);
SamplerState scene_sampler : register(s0);

cbuffer rain_droplets_constants : register(b0)
{
    float2 resolution;
    float time;          // segundos
    float intensity;     // 0..2
    float density;       // 0.25..3
    float flow;          // segundos * velocidade
    float droplet_size;  // 0.25..2
    float fog;           // 0..1
    float drift;         // deslocamento lateral integrado (altura da tela = 1)
    float smear;         // velocidade lateral atual, assinada (-1.5..1.5)
    float rush;          // 0..1 escorrendo acelerado
    float jolt;          // 0..1 tranco do pouso
};

struct vertex_output
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

static const float TAU = 6.2831853;

// hash sem seno (estavel em id grande)
float hash21(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float3 hash32(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return frac((p3.xxy + p3.yzz) * p3.zyx);
}

float value_noise(float2 p)
{
    const float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), f.x),
                lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), f.x), f.y);
}

// Estado da agua no pixel: a gota mais alta vence (max), sem costura entre elas.
struct water
{
    float h;     // altura 0..1 da calota vencedora
    float2 q;    // posicao no espaco da gota (|q| = 1 na borda), aponta pra fora
    float r;     // raio da gota vencedora (unidades de tela, altura = 1)
    float wet;   // rastro molhado (limpa o embacado, filme fino de agua)
    float edge;  // distancia ate a borda da vencedora, em unidades de tela
};

void add_drop(inout water w, float2 d, float radius, float squash)
{
    // d = pixel - centro (unidades de tela). Base mais larga que o topo (peso).
    float2 q = d / max(radius, 1e-5);
    q.y *= squash;
    q.x /= 1.0 + 0.18 * saturate(q.y);
    const float h = 1.0 - dot(q, q);
    if (h > w.h)
    {
        w.h = h;
        w.q = q;
        w.r = radius;
        w.edge = (1.0 - length(q)) * radius;
    }
}

// ── condensacao parada ─────────────────────────────────────────────────────
void condensation(inout water w, float2 p, float cells, float seed, float chance, float max_r)
{
    const float2 g = p * cells;
    const float2 id = floor(g);
    const float2 f = frac(g);

    const float3 a = hash32(id + seed * 19.17);
    // cada celula tem seu ritmo; a cada ciclo a gotinha renasce em outro lugar
    const float rate = 0.035 + a.x * 0.06;
    const float t = time * rate + a.y;
    const float cycle = floor(t);
    const float phase = t - cycle;

    const float3 b = hash32(id + cycle * 7.31 + seed * 3.7);
    if (b.z > chance)
        return;

    // nasce rapido, fica, evapora encolhendo
    const float grow = smoothstep(0.0, 0.12, phase) * (1.0 - smoothstep(0.55, 1.0, phase));
    const float radius_cells = max_r * lerp(0.35, 1.0, b.x * b.x) * grow;
    if (radius_cells <= 0.002)
        return;

    // centro com margem = raio maximo (a calota nunca corta na borda da celula)
    const float2 c = max_r + frac(b.xy + a.z) * (1.0 - 2.0 * max_r);
    // pouso: a gotinha balanca (achata/estica) mas nao sai do lugar
    const float wobble = 1.0 + 0.3 * jolt * sin(time * 40.0 + a.x * TAU);
    add_drop(w, (f - c) / cells, radius_cells / cells, wobble);
}

// ── gotas escorrendo ───────────────────────────────────────────────────────
// x do caminho (fracao da celula) em funcao do y da celula: serpenteia devagar
float path_x(float y, float3 r)
{
    return 0.5 + (r.x - 0.5) * 0.2
         + 0.07 * sin(y * TAU * 1.3 + r.y * TAU)
         + 0.025 * sin(y * TAU * 3.7 + r.z * TAU);
}

void sliding(inout water w, float2 p, float cell_w, float aspect_cells, float seed, float chance, float rate_scale, float inertia)
{
    // flick: a camada inteira desliza de lado (gota maior = mais inercia)
    p.x -= drift * inertia;
    const float cell_h = cell_w * aspect_cells;
    float2 g = p / float2(cell_w, cell_h);
    const float column = floor(g.x);
    g.y += hash21(float2(column, seed * 11.3));   // colunas desencontradas
    const float2 id = floor(g);
    const float2 f = frac(g);

    const float3 a = hash32(id + seed * 5.23);
    const float rate = (0.22 + 0.4 * a.x) * rate_scale;
    const float t = flow * rate + a.y;
    const float cycle = floor(t);
    const float phase = t - cycle;

    const float3 r = hash32(id + cycle * 13.7 + seed * 2.9);
    if (r.z > chance)
        return;

    // tranco: derivada 1 - 0.92 cos(...) >= 0.08 -> sempre desce, ora para ora dispara
    const float k = 3.0 + floor(a.z * 3.0);
    const float slide = phase - 0.92 * sin(TAU * k * phase) / (TAU * k);
    const float drop_y = lerp(0.08, 0.92, slide);

    // nasce no topo, evapora no fim da celula
    const float vis = smoothstep(0.0, 0.06, phase) * (1.0 - smoothstep(0.88, 1.0, phase));
    const float radius = cell_w * lerp(0.13, 0.2, r.x) * vis;

    // gota principal: correndo vira lagrima (cauda pra cima / pro lado de onde veio)
    const float2 c = float2(path_x(drop_y, r), drop_y);
    float2 d = (f - c) * float2(cell_w, cell_h);
    const float lateral = smear * inertia;
    if (d.x * lateral < 0.0)
        d.x /= 1.0 + 0.25 * saturate(abs(lateral));   // cabe na celula (centro +-0.2, raio 0.2)
    if (d.y < 0.0)
        d.y /= 1.0 + 0.6 * rush;
    const float wobble = 1.0 + 0.22 * jolt * sin(time * 45.0 + r.y * TAU);
    add_drop(w, d, radius, 0.88 * wobble);

    // rastro: so acima da gota, afinando pra tras (mais comprido descendo rapido)
    const float trail_len = 0.55 + 0.25 * rush;
    const float behind = drop_y - f.y;   // > 0 = acima da gota
    if (behind > 0.0 && behind < trail_len)
    {
        const float along = 1.0 - behind / trail_len;
        const float dx = (f.x - path_x(f.y, r)) * cell_w;
        const float width = radius * lerp(0.22, 0.68, along);
        const float film = (1.0 - smoothstep(width * 0.45, width, abs(dx))) * smoothstep(0.0, 0.45, along);
        w.wet = max(w.wet, film * vis);

        // gotinhas presas no rastro (fixas na celula, somem conforme o rastro seca)
        const float seg = cell_w * 0.34 / cell_h;
        const float sid = floor(f.y / seg);
        const float3 s = hash32(float2(sid, id.x * 3.1 + id.y * 17.0 + cycle * 1.37 + seed));
        const float by = (sid + 0.5) * seg;
        const float bead_behind = drop_y - by;
        if (s.x < 0.6 && bead_behind > radius / cell_h * 1.6 && bead_behind < trail_len)
        {
            const float bead_along = 1.0 - bead_behind / trail_len;
            const float br = radius * lerp(0.12, 0.3, s.y * s.y) * smoothstep(0.0, 0.3, bead_along);
            const float bx = path_x(by, r) + (s.z - 0.5) * width / cell_w;
            add_drop(w, (f - float2(bx, by)) * float2(cell_w, cell_h), br, 1.0);
        }
    }
}

float3 sample_scene(float2 uv)
{
    return scene_texture.SampleLevel(scene_sampler, saturate(uv), 0).rgb;
}

// vidro embacado: disco de 12 amostras, girado por pixel pra esconder o padrao
float3 frosted(float2 uv, float radius_px)
{
    static const float2 k_disk[12] = {
        float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621),
        float2(0.962, -0.195), float2(0.473, -0.480), float2(0.519, 0.767), float2(0.185, -0.893),
        float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598)
    };
    const float angle = hash21(uv * resolution) * TAU;
    const float2 cs = float2(cos(angle), sin(angle));
    const float2 scale = radius_px / max(resolution, 1.0);
    float3 sum = sample_scene(uv);
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        const float2 o = k_disk[i];
        const float2 ro = float2(o.x * cs.x - o.y * cs.y, o.x * cs.y + o.y * cs.x);
        sum += sample_scene(uv + ro * scale);
    }
    return sum / 13.0;
}

float4 ps_main(vertex_output input) : SV_TARGET
{
    const float aspect = resolution.x / max(resolution.y, 1.0);
    const float2 p = float2(input.uv.x * aspect, input.uv.y);
    const float size = max(droplet_size, 0.25);
    const float dens = saturate(density / 3.0);

    water w;
    w.h = 0.0;
    w.q = float2(0.0, 0.0);
    w.r = 0.0;
    w.wet = 0.0;
    w.edge = 0.0;

    // condensacao: miuda e densa + media e esparsa
    condensation(w, p, 46.0 / size, 1.0, lerp(0.25, 0.95, dens), 0.3);
    condensation(w, p + float2(0.37, 0.11), 19.0 / size, 2.0, lerp(0.05, 0.35, dens), 0.32);

    // escorrendo: tres larguras de coluna, mais chance com densidade
    sliding(w, p, 0.15 * size, 4.0, 3.0, lerp(0.3, 0.9, dens), 1.0, 1.0);
    sliding(w, p + float2(0.051, 0.27), 0.21 * size, 3.5, 4.0, lerp(0.15, 0.6, dens), 0.75, 1.3);
    sliding(w, p + float2(0.093, 0.53), 0.1 * size, 5.0, 5.0, lerp(0.2, 0.7, dens), 1.3, 0.7);

    const float strength = saturate(intensity);
    const float extra = max(intensity - 1.0, 0.0);

    // antialias analitico: ~1.2 px de rampa na borda (fwidth serrilhava em 2x2)
    const float drop = w.h > 0.0 ? saturate(w.edge * resolution.y / 1.2) : 0.0;

    // fundo: embacado com manchas (mais grosso nas bordas da tela), limpo no rastro
    float3 base = sample_scene(input.uv);
    const float clear = max(drop, w.wet);
    if (fog > 0.001)
    {
        const float patch = value_noise(p * 3.5 + float2(0.0, time * 0.004)) * 0.6
                          + value_noise(p * 9.0 - time * 0.006) * 0.4;
        const float2 c = input.uv - 0.5;
        const float edge = saturate(dot(c, c) * 2.2);
        const float amount = saturate(fog * (0.55 + 0.6 * patch + 0.45 * edge)) * (1.0 - clear);
        if (amount > 0.001)
        {
            const float3 blurred = frosted(input.uv, 7.0 * resolution.y / 1080.0);
            // condensacao espalha luz: um pouco mais claro e menos saturado
            const float3 milky = lerp(blurred, dot(blurred, float3(0.299, 0.587, 0.114)).xxx, 0.25) * 1.04 + 0.025;
            base = lerp(base, milky, amount);
        }
    }

    // filme fino do rastro: leve distorcao vertical
    if (w.wet > 0.001 && drop < 0.999)
    {
        const float wobble = (value_noise(p * 60.0) - 0.5) * 0.0025 * w.wet;
        base = lerp(base, sample_scene(input.uv + float2(wobble, 0.0)), w.wet * 0.85) * (1.0 - 0.04 * w.wet);
    }

    float3 color = base;
    if (drop > 0.001)
    {
        // lente: amostra do outro lado da gota (imagem invertida e minificada)
        const float2 offset = -w.q * w.r * 2.6;
        const float2 ruv = input.uv + float2(offset.x / aspect, offset.y);
        float3 inside = sample_scene(ruv);

        // normal 3D da calota: inclina pra fora com a borda
        const float3 n = normalize(float3(w.q * 1.35, max(w.h, 0.05) + 0.35));
        // borda escura (reflexao total interna) e centro mais limpo
        const float rim = smoothstep(0.0, 0.55, w.h);
        inside *= lerp(0.55, 1.0, rim * rim * (3.0 - 2.0 * rim));
        // luz concentrada no fundo da gota (caustica) — luz vem de cima
        const float caustic = pow(saturate(dot(n, normalize(float3(-0.25, 0.75, 0.6)))), 6.0) * (1.0 - rim * 0.5);
        inside += caustic * (0.08 + 0.06 * extra) * (0.6 + inside);
        // reflexo especular pequeno no alto-esquerda + um segundo mais fraco
        const float3 hv = normalize(float3(-0.45, -0.6, 0.66) + float3(0.0, 0.0, 1.0));
        const float spec = pow(saturate(dot(n, hv)), 90.0) * 0.9
                         + pow(saturate(dot(n, normalize(float3(0.35, -0.2, 1.0)))), 40.0) * 0.12;
        inside += spec * (0.75 + 0.5 * extra);

        color = lerp(base, inside, drop);
    }

    color = lerp(sample_scene(input.uv), color, strength);
    return float4(saturate(color), scene_texture.Sample(scene_sampler, input.uv).a);
}
