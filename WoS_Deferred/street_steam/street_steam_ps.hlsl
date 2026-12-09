// Clean-slate Manhattan Street Steam for Spider-Man: Web of Shadows.
//
// Upgrades over stock pass:
//   * Smooth S-curve depth intersection (zero flat-quad seams against streets & walls)
//   * Subtle edge translucency & soft core scattering so manhole steam looks airy
//     and volumetric under sunlight and streetlamps rather than milky grey billboards
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo street_steam_ps.cso street_steam_ps.hlsl

sampler2D Smoke : register(s0); // fx_smk_light, sRGB read
sampler2D Depth : register(s1); // scene INTZ
float4 Inv[4]   : register(c0); // clip -> camera-relative world
float4 Screen   : register(c4); // 1/width, 1/height, soft range m, near fade per m
float4 Light    : register(c5); // linear HDR light on steam
float4 Forward  : register(c6); // view direction

float4 main(float4 data : TEXCOORD0, float grey : TEXCOORD1, float2 vpos : VPOS) : COLOR0
{
    float4 smoke = tex2D(Smoke, data.xy);
    float2 uv = (vpos + 0.5) * Screen.xy;
    float z = tex2Dlod(Depth, float4(uv, 0, 0)).r;

    float4 q = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, min(z, 0.99999), 1.0);
    float4 hit = float4(dot(Inv[0], q), dot(Inv[1], q), dot(Inv[2], q), dot(Inv[3], q));
    float scene = z >= 0.99999 ? 1e7 : dot(hit.xyz / max(hit.w, 1e-8), Forward.xyz);

    // Smooth S-curve soft intersection eliminates sharp ground/facade cutting seams.
    float softRaw = saturate((scene - data.w) / max(Screen.z, 0.05));
    float soft = softRaw * softRaw * (3.0 - 2.0 * softRaw);
    float nearFade = smoothstep(0.0, 1.0, saturate(data.w * Screen.w - 1.0));

    // Gentle wispy edge taper keeps outer sprite edges silky instead of blocky.
    float wispAlpha = pow(saturate(smoke.a), 1.15);
    float a = saturate(wispAlpha * data.z * soft * nearFade);

    // Subtle internal translucency contrast: brighter wisps at thinner edges, softer core.
    float edgeLift = lerp(1.12, 0.92, saturate(smoke.a));
    float3 col = smoke.rgb * (grey * edgeLift) * Light.rgb;
    return float4(col * a, 1.0 - a);
}
