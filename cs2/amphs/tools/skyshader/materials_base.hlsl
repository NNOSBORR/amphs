// =============================================================================
// amphs materials: shaders de MATERIAL (formato Starline: cor por UV + tempo)
// pros "shaders" do editor de materiais (shader_textures em sky_shader.cpp).
// Nao e' ceu: type "material" no json, fica fora da lista do Shader Sky.
//
// Contrato: EvaluateMaterial(uv 0..1, tempo s) -> float4 (rgb linear 0..1, alfa).
// Slider "Material" (Param(0)) escolhe o material; os demais usam valores fixos.
// Tudo emenda nos dois eixos de UV (a textura repete no modelo): ruido com
// periodo inteiro, senos com frequencia inteira em 2*pi*uv.
// Materiais 0..13: amphs (originais). 14: Fractal Pyramid (lony, MIT).
// 15..16: exemplos Starline (opal adaptado de surface, pulse). 17+: materiais
// Starline do lony (tools/skyshader/starline_materials, convertidos com prefixo).
//
// FONTE: tools/skyshader/materials_base.hlsl. O assets/sky_shaders/amphs_materials.hlsl
// e' GERADO por tools/skyshader/convert_starline_materials.py - editar a base.
// =============================================================================

#define AMPHS_MATERIAL_PACK 1

static const float M_TAU = 6.28318530718;

float M_Hash21(float2 p)
{
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float2 M_Wrap(float2 i, float per) { return i - per * floor(i / per); }

// Value noise periodico: lattice repete a cada `per` (inteiro).
float M_TNoise(float2 p, float per)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = M_Hash21(M_Wrap(i, per));
    float b = M_Hash21(M_Wrap(i + float2(1.0, 0.0), per));
    float c = M_Hash21(M_Wrap(i + float2(0.0, 1.0), per));
    float d = M_Hash21(M_Wrap(i + float2(1.0, 1.0), per));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float M_TFbm(float2 p, float per)
{
    float v = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 5; ++k)
    {
        v += a * M_TNoise(p, per);
        p *= 2.0;
        per *= 2.0;
        a *= 0.5;
    }
    return v / 0.96875;
}

float3 M_Cos(float t, float3 d) { return 0.5 + 0.5 * cos(M_TAU * (t + d)); }

// Estrela por celula (periodica): 1 no centro da estrela.
float M_Stars(float2 uv, float cells, float density, float t)
{
    float2 g = uv * cells;
    float2 id = floor(g);
    float h = M_Hash21(M_Wrap(id, cells));
    if (h > density) return 0.0;
    float2 c = float2(M_Hash21(M_Wrap(id, cells) + 3.7), M_Hash21(M_Wrap(id, cells) + 9.1)) * 0.6 + 0.2;
    float d = length(frac(g) - c);
    return smoothstep(0.12, 0.0, d) * (0.6 + 0.4 * sin(t * (2.0 + h * 9.0) + h * 40.0));
}

// =============================================================================
// [0] Hex Pulse
// =============================================================================
float4 M_HexPulse(float2 uv, float t)
{
    const float2 r = float2(1.0, 1.73);
    const float2 per = float2(10.0, 6.0 * 1.73);
    float2 p = uv * per;
    float2 h = r * 0.5;
    float2 a = fmod(p, r) - h;
    float2 b = fmod(p - h + r, r) - h;
    float2 gv = dot(a, a) < dot(b, b) ? a : b;
    float2 id = p - gv;
    float2 idw = id - per * floor(id / per + 0.001);
    float hd = max(dot(abs(gv), normalize(r)), abs(gv.x));
    float edge = smoothstep(0.40, 0.49, hd);
    float ph = M_Hash21(floor(idw * 8.0 + 0.5));
    float pulse = 0.5 + 0.5 * sin(t * 2.2 + ph * M_TAU + idw.y * 0.6);
    float fill = pow(pulse, 6.0) * (1.0 - smoothstep(0.25, 0.45, hd));
    float3 col = float3(0.025, 0.03, 0.045);
    col += float3(0.10, 0.75, 1.0) * edge * (0.45 + 0.55 * pulse);
    col += float3(0.85, 0.15, 1.0) * fill * 0.8;
    return float4(col, 1.0);
}

// =============================================================================
// [1] Lava
// =============================================================================
float4 M_Lava(float2 uv, float t)
{
    float2 p = uv * 4.0;
    float2 w = float2(M_TFbm(p + float2(0.0, t * 0.07), 4.0), M_TFbm(p + float2(5.2, 1.3) - t * 0.05, 4.0));
    float n = M_TFbm(p + 1.6 * w, 4.0);
    float3 col = lerp(float3(0.04, 0.008, 0.0), float3(0.9, 0.18, 0.01), smoothstep(0.38, 0.72, n));
    col += float3(1.0, 0.72, 0.25) * pow(smoothstep(0.58, 0.86, n), 3.0) * 1.2;
    float crust = smoothstep(0.42, 0.30, n);
    col = lerp(col, float3(0.05, 0.04, 0.04), crust * 0.85);
    return float4(col, 1.0);
}

// =============================================================================
// [2] Circuit
// =============================================================================
float4 M_Circuit(float2 uv, float t)
{
    const float cells = 16.0;
    float2 g = uv * cells;
    float2 id = M_Wrap(floor(g), cells);
    float2 f = frac(g) - 0.5;
    float h = M_Hash21(id);
    float h2 = M_Hash21(id + 11.3);
    float d = h < 0.4 ? abs(f.y) : h < 0.8 ? abs(f.x) : min(abs(f.x), abs(f.y));
    float trace = smoothstep(0.07, 0.035, d);
    float pad = smoothstep(0.17, 0.12, length(f)) * step(0.72, h2);
    float flow = pow(frac(h * 7.0 + (id.x + id.y) * 0.06 - t * 0.55), 10.0);
    float3 col = float3(0.01, 0.035, 0.03);
    col += trace * float3(0.04, 0.26, 0.20);
    col += trace * flow * float3(0.25, 1.0, 0.8) * 1.6;
    col += pad * float3(0.75, 0.6, 0.25);
    return float4(col, 1.0);
}

// =============================================================================
// [3] Marble
// =============================================================================
float4 M_Marble(float2 uv, float t)
{
    float n = M_TFbm(uv * 3.0 + float2(t * 0.02, 0.0), 3.0);
    float v = sin(uv.x * M_TAU * 2.0 + uv.y * M_TAU + n * 9.0 + t * 0.15);
    float vein = pow(1.0 - abs(v), 7.0);
    float3 col = lerp(float3(0.90, 0.88, 0.86), float3(0.12, 0.12, 0.15), vein);
    col += float3(0.9, 0.65, 0.25) * pow(1.0 - abs(v), 45.0) * 0.8;
    return float4(col, 1.0);
}

// =============================================================================
// [4] Plasma
// =============================================================================
float4 M_Plasma(float2 uv, float t)
{
    float2 x = uv * M_TAU;
    float v = sin(x.x * 2.0 + t) + sin(x.y * 3.0 - t * 1.3) + sin(x.x + x.y + t * 0.7) + sin(x.x * 2.0 - x.y * 3.0 + t * 0.9);
    float3 col = M_Cos(v * 0.25 + t * 0.05, float3(0.0, 0.33, 0.67));
    return float4(col, 1.0);
}

// =============================================================================
// [5] Holo Foil
// =============================================================================
float4 M_HoloFoil(float2 uv, float t)
{
    float n = M_TFbm(uv * 6.0, 6.0);
    float v = n * 2.0 + sin(M_TAU * (uv.x + uv.y)) * 0.3 + t * 0.15;
    float3 col = M_Cos(v, float3(0.0, 0.33, 0.67)) * 0.85;
    col *= 0.88 + 0.12 * sin(uv.y * M_TAU * 80.0 - t * 4.0);
    col += M_Stars(uv, 96.0, 0.08, t * 3.0) * 1.2;
    return float4(col, 1.0);
}

// =============================================================================
// [6] Electric
// =============================================================================
float4 M_Electric(float2 uv, float t)
{
    float3 col = float3(0.01, 0.015, 0.05);
    [unroll] for (int i = 0; i < 3; ++i)
    {
        float fi = float(i);
        float center = (fi + 0.5) / 3.0;
        float y = center + (M_TFbm(float2(uv.x * 4.0 + t * 0.9 * (fi + 1.0), fi * 3.1 + floor(t * 12.0) * 0.37), 4.0) - 0.5) * 0.28;
        float d = abs(uv.y - y);
        col += float3(0.35, 0.55, 1.0) * (0.0025 / max(d, 0.0015));
        col += float3(0.9, 0.95, 1.0) * smoothstep(0.004, 0.0, d);
    }
    return float4(col, 1.0);
}

// =============================================================================
// [7] Galaxy Swirl
// =============================================================================
float4 M_GalaxySwirl(float2 uv, float t)
{
    float2 q = uv - 0.5;
    float r = length(q) * 2.0;
    float a = atan2(q.y, q.x);
    float spiral = sin(a * 2.0 - log(r + 0.001) * 4.0 + t * 0.5);
    float arms = pow(0.5 + 0.5 * spiral, 3.0) * exp(-r * 2.2) * smoothstep(1.0, 0.25, r);
    float dust = M_TFbm(uv * 8.0 + float2(t * 0.01, 0.0), 8.0);
    float3 col = float3(0.008, 0.0, 0.025);
    col += arms * float3(0.55, 0.38, 1.0) * (0.4 + dust) * 1.6;
    col += exp(-r * 9.0) * float3(1.0, 0.85, 0.65) * 1.5;
    col += M_Stars(uv, 64.0, 0.25, t) * float3(0.85, 0.9, 1.0);
    return float4(col, 1.0);
}

// =============================================================================
// [8] Damascus
// =============================================================================
float4 M_Damascus(float2 uv, float t)
{
    float v = uv.y * M_TAU * 6.0 + sin(uv.x * M_TAU * 2.0 + t * 0.1) * 2.0 + M_TFbm(uv * 4.0, 4.0) * 6.0;
    float s = 0.5 + 0.5 * sin(v);
    float3 col = lerp(float3(0.16, 0.17, 0.19), float3(0.74, 0.76, 0.80), s * s);
    col += pow(s, 30.0) * float3(0.30, 0.34, 0.40);
    col *= 0.92 + 0.08 * sin(uv.x * M_TAU + t * 0.8);
    return float4(col, 1.0);
}

// =============================================================================
// [9] Liquid Chrome
// =============================================================================
float4 M_LiquidChrome(float2 uv, float t)
{
    float n = M_TFbm(uv * 3.0 + float2(t * 0.05, t * 0.03), 3.0);
    float w = M_TFbm(uv * 3.0 + n * 1.5 - t * 0.04, 3.0);
    float env = 0.5 + 0.5 * sin((w * 6.0 + t * 0.2) * M_TAU * 0.5);
    float3 col = lerp(float3(0.04, 0.045, 0.06), float3(0.95, 0.97, 1.0), pow(env, 3.0));
    col += float3(0.10, 0.25, 0.55) * smoothstep(0.3, 0.6, env) * (1.0 - env);
    return float4(col, 1.0);
}

// =============================================================================
// [10] Digital Rain
// =============================================================================
float4 M_DigitalRain(float2 uv, float t)
{
    const float cols = 32.0;
    float cx = floor(uv.x * cols);
    float hs = M_Hash21(float2(cx, 7.0));
    float y = frac(uv.y + t * (0.25 + hs * 0.35) + hs * 10.0);
    float2 g = M_Wrap(floor(uv * float2(cols, cols)), cols);
    float glyph = step(0.45, M_Hash21(g + floor(t * (6.0 + hs * 6.0))));
    float trail = pow(y, 5.0);
    float head = smoothstep(0.965, 1.0, y);
    float3 col = float3(0.0, 0.02, 0.01);
    col += float3(0.05, 1.0, 0.45) * glyph * trail * 0.85;
    col += float3(0.8, 1.0, 0.9) * glyph * head;
    return float4(col, 1.0);
}

// =============================================================================
// [11] Fire
// =============================================================================
float4 M_Fire(float2 uv, float t)
{
    float2 p = uv * 4.0;
    float n = M_TFbm(float2(p.x, p.y + t * 1.6) + M_TFbm(p - float2(0.0, t * 0.6), 4.0) * 0.8, 4.0);
    float k = saturate(pow(n, 1.6) * 1.8 - 0.15);
    float3 col = float3(k * 1.4, k * k * 0.85, pow(k, 4.0) * 0.6);
    return float4(saturate(col), 1.0);
}

// =============================================================================
// [12] Caustics
// =============================================================================
float4 M_Caustics(float2 uv, float t)
{
    float2 q = uv * M_TAU;
    [unroll] for (int k = 1; k <= 3; ++k)
    {
        float fk = float(k);
        q += float2(sin(q.y * fk + t * 0.8), cos(q.x * fk - t * 0.6)) * (0.6 / fk);
    }
    float v = sin(q.x * 2.0 + t) * sin(q.y * 2.0 - t * 0.7);
    float c = pow(1.0 - abs(v), 10.0);
    float3 col = float3(0.0, 0.12, 0.22) + float3(0.55, 0.9, 1.0) * c;
    return float4(col, 1.0);
}

// =============================================================================
// [13] Neon Grid
// =============================================================================
float4 M_NeonGrid(float2 uv, float t)
{
    float2 g = uv * 8.0 + float2(0.0, t * 0.5);
    float2 f = abs(frac(g) - 0.5);
    float line_d = 0.5 - max(f.x, f.y);
    float glow = 0.012 / max(line_d, 0.002) + smoothstep(0.04, 0.0, line_d);
    float3 hue = M_Cos(uv.x + uv.y + t * 0.05, float3(0.8, 0.3, 0.6));   // coeficientes inteiros: emenda
    float3 col = float3(0.02, 0.0, 0.04) + hue * glow;
    return float4(saturate(col), 1.0);
}

// =============================================================================
// [14] Fractal Pyramid  (lony, MIT; sobre "Fractal Pyramid" de bradjamesgrant)
// Adaptado: parametros fixos nos defaults do json original, paleta original
// (ciano -> magenta) no lugar do Palette do Starline.
// =============================================================================
float2 FP_Rotate2D(float2 p, float a)
{
    float c = cos(a), s = sin(a);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c);
}

float FP_MapFractal(float3 p, float t, float scaleMult)
{
    p /= scaleMult;
    [unroll(8)]
    for (int i = 0; i < 8; ++i)
    {
        float rotT = t * 0.2;
        p.xz = FP_Rotate2D(p.xz, rotT);
        p.xy = FP_Rotate2D(p.xy, rotT * 1.89);
        p.xz = abs(p.xz);
        p.xz -= 0.5;
    }
    return (dot(sign(p), p) / 5.0) * scaleMult;
}

float3 FP_Palette(float d) { return lerp(float3(0.2, 0.7, 0.9), float3(1.0, 0.0, 1.0), d); }

float4 FP_Evaluate(float2 uv, float time)
{
    const float speedMult = 1.0, glowMult = 1.5, scaleMult = 1.0;
    float t = time * speedMult;
    float2 pUv = uv - 0.5;
    float3 ro = float3(0.0, 0.0, -50.0);
    ro.xz = FP_Rotate2D(ro.xz, t);
    float3 cf = normalize(-ro);
    float3 cs = normalize(cross(cf, float3(0.0, 1.0, 0.0)));
    float3 cu = normalize(cross(cf, cs));
    float3 uuv = ro + cf * 3.0 + pUv.x * cs * 3.0 + pUv.y * cu * 3.0;
    float3 rd = normalize(uuv - ro);

    float dist = 0.0;
    float3 col = 0.0;
    [loop]
    for (int i = 0; i < 48; i++)
    {
        float3 p = ro + rd * dist;
        float d = FP_MapFractal(p, t, scaleMult) * 0.5;
        if (d < 0.02 || dist > 100.0) break;
        col += (FP_Palette(frac(length(p) * 0.1)) * glowMult) / (400.0 * max(d, 0.001));
        dist += d;
    }
    return float4(saturate(col), 1.0);
}

// =============================================================================
// Helpers dos materiais Starline (Hash/Noise/Fbm 2D + paleta propria: os slots
// de material rodam com Primary/Secondary brancos).
// =============================================================================
float Hash(float2 p)
{
    p = frac(p * float2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return frac((p.x + p.y) * p.x);
}

float Noise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1.0, 0.0)), u.x),
                lerp(Hash(i + float2(0.0, 1.0)), Hash(i + float2(1.0, 1.0)), u.x), u.y);
}

float Fbm(float2 p)
{
    float v = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 5; ++k) { v += a * Noise(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return v / 0.96875;
}

static const float4 MP_Primary = float4(0.10, 0.62, 1.00, 1.0);
static const float4 MP_Secondary = float4(1.00, 0.22, 0.78, 1.0);
float3 MP_Palette(float x) { return lerp(MP_Primary.rgb, MP_Secondary.rgb, saturate(x)); }

// =============================================================================
// [15] Opal  (exemplo "opal" do Starline, surface -> cor: perola iridescente)
// =============================================================================
float4 M_Opal(float2 uv, float t)
{
    const float ridges = 4.0, relief = 0.15, thickness = 0.5;
    float phase = uv.x * ridges * M_TAU + sin(uv.y * M_TAU) + t * 0.15;
    float3 n = normalize(float3(cos(phase) * relief, sin(uv.y * M_TAU) * relief * 0.3, 1.0));
    float3 l = normalize(float3(0.35, 0.45, 0.82));
    float diff = saturate(dot(n, l));
    float spec = pow(saturate(dot(reflect(-l, n), float3(0.0, 0.0, 1.0))), 24.0);
    float film = saturate(thickness + sin(phase) * 0.15);
    float3 irid = M_Cos(film * 1.6 + dot(n.xy, float2(2.0, 1.0)), float3(0.0, 0.33, 0.67));
    float3 albedo = lerp(MP_Primary.rgb, MP_Secondary.rgb, 0.15) * 0.5;
    float3 col = albedo * (0.35 + 0.65 * diff) + irid * 0.45 + spec * 0.6;
    return float4(saturate(col), 1.0);
}

// =============================================================================
// [16] Pulse  (exemplo "pulse" do Starline; frequencia inteira pra emendar)
// =============================================================================
float4 M_Pulse(float2 uv, float t)
{
    const float speed = 1.0, intensity = 1.0;
    float pulse = 0.5 + 0.5 * sin(t * speed + uv.x * M_TAU * 2.0);
    return float4(MP_Palette(pulse) * intensity, 1.0);
}
