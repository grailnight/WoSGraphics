// Clean-slate physically-based material & lighting bridge for Spider-Man: Web of Shadows.
//
// Translates legacy G-buffer outputs (albedo, specular coefficient, Phong power) plus
// per-draw material classes into a unified, energy-conserving PBR surface representation:
//   - Frostbite-renormalized Burley diffuse (micro-roughness depth on concrete/brick/cloth)
//   - Height-correlated GGX + Fdez-Aguera multi-scattering energy compensation
//   - Tokuyoshi & Kaplanyan 2019 Geometric Specular AA
//   - Foliage wrap-diffuse subsurface scattering (class 10)
//   - Symbiote thin-film iridescent Fresnel (class 13 & black suit)
#ifndef WOS_PBR_LEGACY_BRIDGE
#define WOS_PBR_LEGACY_BRIDGE
#include "deferred_brdf.hlsl"

// x roughness floor, y roughness ceiling, z unresolved surface variance, w dielectric F0.
float4 PbrSurface : register(c43);
// x metalness strength, y specular-mask threshold, z mask width, w metal tint pull toward albedo.
float4 PbrMetal : register(c44);
// Geometric Specular AA: x strength, y max added alpha^2, z silhouette relative depth step.
float4 SpecularAA : register(c29);
static float WoSSpecularKernel = 0;

// Material classes: x strength, y wetness roughness pull.
float4 PbrClassControl : register(c53);
// Per class: x roughness floor, y roughness ceiling, z metalness, w min reflectance coverage.
float4 PbrClassTable[14] : register(c56);

static const float WoSFoliageClass  = 10;
static const float WoSSymbioteClass = 13;
static float WoSClassKey = 0;

void WoSPbrSetClass(float id, float wetness)
{
    float wet = 0.45 * saturate(PbrClassControl.y) * saturate(wetness);
    WoSClassKey = PbrClassControl.x > 0 ? floor(id + 0.5) + wet : 0;
}

// Identify facade window pixels (class 12): native facade shaders zero specular on windows
// and tint rho with (a, b, a) window colour constants.
float WoSFacadeClass(float3 rho, float3 coefficient)
{
    bool window = max(coefficient.r, max(coefficient.g, coefficient.b)) == 0 &&
                  rho.r == rho.b && rho.g != rho.r;
    return window ? 5 : 0;
}

float4 WoSClassRow()
{
    float id = floor(WoSClassKey);
    float4 row = 0;
    [unroll] for (int i = 1; i < 14; ++i)
        row = abs(id - i) < 0.5 ? PbrClassTable[i] : row;
    // Wetness lowers both floor and ceiling of the class roughness window.
    row.xy *= max(1.0 - 2.0 * (WoSClassKey - id), 0.12);
    return row;
}

float WoSClassWeight() { return WoSClassKey > 0.5 ? saturate(PbrClassControl.x) : 0; }

float WoSClassSpecularWorkflow()
{
    return abs(floor(WoSClassKey) - WoSSymbioteClass) < 0.5 ? WoSClassWeight() : 0;
}

float3 WoSPbrCoverageFromRow(float3 coverage, float w, float4 row)
{
    if (w <= 0) return coverage;
    float lift = w * saturate(row.w);
    float peak = max(coverage.r, max(coverage.g, coverage.b));
    float3 tinted = coverage * (lift / max(peak, 1e-4));
    float3 lifted = WoSClassSpecularWorkflow() > 0 && peak > 1e-4 ? tinted : lift.xxx;
    return max(coverage, lifted);
}

float3 WoSPbrCoverage(float3 coverage)
{
    float w = WoSClassWeight();
    return w > 0 ? WoSPbrCoverageFromRow(coverage, w, WoSClassRow()) : coverage;
}

// Call in uniform control flow before any lighting (ddx/ddy undefined in dynamic branches).
void WoSSpecularAASetup(float3 n, float3 position)
{
    float3 dx = ddx(n);
    float3 dy = ddy(n);
    float distance = length(position);
    float jump = SpecularAA.z * distance;
    float gx = abs(ddx(distance)) < jump ? dot(dx, dx) : 0;
    float gy = abs(ddy(distance)) < jump ? dot(dy, dy) : 0;
    float kernel = min(2.0 * 0.15915494 * SpecularAA.x * (gx + gy), SpecularAA.y);
    WoSSpecularKernel = SpecularAA.x > 0 && kernel > 0 ? kernel : 0;
}

float4 WoSPbrSurfaceParams()
{
    return PbrSurface.y > 0 ? PbrSurface : float4(0.32, 0.95, 0.12, 0.04);
}

float WoSPbrRoughnessFromRow(float power, float w, float4 row)
{
    float4 s = WoSPbrSurfaceParams();
    float low = clamp(s.x, 0.02, 1.0);
    float high = clamp(s.y, low, 1.0);
    float ggxAlpha = WoS_GGXAlphaFromLegacyPhong(power);
    float roughness = clamp(sqrt(ggxAlpha + max(s.z, 0.0)), low, high);
    if (w > 0)
    {
        float t = saturate((sqrt(ggxAlpha) - 0.14) / 0.70);
        float classLow = clamp(row.x, 0.02, 1.0);
        float classRoughness = lerp(classLow, clamp(row.y, classLow, 1.0), t);
        roughness = lerp(roughness, classRoughness, w);
    }
    float r4 = roughness * roughness * roughness * roughness;
    float filtered = sqrt(sqrt(saturate(r4 + WoSSpecularKernel)));
    return WoSSpecularKernel > 0 ? filtered : roughness;
}

float WoSPbrRoughness(float power)
{
    float w = WoSClassWeight();
    return WoSPbrRoughnessFromRow(power, w, w > 0 ? WoSClassRow() : 0);
}

float WoSPbrMaskMetallic(float3 coefficient)
{
    float strength = saturate(PbrMetal.x);
    if (strength <= 0) return 0;
    float3 c = max(coefficient, 0.0);
    float mask = max(c.r, max(c.g, c.b));
    float threshold = max(PbrMetal.y, 0.0);
    return strength * smoothstep(threshold, threshold + max(PbrMetal.z, 1e-4), mask);
}

float WoSPbrMetallic(float3 coefficient)
{
    float guess = WoSPbrMaskMetallic(coefficient);
    float w = WoSClassWeight();
    return w > 0 ? lerp(guess, saturate(WoSClassRow().z), w) : guess;
}

// Compact 3-register precomputed pixel PBR state (keeps SM3.0 resolve under 32 temps).
struct WoSPbrMaterial
{
    float4 f0_roughness; // xyz = f0 (includes symbiote iridescence), w = perceptualRoughness
    float4 f90_nv;       // xyz = f90 (coverage), w = saturate(dot(n, v))
    float4 diff_invEss;  // xyz = (1 - metal) * albedo / PI, w = 1/max(ess,0.35) - 1
};

WoSPbrMaterial WoSPbrPrepareMaterialEx(float3 n, float3 v, float3 rho, float3 coefficient,
                                       float power, float specularGain, float symbioteIrid)
{
    WoSPbrMaterial m;
    float cw = WoSClassWeight();
    float4 crow = cw > 0 ? WoSClassRow() : 0;
    float roughness = WoSPbrRoughnessFromRow(power, cw, crow);
    float3 coverage = WoSPbrCoverageFromRow(saturate(max(coefficient, 0.0) * max(specularGain, 0.0)), cw, crow);
    float3 albedo = saturate(rho);
    float metalGuess = WoSPbrMaskMetallic(coefficient);
    float metal = cw > 0 ? lerp(metalGuess, saturate(crow.z), cw) : metalGuess;

    float3 metalF0 = coverage * lerp(dot(albedo, float3(0.2126, 0.7152, 0.0722)).xxx,
                                     albedo, saturate(PbrMetal.w));
    float3 f0 = lerp(clamp(WoSPbrSurfaceParams().w, 0.0, 0.16) * coverage, metalF0, metal);
    f0 = lerp(f0, coverage, WoSClassSpecularWorkflow());

    float nv = saturate(dot(n, v));
    if (symbioteIrid > 0.001)
    {
        float3 iridTint = WoS_ThinFilmIridescence(nv, symbioteIrid);
        f0 = saturate(max(f0, 0.045) * iridTint);
        coverage = max(coverage, 0.65);
    }

    // Fdez-Aguera 2019 analytic multi-scattering directional albedo approximation.
    float ess = saturate(1.0 - roughness * (0.28 + 0.14 * roughness) * (1.0 - 0.5 * nv));
    m.f0_roughness = float4(f0, roughness);
    m.f90_nv = float4(coverage, nv);
    m.diff_invEss = float4((1.0 - metal) * albedo * WOS_BRDF_INV_PI, 1.0 / max(ess, 0.35) - 1.0);
    return m;
}

WoSPbrMaterial WoSPbrPrepareMaterial(float3 n, float3 v, float3 rho, float3 coefficient, float power, float specularGain)
{
    return WoSPbrPrepareMaterialEx(n, v, rho, coefficient, power, specularGain, 0.0);
}

// Evaluates direct Burley diffuse + multi-scattering GGX specular (+ foliage wrap SSS if enabled).
float3 WoSPbrEvaluateDirectEx(WoSPbrMaterial m, float3 n, float3 v, float3 l, float3 radiance, float foliageSss)
{
    float nv = m.f90_nv.w;
    float rawNl = dot(n, l);
    float nl = saturate(rawNl);
    float peakRad = max(radiance.r, max(radiance.g, radiance.b));
    if (peakRad <= 0.0) return 0.0;

    // Foliage wrap-diffuse & warm backlit subsurface transmission (Central Park trees/bushes).
    float3 sss = 0.0;
    if (foliageSss > 0.5)
    {
        float wrap = saturate((rawNl + 0.45) / 1.45);
        float backTrans = pow(saturate(dot(v, -l)), 3.0) * 0.42 + saturate(-rawNl) * 0.22;
        sss = max(radiance, 0.0) * (m.diff_invEss.xyz * WOS_BRDF_PI) * (float3(0.82, 1.05, 0.42) * (backTrans * 0.55 + max(wrap - nl, 0.0) * 0.65));
    }

    float3 h = v + l;
    float hh = dot(h, h);
    if (nv <= 0.0 || nl <= 0.0 || hh <= 1e-12) return sss;
    h *= rsqrt(hh);

    float roughness = m.f0_roughness.w;
    float alpha = roughness * roughness;
    float3 f0 = m.f0_roughness.xyz;
    float3 f90 = m.f90_nv.xyz;
    float nh = saturate(dot(n, h));
    float vh = saturate(dot(v, h));

    float3 f = WoS_F_SchlickRGB(f0, f90, vh);
    float burley = WoS_Fd_Burley(roughness, nv, nl, vh);
    // Energy conservation between specular Fresnel reflection and transmitted diffuse.
    float3 kD = saturate(1.0 - f);
    float3 diffuse = kD * burley * m.diff_invEss.xyz;

    float3 energyCompensation = 1.0 + f0 * m.diff_invEss.w;
    float3 specular = Filament_D_GGX(alpha, nh) *
                      Filament_V_SmithGGXCorrelated(alpha, nv, nl) * f * energyCompensation;

    return max(radiance, 0.0) * (WOS_BRDF_PI * nl) * (diffuse + specular) + sss;
}

float3 WoSPbrEvaluateDirect(WoSPbrMaterial m, float3 n, float3 v, float3 l, float3 radiance)
{
    return WoSPbrEvaluateDirectEx(m, n, v, l, radiance, 0.0);
}

// Register-lean direct PBR evaluator for the 8-lamp loop (stays within SM3.0's 32 temps alongside LocalMapShadow).
float3 WoSPbrEvaluateLamp(WoSPbrMaterial m, float3 n, float3 v, float3 l, float3 radiance)
{
    float nv = m.f90_nv.w;
    float nl = saturate(dot(n, l));
    float3 h = v + l;
    float hh = dot(h, h);
    if (nv <= 0.0 || nl <= 0.0 || hh <= 1e-12 || max(radiance.r, max(radiance.g, radiance.b)) <= 0.0) return 0.0;
    h *= rsqrt(hh);
    float alpha = m.f0_roughness.w * m.f0_roughness.w;
    float3 f = WoS_F_SchlickRGB(m.f0_roughness.xyz, m.f90_nv.xyz, saturate(dot(v, h)));
    float3 spec = Filament_D_GGX(alpha, saturate(dot(n, h))) *
                  Filament_V_SmithGGXCorrelated(alpha, nv, nl) * f * (1.0 + m.f0_roughness.xyz * m.diff_invEss.w);
    float3 diff = saturate(1.0 - f) * m.diff_invEss.xyz;
    return max(radiance, 0.0) * (WOS_BRDF_PI * nl) * (diff + spec);
}

// Single-call legacy-compatible entry point (used by preview/probe tools).
float3 WoSPbrLegacyDirect(float3 n, float3 v, float3 l, float3 radiance,
                          float3 rho, float3 coefficient, float power, float specularGain)
{
    WoSPbrMaterial m = WoSPbrPrepareMaterial(n, v, rho, coefficient, power, specularGain);
    return WoSPbrEvaluateDirect(m, n, v, l, radiance);
}

#endif
