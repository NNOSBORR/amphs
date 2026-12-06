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
// Relativistic Black Hole with Accretion Disk for Starline
// Portiert aus GLSL Multi-Pass (Buffer A/B/Image Tonemap)
// =============================================================================

static const float TAU = 6.28318530718;
static const float PI  = 3.14159265359;

// --- Tonemapping aus dem originalen Image-Shader ---
float3 Tonemap(float3 color)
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
float3 BlackbodyAnalytic(float T, float shift)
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
float DiskNoise(float3 p)
{
    float n = Fbm3(p);
    float n2 = Fbm3(p * 2.0 + float3(1.2, 4.3, 0.5));
    return saturate(n * 0.7 + n2 * 0.3);
}

float3 EvaluateSky(float3 direction, float time)
{
    // Slider-Parameter aus JSON
    float diskBrightness = Param(0);
    float flowSpeed      = Param(1);
    float dopplerMult    = Param(2);
    float photonBoost    = Param(3);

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
        float noiseDens = DiskNoise(uvw);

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
        float3 emission = BlackbodyAnalytic(diskTemperature, totalShift);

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
    float3 stars = SkyStarsFine(bentRay, 0.7, time);

    // 5. Gesamtbild & Tonemapping
    float3 finalRgb = diskLuminance + ringColor + stars;
    return Tonemap(finalRgb);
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
