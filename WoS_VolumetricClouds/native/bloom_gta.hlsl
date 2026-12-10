// Clean-slate HDR atmosphere, sun, volumetric cloud composite, height fog,
// sun shafts, and cinematic filmic tonemapper for GAME/0x072A8139.bloom.pcps.
//
// Runs natively in D3D9 (Play - WoS.exe) every frame with zero DXVK overhead.
// Preserves all engine & winmm.dll register bindings (c8..c37, s0..s5).

float4 gBloomParams        : register(c8);
float4 gToneParams         : register(c9);
float4 gToneCurveCoeffs    : register(c10);
float4 gColorAdjust        : register(c11);
float4 gTone0              : register(c12);
float4 gTone1              : register(c13);

sampler2D gSampler0        : register(s0);
sampler2D gSampler1        : register(s1);
sampler2D gSamplerAdapt    : register(s2);
sampler2D gWoSCloudBuffer  : register(s4);  // low-res volumetric clouds: rgb scattered, a transmittance
float4 gWoSCloudBufferInfo : register(c36); // w = 11 when s4 holds this frame's clouds
sampler2D gWoSLampSky      : register(s5);  // half-res volumetric lamp glow over sky
float4 gWoSLampSkyInfo     : register(c37); // w = 11 when s5 holds this frame's march

#include "wos_grade.hlsli"
#include "wos_world.hlsli"
#include "wos_clouds.hlsli"
#include "wos_tonemap.hlsli"

// Subtle procedural starfield for clear night skies (occluded automatically by moon & clouds).
float WoSNightStars(float3 dir)
{
    float3 cell = floor(dir * 260.0);
    float h = frac(sin(dot(cell, float3(127.1, 311.7, 74.7))) * 43758.5453);
    if (h < 0.9965)
        return 0.0;
    float3 f = frac(dir * 260.0) - 0.5;
    float d2 = dot(f, f);
    float star = exp(-d2 * 48.0) * saturate((h - 0.9965) / 0.0035);
    return star * smoothstep(0.08, 0.35, dir.y);
}

// Procedural lunar maria & highland surface shading (runs only inside the moon disc).
float WoSMoonHash(float2 p)
{
    float3 p3 = frac(float3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float WoSMoonNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = WoSMoonHash(i);
    float b = WoSMoonHash(i + float2(1.0, 0.0));
    float c = WoSMoonHash(i + float2(0.0, 1.0));
    float d = WoSMoonHash(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float WoSMoonSurface(float2 uv, float z)
{
    float2 lp = uv / (0.62 + 0.38 * z);
    float m = WoSMoonNoise(lp * 2.1 + float2(1.7, -0.8)) * 0.56
            + WoSMoonNoise(lp * 4.5 + float2(5.2,  2.1)) * 0.29
            + WoSMoonNoise(lp * 9.2 + float2(-3.1, 6.4)) * 0.15;
    float maria = smoothstep(0.38, 0.66, m);
    float detail = WoSMoonNoise(lp * 16.0 + float2(11.3, -4.7));
    float albedo = (1.0 - maria * 0.56) * (0.88 + 0.22 * detail);
    float ndotl = saturate(dot(float3(uv, z), float3(0.22, 0.12, 0.968)));
    float shade = pow(max(ndotl, 1e-4), 0.58) * (0.72 + 0.28 * pow(max(z, 1e-4), 0.42));
    return albedo * shade;
}

// Triangular IGN micro-dither eliminates 8-bit banding in skies and fog.
float3 WoSTriDither(float2 pixelPos)
{
    float n1 = frac(52.9829189 * frac(dot(floor(pixelPos), float2(0.06711056, 0.00583715))));
    float n2 = frac(52.9829189 * frac(dot(floor(pixelPos) + float2(17.0, 31.0), float2(0.06711056, 0.00583715))));
    return ((n1 - n2) * (0.75 / 255.0)).xxx;
}

float4 main(float2 uv : TEXCOORD0, float2 pixelPosition : VPOS) : COLOR0
{
    // --- Exposure & clean anti-firefly HDR bloom -----------------------------
    float adaptedLog = tex2D(gSamplerAdapt, uv).r;
    float3 source = max(tex2D(gSampler0, uv).rgb, -0.9999);
    float3 rawBloom = max(tex2D(gSampler1, uv).rgb, 0.0) * gBloomParams.y;
    // Soft knee on bloom keeps street lamps & neon signs sleek instead of milky blobs.
    float bloomLuma = WoSLuma(rawBloom);
    float3 bloom = rawBloom * (1.0 / (1.0 + bloomLuma * 0.85));

    bool toneActive = WoSToneActive();
    float3 exposed;
    [branch] if (toneActive)
    {
        exposed = max(source, 0.0) * WoSExposureGain(adaptedLog);
    }
    else
    {
        float adaptation = max(adaptedLog, 0.0001);
        float exposure = min(gToneParams.x / adaptation, gToneParams.z);
        exposed = pow(source + 1.0, exposure) - 1.0;
    }

    float3 hdr = gBloomParams.x * exposed + bloom;
    float ready = gWoSStatus.x;

    // --- Jittered HDR sun shafts ---------------------------------------------
    hdr += WoSSunShaftsJittered(gSampler1, uv, pixelPosition) * ready;

    // --- Physical Sky Atmosphere, Limb-Darkened Sun & Night Stars ------------
    WoSSurface surface = WoSReadSurface(uv);
    float3 sunDirection = gWoSSun.xyz * rsqrt(max(dot(gWoSSun.xyz, gWoSSun.xyz), 1e-8));
    float3 sunRadiance = float3(1.05, 0.92, 0.74);
    if (gCloudSunRadiance.w == 11.0)
        sunRadiance = max(gCloudSunRadiance.rgb, 0.0);

    float cosSun = dot(surface.worldDirection, sunDirection);
    float sunAngle = length(surface.worldDirection - sunDirection);
    float sunEdge = max(fwidth(sunAngle), 0.00014);

    [branch] if (surface.isSky > 0.5 && ready > 0.5)
    {
        // Gate daytime sun and nighttime moon by actual sky brightness, elevation, and smooth
        // day-cycle celestial mask (c15.w: 0 = legacy, 2 + solarMask - lunarMask = smooth cycle).
        bool dayCycleSmooth = (gWoSExposure.w >= 0.5);
        float skyLuma = WoSLuma(max(source, 0.0));
        float skyAmbLuma = (gCloudAmbient.w == 11.0) ? WoSLuma(max(gCloudAmbient.rgb, 0.0)) : skyLuma;
        float skyDay = smoothstep(0.055, 0.24, max(skyLuma * 0.75, skyAmbLuma));
        float solarMask = dayCycleSmooth ? saturate(gWoSExposure.w - 2.0) : 1.0;
        float lunarMask = dayCycleSmooth ? saturate(2.0 - gWoSExposure.w) : (1.0 - skyDay);
        float sunDay = smoothstep(-0.04, 0.08, sunDirection.y) * skyDay * solarMask;
        float elev = saturate(surface.worldDirection.y);
        // Multi-scale physical Mie circumsolar glow: radiant champagne-gold bloom around
        // the sun & along the horizon band (warmest near golden hour, clean crisp at noon).
        float goldenHour = smoothstep(0.58, 0.04, sunDirection.y);
        float mieNarrow = pow(saturate(cosSun), 24.0) * lerp(0.58, 0.95, goldenHour);
        float mieBroad  = pow(saturate(cosSun), 4.2)  * lerp(0.18, 0.46, goldenHour);
        float horizonBand = exp(-elev * 5.8);
        float3 mieTint = lerp(float3(1.02, 0.95, 0.85), float3(1.20, 0.82, 0.44), goldenHour * (0.48 + 0.52 * horizonBand));
        hdr += sunRadiance * mieTint * (mieNarrow + mieBroad * (0.50 + 0.50 * horizonBand)) * sunDay;

        // Limb-darkened physical solar disc + wide soft atmospheric corona.
        float sunRadius = 0.0135;
        float discMask = 1.0 - smoothstep(sunRadius - sunEdge, sunRadius + sunEdge, sunAngle);
        float rNorm = saturate(sunAngle / sunRadius);
        float limbDark = sqrt(max(1.0 - rNorm * rNorm * 0.78, 0.0));
        float sunCorona = exp2(-sunAngle * sunAngle / 0.0016) * 0.95
                        + exp2(-sunAngle * sunAngle / 0.026)  * 0.42;
        float sunVis = smoothstep(-0.015, 0.025, sunDirection.y) * skyDay * solarMask;
        hdr += sunRadiance * (discMask * (12.0 * limbDark + 3.0) + sunCorona * mieTint) * sunVis;

        // Textured full/gibbous Moon & cool atmospheric halo along the live lunar arc.
        float moonVis = smoothstep(-0.015, 0.03, sunDirection.y) * lunarMask;
        float moonDisc = 0.0;
        [branch] if (moonVis > 0.005)
        {
            float moonRadius = 0.026;
            float moonWarm = exp(-max(sunDirection.y, 0.0) * 6.5);
            float3 moonColor = lerp(float3(0.95, 0.96, 1.00), float3(1.06, 0.91, 0.72), moonWarm * 0.75);
            float3 haloColor = lerp(float3(0.60, 0.74, 0.98), float3(0.96, 0.78, 0.58), moonWarm * 0.65);
            float moonHalo = exp2(-sunAngle * sunAngle / 0.0018) * 0.28
                           + exp2(-sunAngle * sunAngle / 0.016)  * 0.055;
            hdr += haloColor * (moonHalo * moonVis);

            [branch] if (sunAngle < moonRadius + sunEdge * 2.0)
            {
                moonDisc = 1.0 - smoothstep(moonRadius - sunEdge, moonRadius + sunEdge, sunAngle);
                float3 moonRef = abs(sunDirection.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
                float3 moonRight = normalize(cross(moonRef, sunDirection));
                float3 moonUp = cross(sunDirection, moonRight);
                float3 delta = surface.worldDirection - sunDirection * cosSun;
                float2 mUV = float2(dot(delta, moonRight), dot(delta, moonUp)) / moonRadius;
                float mZ = sqrt(max(1.0 - dot(mUV, mUV), 0.0));
                float surf = WoSMoonSurface(mUV, mZ);
                hdr += moonColor * (moonDisc * (surf * 5.8) * moonVis);
            }
        }

        // Subtle crisp starfield on clear dark nights (occluded behind moon disc & clouds).
        float nightMask = (1.0 - skyDay) * smoothstep(0.12, 0.02, WoSLuma(hdr)) * (1.0 - moonDisc * moonVis);
        if (nightMask > 0.01)
            hdr += float3(0.78, 0.86, 1.0) * (WoSNightStars(surface.worldDirection) * 0.85 * nightMask);
    }

    // --- Volumetric Cumulus + Cirrus Clouds (composited in HDR) --------------
    float cloudTransmittance = 1.0;
    float useCloudBuf = (gWoSCloudBufferInfo.w == 11.0) ? 1.0 : 0.0;
    float3 cloudScatter = WoSCompositeCloudsUnified(gWoSCloudBuffer, useCloudBuf, surface, uv,
                                                    pixelPosition, sunDirection, cloudTransmittance);
    cloudScatter *= ready;
    hdr = hdr * lerp(1.0, cloudTransmittance, ready) + cloudScatter;

    // --- Volumetric street-lamp glow over sky --------------------------------
    [branch] if (gWoSLampSkyInfo.w == 11.0 && surface.isSky > 0.5)
    {
        float2 lampSize = gWoSLampSkyInfo.xy;
        float2 lampBase = uv * lampSize - 0.5;
        float2 lampFrac = frac(lampBase);
        float2 lampOrigin = (floor(lampBase) + 0.5) / lampSize;
        float3 glow = 0.0;
        float glowWeight = 0.0;
        [unroll] for (int t = 0; t < 4; ++t)
        {
            float2 corner = float2(t == 1 || t == 3 ? 1.0 : 0.0, t >= 2 ? 1.0 : 0.0);
            float4 tap = tex2Dlod(gWoSLampSky, float4(lampOrigin + corner / lampSize, 0, 0));
            float w = lerp(1.0 - lampFrac.x, lampFrac.x, corner.x) * lerp(1.0 - lampFrac.y, lampFrac.y, corner.y);
            w *= step(5e4, tap.a);
            glow += tap.rgb * w;
            glowWeight += w;
        }
        glow = glow / max(glowWeight, 1e-6) * gWoSLampSkyInfo.z;
        float3 glowExposed;
        [branch] if (toneActive)
        {
            glowExposed = glow * WoSExposureGain(adaptedLog);
        }
        else
        {
            float glowAdaptation = max(adaptedLog, 0.0001);
            float glowExposure = min(gToneParams.x / glowAdaptation, gToneParams.z);
            glowExposed = pow(max(source + glow + 1.0, 1e-4), glowExposure) - pow(max(source + 1.0, 1e-4), glowExposure);
        }
        hdr += gBloomParams.x * max(glowExposed, 0.0) * ready;
    }

    // --- Display Tone Mapping ------------------------------------------------
    float3 rooted;
    [branch] if (toneActive)
    {
        rooted = WoSDisplayTransform(hdr);
    }
    else
    {
        hdr = saturate(WoSRollOff(hdr, WOS_WHITE_POINT));
        float3 curved = ((gToneCurveCoeffs.x * hdr + gToneCurveCoeffs.y) * hdr
                        + gToneCurveCoeffs.z) * hdr + gToneCurveCoeffs.w;
        rooted = sqrt(max(curved, 0.0));
    }

    // --- Engine environmentRGB duotone & contrast ----------------------------
    float luminance = dot(rooted, kLumaWeights);
    float3 toneColor = lerp(gTone1.rgb, gTone0.rgb, luminance);
    float3 graded = lerp(rooted, toneColor, -gColorAdjust.z);
    float3 contrasted = lerp(graded, 0.5, -gColorAdjust.y);
    float3 color = contrasted * gColorAdjust.x;

    // --- World-space atmospheric height fog & seamless horizon perspective ---
    float cameraHeight = gWoSCamUp.w;
    float surfaceFog = WoSHeightFog(surface, cameraHeight);
    float skyHazeCurve = 1.0 - smoothstep(0.0, 0.32, max(surface.worldDirection.y, 0.0));
    float fogDay = smoothstep(0.06, 0.28, WoSLuma(max(gWoSFogColor.rgb, 0.0)));
    float skyFog = gWoSShafts.w * (skyHazeCurve * skyHazeCurve) * lerp(0.18, 1.0, fogDay);
    // Bridge far horizon geometry (ocean edge & distant skyline) smoothly into skyFog
    // so there is zero step-function seam where depth reaches 1.0.
    float farHorizonMix = smoothstep(320.0, 1050.0, surface.distance);
    float geoFog = max(surfaceFog, skyFog * farHorizonMix);
    float fog = lerp(geoFog, skyFog, surface.isSky) * gWoSFogColor.w * ready;

    float sunAlignment = saturate(cosSun);
    float inscatter = pow(sunAlignment, gWoSSun.w) * gWoSInscatter.w * fogDay * smoothstep(-0.04, 0.08, sunDirection.y);
    float3 fogColor = lerp(gWoSFogColor.rgb, gWoSInscatter.rgb, inscatter);
    color = lerp(color, fogColor, fog);

    // --- Clean cinematic film response, gentle lens vignette & anti-banding dither ---
    [branch] if (toneActive)
        color = lerp(color, WoSGrade(color), saturate(gWoSTone.z));
    else
        color = WoSGrade(color);

    // Subtle cinema lens natural light falloff (barely perceptible framing, never muddy).
    float2 vigUV = (uv - 0.5) * float2(1.15, 1.0);
    float vignette = 1.0 - saturate(dot(vigUV, vigUV)) * 0.14;
    color = saturate(color * vignette + WoSTriDither(pixelPosition));

    // --- Debug views ---------------------------------------------------------
    float debug = gWoSStatus.y;
    if (debug > 0.5)
    {
        if (debug < 1.5) return float4(fog.xxx, 1.0);
        if (debug < 2.5) return float4(frac(surface.worldPosition.y * 0.01).xxx, 1.0);
        return float4(frac(surface.viewDepth * 0.001).xxx, 1.0);
    }

    return float4(color, 1.0);
}
