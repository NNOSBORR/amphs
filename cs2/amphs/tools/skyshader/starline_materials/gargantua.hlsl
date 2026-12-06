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

float3 TonemapAndGrade(float3 color)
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

float3 EvaluateSky(float3 direction, float time)
{
    float diskSize = Param(0);
    float glowPower = Param(1);
    float rotSpeed = Param(2);

    // Z-Achse ist oben, Akkretionsscheibe liegt horizontal um den Äquator
    float diskDist = abs(direction.z) * (12.0 / diskSize);
    
    // Prozeduraler Glow (Ersatz für den Multi-Octave Bloom Sampler)
    float innerGlow = exp(-diskDist * 1.5);
    float outerGlow = exp(-diskDist * 0.35) * 0.4;
    float bloomFake = (innerGlow + outerGlow) * glowPower;

    // Horizontale Rotation und Noise-Struktur für Gaswolken/Jets
    float angle = atan2(direction.y, direction.x) + time * rotSpeed;
    float3 noisePos = float3(direction.xy * 3.0, angle);
    float gasDetail = Fbm3(noisePos) * 0.5 + 0.5;

    // Farbverlauf: Primary/Secondary über Palette() mit Schichtung
    float diskMask = saturate(bloomFake * gasDetail);
    float3 diskColor = Palette(saturate(innerGlow * 1.2)) * bloomFake;
    
    // Hintergrundsterne hinzufügen
    float3 stars = SkyStarsFine(direction, 0.6, time);

    // Zusammenführung
    float3 finalColor = diskColor + stars;

    // Wende die originale Tonalitätskurve an
    return TonemapAndGrade(finalColor);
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
