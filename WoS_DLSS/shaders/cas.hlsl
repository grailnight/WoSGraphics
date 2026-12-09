// Vulkan 1.3 Compute Shader: Unified Cinematic Post-Process
// Runs right after DLSS evaluate + 5-mip Karis Bloom on the x64 Vulkan sidecar:
//   1. Anti-ringing FidelityFX-style Contrast Adaptive Sharpening
//   2. Exact IEC linear-space Shadowed 3D Froxel volumetric composite
//   3. Energy-conserving physically-based 5-mip Karis Bloom composite with soft roll-off
//   4. Triangular-PDF Interleaved Gradient Noise micro-dither (eliminates 8-bit sky banding)
[[vk::binding(0, 0)]] Texture2D<float4> SrcColor;
[[vk::binding(1, 0)]] RWTexture2D<float4> DstColor;
[[vk::binding(2, 0)]] Texture2D<float> SrcDepth;
[[vk::binding(3, 0)]] Texture3D<float4> FroxelIntegrated;
[[vk::binding(4, 0)]] Texture2D<float4> BloomTex;
[[vk::binding(5, 0)]] SamplerState LinearClamp;

cbuffer PostParams : register(b6) {
    float4 InverseVP[4];
    float4 Params;      // x = casStrength, y = froxelStrength, z = nearPlane, w = maxDistance
    float4 BloomParams; // x = bloomStrength, y = frameIndex, zw = reserved
    uint4  Sizes;       // xy = outputSize, zw = renderSize
};

float3 SrgbToLinearExact(float3 c) {
    c = max(c, 0.0);
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return lerp(lo, hi, step(0.04045, c));
}

float3 LinearToSrgbExact(float3 c) {
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

// Soft filmic shoulder roll-off so bright bloom + volumetric shafts never hard-clip hues.
float3 SoftHighlightClamp(float3 lin) {
    float peak = max(lin.r, max(lin.g, lin.b));
    if (peak <= 0.88) return lin;
    float mapped = 0.88 + (1.0 - 0.88) * (1.0 - exp(-(peak - 0.88) / 0.35));
    return lin * (mapped / max(peak, 1e-5));
}

float3 MicroDither(uint2 pixel) {
    float2 p = float2(pixel) + BloomParams.y * 5.588238;
    float n1 = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
    float n2 = frac(52.9829189 * frac(dot(p + float2(17.0, 31.0), float2(0.06711056, 0.00583715))));
    float tri = (n1 + n2 - 1.0) * (0.5 / 255.0);
    return tri.xxx;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= Sizes.x || tid.y >= Sizes.y)
        return;

    int2 p = int2(tid.xy);
    int2 maxP = int2(Sizes.xy) - 1;
    float4 center = SrcColor.Load(int3(p, 0));
    float3 e = max(center.rgb, 0.0);

    float3 outRgb = e;
    if (Params.x > 0.001) {
        float3 b = max(SrcColor.Load(int3(clamp(p + int2( 0, -1), 0, maxP), 0)).rgb, 0.0);
        float3 d = max(SrcColor.Load(int3(clamp(p + int2(-1,  0), 0, maxP), 0)).rgb, 0.0);
        float3 f = max(SrcColor.Load(int3(clamp(p + int2( 1,  0), 0, maxP), 0)).rgb, 0.0);
        float3 h = max(SrcColor.Load(int3(clamp(p + int2( 0,  1), 0, maxP), 0)).rgb, 0.0);

        float3 mn = min(min(min(d, e), min(f, b)), h);
        float3 mx = max(max(max(d, e), max(f, b)), h);
        float3 rcpMx = rcp(max(mx, 1e-4));
        float3 amp = sqrt(saturate(min(mn, 2.0 - mx) * rcpMx));
        float contrast = max(mx.r - mn.r, max(mx.g - mn.g, mx.b - mn.b));
        float antiRing = 1.0 - 0.45 * smoothstep(0.35, 0.85, contrast);
        float peak = -1.0 / lerp(8.5, 5.0, saturate(Params.x) * antiRing);
        float3 w = amp * peak;
        float3 rcpW = rcp(1.0 + 4.0 * w);
        float3 sharpened = (b * w + d * w + f * w + h * w + e) * rcpW;
        outRgb = clamp(sharpened, mn * 0.92, mx * 1.06);
    }

    float2 uv = (float2(tid.xy) + 0.5) / float2(Sizes.xy);
    bool doFroxel = Params.y > 0.001;
    bool doBloom = BloomParams.x > 0.001;

    if (doFroxel || doBloom) {
        float3 lin = SrgbToLinearExact(outRgb);

        if (doFroxel) {
            uint2 depthCoord = min(uint2(uv * float2(Sizes.zw)), Sizes.zw - 1);
            float z = SrcDepth.Load(int3(depthCoord, 0));
            float nearDist = max(Params.z, 1.0);
            float farDist = max(Params.w, 60.0);
            float dist = farDist;
            if (z >= 0.0 && z < 0.99999) {
                float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
                float4 world = float4(
                    dot(InverseVP[0], clip),
                    dot(InverseVP[1], clip),
                    dot(InverseVP[2], clip),
                    dot(InverseVP[3], clip)
                );
                if (abs(world.w) > 1e-6)
                    dist = min(length(world.xyz / world.w), farDist);
            }
            float sliceT = saturate(log(max(dist, nearDist) / nearDist) / log(farDist / nearDist));
            float4 fog = FroxelIntegrated.SampleLevel(LinearClamp, float3(uv, sliceT), 0.0);
            float fStr = saturate(Params.y);
            lin = lin * lerp(1.0, fog.a, fStr) + fog.rgb * fStr;
        }

        if (doBloom) {
            float3 bloom = max(BloomTex.SampleLevel(LinearClamp, uv, 0.0).rgb, 0.0);
            // Energy-conserving optical glow blend (subtle, filmic, zero washout).
            float bStr = clamp(BloomParams.x, 0.0, 1.5) * 0.24;
            lin = lerp(lin, lin + bloom, 1.0 - exp(-bStr * 2.0)) * (1.0 - bStr * 0.08) + bloom * (bStr * 0.45);
        }

        outRgb = LinearToSrgbExact(SoftHighlightClamp(lin));
    }

    outRgb = saturate(outRgb + MicroDither(tid.xy));
    DstColor[tid.xy] = float4(outRgb, center.a);
}
