// Clean-slate cinematic New York filmic color response for Spider-Man: Web of Shadows.
// Shared by bloom_gta.hlsl (HDR path) and color_adjust_gta.hlsl (non-HDR path).
//
// Replaces the legacy muddy/desaturated "GTA IV smog" lift with:
//   * Clean, deep blacks with subtle cool shadow tint (no grey haze veil)
//   * Hue-preserving vibrance (rich natural midtones without clipping red/blue suits)
//   * Smooth photographic highlight roll-off and natural highlight desaturation
//   * Gentle cinematic S-curve contrast

#ifndef WOS_GRADE_INCLUDED
#define WOS_GRADE_INCLUDED

#ifndef WOS_WHITE_POINT
#define WOS_WHITE_POINT 3.40
#endif

#ifndef WOS_HIGHLIGHT_BLEACH
#define WOS_HIGHLIGHT_BLEACH 0.34
#endif

#ifndef WOS_BLEACH_PIVOT
#define WOS_BLEACH_PIVOT 0.72
#endif

// Tiny toe floor preserves deep shadow readability without grey smog lift.
#ifndef WOS_SHADOW_LIFT
#define WOS_SHADOW_LIFT 0.0035
#endif

#ifndef WOS_SHADOW_TINT_R
#define WOS_SHADOW_TINT_R 0.94
#endif
#ifndef WOS_SHADOW_TINT_G
#define WOS_SHADOW_TINT_G 0.95
#endif
#ifndef WOS_SHADOW_TINT_B
#define WOS_SHADOW_TINT_B 1.02
#endif

#ifndef WOS_HIGHLIGHT_TINT_R
#define WOS_HIGHLIGHT_TINT_R 1.04
#endif
#ifndef WOS_HIGHLIGHT_TINT_G
#define WOS_HIGHLIGHT_TINT_G 1.00
#endif
#ifndef WOS_HIGHLIGHT_TINT_B
#define WOS_HIGHLIGHT_TINT_B 0.94
#endif

#ifndef WOS_SATURATION
#define WOS_SATURATION 1.05
#endif

#ifndef WOS_VIBRANCE
#define WOS_VIBRANCE 0.14
#endif

#ifndef WOS_FILM_CONTRAST
#define WOS_FILM_CONTRAST 0.10
#endif

static const float3 kLumaWeights = float3(0.2126, 0.7152, 0.0722);

float WoSLuma(float3 color)
{
    return dot(color, kLumaWeights);
}

// Smooth luminance-preserving filmic highlight roll-off (replaces harsh per-channel clip).
// Preserves hue on saturated reds/blues while smoothly rolling bright speculars & sun into white.
float3 WoSRollOff(float3 color, float whitePoint)
{
    color = max(color, 0.0);
    float invW2 = 1.0 / max(whitePoint * whitePoint, 0.0001);

    float luma = max(WoSLuma(color), 1e-5);
    float mappedLuma = (luma * (1.0 + luma * invW2)) / (1.0 + luma);
    float3 lumaScaled = color * (mappedLuma / luma);

    float3 perChannel = (color * (1.0 + color * invW2)) / (1.0 + color);
    // Blend toward per-channel roll-off only in very bright highlights for natural filmic desaturation.
    float hiBlend = smoothstep(0.55, 2.2, luma);
    return lerp(lumaScaled, perChannel, hiBlend * 0.65);
}

// Photographic highlight desaturation near display peak.
float3 WoSBleachHighlights(float3 color, float amount, float pivot)
{
    float luma = WoSLuma(color);
    float w = saturate((luma - pivot) / max(1.0 - pivot, 0.0001));
    w = w * w * (3.0 - 2.0 * w);
    return lerp(color, luma.xxx, w * amount);
}

// Subtle cinema split tone: crisp deep cool shadows, gently warm sunlit highlights.
float3 WoSSplitTone(float3 color, float3 shadowTint, float3 highlightTint, float lift)
{
    float luma = WoSLuma(color);
    float shadowW = 1.0 - smoothstep(0.0, 0.35, luma);
    color += shadowTint * (lift * shadowW);
    // Slight cool chroma nudge in deep shadows without lifting black level.
    color *= lerp(1.0.xxx, lerp(1.0.xxx, shadowTint, 0.08), shadowW);
    float hiW = smoothstep(0.28, 0.88, luma);
    return color * lerp(1.0.xxx, highlightTint, hiW);
}

// Vibrance lifts muted urban tones while protecting already-saturated reds/blues.
float3 WoSVibranceSaturation(float3 color, float saturation, float vibrance)
{
    float luma = WoSLuma(color);
    float maxC = max(color.r, max(color.g, color.b));
    float minC = min(color.r, min(color.g, color.b));
    float chroma = maxC - minC;
    float adaptiveSat = saturation + vibrance * (1.0 - saturate(chroma * 1.45));
    return max(lerp(luma.xxx, color, adaptiveSat), 0.0);
}

// Gentle filmic S-curve around mid-grey with clean black toe.
float3 WoSFilmContrast(float3 color, float amount)
{
    float3 c = saturate(color);
    float3 sCurve = c * c * (3.0 - 2.0 * c);
    return lerp(c, sCurve, amount);
}

float3 WoSGrade(float3 color)
{
    color = saturate(color);
    color = WoSBleachHighlights(color, WOS_HIGHLIGHT_BLEACH, WOS_BLEACH_PIVOT);
    color = WoSSplitTone(color,
                         float3(WOS_SHADOW_TINT_R, WOS_SHADOW_TINT_G, WOS_SHADOW_TINT_B),
                         float3(WOS_HIGHLIGHT_TINT_R, WOS_HIGHLIGHT_TINT_G, WOS_HIGHLIGHT_TINT_B),
                         WOS_SHADOW_LIFT);
    color = WoSVibranceSaturation(color, WOS_SATURATION, WOS_VIBRANCE);
    color = WoSFilmContrast(color, WOS_FILM_CONTRAST);
    return saturate(color);
}

#endif // WOS_GRADE_INCLUDED
