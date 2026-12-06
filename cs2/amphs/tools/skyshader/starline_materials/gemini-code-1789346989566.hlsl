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
// Fractal Pyramid - Material Shader für Chams & Waffen
// =============================================================================

float2 Rotate2D(float2 p, float a)
{
    float c = cos(a);
    float s = sin(a);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c);
}

float MapFractal(float3 p, float t, float scaleMult)
{
    p /= scaleMult;

    [unroll(8)]
    for (int i = 0; i < 8; ++i)
    {
        float rotT = t * 0.2;
        p.xz = Rotate2D(p.xz, rotT);
        p.xy = Rotate2D(p.xy, rotT * 1.89);
        p.xz = abs(p.xz);
        p.xz -= 0.5;
    }
    return (dot(sign(p), p) / 5.0) * scaleMult;
}

float4 RaymarchFractal(float3 ro, float3 rd, float t, float glowMult, float scaleMult)
{
    float distTraveled = 0.0;
    float3 col = float3(0.0, 0.0, 0.0);
    float d = 0.0;

    [loop]
    for (int i = 0; i < 48; i++)
    {
        float3 p = ro + rd * distTraveled;
        d = MapFractal(p, t, scaleMult) * 0.5;

        if (d < 0.02 || distTraveled > 100.0)
        {
            break;
        }

        // Palette mischt Starline Primary/Secondary mit dem originalen Farbton
        float3 baseHue = Palette(frac(length(p) * 0.1));
        col += (baseHue * glowMult) / (400.0 * max(d, 0.001));
        distTraveled += d;
    }

    return float4(saturate(col), 1.0);
}

// Einstiegspunkt für Chams und Waffen (Material Shader)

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
