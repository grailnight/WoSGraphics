// Post-resolve rain puddle screen-space reflections.
//
// Runs AFTER deferred_resolve + Sky IBL so puddles reflect the finished lit HDR
// scene (buildings, street lamps, AND open sky/clouds) instead of the unlit
// pre-resolve residual. Non-puddle pixels are clipped early so resolvedSurface
// keeps its exact pixels untouched.
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_rain_ssr.cso deferred_rain_ssr.hlsl
sampler2D LitScene : register(s0);
sampler2D NormalShadowSet : register(s1);
sampler2D DiffuseFog : register(s2);
sampler2D SceneDepth : register(s4);
sampler2D LightSets : register(s5);

float4 InverseVP[4] : register(c0);
float4 Screen : register(c4);
float4 ForwardVP[4] : register(c7);
#include "wet_surface.hlsl"

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2 - 1;
    float3 n = float3(f, 1 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0 ? -t : t, n.y >= 0 ? -t : t);
    return normalize(n);
}

float RainSceneW(float2 uv, float z)
{
    float4 ndc = float4(uv.x * 2 - 1, 1 - uv.y * 2, z, 1);
    float w = dot(InverseVP[3], ndc);
    return w > 1e-8 ? 1.0 / w : 0.0;
}

float EdgeFade(float2 uv)
{
    float2 edge = min(uv, 1.0 - uv);
    return saturate(min(edge.x, edge.y) * 12.0);
}

// Marches the reflected ray in camera-relative world space using linear view-W
// depth tests, temporal jitter, 4-step binary refinement, and sky fallback.
float4 TraceRainSSR(float3 position, float3 n, float3 v)
{
    float3 ray = reflect(-v, n);
    ray.y = abs(ray.y);
    ray = normalize(ray);
    float3 start = position + n * 0.08;
    float jitter = RainHash(position.xz * 19.3 + RainOrigin.w * 7.13);
    float previous = -1.0, prevDist = 0.0;
    bool hasSky = false;
    float2 skyUv = 0.0;
    [loop] for (int i = 0; i < 24; ++i)
    {
        float t = (i + jitter) / 24.0;
        float dist = 0.15 + t * t * RainReflection.z;
        float3 q = start + ray * dist;
        float4 q4 = float4(q, 1);
        float4 c = float4(dot(ForwardVP[0], q4), dot(ForwardVP[1], q4),
                          dot(ForwardVP[2], q4), dot(ForwardVP[3], q4));
        if (c.w <= 0.001) break;
        float2 uv = float2(c.x, -c.y) / c.w * 0.5 + 0.5;
        if (any(uv <= 0.0) || any(uv >= 1.0) || c.z / c.w <= 0.0 || c.z / c.w >= 1.0) break;
        float z = tex2Dlod(SceneDepth, float4(uv, 0, 0)).r;
        if (z >= 0.99999)
        {
            hasSky = true;
            skyUv = uv;
            previous = -1.0;
            prevDist = dist;
            continue;
        }
        float sw = RainSceneW(uv, z);
        if (sw <= 0.0) { previous = -1.0; prevDist = dist; continue; }
        float gap = c.w - sw;
        float thickness = max(RainReflection.w, c.w * 0.025) + (dist - prevDist) * 1.25;
        if (i > 0 && previous <= 0.0 && gap > 0.0 && gap < thickness)
        {
            float lo = prevDist, hi = dist;
            [loop] for (int k = 0; k < 4; ++k)
            {
                float mid = 0.5 * (lo + hi);
                float4 mq = float4(start + ray * mid, 1);
                float4 mc = float4(dot(ForwardVP[0], mq), dot(ForwardVP[1], mq),
                                   dot(ForwardVP[2], mq), dot(ForwardVP[3], mq));
                float2 muv = saturate(float2(mc.x, -mc.y) / max(mc.w, 1e-5) * 0.5 + 0.5);
                float mw = RainSceneW(muv, tex2Dlod(SceneDepth, float4(muv, 0, 0)).r);
                if (mw > 0.0 && mc.w - mw > 0.0) hi = mid; else lo = mid;
            }
            float4 hq = float4(start + ray * hi, 1);
            float4 hc = float4(dot(ForwardVP[0], hq), dot(ForwardVP[1], hq),
                               dot(ForwardVP[2], hq), dot(ForwardVP[3], hq));
            float2 huv = saturate(float2(hc.x, -hc.y) / max(hc.w, 1e-5) * 0.5 + 0.5);
            float confidence = EdgeFade(huv) * (1.0 - t) * saturate(1.0 - gap / thickness);
            return float4(clamp(tex2Dlod(LitScene, float4(huv, 0, 0)).rgb, 0.0, 64.0), confidence);
        }
        previous = gap;
        prevDist = dist;
    }
    if (hasSky)
    {
        return float4(clamp(tex2Dlod(LitScene, float4(skyUv, 0, 0)).rgb, 0.0, 64.0), EdgeFade(skyUv));
    }
    return 0;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 ns = tex2D(NormalShadowSet, uv);
    float id = floor(ns.a + 0.5);
    clip(id - 0.5);
    clip(Screen.z - 0.5 - id);

    float rainClass = tex2Dlod(LightSets, float4(31.5 / 32.0, (id + 0.5) / Screen.z, 0, 0)).x;
    clip(rainClass - 0.5);

    float depth = tex2D(SceneDepth, uv).r;
    float4 p = float4(uv.x * 2 - 1, 1 - uv.y * 2, depth, 1);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    clip(abs(world.w) - 1e-8);
    float3 position = world.xyz / world.w;
    float3 n = DecodeNormal(ns.xy);
    float2 rain = RainMask(position + RainOrigin.xyz, n, rainClass);
    clip(rain.y - 0.001);

    float3 v = -position * rsqrt(max(dot(position, position), 1e-12));
    n = RainNormal(position + RainOrigin.xyz, n, rain.y);
    float4 reflection = TraceRainSSR(position, n, v);
    clip(reflection.a - 0.001);

    float3 base = tex2Dlod(LitScene, float4(uv, 0, 0)).rgb;
    float fog = saturate(tex2D(DiffuseFog, uv).a);
    float fresnel = 0.02 + 0.98 * pow(1.0 - saturate(dot(n, v)), 5.0);
    float amount = saturate(rain.y * fresnel * RainReflection.y * reflection.a) * fog;
    return float4(lerp(base, reflection.rgb, amount), 1.0);
}
