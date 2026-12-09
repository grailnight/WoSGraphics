// World reconstruction, height fog, and IGN-jittered sun shafts for the native bloom composite.
//
// Constant contract preserved identically so winmm.dll hooks (ClassifyShader marker
// gWoSFogParams, c22..c35, s3) work without modification.

#ifndef WOS_WORLD_INCLUDED
#define WOS_WORLD_INCLUDED

float4 gWoSCamRight   : register(c22); // xyz = right,   w = camera x
float4 gWoSCamUp      : register(c23); // xyz = up,      w = camera y
float4 gWoSCamForward : register(c24); // xyz = forward, w = camera z
float4 gWoSProjection : register(c25); // projZ.z, projZ.w, tanHalfFovX, tanHalfFovY
float4 gWoSFogParams  : register(c26); // density, falloff, base height, start distance
float4 gWoSFogColor   : register(c27); // rgb = fog colour, w = maximum opacity
float4 gWoSInscatter  : register(c28); // rgb = inscatter colour, w = amount
float4 gWoSSun        : register(c29); // xyz = sun direction, w = inscatter focus
float4 gWoSShafts     : register(c30); // strength, length, threshold, sky haze
float4 gWoSStatus     : register(c31); // ready, debug view, camera valid, depth valid

sampler2D gWoSDepth   : register(s3);

#define WOS_SHAFT_STEPS 16

struct WoSSurface
{
    float3 worldPosition;
    float3 worldDirection; // camera -> pixel, normalised
    float  distance;       // world units from the camera
    float  viewDepth;      // linear view-space Z
    float  isSky;
};

float4 gWoSInvViewProj[4] : register(c32);

float3 WoSUnproject(float2 uv, float depth)
{
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = float4(dot(gWoSInvViewProj[0], clip), dot(gWoSInvViewProj[1], clip),
                          dot(gWoSInvViewProj[2], clip), dot(gWoSInvViewProj[3], clip));
    float w = abs(world.w) < 1e-8 ? (world.w < 0.0 ? -1e-8 : 1e-8) : world.w;
    return world.xyz / w;
}

WoSSurface WoSReadSurface(float2 uv)
{
    WoSSurface surface;
    float rawDepth = tex2D(gWoSDepth, uv).r;
    float3 cameraPosition = float3(gWoSCamRight.w, gWoSCamUp.w, gWoSCamForward.w);
    surface.worldPosition = WoSUnproject(uv, min(rawDepth, 0.9999999));
    surface.worldDirection = normalize(WoSUnproject(uv, 0.5) - cameraPosition);
    surface.distance = length(surface.worldPosition - cameraPosition);
    surface.viewDepth = dot(surface.worldPosition - cameraPosition, gWoSCamForward.xyz);
    surface.isSky = step(0.9999999, rawDepth);
    return surface;
}

// Analytical exponential height-fog integral along the view ray.
float WoSHeightFog(WoSSurface surface, float cameraHeight)
{
    float density = gWoSFogParams.x;
    float falloff = gWoSFogParams.y;
    float baseHeight = gWoSFogParams.z;
    float startDistance = gWoSFogParams.w;

    float travel = max(surface.distance - startDistance, 0.0);
    if (travel <= 0.0 || density <= 0.0)
        return 0.0;

    float fraction = travel / max(surface.distance, 0.0001);
    float deltaHeight = (surface.worldPosition.y - cameraHeight) * fraction;

    float startHeight = lerp(cameraHeight, surface.worldPosition.y,
                             saturate(startDistance / max(surface.distance, 0.0001)));
    float baseDensity = density * exp(-falloff * (startHeight - baseHeight));

    float verticalRate = falloff * deltaHeight;
    float ratio = abs(verticalRate) < 0.0001
                ? 1.0
                : (1.0 - exp(-verticalRate)) / verticalRate;

    float opticalDepth = baseDensity * travel * ratio;
    return saturate(1.0 - exp(-opticalDepth));
}

float WoSWorldIGN(float2 pixelPos)
{
    return frac(52.9829189 * frac(dot(floor(pixelPos), float2(0.06711056, 0.00583715))));
}

// 16-tap IGN-jittered radial sun shafts with smooth edge decay & Mie-weighted falloff.
float3 WoSSunShaftsJittered(sampler2D bloomSampler, float2 uv, float2 pixelPos)
{
    float strength = gWoSShafts.x;
    if (strength <= 0.001)
        return 0.0;

    float3 sunDirection = normalize(gWoSSun.xyz);
    float forwardAmount = dot(sunDirection, gWoSCamForward.xyz);
    if (forwardAmount <= 0.02)
        return 0.0;

    float2 sunScreen = float2(dot(sunDirection, gWoSCamRight.xyz) / (forwardAmount * gWoSProjection.z),
                              dot(sunDirection, gWoSCamUp.xyz) / (forwardAmount * gWoSProjection.w));
    float2 sunUV = float2(sunScreen.x * 0.5 + 0.5, 0.5 - sunScreen.y * 0.5);

    float2 offCentre = abs(sunUV - 0.5);
    float onScreen = 1.0 - smoothstep(0.48, 1.12, max(offCentre.x, offCentre.y));
    if (onScreen <= 0.001)
        return 0.0;

    // Limit max ray length slightly so shafts stay sharp around skyscraper silhouettes.
    float2 toSun = uv - sunUV;
    float radialDist = length(toSun);
    float2 delta = toSun * (gWoSShafts.y / WOS_SHAFT_STEPS);
    float threshold = gWoSShafts.z;

    float jitter = WoSWorldIGN(pixelPos);
    float2 samplePos = uv - delta * jitter;

    float3 accumulated = 0.0;
    float weight = 1.0;
    float weightSum = 0.0;

    [unroll]
    for (int step = 0; step < WOS_SHAFT_STEPS; ++step)
    {
        float2 clampedUV = saturate(samplePos);
        float3 s = tex2Dlod(bloomSampler, float4(clampedUV, 0.0, 0.0)).rgb;
        float3 bright = max(s - threshold, 0.0);
        // Soft highlight compression prevents single bright lamp pixels from streaking.
        bright = bright / (1.0 + bright * 0.45);
        accumulated += bright * weight;
        weightSum += weight;
        weight *= 0.935;
        samplePos -= delta;
    }

    accumulated /= max(weightSum, 0.0001);
    float radialFade = exp(-radialDist * 1.15);
    float sunHeightFade = smoothstep(-0.04, 0.06, sunDirection.y);
    return accumulated * gWoSInscatter.rgb * (strength * onScreen * sunHeightFade * lerp(0.55, 1.25, radialFade));
}

float3 WoSSunShafts(sampler2D bloomSampler, float2 uv)
{
    return WoSSunShaftsJittered(bloomSampler, uv, uv * float2(1920.0, 1080.0));
}

#endif // WOS_WORLD_INCLUDED
