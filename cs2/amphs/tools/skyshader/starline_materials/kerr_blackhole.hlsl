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

// --- Tonemapping & Color Grading (aus dem originalen Image-Shader) ---
float3 ApplyTonemapping(float3 color)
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
float3 KelvinToRgb(float Kelvin)
{
    if (Kelvin < 1000.0) return float3(0.0, 0.0, 0.0);
    float Teff = (Kelvin - 6500.0) / (6500.0 * Kelvin * 2.2);
    float3 col = float3(exp(2.055e4 * Teff), exp(2.634e4 * Teff), exp(3.301e4 * Teff));
    float bScale = 1.0 / max(max(1.5 * col.r, col.g), col.b);
    return saturate(col * bScale);
}

// 3D-Rotationsmatrix um eine Achse
float3x3 AngleAxis3x3(float angle, float3 axis)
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
float3 EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON auslesen
    float diskBright     = Param(0);
    float rotSpeed       = Param(1);
    float beamingFac     = Param(2);
    float ringBoost      = Param(3);
    float lensingScale   = Param(4);
    float diskTiltAngle  = Param(5);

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
        float gasDensity = Fbm3(noiseSample) * 0.5 + 0.5;

        // Doppler-Beaming (relativistische Scheinhelligkeit der rotierenden Scheibe)
        float vProj = dot(impactNorm, bhRight);
        float dopplerShift = 1.0 + beamingFac * vProj;
        dopplerShift = max(dopplerShift, 0.08);

        // Temperaturgradient (innen heiß/blau, außen kühler/rot)
        float radialNorm = saturate((virtualRadius - rDiskIn) / (rDiskOut - rDiskIn));
        float effectiveKelvin = lerp(14000.0, 2200.0, radialNorm) * dopplerShift;
        float3 blackbodyCol = KelvinToRgb(effectiveKelvin);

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
    float3 backgroundStars = SkyStarsFine(bentRay, 0.7, time);

    // 5. Kombination aller Komponenten & Tonemapping
    float3 combined = diskColor + photonRingCol + backgroundStars;
    return ApplyTonemapping(combined);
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
