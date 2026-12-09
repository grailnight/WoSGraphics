// Clean-slate Temporal Reprojection for Volumetric Sun & Lamp Shafts.
//
// Upgrades over stock pass:
//   * Karis perceptual luminance compression during 3x3 variance clipping & blend
//     eliminates bright flickering speckles on streetlamp halos & sunbeam edges
//   * 3x3 variance AABB (mean +/- 1.35*sigma) intersected with min/max + velocity
//     adaptation keeps shafts ultra-smooth while eliminating trails during web-swinging
//
// COLOR0 (A16B16G16R16F): RGB = accumulated shafts, A = current ray distance
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_volumetric_temporal.cso deferred_volumetric_temporal.hlsl

sampler2D Current    : register(s0);
sampler2D History    : register(s1);
sampler2D SceneDepth : register(s4);
float4 InverseVP[4]  : register(c0);
float4 PrevVP[4]     : register(c4);  // camera-relative -> last frame clip
float4 TemporalVol   : register(c8);  // x valid, y new-frame weight, z rel depth tol, w clamp margin
float4 CameraDelta   : register(c9);  // this frame camera minus last frame camera
float4 HalfScreen    : register(c10); // xy half-res pixel size

float VolLuma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 KarisFwd(float3 c)
{
    c = max(c, 0.0);
    return c / (1.0 + VolLuma(c));
}

float3 KarisInv(float3 c)
{
    c = max(c, 0.0);
    return c / max(1.0 - VolLuma(c), 0.02);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 cur = tex2Dlod(Current, float4(uv, 0.0, 0.0));
    float3 curRgb = max(cur.rgb, 0.0);
    float3 result = curRgb;

    [branch] if (TemporalVol.x > 0.5)
    {
        float depth = tex2Dlod(SceneDepth, float4(uv, 0.0, 0.0)).r;
        float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
        float4 world = float4(dot(InverseVP[0], clip), dot(InverseVP[1], clip),
                              dot(InverseVP[2], clip), dot(InverseVP[3], clip));
        bool sky = abs(world.w) < 1e-8;
        bool validPos = !sky;
        float3 p = 0.0;

        if (sky)
        {
            clip.z = 0.5;
            world = float4(dot(InverseVP[0], clip), dot(InverseVP[1], clip),
                           dot(InverseVP[2], clip), dot(InverseVP[3], clip));
            if (abs(world.w) >= 1e-8)
            {
                p = normalize(world.xyz / world.w) * 1e5;
                validPos = true;
            }
        }
        else
        {
            p = world.xyz / world.w;
        }

        if (validPos)
        {
            float4 h = float4(p, 1.0);
            float4 pc = float4(dot(PrevVP[0], h), dot(PrevVP[1], h),
                               dot(PrevVP[2], h), dot(PrevVP[3], h));
            float2 prevUV = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
            bool inside = pc.w > 1e-5
                       && all(prevUV >= HalfScreen.xy * 0.5)
                       && all(prevUV <= 1.0 - HalfScreen.xy * 0.5);

            if (inside)
            {
                float4 hist = tex2Dlod(History, float4(prevUV, 0.0, 0.0));
                float expected = sky ? 1e5 : length(p + CameraDelta.xyz);
                bool same = hist.a > 0.0
                         && abs(hist.a - expected) <= expected * TemporalVol.z + 0.45;

                if (same)
                {
                    float3 curK = KarisFwd(curRgb);
                    float3 histK = KarisFwd(hist.rgb);

                    float3 m1 = 0.0, m2 = 0.0;
                    float3 low = curK, high = curK;
                    [unroll] for (int y = -1; y <= 1; ++y)
                    {
                        [unroll] for (int x = -1; x <= 1; ++x)
                        {
                            float3 s = KarisFwd(tex2Dlod(Current, float4(uv + float2(x, y) * HalfScreen.xy, 0.0, 0.0)).rgb);
                            m1 += s;
                            m2 += s * s;
                            low = min(low, s);
                            high = max(high, s);
                        }
                    }

                    float3 mean = m1 * (1.0 / 9.0);
                    float3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, 0.0));
                    float margin = max(TemporalVol.w * 0.5, 0.012);
                    float3 aabbLo = min(max(low - margin, mean - 1.35 * sigma - 0.01), curK);
                    float3 aabbHi = max(min(high + margin, mean + 1.35 * sigma + 0.01), curK);
                    float3 keptK = clamp(histK, max(aabbLo, 0.0), aabbHi);

                    float speed = length((prevUV - uv) / max(HalfScreen.xy, 1e-5));
                    float clipPenalty = saturate(VolLuma(abs(histK - keptK)) * 6.0);
                    float w = lerp(saturate(TemporalVol.y), 0.60, saturate(speed * 0.045 + clipPenalty * 0.4));

                    result = KarisInv(lerp(keptK, curK, w));
                }
            }
        }
    }
    return float4(max(result, 0.0), cur.a);
}
