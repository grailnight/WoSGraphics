// Clean-slate Native D3D9 TAA resolve:
//   * 3x3 nearest-depth velocity dilation (crisp foreground silhouettes)
//   * 5-tap Catmull-Rom bicubic history sampling
//   * Rounded cross+box YCoCg variance clipping (minimal ghosting during web-swinging)
//   * Karis 2014 reversible luma-weighted temporal blend (zero wet-road specular shimmer)
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo taa_resolve.cso taa_resolve.hlsl

sampler2D Current    : register(s0); // point
sampler2D SceneDepth : register(s1); // point, INTZ
sampler2D History    : register(s2); // linear, 16F
float4 InvVP[4]      : register(c0); // clip -> camera-relative world, rows
float4 PrevVP[4]     : register(c4); // camera-relative world -> previous clip, rows
float4 Metrics       : register(c8); // 1/w, 1/h, w, h
float4 Jitter        : register(c9); // current jitter in clip xy, history valid
float4 Blend         : register(c10); // feedback min, feedback max, clip gamma, debug view

float3 ToYCoCg(float3 c)
{
    return float3(dot(c, float3(0.25, 0.5, 0.25)),
                  dot(c, float3(0.5,  0.0, -0.5)),
                  dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 FromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float Luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// Karis reversible tonemap compresses bright specular highlights during temporal blend.
float3 KarisForward(float3 c)
{
    return c / (1.0 + max(Luma(c), 0.0));
}

float3 KarisInverse(float3 c)
{
    return c / max(1.0 - max(Luma(c), 0.0), 1e-4);
}

float3 HistoryCatmullRom(float2 uv)
{
    float2 position = uv * Metrics.zw;
    float2 centre = floor(position - 0.5) + 0.5;
    float2 f = position - centre;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 t0  = (centre - 1.0) * Metrics.xy;
    float2 t3  = (centre + 2.0) * Metrics.xy;
    float2 t12 = (centre + w2 / w12) * Metrics.xy;

    float3 sum = 0.0;
    float weight = 0.0;
    float w;
    w = w12.x * w0.y;  sum += tex2Dlod(History, float4(t12.x, t0.y,  0, 0)).rgb * w; weight += w;
    w = w0.x  * w12.y; sum += tex2Dlod(History, float4(t0.x,  t12.y, 0, 0)).rgb * w; weight += w;
    w = w12.x * w12.y; sum += tex2Dlod(History, float4(t12.x, t12.y, 0, 0)).rgb * w; weight += w;
    w = w3.x  * w12.y; sum += tex2Dlod(History, float4(t3.x,  t12.y, 0, 0)).rgb * w; weight += w;
    w = w12.x * w3.y;  sum += tex2Dlod(History, float4(t12.x, t3.y,  0, 0)).rgb * w; weight += w;
    return max(sum / max(weight, 0.0001), 0.0);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float3 centre = max(tex2Dlod(Current, float4(uv, 0, 0)).rgb, 0.0);

    float3 m1 = 0.0, m2 = 0.0;
    float3 boxLo = 1e5, boxHi = -1e5;
    float3 crossLo = 1e5, crossHi = -1e5;
    float nearest = 2.0;
    float2 nearestOffset = 0.0;

    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y) * Metrics.xy;
            float3 rgb = max(tex2Dlod(Current, float4(uv + offset, 0, 0)).rgb, 0.0);
            float3 c = ToYCoCg(rgb);
            m1 += c;
            m2 += c * c;
            boxLo = min(boxLo, c);
            boxHi = max(boxHi, c);
            if (x == 0 || y == 0)
            {
                crossLo = min(crossLo, c);
                crossHi = max(crossHi, c);
            }
            float z = tex2Dlod(SceneDepth, float4(uv + offset, 0, 0)).r;
            if (z < nearest)
            {
                nearest = z;
                nearestOffset = offset;
            }
        }
    }

    if (Jitter.z < 0.5)
        return float4(centre, 1.0);

    // Reconstruct pixel motion from dilated foreground depth.
    float2 tapUV = uv + nearestOffset;
    float2 ndc = float2(tapUV.x * 2.0 - 1.0, 1.0 - tapUV.y * 2.0) - Jitter.xy;
    float4 clip = float4(ndc, min(nearest, 0.9999999), 1.0);
    float4 world = float4(dot(InvVP[0], clip), dot(InvVP[1], clip), dot(InvVP[2], clip), dot(InvVP[3], clip));
    if (!(abs(world.w) > 1e-12))
        return float4(centre, 1.0);
    float4 p = float4(world.xyz / world.w, 1.0);
    float4 previous = float4(dot(PrevVP[0], p), dot(PrevVP[1], p), dot(PrevVP[2], p), dot(PrevVP[3], p));
    if (!(previous.w > 1e-8))
        return float4(centre, 1.0);

    float2 previousNdc = previous.xy / previous.w;
    float2 previousUV = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    float2 currentUV  = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    float2 velocity   = previousUV - currentUV;
    float2 historyUV  = uv + velocity;

    if (Blend.w > 0.5 && Blend.w < 1.5)
        return float4(saturate(abs(velocity * Metrics.zw) * 0.25), 0.0, 1.0);

    if (any(historyUV < 0.0) || any(historyUV > 1.0))
        return float4(Blend.w > 1.5 ? float3(1.0, 0.0, 0.0) : centre, 1.0);

    float3 historyRgb = HistoryCatmullRom(historyUV);
    float3 history = ToYCoCg(historyRgb);
    if (Blend.w > 2.5 && Blend.w < 3.5)
        return float4(historyRgb, 1.0);

    // Rounded 3x3 + cross 5-tap hull intersected with variance AABB (Playdead/UE4 style).
    float3 roundedLo = 0.5 * (boxLo + crossLo);
    float3 roundedHi = 0.5 * (boxHi + crossHi);

    float3 mean  = m1 / 9.0;
    float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    float3 centreYCoCg = ToYCoCg(centre);

    float3 aabbLo = min(max(roundedLo, mean - Blend.z * sigma), centreYCoCg);
    float3 aabbHi = max(min(roundedHi, mean + Blend.z * sigma), centreYCoCg);
    float3 boxCentre = 0.5 * (aabbLo + aabbHi);
    float3 extent = max(0.5 * (aabbHi - aabbLo), 0.5 / 255.0);

    float3 fromCentre = history - boxCentre;
    float3 units = abs(fromCentre / extent);
    float outside = max(units.x, max(units.y, units.z));
    if (outside > 1.0)
        history = boxCentre + fromCentre / outside;

    float3 clippedHistoryRgb = max(FromYCoCg(history), 0.0);

    // Velocity & strong-clip dampening keeps swinging Spider-Man crisp without ghosting.
    float speed = length(velocity * Metrics.zw);
    float clipPenalty = saturate((outside - 1.0) * 0.25);
    float feedback = lerp(Blend.y, Blend.x, saturate(speed / 28.0 + clipPenalty * 0.35));

    if (Blend.w > 1.5)
        return float4(feedback.xxx, 1.0);

    // Karis reversible luma-weighted blend eliminates specular shimmer.
    float3 curW  = KarisForward(centre);
    float3 histW = KarisForward(clippedHistoryRgb);
    float3 result = KarisInverse(lerp(curW, histW, feedback));
    return float4(max(result, 0.0), 1.0);
}
