// Vulkan 1.3 Compute Shader: Jimenez 2014 13-Tap Downsample with Karis Anti-Firefly Average
// Mip 0: sRGB -> IEC linear + soft-knee highlight prefilter + Karis luminance weighting.
// Mip 1..4: 13-tap energy-conserving box-tent downsample.
[[vk::binding(0, 0)]] Texture2D<float4> SrcTex;
[[vk::binding(1, 0)]] RWTexture2D<float4> DstTex;
[[vk::binding(2, 0)]] SamplerState LinearClamp;

struct PushConstants {
    uint2 dstSize;
    float2 invSrcSize;
    float threshold;
    uint isFirstMip;
};
[[vk::push_constant]] PushConstants pc;

float3 SrgbToLinearExact(float3 c) {
    c = max(c, 0.0);
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return lerp(lo, hi, step(0.04045, c));
}

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

float3 SoftPrefilter(float3 c, float threshold) {
    float br = max(c.r, max(c.g, c.b));
    float knee = threshold * 0.45 + 1e-4;
    float soft = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee);
    float contrib = max(soft, br - threshold) / max(br, 1e-4);
    return c * saturate(contrib);
}

float3 SampleColor(float2 uv) {
    float3 c = max(SrcTex.SampleLevel(LinearClamp, uv, 0.0).rgb, 0.0);
    if (pc.isFirstMip != 0) {
        c = SrgbToLinearExact(c);
        c = SoftPrefilter(c, pc.threshold);
    }
    return c;
}

float KarisWeight(float3 c) {
    return 1.0 / (1.0 + Luma(c) * 1.25);
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dstSize.x || tid.y >= pc.dstSize.y)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(pc.dstSize);
    float2 d = pc.invSrcSize;

    // Jimenez 2014 13-tap overlapping downsample pattern:
    // A . B . C
    // . D . E .
    // F . G . H
    // . I . J .
    // K . L . M
    float3 A = SampleColor(uv + float2(-2.0 * d.x, -2.0 * d.y));
    float3 B = SampleColor(uv + float2( 0.0,       -2.0 * d.y));
    float3 C = SampleColor(uv + float2( 2.0 * d.x, -2.0 * d.y));
    float3 D = SampleColor(uv + float2(-1.0 * d.x, -1.0 * d.y));
    float3 E = SampleColor(uv + float2( 1.0 * d.x, -1.0 * d.y));
    float3 F = SampleColor(uv + float2(-2.0 * d.x,  0.0));
    float3 G = SampleColor(uv);
    float3 H = SampleColor(uv + float2( 2.0 * d.x,  0.0));
    float3 I = SampleColor(uv + float2(-1.0 * d.x,  1.0 * d.y));
    float3 J = SampleColor(uv + float2( 1.0 * d.x,  1.0 * d.y));
    float3 K = SampleColor(uv + float2(-2.0 * d.x,  2.0 * d.y));
    float3 L = SampleColor(uv + float2( 0.0,        2.0 * d.y));
    float3 M = SampleColor(uv + float2( 2.0 * d.x,  2.0 * d.y));

    float3 result;
    if (pc.isFirstMip != 0) {
        // Karis average over the 5 overlapping 2x2 quads eliminates specular firefly flicker.
        float3 g0 = (D + E + I + J) * 0.25;
        float3 g1 = (A + B + F + G) * 0.25;
        float3 g2 = (B + C + G + H) * 0.25;
        float3 g3 = (F + G + K + L) * 0.25;
        float3 g4 = (G + H + L + M) * 0.25;
        float w0 = KarisWeight(g0) * 0.50;
        float w1 = KarisWeight(g1) * 0.125;
        float w2 = KarisWeight(g2) * 0.125;
        float w3 = KarisWeight(g3) * 0.125;
        float w4 = KarisWeight(g4) * 0.125;
        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-5);
    } else {
        result = G * 0.125
               + (A + C + K + M) * 0.03125
               + (B + F + H + L) * 0.0625
               + (D + E + I + J) * 0.125;
    }

    DstTex[tid.xy] = float4(max(result, 0.0), 1.0);
}
