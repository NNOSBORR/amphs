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
// Volumetric Nebula Sky Shader für Starline
// Original von al-ro (Shader of the Week)
// =============================================================================

static const float PI = 3.14159265359;
static const float TWO_PI = 6.28318530718;

#define CLOUD_EXTENT 10.0
static const float3 minCorner = float3(-CLOUD_EXTENT, -CLOUD_EXTENT, -CLOUD_EXTENT);
static const float3 maxCorner = float3(CLOUD_EXTENT, CLOUD_EXTENT, CLOUD_EXTENT);

// Rayleigh- & Ozon-Absorptionskoeffizienten
static const float3 BETA_RAYLEIGH = 100.0 * float3(0.05802, 0.14558, 0.331);
static const float3 BETA_OZONE    = float3(0.650, 1.881, 0.085);

static const float3 sigmaS = 2.0 * BETA_RAYLEIGH;
static const float3 sigmaA = 4.0 * (BETA_RAYLEIGH + 3.0 * BETA_OZONE);
static const float3 sigmaE = sigmaA;

// Umbenannt zu CustomHash33, um Kollisionen mit Starlines interner Hash33 zu vermeiden
float3 CustomHash33(float3 p3)
{
    p3 = frac(p3 * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return 2.0 * frac((p3.xxy + p3.yxx) * p3.zyx) - 1.0;
}

float GetGlow(float dist, float radius, float intensity)
{
    return max(0.0, pow(radius / max(dist, 1e-5), intensity));
}

// Inigo-Quilez-Cosine-Palette für eingebettete Sternfarben
float3 GetStarColour(float t)
{
    float3 a = float3(0.65, 0.65, 0.65);
    float3 b = 1.0 - a;
    float3 c = float3(1.0, 1.0, 1.0);
    float3 d = float3(0.15, 0.5, 0.75);
    return pow(max(a + b * cos(TWO_PI * (c * t + d)), 0.0), float3(2.2, 2.2, 2.2));
}

// Eingebettete Protosterne im Inneren des Nebels
float3 GetStars(float3 p)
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
                float3 h = CustomHash33(c);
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
    float3 rand2 = clamp(0.5 + 0.5 * CustomHash33(cell + float3(3.12, 104.9, -9.5)), 0.0, 1.0);
    return float3(0.05, 0.05, 0.05) * rand.z * step(0.45, rand2.z) * 
           lerp(float3(1.0, 1.0, 1.0), GetStarColour(rand.y), 0.3) * 
           smoothstep(0.5, 0.0, d) * GetGlow(d, 0.25, 2.0);
}

// Gyroid-Schnittfunktion
float Gyroid(float3 p, float thickness, float bias, float frequency)
{
    return clamp(abs(dot(sin(p * 0.5), cos(p.zxy * 1.23) * frequency) - bias) - thickness, 0.0, 3.0) / 3.0;
}

// Fraktales Gyroid-Rauschen
float FbmGyroid(float3 p)
{
    const int octaves = 8;
    const float fbmScale = 1.95;
    const float a = PI / float(octaves);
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
        res += amplitude * Gyroid(p, 0.1, 0.0, frequency);
        p = mul(m3, p);
        weight += amplitude;
        amplitude *= (i < 4 ? 0.9 : 0.7);
        frequency *= (i < 3 ? 0.65 : 0.78);
    }
    return saturate(res / weight);
}

bool InsideAABB(float3 p)
{
    float eps = 1e-3;
    return (p.x > minCorner.x - eps) && (p.y > minCorner.y - eps) && (p.z > minCorner.z - eps) &&
           (p.x < maxCorner.x + eps) && (p.y < maxCorner.y + eps) && (p.z < maxCorner.z + eps);
}

float CloudDensity(float3 p, float densityMult)
{
    if (!InsideAABB(p))
        return 0.0;

    float noise = FbmGyroid(0.25 * p);
    float distP = length(p);
    float structure = smoothstep(3.0, 5.0, distP) * smoothstep(0.05, 0.1, noise);
    float haze = smoothstep(2.0, 10.0, distP) * smoothstep(0.02, 0.5, noise);

    return (3e-4 + (0.5 * haze + 0.75 * structure)) * densityMult;
}

// Slab-Methode für AABB-Schnitt
bool IntersectAABB(float3 rayOrigin, float3 rayDir, out float tNear, out float tFar)
{
    float3 invD = 1.0 / (rayDir + sign(rayDir) * 1e-6);
    float3 t0 = (minCorner - rayOrigin) * invD;
    float3 t1 = (maxCorner - rayOrigin) * invD;
    float3 tMin = min(t0, t1);
    float3 tMax = max(t0, t1);

    tNear = max(max(tMin.x, tMin.y), tMin.z);
    tFar  = min(min(tMax.x, tMax.y), tMax.z);

    if (InsideAABB(rayOrigin))
        tNear = 1e-4;

    return tNear < tFar && tFar > 0.0;
}

// Phasenfunktion nach Henyey-Greenstein
float HenyeyGreenstein(float g, float costh)
{
    return (1.0 / (4.0 * PI)) * ((1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * costh, 1e-4), 1.5));
}

// Mehrfachstreuungs-Kaskade
float3 MultipleOctaves(float extinction, float mu, float stepL, float scatterBoost)
{
    float3 luminance = float3(0.0, 0.0, 0.0);
    float a = 1.0;
    float b = 1.0;
    float c = 1.0;

    [unroll(4)]
    for (float i = 0.0; i < 4.0; i += 1.0)
    {
        float phase = lerp(HenyeyGreenstein(-0.1 * c, mu), HenyeyGreenstein(0.3 * c, mu), 0.7);
        luminance += b * phase * exp(-stepL * extinction * sigmaE * a);
        a *= 0.3;
        b *= 0.5;
        c *= 0.5;
    }
    return luminance * scatterBoost;
}

// Lichtstrahl-Abtastung in Richtung des Zentralsterns
float3 LightRay(float3 p, float mu, float3 sunDir, float densityMult, float scatterBoost)
{
    float lightRayDist = CLOUD_EXTENT * 0.25;
    float stepL = lightRayDist / 6.0;
    float densityAccum = 0.0;

    [unroll(6)]
    for (int j = 0; j < 6; j++)
    {
        densityAccum += CloudDensity(p + sunDir * (float(j) * stepL), densityMult);
    }

    float3 beersLaw = MultipleOctaves(densityAccum, mu, stepL, scatterBoost);
    float3 powderEffect = beersLaw * 2.0 * (1.0 - exp(-stepL * densityAccum * 2.0 * sigmaE));

    return lerp(powderEffect, beersLaw, 0.5 + 0.5 * mu);
}

// ACES Filmic Tonemapping
float3 ACESFilm(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

// Einstiegspunkt für Starline Sky-Shader
float3 EvaluateSky(float3 direction, float time)
{
    float powerParam    = Param(0);
    float densityParam  = Param(1);
    float starIntensity = Param(2);
    float scatterBoost  = Param(3);

    float3 org = float3(0.0, 0.0, 0.0);
    float3 dir = normalize(direction);

    // Position der Haupt-Lichtquelle (Zentralstern)
    const float sunLoc = -1.0;
    const float sunHeight = 0.5;
    float3 sunDirection = normalize(float3(cos(sunLoc), sin(sunLoc), sunHeight));

    float3 background = 0.05 * float3(0.09, 0.33, 0.81);
    float mu = dot(dir, sunDirection);
    background += GetGlow(1.0 - (0.5 + 0.5 * mu), 0.00015, 0.9);

    float tNear, tFar;
    if (!IntersectAABB(org, dir, tNear, tFar))
    {
        return background + SkyStarsFine(direction, 0.6, time);
    }

    const int STEPS = 28;
    float stepS = (tFar - tNear) / float(STEPS);

    float jitter = frac(dot(CustomHash33(dir * 123.45), float3(1.0, 1.0, 1.0)));
    float dist = tNear + stepS * jitter;

    float3 p = org + dir * dist;
    float phaseFunction = lerp(HenyeyGreenstein(-0.3, mu), HenyeyGreenstein(0.3, mu), 0.7);
    float3 sunLight = float3(1.0, 1.0, 1.0) * powerParam;

    float3 totalTransmittance = float3(1.0, 1.0, 1.0);
    float3 color = float3(0.0, 0.0, 0.0);

    [loop]
    for (int i = 0; i < STEPS; i++)
    {
        float density = CloudDensity(p, densityParam);

        if (density > 0.0)
        {
            float3 sampleSigmaS = sigmaS * density;
            float3 sampleSigmaE = sigmaE * density;

            float3 ambient = 1.0 * GetStars(p) +
                             2.0 * GetStars(1.5 * p + 17.51) +
                             1.0 * GetStars(2.4 * p - 6.2) +
                             GetStars(3.7 * p + 109.9);
            ambient *= smoothstep(1e-3, 2e-3, density) * starIntensity;

            float3 inscattered = LightRay(p, mu, sunDirection, densityParam, scatterBoost);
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

    color = ACESFilm(color);
    color = pow(max(color, 0.0), float3(0.4545, 0.4545, 0.4545));

    float3 bgStars = SkyStarsFine(direction, 0.5, time);
    return saturate(color + bgStars * totalTransmittance.x * 0.4);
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
