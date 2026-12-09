// Clean-slate Native D3D9 TAA present: AMD FidelityFX CAS (Contrast-Adaptive Sharpening).
// Restores crisp brick, asphalt, and suit detail after temporal accumulation
// with automatic per-channel anti-ringing so bright skyscraper silhouettes never halo.
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo taa_present.cso taa_present.hlsl

sampler2D Resolved : register(s0); // point, 16F
sampler2D Source   : register(s1); // point, this frame's display image
float4 Metrics     : register(c8); // 1/w, 1/h, w, h
float4 Present     : register(c11); // sharpen amount [0..1]

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 e = max(tex2Dlod(Resolved, float4(uv, 0, 0)).rgb, 0.0);
    float alpha = tex2Dlod(Source, float4(uv, 0, 0)).a;

    float sharpness = saturate(Present.x);
    if (!(sharpness > 0.001))
        return float4(e, alpha);

    // 3x3 neighbourhood around e:
    //   a b c
    //   d e f
    //   g h i
    float2 px = Metrics.xy;
    float3 a = max(tex2Dlod(Resolved, float4(uv + float2(-px.x, -px.y), 0, 0)).rgb, 0.0);
    float3 b = max(tex2Dlod(Resolved, float4(uv + float2(  0.0, -px.y), 0, 0)).rgb, 0.0);
    float3 c = max(tex2Dlod(Resolved, float4(uv + float2( px.x, -px.y), 0, 0)).rgb, 0.0);
    float3 d = max(tex2Dlod(Resolved, float4(uv + float2(-px.x,   0.0), 0, 0)).rgb, 0.0);
    float3 f = max(tex2Dlod(Resolved, float4(uv + float2( px.x,   0.0), 0, 0)).rgb, 0.0);
    float3 g = max(tex2Dlod(Resolved, float4(uv + float2(-px.x,  px.y), 0, 0)).rgb, 0.0);
    float3 h = max(tex2Dlod(Resolved, float4(uv + float2(  0.0,  px.y), 0, 0)).rgb, 0.0);
    float3 i = max(tex2Dlod(Resolved, float4(uv + float2( px.x,  px.y), 0, 0)).rgb, 0.0);

    // Soft min and max (exact FidelityFX CAS formulation: average of cross and full 3x3).
    float3 mnRGB = min(min(min(d, e), min(f, b)), h);
    float3 mnRGB2 = min(mnRGB, min(min(a, c), min(g, i)));
    mnRGB += mnRGB2;

    float3 mxRGB = max(max(max(d, e), max(f, b)), h);
    float3 mxRGB2 = max(mxRGB, max(max(a, c), max(g, i)));
    mxRGB += mxRGB2;

    // Adaptive sharpening weight: automatically dials back on high-contrast edges
    // to prevent ringing halos on sky/building borders.
    float3 rcpMRGB = 1.0 / max(mxRGB, 1e-4);
    float3 ampRGB = sqrt(saturate(min(mnRGB, 2.0 - mxRGB) * rcpMRGB));

    float peak = -1.0 / lerp(8.0, 5.0, sharpness);
    float3 wRGB = ampRGB * peak;
    float3 rcpWeight = 1.0 / (1.0 + 4.0 * wRGB);

    float3 sharp = saturate(((b + d + f + h) * wRGB + e) * rcpWeight);
    return float4(sharp, alpha);
}
