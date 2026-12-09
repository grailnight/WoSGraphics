// Depth-aware upsample of the half-resolution shafts + horizon-continuous atmospheric fog.
//
// Sky pixels (depth >= 0.999999 or world.w ~ 0) leave shafts to bloom_gta.hlsl (after clouds),
// while STILL applying the matching horizon atmospheric fog band so distant water and city
// silhouettes melt seamlessly into the sky without a 1-pixel polygonal seam.

sampler2D Volumetric : register(s0);
sampler2D SceneDepth : register(s4);
float4 InverseVP[4]  : register(c0);
float4 Sun           : register(c28); // xyz unit sun dir, w steps (>0 when directional light active)
float4 Scatter       : register(c29); // rgb night-attenuated sun radiance, w shaft density
float4 Composite     : register(c31); // half-res width, height, strength, distance rejection
float4 Fog           : register(c32); // extinction, start distance, maximum distance, frame
#include "deferred_height_fog.hlsl"
float4 FogAmbient    : register(c33); // linear HDR ambient radiance (sky & night harmonized)

float3 DirectionalFogRadiance(float3 rayDir)
{
    float3 fogRad = FogAmbient.rgb;
    float sunLen2 = dot(Sun.xyz, Sun.xyz);
    if (sunLen2 > 1e-6)
    {
        float3 sunDir = Sun.xyz * rsqrt(sunLen2);
        float cosSun = saturate(dot(rayDir, sunDir));
        float golden = 1.0 - smoothstep(0.06, 0.58, saturate(sunDir.y));
        float sunVis = smoothstep(-0.04, 0.08, sunDir.y);
        float mie = pow(cosSun, 4.5) * 0.42 + pow(cosSun, 16.0) * 0.68;
        float3 warmTint = lerp(float3(1.02, 0.95, 0.86), float3(1.22, 0.84, 0.46), golden * 0.78);
        fogRad += max(Scatter.rgb, 0.0) * warmTint * (mie * sunVis * lerp(0.26, 0.58, golden));
    }
    return fogRad;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float depth = tex2D(SceneDepth, uv).r;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 p = float4(ndc, depth, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));

    bool isSky = (depth >= 0.999999) || (abs(world.w) < 1e-8);
    if (isSky)
    {
        // Reconstruct finite view ray from z = 0.5 for exact horizon elevation.
        float4 pMid = float4(ndc, 0.5, 1.0);
        float4 wMid = float4(dot(InverseVP[0], pMid), dot(InverseVP[1], pMid),
                             dot(InverseVP[2], pMid), dot(InverseVP[3], pMid));
        float3 rayDir = normalize(wMid.xyz / (abs(wMid.w) < 1e-8 ? 1e-8 : wMid.w));
        float elev = max(rayDir.y, 0.0);
        // Matches far geometry (distance >= Fog.z) at elev == 0, then fades cleanly
        // upward so the upper sky and clouds stay completely crisp.
        float skyPath = FogOpticalPath(Fog.z, elev) * exp(-elev * 11.0);
        float skyTrans = exp(-max(Fog.x, 0.0) * skyPath);
        return float4(DirectionalFogRadiance(rayDir) * (1.0 - skyTrans), skyTrans);
    }

    float3 pos = world.xyz / world.w;
    float centre = length(pos);
    float3 rayDir = pos / max(centre, 1e-6);

    float2 size = Composite.xy;
    float2 base = uv * size - 0.5;
    float2 f = frac(base);
    float2 origin = (floor(base) + 0.5) / size;
    float2 texel = 1.0 / size;
    float3 colour = 0.0;
    float weight = 0.0;
    float2 corners[4] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 1) };
    [unroll] for (int i = 0; i < 4; ++i)
    {
        float2 offset = corners[i];
        float4 tap = tex2Dlod(Volumetric, float4(origin + offset * texel, 0, 0));
        float bilinear = lerp(1.0 - f.x, f.x, offset.x) * lerp(1.0 - f.y, f.y, offset.y);
        float w = bilinear / (1.0 + abs(tap.a - centre) * Composite.w);
        colour += tap.rgb * w;
        weight += w;
    }

    float3 shafts = colour / max(weight, 1e-6) * Composite.z;
    float path = FogOpticalPath(centre, rayDir.y);
    float transmission = exp(-max(Fog.x, 0.0) * path);

    return float4(shafts + DirectionalFogRadiance(rayDir) * (1.0 - transmission), transmission);
}
