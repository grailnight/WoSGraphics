// Eclipse/Bliss-inspired procedural multi-layer volumetric cloud field for Web of Shadows.
// Features Perlin-Worley cauliflower cumulus + towering congestus/anvil profiles,
// curl-warped wispy edge erosion, subtle dappled altocumulus, and feathery cirrus.
// Shared between wos_clouds.hlsli, cloud_march.hlsl, and bloom_gta.hlsl.
#ifndef WOS_SHARED_CLOUD_FIELD
#define WOS_SHARED_CLOUD_FIELD

float WoSCloudHash(float3 p)
{
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float3 WoSCloudHash3(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}

float WoSCloudHash2(float2 p)
{
    float3 p3 = frac(float3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float WoSCloudNoise2(float2 x)
{
    float2 i = floor(x);
    float2 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    float a = WoSCloudHash2(i);
    float b = WoSCloudHash2(i + float2(1.0, 0.0));
    float c = WoSCloudHash2(i + float2(0.0, 1.0));
    float d = WoSCloudHash2(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float WoSCloudNoise(float3 x)
{
    float3 cell = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = WoSCloudHash(cell);
    float n100 = WoSCloudHash(cell + float3(1.0, 0.0, 0.0));
    float n010 = WoSCloudHash(cell + float3(0.0, 1.0, 0.0));
    float n110 = WoSCloudHash(cell + float3(1.0, 1.0, 0.0));
    float n001 = WoSCloudHash(cell + float3(0.0, 0.0, 1.0));
    float n101 = WoSCloudHash(cell + float3(1.0, 0.0, 1.0));
    float n011 = WoSCloudHash(cell + float3(0.0, 1.0, 1.0));
    float n111 = WoSCloudHash(cell + float3(1.0, 1.0, 1.0));

    float x00 = lerp(n000, n100, f.x);
    float x10 = lerp(n010, n110, f.x);
    float x01 = lerp(n001, n101, f.x);
    float x11 = lerp(n011, n111, f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}

// Fast seam-free 2x2x2 jittered 3D Worley billow (returns 1 at puff centers, 0 at crevices).
// Uses a compact loop to keep ps_3_0 temp register usage minimal.
float WoSCloudWorley3(float3 x)
{
    float3 p = x - 0.5;
    float3 cell = floor(p);
    float3 f = frac(p);

    float minD2 = 4.0;
    [loop]
    for (int iz = 0; iz < 2; ++iz)
    {
        [loop]
        for (int iy = 0; iy < 2; ++iy)
        {
            [loop]
            for (int ix = 0; ix < 2; ++ix)
            {
                float3 o = float3(ix, iy, iz);
                float3 d = o + (WoSCloudHash3(cell + o) * 0.56 - 0.28) - f;
                minD2 = min(minD2, dot(d, d));
            }
        }
    }

    return 1.0 - saturate(sqrt(minD2) * 0.92);
}

float WoSCloudRemap(float v, float lo, float hi)
{
    return saturate((v - lo) / max(hi - lo, 1e-4));
}

// Macro weather + cloud-type height shaping (flat condensation base, cumulus humilis
// to towering congestus/anvil heads).
float WoSCloudMacroProfile(float2 qxz, float height, out float weather, out float anvilBoost)
{
    float w0 = WoSCloudNoise2(qxz * 0.22 + float2(3.1, 7.4));
    float w1 = WoSCloudNoise2(qxz * 0.50 + float2(11.3, 2.7));
    weather = saturate(w0 * 0.68 + w1 * 0.32);

    // Cloud-type field: thin backlit veil wisps up to towering dramatic congestus heads.
    float cloudType = WoSCloudNoise2(qxz * 0.22 + float2(23.7, 14.9));
    float topFade = lerp(0.36, 0.98, smoothstep(0.12, 0.88, cloudType * 0.58 + weather * 0.42));

    // Crisp flat base + sculpted dome taper.
    float baseShape = smoothstep(0.0, 0.08, height);
    float topShape  = 1.0 - smoothstep(topFade * 0.44, topFade, height);

    // Subtle anvil spread near the crown of tall congestus cells.
    anvilBoost = smoothstep(0.52, 0.88, cloudType)
               * smoothstep(0.54, 0.78, height)
               * (1.0 - smoothstep(0.78, 0.98, height)) * 0.22;

    return baseShape * topShape;
}

// Lean base density for sun-ray optical depth integration (matches main body closely).
float WoSSharedCloudLightDensity(float3 world, float bottom, float top, float3 wind, float4 layer, float4 shapeParams)
{
    float height = saturate((world.y - bottom) / max(top - bottom, 1.0));
    if (height <= 0.002 || height >= 0.998)
        return 0.0;

    float invSize = 1.0 / max(layer.z, 20.0);
    float3 q = world * invSize + wind;
    q.xz += (height * 0.18 + height * height * 0.20) * float2(0.85, 0.42);

    float weather, anvilBoost;
    float profile = WoSCloudMacroProfile(q.xz, height, weather, anvilBoost);
    if (profile <= 0.002)
        return 0.0;

    float n0 = WoSCloudNoise(q * float3(0.88, 0.72, 0.88));
    float n1 = WoSCloudNoise(q * float3(1.85, 1.55, 1.85) + float3(5.3, 2.1, 7.9));
    float body = n0 * 0.65 + n1 * 0.35;

    float coverage = saturate(layer.y);
    float field = body * 0.62 + weather * 0.38 + anvilBoost;
    float threshold = lerp(0.76, 0.20, coverage);
    float baseMass = WoSCloudRemap(field, threshold, threshold + 0.26);

    float densityHeight = lerp(0.95, 1.55, smoothstep(0.05, 0.50, height));
    return saturate(baseMass * profile * densityHeight) * smoothstep(0.0, 0.06, coverage);
}

// Full-detail Eclipse/Bliss sculptural cumulus density with Worley cauliflower puffs
// and curl-warped wispy perimeter erosion.
float WoSSharedCloudDensity(float3 world, float bottom, float top, float3 wind, float4 layer, float4 shapeParams)
{
    float height = saturate((world.y - bottom) / max(top - bottom, 1.0));
    if (height <= 0.002 || height >= 0.998)
        return 0.0;

    float invSize = 1.0 / max(layer.z, 20.0);
    float3 q = world * invSize + wind;
    // Wind shear leans tall cloud towers gracefully in the upper atmosphere.
    q.xz += (height * 0.18 + height * height * 0.20) * float2(0.85, 0.42);

    float weather, anvilBoost;
    float profile = WoSCloudMacroProfile(q.xz, height, weather, anvilBoost);
    if (profile <= 0.002)
        return 0.0;

    // Fast macro pre-rejection before Worley detail.
    float coverage = saturate(layer.y);
    float threshold = lerp(0.76, 0.20, coverage);
    if (weather * 0.38 + anvilBoost + 0.64 < threshold)
        return 0.0;

    // Coherent macro cloud body: Perlin-FBM defines majestic connected banks (no isolated smooth pebbles),
    // lightly modulated by Worley for broad billowing lobes.
    float n0 = WoSCloudNoise(q * float3(0.78, 0.65, 0.78));
    float n1 = WoSCloudNoise(q * float3(1.85, 1.55, 1.85) + float3(5.3, 2.1, 7.9));
    float body = n0 * 0.68 + n1 * 0.32;

    float field = body * 0.60 + weather * 0.40 + anvilBoost;
    float baseMass = WoSCloudRemap(field, threshold, threshold + 0.25) * profile;
    if (baseMass <= 0.002)
        return 0.0;

    // Curl-like turbulent warp for wind-shredded, ragged atmospheric wisps.
    float detailStrength = saturate(shapeParams.y) * 0.65 + 0.35;
    float c1 = WoSCloudNoise2(q.xz * 2.05 + float2(9.2, 4.1)) - 0.5;
    float c2 = WoSCloudNoise2(q.xz * 2.05 + float2(17.6, 13.8)) - 0.5;
    float3 qDetail = q + float3(c1, (c1 - c2) * 0.42, c2) * (0.44 * detailStrength);

    // Multi-frequency Worley cauliflower puffs + crisp high-frequency torn FBM filaments.
    float w1 = WoSCloudWorley3(qDetail * float3(2.85, 2.45, 2.85) + float3(17.1, 9.4, 13.7));
    float e1 = WoSCloudNoise(qDetail * 6.10 + float3(31.4, 15.2, 23.8));
    float e2 = WoSCloudNoise(qDetail * 13.4 + float3(7.9, 21.3, 41.2));
    float detailFbm = saturate(w1 * 0.42 + e1 * 0.36 + e2 * 0.22);
    detailFbm = detailFbm * detailFbm * (1.85 - 0.85 * detailFbm);

    // Ragged atmospheric carving: breaks smooth ovals into crisp billowing tufts & torn wispy rims.
    float edgeWeight = pow(saturate(1.0 - baseMass * 0.50), 0.75);
    float erodeAmt = lerp(0.42, 0.78, smoothstep(0.04, 0.65, height)) * detailStrength;
    float eroded = baseMass - (1.0 - detailFbm) * erodeAmt * (0.34 + 0.66 * edgeWeight);

    float densityScale = lerp(0.95, 1.68, smoothstep(0.05, 0.52, height));
    return saturate(eroded * densityScale) * smoothstep(0.0, 0.06, coverage);
}

// Mid-altitude dappled altocumulus patches (pure multi-octave FBM, no contour rings).
float WoSAltocumulusDensity(float2 worldXZ, float3 wind)
{
    float2 p = worldXZ * 0.00042 + wind.xz * 0.20;
    float2 warp = float2(
        WoSCloudNoise2(p * 1.20 + float2(6.4, 2.1)) - 0.5,
        WoSCloudNoise2(p * 1.20 + float2(15.2, 9.7)) - 0.5
    );
    float2 pw = p + warp * 0.42;
    float fbm = WoSCloudNoise2(pw * 2.40 + float2(1.7, 8.3)) * 0.55
              + WoSCloudNoise2(pw * 5.40 + float2(11.4, 4.9)) * 0.30
              + WoSCloudNoise2(pw * 11.2 + float2(23.1, 3.2)) * 0.15;
    float patchMask = WoSCloudNoise2(p * 0.55 + float2(27.1, 13.4));
    return smoothstep(0.56, 0.84, fbm) * smoothstep(0.46, 0.78, patchMask);
}

// High-altitude feathery cirrus / cirrostratus streaks (pure stretched FBM wisps).
float WoSCirrusDensity(float2 worldXZ, float3 wind)
{
    float2 p = worldXZ * 0.00022 + wind.xz * 0.10;
    float2 stretch = float2(p.x * 0.38 + p.y * 0.22, -p.x * 0.22 + p.y * 1.85);
    float warp0 = (WoSCloudNoise2(stretch * 1.25 + float2(4.2, 8.9)) - 0.5) * 0.90;
    float2 sw = stretch + float2(warp0, -warp0 * 0.55);
    float fbm = WoSCloudNoise2(sw * 2.40 + float2(2.1, 6.7)) * 0.52
              + WoSCloudNoise2(sw * 5.60 + float2(12.1, 3.7)) * 0.31
              + WoSCloudNoise2(sw * 12.2 + float2(29.4, 9.1)) * 0.17;
    float skyMask = WoSCloudNoise2(p * 0.65 + float2(19.3, 6.1));
    return smoothstep(0.55, 0.84, fbm) * smoothstep(0.38, 0.76, skyMask);
}

float3 WoSCloudDomePoint(float3 p, float3 origin, float curvature)
{
    float2 offset = p.xz - origin.xz;
    p.y += curvature * dot(offset, offset);
    return p;
}

float WoSCloudDomeIntersection(float height, float vertical, float a)
{
    float root = sqrt(vertical * vertical + 4.0 * a * height);
    if (vertical >= 0.0)
        return 2.0 * height / max(root + vertical, 1.0e-8);
    return (root - vertical) / max(2.0 * a, 1.0e-8);
}

#endif
