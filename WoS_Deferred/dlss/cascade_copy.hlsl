// Downsamples/copies the INTZ 2x2 CascadeAtlas into an R32F color texture (1024x1024)
// so it can be shared cleanly with the x64 Vulkan 1.3 Compute sidecar (COLOR_BIT).
// Compile: fxc /T ps_3_0 /E main /O3 /Fo cascade_copy.cso cascade_copy.hlsl
sampler2D CascadeAtlas : register(s0);

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float d = tex2Dlod(CascadeAtlas, float4(uv, 0.0, 0.0)).r;
    return float4(d, 0.0, 0.0, 1.0);
}
