// Persistent per-frame Glossy City, Skyscraper Glass, Vehicle & Rain SSR Mask Writer.
//
// Uses exact shader surface tags from deferred_runtime.h (meta.x, written in BOTH dry & rain):
//   meta.x == 1.0 : road / ground
//   meta.x == 2.0 : Spider-Man & characters (hard-excluded from SSR unless symbiote black suit!)
//   meta.x == 3.0 : env-mapped vehicles, chrome & metallic shaders
// Plus materialClass from texture_classes.bin:
//   class 5 = skyscraper glass windows, class 11 = painted_metal (cars), class 1 = metal, class 13 = symbiote
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_ssr_mask.cso deferred_ssr_mask.hlsl

sampler2D NormalShadowSet   : register(s1);
sampler2D DiffuseFog        : register(s2);
sampler2D SpecularPower     : register(s3);
sampler2D SceneDepth        : register(s4);
sampler2D LightSets         : register(s5);
sampler2D AmbientVisibility : register(s8);

float4 InverseVP[4] : register(c0);
float4 Screen       : register(c4);
float4 Ambient      : register(c28);

#include "pbr_legacy_bridge.hlsl"
#include "wet_surface.hlsl"

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

float2 EncodeNormal(float3 n)
{
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return n.xy * 0.5 + 0.5;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 ns = tex2D(NormalShadowSet, uv);
    float id = floor(ns.a + 0.5);
    clip(id - 0.5);
    clip(Screen.z - 0.5 - id);

    float4 meta = tex2Dlod(LightSets, float4(31.5 / 32.0, (id + 0.5) / Screen.z, 0, 0));
    float4 rf = tex2D(DiffuseFog, uv);
    float4 sp = tex2D(SpecularPower, uv);

    float materialClass = meta.y;
    if (abs(materialClass - 12.0) < 0.5) materialClass = WoSFacadeClass(rf.rgb, sp.rgb);

    float isRoad          = abs(meta.x - 1.0) < 0.25 ? 1.0 : 0.0;
    float isBody          = abs(meta.x - 2.0) < 0.25 ? 1.0 : 0.0;
    float isVehicleShader = abs(meta.x - 3.0) < 0.25 ? 1.0 : 0.0;

    float isGlass = abs(materialClass - 5.0) < 0.5 ? 1.0 : 0.0;
    float isMetal = abs(materialClass - 1.0) < 0.5 ? 1.0 : 0.0;
    float isCar   = abs(materialClass - 11.0) < 0.5 ? 1.0 : 0.0;
    float isTile  = abs(materialClass - 9.0) < 0.5 ? 1.0 : 0.0;

    // Exact per-pixel tag from ps_0045.skinned_transition:
    //   sp.a < -25.0         : classic red/blue Spider-Man woven fabric (NEVER SSR!)
    //   -25.0 <= sp.a < -0.5 : symbiote black suit (glossy SSR!)
    float isHeroCloth = (isBody > 0.5 && sp.a < -25.0) ? 1.0 : 0.0;
    float isHeroSym   = (isBody > 0.5 && sp.a < -0.5 && sp.a >= -25.0) ? 1.0 : 0.0;
    float isSym = isHeroCloth > 0.5 ? 0.0
                : (isHeroSym > 0.5 ? 1.0
                : (isBody > 0.5 ? 0.0 : (abs(materialClass - WoSSymbioteClass) < 0.5 ? 1.0 : 0.0)));

    // Hard guard: classic Spider-Man fabric & human characters NEVER receive mirror SSR!
    clip((isBody > 0.5 && isSym < 0.5) ? -1.0 : 1.0);
    if (isHeroSym > 0.5) sp.a = max(-sp.a - 1.0, 0.0);

    bool rainActive = RainSurface.x > 0.5 && RainSurface.y > 0.0;
    bool potentiallyGlossy = rainActive || isGlass > 0.5 || isVehicleShader > 0.5
                          || isCar > 0.5 || isMetal > 0.5 || isTile > 0.5 || isSym > 0.5;
    clip(potentiallyGlossy ? 1.0 : -1.0);

    float depth = tex2D(SceneDepth, uv).r;
    float4 p = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    clip(abs(world.w) - 1e-8);
    float3 position = world.xyz / world.w;
    float viewDist = length(position);
    float3 n = DecodeNormal(ns.xy);

    float skyExposure = Ambient.x > 0.001 ? tex2D(AmbientVisibility, uv).r : 1.0;
    float3 absPos = position + RainOrigin.xyz;
    float3 rain = RainMaskEx(absPos, n, meta.x, materialClass, skyExposure);
    if (rain.x > 0.0)
        n = RainNormalEx(absPos, n, rain.y, rain.z, viewDist);

    WoSPbrSetClass(materialClass, rain.x);
    float surfRough = WoSPbrRoughness(sp.a);
    float fog = saturate(rf.a);
    float specPeak = max(sp.r, max(sp.g, sp.b));

    float tag = 0.0;
    float flatSurface = saturate(isRoad + smoothstep(0.84, 0.95, n.y) * 0.65);
    if (rain.y > 0.015)
    {
        tag = 0.50 + 0.50 * saturate(rain.y * fog);
    }
    else if (rain.x * flatSurface > 0.08)
    {
        tag = 0.48 * saturate(rain.x * flatSurface * 0.65 * fog);
    }
    else if (isGlass > 0.5)
    {
        tag = -(0.76 + 0.24 * saturate(fog));
    }
    else if (isVehicleShader > 0.5 || isCar > 0.5)
    {
        // Cars & env-mapped vehicles: exclude matte rubber tires (class 8) & dull black trim,
        // give painted roofs, hoods, doors & windshields crisp clearcoat SSR!
        float isRubber = abs(materialClass - 8.0) < 0.5 ? 1.0 : 0.0;
        float carGloss = (1.0 - isRubber) * saturate(0.50 + specPeak * 2.5 + (1.0 - surfRough) * 0.40);
        tag = -saturate(0.74 * carGloss * fog);
    }
    else if (isSym > 0.5)
    {
        float heroWhiteEmblem = isHeroSym > 0.5
            ? smoothstep(0.10, 0.28, dot(saturate(rf.rgb), float3(0.2126, 0.7152, 0.0722)))
            : 0.0;
        tag = isHeroSym > 0.5
            ? -saturate(0.26 * fog * (1.0 - 0.65 * heroWhiteEmblem))
            : -saturate(0.68 * fog);
    }
    else if (isMetal > 0.5 && surfRough < 0.40)
    {
        tag = -saturate(((0.40 - surfRough) / 0.25) * 0.64 * fog);
    }
    else if (isTile > 0.5 && surfRough < 0.32)
    {
        tag = -saturate(((0.32 - surfRough) / 0.18) * 0.35 * fog);
    }
    else if (rain.z > 0.12)
    {
        tag = 0.30 * saturate(rain.z * fog);
    }

    clip(abs(tag) - 0.01);
    return float4(EncodeNormal(n), tag, viewDist);
}
