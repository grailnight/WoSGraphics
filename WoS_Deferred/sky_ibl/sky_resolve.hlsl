// Clean-slate Directional Sky IBL + Wet Clearcoat / Symbiote / Cloth Sheen ambient pass.
// Shares wet_surface.hlsl and pbr_legacy_bridge.hlsl with deferred_resolve.hlsl — zero duplicated math.
#include "package/pbr_legacy_bridge.hlsl"
#include "package/sky_ibl.hlsl"
#include "package/wet_surface.hlsl"

sampler2D NormalShadowSet : register(s1);
sampler2D DiffuseFog : register(s2);
sampler2D SpecularPower : register(s3);
sampler2D SceneDepth : register(s4);
sampler2D LightSets : register(s5);
sampler2D AmbientVisibility : register(s8);

float4 InverseVP[4] : register(c0);
float4 Screen : register(c4);
float4 Ambient : register(c28);

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

float4 SkyLightTexel(float index, float row)
{
    return tex2Dlod(LightSets, float4((index + 0.5) / 32.0, (row + 0.5) / Screen.z, 0, 0));
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 ns = tex2D(NormalShadowSet, uv);
    float id = floor(ns.w + 0.5);
    clip(id - 0.5);

    float4 rf = tex2D(DiffuseFog, uv);
    float4 sp = tex2D(SpecularPower, uv);
    float4 p = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, tex2D(SceneDepth, uv).r, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    clip(abs(world.w) - 1e-8);
    float3 pos = world.xyz / world.w;
    float viewDist = length(pos);
    float3 view = -pos / max(viewDist, 1e-6);
    float3 n = DecodeNormal(ns.xy);

    float4 av = tex2D(AmbientVisibility, uv);
    float aoStrength = saturate(Ambient.x);
    float ao = 1.0 - (1.0 - av.r) * aoStrength;
    float skyExposure = aoStrength > 0.001 ? av.r : 1.0;

    float4 meta = SkyLightTexel(31.0, id);
    float materialClass = meta.y;
    float effectiveClass = abs(materialClass - 12.0) < 0.5 ? 0.0 : materialClass;

    float isBody = abs(meta.x - 2.0) < 0.25 ? 1.0 : 0.0;
    float rawSpA = sp.a;
    float isHeroCloth = (isBody > 0.5 && rawSpA < -25.0) ? 1.0 : 0.0;
    float isHeroSym   = (isBody > 0.5 && rawSpA < -0.5 && rawSpA >= -25.0) ? 1.0 : 0.0;
    if (isHeroCloth > 0.5) sp.a = max(-rawSpA - 50.0, 0.0);
    else if (isHeroSym > 0.5) sp.a = max(-rawSpA - 1.0, 0.0);

    // Identical overhang-sheltered porosity-aware wetness & ripples as deferred_resolve.
    // Keep puddle specular restrained here so SkyIBL never floods puddles with bright blue sky;
    // real full-city SSR adds crisp reflections of Manhattan buildings, trees, and sky after scene draw.
    float3 absPos = pos + RainOrigin.xyz;
    float3 rain = RainMaskEx(absPos, n, meta.x, effectiveClass, skyExposure);
    [branch] if (rain.x > 0.0)
    {
        float porosity = isHeroCloth > 0.5 ? 0.72 : WoSRainPorosity(effectiveClass, meta.x);
        rf.rgb *= lerp(1.0, 1.0 - 0.42 * porosity, rain.x) * lerp(1.0, 0.45, rain.y);
        if (isHeroCloth < 0.5)
        {
            sp.rgb = lerp(sp.rgb, max(sp.rgb, lerp(0.10, 0.16, porosity)), rain.x * (1.0 - 0.65 * rain.y));
            sp.a = lerp(sp.a, max(sp.a, 48.0), rain.x);
        }
        n = RainNormalEx(absPos, n, rain.y, rain.z, viewDist);
    }

    float isSym = isHeroCloth > 0.5 ? 0.0
                : (isHeroSym > 0.5 ? 1.0
                : (isBody > 0.5 ? 0.0 : (abs(effectiveClass - WoSSymbioteClass) < 0.5 ? 1.0 : 0.0)));
    if (isHeroCloth > 0.5 || isHeroSym > 0.5)
        effectiveClass = 0.0;

    WoSPbrSetClass(effectiveClass, rain.x);
    WoSSpecularAASetup(n, pos);

    // Read sun direction & color from LightSets so Sky IBL reflects real sun-azimuth golden/cool lighting.
    float4 sunDirTex = SkyLightTexel(0.0, id);
    float4 sunColTex = SkyLightTexel(1.0, id);
    float sunLen2 = dot(sunDirTex.xyz, sunDirTex.xyz);
    bool hasSun = sunColTex.w < 0.5 && sunLen2 > 1e-12;
    float3 sunDir = hasSun ? (sunDirTex.xyz * rsqrt(sunLen2)) : float3(0.0, 1.0, 0.0);
    float3 sunCol = hasSun ? min(max(sunColTex.rgb, 0.0), 3.5) : 0.0;

    float3 bentN = aoStrength > 0.001 ? normalize(lerp(n, DecodeNormal(av.gb), aoStrength)) : n;
    float surfRoughness;
    // heroMode: 1 = classic matte woven fabric, 2 = living obsidian-violet symbiote, 0 = world/other.
    float heroMode = isHeroCloth > 0.5 ? 1.0 : (isHeroSym > 0.5 ? 2.0 : 0.0);
    float3 sky = WoSSkyLightingDirectionalEx(n, bentN, view, rf.rgb, sp.rgb, sp.a, ao,
                                             sunDir, sunCol, hasSun,
                                             (isSym > 0.5 && isHeroSym < 0.5) ? 0.55 : 0.0,
                                             heroMode, rain.x, surfRoughness);

    float nv = saturate(dot(n, view));
    float heroWhiteEmblem = isHeroSym > 0.5
        ? smoothstep(0.10, 0.28, dot(saturate(rf.rgb), float3(0.2126, 0.7152, 0.0722)))
        : 0.0;

    // Restrained ambient clearcoat reflection (clamped against high SkyIBL.z so wet roads & symbiote
    // stay dark and rich instead of glowing solid blue; full-city SSR provides true reflections).
    float coat = isHeroCloth > 0.5 ? 0.0
               : (isHeroSym > 0.5 ? lerp(0.72, 0.30, heroWhiteEmblem)
               : max(max(rain.y * 0.45, rain.z * 0.35), isSym * 0.85));
    [branch] if (SkyIBL.x > 0.5 && coat > 0.005)
    {
        float coatRough = isHeroSym > 0.5 ? 0.07 : (isSym > 0.5 ? 0.09 : lerp(0.18, 0.06, rain.y));
        float3 refl = reflect(-view, n);
        float f0Coat = isHeroSym > 0.5 ? 0.038 : (isSym > 0.5 ? 0.045 : 0.02);
        float fCoat = f0Coat + (1.0 - f0Coat) * WoS_Pow5(1.0 - nv);
        float specAO = WoS_SpecularAO(nv, ao, coatRough);
        float3 coatEnv = WoSDirectionalSkyEval(refl, coatRough, false, sunDir, sunCol, hasSun);
        if (isHeroSym > 0.5)
            coatEnv *= lerp(float3(0.75, 0.72, 0.92), WoS_ThinFilmIridescence(nv, 0.50), 0.45);
        else if (isSym > 0.5)
            coatEnv *= lerp(float3(1.0, 1.0, 1.0), WoS_ThinFilmIridescence(nv, 0.65), 0.55);
        float iblGain = isHeroSym > 0.5 ? min(max(SkyIBL.z, 0.0), 1.4) * 0.32
                      : (isSym > 0.5 ? min(max(SkyIBL.z, 0.0), 2.0) * 0.55
                                     : min(max(SkyIBL.z, 0.0), 1.0) * 0.24);
        sky *= 1.0 - saturate(coat * fCoat * 0.85);
        sky += coatEnv * (fCoat * coat * specAO * iblGain);
    }

    // Soft dye-tinted grazing micro-fiber cloth ambient fuzz on Spider-Man's red/blue suit.
    [branch] if (SkyIBL.x > 0.5 && isHeroCloth > 0.5)
    {
        float sheenW = (1.0 - 0.45 * saturate(rain.x)) * pow(1.0 - nv, 3.4);
        float3 sheenTint = HeroClothSheenColor(rf.rgb);
        float3 sheenEnv = WoSDirectionalSkyEval(bentN, 0.72, true, sunDir, sunCol, hasSun);
        sky += sheenEnv * sheenTint * (sheenW * saturate(ao) * max(SkyIBL.y, 0.0) * 0.26);
    }

    return float4(sky * saturate(rf.a), 0.0);
}
