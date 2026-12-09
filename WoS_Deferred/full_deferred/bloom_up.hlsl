// Native D3D9 5-Mip HDR Bloom — Progressive 9-tap Tent Upsample + Multi-Mip Anamorphic Flares.
// Rendered with additive blending (ONE, ONE) directly onto the next finer mip level.
//
// On coarse pyramid levels (Anamorphic.x > 0), blends a silky 7-tap wide horizontal Gaussian
// anamorphic streak onto bright HDR light cores (streetlamps, headlights, traffic lights, sun
// glints) — zero double-vision ghosting because it lives inside the multi-mip pyramid!
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo bloom_up.cso bloom_up.hlsl

sampler2D Src     : register(s0); // linear clamp
float4 TexelSize  : register(c0); // 1/srcW, 1/srcH, filterRadius, weight
float4 Anamorphic : register(c1); // x = streak strength (0 on mip0, >0 on coarse mips), y = horiz stretch, z = streak threshold

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 r = TexelSize.xy * max(TexelSize.z, 1.0);

    float3 s0 = tex2Dlod(Src, float4(uv + float2(-r.x, -r.y), 0, 0)).rgb;
    float3 s1 = tex2Dlod(Src, float4(uv + float2( 0.0, -r.y), 0, 0)).rgb * 2.0;
    float3 s2 = tex2Dlod(Src, float4(uv + float2( r.x, -r.y), 0, 0)).rgb;

    float3 s3 = tex2Dlod(Src, float4(uv + float2(-r.x,  0.0), 0, 0)).rgb * 2.0;
    float3 s4 = tex2Dlod(Src, float4(uv,                      0, 0)).rgb * 4.0;
    float3 s5 = tex2Dlod(Src, float4(uv + float2( r.x,  0.0), 0, 0)).rgb * 2.0;

    float3 s6 = tex2Dlod(Src, float4(uv + float2(-r.x,  r.y), 0, 0)).rgb;
    float3 s7 = tex2Dlod(Src, float4(uv + float2( 0.0,  r.y), 0, 0)).rgb * 2.0;
    float3 s8 = tex2Dlod(Src, float4(uv + float2( r.x,  r.y), 0, 0)).rgb;

    float3 tent = (s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8) * (1.0 / 16.0);

    // Smooth horizontal anamorphic cinema lens streak on coarse pyramid levels.
    if (Anamorphic.x > 0.005)
    {
        float hx = TexelSize.x * max(Anamorphic.y, 2.0);
        float3 c0 = max(tex2Dlod(Src, float4(uv, 0, 0)).rgb, 0.0);
        float3 c1 = max(tex2Dlod(Src, float4(uv + float2(-1.0 * hx, 0.0), 0, 0)).rgb, 0.0)
                  + max(tex2Dlod(Src, float4(uv + float2( 1.0 * hx, 0.0), 0, 0)).rgb, 0.0);
        float3 c2 = max(tex2Dlod(Src, float4(uv + float2(-2.0 * hx, 0.0), 0, 0)).rgb, 0.0)
                  + max(tex2Dlod(Src, float4(uv + float2( 2.0 * hx, 0.0), 0, 0)).rgb, 0.0);
        float3 c3 = max(tex2Dlod(Src, float4(uv + float2(-3.0 * hx, 0.0), 0, 0)).rgb, 0.0)
                  + max(tex2Dlod(Src, float4(uv + float2( 3.0 * hx, 0.0), 0, 0)).rgb, 0.0);

        float3 streak = c0 * 0.24 + c1 * 0.20 + c2 * 0.12 + c3 * 0.06;
        // Subtle cinema optical coating tint (warm core + slight cool-cyan anamorphic wings).
        float3 wingTint = lerp(float3(1.04, 1.00, 0.96), float3(0.86, 0.98, 1.18), 0.35);
        tent += max(streak - Anamorphic.z, 0.0) * wingTint * Anamorphic.x;
    }

    return float4(max(tent, 0.0) * TexelSize.w, 1.0);
}
