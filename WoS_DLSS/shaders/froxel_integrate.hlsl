// Vulkan 1.3 Compute Shader: 3D Froxel Front-to-Back Energy-Conserving Integration
// Integrates 64 Z-slices in registers per (x,y) column with multi-scattering ambient lift.
[[vk::binding(0, 0)]] Texture3D<float4> FroxelRaw;
[[vk::binding(1, 0)]] RWTexture3D<float4> FroxelIntegrated;

cbuffer FroxelParams : register(b2) {
    float4 InverseVP[4];
    float4 PrevVP[4];
    float4 SunDir;
    float4 SunColor;
    float4 FogParams;
    float4 FogColor;
    float4 CascadeRow[12];
    float4 CascadeRange;
    float4 ShadowParams;
    float4 TemporalParams;
    uint4  GridSize;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= GridSize.x || tid.y >= GridSize.y)
        return;

    float nearDist = max(float(GridSize.w) * 0.001, 1.0);
    float farDist = max(FogParams.w, 60.0);
    float ratio = farDist / nearDist;

    float3 accumScatter = 0.0;
    float transmittance = 1.0;
    float prevDist = nearDist;

    for (uint z = 0; z < GridSize.z; ++z) {
        float t1 = float(z + 1) / float(GridSize.z);
        float nextDist = nearDist * pow(ratio, t1);
        float sliceThickness = max(nextDist - prevDist, 0.01);
        prevDist = nextDist;

        float4 cell = FroxelRaw.Load(int4(tid.xy, z, 0));
        float3 S = max(cell.rgb, 0.0);
        float sigma = max(cell.a, 0.0);
        float sliceTrans = exp(-sigma * sliceThickness);

        float3 sliceScatter = (sigma > 1e-5) ? (S * (1.0 - sliceTrans) / sigma) : (S * sliceThickness);
        float multiScatterBoost = 1.0 + 0.18 * (1.0 - transmittance);
        accumScatter += transmittance * sliceScatter * multiScatterBoost;
        transmittance *= sliceTrans;

        FroxelIntegrated[uint3(tid.xy, z)] = float4(accumScatter, transmittance);
    }
}
