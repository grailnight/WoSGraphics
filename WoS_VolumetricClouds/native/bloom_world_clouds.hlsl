// Native exWoS cloud compositor for GAME/0x072A8139.bloom.pcps.
// This pass is forced on by exWoS BloomPipeline and therefore runs in gameplay.

float4 gCameraAxes[3]      : register(c0);
float4 gProjMatrixZ        : register(c6);
float4 gBloomParams        : register(c8);
float4 gToneParams         : register(c9);
float4 gToneCurveCoeffs    : register(c10);
float4 gColorAdjust        : register(c11);
float4 gTone0              : register(c12);
float4 gTone1              : register(c13);

sampler2D gSampler0        : register(s0);
sampler2D gSampler1        : register(s1);
sampler2D gSamplerAdapt    : register(s2);
sampler2D gDepthSampler    : register(s3);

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
    float n = noise2(p) * 0.53;
    n += noise2(p * 2.03 + float2(7.1, 3.7)) * 0.29;
    n += noise2(p * 4.11 + float2(13.5, 9.2)) * 0.18;
    return n;
}

float3 originalBloom(float2 uv)
{
    float adaptation = max(tex2D(gSamplerAdapt, uv).r, 0.0001);
    float exposure = min(gToneParams.x / adaptation, gToneParams.z);
    float3 source = max(tex2D(gSampler0, uv).rgb, -0.9999);
    float3 exposed = pow(source + 1.0, exposure) - 1.0;
    float3 bloom = tex2D(gSampler1, uv).rgb * gBloomParams.y;
    float3 hdr = saturate(gBloomParams.x * exposed + bloom);
    float3 curved = ((gToneCurveCoeffs.x * hdr + gToneCurveCoeffs.y) * hdr
                    + gToneCurveCoeffs.z) * hdr + gToneCurveCoeffs.w;
    float3 rooted = sqrt(max(curved, 0.0));
    float luminance = dot(rooted, float3(0.30, 0.59, 0.11));
    float3 toneColor = lerp(gTone1.rgb, gTone0.rgb, luminance);
    float3 saturated = lerp(rooted, toneColor, -gColorAdjust.z);
    float3 contrasted = lerp(saturated, 0.5, -gColorAdjust.y);
    return contrasted * gColorAdjust.x;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 baseColor = originalBloom(uv);
    float rawDepth = tex2D(gDepthSampler, uv).r;

    float2 screen = uv * 2.0 - 1.0;
    float axesEnergy = dot(gCameraAxes[0].xyz, gCameraAxes[0].xyz)
                     + dot(gCameraAxes[1].xyz, gCameraAxes[1].xyz)
                     + dot(gCameraAxes[2].xyz, gCameraAxes[2].xyz);
    float3 cameraRay = normalize(float3(screen.x, -screen.y, 1.0));
    float3 boundRay = normalize(gCameraAxes[0].xyz * screen.x
                              - gCameraAxes[1].xyz * screen.y
                              + gCameraAxes[2].xyz);
    float3 worldDir = axesEnergy > 0.25 ? boundRay : cameraRay;

    float elevation = max(worldDir.y, 0.11);
    float2 cloudUV = worldDir.xz / elevation * 0.68;
    float broad = fbm2(cloudUV);
    float detail = noise2(cloudUV * 3.4 + float2(4.2, 9.6));
    float density = smoothstep(0.53, 0.66, broad * 0.88 + detail * 0.12);
    float horizonMask = smoothstep(0.025, 0.15, worldDir.y);

    // When the engine binds its depth texture, restrict coverage to the sky and
    // very distant geometry. Some builds do not expose it in the bloom stage;
    // then use a restrained upper-scene fallback so clouds remain visible.
    float depthPresent = step(0.0001, rawDepth);
    float depthMask = smoothstep(0.9915, 0.9996, rawDepth);
    float brightness = dot(baseColor, float3(0.30, 0.59, 0.11));
    float fallbackMask = lerp(0.30, 0.88, smoothstep(0.08, 0.50, brightness));
    float coverage = lerp(fallbackMask, depthMask, depthPresent);
    float cloudAlpha = density * horizonMask * coverage * 0.68;

    float lightNoise = fbm2(cloudUV + float2(-0.10, 0.07));
    float3 cloudColor = lerp(float3(0.30, 0.34, 0.41),
                             float3(0.93, 0.86, 0.76),
                             saturate(1.14 - lightNoise));
    return float4(lerp(baseColor, cloudColor, cloudAlpha), 1.0);
}
