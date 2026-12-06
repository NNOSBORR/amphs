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
// The Universe Within - Sky Shader für Starline
// Ursprünglich von Martijn Steinrucken (The Art of Code)
// Portiert von GLSL nach HLSL
// =============================================================================

#define NUM_LAYERS 4.0

float N21(float2 p)
{
    float3 a = frac(float3(p.xyx) * float3(213.897, 653.453, 253.098));
    a += dot(a, a.yzx + 79.76);
    return frac((a.x + a.y) * a.z);
}

float2 GetPos(float2 id, float2 offs, float t)
{
    float n = N21(id + offs);
    float n1 = frac(n * 10.0);
    float n2 = frac(n * 100.0);
    float a = t + n;
    return offs + float2(sin(a * n1), cos(a * n2)) * 0.4;
}

float df_line(float2 a, float2 b, float2 p)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

float DrawLine(float2 a, float2 b, float2 uv)
{
    float r1 = 0.04;
    float r2 = 0.01;
    
    float d = df_line(a, b, uv);
    float d2 = length(a - b);
    float fade = smoothstep(1.5, 0.5, d2);
    
    fade += smoothstep(0.05, 0.02, abs(d2 - 0.75));
    return smoothstep(r1, r2, d) * fade;
}

float NetLayer(float2 st, float n, float t)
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
            p[idx++] = GetPos(id, float2(x, y), t);
        }
    }
    
    float m = 0.0;
    float sparkle = 0.0;
    
    [unroll]
    for (int i = 0; i < 9; i++)
    {
        m += DrawLine(p[4], p[i], st);

        float d = length(st - p[i]);
        float s = (0.005 / max(d * d, 1e-5));
        s *= smoothstep(1.0, 0.7, d);
        
        float pulse = sin((frac(p[i].x) + frac(p[i].y) + t) * 5.0) * 0.4 + 0.6;
        pulse = pow(max(pulse, 0.0), 20.0);

        s *= pulse;
        sparkle += s;
    }
    
    m += DrawLine(p[1], p[3], st);
    m += DrawLine(p[1], p[5], st);
    m += DrawLine(p[7], p[5], st);
    m += DrawLine(p[7], p[3], st);
    
    float sPhase = (sin(t + n) + sin(t * 0.1)) * 0.25 + 0.5;
    sPhase += pow(max(sin(t * 0.1) * 0.5 + 0.5, 0.0), 50.0) * 5.0;
    m += sparkle * sPhase;
    
    return m;
}

// 2D-Rotationsmatrix
float2x2 Rot2D(float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float2x2(c, -s, s, c);
}

// Einstiegspunkt für Starline Sky-Shader
float3 EvaluateSky(float3 direction, float time)
{
    float speedMult = Param(0);
    float glowMult  = Param(1);
    float scaleMult = Param(2);
    float starBlend = Param(3);

    float t = time * speedMult * 0.1;

    // Kugelkoordinaten-Projektion:
    // Wir wandeln den 3D-Richtungsvektor (direction.z zeigt nach oben) in eine
    // verzerrungsarme, nahtlose sphärische UV-Projektion um.
    float phi = atan2(direction.y, direction.x);
    float theta = asin(clamp(direction.z, -0.999, 0.999));
    
    // UV-Koordinaten mit skalierbarer Dichte
    float2 uv = float2(phi / 3.14159265, theta / 1.5707963) * scaleMult;

    // Drehung des Netzwerks im Zeitverlauf
    float2 st = mul(Rot2D(t * 0.5), uv);
    
    float m = 0.0;

    // 4 Parallax-Ebenen durchrechnen
    [unroll]
    for (float i = 0.0; i < 1.0; i += 1.0 / NUM_LAYERS)
    {
        float z = frac(t + i);
        float size = lerp(12.0, 1.0, z);
        float fade = smoothstep(0.0, 0.6, z) * smoothstep(1.0, 0.8, z);
        
        m += fade * NetLayer(st * size, i, time * speedMult);
    }

    // Basisfarbzyklus (kosmische Magentas, Cyans und Violett)
    float s = sin(t);
    float3 baseCol = float3(s, cos(t * 0.4), -sin(t * 0.24)) * 0.4 + 0.6;

    // Sanfte Starline-Palette einmischen
    float horizonGradient = exp2(-abs(direction.z) * 3.0);
    float3 paletteColor = Palette(saturate(horizonGradient * 1.2));
    baseCol = lerp(baseCol, paletteColor, 0.4);

    // Endfarbe des Netzwerks
    float3 netColor = baseCol * (m * glowMult);

    // Hintergrundsterne von Starline
    float3 stars = SkyStarsFine(direction, 0.6, time) * starBlend;

    // Sanfter Horizont-Nebel für Tiefe
    float3 ambientGlow = baseCol * (horizonGradient * 0.15);

    return netColor + stars + ambientGlow;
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
