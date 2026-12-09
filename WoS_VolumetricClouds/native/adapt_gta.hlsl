// Eye adaptation shaping for GAME/0x0713CA4A.adapt.pcps.
//
// Vanilla is a single symmetric lerp toward the scene average:
//
//     out = max(0.001, lerp(previous, average, gAdaptParams.x))
//
// Two changes here, both aimed at the GTA IV response:
//
// 1. Asymmetric rate. A real eye stops down fast when it is hit with light and
//    opens up slowly in the dark. Symmetric adaptation is what makes the stock
//    game feel like the exposure is chasing the camera around.
//
// 2. Clamped range. The adapted value divides into exposure downstream
//    (exposure = gToneParams.x / adaptation), so putting a floor under it stops
//    the exposure from running away in dark scenes - night stays night instead
//    of being brightened back to daylight. The ceiling does the same for the
//    brightest scenes.
//
// At BRIGHTEN=DARKEN=1 and a wide MIN/MAX range this is the stock shader.

float4 gAdaptParams     : register(c8);

sampler2D gSamplerAvg   : register(s0);
sampler2D gSamplerAdapt : register(s1);

// Rate multipliers applied when the scene gets brighter / darker respectively.
#ifndef WOS_ADAPT_BRIGHTEN
#define WOS_ADAPT_BRIGHTEN 1.35
#endif
#ifndef WOS_ADAPT_DARKEN
#define WOS_ADAPT_DARKEN 0.45
#endif

// Bounds on the adapted luminance. Raise MIN to keep night dark.
#ifndef WOS_ADAPT_MIN
#define WOS_ADAPT_MIN 0.055
#endif
#ifndef WOS_ADAPT_MAX
#define WOS_ADAPT_MAX 4.00
#endif

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float average  = tex2D(gSamplerAvg, uv).r;
    float previous = tex2D(gSamplerAdapt, uv).r;

    float rate = gAdaptParams.x;
    float scaled = rate * (average > previous ? WOS_ADAPT_BRIGHTEN : WOS_ADAPT_DARKEN);

    float adapted = lerp(previous, average, saturate(scaled));
    adapted = clamp(adapted, max(WOS_ADAPT_MIN, 0.001), WOS_ADAPT_MAX);

    return adapted.xxxx;
}
