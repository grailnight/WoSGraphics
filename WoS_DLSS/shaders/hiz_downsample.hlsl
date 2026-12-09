// Vulkan 1.3 Compute Shader: 2-pass LDS Hi-Z Min/Max Depth Pyramid builder.
// Pass 0 (srcIsRaw == 1): reads R32F depth and writes RG32F (min, max) at 1/2 res.
// Pass 1+ (srcIsRaw == 0): reads RG32F Hi-Z mip and writes RG32F (min, max) at 1/2 res.
// Uses 16x16 workgroups with groupshared LDS for coalesced reduction.
[[vk::binding(0, 0)]] Texture2D<float4> SrcDepth;
[[vk::binding(1, 0)]] RWTexture2D<float2> DstHiZ;

struct PushConstants {
    uint2 srcSize;
    uint2 dstSize;
    uint srcIsRaw;
};
[[vk::push_constant]] PushConstants pc;

groupshared float2 sharedMinMax[16][16];

float2 ReadSrc(uint2 coord) {
    uint2 c = min(coord, pc.srcSize - 1);
    float4 v = SrcDepth.Load(int3(c, 0));
    return pc.srcIsRaw ? float2(v.r, v.r) : v.rg;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint3 ltid : SV_GroupThreadID) {
    uint2 base = tid.xy * 2;
    float2 d0 = ReadSrc(base + uint2(0, 0));
    float2 d1 = ReadSrc(base + uint2(1, 0));
    float2 d2 = ReadSrc(base + uint2(0, 1));
    float2 d3 = ReadSrc(base + uint2(1, 1));

    float minD = min(min(d0.x, d1.x), min(d2.x, d3.x));
    float maxD = max(max(d0.y, d1.y), max(d2.y, d3.y));
    sharedMinMax[ltid.y][ltid.x] = float2(minD, maxD);
    GroupMemoryBarrierWithGroupSync();

    if (tid.x < pc.dstSize.x && tid.y < pc.dstSize.y) {
        DstHiZ[tid.xy] = sharedMinMax[ltid.y][ltid.x];
    }
}
