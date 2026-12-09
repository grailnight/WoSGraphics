// Film grade for GAME/0xA7795D69.color_adjust.pcps.
//
// This is the game's non-HDR colour pass: it runs wherever the bloom pipeline
// is not composited (menus, some cutscene and interior setups). Its duotone +
// contrast + brightness maths is the same tail the bloom shader ends with, so
// applying the identical grade here keeps the look from jumping whenever the
// engine switches paths.
//
// The vanilla chain is reproduced exactly; only the final grade is new.

float4 gColorAdjust : register(c8);
float4 gTone0       : register(c9);
float4 gTone1       : register(c10);

sampler2D gSampler0 : register(s0);

#include "wos_grade.hlsli"

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 source = tex2D(gSampler0, uv).rgb;

    // --- vanilla environmentRGB duotone, contrast and brightness -----------
    float luminance = dot(source, kLumaWeights);
    float3 toneColor = lerp(gTone1.rgb, gTone0.rgb, luminance);
    float3 graded = lerp(source, toneColor, -gColorAdjust.z);
    float3 contrasted = lerp(graded, 0.5, -gColorAdjust.y);
    float3 color = contrasted * gColorAdjust.x;

    // --- film response ------------------------------------------------------
    return float4(WoSGrade(color), 1.0);
}
