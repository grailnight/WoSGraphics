// Native D3D9 5-Mip HDR Bloom — Downsample pass (Jorge Jimenez 2014 / Call of Duty).
//
// Calibrated for Web of Shadows raw linear HDR SceneHDR values:
//   * Effective threshold = Params.x * 3.8 so sunlit concrete & Spider-Man's suit stay
//     crisp and bloom-free, while true specular glints, sun, streetlamps, headlights,
//     and neon bloom softly.
//   * Energy-normalized gain compensates for the 5-level additive pyramid sum so
//     strength=0.65 yields a subtle, realistic cinematic glow.
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo bloom_down.cso bloom_down.hlsl

sampler2D Src    : register(s0); // linear clamp
float4 TexelSize : register(c0); // 1/srcW, 1/srcH, 0, 0
float4 Params    : register(c1); // x = ui threshold, y = knee, z = isFirstMip (0/1), w = strength

float Luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 Prefilter(float3 c)
{
    c = clamp(max(c, 0.0), 0.0, 24.0);
    // Luminance-based threshold protects vivid red/blue suits while catching night streetlamps,
    // headlights, traffic lights, sun glints, and bright emissive windows cleanly.
    float br = Luma(c);
    float threshold = max(Params.x, 0.0) * 2.25;
    float knee = max(threshold * 0.45, 0.20);
    float soft = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 1e-5);
    float contrib = max(soft, br - threshold) / max(br, 1e-5);
    return c * saturate(contrib) * (max(Params.w, 0.0) * 0.14);
}

float3 KarisAverage(float3 a, float3 b, float3 c, float3 d)
{
    float wa = 1.0 / (1.0 + Luma(a));
    float wb = 1.0 / (1.0 + Luma(b));
    float wc = 1.0 / (1.0 + Luma(c));
    float wd = 1.0 / (1.0 + Luma(d));
    return (a * wa + b * wb + c * wc + d * wd) / max(wa + wb + wc + wd, 1e-5);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 t = TexelSize.xy;

    float3 a = max(tex2Dlod(Src, float4(uv + float2(-2.0, -2.0) * t, 0, 0)).rgb, 0.0);
    float3 b = max(tex2Dlod(Src, float4(uv + float2( 0.0, -2.0) * t, 0, 0)).rgb, 0.0);
    float3 c = max(tex2Dlod(Src, float4(uv + float2( 2.0, -2.0) * t, 0, 0)).rgb, 0.0);

    float3 d = max(tex2Dlod(Src, float4(uv + float2(-1.0, -1.0) * t, 0, 0)).rgb, 0.0);
    float3 e = max(tex2Dlod(Src, float4(uv + float2( 1.0, -1.0) * t, 0, 0)).rgb, 0.0);

    float3 f = max(tex2Dlod(Src, float4(uv + float2(-2.0,  0.0) * t, 0, 0)).rgb, 0.0);
    float3 g = max(tex2Dlod(Src, float4(uv,                         0, 0)).rgb, 0.0);
    float3 h = max(tex2Dlod(Src, float4(uv + float2( 2.0,  0.0) * t, 0, 0)).rgb, 0.0);

    float3 i = max(tex2Dlod(Src, float4(uv + float2(-1.0,  1.0) * t, 0, 0)).rgb, 0.0);
    float3 j = max(tex2Dlod(Src, float4(uv + float2( 1.0,  1.0) * t, 0, 0)).rgb, 0.0);

    float3 k = max(tex2Dlod(Src, float4(uv + float2(-2.0,  2.0) * t, 0, 0)).rgb, 0.0);
    float3 l = max(tex2Dlod(Src, float4(uv + float2( 0.0,  2.0) * t, 0, 0)).rgb, 0.0);
    float3 m = max(tex2Dlod(Src, float4(uv + float2( 2.0,  2.0) * t, 0, 0)).rgb, 0.0);

    float3 result;
    if (Params.z > 0.5)
    {
        a = Prefilter(a); b = Prefilter(b); c = Prefilter(c);
        d = Prefilter(d); e = Prefilter(e);
        f = Prefilter(f); g = Prefilter(g); h = Prefilter(h);
        i = Prefilter(i); j = Prefilter(j);
        k = Prefilter(k); l = Prefilter(l); m = Prefilter(m);

        float3 g0 = KarisAverage(d, e, i, j) * 0.500;
        float3 g1 = KarisAverage(a, b, f, g) * 0.125;
        float3 g2 = KarisAverage(b, c, g, h) * 0.125;
        float3 g3 = KarisAverage(f, g, k, l) * 0.125;
        float3 g4 = KarisAverage(g, h, l, m) * 0.125;
        result = g0 + g1 + g2 + g3 + g4;
    }
    else
    {
        result  = (d + e + i + j) * 0.125;
        result += (a + b + f + g) * 0.03125;
        result += (b + c + g + h) * 0.03125;
        result += (f + g + k + l) * 0.03125;
        result += (g + h + l + m) * 0.03125;
    }

    return float4(max(result, 0.0), 1.0);
}
