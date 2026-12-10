// Eclipse/Bliss-inspired physically-based multi-layer volumetric cloud renderer
// for Spider-Man: Web of Shadows (Cumulus/Congestus + Altocumulus + Cirrus).
//
// Features:
// - Sculptural Perlin-Worley cumulus with flat condensation bases & anvil tops
// - 4-octave multi-scattering with strong Mie silver-lining & Beer-Powder relief
// - Cool slate-cobalt undersides contrasting warm luminous sunlit crowns
// - Mid-altitude altocumulus veils + high-altitude fibrous cirrus streaks
// - Seamless horizon dissipation & atmospheric aerial perspective
//
// Constant contract unchanged (c16, c17, c20, c21).

#ifndef WOS_CLOUDS_INCLUDED
#define WOS_CLOUDS_INCLUDED

float4 gCloudParams      : register(c20);
float4 gCloudShape       : register(c21);
float4 gCloudSunRadiance : register(c16);
float4 gCloudAmbient     : register(c17);
#ifndef WOS_EXPOSURE_REG_DEFINED
#define WOS_EXPOSURE_REG_DEFINED
float4 gWoSExposure      : register(c15); // min EV, max EV, AgX punch, dayCycle solar mask (0=legacy, 1+mask=smooth)
#endif

#ifndef WOS_CLOUD_STEPS
#define WOS_CLOUD_STEPS 56
#endif
#ifndef WOS_CLOUD_GEOMETRY_STEPS
#define WOS_CLOUD_GEOMETRY_STEPS 24
#endif

#include "wos_cloud_field.hlsli"

float WoSCloudDensity(float3 world, float bottom, float top, float3 wind)
{
    return WoSSharedCloudDensity(world, bottom, top, wind, gCloudParams, gCloudShape);
}

float WoSCloudPhase(float cosine, float g)
{
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosine, 0.025);
    return (1.0 - g2) / (denom * sqrt(denom));
}

struct WoSCloudRay
{
    float enter;
    float leave;
    float curvature;
    float opacity;
};

bool WoSCloudRaySetup(float3 origin, float3 ray, float limit, out WoSCloudRay segment)
{
    segment.enter = 0.0;
    segment.leave = 0.0;
    segment.curvature = 0.0;
    segment.opacity = 0.0;

    float bottom = gCloudParams.x;
    float top = bottom + max(gCloudShape.x, 10.0);
    float opacity = saturate(gCloudParams.w);
    if (opacity <= 0.001)
        return false;

    float vertical = (abs(ray.y) < 0.00001) ? 0.00001 : ray.y;
    float toBottom = (bottom - origin.y) / vertical;
    float toTop = (top - origin.y) / vertical;
    float enter = max(min(toBottom, toTop), 0.0);
    float leave = min(max(toBottom, toTop), limit);

    if (origin.y > bottom && origin.y < top)
        enter = 0.0;

    float curvature = smoothstep(0.0, 400.0, bottom - origin.y) / 80000.0;
    float quadratic = curvature * dot(ray.xz, ray.xz);
    if (quadratic > 1.0e-10)
    {
        enter = WoSCloudDomeIntersection(bottom - origin.y, ray.y, quadratic);
        leave = min(WoSCloudDomeIntersection(top - origin.y, ray.y, quadratic), limit);
    }
    if (leave <= enter)
        return false;

    // Seamless horizon & distance fade: clouds dissolve smoothly into the sky
    // BEFORE hitting the far skyline silhouette.
    if (origin.y < bottom)
    {
        float horizonFade = smoothstep(0.022, 0.15, ray.y);
        float distFade = 1.0 - smoothstep(3800.0, 13000.0, enter);
        opacity *= horizonFade * distFade;
    }
    else if (origin.y > top)
    {
        opacity *= (1.0 - smoothstep(5000.0, 14000.0, enter)) * smoothstep(0.02, 0.14, -ray.y);
    }
    else
    {
        opacity *= 1.0 - smoothstep(5000.0, 14000.0, enter);
    }
    if (opacity <= 0.001)
        return false;

    segment.enter = enter;
    // Cap marched span to 7500 units so step size stays fine and crisp.
    segment.leave = enter + min(leave - enter, 7500.0);
    segment.curvature = curvature;
    segment.opacity = opacity;
    return true;
}

float3 WoSCloudMarch(float3 origin, float3 ray, WoSCloudRay segment, float3 sunDirection, float jitter, float steps, out float transmittance)
{
    transmittance = 1.0;

    float bottom = gCloudParams.x;
    float top = bottom + max(gCloudShape.x, 10.0);
    float thickness = max(top - bottom, 1.0);
    float enter = segment.enter;
    float curvature = segment.curvature;
    float opacity = segment.opacity;
    float coverageGate = smoothstep(0.0, 0.06, saturate(gCloudParams.y));

    if (coverageGate <= 0.001)
        return 0.0;

    float span = segment.leave - enter;
    float stepSize = span / max(steps, 1.0);
    float3 wind = float3(gCloudShape.w, 0.0, gCloudShape.w * 0.35);

    float brightness = gCloudShape.z;
    float solarMask = (gWoSExposure.w >= 0.5) ? saturate(gWoSExposure.w - 2.0) : 1.0;
    float sunDay = smoothstep(-0.06, 0.08, sunDirection.y);
    float goldenHour = smoothstep(0.34, 0.01, sunDirection.y) * sunDay * solarMask;

    // Dramatic cinematic atmospheric palette: deep stormy slate-charcoal undersides
    // contrasting blazing golden backlit silver-lining rims (zero dusty-pink cast).
    float3 ambColor = lerp(float3(0.28, 0.35, 0.48), float3(0.24, 0.25, 0.34), goldenHour) * brightness;
    float skyDay = 1.0;
    if (gCloudAmbient.w == 11.0)
    {
        float3 nativeAmb = max(gCloudAmbient.rgb, 0.0);
        // Clean out dusty-pink/magenta cast so cloud bellies stay crisp stormy slate/umber.
        nativeAmb.g = lerp(nativeAmb.g, max(nativeAmb.g, min(nativeAmb.r, nativeAmb.b) * 0.96), 0.60);
        float ambLuma = dot(nativeAmb, float3(0.2126, 0.7152, 0.0722));
        // Scale direct sun on clouds by live sky ambient brightness so dusk/night
        // clouds darken naturally instead of glowing at full noon intensity.
        skyDay = smoothstep(0.050, 0.24, ambLuma);
        ambColor = lerp(ambLuma.xxx * float3(0.82, 0.88, 1.02), nativeAmb, 0.42) * (brightness * lerp(0.55, 0.78, skyDay));
    }

    float3 litColor = float3(1.12, 1.02, 0.88) * brightness;
    if (gCloudSunRadiance.w == 11.0)
    {
        float3 rawSun = max(gCloudSunRadiance.rgb, 0.0);
        // Softly compress extreme sun radiance while keeping luminous golden-hour rim energy.
        litColor = (rawSun / (1.0 + rawSun * 0.28)) * (brightness * 1.24);
    }
    // During the night moon arc (solarMask == 0), keep moonlit cloud rims restrained & cool silver
    // instead of applying warm sunset golden-hour tint to the rising moon.
    float directArcScale = lerp(0.18, 1.0, solarMask);
    litColor *= lerp(float3(1.0, 0.98, 0.94), float3(1.22, 0.88, 0.56), goldenHour * 0.68) * (sunDay * 0.78 * lerp(0.05, 1.0, skyDay) * directArcScale);

    // Pack phase terms into one float4 to stay lean on ps_3_0 temp registers.
    // Strong forward Mie silver-lining makes thin cloud wisps blaze gold around the sun.
    float cosTheta = dot(ray, sunDirection);
    float silverPeak = WoSCloudPhase(cosTheta, 0.84);
    float4 phasePack = float4(
        lerp(WoSCloudPhase(cosTheta, 0.56), WoSCloudPhase(cosTheta, -0.24), 0.20) * 0.64 + silverPeak * 0.34,
        lerp(WoSCloudPhase(cosTheta, 0.30), WoSCloudPhase(cosTheta, -0.10), 0.30) * 0.48 + pow(saturate(cosTheta), 6.0) * 0.28,
        lerp(WoSCloudPhase(cosTheta, 0.12), 1.0, 0.40) * 0.26,
        saturate(0.55 - 0.55 * cosTheta)
    );

    // Balanced volumetric extinction: deep stormy self-shadowed cores with feathery backlit edges.
    const float sigmaE = 0.025;

    float3 scattered = 0.0;
    float3 p = origin + ray * (enter + stepSize * jitter);

    [loop]
    for (int i = 0; i < WOS_CLOUD_STEPS; ++i)
    {
        if (i >= steps)
            break;

        float3 cloudPoint = WoSCloudDomePoint(p, origin, curvature);
        float density = WoSCloudDensity(cloudPoint, bottom, top, wind);

        if (density > 0.0025)
        {
            // 4 exponentially-spaced sun shadow taps (tight first step for crisp cauliflower relief).
            float lightStep = min(thickness * 0.085, max(gCloudParams.z, 20.0) * 0.19);
            float lightDepth = 0.0;
            float lightDist = 0.0;
            [loop]
            for (int ls = 0; ls < 4; ++ls)
            {
                float3 lp = p + sunDirection * (lightDist + 0.5 * lightStep);
                lightDepth += WoSSharedCloudLightDensity(WoSCloudDomePoint(lp, origin, curvature),
                                                         bottom, top, wind, gCloudParams, gCloudShape) * lightStep;
                lightDist += lightStep;
                lightStep *= 2.15;
            }

            float tau = lightDepth * sigmaE;

            // 4-octave high-contrast multi-scattering + blazing backlit silver-lining rim.
            float oct0 = exp(-tau) * phasePack.x;
            float oct1 = exp(-tau * 0.38) * phasePack.y;
            float oct2 = exp(-tau * 0.15) * phasePack.z;
            float oct3 = exp(-tau * 0.05) * 0.075;
            // Thin-edge golden silver-lining peaks where wisps partially transmit sunlight.
            float rimGlow = exp(-tau * 0.55) * (1.0 - exp(-tau * 2.2)) * min(phasePack.x * 0.45, 2.4);

            // Beer-Powder relief makes backlit crevices & cauliflower ridges pop in 3D.
            float powder = 1.0 - 0.82 * exp(-density * 7.5);
            float directEnergy = (oct0 + oct1 + oct2 + oct3 + rimGlow) * lerp(1.0, 0.48 + 0.72 * powder, phasePack.w);

            // Dramatic optical-depth shadowed base + luminous upper crown.
            float h = saturate((cloudPoint.y - bottom) / thickness);
            float coreAO = exp(-tau * 0.38 - density * 0.52);
            float3 ambTint = lerp(float3(0.32, 0.36, 0.46), float3(1.18, 1.20, 1.26), smoothstep(0.04, 0.88, h));
            float3 ambient = ambColor * ambTint * lerp(0.38, 1.0, coreAO);

            float3 luminance = ambient + litColor * directEnergy;

            float stepExtinction = max(density * sigmaE, 1e-5);
            float stepT = exp(-stepExtinction * stepSize);
            scattered += transmittance * luminance * (1.0 - stepT);
            transmittance *= stepT;

            if (transmittance < 0.015)
            {
                transmittance = 0.0;
                break;
            }
        }
        p += ray * stepSize;
    }

    // Subtle aerial-perspective horizon blend on distant cumulus banks.
    float distHaze = smoothstep(2600.0, 11500.0, enter) * 0.28;
    float3 hazeTarget = ambColor * 1.18 + litColor * (pow(saturate(cosTheta), 4.0) * 0.45);
    scattered = lerp(scattered, hazeTarget * (1.0 - transmittance), distHaze);

    // Layer 2 (Eclipse mid-altitude dappled altocumulus patches).
    if (ray.y > 0.05 && transmittance > 0.04 && origin.y < top + 450.0)
    {
        float altoAlt = top + 520.0;
        float altoDist = (altoAlt - origin.y) / max(ray.y, 0.05);
        if (altoDist > 0.0 && altoDist < 19000.0)
        {
            float2 altoXZ = origin.xz + ray.xz * altoDist;
            float aDens = WoSAltocumulusDensity(altoXZ, wind);
            float altoFade = smoothstep(0.05, 0.22, ray.y) * (1.0 - smoothstep(9500.0, 18500.0, altoDist));
            float altoAlpha = saturate(aDens * 0.24 * altoFade * coverageGate * saturate(gCloudParams.y * 1.10 + 0.10));
            if (altoAlpha > 0.002)
            {
                float aTrans = exp(-aDens * 0.75);
                float altoPhase = 0.42 + 0.55 * phasePack.x;
                float3 altoLit = ambColor * 0.92 + litColor * (0.82 * aTrans * altoPhase);
                scattered += transmittance * altoLit * altoAlpha;
                transmittance *= (1.0 - altoAlpha * 0.55);
            }
        }
    }

    // Layer 3 (Eclipse high-altitude feathery cirrus wisps).
    if (ray.y > 0.055 && transmittance > 0.04 && origin.y < bottom + thickness * 1.8)
    {
        float cirrusAlt = top + 1550.0;
        float cirrusDist = (cirrusAlt - origin.y) / max(ray.y, 0.055);
        if (cirrusDist > 0.0 && cirrusDist < 24000.0)
        {
            float2 cirrusXZ = origin.xz + ray.xz * cirrusDist;
            float cDens = WoSCirrusDensity(cirrusXZ, wind);
            float horizonFade = smoothstep(0.055, 0.24, ray.y) * (1.0 - smoothstep(12000.0, 23000.0, cirrusDist));
            float cirrusAlpha = saturate(cDens * 0.30 * horizonFade * coverageGate * saturate(gCloudParams.y * 1.05 + 0.18));
            if (cirrusAlpha > 0.002)
            {
                float cirrusPhase = 0.48 + 0.46 * phasePack.x;
                float3 cirrusLit = ambColor * 0.96 + litColor * (0.88 * cirrusPhase);
                scattered += transmittance * cirrusLit * cirrusAlpha;
                transmittance *= (1.0 - cirrusAlpha * 0.42);
            }
        }
    }

    transmittance = lerp(1.0, transmittance, opacity);
    return scattered * opacity;
}

float WoSCloudJitter(float2 pixelPosition)
{
    return frac(52.9829189 * frac(dot(floor(pixelPosition), float2(0.06711056, 0.00583715))));
}

// Unified composite helper (single WoSCloudMarch call site keeps ps_3_0 slot count lean).
float3 WoSCompositeCloudsUnified(sampler2D cloudBuffer, float useBuffer, WoSSurface surface, float2 uv,
                                 float2 pixelPosition, float3 sunDirection, out float transmittance)
{
    transmittance = 1.0;
    float3 scattered = 0.0;
    bool needMarch = false;
    float marchSteps = WOS_CLOUD_STEPS;
    WoSCloudRay segment;
    segment.enter = 0.0; segment.leave = 0.0; segment.curvature = 0.0; segment.opacity = 0.0;
    float3 origin = float3(gWoSCamRight.w, gWoSCamUp.w, gWoSCamForward.w);

    [branch] if (useBuffer > 0.5)
    {
        float4 stored = tex2Dlod(cloudBuffer, float4(uv, 0.0, 0.0));
        transmittance = saturate(stored.a);
        scattered = max(stored.rgb, 0.0);

        [branch] if (surface.isSky < 0.5)
        {
            bool crosses = WoSCloudRaySetup(origin, surface.worldDirection, 1.0e7, segment);
            if (!crosses || surface.distance <= segment.enter)
            {
                transmittance = 1.0;
                scattered = 0.0;
            }
            else if (surface.distance < segment.leave)
            {
                segment.leave = surface.distance;
                marchSteps = WOS_CLOUD_GEOMETRY_STEPS;
                needMarch = true;
            }
        }
    }
    else
    {
        float limit = lerp(surface.distance, 1.0e7, surface.isSky);
        if (WoSCloudRaySetup(origin, surface.worldDirection, limit, segment))
            needMarch = true;
    }

    [branch] if (needMarch)
    {
        scattered = WoSCloudMarch(origin, surface.worldDirection, segment, sunDirection,
                                  WoSCloudJitter(pixelPosition), marchSteps, transmittance);
    }
    return scattered;
}

float3 WoSVolumetricClouds(WoSSurface surface, float3 sunDirection, float2 pixelPosition, out float transmittance)
{
    transmittance = 1.0;
    float3 origin = float3(gWoSCamRight.w, gWoSCamUp.w, gWoSCamForward.w);
    float limit = lerp(surface.distance, 1.0e7, surface.isSky);
    WoSCloudRay segment;
    [branch] if (WoSCloudRaySetup(origin, surface.worldDirection, limit, segment))
        return WoSCloudMarch(origin, surface.worldDirection, segment, sunDirection,
                             WoSCloudJitter(pixelPosition), WOS_CLOUD_STEPS, transmittance);
    return 0.0;
}

#endif // WOS_CLOUDS_INCLUDED
