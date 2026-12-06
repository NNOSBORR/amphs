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
// Star Nest Sky Shader für Starline
// Original von Pablo Román Andrioli (MIT License)
// Portiert von GLSL nach HLSL (Vollsphärische Auswertung)
// =============================================================================

#define ITERATIONS 15
#define VOLSTEPS 18
#define STEPSIZE 0.1
#define TILE 0.850
#define DARKMATTER 0.300
#define DISTFADING 0.730

float3 EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON
    float speedMult  = Param(0);
    float brightMult = Param(1);
    float forma      = Param(2);
    float satLevel   = Param(3);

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
    for (int r = 0; r < VOLSTEPS; r++)
    {
        float3 p = fromPos + s * dir * 0.5;

        // Fraktale Spiegelfaltung (Tiling Fold)
        // HLSL fmod kann negativ sein, daher abs(TILE - fmod)
        p = abs(float3(TILE, TILE, TILE) - fmod(abs(p), float3(TILE * 2.0, TILE * 2.0, TILE * 2.0)));

        float pa = 0.0;
        float a = 0.0;

        [unroll(15)]
        for (int i = 0; i < ITERATIONS; i++)
        {
            // Die Kernformel: Invertierte Kugelspiegelung
            p = abs(p) / max(dot(p, p), 1e-4) - forma;
            a += abs(length(p) - pa);
            pa = length(p);
        }

        // Dunkle Materie / Nebelblockade
        float dm = max(0.0, DARKMATTER - a * a * 0.001);
        a *= a * a; // Kontrast verstärken

        if (r > 6)
        {
            fade *= (1.0 - dm);
        }

        v += fade;
        // Färbung basierend auf Distanz & Tiefe
        v += float3(s, s * s, s * s * s * s) * (a * baseBrightness * fade);

        fade *= DISTFADING;
        s += STEPSIZE;
    }

    // Sättigung anpassen
    float3 col = lerp(float3(length(v), length(v), length(v)), v, satLevel);

    // Grundhelligkeit skalieren (Original: v * 0.01)
    return saturate(col * 0.01);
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
