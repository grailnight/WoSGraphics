// Clean-slate optical-airmass sky dome replacement for GAME/0x943648A9.rvb_skybox.pcps.
// Preserves all engine registers, WoSSkyProfileId, and live-menu CTAB markers
// (gCloudParams, gCloudShape) so winmm.dll hooks continue to work seamlessly.

float4 gCameraAxes[3] : register(c0);
float4 gBounds[2]     : register(c3);
float4 gFogColor      : register(c5);
float4 gHorizonColor  : register(c6);
float4 gZenithColor   : register(c7);
sampler2D gSkySampler : register(s0);

#include "../sky_profiles/sky_profile_colors.hlsli"

float WoSSkyProfileId()
{
    float3 markerA  = tex2Dlod(gSkySampler, float4(2.0/4096.0,  2.0/1024.0, 0, 0)).rgb;
    float3 markerB  = tex2Dlod(gSkySampler, float4(6.0/4096.0,  2.0/1024.0, 0, 0)).rgb;
    float3 lowBits  = tex2Dlod(gSkySampler, float4(10.0/4096.0, 2.0/1024.0, 0, 0)).rgb;
    float3 highBits = tex2Dlod(gSkySampler, float4(14.0/4096.0, 2.0/1024.0, 0, 0)).rgb;
    float error = dot(abs(markerA - float3(1, 0, 1)), 1.0)
                + dot(abs(markerB - float3(0, 1, 0)), 1.0)
                + abs(highBits.g - 1.0) + abs(highBits.b)
                + dot(abs(lowBits - step(0.5, lowBits)), 1.0)
                + abs(highBits.r - step(0.5, highBits.r));
    float id = dot(step(0.5, lowBits), float3(1, 2, 4)) + step(0.5, highBits.r) * 8.0;
    return (error < 0.02 && id < 9.5) ? id : -1.0;
}

#ifdef CLOUD_LIVE_MENU
float4 gCloudParams : register(c20); // height, density, scale, opacity
float4 gCloudShape  : register(c21); // softness, detail, brightness, reserved
#endif

#ifndef CLOUD_SCALE
#define CLOUD_SCALE 0.72
#endif
#ifndef CLOUD_DENSITY_START
#define CLOUD_DENSITY_START 0.565
#endif
#ifndef CLOUD_DENSITY_END
#define CLOUD_DENSITY_END 0.675
#endif
#ifndef CLOUD_HORIZON_START
#define CLOUD_HORIZON_START 0.045
#endif
#ifndef CLOUD_HORIZON_END
#define CLOUD_HORIZON_END 0.17
#endif
#ifndef CLOUD_OPACITY
#define CLOUD_OPACITY 0.94
#endif
#ifndef SKY_DITHER
#define SKY_DITHER 0.0028
#endif

float SkyIGN(float2 px)
{
    float n = frac(52.9829189 * frac(dot(floor(px), float2(0.06711056, 0.00583715))));
    return n - 0.5;
}

float hash21(float2 p)
{
    float3 p3 = frac(float3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float noise2(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float fbm2(float2 p)
{
    float v = noise2(p) * 0.56;
    v += noise2(p * 2.07 + float2(7.1, 3.7)) * 0.28;
    v += noise2(p * 4.21 + float2(13.5, 9.2)) * 0.16;
    return v;
}

// Hue-preserving atmospheric grading: deepens twilight/night luminance and
// cleans dusty-pink green-channel dips so golden-hour skies stay warm gold / deep slate.
float3 SkyAtmosphere(float3 color, float sat, float lumaPow, float scale)
{
    color = max(color, 0.0);
    float minRB = min(color.r, color.b);
    color.g = lerp(color.g, max(color.g, minRB * 0.94), 0.55);
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    if (luma <= 1e-5)
        return 0.0;
    float3 chroma = max(lerp(luma.xxx, color, sat), 0.0);
    float targetLuma = pow(luma, lumaPow) * scale;
    return chroma * (targetLuma / max(luma, 1e-5));
}

float4 main(float2 screenUV : TEXCOORD0, float2 pixelPos : VPOS) : COLOR0
{
    float3 viewRay = normalize(float3(lerp(gBounds[0].xy, gBounds[1].xy, screenUV),
                                     gBounds[0].z));
    float3 worldDir = normalize(gCameraAxes[0].zxy * viewRay.x
                              - gCameraAxes[1].zxy * viewRay.y
                              + gCameraAxes[2].zxy * viewRay.z);

    // Sampled for alpha contract only.
    float longitude = atan2(-worldDir.x, worldDir.y) * 0.159154943 + 0.5;
    float latitude = saturate(1.0 - abs(worldDir.z));
    float4 sourceSky = tex2D(gSkySampler, float2(longitude, latitude));

    // Optical airmass curve: steep realistic Rayleigh transition near the horizon,
    // deepening smoothly into rich cobalt/indigo zenith instead of a flat linear ramp.
    float height = saturate(abs(worldDir.z));
    float airmass = exp(-pow(height + 0.012, 0.62) * 3.15);
    float zenithMix = saturate(1.0 - airmass);

    // Clean hue-preserving depth across dawn, sunset, and night (no neon violet/pink cast).
    float3 horizon = SkyAtmosphere(gHorizonColor.rgb, 1.28, 1.15, 0.90);
    float3 zenith  = SkyAtmosphere(gZenithColor.rgb,  1.38, 1.55, 0.46);
    float3 midSky  = lerp(horizon, zenith, 0.54);
    float3 baseSky = lerp(horizon, midSky, smoothstep(0.0, 0.30, zenithMix));
    baseSky = lerp(baseSky, zenith, smoothstep(0.18, 0.90, zenithMix));

    // Soft atmospheric horizon mist band (narrower and cleaner than stock).
    float horizonFog = smoothstep(0.0, 0.075, height);
    baseSky = lerp(SkyAtmosphere(gFogColor.rgb, 1.12, 1.12, 0.86), baseSky, horizonFog);

    float profileId = WoSSkyProfileId();
    profileId = abs(profileId - 1.0) < 0.5 ? profileId : -1.0;
    #ifdef CLOUD_LIVE_MENU
    // gCloudShape.w >= 0.5 carries (1.0 + smoothNoonWeight) when day/night cycle is active,
    // replacing the abrupt Act1_noon texture-tag pop with a continuous 24h blend.
    float noonBlend = (gCloudShape.w >= 0.5) ? saturate(gCloudShape.w - 1.0) : (profileId >= 0.0 ? 1.0 : 0.0);
    #else
    float noonBlend = profileId >= 0.0 ? 1.0 : 0.0;
    #endif
    [branch] if (noonBlend > 0.001)
    {
        float3 profileHorizon, profileMiddle, profileZenith;
        WoSProfileColors(1.0, profileHorizon, profileMiddle, profileZenith);
        // Natural airy NYC daytime sky: soft atmospheric horizon haze, balanced cerulean
        // mid-sky behind skyscrapers, and a calm zenith without oversaturated royal blue.
        float3 noonHorizon = lerp(profileHorizon, float3(0.62, 0.74, 0.86), 0.58);
        float3 noonMiddle  = lerp(profileMiddle,  float3(0.24, 0.47, 0.76), 0.68);
        float3 noonZenith  = lerp(profileZenith,  float3(0.095, 0.24, 0.52), 0.65);
        float3 noonSky = lerp(noonHorizon, noonMiddle, smoothstep(0.02, 0.36, height));
        noonSky = lerp(noonSky, noonZenith, smoothstep(0.26, 0.92, height));
        noonSky = lerp(max(gFogColor.rgb, 0.0), noonSky, smoothstep(0.0, 0.06, height));
        baseSky = lerp(baseSky, noonSky, noonBlend);
    }

    float ditherScale = lerp(1.0, saturate(max(max(baseSky.r, baseSky.g), baseSky.b) * 4.0), noonBlend);
    baseSky += SkyIGN(pixelPos) * SKY_DITHER * ditherScale;

    // Optional 2D skybox clouds (active only when F3 Sky Cloud Opacity > 0).
    #ifdef CLOUD_LIVE_MENU
    float cloudScale      = max(gCloudParams.z, 0.05);
    float cloudHeight     = gCloudParams.x;
    float cloudDensity    = saturate(gCloudParams.y);
    float cloudOpacity    = saturate(gCloudParams.w);
    float cloudSoftness   = max(gCloudShape.x, 0.02);
    float cloudDetail     = saturate(gCloudShape.y);
    float cloudBrightness = gCloudShape.z;
    #else
    float cloudScale      = CLOUD_SCALE;
    float cloudHeight     = (CLOUD_HORIZON_START + CLOUD_HORIZON_END) * 0.5;
    float cloudDensity    = 0.55;
    float cloudOpacity    = CLOUD_OPACITY;
    float cloudSoftness   = CLOUD_DENSITY_END - CLOUD_DENSITY_START;
    float cloudDetail     = 0.10;
    float cloudBrightness = 1.0;
    #endif

    [branch] if (cloudOpacity > 0.002)
    {
        float elevation = max(abs(worldDir.z), 0.115);
        float2 cloudUV = worldDir.xy / elevation * cloudScale;
        float shape = fbm2(cloudUV);
        float detail = noise2(cloudUV * 3.8 + float2(11.7, 5.2));
        float detailMix = lerp(0.05, 0.25, cloudDetail);
        float threshold = lerp(0.69, 0.48, cloudDensity);
        float density = smoothstep(threshold, threshold + cloudSoftness,
                                   shape * (1.0 - detailMix) + detail * detailMix);
        density *= smoothstep(cloudHeight - 0.065, cloudHeight + 0.055, height);

        float lightShape = fbm2(cloudUV + float2(-0.12, 0.07));
        float lighting = saturate(1.10 - lightShape);
        float3 cloudColor = lerp(float3(0.24, 0.30, 0.40),
                                 float3(1.00, 0.88, 0.72), lighting) * cloudBrightness;
        baseSky = lerp(baseSky, cloudColor, saturate(density * cloudOpacity));
    }

    return float4(max(baseSky, 0.0), sourceSky.a);
}
