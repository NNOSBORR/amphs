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
// Volumetric Fire Vortex Sky Shader für Starline
// Portiert von GLSL/Code-Golf nach HLSL
// =============================================================================

float2x2 Rot2D(float angle)
{
    float c = cos(angle);
    float s = sin(angle);
    return float2x2(c, -s, s, c);
}

// Approximation der tanh-Funktion für float4 (fehlt standardmäßig in manchen HLSL-Profilen)
float4 TanhApprox(float4 x)
{
    float4 exp2x = exp(2.0 * clamp(x, -10.0, 10.0));
    return (exp2x - 1.0) / (exp2x + 1.0);
}

float3 EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus dem JSON
    float speedMult  = Param(0);
    float brightness = Param(1);
    float flameScale = Param(2);
    float blueCore   = Param(3);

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
        p.xz = mul(Rot2D(a + T), p.xz);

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
    float4 finalCol = TanhApprox((O * O) / 1000.0);

    // Dezenter Sternenhimmel im Hintergrund, wo keine Flammen sind
    float3 stars = SkyStarsFine(direction, 0.5, time);
    float skyMask = saturate(1.0 - length(finalCol.rgb));

    return finalCol.rgb + stars * skyMask;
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
