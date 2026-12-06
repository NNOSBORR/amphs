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

// =============================================================================
// [17] Cinematic Black Hole  (Starline material do lony: cinematic_blackhole.hlsl)
// =============================================================================
float SCB_Param(int i)
{
    if (i == 0) return 1.000000;
    if (i == 1) return 1.000000;
    if (i == 2) return 1.000000;
    if (i == 3) return 1.000000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SCB_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SCB_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SCB_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SCB_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SCB_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Cinematic Black Hole Sky Shader für Starline
// Portiert von GLSL nach HLSL (Direction-basierte Himmelskuppel)
// =============================================================================

float SCB_hash21(float2 p)
{
    p = frac(p * float2(123.34, 345.45));
    p += dot(p, p + 34.345);
    return frac(p.x * p.y);
}

// -----------------------------------------------------------------------------
// Prozedurales Sternenfeld (Drei Dichteschichten)
// -----------------------------------------------------------------------------
float3 SCB_RenderStars(float2 uv)
{
    float3 col = float3(0.0, 0.0, 0.0);

    // 1. Kleine Sterne
    float2 p = uv * 85.0;
    float2 id = floor(p);
    float2 gv = frac(p) - 0.5;
    float h = SCB_hash21(id);
    float mask = step(0.965, h);
    float2 offset = float2(SCB_hash21(id + 17.13), SCB_hash21(id + 51.71)) - 0.5;
    float d = length(gv - offset * 0.65);
    float star = smoothstep(0.055, 0.0, d) * mask;
    star *= lerp(0.35, 1.25, frac(h * 71.37));
    col += float3(1.0, 0.88, 0.68) * star;

    // 2. Distante schwache Sterne
    p = uv * 170.0;
    id = floor(p);
    gv = frac(p) - 0.5;
    h = SCB_hash21(id + 91.7);
    mask = step(0.985, h);
    offset = float2(SCB_hash21(id + 13.7), SCB_hash21(id + 73.1)) - 0.5;
    d = length(gv - offset * 0.7);
    star = smoothstep(0.025, 0.0, d) * mask;
    col += float3(0.65, 0.75, 0.85) * star;

    // 3. Helle Vordergrundsterne
    p = uv * 32.0;
    id = floor(p);
    gv = frac(p) - 0.5;
    h = SCB_hash21(id + 123.0);
    mask = step(0.985, h);
    offset = float2(SCB_hash21(id + 3.1), SCB_hash21(id + 8.4)) - 0.5;
    d = length(gv - offset * 0.5);
    star = smoothstep(0.10, 0.0, d) * mask;
    col += float3(1.0, 0.92, 0.75) * star * 3.8;

    return col;
}

// -----------------------------------------------------------------------------
// Gravitationslinse (Verzerrung um das Zentrum)
// -----------------------------------------------------------------------------
float2 SCB_BlackHoleDistort(float2 uv, float lensingPower)
{
    float2 p = uv * 2.0;
    float r = length(p);

    float influence = (1.0 - smoothstep(0.18, 1.8, r)) * lensingPower;
    float angle = atan2(p.y, p.x);
    angle -= influence * 2.2;

    p = float2(cos(angle), sin(angle)) * r;
    float2 d = p * 5.0;
    float factor = 2.0 / max(length(d) - 1.0, 0.05);

    return lerp(uv, p * 1.25, saturate(factor * 0.5));
}

// -----------------------------------------------------------------------------
// Rotierende Akkretionsscheibe
// -----------------------------------------------------------------------------
float SCB_RotatingAccretionDisk(float2 uv, float radius, float t)
{
    float r = length(uv);

    float flowX = uv.x;
    float swirl = uv.y * uv.y * 4.0;
    float wave = sin(uv.x * 18.0 - t * 99.0);
    flowX += swirl * wave * 0.055;

    float diskWidth = 0.020 + r * 0.030;
    float disk = exp(-pow(abs(uv.y) / max(diskWidth, 1e-4), 2.0));

    float range = 1.0 - smoothstep(radius * 0.7, radius * 4.5, abs(flowX));
    disk *= range;

    float plasma = sin(flowX * 32.0 - t * 3.0 + uv.y * 18.0);
    plasma = 0.5 + 0.5 * plasma;

    float inner = exp(-abs(r - radius) * 25.0);
    disk *= (0.30 + plasma * 1.15);
    disk += inner * 1.5;

    return disk;
}

// -----------------------------------------------------------------------------
// Spiralförmiges Plasma-Glühen
// -----------------------------------------------------------------------------
float SCB_SpiralGlow(float2 uv, float radius, float t)
{
    float r = length(uv);
    float angle = atan2(uv.y, uv.x);

    float spiral = angle * 3.5 + r * 55.0 - t * 9.3;
    float s = 0.5 + 0.5 * sin(spiral);

    float radial = exp(-abs(r - radius * 0.45) * 8.0);
    float vertical = exp(-abs(uv.y) * 7.0);

    return s * radial * vertical;
}

// =============================================================================
// Einstiegspunkt für Starline
// =============================================================================
float3 SCB_EvaluateSky(float3 direction, float time)
{
    float diskBright   = SCB_Param(0);
    float speedMult    = SCB_Param(1);
    float lensingPower = SCB_Param(2);
    float ringGlowMult = SCB_Param(3);

    float t = time * speedMult;

    // Horizontale Platzierung des Zentrums (+X-Richtung)
    // direction.z zeigt in Starline nach oben (Himmelshöhe)
    float3 center = float3(1.0, 0.0, 0.0);
    float cosA = dot(direction, center);

    // Wenn der Strahl vom Schwarzen Loch abgewandt ist, rendern wir den Hintergrund
    if (cosA <= 0.05)
    {
        return SCB_SkyStarsFine(direction, 0.5, time);
    }

    // Tangentiale Planarprojektion um das Zentrum
    float2 uv = float2(direction.y, direction.z) / (cosA * 1.25);
    uv.y += 0.05;

    float r = length(uv);
    float radius = 0.215;

    // 1. Gravitationslinsen-Verzerrung
    float2 starUV = SCB_BlackHoleDistort(uv, lensingPower);
    starUV += t * 0.02;

    // 2. Kosmischer Hintergrund
    float3 col = float3(0.005, 0.004, 0.006);

    // Prozedurale Nebelstrukturen
    float neb1 = exp(-length((starUV - float2(-0.22, 0.12)) * float2(1.1, 0.65)) * 2.5);
    float neb2 = exp(-length((starUV - float2(0.22, 0.05)) * float2(1.0, 0.75)) * 2.8);
    float neb3 = exp(-length((starUV - float2(0.0, -0.25)) * float2(1.4, 0.6)) * 3.0);

    col += float3(0.14, 0.025, 0.012) * neb1 * 5.0;
    col += float3(0.015, 0.055, 0.025) * neb2 * 5.0;
    col += float3(0.055, 0.012, 0.035) * neb3 * 5.0;

    // Sterne im Hintergrund einmischen
    col += SCB_RenderStars(starUV);

    // 3. Akkretionsscheibe
    float disk = SCB_RotatingAccretionDisk(uv, radius, t);
    float3 diskColor = lerp(float3(1.0, 0.08, 0.015), float3(1.0, 0.78, 0.30), saturate(disk * 0.55));
    col += diskColor * disk * (0.75 * diskBright);

    // 4. Spiralplasma
    float spiral = SCB_SpiralGlow(uv, radius, t);
    col += float3(1.0, 0.16, 0.025) * spiral * (1.15 * diskBright);

    // 5. Horizontales Scheibenglühen
    float diskGlow = exp(-abs(uv.y) * 28.0) * exp(-abs(uv.x) * 5.0);
    col += float3(1.0, 0.13, 0.02) * diskGlow * (2.55 * diskBright);

    // 6. Photonenring (Hauptring)
    float ringDist = abs(r - radius);
    float ring = 1.0 - smoothstep(0.0015, 0.019, ringDist);
    float hot = exp(-abs(uv.y) * 11.0);
    float3 ringColor = lerp(float3(1.0, 0.28, 0.06), float3(1.0, 0.95, 0.78), hot);
    col += ringColor * ring * (3.0 * ringGlowMult);

    // Ringglühen
    float ringGlow = exp(-ringDist * 45.0);
    col += float3(1.0, 0.20, 0.035) * ringGlow * (5.65 * ringGlowMult);

    // 7. Zweiter innerer Photonenring
    float ringDist2 = abs(r - radius * 0.91);
    float ring2 = 1.0 - smoothstep(0.0015, 0.005, ringDist2);
    float hot2 = exp(-abs(uv.y) * 8.0);
    float3 ringColor2 = lerp(float3(1.0, 0.28, 0.06), float3(1.0, 0.95, 0.78), hot2);
    col += ringColor2 * ring2 * (3.0 * ringGlowMult);

    // 8. Horizontaler Lichtstreif
    float beam = exp(-abs(uv.y) * 55.0) * (1.0 - smoothstep(0.025, 0.45, abs(uv.x)));
    col += float3(1.0, 0.72, 0.32) * beam * 5.3;

    float streak = exp(-abs(uv.y) * 28.0) * exp(-abs(uv.x) * 5.5);
    col += float3(1.0, 0.18, 0.025) * streak * 1.35;

    // 9. Äußeres Halo & Globales Leuchten
    float hole = saturate(1.0 - smoothstep(radius - 0.004, radius + 0.003, r));
    float halo = exp(-abs(r - radius) * 95.0) * hole;
    col += float3(1.0, 0.22, 0.045) * halo * 0.55;

    float glow = (1.0 / (1.0 + r * r * 160.0)) * (1.0 - hole);
    col += float3(1.0, 0.16, 0.025) * glow * (2.55 * ringGlowMult);

    // 10. Ereignishorizont (Schwarzer Kern)
    col = lerp(col, float3(0.0002, 0.0002, 0.0002), hole);

    // 11. Reinhard-Tonemapping
    col = col / (1.0 + col);
    col = pow(max(col, 0.0), 0.90);

    // Weiches Ausblenden an den Rändern des Gesichtsfelds in die Starline-Sterne
    float edgeMask = smoothstep(0.05, 0.35, cosA);
    float3 nativeStars = SCB_SkyStarsFine(direction, 0.6, time);

    return lerp(nativeStars, col, edgeMask);
}

// Material Shader Einstiegspunkt
float4 SCB_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SCB_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [18] Cosmic Glow  (Starline material do lony: cosmic_glow_marcher.hlsl)
// =============================================================================
float SCG_Param(int i)
{
    if (i == 0) return 1.000000;
    if (i == 1) return 1.000000;
    if (i == 2) return 40.000000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SCG_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SCG_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SCG_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SCG_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SCG_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Cosmic Glow Marcher Sky Shader für Starline
// Portiert von GLSL nach HLSL
// =============================================================================

static const float3x3 SCG_ROT = float3x3(
     0.78741948, -0.22578890,  0.57357644,
     0.56502719, -0.10757387, -0.81802942,
     0.24640381,  0.96821859,  0.04287111
);

// Approximation der tanh-Funktion für float3
float3 SCG_Tanh3(float3 x)
{
    float3 exp2x = exp(2.0 * clamp(x, -10.0, 10.0));
    return (exp2x - 1.0) / (exp2x + 1.0);
}

float3 SCG_EvaluateSky(float3 direction, float time)
{
    float speedMult   = SCG_Param(0);
    float glowMult    = SCG_Param(1);
    int maxSteps      = int(SCG_Param(2));

    float tTime = time * speedMult;

    // In Starline ist direction bereits der normalisierte 3D-Blickrichtungsvektor (Z ist oben)
    // Wir multiplizieren mit der Rotationsmatrix aus dem Shader
    float3 rd = mul(SCG_ROT, normalize(direction));
    float3 tp = float3(tTime * 0.95, 0.0, 0.0);

    float t = 0.0;
    float3 radiance = float3(0.0, 0.0, 0.0);

    // Raymarching-Schleife
    [loop]
    for (int i = 0; i < 60; ++i)
    {
        if (i >= maxSteps || t > 51.0)
            break;

        float3 p = rd * t + float3(1.98, 5.98, 4.57);

        // Cosinus-Displacement-Schritte
        p += 1.50700935 * p.y * cos(p.yzx * 0.85600000 - tp);
        p += 1.40841995 * p.y * cos(p.yzx * 0.91592000 - tp);
        p += 1.31628033 * p.y * cos(p.yzx * 0.98003440 - tp);

        float d = 0.02
                + abs(length(p.xz) + 0.86 * p.y - 0.61)
                * 0.1111111111;

        float3 emission = (sin(float3(5.0, 0.0, 2.0) - p.y) + 2.0) * (1.27 / max(d, 1e-4));

        if (any(isnan(emission)) || any(isinf(emission)) || isnan(d) || isinf(d))
            break;

        radiance += emission;
        t += min(d, 1000.0);
    }

    // Farbaufbereitung & Helligkeitsbegrenzung
    float3 x = min(
        radiance * radiance * (5.9188564e-7 * glowMult),
        float3(40.0, 40.0, 40.0)
    );

    float3 finalColor = SCG_Tanh3(x);

    // Nahtloses Einblenden mit den Starline-Hintergrundsternen an den Rändern
    float3 stars = SCG_SkyStarsFine(direction, 0.5, time);
    float glowMask = saturate(length(finalColor));

    return lerp(stars, finalColor, glowMask);
}

// Material Shader Einstiegspunkt
float4 SCG_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SCG_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [19] Fire Vortex  (Starline material do lony: fire_vortex.hlsl)
// =============================================================================
float SFV_Param(int i)
{
    if (i == 0) return 1.000000;
    if (i == 1) return 1.500000;
    if (i == 2) return 1.200000;
    if (i == 3) return 0.800000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SFV_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SFV_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SFV_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SFV_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SFV_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Volumetric Fire Vortex Sky Shader für Starline
// Portiert von GLSL/Code-Golf nach HLSL
// =============================================================================

float2x2 SFV_Rot2D(float angle)
{
    float c = cos(angle);
    float s = sin(angle);
    return float2x2(c, -s, s, c);
}

// Approximation der tanh-Funktion für float4 (fehlt standardmäßig in manchen HLSL-Profilen)
float4 SFV_TanhApprox(float4 x)
{
    float4 exp2x = exp(2.0 * clamp(x, -10.0, 10.0));
    return (exp2x - 1.0) / (exp2x + 1.0);
}

float3 SFV_EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus dem JSON
    float speedMult  = SFV_Param(0);
    float brightness = SFV_Param(1);
    float flameScale = SFV_Param(2);
    float blueCore   = SFV_Param(3);

    // Zeit skalieren
    float T = time * speedMult;

    // Koordinatenausrichtung:
    // Der Original-Shader schaut entlang der Z-Achse nach vorne.
    // In Starline zeigt direction.z nach oben. Wir mappen so, dass der Feuerwirbel
    // imposant am Horizont vor uns aufragt.
    float3 rayDir = normalize(float3(direction.x, direction.z, direction.y));

    // Raymarching-Variablen
    float z = 0.0;
    float4 O = float4(0.0, 0.0, 0.0, 0.0);

    // 45 Schritte für flüssige 60+ FPS in der Cubemap (Original: 90)
    [loop]
    for (int i = 0; i < 45; i++)
    {
        // Strahlposition berechnen und Ursprung anpassen
        float3 p = (z * rayDir) / flameScale;
        p.z += 9.0;
        float3 t = p;

        float3 Z = float3(6.0 * T, 0.0, 0.0);
        float d = 2.0;
        float a = (p.y - length(p.xz)) / d - T;

        // Wirbeldrehung der XZ-Ebene (Original GLSL: mat2(cos(a+T+vec4(0,5,8,0))))
        p.xz = mul(SFV_Rot2D(a + T), p.xz);

        // Fraktale Flammen-Faltung
        [unroll(8)]
        while (d < 4.0)
        {
            p += sin(p.yzx * d - Z) / d;
            d /= 0.9;
        }

        // Distanzfunktion zur Röhre/Flammensäule
        float dist = min(length(p.xz), 8.0 - abs(p.y)) / 15.0 / (2.0 + cos(a));
        z += dist;

        // Farbakkumulation (Gelb/Orange mit bläulichem Tiefenanteil)
        float denom = max(1e-4, length(t.xz - (p.xz * 0.5 + 3.0) * sin(a)));
        float4 flameCol = float4(7.0, 5.0, z * blueCore, 0.0);
        
        O += flameCol * (dist / denom) * brightness;
    }

    // Tonemapping-Formel aus dem Original-Shader: tanh(O^2 / 1000)
    float4 finalCol = SFV_TanhApprox((O * O) / 1000.0);

    // Dezenter Sternenhimmel im Hintergrund, wo keine Flammen sind
    float3 stars = SFV_SkyStarsFine(direction, 0.5, time);
    float skyMask = saturate(1.0 - length(finalCol.rgb));

    return finalCol.rgb + stars * skyMask;
}

// Material Shader Einstiegspunkt
float4 SFV_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SFV_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [20] Gargantua Disk  (Starline material do lony: gargantua.hlsl)
// =============================================================================
float SGA_Param(int i)
{
    if (i == 0) return 0.800000;
    if (i == 1) return 1.500000;
    if (i == 2) return 0.300000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SGA_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SGA_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SGA_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SGA_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SGA_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

float3 SGA_TonemapAndGrade(float3 color)
{
    // Portiert aus der originalen GLSL mainImage-Farbkorrektur
    color = pow(max(color, 0.0), 1.5);
    color = color / (1.0 + color);
    color = pow(max(color, 0.0), 1.0 / 1.5);

    // S-Curve Kontrast
    color = lerp(color, color * color * (3.0 - 2.0 * color), 1.0);
    color = pow(max(color, 0.0), float3(1.3, 1.2, 1.0));
    color = saturate(color * 1.01);

    return color;
}

float3 SGA_EvaluateSky(float3 direction, float time)
{
    float diskSize = SGA_Param(0);
    float glowPower = SGA_Param(1);
    float rotSpeed = SGA_Param(2);

    // Z-Achse ist oben, Akkretionsscheibe liegt horizontal um den Äquator
    float diskDist = abs(direction.z) * (12.0 / diskSize);
    
    // Prozeduraler Glow (Ersatz für den Multi-Octave Bloom Sampler)
    float innerGlow = exp(-diskDist * 1.5);
    float outerGlow = exp(-diskDist * 0.35) * 0.4;
    float bloomFake = (innerGlow + outerGlow) * glowPower;

    // Horizontale Rotation und Noise-Struktur für Gaswolken/Jets
    float angle = atan2(direction.y, direction.x) + time * rotSpeed;
    float3 noisePos = float3(direction.xy * 3.0, angle);
    float gasDetail = SGA_Fbm3(noisePos) * 0.5 + 0.5;

    // Farbverlauf: MP_Primary/MP_Secondary über MP_Palette() mit Schichtung
    float diskMask = saturate(bloomFake * gasDetail);
    float3 diskColor = MP_Palette(saturate(innerGlow * 1.2)) * bloomFake;
    
    // Hintergrundsterne hinzufügen
    float3 stars = SGA_SkyStarsFine(direction, 0.6, time);

    // Zusammenführung
    float3 finalColor = diskColor + stars;

    // Wende die originale Tonalitätskurve an
    return SGA_TonemapAndGrade(finalColor);
}

// Material Shader Einstiegspunkt
float4 SGA_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SGA_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [21] Kerr Black Hole  (Starline material do lony: kerr_blackhole.hlsl)
// =============================================================================
float SKB_Param(int i)
{
    if (i == 0) return 1.500000;
    if (i == 1) return 0.500000;
    if (i == 2) return 1.400000;
    if (i == 3) return 2.500000;
    if (i == 4) return 1.000000;
    if (i == 5) return 0.350000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SKB_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SKB_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SKB_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SKB_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SKB_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// --- Tonemapping & Color Grading (aus dem originalen Image-Shader) ---
float3 SKB_ApplyTonemapping(float3 color)
{
    // Kompressionskurve
    color = pow(max(color, 0.0), 1.5);
    color = color / (1.0 + color);
    color = pow(max(color, 0.0), 1.0 / 1.5);

    // S-Kurven-Kontrast
    color = lerp(color, color * color * (3.0 - 2.0 * color), 1.0);
    color = pow(max(color, 0.0), float3(1.3, 1.20, 1.0));
    color = saturate(color * 1.01);
    color = pow(max(color, 0.0), 0.7 / 2.2);

    return color;
}

// Kelvin nach RGB-Approximation (aus Buffer A)
float3 SKB_KelvinToRgb(float Kelvin)
{
    if (Kelvin < 1000.0) return float3(0.0, 0.0, 0.0);
    float Teff = (Kelvin - 6500.0) / (6500.0 * Kelvin * 2.2);
    float3 col = float3(exp(2.055e4 * Teff), exp(2.634e4 * Teff), exp(3.301e4 * Teff));
    float bScale = 1.0 / max(max(1.5 * col.r, col.g), col.b);
    return saturate(col * bScale);
}

// 3D-Rotationsmatrix um eine Achse
float3x3 SKB_AngleAxis3x3(float angle, float3 axis)
{
    float s = sin(angle);
    float c = cos(angle);
    float oc = 1.0 - c;
    return float3x3(
        oc * axis.x * axis.x + c,          oc * axis.x * axis.y - axis.z * s,  oc * axis.z * axis.x + axis.y * s,
        oc * axis.x * axis.y + axis.z * s,  oc * axis.y * axis.y + c,          oc * axis.y * axis.z - axis.x * s,
        oc * axis.z * axis.x - axis.y * s,  oc * axis.y * axis.z + axis.x * s,  oc * axis.z * axis.z + c
    );
}

// Haupteinstiegspunkt für Starline Sky-Shader
float3 SKB_EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON auslesen
    float diskBright     = SKB_Param(0);
    float rotSpeed       = SKB_Param(1);
    float beamingFac     = SKB_Param(2);
    float ringBoost      = SKB_Param(3);
    float lensingScale   = SKB_Param(4);
    float diskTiltAngle  = SKB_Param(5);

    // Position des Schwarzen Lochs am Himmelsgewölbe (+X-Richtung)
    float3 bhCenter = float3(1.0, 0.0, 0.0);

    // Scheiben-Orientierung mit konfigurierbarem Neigungswinkel
    float3 bhUp = normalize(float3(0.0, sin(diskTiltAngle), cos(diskTiltAngle)));
    float3 bhRight = normalize(cross(bhCenter, bhUp));
    bhUp = normalize(cross(bhRight, bhCenter));

    // Projektion und Impact-Parameter relativ zum Zentrum
    float cosTheta = dot(direction, bhCenter);
    float3 relDir = direction - bhCenter * cosTheta;
    float impact = length(relDir);
    float3 impactNorm = (impact > 1e-6) ? (relDir / impact) : bhRight;

    // Radien (Ereignishorizont, Photonenring, Akkretionsscheibe)
    float Rs       = 0.20;           // Schwarzschild-Horizontradius
    float rPhoton  = Rs * 1.5;       // Photonenring
    float rDiskIn  = Rs * 2.1;       // ISCO (Innerer stabiler Orbit)
    float rDiskOut = Rs * 8.0;       // Äußerer Scheibenrand

    // Gravitationslinseneffekt: Strahlablenkung basierend auf Einsteins Näherung 4M/b
    float deflection = (4.0 * Rs * lensingScale) / max(impact, 0.015);
    float3 bentRay = normalize(direction - impactNorm * deflection * 0.12);

    // 1. Schatten des Schwarzen Lochs (Ereignishorizont)
    if (impact < Rs)
    {
        return float3(0.0, 0.0, 0.0);
    }

    // 2. Photonenring
    float ringDelta = abs(impact - rPhoton);
    float ringIntensity = exp(-ringDelta * 100.0) * ringBoost;
    float3 photonRingCol = float3(1.4, 1.2, 1.0) * ringIntensity;

    // 3. Akkretionsscheiben-Schnitt (Relativistischer Lichtkegel)
    float diskPlaneDist = abs(dot(bentRay, bhUp));
    float virtualRadius = impact / max(diskPlaneDist, 0.05);

    float3 diskColor = float3(0.0, 0.0, 0.0);

    if (virtualRadius >= rDiskIn && virtualRadius <= rDiskOut)
    {
        // Polarkoordinaten auf der Scheibe
        float phi = atan2(dot(impactNorm, bhRight), dot(impactNorm, cross(bhUp, bhRight)));
        float currentAngle = phi + time * rotSpeed;

        // Prozedurale Gas-Turbulenz via Noise
        float3 noiseSample = float3(cos(currentAngle) * virtualRadius * 3.5, 
                                    sin(currentAngle) * virtualRadius * 3.5, 
                                    virtualRadius * 0.8);
        float gasDensity = SKB_Fbm3(noiseSample) * 0.5 + 0.5;

        // Doppler-Beaming (relativistische Scheinhelligkeit der rotierenden Scheibe)
        float vProj = dot(impactNorm, bhRight);
        float dopplerShift = 1.0 + beamingFac * vProj;
        dopplerShift = max(dopplerShift, 0.08);

        // Temperaturgradient (innen heiß/blau, außen kühler/rot)
        float radialNorm = saturate((virtualRadius - rDiskIn) / (rDiskOut - rDiskIn));
        float effectiveKelvin = lerp(14000.0, 2200.0, radialNorm) * dopplerShift;
        float3 blackbodyCol = SKB_KelvinToRgb(effectiveKelvin);

        // Dämpfung an Innen- und Außenkante
        float edgeMask = smoothstep(rDiskIn, rDiskIn * 1.25, virtualRadius) * 
                         smoothstep(rDiskOut, rDiskOut * 0.65, virtualRadius);
        float verticalFalloff = exp(-diskPlaneDist * 40.0);

        // Endhelligkeit der Scheibe mit relativistischem Boost (~ doppler^3.5)
        float finalLuminance = edgeMask * verticalFalloff * gasDensity * 
                               pow(dopplerShift, 3.5) * diskBright * 3.0;

        diskColor = blackbodyCol * finalLuminance;
    }

    // 4. Hintergrundsterne (gekrümmt durch das Gravitationsfeld)
    float3 backgroundStars = SKB_SkyStarsFine(bentRay, 0.7, time);

    // 5. Kombination aller Komponenten & Tonemapping
    float3 combined = diskColor + photonRingCol + backgroundStars;
    return SKB_ApplyTonemapping(combined);
}

// Material Shader Einstiegspunkt
float4 SKB_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SKB_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [22] Schwarzschild  (Starline material do lony: schwarzschild_blackhole.hlsl)
// =============================================================================
float SSB_Param(int i)
{
    if (i == 0) return 1.200000;
    if (i == 1) return 0.800000;
    if (i == 2) return 1.000000;
    if (i == 3) return 2.000000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SSB_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SSB_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SSB_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SSB_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SSB_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Relativistic Black Hole with Accretion Disk for Starline
// Portiert aus GLSL Multi-Pass (Buffer A/B/Image SSB_Tonemap)
// =============================================================================

static const float SSB_TAU = 6.28318530718;
static const float SSB_PI  = 3.14159265359;

// --- Tonemapping aus dem originalen Image-Shader ---
float3 SSB_Tonemap(float3 color)
{
    const float toeStrength    = 0.2;
    const float toeLength      = (0.2 * 0.2) / 2.0;
    const float linearSlope    = 1.0;
    const float linearLength   = 0.5;
    const float shoulderCurve  = 0.6;
    const float shoulderLength = 1.0;

    const float toeX = toeLength;
    const float toeY = linearSlope * toeLength * (1.0 - toeStrength);
    const float toePower = 1.0 / (1.0 - toeStrength);

    const float tim = 1.0 / toeX;
    const float tom = toeY;

    const float lm = linearSlope;
    const float la = toeY - toeY * toePower;

    const float shoulderX = linearLength * (1.0 - toeY) / linearSlope + toeX;
    const float shoulderY = linearLength * (1.0 - toeY) + toeY;

    const float sim = linearSlope * shoulderLength / (1.0 - shoulderY);
    const float sia = -sim * shoulderX;
    const float som = (1.0 - shoulderY) / shoulderLength;
    const float soa = shoulderY;

    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        if (color[i] < toeX)
        {
            color[i] = tom * pow(max(0.0, tim * color[i]), toePower);
        }
        else if (color[i] < shoulderX)
        {
            color[i] = lm * color[i] + la;
        }
        else
        {
            float val = sim * color[i] + sia;
            val /= pow(pow(max(0.0, val), 1.0 / shoulderCurve) + 1.0, shoulderCurve);
            color[i] = som * val + soa;
        }
    }
    return color;
}

// Analytische Planck-Blackbody-Approximation (Ersatz für 441-Wellenlängen Buffer A LUT)
float3 SSB_BlackbodyAnalytic(float T, float shift)
{
    float effT = T * shift;
    if (effT < 600.0) return float3(0.0, 0.0, 0.0);

    // Planck-basierte spektrale Farbinterpolation
    float x = saturate((effT - 1000.0) / 14000.0);
    float3 colCold = float3(1.5, 0.35, 0.02); // ~2500K Orange-Rot
    float3 colMid  = float3(1.4, 1.15, 0.85); // ~6500K Weiss-Gelb
    float3 colHot  = float3(0.8, 1.1, 1.8);   // ~15000K Blau

    float3 baseCol = (x < 0.35) ? lerp(colCold, colMid, x / 0.35) 
                                : lerp(colMid, colHot, (x - 0.35) / 0.65);

    // Stefan-Boltzmann-Skalierung für Helligkeit proportional zur Verschiebung
    return baseCol * pow(shift, 3.5);
}

// Prozedurales FBM für Dichte und Turbulenz (ersetzt iChannel0 3D-Noise)
float SSB_DiskNoise(float3 p)
{
    float n = SSB_Fbm3(p);
    float n2 = SSB_Fbm3(p * 2.0 + float3(1.2, 4.3, 0.5));
    return saturate(n * 0.7 + n2 * 0.3);
}

float3 SSB_EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON
    float diskBrightness = SSB_Param(0);
    float flowSpeed      = SSB_Param(1);
    float dopplerMult    = SSB_Param(2);
    float photonBoost    = SSB_Param(3);

    // Zentrum des Schwarzen Lochs am Himmelsgewölbe (+X-Richtung)
    float3 bhCenter = float3(1.0, 0.0, 0.0);

    // Neigung der Scheibenachse
    float3 bhUp = normalize(float3(0.0, 0.35, 0.94));
    float3 bhRight = normalize(cross(bhCenter, bhUp));
    bhUp = normalize(cross(bhRight, bhCenter));

    // Impact-Parameter (Winkelabstand am Himmel)
    float cosTheta = dot(direction, bhCenter);
    float3 relDir = direction - bhCenter * cosTheta;
    float impact = length(relDir);
    float3 impactNorm = (impact > 1e-6) ? (relDir / impact) : bhRight;

    // Physikalische Schwarzschild-Radien
    float Rs       = 0.20;       // Horizont
    float rPhoton  = Rs * 1.5;   // Photonenring
    float rDiskIn  = Rs * 2.2;   // ISCO
    float rDiskOut = Rs * 7.5;   // Äußerer Scheibenrand

    // Gravitationslinsen-Ablenkung (Einstein-Winkel 4M/b)
    float deflection = (4.0 * Rs) / max(impact, 0.02);
    float3 bentRay = normalize(direction - impactNorm * deflection * 0.14);

    // 1. Ereignishorizont (Vollschatten)
    if (impact < Rs)
    {
        return float3(0.0, 0.0, 0.0);
    }

    // 2. Photonenring (Dünner, hochenergetischer Ring)
    float ringDelta = abs(impact - rPhoton);
    float ringIntensity = exp(-ringDelta * 95.0) * photonBoost;
    float3 ringColor = float3(1.3, 1.15, 1.0) * ringIntensity;

    // 3. Schnitt mit der Akkretionsscheibenebene
    float diskPlaneDist = abs(dot(bentRay, bhUp));
    float rProj = impact / max(diskPlaneDist, 0.045);

    float3 diskLuminance = float3(0.0, 0.0, 0.0);

    if (rProj >= rDiskIn && rProj <= rDiskOut)
    {
        float phi = atan2(dot(impactNorm, bhRight), dot(impactNorm, cross(bhUp, bhRight)));
        
        // Spiraldrehung nach innen (wie im Original Buffer B)
        float spiralAngle = phi - 5.0 / sqrt(max(rProj, 0.1));
        float flowTime = time * flowSpeed;
        float rotCoord = spiralAngle + flowTime * 0.5;

        // Koordinatensystem für volumetrisches Rauschen
        float3 uvw = float3(cos(rotCoord) * rProj * 2.5, sin(rotCoord) * rProj * 2.5, rProj);
        float noiseDens = SSB_DiskNoise(uvw);

        // Relativistischer Doppler-Shift (Orbitalgeschwindigkeit ~ 1/sqrt(r))
        float vOrbital = 0.45 / sqrt(max(rProj / Rs, 1.0));
        float dopplerVel = vOrbital * dot(impactNorm, bhRight) * dopplerMult;
        float dopplerShift = sqrt((1.0 + dopplerVel) / max(1.0 - dopplerVel, 0.05));

        // Gravitative Rotverschiebung (1 - 2M/r)^0.5
        float gravShift = sqrt(max(0.01, 1.0 - Rs / rProj));
        float totalShift = dopplerShift * gravShift;

        // Temperaturprofil: Heiß am inneren Rand, abkühlend nach außen
        float radialNorm = saturate((rProj - rDiskIn) / (rDiskOut - rDiskIn));
        float diskTemperature = lerp(9000.0, 2200.0, radialNorm);

        // Planck-Emission berechnen
        float3 emission = SSB_BlackbodyAnalytic(diskTemperature, totalShift);

        // Geometrische Dichte und vertikaler Abfall
        float diskThickness = 0.035 * (1.0 + radialNorm * 1.5);
        float vertDensity = exp(-diskPlaneDist / max(diskThickness, 0.005));
        float edgeFade = smoothstep(rDiskIn, rDiskIn * 1.25, rProj) * smoothstep(rDiskOut, rDiskOut * 0.7, rProj);

        float density = edgeFade * vertDensity * noiseDens;
        float opticalDepth = density * 2.5;

        // Akkumulation
        diskLuminance = emission * opticalDepth * diskBrightness;
    }

    // 4. Sternenhimmel im Hintergrund mit Linsenverzerrung
    float3 stars = SSB_SkyStarsFine(bentRay, 0.7, time);

    // 5. Gesamtbild & Tonemapping
    float3 finalRgb = diskLuminance + ringColor + stars;
    return SSB_Tonemap(finalRgb);
}

// Material Shader Einstiegspunkt
float4 SSB_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SSB_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [23] Star Nest  (Starline material do lony: star_nest.hlsl)
// =============================================================================
float SSN_Param(int i)
{
    if (i == 0) return 1.000000;
    if (i == 1) return 1.200000;
    if (i == 2) return 0.530000;
    if (i == 3) return 0.850000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SSN_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SSN_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SSN_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SSN_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SSN_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Star Nest Sky Shader für Starline
// Original von Pablo Román Andrioli (MIT License)
// Portiert von GLSL nach HLSL (Vollsphärische Auswertung)
// =============================================================================

#define SSN_ITERATIONS 15
#define SSN_VOLSTEPS 18
#define SSN_STEPSIZE 0.1
#define SSN_TILE 0.850
#define SSN_DARKMATTER 0.300
#define SSN_DISTFADING 0.730

float3 SSN_EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON
    float speedMult  = SSN_Param(0);
    float brightMult = SSN_Param(1);
    float forma      = SSN_Param(2);
    float satLevel   = SSN_Param(3);

    // Zeit für Flug durch das Fraktal
    float t = time * 0.010 * speedMult + 0.25;

    // In Starline ist direction bereits der normalisierte 3D-Strahl (Z ist oben)
    float3 dir = normalize(direction);

    // Kamera-Ursprung wandert durch den Raum
    float3 fromPos = float3(1.0, 0.5, 0.5) + float3(t * 2.0, t, -2.0);

    float s = 0.1;
    float fade = 1.0;
    float3 v = float3(0.0, 0.0, 0.0);
    float baseBrightness = 0.0015 * brightMult;

    // Volumetrisches Raymarching durch das fraktale Gitter
    [loop]
    for (int r = 0; r < SSN_VOLSTEPS; r++)
    {
        float3 p = fromPos + s * dir * 0.5;

        // Fraktale Spiegelfaltung (Tiling Fold)
        // HLSL fmod kann negativ sein, daher abs(SSN_TILE - fmod)
        p = abs(float3(SSN_TILE, SSN_TILE, SSN_TILE) - fmod(abs(p), float3(SSN_TILE * 2.0, SSN_TILE * 2.0, SSN_TILE * 2.0)));

        float pa = 0.0;
        float a = 0.0;

        [unroll(15)]
        for (int i = 0; i < SSN_ITERATIONS; i++)
        {
            // Die Kernformel: Invertierte Kugelspiegelung
            p = abs(p) / max(dot(p, p), 1e-4) - forma;
            a += abs(length(p) - pa);
            pa = length(p);
        }

        // Dunkle Materie / Nebelblockade
        float dm = max(0.0, SSN_DARKMATTER - a * a * 0.001);
        a *= a * a; // Kontrast verstärken

        if (r > 6)
        {
            fade *= (1.0 - dm);
        }

        v += fade;
        // Färbung basierend auf Distanz & Tiefe
        v += float3(s, s * s, s * s * s * s) * (a * baseBrightness * fade);

        fade *= SSN_DISTFADING;
        s += SSN_STEPSIZE;
    }

    // Sättigung anpassen
    float3 col = lerp(float3(length(v), length(v), length(v)), v, satLevel);

    // Grundhelligkeit skalieren (Original: v * 0.01)
    return saturate(col * 0.01);
}

// Material Shader Einstiegspunkt
float4 SSN_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SSN_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [24] Synthwave Sunset  (Starline material do lony: synthwave_sunset.hlsl)
// =============================================================================
float SSW_Param(int i)
{
    if (i == 0) return 10.000000;
    if (i == 1) return 0.200000;
    if (i == 2) return 1.500000;
    if (i == 3) return 1.000000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SSW_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SSW_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SSW_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SSW_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SSW_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Synthwave Sunset Sky Shader für Starline
// Portiert von GLSL nach HLSL (direction.z zeigt nach oben)
// =============================================================================

float SSW_pow512(float a)
{
    a *= a; // ^2
    a *= a; // ^4
    a *= a; // ^8
    a *= a; // ^16
    a *= a; // ^32
    a *= a; // ^64
    a *= a; // ^128
    a *= a; // ^256
    return a * a;
}

float SSW_pow1d5(float a)
{
    return a * sqrt(max(0.0, a));
}

float SSW_hash21(float2 co)
{
    return frac(sin(dot(co, float2(1.9898, 7.233))) * 45758.5433);
}

float SSW_amp(float2 p)
{
    return smoothstep(1.0, 8.0, abs(p.x));   
}

float SSW_hash(float2 uv, float jTime)
{
    float a = SSW_amp(uv);
    float w = (a > 0.0) ? (1.0 - 0.4 * SSW_pow512(0.51 + 0.49 * sin((0.02 * (uv.y + 0.5 * uv.x) - jTime) * 2.0))) : 0.0;
    return (a > 0.0) ? (a * SSW_pow1d5(SSW_hash21(uv)) * w) : 0.0;
}

float SSW_edgeMin(float dx, float2 da, float2 db, float2 uv)
{
    return min(min((1.0 - dx) * db.y, da.x), da.y);
}

float2 SSW_trinoise(float2 uv, float jTime)
{
    const float sq = sqrt(3.0 / 2.0);
    uv.x *= sq;
    uv.y -= 0.5 * uv.x;
    float2 d = frac(uv);
    uv -= d;

    bool c = dot(d, float2(1.0, 1.0)) > 1.0;

    float2 dd = 1.0 - d;
    float2 da = c ? dd : d;
    float2 db = c ? d : dd;
    
    float nn = SSW_hash(uv + float(c), jTime);
    float n2 = SSW_hash(uv + float2(1.0, 0.0), jTime);
    float n3 = SSW_hash(uv + float2(0.0, 1.0), jTime);

    float nmid = lerp(n2, n3, d.y);
    float ns   = lerp(nn, c ? n2 : n3, da.y);
    float dx   = da.x / max(1e-5, db.y);
    return float2(lerp(ns, nmid, dx), SSW_edgeMin(dx, da, db, uv + d));
}

float2 SSW_mapTerrain(float3 p, float jTime)
{
    float2 n = SSW_trinoise(p.xz, jTime);
    return float2(p.y - 2.0 * n.x, n.y);
}

float3 SSW_grad(float3 p, float jTime)
{
    const float2 e = float2(0.005, 0.0);
    float a = SSW_mapTerrain(p, jTime).x;
    return float3(
        SSW_mapTerrain(p + e.xyy, jTime).x - a,
        SSW_mapTerrain(p + e.yxy, jTime).x - a,
        SSW_mapTerrain(p + e.yyx, jTime).x - a
    ) / e.x;
}

float2 SSW_intersect(float3 ro, float3 rd, float jTime)
{
    float d = 0.0;
    float h = 0.0;
    
    // Optimierte Schrittanzahl für stabile 60+ FPS
    for (int i = 0; i < 70; i++)
    {
        float3 p = ro + d * rd;
        float2 s = SSW_mapTerrain(p, jTime);
        h = s.x;
        d += h * 0.5;
        
        if (abs(h) < 0.003 * d)
            return float2(d, s.y);
            
        if (d > 140.0 || p.y > 3.0) 
            break;
    }
    
    return float2(-1.0, 0.0);
}

void SSW_addsun(float3 rd, float3 ld, float sunSize, inout float3 col)
{
    float sun = smoothstep(sunSize + 0.01, sunSize, distance(rd, ld));
    
    if (sun > 0.0)
    {
        float yd = (rd.y - ld.y);
        // Typische Synthwave-Horizontallinien in der Sonne
        float a = sin(3.1 * exp(-(yd) * 14.0)); 
        sun *= smoothstep(-0.8, 0.0, a);
        col = lerp(col, float3(1.0, 0.8, 0.4) * 0.95, sun);
    }
}

float SSW_starnoise(float3 rd)
{
    float c = 0.0;
    float3 p = normalize(rd) * 300.0;
    for (float i = 0.0; i < 4.0; i++)
    {
        float3 q = frac(p) - 0.5;
        float3 id = floor(p);
        float c2 = smoothstep(0.5, 0.0, length(q));
        c2 *= step(SSW_hash21(id.xz / max(1e-4, id.y)), 0.06 - i * i * 0.005);
        c += c2;
        p = p * 0.6 + 0.5 * mul(p, float3x3(3.0/5.0, 0.0, 4.0/5.0, 0.0, 1.0, 0.0, -4.0/5.0, 0.0, 3.0/5.0));
    }
    c *= c;
    float g = dot(sin(rd * 10.512), cos(rd.yzx * 10.512));
    c *= smoothstep(-3.14, -0.9, g) * 0.5 + 0.5 * smoothstep(-0.3, 1.0, g);
    return c * c;
}

float3 SSW_gsky(float3 rd, float3 ld, bool mask, float sunSize, float hazePower)
{
    float haze = exp2(-5.0 * (abs(rd.y) - 0.2 * dot(rd, ld)) * (1.0 / hazePower));
    float st = mask ? (SSW_starnoise(rd) * (1.0 - min(haze, 1.0))) : 0.0;
    
    float3 back = float3(0.35, 0.08, 0.65);
    float3 col = clamp(lerp(back, float3(0.85, 0.1, 0.45), saturate(haze)) + st, 0.0, 1.0);
    
    if (mask) 
        SSW_addsun(rd, ld, sunSize, col);
        
    return col;  
}

// Einstiegspunkt für Starline Sky-Shader
float3 SSW_EvaluateSky(float3 direction, float time)
{
    float flightSpeed = SSW_Param(0);
    float sunSize     = SSW_Param(1);
    float wireGlow    = SSW_Param(2);
    float hazeMult    = SSW_Param(3);

    // Koordinatentransformation: 
    // Starline nutzt Z-Up. Der Shader erwartet Y als Vertikale und Z als Tiefe (Blick nach vorne).
    float3 rd = float3(direction.x, direction.z, direction.y);

    float jTime = fmod(time, 4000.0);
    float3 ro = float3(0.0, 1.0, -20000.0 + jTime * flightSpeed);
    
    // Lichtrichtung (Sonne) am Horizont
    float3 ld = normalize(float3(0.0, 0.125 + 0.05 * sin(0.1 * jTime), 1.0));

    // Himmel rendern
    if (rd.y >= 0.02)
    {
        return SSW_gsky(rd, ld, true, sunSize, hazeMult);
    }

    // Raymarcher für den Boden/Drahtgitter
    float2 hit = SSW_intersect(ro, rd, jTime);
    float d = hit.x;

    float3 fog = (d > 0.0) ? exp2(-d * float3(0.14, 0.1, 0.28)) : float3(0.0, 0.0, 0.0);
    float3 sky = SSW_gsky(rd, ld, d < 0.0, sunSize, hazeMult);

    if (d < 0.0)
    {
        return sky;
    }

    float3 p = ro + d * rd;
    float3 n = normalize(SSW_grad(p, jTime));

    float diff = max(0.0, dot(n, ld)) + 0.1 * n.y;
    float3 col = float3(0.1, 0.11, 0.18) * diff;

    // Reflexionen auf den Gitterflächen
    float3 rfd = reflect(rd, n);
    float3 rfcol = SSW_gsky(rfd, ld, true, sunSize, hazeMult);
    col = lerp(col, rfcol, 0.05 + 0.95 * pow(max(1.0 + dot(rd, n), 0.0), 5.0));

    // Neon-Drahtgitter-Farbe (Magenta/Cyan-Look)
    float3 wireColor = float3(0.9, 0.1, 0.95) * wireGlow;
    col = lerp(col, wireColor, smoothstep(0.05, 0.0, hit.y));
    
    // In den Nebel zum Horizont überblenden
    col = lerp(sky, col, fog);

    return saturate(col);
}

// Material Shader Einstiegspunkt
float4 SSW_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SSW_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [25] Universe Within  (Starline material do lony: universe_within.hlsl)
// =============================================================================
float SUW_Param(int i)
{
    if (i == 0) return 1.000000;
    if (i == 1) return 1.500000;
    if (i == 2) return 1.200000;
    if (i == 3) return 0.800000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SUW_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SUW_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SUW_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SUW_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SUW_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// The Universe Within - Sky Shader für Starline
// Ursprünglich von Martijn Steinrucken (The Art of Code)
// Portiert von GLSL nach HLSL
// =============================================================================

#define SUW_NUM_LAYERS 4.0

float SUW_N21(float2 p)
{
    float3 a = frac(float3(p.xyx) * float3(213.897, 653.453, 253.098));
    a += dot(a, a.yzx + 79.76);
    return frac((a.x + a.y) * a.z);
}

float2 SUW_GetPos(float2 id, float2 offs, float t)
{
    float n = SUW_N21(id + offs);
    float n1 = frac(n * 10.0);
    float n2 = frac(n * 100.0);
    float a = t + n;
    return offs + float2(sin(a * n1), cos(a * n2)) * 0.4;
}

float SUW_df_line(float2 a, float2 b, float2 p)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

float SUW_DrawLine(float2 a, float2 b, float2 uv)
{
    float r1 = 0.04;
    float r2 = 0.01;
    
    float d = SUW_df_line(a, b, uv);
    float d2 = length(a - b);
    float fade = smoothstep(1.5, 0.5, d2);
    
    fade += smoothstep(0.05, 0.02, abs(d2 - 0.75));
    return smoothstep(r1, r2, d) * fade;
}

float SUW_NetLayer(float2 st, float n, float t)
{
    float2 id = floor(st) + n;
    st = frac(st) - 0.5;
   
    float2 p[9];
    int idx = 0;
    
    [unroll]
    for (float y = -1.0; y <= 1.0; y += 1.0)
    {
        [unroll]
        for (float x = -1.0; x <= 1.0; x += 1.0)
        {
            p[idx++] = SUW_GetPos(id, float2(x, y), t);
        }
    }
    
    float m = 0.0;
    float sparkle = 0.0;
    
    [unroll]
    for (int i = 0; i < 9; i++)
    {
        m += SUW_DrawLine(p[4], p[i], st);

        float d = length(st - p[i]);
        float s = (0.005 / max(d * d, 1e-5));
        s *= smoothstep(1.0, 0.7, d);
        
        float pulse = sin((frac(p[i].x) + frac(p[i].y) + t) * 5.0) * 0.4 + 0.6;
        pulse = pow(max(pulse, 0.0), 20.0);

        s *= pulse;
        sparkle += s;
    }
    
    m += SUW_DrawLine(p[1], p[3], st);
    m += SUW_DrawLine(p[1], p[5], st);
    m += SUW_DrawLine(p[7], p[5], st);
    m += SUW_DrawLine(p[7], p[3], st);
    
    float sPhase = (sin(t + n) + sin(t * 0.1)) * 0.25 + 0.5;
    sPhase += pow(max(sin(t * 0.1) * 0.5 + 0.5, 0.0), 50.0) * 5.0;
    m += sparkle * sPhase;
    
    return m;
}

// 2D-Rotationsmatrix
float2x2 SUW_Rot2D(float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float2x2(c, -s, s, c);
}

// Einstiegspunkt für Starline Sky-Shader
float3 SUW_EvaluateSky(float3 direction, float time)
{
    float speedMult = SUW_Param(0);
    float glowMult  = SUW_Param(1);
    float scaleMult = SUW_Param(2);
    float starBlend = SUW_Param(3);

    float t = time * speedMult * 0.1;

    // Kugelkoordinaten-Projektion:
    // Wir wandeln den 3D-Richtungsvektor (direction.z zeigt nach oben) in eine
    // verzerrungsarme, nahtlose sphärische UV-Projektion um.
    float phi = atan2(direction.y, direction.x);
    float theta = asin(clamp(direction.z, -0.999, 0.999));
    
    // UV-Koordinaten mit skalierbarer Dichte
    float2 uv = float2(phi / 3.14159265, theta / 1.5707963) * scaleMult;

    // Drehung des Netzwerks im Zeitverlauf
    float2 st = mul(SUW_Rot2D(t * 0.5), uv);
    
    float m = 0.0;

    // 4 Parallax-Ebenen durchrechnen
    [unroll]
    for (float i = 0.0; i < 1.0; i += 1.0 / SUW_NUM_LAYERS)
    {
        float z = frac(t + i);
        float size = lerp(12.0, 1.0, z);
        float fade = smoothstep(0.0, 0.6, z) * smoothstep(1.0, 0.8, z);
        
        m += fade * SUW_NetLayer(st * size, i, time * speedMult);
    }

    // Basisfarbzyklus (kosmische Magentas, Cyans und Violett)
    float s = sin(t);
    float3 baseCol = float3(s, cos(t * 0.4), -sin(t * 0.24)) * 0.4 + 0.6;

    // Sanfte Starline-Palette einmischen
    float horizonGradient = exp2(-abs(direction.z) * 3.0);
    float3 paletteColor = MP_Palette(saturate(horizonGradient * 1.2));
    baseCol = lerp(baseCol, paletteColor, 0.4);

    // Endfarbe des Netzwerks
    float3 netColor = baseCol * (m * glowMult);

    // Hintergrundsterne von Starline
    float3 stars = SUW_SkyStarsFine(direction, 0.6, time) * starBlend;

    // Sanfter Horizont-Nebel für Tiefe
    float3 ambientGlow = baseCol * (horizonGradient * 0.15);

    return netColor + stars + ambientGlow;
}

// Material Shader Einstiegspunkt
float4 SUW_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SUW_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [26] Volumetric Nebula  (Starline material do lony: volumetric_nebula.hlsl)
// =============================================================================
float SVN_Param(int i)
{
    if (i == 0) return 200.000000;
    if (i == 1) return 1.000000;
    if (i == 2) return 1.200000;
    if (i == 3) return 1.000000;
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SVN_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SVN_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SVN_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SVN_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SVN_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Volumetric Nebula Sky Shader für Starline
// Original von al-ro (Shader of the Week)
// =============================================================================

static const float SVN_PI = 3.14159265359;
static const float SVN_TWO_PI = 6.28318530718;

#define SVN_CLOUD_EXTENT 10.0
static const float3 SVN_minCorner = float3(-SVN_CLOUD_EXTENT, -SVN_CLOUD_EXTENT, -SVN_CLOUD_EXTENT);
static const float3 SVN_maxCorner = float3(SVN_CLOUD_EXTENT, SVN_CLOUD_EXTENT, SVN_CLOUD_EXTENT);

// Rayleigh- & Ozon-Absorptionskoeffizienten
static const float3 SVN_BETA_RAYLEIGH = 100.0 * float3(0.05802, 0.14558, 0.331);
static const float3 SVN_BETA_OZONE    = float3(0.650, 1.881, 0.085);

static const float3 SVN_sigmaS = 2.0 * SVN_BETA_RAYLEIGH;
static const float3 SVN_sigmaA = 4.0 * (SVN_BETA_RAYLEIGH + 3.0 * SVN_BETA_OZONE);
static const float3 SVN_sigmaE = SVN_sigmaA;

// Umbenannt zu SVN_CustomHash33, um Kollisionen mit Starlines interner Hash33 zu vermeiden
float3 SVN_CustomHash33(float3 p3)
{
    p3 = frac(p3 * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return 2.0 * frac((p3.xxy + p3.yxx) * p3.zyx) - 1.0;
}

float SVN_GetGlow(float dist, float radius, float intensity)
{
    return max(0.0, pow(radius / max(dist, 1e-5), intensity));
}

// Inigo-Quilez-Cosine-Palette für eingebettete Sternfarben
float3 SVN_GetStarColour(float t)
{
    float3 a = float3(0.65, 0.65, 0.65);
    float3 b = 1.0 - a;
    float3 c = float3(1.0, 1.0, 1.0);
    float3 d = float3(0.15, 0.5, 0.75);
    return pow(max(a + b * cos(SVN_TWO_PI * (c * t + d)), 0.0), float3(2.2, 2.2, 2.2));
}

// Eingebettete Protosterne im Inneren des Nebels
float3 SVN_GetStars(float3 p)
{
    p *= 0.2;
    float3 rand = float3(0.0, 0.0, 0.0);
    float d = 1e10;
    float3 cell = float3(0.0, 0.0, 0.0);

    [unroll]
    for (int x = -1; x <= 1; x++)
    {
        [unroll]
        for (int y = -1; y <= 1; y++)
        {
            [unroll]
            for (int z = -1; z <= 1; z++)
            {
                float3 c = floor(p) + float3(x, y, z);
                float3 h = SVN_CustomHash33(c);
                float3 f = c + 0.5 + 0.5 * h;
                float dd = length(p - f);
                if (dd < d)
                {
                    d = dd;
                    rand = h;
                    cell = c;
                }
            }
        }
    }

    rand = clamp(0.5 + 0.5 * rand, 0.0, 1.0);
    float3 rand2 = clamp(0.5 + 0.5 * SVN_CustomHash33(cell + float3(3.12, 104.9, -9.5)), 0.0, 1.0);
    return float3(0.05, 0.05, 0.05) * rand.z * step(0.45, rand2.z) * 
           lerp(float3(1.0, 1.0, 1.0), SVN_GetStarColour(rand.y), 0.3) * 
           smoothstep(0.5, 0.0, d) * SVN_GetGlow(d, 0.25, 2.0);
}

// SVN_Gyroid-Schnittfunktion
float SVN_Gyroid(float3 p, float thickness, float bias, float frequency)
{
    return clamp(abs(dot(sin(p * 0.5), cos(p.zxy * 1.23) * frequency) - bias) - thickness, 0.0, 3.0) / 3.0;
}

// Fraktales SVN_Gyroid-Rauschen
float SVN_FbmGyroid(float3 p)
{
    const int octaves = 8;
    const float fbmScale = 1.95;
    const float a = SVN_PI / float(octaves);
    const float3x3 m3 = fbmScale * float3x3(cos(a), sin(a), 0.0, 
                                           -sin(a), cos(a), 0.0, 
                                            0.0,    0.0,    1.0);

    float weight = 0.0;
    float amplitude = 1.0;
    float frequency = 1.0;
    float res = 0.0;

    [unroll(8)]
    for (int i = 0; i < octaves; i++)
    {
        res += amplitude * SVN_Gyroid(p, 0.1, 0.0, frequency);
        p = mul(m3, p);
        weight += amplitude;
        amplitude *= (i < 4 ? 0.9 : 0.7);
        frequency *= (i < 3 ? 0.65 : 0.78);
    }
    return saturate(res / weight);
}

bool SVN_InsideAABB(float3 p)
{
    float eps = 1e-3;
    return (p.x > SVN_minCorner.x - eps) && (p.y > SVN_minCorner.y - eps) && (p.z > SVN_minCorner.z - eps) &&
           (p.x < SVN_maxCorner.x + eps) && (p.y < SVN_maxCorner.y + eps) && (p.z < SVN_maxCorner.z + eps);
}

float SVN_CloudDensity(float3 p, float densityMult)
{
    if (!SVN_InsideAABB(p))
        return 0.0;

    float noise = SVN_FbmGyroid(0.25 * p);
    float distP = length(p);
    float structure = smoothstep(3.0, 5.0, distP) * smoothstep(0.05, 0.1, noise);
    float haze = smoothstep(2.0, 10.0, distP) * smoothstep(0.02, 0.5, noise);

    return (3e-4 + (0.5 * haze + 0.75 * structure)) * densityMult;
}

// Slab-Methode für AABB-Schnitt
bool SVN_IntersectAABB(float3 rayOrigin, float3 rayDir, out float tNear, out float tFar)
{
    float3 invD = 1.0 / (rayDir + sign(rayDir) * 1e-6);
    float3 t0 = (SVN_minCorner - rayOrigin) * invD;
    float3 t1 = (SVN_maxCorner - rayOrigin) * invD;
    float3 tMin = min(t0, t1);
    float3 tMax = max(t0, t1);

    tNear = max(max(tMin.x, tMin.y), tMin.z);
    tFar  = min(min(tMax.x, tMax.y), tMax.z);

    if (SVN_InsideAABB(rayOrigin))
        tNear = 1e-4;

    return tNear < tFar && tFar > 0.0;
}

// Phasenfunktion nach Henyey-Greenstein
float SVN_HenyeyGreenstein(float g, float costh)
{
    return (1.0 / (4.0 * SVN_PI)) * ((1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * costh, 1e-4), 1.5));
}

// Mehrfachstreuungs-Kaskade
float3 SVN_MultipleOctaves(float extinction, float mu, float stepL, float scatterBoost)
{
    float3 luminance = float3(0.0, 0.0, 0.0);
    float a = 1.0;
    float b = 1.0;
    float c = 1.0;

    [unroll(4)]
    for (float i = 0.0; i < 4.0; i += 1.0)
    {
        float phase = lerp(SVN_HenyeyGreenstein(-0.1 * c, mu), SVN_HenyeyGreenstein(0.3 * c, mu), 0.7);
        luminance += b * phase * exp(-stepL * extinction * SVN_sigmaE * a);
        a *= 0.3;
        b *= 0.5;
        c *= 0.5;
    }
    return luminance * scatterBoost;
}

// Lichtstrahl-Abtastung in Richtung des Zentralsterns
float3 SVN_LightRay(float3 p, float mu, float3 sunDir, float densityMult, float scatterBoost)
{
    float lightRayDist = SVN_CLOUD_EXTENT * 0.25;
    float stepL = lightRayDist / 6.0;
    float densityAccum = 0.0;

    [unroll(6)]
    for (int j = 0; j < 6; j++)
    {
        densityAccum += SVN_CloudDensity(p + sunDir * (float(j) * stepL), densityMult);
    }

    float3 beersLaw = SVN_MultipleOctaves(densityAccum, mu, stepL, scatterBoost);
    float3 powderEffect = beersLaw * 2.0 * (1.0 - exp(-stepL * densityAccum * 2.0 * SVN_sigmaE));

    return lerp(powderEffect, beersLaw, 0.5 + 0.5 * mu);
}

// ACES Filmic Tonemapping
float3 SVN_ACESFilm(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

// Einstiegspunkt für Starline Sky-Shader
float3 SVN_EvaluateSky(float3 direction, float time)
{
    float powerParam    = SVN_Param(0);
    float densityParam  = SVN_Param(1);
    float starIntensity = SVN_Param(2);
    float scatterBoost  = SVN_Param(3);

    float3 org = float3(0.0, 0.0, 0.0);
    float3 dir = normalize(direction);

    // Position der Haupt-Lichtquelle (Zentralstern)
    const float sunLoc = -1.0;
    const float sunHeight = 0.5;
    float3 sunDirection = normalize(float3(cos(sunLoc), sin(sunLoc), sunHeight));

    float3 background = 0.05 * float3(0.09, 0.33, 0.81);
    float mu = dot(dir, sunDirection);
    background += SVN_GetGlow(1.0 - (0.5 + 0.5 * mu), 0.00015, 0.9);

    float tNear, tFar;
    if (!SVN_IntersectAABB(org, dir, tNear, tFar))
    {
        return background + SVN_SkyStarsFine(direction, 0.6, time);
    }

    const int STEPS = 28;
    float stepS = (tFar - tNear) / float(STEPS);

    float jitter = frac(dot(SVN_CustomHash33(dir * 123.45), float3(1.0, 1.0, 1.0)));
    float dist = tNear + stepS * jitter;

    float3 p = org + dir * dist;
    float phaseFunction = lerp(SVN_HenyeyGreenstein(-0.3, mu), SVN_HenyeyGreenstein(0.3, mu), 0.7);
    float3 sunLight = float3(1.0, 1.0, 1.0) * powerParam;

    float3 totalTransmittance = float3(1.0, 1.0, 1.0);
    float3 color = float3(0.0, 0.0, 0.0);

    [loop]
    for (int i = 0; i < STEPS; i++)
    {
        float density = SVN_CloudDensity(p, densityParam);

        if (density > 0.0)
        {
            float3 sampleSigmaS = SVN_sigmaS * density;
            float3 sampleSigmaE = SVN_sigmaE * density;

            float3 ambient = 1.0 * SVN_GetStars(p) +
                             2.0 * SVN_GetStars(1.5 * p + 17.51) +
                             1.0 * SVN_GetStars(2.4 * p - 6.2) +
                             SVN_GetStars(3.7 * p + 109.9);
            ambient *= smoothstep(1e-3, 2e-3, density) * starIntensity;

            float3 inscattered = SVN_LightRay(p, mu, sunDirection, densityParam, scatterBoost);
            float3 luminance = ambient + sunLight * phaseFunction * inscattered;
            luminance *= sampleSigmaS;

            float3 transmittance = exp(-sampleSigmaE * stepS);
            color += totalTransmittance * (luminance - luminance * transmittance) / max(sampleSigmaE, 1e-4);
            totalTransmittance *= transmittance;

            if (length(totalTransmittance) <= 0.005)
                break;
        }

        dist += stepS;
        p = org + dir * dist;
    }

    color += background * totalTransmittance;

    color = SVN_ACESFilm(color);
    color = pow(max(color, 0.0), float3(0.4545, 0.4545, 0.4545));

    float3 bgStars = SVN_SkyStarsFine(direction, 0.5, time);
    return saturate(color + bgStars * totalTransmittance.x * 0.4);
}

// Material Shader Einstiegspunkt
float4 SVN_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SVN_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// [27] Fractal Sky  (Starline material do lony: gemini-code-1789346989566.hlsl)
// =============================================================================
float SFS_Param(int i)
{
    return 0.0;
}
// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SFS_SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SFS_SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float SFS_Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float SFS_Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float SFS_Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Fractal Pyramid - Material Shader für Chams & Waffen
// =============================================================================

float2 SFS_Rotate2D(float2 p, float a)
{
    float c = cos(a);
    float s = sin(a);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c);
}

float SFS_MapFractal(float3 p, float t, float scaleMult)
{
    p /= scaleMult;

    [unroll(8)]
    for (int i = 0; i < 8; ++i)
    {
        float rotT = t * 0.2;
        p.xz = SFS_Rotate2D(p.xz, rotT);
        p.xy = SFS_Rotate2D(p.xy, rotT * 1.89);
        p.xz = abs(p.xz);
        p.xz -= 0.5;
    }
    return (dot(sign(p), p) / 5.0) * scaleMult;
}

float4 SFS_RaymarchFractal(float3 ro, float3 rd, float t, float glowMult, float scaleMult)
{
    float distTraveled = 0.0;
    float3 col = float3(0.0, 0.0, 0.0);
    float d = 0.0;

    [loop]
    for (int i = 0; i < 48; i++)
    {
        float3 p = ro + rd * distTraveled;
        d = SFS_MapFractal(p, t, scaleMult) * 0.5;

        if (d < 0.02 || distTraveled > 100.0)
        {
            break;
        }

        // Palette mischt Starline MP_Primary/MP_Secondary mit dem originalen Farbton
        float3 baseHue = MP_Palette(frac(length(p) * 0.1));
        col += (baseHue * glowMult) / (400.0 * max(d, 0.001));
        distTraveled += d;
    }

    return float4(saturate(col), 1.0);
}


// amphs: SFS_EvaluateSky que faltava no original (camera em orbita do fractal).
float3 SFS_EvaluateSky(float3 direction, float time)
{
    float3 ro = float3(0.0, 0.0, -50.0);
    ro.xz = SFS_Rotate2D(ro.xz, time * 0.3);
    float3 cf = normalize(-ro);
    float3 cs = normalize(cross(cf, float3(0.0, 1.0, 0.0)));
    float3 cu = normalize(cross(cf, cs));
    float3 rd = normalize(cf + (direction.y * cs + direction.z * cu) * 0.35);   // ~40 graus: fractal enche a textura
    return SFS_RaymarchFractal(ro, rd, time, 1.5, 1.0).rgb;
}

// Einstiegspunkt für Chams und Waffen (Material Shader)

// Material Shader Einstiegspunkt
float4 SFS_Evaluate(float2 uv, float time)
{
    // Sphärische Equirectangular-Projektion: UV (0..1) -> 3D Direction Vector
    float phi = (uv.x * 2.0 - 1.0) * 3.14159265;
    float theta = (uv.y * 2.0 - 1.0) * 1.57079632;

    float cosTheta = cos(theta);
    float3 direction = float3(
        cos(phi) * cosTheta,
        sin(phi) * cosTheta,
        sin(theta)
    );

    float3 color = SFS_EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}

// =============================================================================
// Dispatcher
// =============================================================================
float4 EvaluateMaterial(float2 uv, float time)
{
    int m = (int)round(Param(0));
    [branch] if (m == 0) return M_HexPulse(uv, time);
    [branch] if (m == 1) return M_Lava(uv, time);
    [branch] if (m == 2) return M_Circuit(uv, time);
    [branch] if (m == 3) return M_Marble(uv, time);
    [branch] if (m == 4) return M_Plasma(uv, time);
    [branch] if (m == 5) return M_HoloFoil(uv, time);
    [branch] if (m == 6) return M_Electric(uv, time);
    [branch] if (m == 7) return M_GalaxySwirl(uv, time);
    [branch] if (m == 8) return M_Damascus(uv, time);
    [branch] if (m == 9) return M_LiquidChrome(uv, time);
    [branch] if (m == 10) return M_DigitalRain(uv, time);
    [branch] if (m == 11) return M_Fire(uv, time);
    [branch] if (m == 12) return M_Caustics(uv, time);
    [branch] if (m == 13) return M_NeonGrid(uv, time);
    [branch] if (m == 14) return FP_Evaluate(uv, time);
    [branch] if (m == 15) return M_Opal(uv, time);
    [branch] if (m == 16) return M_Pulse(uv, time);
    [branch] if (m == 17) return SCB_Evaluate(uv, time);
    [branch] if (m == 18) return SCG_Evaluate(uv, time);
    [branch] if (m == 19) return SFV_Evaluate(uv, time);
    [branch] if (m == 20) return SGA_Evaluate(uv, time);
    [branch] if (m == 21) return SKB_Evaluate(uv, time);
    [branch] if (m == 22) return SSB_Evaluate(uv, time);
    [branch] if (m == 23) return SSN_Evaluate(uv, time);
    [branch] if (m == 24) return SSW_Evaluate(uv, time);
    [branch] if (m == 25) return SUW_Evaluate(uv, time);
    [branch] if (m == 26) return SVN_Evaluate(uv, time);
    [branch] if (m == 27) return SFS_Evaluate(uv, time);
    return float4(0.0, 0.0, 0.0, 1.0);
}
