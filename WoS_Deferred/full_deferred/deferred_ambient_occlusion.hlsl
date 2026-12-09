// Clean-slate Ground-Truth Ambient Occlusion (GTAO) + Top-Down Sky Visibility + Bent Normals.
//
// Upgrades over stock pass:
//   * Spatio-temporal Interleaved Gradient Noise (eliminates 4x4 Bayer grid crawling)
//   * Cubic-biased step spacing (pow(f, 2.35)) concentrates detail in 0.1..1.5m contact crevices
//     (boots, tires, curbs, ledges) while preserving full street-canyon horizon occlusion
//   * Distance-adaptive thin-object relaxation (solid near contact, zero halos behind poles/trees)
//   * Preserves exact register contract (s0..s3, c0..c9, c50..c52) and single-exit HeightVisibility
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_ambient_occlusion.cso deferred_ambient_occlusion.hlsl

sampler2D SceneDepth      : register(s0);
sampler2D NormalShadowSet : register(s1);
sampler2D LinearZ         : register(s2); // 4-level linear depth mipchain (1/2 .. 1/16)
sampler2D SkyHeight       : register(s3);
float4 InverseVP[4]       : register(c0);
float4 Screen             : register(c4); // full-resolution pixel size xy
float4 Ao                 : register(c5); // world radius, strength, maximum camera distance, bias
float4 RayOrigin          : register(c7); // w > 0.5 enables LinearZ mipchain
float4 RayU               : register(c8);
float4 RayV               : register(c9);
float4 HeightMap          : register(c50);
float4 HeightRange        : register(c51);
float4 HeightTexel        : register(c52); // x world units/texel, yz per-frame temporal shift

#define SLICES 3
#define STEPS 12
#define HALF_PI 1.57079633
#define PI 3.14159265
#define HEIGHT_RAYS 8
#define HEIGHT_STEPS 8

bool Position(float2 uv, float z, out float3 p)
{
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    float4 world = float4(dot(InverseVP[0], clip), dot(InverseVP[1], clip),
                          dot(InverseVP[2], clip), dot(InverseVP[3], clip));
    p = world.xyz / max(world.w, 0.00000001);
    return z >= 0.0 && z < 0.9999999 && world.w > 0.00000001;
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

float FastAcos(float x)
{
    return acos(clamp(x, -1.0, 1.0));
}

float Arc(float h, float g, float cosG, float sinG)
{
    return -cos(2.0 * h - g) + cosG + 2.0 * h * sinG;
}

// Spatio-temporal Interleaved Gradient Noise (replaces rigid 4x4 Bayer grid).
float AoIGN(float2 cell, float shift)
{
    float2 q = cell + shift * 5.588238;
    return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715))));
}

bool HeightAt(float3 q, out float h)
{
    float2 uv = float2(q.x * HeightMap.x + HeightMap.y, q.z * HeightMap.z + HeightMap.w);
    h = 0.0;
    if (!all(uv > 0.001) || !all(uv < 0.999)) return false;
    h = HeightRange.x - tex2Dlod(SkyHeight, float4(uv, 0.0, 0.0)).r * HeightRange.y;
    return true;
}

// Single-exit height-map sky visibility (preserves fxc loop codegen safety).
float HeightVisibility(float3 p, float3 n, float rotation, float jitter)
{
    float texel = max(HeightTexel.x, 0.01);
    float3 probe = p + n * max(0.5, 3.0 * texel);
    float h0 = 0.0;
    bool mapped = HeightRange.z > 0.5 && HeightAt(probe, h0);
    float overhangMargin = max(1.0, 4.0 * texel);
    float cover = mapped ? smoothstep(overhangMargin, overhangMargin + 2.0, h0 - probe.y) : 1.0;

    float spread = max(0.75, 4.0 * texel);
    [branch] if (mapped && n.y > 0.5)
    {
        float sum = cover * 2.0;
        float h1 = 0.0, h2 = 0.0, h3 = 0.0, h4 = 0.0;
        if (HeightAt(probe + float3( spread, 0.0, 0.0), h1)) sum += smoothstep(overhangMargin, overhangMargin + 2.0, h1 - probe.y);
        if (HeightAt(probe + float3(-spread, 0.0, 0.0), h2)) sum += smoothstep(overhangMargin, overhangMargin + 2.0, h2 - probe.y);
        if (HeightAt(probe + float3(0.0, 0.0,  spread), h3)) sum += smoothstep(overhangMargin, overhangMargin + 2.0, h3 - probe.y);
        if (HeightAt(probe + float3(0.0, 0.0, -spread), h4)) sum += smoothstep(overhangMargin, overhangMargin + 2.0, h4 - probe.y);
        cover = sum * (1.0 / 6.0);
    }
    float mapWeight = mapped ? (1.0 - smoothstep(0.35, 0.85, cover)) : 0.0;

    float3 helper = abs(n.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(helper, n));
    float3 bitangent = cross(n, tangent);
    float3 origin = p + n * max(0.3, 2.0 * texel);
    float len = max(HeightRange.w, 1.0);
    float minDist = min(max(1.5, 4.0 * texel), len * 0.25);
    float marchLen = max(len - minDist, 0.5);
    float bias = max(0.2, texel);
    float open = 0.0;
    [branch] if (mapWeight > 0.001)
    {
        [loop]
        for (int r = 0; r < HEIGHT_RAYS; ++r)
        {
            float a = ((float)r + rotation) / (float)HEIGHT_RAYS;
            float c = frac((float)r * 0.618034 + jitter);
            float radial = sqrt(c);
            float sn, cs; sincos(a * 6.28318531, sn, cs);
            float3 dir = tangent * (cs * radial) + bitangent * (sn * radial) + n * sqrt(max(1.0 - c, 0.0));
            float blocked = 0.0;
            bool inside = true;
            [loop]
            for (int k = 0; k < HEIGHT_STEPS; ++k)
            {
                float f = ((float)k + jitter) / (float)HEIGHT_STEPS;
                float3 q = origin + dir * (minDist + marchLen * f * f);
                float h = 0.0;
                inside = inside && HeightAt(q, h);
                if (inside && blocked < 0.5 && q.y < h - bias) blocked = 1.0;
            }
            open += 1.0 - blocked;
        }
    }
    return lerp(1.0, open / (float)HEIGHT_RAYS, mapWeight);
}

float2 Snap(float2 uv)
{
    return (floor(uv / Screen.xy) + 0.5) * Screen.xy;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    uv = Snap(uv);
    float4 ns = tex2Dlod(NormalShadowSet, float4(uv, 0.0, 0.0));
    if (floor(ns.a + 0.5) < 0.5) return float4(1.0, 0.5, 0.5, 0.0);

    float3 n = DecodeNormal(ns.xy);
    float2 encN = EncodeNormal(n);
    float3 p;
    float centre = tex2Dlod(SceneDepth, float4(uv, 0.0, 0.0)).r;
    if (!Position(uv, centre, p)) return float4(1.0, encN, 0.0);
    float distance = length(p);
    float maxDistance = max(Ao.z, 0.01);
    if (distance > maxDistance) return float4(1.0, encN, 0.0);
    float3 v = -p / max(distance, 0.00001);

    float3 stepX, stepY;
    Position(uv + float2(Screen.x, 0.0), centre, stepX);
    Position(uv + float2(0.0, Screen.y), centre, stepY);
    float2 pixelScale = max(float2(length(stepX - p), length(stepY - p)), 0.00001);

    float radius = max(Ao.x, 0.01);
    float2 uvRadius = min(Screen.xy * radius / pixelScale, 1.0);
    bool screenReach = max(uvRadius.x / Screen.x, uvRadius.y / Screen.y) >= 2.0;

    float2 cell = floor(uv / (Screen.xy * 2.0));
    float rotation = frac(AoIGN(cell, HeightTexel.y * 16.0));
    float jitter   = frac(AoIGN(cell.yx + float2(19.0, 7.0), HeightTexel.z * 16.0));
    // Slight grazing-angle bias prevents flat floor self-occlusion while keeping corners tight.
    float ndv = saturate(dot(n, v));
    float bias = max(Ao.w, 0.0) * lerp(0.085, 0.045, ndv);

    float visible = 0.0, open = 0.0;
    float3 bentAccum = 0.0;
    bool useLinearZ = RayOrigin.w > 0.5;

    [loop]
    for (int s = 0; s < SLICES && screenReach; ++s)
    {
        float phi = ((float)s + rotation) * (PI / (float)SLICES);
        float2 d; sincos(phi, d.y, d.x);
        float2 direction = d * uvRadius;

        float3 along;
        Position(uv + direction * 0.05, centre, along);
        float3 t = along - p;
        t -= v * dot(t, v);
        float tLen = length(t);
        if (tLen < 0.0000001) continue;
        t /= tLen;
        float3 axis = cross(v, t);
        float3 np = n - axis * dot(n, axis);
        float npLen = length(np);
        if (npLen < 0.0001) continue;
        float cosG = saturate(dot(np, v) / npLen);
        float g = (dot(np, t) >= 0.0 ? 1.0 : -1.0) * FastAcos(cosG);
        float sinG = sin(g);

        float lowPositive = cos(g + HALF_PI);
        float lowNegative = cos(g - HALF_PI);
        float horizonPositive = lowPositive;
        float horizonNegative = lowNegative;

        [loop]
        for (int k = 0; k < STEPS; ++k)
        {
            float f = ((float)k + jitter) / (float)STEPS;
            // Cubic-biased spacing packs high-resolution samples in the 0.1..1.5m
            // micro-contact zone while still covering the full canyon radius.
            float radialFrac = f * f * sqrt(f);
            float2 offset = direction * radialFrac;
            float2 minimum = abs(d) * Screen.xy * 1.5;
            offset = sign(d) * max(abs(offset), minimum);
            float stepPixels = length(offset / Screen.xy);
            float mip = clamp(floor(log2(max(stepPixels, 1.0) * 0.25)), 0.0, 3.0);

            for (int side = 0; side < 2; ++side)
            {
                float2 rawUV = side == 0 ? uv + offset : uv - offset;
                if (!all(rawUV >= Screen.xy * 0.5) || !all(rawUV <= 1.0 - Screen.xy * 0.5)) continue;
                float3 q;
                if (useLinearZ)
                {
                    float linZ = tex2Dlod(LinearZ, float4(rawUV, 0.0, mip)).r;
                    if (linZ <= 0.0) continue;
                    q = (RayOrigin.xyz + rawUV.x * RayU.xyz + rawUV.y * RayV.xyz) * linZ;
                }
                else
                {
                    float2 tapUV = Snap(rawUV);
                    if (!Position(tapUV, tex2Dlod(SceneDepth, float4(tapUV, 0.0, 0.0)).r, q)) continue;
                }
                float3 delta = q - p;
                float len = length(delta);
                if (len < 0.0001) continue;
                float c = dot(delta / len, v) - bias;
                float normDist = len / radius;
                // Smooth squared falloff avoids ring edges; tight near relaxation
                // keeps boots/tires/curbs firmly grounded without distant pole halos.
                float fade = saturate((1.0 - normDist) / 0.42);
                fade *= fade;
                float relax = lerp(0.03, 0.14, smoothstep(0.18, 0.78, normDist));

                if (side == 0)
                {
                    float value = lerp(lowPositive, c, fade);
                    horizonPositive = value > horizonPositive ? value : lerp(horizonPositive, value, relax);
                }
                else
                {
                    float value = lerp(lowNegative, c, fade);
                    horizonNegative = value > horizonNegative ? value : lerp(horizonNegative, value, relax);
                }
            }
        }

        float hPositive = g + min(FastAcos(horizonPositive) - g, HALF_PI);
        float hNegative = g + max(-FastAcos(horizonNegative) - g, -HALF_PI);
        float sliceVis = Arc(hPositive, g, cosG, sinG) + Arc(hNegative, g, cosG, sinG);
        visible += npLen * sliceVis;
        open += npLen * (Arc(g + HALF_PI, g, cosG, sinG) + Arc(g - HALF_PI, g, cosG, sinG));

        float hMid = 0.5 * (hPositive + hNegative);
        float snM, csM; sincos(hMid, snM, csM);
        bentAccum += (v * csM + t * snM) * (npLen * max(sliceVis, 0.0));
    }

    float visibility = open > 0.0001 ? saturate(visible / open) : 1.0;
    visibility = min(visibility, HeightVisibility(p, n, rotation, jitter));

    // Gentle contrast curve deepens micro-contact crevices without crushing open alleys.
    visibility = pow(saturate(visibility), 1.12);

    float distFade = smoothstep(maxDistance * 0.78, maxDistance, distance);
    visibility = lerp(visibility, 1.0, distFade);
    visibility = 1.0 - saturate(Ao.y) * (1.0 - visibility);

    float bentLen = length(bentAccum);
    float3 bentNormal = bentLen > 0.0001 ? (bentAccum / bentLen) : n;
    bentNormal = normalize(lerp(bentNormal, n, distFade));
    return float4(visibility, EncodeNormal(bentNormal), 0.0);
}
