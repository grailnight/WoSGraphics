// Clean-slate NYC wet surface, puddle, 3x3 Voronoi ripple, wall streak,
// energy-conserving clearcoat, and Insomniac-style hero cloth sheen module.
//
// Shared across deferred_resolve.hlsl, sky_resolve.hlsl, and deferred_rain_ssr.hlsl
// so wetness, puddle masks, and ripple normals are bit-identical in every pass.
#ifndef WOS_WET_SURFACE_HLSL
#define WOS_WET_SURFACE_HLSL

// Controls: x enabled, y wetness, z puddle coverage, w ripple strength.
float4 RainSurface : register(c40);
// Absolute camera origin xyz, animation time in seconds w.
float4 RainOrigin : register(c41);
// x puddle size in world units, y SSR strength, z ray distance, w thickness.
float4 RainReflection : register(c42);

float RainHash(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float2 RainHash2(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float RainNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(RainHash(i), RainHash(i + float2(1, 0)), f.x),
                lerp(RainHash(i + float2(0, 1)), RainHash(i + float2(1, 1)), f.x), f.y);
}

// Compute porosity (0 = glass/metal/painted, 1 = asphalt/concrete/brick/roof).
// Porous materials darken significantly when soaked; non-porous ones mainly get a coat.
float WoSRainPorosity(float materialClass, float rainClass)
{
    if (abs(rainClass - 1.0) < 0.25) return 0.92; // road / asphalt
    if (abs(materialClass - 2.0) < 0.5 || abs(materialClass - 3.0) < 0.5 ||
        abs(materialClass - 4.0) < 0.5 || abs(materialClass - 7.0) < 0.5)
        return 0.85; // concrete, brick, asphalt, roof
    if (abs(materialClass - 6.0) < 0.5 || abs(materialClass - 8.0) < 0.5)
        return 0.60; // wood, rubber
    if (abs(materialClass - 1.0) < 0.5 || abs(materialClass - 5.0) < 0.5 ||
        abs(materialClass - 11.0) < 0.5 || abs(materialClass - 13.0) < 0.5)
        return 0.12; // metal, glass, painted metal, symbiote
    return 0.45;
}

// Returns float3(wetness, puddleMask, wallStreakMask).
// skyExposure (0..1) comes from AmbientVisibility (which includes top-down SkyHeight)
// so bridges, tunnels and overhangs keep dry ground and suppress falling ripples.
float3 RainMaskEx(float3 absolutePosition, float3 normal, float rainClass, float materialClass, float skyExposure)
{
    if (RainSurface.x < 0.5 || RainSurface.y <= 0.0) return 0.0;

    float isRoad = 1.0 - step(0.25, abs(rainClass - 1.0));
    float isBody = 1.0 - step(0.25, abs(rainClass - 2.0));
    float isFoliage = abs(materialClass - 10.0) < 0.5 ? 1.0 : 0.0;
    float isGlass = abs(materialClass - 5.0) < 0.5 ? 1.0 : 0.0;

    // Sky-open shelter factor: Manhattan street canyons have skyExposure ~0.18..0.45,
    // so only suppress puddles under true solid overhangs/bridges/tunnels (<0.14).
    float openSky = smoothstep(0.03, 0.15, skyExposure);
    float upFacing = smoothstep(0.45, 0.88, normal.y);
    float verticalMask = smoothstep(0.55, 0.15, abs(normal.y));

    float baseWet = saturate(RainSurface.y);

    // Roads, rooftops, and upward-facing city surfaces soak directly from the sky.
    float flatSurfaceWet = baseWet * lerp(0.32, 1.0, openSky) * saturate(isRoad + upFacing * 0.85 * (1.0 - isFoliage));
    // Hero/NPC suits get slick rain sheen even in motion.
    float bodyWet = baseWet * isBody * lerp(0.55, 1.0, openSky);

    // Vertical NYC walls & skyscraper glass get animated downward rain streaks.
    float2 wallCoord = abs(normal.x) > abs(normal.z) ? absolutePosition.zy : absolutePosition.xy;
    float streakCol = RainNoise(float2(wallCoord.x * 1.45, wallCoord.y * 0.12 + RainOrigin.w * 0.55));
    float streakFine = RainNoise(float2(wallCoord.x * 4.2 + 7.1, wallCoord.y * 0.35 + RainOrigin.w * 1.35));
    float wallStreak = smoothstep(0.46, 0.86, streakCol * 0.65 + streakFine * 0.35)
                     * verticalMask * baseWet * lerp(0.25, 1.0, openSky) * (1.0 - isBody) * (1.0 - isFoliage);
    float wallWet = (0.38 * baseWet * verticalMask * lerp(0.2, 1.0, openSky) + 0.62 * wallStreak) * (1.0 - isBody) * (1.0 - isFoliage);
    if (isGlass > 0.5) wallWet *= 1.15;

    float wet = saturate(max(max(flatSurfaceWet, bodyWet), wallWet));

    // Multi-scale organic puddle field on roads and flat open-sky rooftops/ledges.
    float flatPuddle = smoothstep(0.82, 0.95, normal.y);
    float2 p = absolutePosition.xz / max(RainReflection.x * 0.65, 0.25);
    float macroField = RainNoise(p);
    float detailField = RainNoise(p * 2.47 + float2(17.3, 9.7));
    float microBreakup = RainNoise(p * 6.3 - float2(4.1, 13.2));
    float field = macroField * 0.52 + detailField * 0.34 + microBreakup * 0.14;
    // Balanced threshold so Puddles ~0.65-0.85 produces realistic organic puddles
    // with rich dark damp asphalt/tar visible around them instead of wall-to-wall flooding.
    float threshold = lerp(1.02, 0.46, saturate(RainSurface.z));
    float puddleRegion = smoothstep(threshold, threshold + 0.08, field);
    float isHorizontalCity = (1.0 - isBody) * (1.0 - isFoliage) * (1.0 - isGlass);
    float puddleSurface = saturate(isRoad + isHorizontalCity * 0.85);
    // Crisp mirror puddle pockets even at moderate wetness (0.20..0.32) without drenching walls.
    float puddleWet = smoothstep(0.05, 0.30, baseWet);
    float puddle = puddleRegion * flatPuddle * puddleSurface * puddleWet * openSky;

    return float3(wet, puddle, wallStreak);
}

// Backwards-compatible wrapper when skyExposure is unavailable.
float2 RainMask(float3 absolutePosition, float3 normal, float materialClass)
{
    return RainMaskEx(absolutePosition, normal, materialClass, 0.0, 1.0).xy;
}

// Seamless overlapping 2x2 Voronoi raindrop ripple rings (zero grid seams, fast & register-lean).
float2 WoSRippleLayer(float2 uv, float time)
{
    float2 p = uv - 0.5;
    float2 cell = floor(p);
    float2 f = frac(p);
    float2 grad = 0.0;
    [unroll] for (int dy = 0; dy <= 1; ++dy)
    {
        [unroll] for (int dx = 0; dx <= 1; ++dx)
        {
            float2 neighbor = float2(dx, dy);
            float2 jitter = RainHash2(cell + neighbor);
            float phase = frac(time + jitter.x * 1.73 + jitter.y * 0.91);
            float2 diff = neighbor + (0.22 + 0.56 * jitter) - f;
            float dist = length(diff);
            float wave = dist - phase * 0.54;
            float env = smoothstep(0.0, 0.09, phase) * (1.0 - phase) * (1.0 - phase);
            float ring = sin(wave * 38.0) * exp(-56.0 * wave * wave) * env * smoothstep(0.62, 0.14, dist);
            grad += (diff / max(dist, 0.02)) * ring;
        }
    }
    return grad;
}

// Perturbs surface normal with seamless 3x3 puddle ripples (distance-faded to prevent aliasing)
// plus subtle vertical water-bead distortion on soaked building walls & windows.
float3 RainNormalEx(float3 worldPos, float3 n, float puddle, float wallStreak, float viewDist)
{
    float rippleFade = 1.0 - smoothstep(22.0, 68.0, viewDist);
    float3 result = n;

    [branch] if (puddle > 0.005)
    {
        float2 ripple = 0.0;
        if (RainSurface.w > 0.001 && rippleFade > 0.005)
        {
            float2 r0 = WoSRippleLayer(worldPos.xz * 1.55, RainOrigin.w * 0.72);
            float2 r1 = WoSRippleLayer(worldPos.xz * 2.85 + float2(11.3, 5.7), RainOrigin.w * 0.98 + 0.37);
            ripple = (r0 * 0.68 + r1 * 0.32) * (0.042 * RainSurface.w * rippleFade);
        }
        // Puddles flatten underlying asphalt micro-bumps into a calm mirror water plane.
        float3 puddleN = normalize(float3(ripple.x, 1.0, ripple.y));
        result = normalize(lerp(n, puddleN, saturate(puddle * 0.94)));
    }
    else if (wallStreak > 0.02 && rippleFade > 0.01)
    {
        // Subtle downward water-bead normal deflection on wet glass/brick facades.
        float2 wc = abs(n.x) > abs(n.z) ? worldPos.zy : worldPos.xy;
        float w1 = RainNoise(float2(wc.x * 5.5, wc.y * 1.4 + RainOrigin.w * 2.1));
        float w2 = RainNoise(float2(wc.x * 5.5 + 0.18, wc.y * 1.4 + RainOrigin.w * 2.1));
        float bead = (w2 - w1) * wallStreak * 0.09 * rippleFade;
        float3 tangent = abs(n.x) > abs(n.z) ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
        result = normalize(n + tangent * bead + float3(0.0, -abs(bead) * 0.5, 0.0));
    }

    return result;
}

float3 RainNormal(float3 worldPos, float3 n, float puddle)
{
    return RainNormalEx(worldPos, n, puddle, 0.0, 10.0);
}

// Energy-conserving GGX clearcoat lobe for puddles, rain film, and wet symbiote.
// Returns coat specular radiance and outputs baseTransmittance = (1 - coat * F_coat)
// so underlying diffuse/specular properly lose energy where the water layer reflects.
float3 RainCoatConserving(float3 n, float3 v, float3 l, float3 radiance, float coat, float coatAlpha, out float baseTransmittance)
{
    baseTransmittance = 1.0;
    if (coat <= 0.0) return 0.0;
    float3 h = v + l;
    float hh = dot(h, h);
    float nv = saturate(dot(n, v));
    float nl = saturate(dot(n, l));
    if (hh < 1e-8 || nv <= 0.0 || nl <= 0.0) return 0.0;
    h *= rsqrt(hh);
    float nh = saturate(dot(n, h));
    float vh = saturate(dot(v, h));

    float a2 = coatAlpha * coatAlpha;
    float denom = nh * nh * (a2 - 1.0) + 1.0;
    float d = a2 / max(3.14159265 * denom * denom, 1e-6);
    float vis = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 0.0001);
    float x = 1.0 - vh; float x2 = x * x;
    float f = 0.02 + 0.98 * (x2 * x2 * x); // IOR 1.333 water / clearcoat F0 = 0.02
    baseTransmittance = 1.0 - saturate(coat * f);
    return radiance * nl * min(d * vis * f, 12.0) * coat;
}

float3 RainCoat(float3 n, float3 v, float3 l, float3 radiance, float puddle)
{
    float dummy;
    return RainCoatConserving(n, v, l, radiance, puddle, 0.055, dummy);
}

// Dye-proportional woven fabric micro-fiber sheen tint (soft desaturated textile fuzz, never plastic white).
float3 HeroClothSheenColor(float3 albedo)
{
    float3 baseAlb = saturate(albedo);
    float albLuma = dot(baseAlb, float3(0.2126, 0.7152, 0.0722));
    return lerp(baseAlb, albLuma.xxx, 0.35) * 0.55 + baseAlb * 0.35 + float3(0.018, 0.018, 0.020);
}

// Estevez & Kulla 2017 matte woven fabric Charlie micro-fiber sheen + soft fiber wrap diffuse.
float3 HeroClothSheen(float3 n, float3 v, float3 l, float3 radiance, float3 albedo, float weight)
{
    if (weight <= 0.0) return 0.0;
    float3 baseAlb = saturate(albedo);
    float rawNl = dot(n, l);
    float nl = saturate(rawNl);
    // Soft subsurface fiber scatter + subtle backlit grazing silhouette rim on Spider-Man.
    float nv = saturate(dot(n, v));
    float wrap = saturate((rawNl + 0.20) / 1.20);
    float backAlign = saturate(dot(-v, l) * 0.5 + 0.5);
    float backRim = pow(1.0 - nv, 4.0) * smoothstep(-0.32, 0.28, rawNl) * (backAlign * backAlign);
    float3 sheenColor = HeroClothSheenColor(baseAlb);
    float3 wrapDiff = radiance * (baseAlb * (max(wrap - nl, 0.0) * 0.22) + sheenColor * (backRim * 0.55));

    float3 h = v + l;
    float hh = dot(h, h);
    if (hh < 1e-8 || nv <= 0.0 || nl <= 0.0) return wrapDiff * weight;
    h *= rsqrt(hh);
    float nh = saturate(dot(n, h));
    float sin2h = max(1.0 - nh * nh, 0.0078125);
    float invR = 1.39; // matte woven textile fiber roughness ~0.72 (soft fuzz, never glossy satin)
    float d = (2.0 + invR) * pow(sin2h, invR * 0.5) / (2.0 * 3.14159265);
    float vis = 1.0 / max(4.0 * (nl + nv - nl * nv), 0.18);
    float rim = pow(1.0 - nv, 3.6) * smoothstep(0.0, 0.35, nl);
    float3 sheen = radiance * nl * sheenColor * (min(d * vis, 1.4) * 0.28 + rim * 0.18);
    return (sheen + wrapDiff) * weight;
}

#endif
