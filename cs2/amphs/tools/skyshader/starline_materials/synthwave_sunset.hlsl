// ==========================================================
// Auto-generated Chams/Weapon Material Wrapper from Sky Shader
// ==========================================================

float3 SkyStarsFine(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 30.0);
    return pow(max(0.0, n), 16.0) * amount * 2.0;
}

float3 SkyStars(float3 dir, float amount, float time)
{
    float n = Noise(dir.xy * 15.0);
    return pow(max(0.0, n), 12.0) * amount * 2.0;
}

float Hash3(float3 p)
{
    return Hash(p.xy + p.z * 17.13);
}

float Noise3(float3 p)
{
    return Noise(p.xy + p.z * 31.41);
}

float Fbm3(float3 p)
{
    return Fbm(p.xy + p.z * 31.41);
}

// =============================================================================
// Synthwave Sunset Sky Shader für Starline
// Portiert von GLSL nach HLSL (direction.z zeigt nach oben)
// =============================================================================

float pow512(float a)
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

float pow1d5(float a)
{
    return a * sqrt(max(0.0, a));
}

float hash21(float2 co)
{
    return frac(sin(dot(co, float2(1.9898, 7.233))) * 45758.5433);
}

float amp(float2 p)
{
    return smoothstep(1.0, 8.0, abs(p.x));   
}

float hash(float2 uv, float jTime)
{
    float a = amp(uv);
    float w = (a > 0.0) ? (1.0 - 0.4 * pow512(0.51 + 0.49 * sin((0.02 * (uv.y + 0.5 * uv.x) - jTime) * 2.0))) : 0.0;
    return (a > 0.0) ? (a * pow1d5(hash21(uv)) * w) : 0.0;
}

float edgeMin(float dx, float2 da, float2 db, float2 uv)
{
    return min(min((1.0 - dx) * db.y, da.x), da.y);
}

float2 trinoise(float2 uv, float jTime)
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
    
    float nn = hash(uv + float(c), jTime);
    float n2 = hash(uv + float2(1.0, 0.0), jTime);
    float n3 = hash(uv + float2(0.0, 1.0), jTime);

    float nmid = lerp(n2, n3, d.y);
    float ns   = lerp(nn, c ? n2 : n3, da.y);
    float dx   = da.x / max(1e-5, db.y);
    return float2(lerp(ns, nmid, dx), edgeMin(dx, da, db, uv + d));
}

float2 mapTerrain(float3 p, float jTime)
{
    float2 n = trinoise(p.xz, jTime);
    return float2(p.y - 2.0 * n.x, n.y);
}

float3 grad(float3 p, float jTime)
{
    const float2 e = float2(0.005, 0.0);
    float a = mapTerrain(p, jTime).x;
    return float3(
        mapTerrain(p + e.xyy, jTime).x - a,
        mapTerrain(p + e.yxy, jTime).x - a,
        mapTerrain(p + e.yyx, jTime).x - a
    ) / e.x;
}

float2 intersect(float3 ro, float3 rd, float jTime)
{
    float d = 0.0;
    float h = 0.0;
    
    // Optimierte Schrittanzahl für stabile 60+ FPS
    for (int i = 0; i < 70; i++)
    {
        float3 p = ro + d * rd;
        float2 s = mapTerrain(p, jTime);
        h = s.x;
        d += h * 0.5;
        
        if (abs(h) < 0.003 * d)
            return float2(d, s.y);
            
        if (d > 140.0 || p.y > 3.0) 
            break;
    }
    
    return float2(-1.0, 0.0);
}

void addsun(float3 rd, float3 ld, float sunSize, inout float3 col)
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

float starnoise(float3 rd)
{
    float c = 0.0;
    float3 p = normalize(rd) * 300.0;
    for (float i = 0.0; i < 4.0; i++)
    {
        float3 q = frac(p) - 0.5;
        float3 id = floor(p);
        float c2 = smoothstep(0.5, 0.0, length(q));
        c2 *= step(hash21(id.xz / max(1e-4, id.y)), 0.06 - i * i * 0.005);
        c += c2;
        p = p * 0.6 + 0.5 * mul(p, float3x3(3.0/5.0, 0.0, 4.0/5.0, 0.0, 1.0, 0.0, -4.0/5.0, 0.0, 3.0/5.0));
    }
    c *= c;
    float g = dot(sin(rd * 10.512), cos(rd.yzx * 10.512));
    c *= smoothstep(-3.14, -0.9, g) * 0.5 + 0.5 * smoothstep(-0.3, 1.0, g);
    return c * c;
}

float3 gsky(float3 rd, float3 ld, bool mask, float sunSize, float hazePower)
{
    float haze = exp2(-5.0 * (abs(rd.y) - 0.2 * dot(rd, ld)) * (1.0 / hazePower));
    float st = mask ? (starnoise(rd) * (1.0 - min(haze, 1.0))) : 0.0;
    
    float3 back = float3(0.35, 0.08, 0.65);
    float3 col = clamp(lerp(back, float3(0.85, 0.1, 0.45), saturate(haze)) + st, 0.0, 1.0);
    
    if (mask) 
        addsun(rd, ld, sunSize, col);
        
    return col;  
}

// Einstiegspunkt für Starline Sky-Shader
float3 EvaluateSky(float3 direction, float time)
{
    float flightSpeed = Param(0);
    float sunSize     = Param(1);
    float wireGlow    = Param(2);
    float hazeMult    = Param(3);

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
        return gsky(rd, ld, true, sunSize, hazeMult);
    }

    // Raymarcher für den Boden/Drahtgitter
    float2 hit = intersect(ro, rd, jTime);
    float d = hit.x;

    float3 fog = (d > 0.0) ? exp2(-d * float3(0.14, 0.1, 0.28)) : float3(0.0, 0.0, 0.0);
    float3 sky = gsky(rd, ld, d < 0.0, sunSize, hazeMult);

    if (d < 0.0)
    {
        return sky;
    }

    float3 p = ro + d * rd;
    float3 n = normalize(grad(p, jTime));

    float diff = max(0.0, dot(n, ld)) + 0.1 * n.y;
    float3 col = float3(0.1, 0.11, 0.18) * diff;

    // Reflexionen auf den Gitterflächen
    float3 rfd = reflect(rd, n);
    float3 rfcol = gsky(rfd, ld, true, sunSize, hazeMult);
    col = lerp(col, rfcol, 0.05 + 0.95 * pow(max(1.0 + dot(rd, n), 0.0), 5.0));

    // Neon-Drahtgitter-Farbe (Magenta/Cyan-Look)
    float3 wireColor = float3(0.9, 0.1, 0.95) * wireGlow;
    col = lerp(col, wireColor, smoothstep(0.05, 0.0, hit.y));
    
    // In den Nebel zum Horizont überblenden
    col = lerp(sky, col, fog);

    return saturate(col);
}

// Material Shader Einstiegspunkt
float4 Evaluate(float2 uv, float time)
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

    float3 color = EvaluateSky(normalize(direction), time);
    return float4(color, 1.0);
}
