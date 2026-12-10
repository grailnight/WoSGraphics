// Clean-slate scene-referred exposure and display transforms for bloom_gta.hlsl.
//
// F3 Tone Mapper modes:
//   0  Filmic (default) — clean highlight roll-off + engine exposure balance
//   1  AgX              — Troy Sobotka AgX with balanced Punchy cinema look
//   2  ACES             — Stephen Hill fitted ACES (sRGB -> AP1 -> RRT+ODT -> sRGB)
//                         (accurate red/blue hue preservation vs. Narkowicz fit)

#ifndef WOS_TONEMAP_INCLUDED
#define WOS_TONEMAP_INCLUDED

float4 gWoSTone     : register(c14); // mode, exposure compensation EV, grade amount, magic
#ifndef WOS_EXPOSURE_REG_DEFINED
#define WOS_EXPOSURE_REG_DEFINED
float4 gWoSExposure : register(c15); // min EV, max EV, AgX punch, dayCycle celestial mask (0=legacy, 2+solar-lunar=smooth)
#endif

static const float kWoSToneMagic = 7.0;

bool WoSToneActive()
{
    return abs(gWoSTone.w - kWoSToneMagic) < 0.01 && gWoSTone.x > 0.5;
}

static const float kWoSVanillaAverage = 0.349859;
static const float kWoSMiddleGrey     = 0.18;

float WoSExposureGain(float adaptedLog)
{
    float average = max(exp(adaptedLog) - 1.0, 0.0001);
    float dayScale = (gCloudAmbient.w == 11.0)
        ? smoothstep(0.045, 0.22, dot(max(gCloudAmbient.rgb, 0.0), float3(0.2126, 0.7152, 0.0722)))
        : 1.0;
    float nightShift = lerp(-0.38, 0.0, dayScale);
    float ev = log2(kWoSVanillaAverage / average) + gWoSTone.y + nightShift;
    float maxEv = max(gWoSExposure.x, gWoSExposure.y) + nightShift;
    ev = clamp(ev, gWoSExposure.x, max(gWoSExposure.x, maxEv));
    return pow(2.0, ev);
}

// ---------------------------------------------------------------------------
// AgX (Troy Sobotka / Benjamin Wrensch 6th-order fit, balanced Punchy look)
// ---------------------------------------------------------------------------

float3 WoSAgxContrast(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4
         - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 WoSAgx(float3 color, float punch)
{
    static const float3x3 inset = float3x3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    static const float3x3 outset = float3x3(
         1.19687900512017,  -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205,-0.0989611768448433,  1.15107367264116);
    static const float minEv = -12.47393;
    static const float maxEv =  4.026069;

    color = mul(max(color, 0.0), inset);
    color = clamp(log2(max(color, 1e-10)), minEv, maxEv);
    color = (color - minEv) / (maxEv - minEv);
    color = WoSAgxContrast(color);

    // True AgX Punchy look: post-power luminance saturation (no dark-end shift)
    // plus clean filmic shadow anchor so night and alley shadows stay inky and rich.
    float power = lerp(1.0, 1.34, punch);
    float saturation = lerp(1.06, 1.34, punch);
    color = pow(max(color, 0.0), power);
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = max(luma + saturation * (color - luma), 0.0);
    // Gentle black-point toe prevents lifted milky shadows while keeping midtones intact.
    float toe = lerp(0.76, 1.0, smoothstep(0.0, 0.24, luma));
    color *= toe;

    return saturate(mul(color, outset));
}

// ---------------------------------------------------------------------------
// ACES — Stephen Hill's Fitted RRT + ODT (sRGB -> AP1 -> RRT+ODT -> sRGB)
// Preserves Spider-Man's crimson suit and cobalt sky without orange/magenta shifts.
// ---------------------------------------------------------------------------

float3 WoSAces(float3 color)
{
    static const float3x3 ACESInputMat = float3x3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777);
    static const float3x3 ACESOutputMat = float3x3(
         1.60475, -0.10208, -0.00327,
        -0.53108,  1.10813, -0.07276,
        -0.07367, -0.00605,  1.07602);

    float3 v = mul(max(color, 0.0) * 1.12, ACESInputMat);
    float3 a = v * (v + 0.0245786) - 0.000090537;
    float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    float3 mapped = saturate(mul(a / max(b, 1e-5), ACESOutputMat));

    // Exact sRGB gamma encode.
    return pow(mapped, 1.0 / 2.2);
}

float3 WoSDisplayTransform(float3 hdr)
{
    float3 scene = hdr * (kWoSMiddleGrey / kWoSVanillaAverage);
    [branch] if (gWoSTone.x < 1.5)
        return WoSAgx(scene, saturate(gWoSExposure.z));
    return WoSAces(scene);
}

#endif // WOS_TONEMAP_INCLUDED
