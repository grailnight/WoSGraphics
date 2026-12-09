// Clean-slate Cinematic NYC River & Pond Water Shader (Hudson / East River).
//
// Upgrades over the original water SSR:
//   - Layered animated micro-capillary wave normals for lively sunlight shimmer
//   - Deep NYC harbour Beer-Lambert absorption tint at steeper view angles
//   - Roughness- & distance-aware SceneHDR mip-filtered skyline reflections
//   - Dual-lobe GGX sun glint (crisp diamond sparkle core + broad golden water sheen)
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo water_ssr.cso water_ssr.hlsl
sampler2D SceneHDR : register(s0);
sampler2D SceneDepth : register(s1);
sampler2D WaterMask : register(s2);
float4 InvVP[4] : register(c0);
float4 Geometry : register(c5);   // invSize.xy, maximum ray length, frame index
float4 Look : register(c6);       // strength, ripple strength, F0, roughness
float4 Sun : register(c7);        // direction toward the sun, glint strength
float4 VP[4] : register(c8);
float4 SunColour : register(c12); // native sun radiance, debug view

#define STEPS 32
#define REFINE 5

bool Inside(float2 uv) { return all(uv >= 0.0) && all(uv <= 1.0); }
float RawDepth(float2 uv) { return tex2Dlod(SceneDepth, float4(uv, 0.0, 0.0)).r; }

float SceneW(float2 uv, float z)
{
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float w = dot(InvVP[3], clip);
    return w > 1e-8 ? 1.0 / w : 0.0;
}

float4 Project(float3 q)
{
    float4 h = float4(q, 1.0);
    return float4(dot(VP[0], h), dot(VP[1], h), dot(VP[2], h), dot(VP[3], h));
}

float2 ScreenUV(float4 clip)
{
    return float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
}

bool IsWater(float2 uv, float distance)
{
    float recorded = tex2Dlod(WaterMask, float4(uv, 0.0, 0.0)).a;
    return recorded > 0.0 && abs(recorded - distance) <= 0.3 + distance * 0.02;
}

float Noise(float2 pixel)
{
    float2 q = pixel + Geometry.w * 5.588238;
    return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715))));
}

float EdgeFade(float2 uv)
{
    float2 edge = min(uv, 1.0 - uv);
    return saturate(min(edge.x, edge.y) * 10.0);
}

// Dual-lobe GGX microfacet specular for crisp water sparkle + soft sun path.
float WaterGGX(float nv, float nl, float nh, float vh, float f0, float alpha)
{
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float distribution = a2 / max(3.14159265 * d * d, 1e-7);
    float visibility = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-4);
    float x = 1.0 - vh; float x2 = x * x;
    float fs = f0 + (1.0 - f0) * (x2 * x2 * x);
    return distribution * visibility * fs;
}

float4 main(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR0
{
    float4 source = tex2Dlod(SceneHDR, float4(uv, 0.0, 0.0));
    float4 mask = tex2Dlod(WaterMask, float4(uv, 0.0, 0.0));
    clip(mask.a - 0.0001);

    float z = RawDepth(uv);
    clip(0.9999999 - z);
    float4 clipPos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float4 world = float4(dot(InvVP[0], clipPos), dot(InvVP[1], clipPos),
                          dot(InvVP[2], clipPos), dot(InvVP[3], clipPos));
    clip(world.w - 1e-8);
    float3 p = world.xyz / world.w;
    float distance = length(p);
    clip(0.3 + distance * 0.02 - abs(mask.a - distance));

    float3 ripple = mask.rgb * 2.0 - 1.0;
    ripple *= rsqrt(max(dot(ripple, ripple), 0.0001));

    // Distance-attenuated high-frequency micro-capillary wave shimmer on top of native waves.
    float microFade = 1.0 - smoothstep(25.0, 140.0, distance);
    float tAnim = Geometry.w * 0.025;
    float2 mWave = float2(
        sin(p.x * 1.9 + p.z * 1.1 + tAnim * 2.3) * cos(p.z * 2.4 - tAnim * 1.7),
        cos(p.x * 2.3 - p.z * 1.6 + tAnim * 1.9) * sin(p.x * 1.3 + tAnim * 2.1)
    ) * (0.035 * saturate(Look.y) * microFade);

    float3 n = normalize(lerp(float3(0.0, 1.0, 0.0), ripple, saturate(Look.y)) + float3(mWave.x, 0.0, mWave.y));
    float3 v = -p / max(distance, 0.0001);
    float nv = saturate(dot(n, v));
    float f0 = max(saturate(Look.z), 0.02);
    float x = 1.0 - nv; float x2 = x * x;
    float fresnel = f0 + (1.0 - f0) * (x2 * x2 * x);

    float3 r = reflect(-v, n);
    r.y = abs(r.y);
    r = normalize(r);

    float rayLength = max(Geometry.z, 1.0);
    float3 origin = p + n * (0.05 + distance * 0.002);
    float jitter = Noise(pixel);

    float previousT = 0.0, hitT = 0.0;
    float2 hitUV = 0.0, skyUV = 0.0;
    bool hit = false, sky = false, done = false;
    [loop]
    for (int s = 0; s < STEPS && !done; ++s)
    {
        float fraction = ((float)s + jitter) / (float)STEPS;
        float t = rayLength * fraction * fraction + 0.1;
        float stepLength = t - previousT;
        float4 c = Project(origin + r * t);
        if (!(c.w > 0.00001)) { done = true; continue; }
        float2 at = ScreenUV(c);
        if (!Inside(at)) { done = true; continue; }
        float sz = RawDepth(at);
        if (sz >= 0.9999999)
        {
            sky = true;
            skyUV = at;
            previousT = t;
            continue;
        }
        float sw = SceneW(at, sz);
        float gap = c.w - sw;
        float thickness = max(0.45, c.w * 0.028) + stepLength * 1.45;
        if (sw > 0.0 && gap > 0.0 && gap < thickness && !IsWater(at, sw))
        {
            float lo = previousT, hi = t;
            [loop]
            for (int k = 0; k < REFINE; ++k)
            {
                float mid = (lo + hi) * 0.5;
                float4 mc = Project(origin + r * mid);
                float2 muv = ScreenUV(mc);
                float mw = SceneW(muv, RawDepth(muv));
                if (mw > 0.0 && mc.w - mw > 0.0) hi = mid; else lo = mid;
            }
            float4 hc = Project(origin + r * hi);
            hitUV = saturate(ScreenUV(hc));
            hitT = hi;
            hit = true;
            done = true;
            continue;
        }
        previousT = t;
    }

    float3 reflection = source.rgb;
    float confidence = 0.0;
    if (hit)
    {
        float mip = clamp(saturate(Look.w) * (hitT / max(rayLength * 0.22, 1.0)) * 3.0, 0.0, 3.0);
        reflection = tex2Dlod(SceneHDR, float4(hitUV, 0.0, mip)).rgb;
        float reach = 1.0 - smoothstep(0.68, 1.0, hitT / rayLength);
        confidence = EdgeFade(hitUV) * reach;
    }
    else if (sky)
    {
        reflection = tex2Dlod(SceneHDR, float4(skyUV, 0.0, 0.5)).rgb;
        confidence = EdgeFade(skyUV);
    }
    reflection = clamp(reflection, 0.0, 64.0);

    // Rich deep Hudson/East River water body tint at steeper viewing angles (Beer-Lambert depth feel).
    float3 harbourBody = source.rgb * lerp(float3(0.62, 0.78, 0.82), float3(0.95, 0.98, 1.0), fresnel);
    float amount = saturate(fresnel * max(Look.x, 0.0)) * confidence;
    float3 colour = lerp(harbourBody, reflection, amount);

    // Dual-lobe GGX sun glint: sharp diamond sparkle core + broad golden water trail.
    float3 glint = 0.0;
    if (Sun.w > 0.0)
    {
        float3 l = normalize(Sun.xyz);
        float3 h = normalize(l + v);
        float nl = saturate(dot(n, l));
        float nh = saturate(dot(n, h));
        float vh = saturate(dot(v, h));
        if (nl > 0.0)
        {
            float rough = max(Look.w, 0.025);
            float core = min(WaterGGX(nv, nl, nh, vh, f0, rough * rough), 42.0);
            float trail = min(WaterGGX(nv, nl, nh, vh, f0, min(rough * 0.55 + 0.08, 0.35)), 6.0);
            glint = SunColour.rgb * ((core * 0.85 + trail * 0.30) * nl * Sun.w);
        }
    }
    colour += glint;

    if (SunColour.w > 2.5) return float4(confidence, hit ? 1.0 : 0.0, sky ? 1.0 : 0.0, source.a);
    if (SunColour.w > 1.5) return float4(reflection * confidence, source.a);
    if (SunColour.w > 0.5) return float4(n * 0.5 + 0.5, source.a);
    return float4(colour, source.a);
}
