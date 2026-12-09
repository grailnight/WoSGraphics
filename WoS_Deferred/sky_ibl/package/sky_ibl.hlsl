// Clean-slate Directional Atmospheric Sky & Ground-Bounce IBL.
//
// Upgrades the 1D elevation LUT with:
//   - Sun-azimuth circumsolar Mie horizon glow (broadened physically by roughness)
//   - Warm Manhattan urban ground-bounce radiance for downward-facing normals/reflections
//   - Jimenez multi-bounce colored AO on diffuse IBL + Frostbite specular occlusion
//   - Multi-scattering energy compensation (Fdez-Aguera) + symbiote thin-film IBL
#ifndef WOS_SKY_IBL_HLSL
#define WOS_SKY_IBL_HLSL

sampler2D SkyWeightsH : register(s11);
sampler2D SkyWeightsM : register(s12);
sampler2D SkyWeightsZ : register(s13);
sampler2D SkyDFG : register(s14);
float4 SkyH : register(c45);
float4 SkyM : register(c46);
float4 SkyZ : register(c47);
// x validity/enabled, y diffuse strength, z specular strength, w tagged profile.
float4 SkyIBL : register(c48);

float3 WoSSkyLookup(float elevation, float roughness, bool diffuse)
{
    float x = (saturate(elevation * 0.5 + 0.5) * 127.0 + 0.5 + 128.0 * SkyIBL.w) / 256.0;
    float row = diffuse ? 32.0 : saturate((roughness - 0.02) / 0.98) * 31.0;
    float2 uv = float2(x, (row + 0.5) / 33.0);
    return max(0.0, tex2Dlod(SkyWeightsH, float4(uv, 0, 0)).rgb * SkyH.rgb
                  + tex2Dlod(SkyWeightsM, float4(uv, 0, 0)).rgb * SkyM.rgb
                  + tex2Dlod(SkyWeightsZ, float4(uv, 0, 0)).rgb * SkyZ.rgb);
}

// Adds physically-inspired circumsolar Mie atmospheric scattering along the sun azimuth
// plus subtle urban street/concrete bounce from the lower hemisphere.
float3 WoSDirectionalSkyEval(float3 dir, float roughness, bool diffuse, float3 sunDir, float3 sunColor, bool hasSun)
{
    float3 baseSky = WoSSkyLookup(dir.y, roughness, diffuse);

    // Urban Manhattan ground bounce for downward hemisphere directions (prevents black undersides).
    float groundFactor = smoothstep(0.10, -0.55, dir.y);
    float skyLuma = dot(SkyH.rgb * 0.55 + SkyZ.rgb * 0.45, float3(0.2126, 0.7152, 0.0722));
    float skyDay = smoothstep(0.04, 0.22, skyLuma);
    float3 urbanGround = (SkyH.rgb * 0.22 + SkyM.rgb * 0.08) * float3(0.95, 0.92, 0.88) * lerp(0.45, 1.0, skyDay);
    baseSky = lerp(baseSky, max(baseSky, urbanGround), groundFactor * (diffuse ? 0.50 : 0.30));

    if (hasSun)
    {
        float sunElev = saturate(sunDir.y);
        float cosTheta = saturate(dot(dir, sunDir));
        // Golden hour / sunset produces wide dramatic warm horizon glow; noon is crisper.
        // Gate by live sky brightness so night moonlight never floods walls/puddles with daytime sky glow.
        float sunsetWeight = 1.0 - smoothstep(0.06, 0.52, sunElev);
        float horizonBand = exp(-abs(dir.y - sunElev * 0.35) * lerp(2.6, 5.2, sunsetWeight));
        float sunVisibilityAboveHorizon = smoothstep(-0.04, 0.08, sunDir.y) * lerp(0.12, 1.0, skyDay);

        if (diffuse)
        {
            // Broad cosine-convolved atmospheric glow toward the sunlit side of the sky.
            float mieDiff = pow(cosTheta, 2.2) * (0.14 + 0.16 * sunsetWeight);
            baseSky += sunColor * (mieDiff * sunVisibilityAboveHorizon);
        }
        else
        {
            // Specular circumsolar Mie halo: sharp on smooth glass/puddles, wide on rough metal.
            float lobeExp = lerp(34.0, 2.5, roughness * roughness);
            float specHalo = pow(cosTheta, lobeExp) * lerp(0.55, 0.16, roughness);
            float horizonGlow = pow(cosTheta, 3.0) * horizonBand * (0.12 + 0.22 * sunsetWeight);
            baseSky += sunColor * ((specHalo + horizonGlow) * sunVisibilityAboveHorizon);
        }
    }
    return max(baseSky, 0.0);
}

float3 WoSSkyLightingDirectionalEx(float3 n, float3 bentN, float3 v, float3 rho, float3 coefficient,
                                   float power, float ao, float3 sunDir, float3 sunColor, bool hasSun,
                                   float symbioteIrid, float heroCloth, float clothWet, out float outRoughness)
{
    outRoughness = 0.5;
    if (SkyIBL.x < 0.5) return 0.0;
    float nv = saturate(dot(n, v));
    if (nv <= 0.0) return 0.0;

    float roughness = WoSPbrRoughness(power);
    float3 albedo = saturate(rho);
    float metal = WoSPbrMetallic(coefficient);
    float3 coverage = WoSPbrCoverage(saturate(max(coefficient, 0.0)));
    float3 metalF0 = coverage * lerp(dot(albedo, float3(0.2126, 0.7152, 0.0722)).xxx,
                                     albedo, saturate(PbrMetal.w));
    float3 f0 = lerp(clamp(WoSPbrSurfaceParams().w, 0.0, 0.16) * coverage, metalF0, metal);
    f0 = lerp(f0, coverage, WoSClassSpecularWorkflow());
    float3 f90 = coverage;

    if (heroCloth > 1.5)
    {
        // Living obsidian-violet symbiote (immune to bright cyan-blue 2008 specmap & SkyIBL.Specular).
        float heroWhiteEmblem = smoothstep(0.10, 0.28, dot(albedo, float3(0.2126, 0.7152, 0.0722)));
        float3 iridSym = WoS_ThinFilmIridescence(nv, 0.45);
        float3 symBodyF0 = float3(0.042, 0.032, 0.078) * lerp(float3(1.0, 1.0, 1.0), iridSym, 0.45);
        albedo = lerp(albedo * 0.55 + float3(0.004, 0.003, 0.008), albedo, heroWhiteEmblem);
        metal = lerp(0.15, 0.0, heroWhiteEmblem);
        roughness = lerp(0.27, 0.36, heroWhiteEmblem);
        f0 = lerp(symBodyF0, float3(0.04, 0.04, 0.04), heroWhiteEmblem);
        f90 = lerp(0.50, 0.45, heroWhiteEmblem).xxx;
    }
    else if (heroCloth > 0.5)
    {
        // Matte woven cloth: zero metalness, high roughness, tiny dielectric F0/F90 across red & blue.
        float specVar = saturate(max(coefficient.r, max(coefficient.g, coefficient.b)) * 0.25);
        roughness = lerp(lerp(0.91, 0.87, specVar), 0.66, saturate(clothWet));
        metal = 0.0;
        f0 = lerp(0.004, 0.014, saturate(clothWet)).xxx;
        f90 = (lerp(0.050, 0.13, saturate(clothWet)) * (0.88 + 0.24 * specVar)).xxx;
    }
    else if (symbioteIrid > 0.001)
    {
        f0 = saturate(max(f0, 0.045) * WoS_ThinFilmIridescence(nv, symbioteIrid));
        f90 = max(f90, 0.65);
    }
    outRoughness = roughness;

    float2 dfgUV = float2((nv * 63.0 + 0.5) / 64.0, (saturate((roughness - 0.02) / 0.98) * 63.0 + 0.5) / 64.0);
    float2 dfg = tex2Dlod(SkyDFG, float4(dfgUV, 0, 0)).rg;

    // Fdez-Aguera 2019 multi-scattering split-sum IBL energy compensation.
    float ess = dfg.x + dfg.y;
    float ems = 1.0 - ess;
    float3 fAvg = f0 + (f90 - f0) * (1.0 / 21.0);
    float3 fmsEms = ems * (f0 * dfg.x + f90 * dfg.y) * fAvg / max(1.0 - fAvg * ems, 1e-4);
    float3 energy = saturate(f0 * dfg.x + f90 * dfg.y + fmsEms);

    // Dominant specular direction slightly bends toward normal at high roughness (Frostbite).
    float3 reflected = normalize(lerp(reflect(-v, n), n, roughness * roughness * 0.35));
    float3 specEnv = WoSDirectionalSkyEval(reflected, roughness, false, sunDir, sunColor, hasSun);
    float3 diffEnv = WoSDirectionalSkyEval(bentN, roughness, true, sunDir, sunColor, hasSun);

    float3 specular = specEnv * energy;
    float3 diffuse = diffEnv * albedo * (1.0 - metal) * saturate(1.0 - energy);

    // Jimenez multi-bounce colored AO for diffuse sky fill; Frostbite specular occlusion for reflections.
    float3 diffVis = WoS_MultiBounceAO(ao, albedo);
    float specAO = WoS_SpecularAO(nv, ao, roughness);

    return diffVis * (diffuse * max(SkyIBL.y, 0.0)) + specAO * (specular * max(SkyIBL.z, 0.0));
}

float3 WoSSkyLightingDirectional(float3 n, float3 bentN, float3 v, float3 rho, float3 coefficient,
                                 float power, float ao, float3 sunDir, float3 sunColor, bool hasSun,
                                 float symbioteIrid, out float outRoughness)
{
    return WoSSkyLightingDirectionalEx(n, bentN, v, rho, coefficient, power, ao,
                                       sunDir, sunColor, hasSun, symbioteIrid, 0.0, 0.0, outRoughness);
}

// Backwards-compatible entry points for probe.hlsl / preview.hlsl.
float3 WoSSkyLightingBent(float3 n, float3 bentN, float3 v, float3 rho, float3 coefficient, float power, float ao)
{
    float r;
    return WoSSkyLightingDirectional(n, bentN, v, rho, coefficient, power, ao, float3(0, 1, 0), 0.0, false, 0.0, r);
}

float3 WoSSkyLighting(float3 n, float3 v, float3 rho, float3 coefficient, float power, float ao)
{
    return WoSSkyLightingBent(n, n, v, rho, coefficient, power, ao);
}

#endif
