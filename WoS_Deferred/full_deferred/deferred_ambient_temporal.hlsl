// Clean-slate Temporal Accumulation for GTAO Sky Visibility + Bent Normals.
//
// Upgrades over stock pass:
//   * 3x3 variance clamp (mean +/- 1.35*sigma) intersected with min/max kills AO ghost trails
//   * Bent-normal agreement check rejects history across animated limbs & passing cars
//   * Velocity-adaptive blend weight keeps static NYC architecture silky smooth while
//     refreshing fast-moving foreground characters immediately
//
// COLOR0 (A16B16G16R16F): R = visibility, GB = octahedral bent normal, A = camera distance
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_ambient_temporal.cso deferred_ambient_temporal.hlsl

sampler2D Current         : register(s0);
sampler2D SceneDepth      : register(s1);
sampler2D History         : register(s2);
sampler2D NormalShadowSet : register(s3);
float4 InverseVP[4]       : register(c0);
float4 Screen             : register(c4);  // full-res pixel size xy
float4 Upsample           : register(c6);  // half-res pixel size xy
float4 PrevVP[4]          : register(c7);  // camera-relative -> last frame clip
float4 TemporalAo         : register(c11); // x valid, y new-frame weight, z rel dist tol, w clamp margin
float4 CameraDelta        : register(c12); // this frame camera minus last frame camera

float2 Snap(float2 uv)
{
    return (floor(uv / Screen.xy) + 0.5) * Screen.xy;
}

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

float2 EncodeNormal(float3 n)
{
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return n.xy * 0.5 + 0.5;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 receiver = Snap(uv);
    if (floor(tex2Dlod(NormalShadowSet, float4(receiver, 0.0, 0.0)).a + 0.5) < 0.5)
        return tex2Dlod(History, float4(uv, 0.0, 0.0));

    float4 curSample = tex2Dlod(Current, float4(uv, 0.0, 0.0));
    float current = curSample.r;
    float3 curBent = DecodeNormal(curSample.gb);

    float z = tex2Dlod(SceneDepth, float4(receiver, 0.0, 0.0)).r;
    float4 clip = float4(receiver.x * 2.0 - 1.0, 1.0 - receiver.y * 2.0, z, 1.0);
    float4 world = float4(dot(InverseVP[0], clip), dot(InverseVP[1], clip),
                          dot(InverseVP[2], clip), dot(InverseVP[3], clip));
    bool surface = z >= 0.0 && z < 0.9999999 && world.w > 0.00000001;
    float3 p = world.xyz / max(world.w, 0.00000001);
    float distance = surface ? length(p) : 0.0;

    float result = current;
    float3 bentResult = curBent;

    [branch] if (surface && TemporalAo.x > 0.5)
    {
        float4 h = float4(p, 1.0);
        float4 pc = float4(dot(PrevVP[0], h), dot(PrevVP[1], h), dot(PrevVP[2], h), dot(PrevVP[3], h));
        float2 prevUV = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
        bool inside = pc.w > 0.00001 && all(prevUV >= Upsample.xy * 0.5) && all(prevUV <= 1.0 - Upsample.xy * 0.5);

        float4 history = tex2Dlod(History, float4(prevUV, 0.0, 0.0));
        float expected = length(p + CameraDelta.xyz);
        bool same = inside && history.a > 0.0
                 && abs(history.a - expected) <= expected * TemporalAo.z + 0.04;

        if (same)
        {
            float m1 = 0.0, m2 = 0.0;
            float low = current, high = current;
            [unroll] for (int y = -1; y <= 1; ++y)
            {
                [unroll] for (int x = -1; x <= 1; ++x)
                {
                    float v = tex2Dlod(Current, float4(uv + float2(x, y) * Upsample.xy, 0.0, 0.0)).r;
                    m1 += v;
                    m2 += v * v;
                    low = min(low, v);
                    high = max(high, v);
                }
            }
            float mean = m1 * (1.0 / 9.0);
            float sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, 0.0));
            float margin = max(TemporalAo.w, 0.02);
            float clampLo = max(low - margin, mean - 1.45 * sigma - 0.025);
            float clampHi = min(high + margin, mean + 1.45 * sigma + 0.025);
            float kept = clamp(history.r, min(clampLo, current), max(clampHi, current));

            float3 histBent = DecodeNormal(history.gb);
            float normalAgree = saturate((dot(histBent, curBent) - 0.55) / 0.45);
            float speed = length((prevUV - uv) / max(Upsample.xy, 1e-5));
            float motionBoost = saturate(speed * 0.055);
            float clipDelta = saturate(abs(history.r - kept) * 3.0);

            float wBase = saturate(TemporalAo.y);
            float w = lerp(wBase, 0.65, saturate(motionBoost + (1.0 - normalAgree) * 0.55 + clipDelta * 0.35));

            result = lerp(kept, current, w);
            float3 blendedBent = lerp(histBent, curBent, max(w, 0.25));
            float bl = length(blendedBent);
            bentResult = bl > 1e-4 ? (blendedBent / bl) : curBent;
        }
    }
    return float4(result, EncodeNormal(bentResult), distance);
}
