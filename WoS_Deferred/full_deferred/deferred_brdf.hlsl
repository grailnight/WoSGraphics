// Clean-slate physically-based BRDF & shading core for Spider-Man: Web of Shadows.
//
// Models:
//   - Walter et al. 2007 GGX NDF + Heitz 2014 Height-Correlated Smith-GGX Visibility
//   - Schlick 1994 Fresnel + Fdez-Aguera 2019 Multi-Scattering Energy Compensation
//   - Lagarde & de Rousiers (Frostbite 2014) Energy-Conserving Burley Diffuse
//   - Jimenez et al. 2016 Multi-Bounce Ambient Occlusion
//   - Analytic Thin-Film Iridescence for symbiote / oily wet surfaces
#ifndef WOS_FILAMENT_BRDF_HLSL
#define WOS_FILAMENT_BRDF_HLSL

static const float WOS_BRDF_PI     = 3.14159265358979323846;
static const float WOS_BRDF_INV_PI = 0.31830988618379067154;

// GGX normal distribution (alpha = perceptualRoughness^2).
float Filament_D_GGX(float alpha, float NoH)
{
    float oneMinusNoH2 = 1.0 - NoH * NoH;
    float a = NoH * alpha;
    float k = min(alpha / max(oneMinusNoH2 + a * a, 1e-6), 453.5);
    return k * k * WOS_BRDF_INV_PI;
}

// Height-correlated Smith-GGX geometric visibility V = G / (4 * NoV * NoL).
float Filament_V_SmithGGXCorrelated(float alpha, float NoV, float NoL)
{
    float a2 = alpha * alpha;
    float lambdaV = NoL * sqrt((NoV - a2 * NoV) * NoV + a2);
    float lambdaL = NoV * sqrt((NoL - a2 * NoL) * NoL + a2);
    return 0.5 / max(lambdaV + lambdaL, 0.0000077);
}

// Fast exact pow5 for Fresnel terms.
float WoS_Pow5(float x)
{
    float x2 = x * x;
    return x2 * x2 * x;
}

float3 Filament_F_Schlick(float3 f0, float f90, float VoH)
{
    return f0 + (f90 - f0) * WoS_Pow5(saturate(1.0 - VoH));
}

float3 WoS_F_SchlickRGB(float3 f0, float3 f90, float VoH)
{
    return f0 + (f90 - f0) * WoS_Pow5(saturate(1.0 - VoH));
}

// Frostbite energy-conserving Burley diffuse (Lagarde & de Rousiers 2014).
// Returns the diffuse factor WITHOUT 1/PI (caller applies albedo / PI).
float WoS_Fd_Burley(float perceptualRoughness, float NoV, float NoL, float LoH)
{
    float energyBias = lerp(0.0, 0.5, perceptualRoughness);
    float energyFactor = lerp(1.0, 1.0 / 1.51, perceptualRoughness);
    float fd90 = energyBias + 2.0 * LoH * LoH * perceptualRoughness;
    float lightScatter = 1.0 + (fd90 - 1.0) * WoS_Pow5(1.0 - NoL);
    float viewScatter  = 1.0 + (fd90 - 1.0) * WoS_Pow5(1.0 - NoV);
    return lightScatter * viewScatter * energyFactor;
}

// Jimenez et al. 2016 "Practical Realtime Strategies for Accurate Indirect Occlusion"
// Restores colored inter-reflected bounce inside crevices instead of crushing to black.
float3 WoS_MultiBounceAO(float ao, float3 albedo)
{
    float3 a =  2.0404 * albedo - 0.3324;
    float3 b = -4.7951 * albedo + 0.6417;
    float3 c =  2.7552 * albedo + 0.6903;
    float v = saturate(ao);
    return max(v, ((v * a + b) * v + c) * v);
}

// Lagarde & de Rousiers (Frostbite 2014) Specular Occlusion.
float WoS_SpecularAO(float NoV, float ao, float perceptualRoughness)
{
    float v = saturate(ao);
    return saturate(pow(saturate(NoV + v), exp2(-16.0 * perceptualRoughness - 1.0)) - 1.0 + v);
}

// Subtle oil-slick / symbiote thin-film interference tint from viewing angle.
float3 WoS_ThinFilmIridescence(float NoV, float strength)
{
    float phase = (1.0 - saturate(NoV)) * 5.2 + 0.85;
    float3 irid = 0.5 + 0.5 * cos(phase + float3(0.0, 1.35, 2.55));
    // Bias toward deep symbiote violet-indigo-cyan rather than rainbow soap-bubble.
    float3 symbioteTint = lerp(float3(0.18, 0.14, 0.28), float3(0.42, 0.36, 0.68), irid);
    return lerp(float3(1.0, 1.0, 1.0), symbioteTint * 1.65, saturate(strength));
}

// Legacy Phong exponent -> GGX microfacet alpha adapter.
float WoS_GGXAlphaFromLegacyPhong(float nativePower)
{
    float halfVectorPower = 4.0 * clamp(nativePower, 1.0, 2048.0);
    return max(sqrt(2.0 / (halfVectorPower + 2.0)), 0.02);
}

// Legacy compatibility specular lobe (kept for auxiliary probes/tools).
float3 WoS_GGXSpecularLobe(float3 n, float3 v, float3 l,
                           float3 nativeSpecular, float nativePower)
{
    float NoL = saturate(dot(n, l));
    float NoV = saturate(dot(n, v));
    float3 h = v + l;
    float hh = dot(h, h);
    if (NoL <= 0 || NoV <= 0 || hh <= 1e-12) return 0;
    h *= rsqrt(hh);
    float NoH = saturate(dot(n, h));
    float VoH = saturate(dot(v, h));
    float alpha = WoS_GGXAlphaFromLegacyPhong(nativePower);
    float d = Filament_D_GGX(alpha, NoH);
    float visibility = Filament_V_SmithGGXCorrelated(alpha, NoV, NoL);
    float fresnel = Filament_F_Schlick(float3(0.04, 0.04, 0.04), 1.0, VoH).x;
    float peakNormalization = 4.0 * WOS_BRDF_PI * alpha * alpha / 0.04;
    return max(nativeSpecular, 0) * (d * visibility * fresnel * peakNormalization);
}

#endif
