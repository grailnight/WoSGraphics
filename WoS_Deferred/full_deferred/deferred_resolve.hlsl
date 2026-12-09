// Clean-slate physically-based deferred lighting resolve for Spider-Man: Web of Shadows.
//
// Features:
//   - Frostbite Burley rough diffuse + height-correlated GGX + Fdez-Aguera multi-scattering
//   - Energy-conserving dual-lobe clearcoat (wet surfaces, puddles, living symbiote)
//   - Overhang-masked porosity-aware rain, 2x2 overlapping Voronoi ripples, vertical facade streaks
//   - Symbiote thin-film iridescence & subtle organic normal undulation
//   - Insomniac-style Charlie micro-fiber cloth sheen on red/blue hero suit
//   - Foliage wrap-diffuse subsurface scattering (class 10)
//   - Jimenez multi-bounce colored ambient occlusion on the native residual
//   - Rotated IGN cubemap PCSS for local street lamps
//
// Register-budgeted carefully to fit cleanly inside D3D9 SM3.0's 32 temporary registers.
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_resolve.cso deferred_resolve.hlsl
#include "pbr_legacy_bridge.hlsl"
#include "deferred_brdf.hlsl"

sampler2D Residual : register(s0);
sampler2D NormalShadowSet : register(s1);
sampler2D DiffuseFog : register(s2);
sampler2D SpecularPower : register(s3);
sampler2D SceneDepth : register(s4);
sampler2D LightSets : register(s5);
sampler2D NativeScene : register(s6);
sampler2D SunVisibility : register(s7);
sampler2D AmbientVisibility : register(s8);

float4 InverseVP[4] : register(c0);
float4 Screen : register(c4);     // pixel size xy, light table height z, debug mode w
float4 Settings : register(c5);   // direct intensity, specular intensity, contact length, contact thickness
float4 Contact : register(c6);    // contact steps, contact strength, contact normal bias, lampSpecularCut
float4 ForwardVP[4] : register(c7);
float4 Ambient : register(c28);   // x AO strength, y reserved, z lampSmooth, w SunVisibility valid

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

float4 Light(float index, float row)
{
    return tex2Dlod(LightSets, float4((index + 0.5) / 32.0, (row + 0.5) / Screen.z, 0, 0));
}

#include "deferred_local_shadow.hlsl"
#include "wet_surface.hlsl"

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 ns = tex2D(NormalShadowSet, uv);
    float id = floor(ns.a + 0.5);
    clip(id - 0.5);
    clip(Screen.z - 0.5 - id);

    float4 rf = tex2D(DiffuseFog, uv);
    float4 sp = tex2D(SpecularPower, uv);
    float depth = tex2D(SceneDepth, uv).r;

    float4 p = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    clip(abs(world.w) - 1e-8);
    float3 position = world.xyz / world.w;
    float viewDist = length(position);
    float3 v = -position / max(viewDist, 1e-6);
    float3 n = DecodeNormal(ns.xy);

    float4 meta = Light(31, id);
    float materialClass = meta.y;
    if (abs(materialClass - 12.0) < 0.5) materialClass = WoSFacadeClass(rf.rgb, sp.rgb);

    // Exact per-pixel suit classification written by ps_0045.skinned_transition into sp.a:
    //   sp.a < -25.0          : classic red/blue Spider-Man woven fabric (including black webbing/folds)
    //   -25.0 <= sp.a < -0.5  : symbiote black suit (preserves original SpecularPower = -sp.a - 1.0)
    //   sp.a >= -0.5          : eye lenses (SpecPower=40) or other character/world shaders
    float isBody = abs(meta.x - 2.0) < 0.25 ? 1.0 : 0.0;
    float rawSpA = sp.a;
    float isHeroCloth = (isBody > 0.5 && rawSpA < -25.0) ? 1.0 : 0.0;
    float isHeroSym   = (isBody > 0.5 && rawSpA < -0.5 && rawSpA >= -25.0) ? 1.0 : 0.0;
    if (isHeroCloth > 0.5) sp.a = max(-rawSpA - 50.0, 0.0);
    else if (isHeroSym > 0.5) sp.a = max(-rawSpA - 1.0, 0.0);

    // Overhang-sheltered, porosity-aware rain wetness, puddles, ripples, and vertical streaks.
    float skyExposure = Ambient.x > 0.001 ? tex2D(AmbientVisibility, uv).r : 1.0;
    float3 absPos = position + RainOrigin.xyz;
    float3 rain = RainMaskEx(absPos, n, meta.x, materialClass, skyExposure);
    [branch] if (rain.x > 0.0)
    {
        float porosity = isHeroCloth > 0.5 ? 0.72 : WoSRainPorosity(materialClass, meta.x);
        rf.rgb *= lerp(1.0, 1.0 - 0.36 * porosity, rain.x) * lerp(1.0, 0.58, rain.y);
        if (isHeroCloth < 0.5)
        {
            sp.rgb = lerp(sp.rgb, max(sp.rgb, lerp(0.18, 0.34, porosity)), rain.x);
            sp.a = lerp(sp.a, max(sp.a, lerp(72.0, 140.0, rain.y)), rain.x);
        }
        n = RainNormalEx(absPos, n, rain.y, rain.z, viewDist);
    }

    float isSymbiote = isHeroCloth > 0.5 ? 0.0
                     : (isHeroSym > 0.5 ? 1.0
                     : (isBody > 0.5 ? 0.0 : (abs(materialClass - WoSSymbioteClass) < 0.5 ? 1.0 : 0.0)));
    if (isHeroCloth > 0.5 || isHeroSym > 0.5)
        materialClass = 0.0;

    WoSPbrSetClass(materialClass, rain.x);
    float isFoliage = abs(materialClass - WoSFoliageClass) < 0.5 ? 1.0 : 0.0;

    if (isSymbiote > 0.5 && isHeroSym < 0.5 && viewDist < 38.0)
    {
        float wave = sin(absPos.y * 6.5 - RainOrigin.w * 2.2 + absPos.x * 3.1) *
                     cos(absPos.z * 5.2 + RainOrigin.w * 1.7);
        n = normalize(n + float3(wave, 0.0, -wave) * (0.022 * (1.0 - smoothstep(12.0, 38.0, viewDist))));
    }

    WoSSpecularAASetup(n, position);

    float heroWhiteEmblem = isHeroSym > 0.5
        ? smoothstep(0.10, 0.28, dot(saturate(rf.rgb), float3(0.2126, 0.7152, 0.0722)))
        : 0.0;
    float coat = isHeroCloth > 0.5 ? 0.0
               : (isHeroSym > 0.5 ? lerp(0.76, 0.32, heroWhiteEmblem)
               : max(max(rain.y, rain.z * 0.55), isSymbiote * 0.88));
    float coatAlpha = isHeroSym > 0.5 ? 0.055 : (isSymbiote > 0.5 ? 0.068 : lerp(0.085, 0.042, rain.y));
    float clothSheen = isHeroCloth > 0.5 ? (1.0 - 0.45 * saturate(rain.x)) : 0.0;

    WoSPbrMaterial mat = WoSPbrPrepareMaterialEx(n, v, rf.rgb, sp.rgb, sp.a, Settings.y,
                                                  (isSymbiote > 0.5 && isHeroSym < 0.5) ? 0.55 : 0.0);
    if (isHeroCloth > 0.5)
    {
        // Matte woven fabric across BOTH red & blue parts (immune to 2008 glossy blue specmap & metalness).
        float specVar    = saturate(max(sp.r, max(sp.g, sp.b)) * 0.25);
        float clothRough = lerp(lerp(0.91, 0.87, specVar), 0.66, saturate(rain.x));
        float clothCov   = lerp(0.055, 0.14, saturate(rain.x)) * (0.88 + 0.24 * specVar);
        float clothF0    = lerp(0.004, 0.014, saturate(rain.x));
        float nvCloth    = mat.f90_nv.w;
        float essCloth   = saturate(1.0 - clothRough * (0.28 + 0.14 * clothRough) * (1.0 - 0.5 * nvCloth));
        mat.f0_roughness = float4(clothF0.xxx, clothRough);
        mat.f90_nv.xyz   = clothCov.xxx;
        mat.diff_invEss  = float4(saturate(rf.rgb) * WOS_BRDF_INV_PI, 1.0 / max(essCloth, 0.35) - 1.0);
    }
    else if (isHeroSym > 0.5)
    {
        // Living obsidian-violet symbiote (matches native ps_0010 hive goo: dark core, subtle violet sheen, crisp white emblem).
        float nvSym      = mat.f90_nv.w;
        float3 iridSym   = WoS_ThinFilmIridescence(nvSym, 0.45);
        float3 symBodyF0 = float3(0.042, 0.032, 0.078) * lerp(float3(1.0, 1.0, 1.0), iridSym, 0.45);
        float3 symF0     = lerp(symBodyF0, float3(0.04, 0.04, 0.04), heroWhiteEmblem);
        float symRough   = lerp(0.27, 0.36, heroWhiteEmblem);
        float symF90     = lerp(0.52, 0.45, heroWhiteEmblem);
        float3 symAlb    = lerp(saturate(rf.rgb) * 0.55 + float3(0.004, 0.003, 0.008), saturate(rf.rgb), heroWhiteEmblem);
        float symMetal   = lerp(0.15, 0.0, heroWhiteEmblem);
        float essSym     = saturate(1.0 - symRough * (0.28 + 0.14 * symRough) * (1.0 - 0.5 * nvSym));
        mat.f0_roughness = float4(symF0, symRough);
        mat.f90_nv.xyz   = symF90.xxx;
        mat.diff_invEss  = float4((1.0 - symMetal) * symAlb * WOS_BRDF_INV_PI, 1.0 / max(essSym, 0.35) - 1.0);
    }

    // Sun pass (uses rf.rgb & ns.z & isFoliage & coatAlpha, then drops them before the 8-lamp loop).
    float4 dir = Light(0, id);
    float4 sun = Light(1, id);
    float lampCount = dir.w;
    float dl = dot(dir.xyz, dir.xyz);
    float2 sunVis = Ambient.w > 0.5 ? tex2D(SunVisibility, uv).rg : float2(saturate(ns.z), 1.0);
    float3 direct = 0.0;

    if (sun.w > 0.5)
    {
        direct = max(rf.rgb, 0.0) * sun.rgb * saturate(ns.z);
    }
    else if (dl > 1e-12)
    {
        float3 l = dir.xyz * rsqrt(dl);
        float3 sunRad = sun.rgb * (sunVis.y * sunVis.x);
        float baseAtten = 1.0;
        float3 coatSpec = 0.0;
        [branch] if (coat > 0.0)
            coatSpec = RainCoatConserving(n, v, l, sunRad, coat, coatAlpha, baseAtten);
        direct = WoSPbrEvaluateDirectEx(mat, n, v, l, sunRad, isFoliage) * baseAtten + coatSpec;
        [branch] if (clothSheen > 0.0)
            direct += HeroClothSheen(n, v, l, sunRad, rf.rgb, clothSheen) * baseAtten;
    }

    // Local Manhattan lamps: fold wet/symbiote clearcoat gloss directly into mat before the loop
    // so street lamps reflect crisply on wet asphalt & symbiote while staying well inside 32 temps.
    if (lampCount > 0.5)
    {
        if (coat > 0.01)
        {
            mat.f0_roughness.xyz = lerp(mat.f0_roughness.xyz, max(mat.f0_roughness.xyz, 0.04), coat * 0.65);
            mat.f0_roughness.w   = lerp(mat.f0_roughness.w, 0.14, coat * 0.78);
            mat.f90_nv.xyz       = lerp(mat.f90_nv.xyz, max(mat.f90_nv.xyz, 0.90), coat * 0.75);
        }
        if (Contact.w > 1e-4)
        {
            float lampSpecScale = saturate(1.0 - Contact.w * (1.0 - coat * 0.65));
            mat.f0_roughness.xyz *= lampSpecScale;
            mat.f90_nv.xyz *= lampSpecScale;
        }
        [loop] for (int i = 0; i < 14; ++i)
        {
            if (i >= lampCount) break;
            float4 lightPosition = Light(2 + i * 2, id);
            float3 delta0 = lightPosition.xyz - position;
            float atten = 1.0 - saturate(length(delta0) * max(lightPosition.w, 0.0));
            atten *= 1.0 + Ambient.z * (1.0 - atten) * (2.0 * atten - 1.0);
            if (dot(n, delta0) > 0.0 && atten > 0.001)
            {
                float visibility = LocalMapShadow(position, n, lightPosition, uv);
                float3 lv = -position * rsqrt(max(dot(position, position), 1e-12));
                float3 l = normalize(lightPosition.xyz - position);
                float4 lightColor = Light(3 + i * 2, id);
                // Directional downward IES streetlamp profile (l points surface -> bulb, so l.y > 0 means surface is BELOW the lamp!):
                //   lightColor.w > 0.75 = hooded cobra-head streetlamp (focused downward cone, blocked above hood)
                //   lightColor.w > 0.25 = double/park glass lantern (warm downward pool, gentle upper halo)
                //   lightColor.w == 0   = native game light (omnidirectional)
                float cone = lightColor.w > 0.75
                    ? lerp(0.04, 1.18, smoothstep(-0.08, 0.45, l.y))
                    : (lightColor.w > 0.25 ? lerp(0.24, 1.12, smoothstep(-0.35, 0.35, l.y)) : 1.0);
                float3 litRad = lightColor.rgb * (atten * visibility * cone);
                direct += WoSPbrEvaluateLamp(mat, n, lv, l, litRad);
            }
        }
    }

    // Fetch residual, alpha, fog, and AO after the loop to keep live register footprint minimal.
    float4 base = tex2D(Residual, uv);
    base.a = tex2D(NativeScene, uv).a;
    float4 rfEnd = tex2D(DiffuseFog, uv);
    direct *= max(Settings.x, 0.0) * saturate(rfEnd.a);

    if (Screen.w > 0.5)
    {
        float2 svDebug = Ambient.w > 0.5 ? tex2D(SunVisibility, uv).rg : float2(saturate(tex2D(NormalShadowSet, uv).z), 1.0);
        if (Screen.w > 6.5 && Screen.w < 7.5) return float4(svDebug.yyy, base.a);
        if (Screen.w > 5.5 && Screen.w < 6.5)
        {
            float3 tint = svDebug.y < -0.5 ? float3(0.15, 0.15, 0.15) :
                          (svDebug.y < 0.5 ? float3(0.9, 0.25, 0.25) :
                          (svDebug.y < 1.5 ? float3(0.25, 0.9, 0.25) :
                          (svDebug.y < 2.5 ? float3(0.25, 0.45, 0.95) : float3(0.9, 0.85, 0.25))));
            return float4(tint * lerp(0.35, 1.0, svDebug.x), base.a);
        }
        if (Screen.w > 3.5 && Screen.w < 5.5) return float4(svDebug.xxx, base.a);
        if (Screen.w > 2.5 && Screen.w < 3.5) return float4(n * 0.5 + 0.5, base.a);
        if (Screen.w > 1.5 && Screen.w < 2.5) return float4(0.1, 0.8, 0.35, base.a);
        if (Screen.w > 7.5)
        {
            float visDebug = 1.0 - (1.0 - tex2D(AmbientVisibility, uv).r) * saturate(Ambient.x);
            return float4(visDebug.xxx, base.a);
        }
        return float4(direct, base.a);
    }

    float aoVis = 1.0 - (1.0 - tex2D(AmbientVisibility, uv).r) * saturate(Ambient.x);
    float3 multiBounceVis = Ambient.x > 0.001 ? WoS_MultiBounceAO(aoVis, saturate(rfEnd.rgb)) : float3(1.0, 1.0, 1.0);
    return float4(base.rgb * multiBounceVis + direct, base.a);
}
