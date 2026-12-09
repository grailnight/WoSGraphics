// Clean-slate Post-Scene Full-City, Skyscraper Glass, Car & Puddle SSR.
//
// Runs ONCE PER FRAME at the native bloom composite (right next to WosWaterSSR),
// AFTER all deferred batches, fallback draws (buildings, trees, traffic lights, cars,
// Spider-Man), and the skybox have finished rendering into SceneHDR!
//
// Active in BOTH dry weather (skyscraper glass windows, glossy cars, chrome, symbiote)
// and rain (adds mirror puddles & damp wet asphalt on top).
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_rain_ssr.cso deferred_rain_ssr.hlsl

sampler2D SceneHDR    : register(s0); // 4-level linear mipchain
sampler2D SceneDepth  : register(s1); // complete INTZ depth
sampler2D CitySsrMask : register(s2); // persistent mask from deferred_ssr_mask.cso

float4 InvVP[4] : register(c0); // camera-relative inverse VP rows
float4 Geometry : register(c4); // invSize.xy, maxRayDistance, frameIndex
float4 Params   : register(c5); // ssrStrength, thickness, puddleF0, reserved
float4 VP[4]    : register(c6); // camera-relative forward VP rows

#define STEPS 36
#define REFINE 5

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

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

float Noise(float2 pixel)
{
    float2 q = pixel + Geometry.w * 5.588238;
    return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715))));
}

float EdgeFade(float2 uv)
{
    float2 edge = min(uv, 1.0 - uv);
    return saturate(min(edge.x, edge.y) * 12.0);
}

float4 main(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR0
{
    float4 mask = tex2Dlod(CitySsrMask, float4(uv, 0.0, 0.0));
    clip(mask.a - 0.001);
    clip(abs(mask.b) - 0.005);

    float z = RawDepth(uv);
    clip(0.999999 - z);
    float4 clipPos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float4 world = float4(dot(InvVP[0], clipPos), dot(InvVP[1], clipPos),
                          dot(InvVP[2], clipPos), dot(InvVP[3], clipPos));
    clip(world.w - 1e-8);
    float3 p = world.xyz / world.w;
    float distance = length(p);

    // Reject pixels covered by later fallback draws (Spider-Man, autumn trees, props).
    clip(0.35 + distance * 0.025 - abs(mask.a - distance));

    float3 n = DecodeNormal(mask.rg);
    float3 v = -p / max(distance, 1e-5);
    float nv = saturate(dot(n, v));

    // Decode surface material class from signed mask.b:
    //   +0.50..+1.00 = rain puddle
    //   +0.01..+0.49 = damp wet road
    //   -1.00..-0.76 = skyscraper architectural glass
    //   -0.75..-0.01 = glossy cars / metal / tile / symbiote
    bool isPuddle  = mask.b > 0.50;
    bool isWetRoad = mask.b > 0.0 && !isPuddle;
    bool isGlass   = mask.b <= -0.755;

    float glossStrength = isPuddle  ? saturate((mask.b - 0.50) * 2.0)
                        : isWetRoad ? saturate(mask.b * 2.0)
                        : isGlass   ? saturate((-mask.b - 0.755) / 0.245 * 0.65 + 0.35)
                        : saturate(-mask.b);

    float roughness  = isPuddle  ? lerp(0.055, 0.010, glossStrength)
                     : isGlass   ? 0.055
                     : isWetRoad ? 0.24
                     : 0.055;
    float f0         = isPuddle  ? max(Params.z, 0.22)
                     : isGlass   ? 0.14
                     : isWetRoad ? 0.07
                     : 0.20;
    float fresnelExp = isPuddle  ? 2.8
                     : isGlass   ? 3.8
                     : 3.0;

    float3 r = reflect(-v, n);
    if (isPuddle || isWetRoad) r.y = max(abs(r.y), 0.015);
    r = normalize(r);

    float rayLength = max(Geometry.z, 260.0);
    float3 origin = p + n * (0.04 + distance * 0.0018);
    float jitter = Noise(pixel);

    float previousT = 0.0, hitT = 0.0;
    float2 hitUV = 0.0, skyUV = 0.0;
    bool hit = false, sky = false, done = false;

    [loop]
    for (int s = 0; s < STEPS && !done; ++s)
    {
        float fraction = ((float)s + jitter) / (float)STEPS;
        float t = rayLength * fraction * fraction + 0.08;
        float stepLength = t - previousT;
        float4 c = Project(origin + r * t);
        if (!(c.w > 0.001)) { done = true; continue; }
        float2 at = ScreenUV(c);
        if (!Inside(at)) { done = true; continue; }

        float sz = RawDepth(at);
        if (sz >= 0.999999)
        {
            sky = true;
            skyUV = at;
            previousT = t;
            continue;
        }
        float sw = SceneW(at, sz);
        float gap = c.w - sw;
        float thickness = max(Params.y, c.w * 0.04) + stepLength * 2.2;
        if (sw > 0.0 && gap > 0.0 && gap < thickness)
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

    float4 source = tex2Dlod(SceneHDR, float4(uv, 0.0, 0.0));
    float3 reflection = source.rgb;
    float confidence = 0.0;

    if (hit)
    {
        float mip = clamp(roughness * (hitT / max(rayLength * 0.16, 1.0)) * 3.0 + (roughness > 0.15 ? 0.65 : 0.0), 0.0, 3.0);
        reflection = tex2Dlod(SceneHDR, float4(hitUV, 0.0, mip)).rgb;
        float reach = 1.0 - smoothstep(0.68, 1.0, hitT / rayLength);
        confidence = EdgeFade(hitUV) * reach;
    }
    else if (sky)
    {
        float skyMip = isPuddle ? 0.35 : (isGlass ? 0.45 : (isWetRoad ? 1.2 : 0.55));
        reflection = tex2Dlod(SceneHDR, float4(skyUV, 0.0, skyMip)).rgb;
        confidence = EdgeFade(skyUV) * (isPuddle || isWetRoad ? 0.85 : 0.72);
    }
    clip(confidence - 0.002);

    reflection = clamp(reflection, 0.0, 48.0);
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - nv, fresnelExp);

    // Skyscrapers stay reflective much farther down the avenue than street puddles.
    float distFade = isGlass
        ? (1.0 - smoothstep(220.0, 420.0, distance))
        : (1.0 - smoothstep(160.0, 280.0, distance));

    // Preserve glowing lit skyscraper windows at night so SSR reflects over dark glass
    // without erasing warm interior apartment/office lights!
    float srcLuma = dot(max(source.rgb, 0.0), float3(0.2126, 0.7152, 0.0722));
    float litWindowProtect = isGlass ? (1.0 - smoothstep(0.45, 1.6, srcLuma) * 0.65) : 1.0;

    float amount = saturate(glossStrength * fresnel * max(Params.x, 0.0) * confidence * distFade * litWindowProtect);
    return float4(lerp(source.rgb, reflection, amount), source.a);
}
