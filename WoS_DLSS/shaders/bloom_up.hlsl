// Vulkan 1.3 Compute Shader: Jimenez 2014 9-Tap Progressive Tent Bloom Upsample
// Smoothly accumulates lower mip into current mip with zero ringing or blocky halos.
[[vk::binding(0, 0)]] Texture2D<float4> LowResTex;
[[vk::binding(1, 0)]] RWTexture2D<float4> HighResTex;
[[vk::binding(2, 0)]] SamplerState LinearClamp;

struct PushConstants {
    uint2 dstSize;
    float2 invLowSize;
    float filterRadius;
};
[[vk::push_constant]] PushConstants pc;

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dstSize.x || tid.y >= pc.dstSize.y)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(pc.dstSize);
    float2 d = pc.invLowSize * pc.filterRadius;

    float3 sum = 0.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2(-d.x, -d.y), 0.0).rgb * 1.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2( 0.0, -d.y), 0.0).rgb * 2.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2( d.x, -d.y), 0.0).rgb * 1.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2(-d.x,  0.0), 0.0).rgb * 2.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv,                       0.0).rgb * 4.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2( d.x,  0.0), 0.0).rgb * 2.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2(-d.x,  d.y), 0.0).rgb * 1.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2( 0.0,  d.y), 0.0).rgb * 2.0;
    sum += LowResTex.SampleLevel(LinearClamp, uv + float2( d.x,  d.y), 0.0).rgb * 1.0;

    float3 prev = max(HighResTex[tid.xy].rgb, 0.0);
    HighResTex[tid.xy] = float4(prev + sum * (1.0 / 16.0), 1.0);
}
