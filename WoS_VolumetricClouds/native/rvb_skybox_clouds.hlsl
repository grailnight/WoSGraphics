// Native world-space cloud replacement for GAME/0x943648A9.rvb_skybox.pcps.
// Register layout matches the original Spider-Man: Web of Shadows shader.

float4 gCameraAxes[3] : register(c0);
float4 gBounds[2] : register(c3);
float4 gFogColor : register(c5);
float4 gHorizonColor : register(c6);
float4 gZenithColor : register(c7);
sampler2D gSkySampler : register(s0);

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
    float value = noise2(p) * 0.57;
    value += noise2(p * 2.03 + float2(7.1, 3.7)) * 0.28;
    value += noise2(p * 4.11 + float2(13.5, 9.2)) * 0.15;
    return value;
}

float4 main(float2 screenUV : TEXCOORD0) : COLOR0
{
    float3 viewRay = normalize(float3(lerp(gBounds[0].xy, gBounds[1].xy, screenUV),
                                     gBounds[0].z));
    float3 worldDir = normalize(gCameraAxes[0].zxy * viewRay.x
                              - gCameraAxes[1].zxy * viewRay.y
                              + gCameraAxes[2].zxy * viewRay.z);

    float longitude = atan2(-worldDir.x, worldDir.y) * 0.159154943 + 0.5;
    float latitude = saturate(1.0 - abs(worldDir.z));
    float4 sourceSky = tex2D(gSkySampler, float2(longitude, latitude));

    float height = saturate(abs(worldDir.z));
    float3 gradient = lerp(gHorizonColor.rgb, gZenithColor.rgb, height);
    float textureWeight = saturate(sourceSky.a * 3.2);
    float3 baseSky = lerp(gradient, sourceSky.rgb * sourceSky.rgb, textureWeight);
    float horizonFog = smoothstep(0.0, 0.14, height);
    baseSky = lerp(gFogColor.rgb, baseSky, horizonFog);

    // In this shader's coordinate convention Z is vertical. Intersect the
    // world ray with a horizontal layer instead of wrapping noise around a dome.
    float elevation = max(abs(worldDir.z), 0.115);
    #ifdef CLOUD_LIVE_MENU
    float cloudScale = max(gCloudParams.z, 0.05);
    float cloudHeight = gCloudParams.x;
    float cloudDensity = saturate(gCloudParams.y);
    float cloudOpacity = saturate(gCloudParams.w);
    float cloudSoftness = max(gCloudShape.x, 0.02);
    float cloudDetail = saturate(gCloudShape.y);
    float cloudBrightness = gCloudShape.z;
    #else
    float cloudScale = CLOUD_SCALE;
    float cloudHeight = (CLOUD_HORIZON_START + CLOUD_HORIZON_END) * 0.5;
    float cloudDensity = 0.55;
    float cloudOpacity = CLOUD_OPACITY;
    float cloudSoftness = CLOUD_DENSITY_END - CLOUD_DENSITY_START;
    float cloudDetail = 0.10;
    float cloudBrightness = 1.0;
    #endif

    float2 cloudUV = worldDir.xy / elevation * cloudScale;
    float shape = fbm2(cloudUV);
    float detail = noise2(cloudUV * 3.6 + float2(11.7, 5.2));
    float detailMix = lerp(0.03, 0.22, cloudDetail);
    float threshold = lerp(0.69, 0.48, cloudDensity);
    float density = smoothstep(threshold, threshold + cloudSoftness,
                               shape * (1.0 - detailMix) + detail * detailMix);
    density *= smoothstep(cloudHeight - 0.065, cloudHeight + 0.055, height);

    float lightShape = fbm2(cloudUV + float2(-0.12, 0.07));
    float lighting = saturate(1.10 - lightShape);
    float3 cloudColor = lerp(float3(0.24, 0.29, 0.36),
                             float3(1.00, 0.82, 0.62), lighting);
    cloudColor *= cloudBrightness;
    float alpha = saturate(density * cloudOpacity);

    return float4(lerp(baseSky, cloudColor, alpha), sourceSky.a);
}
