// Half-resolution linear depth mip 0 for GTAO (D3DFMT_R32F).
// Stores Z_lin = 1 / dot(InverseVP[3], clip) at the snapped full-res texel
// center, or 0 for sky / invalid depth.
// Compile: fxc /T ps_3_0 /E main /O3
sampler2D SceneDepth : register(s0);
float4 InverseVP[4] : register(c0);
float4 Screen : register(c4); // full-resolution pixel size xy

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 snapped = (floor(uv / Screen.xy) + 0.5) * Screen.xy;
    float z = tex2Dlod(SceneDepth, float4(snapped, 0.0, 0.0)).r;
    if (!(z >= 0.0 && z < 0.9999999))
        return 0.0;
    float4 clip = float4(snapped.x * 2.0 - 1.0, 1.0 - snapped.y * 2.0, z, 1.0);
    float w = dot(InverseVP[3], clip);
    if (w <= 0.00000001)
        return 0.0;
    return (1.0 / w).xxxx;
}
