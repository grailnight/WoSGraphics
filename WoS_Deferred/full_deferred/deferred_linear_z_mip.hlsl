// 2x2 downsample for the Linear-Z mipchain (D3DFMT_R32F).
// Averages valid non-sky depths in the 2x2 source footprint; returns 0 if all
// four source texels are sky.
// Compile: fxc /T ps_3_0 /E main /O3
sampler2D PrevMip : register(s0);
// xy = source mip texel size, z = source mip index, w = reserved
float4 MipInfo : register(c4);

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 halfStep = MipInfo.xy * 0.5;
    float mip = MipInfo.z;
    float d0 = tex2Dlod(PrevMip, float4(uv + float2(-halfStep.x, -halfStep.y), 0.0, mip)).r;
    float d1 = tex2Dlod(PrevMip, float4(uv + float2( halfStep.x, -halfStep.y), 0.0, mip)).r;
    float d2 = tex2Dlod(PrevMip, float4(uv + float2(-halfStep.x,  halfStep.y), 0.0, mip)).r;
    float d3 = tex2Dlod(PrevMip, float4(uv + float2( halfStep.x,  halfStep.y), 0.0, mip)).r;
    float w0 = d0 > 0.0 ? 1.0 : 0.0;
    float w1 = d1 > 0.0 ? 1.0 : 0.0;
    float w2 = d2 > 0.0 ? 1.0 : 0.0;
    float w3 = d3 > 0.0 ? 1.0 : 0.0;
    float wSum = w0 + w1 + w2 + w3;
    float result = wSum > 0.5 ? (d0 * w0 + d1 * w1 + d2 * w2 + d3 * w3) / wSum : 0.0;
    return result.xxxx;
}
