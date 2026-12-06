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
// Cosmic Glow Marcher Sky Shader für Starline
// Portiert von GLSL nach HLSL
// =============================================================================

static const float3x3 ROT = float3x3(
     0.78741948, -0.22578890,  0.57357644,
     0.56502719, -0.10757387, -0.81802942,
     0.24640381,  0.96821859,  0.04287111
);

// Approximation der tanh-Funktion für float3
float3 Tanh3(float3 x)
{
    float3 exp2x = exp(2.0 * clamp(x, -10.0, 10.0));
    return (exp2x - 1.0) / (exp2x + 1.0);
}

float3 EvaluateSky(float3 direction, float time)
{
    float speedMult   = Param(0);
    float glowMult    = Param(1);
    int maxSteps      = int(Param(2));

    float tTime = time * speedMult;

    // In Starline ist direction bereits der normalisierte 3D-Blickrichtungsvektor (Z ist oben)
    // Wir multiplizieren mit der Rotationsmatrix aus dem Shader
    float3 rd = mul(ROT, normalize(direction));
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

    float3 finalColor = Tanh3(x);

    // Nahtloses Einblenden mit den Starline-Hintergrundsternen an den Rändern
    float3 stars = SkyStarsFine(direction, 0.5, time);
    float glowMask = saturate(length(finalColor));

    return lerp(stars, finalColor, glowMask);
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
