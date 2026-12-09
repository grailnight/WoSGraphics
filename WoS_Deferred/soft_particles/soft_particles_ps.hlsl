// Clean-slate Soft EFX Particles with Smooth Hermite S-Curve Intersection.
// Eliminates hard depth-intersection seams on explosions, webs, sparks, and symbiote smoke.
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo soft_particles_ps.cso soft_particles_ps.hlsl

sampler2D Diffuse    : register(s0);
sampler2D SceneDepth : register(s1);

float4 Screen : register(c0); // xy = 1 / target size; 1 / view depth = z * Screen.z + Screen.w
float4 Soft   : register(c1); // x = range (m), y = extra range per metre, z = strength
float4 Mode   : register(c2); // x = scale colour, y = colour towards white, z = scale alpha

float4 main(float4 color : COLOR0, float2 uv : TEXCOORD0, float depth : TEXCOORD1, float2 pixel : VPOS) : COLOR0
{
    float4 c = tex2D(Diffuse, uv) * color;
    float z = tex2Dlod(SceneDepth, float4((pixel + 0.5) * Screen.xy, 0, 0)).r;
    float scene = 1.0 / max(z * Screen.z + Screen.w, 1e-6);
    float range = max(Soft.x + Soft.y * depth, 1e-3);
    float t = saturate((scene - depth) / range);
    // Hermite S-curve removes the faint linear ramp crease at particle-wall boundaries.
    float smoothFade = t * t * (3.0 - 2.0 * t);
    float fade = lerp(1.0, smoothFade, Soft.z);

    c.rgb = lerp(c.rgb, c.rgb * fade, Mode.x);
    c.rgb = lerp(c.rgb, lerp(float3(1.0, 1.0, 1.0), c.rgb, fade), Mode.y);
    c.a *= lerp(1.0, fade, Mode.z);
    return c;
}
