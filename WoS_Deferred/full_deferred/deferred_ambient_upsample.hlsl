// Clean-slate Edge-Preserving Gaussian Bilateral Upsample for GTAO + Bent Normals.
//
// Upgrades over stock pass:
//   * Exponential Gaussian depth kernel + tighter silhouette slope tolerance
//     eliminates dark AO halo bleed around Spider-Man and thin roof ledges
//   * Sharper normal agreement (pow(facing, 6)) preserves razor-clean 90-degree
//     building creases and curb edges
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_ambient_upsample.cso deferred_ambient_upsample.hlsl

sampler2D Occlusion       : register(s0);
sampler2D SceneDepth      : register(s1);
sampler2D NormalShadowSet : register(s2);
float4 InverseVP[4]       : register(c0);
float4 Screen             : register(c4); // full-res pixel size xy
float4 Upsample           : register(c6); // half-res pixel size xy, relative depth tolerance

float DepthKey(float2 uv, float z)
{
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    return 1.0 / max(dot(InverseVP[3], clip), 0.000000001);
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
    float depth = tex2Dlod(SceneDepth, float4(uv, 0.0, 0.0)).r;
    float key = DepthKey(uv, depth);
    float slope = fwidth(key);

    float4 ns = tex2Dlod(NormalShadowSet, float4(uv, 0.0, 0.0));
    if (floor(ns.a + 0.5) < 0.5) return float4(1.0, 0.5, 0.5, 1.0);
    float3 normal = DecodeNormal(ns.xy);
    float2 encNormal = EncodeNormal(normal);
    if (!(depth >= 0.0 && depth < 0.9999999)) return float4(1.0, encNormal, 1.0);

    // Tighter silhouette tolerance stops AO from bleeding across Spider-Man's outline.
    float tolerance = max(key * max(Upsample.z, 0.0) + slope * 3.5, key * 0.003);
    float invTol = 1.0 / max(tolerance, 1e-5);

    float2 grid = uv / Upsample.xy - 0.5;
    float2 fraction = frac(grid);
    float2 base = floor(grid);

    float occluded = 0.0, total = 0.0, reachable = 0.0;
    float3 bentAccum = 0.0;

    [loop]
    for (int i = 0; i < 16; ++i)
    {
        float row = floor((float)i * 0.25);
        float2 xy = float2((float)i - row * 4.0, row) - 1.0; // -1..2
        float2 tapUV = clamp((base + xy + 0.5) * Upsample.xy, Upsample.xy * 0.5, 1.0 - Upsample.xy * 0.5);

        float2 diff = xy - fraction;
        float spatial = exp(-dot(diff, diff) * 0.42);

        float tapDepth = tex2Dlod(SceneDepth, float4(tapUV, 0.0, 0.0)).r;
        float dz = tapDepth < 0.9999999 ? abs(DepthKey(tapUV, tapDepth) - key) * invTol : 100.0;
        float depthW = exp(-dz * dz * 1.85);

        float4 tapNs = tex2Dlod(NormalShadowSet, float4(tapUV, 0.0, 0.0));
        float facing = floor(tapNs.a + 0.5) < 0.5 ? 0.0 : saturate(dot(normal, DecodeNormal(tapNs.xy)));
        float f2 = facing * facing;
        float normalW = f2 * f2 * f2; // cos^6 keeps 90-deg creases crisp

        float weight = spatial * depthW * normalW;
        float4 occ = tex2Dlod(Occlusion, float4(tapUV, 0.0, 0.0));
        occluded += (1.0 - occ.r) * weight;
        bentAccum += DecodeNormal(occ.gb) * weight;
        total += weight;
        reachable += spatial;
    }

    if (total <= 0.0001) return float4(1.0, encNormal, 1.0);
    float confidence = saturate(total / max(reachable * 0.30, 0.0001));
    confidence *= confidence;
    float ao = saturate(1.0 - (occluded / total) * confidence);

    float bentLen = length(bentAccum);
    float3 bent = bentLen > 0.0001 ? (bentAccum / bentLen) : normal;
    bent = normalize(lerp(normal, bent, confidence));
    return float4(ao, EncodeNormal(bent), 1.0);
}
