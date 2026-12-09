// Clean-slate Volumetric Sun & Local Lamp Shafts with Energy-Conserving Mie Scattering.
//
// Upgrades:
//   * Dual-lobe Henyey-Greenstein phase (crisp golden forward sunbeams + soft back-scatter)
//   * True height-modulated street-canyon density (fixed FogHeight.y > 0 check!)
//   * Frostbite analytical step integration (1 - exp(-sigma*ds)) / sigma for smooth shafts
//   * Spatio-temporal IGN jitter paired with Karis/variance deferred_volumetric_temporal.hlsl
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_volumetric.cso deferred_volumetric.hlsl

sampler2D SceneDepth   : register(s4);
sampler2D CascadeAtlas : register(s7);
float4 InverseVP[4]    : register(c0);
float4 CascadeRow[12]  : register(c11);
float4 CascadeTexel    : register(c23);
float4 CascadeRange    : register(c24);
float4 CascadeUv       : register(c25);
float4 SunShadow       : register(c26);
float4 ShadowBias      : register(c27);
float4 Sun             : register(c28); // xyz unit sun dir, w step count
float4 Scatter         : register(c29); // rgb scattering color, w extinction
float4 March           : register(c30); // x longest march, y anisotropy g, zw half-res pixel size
float4 Fog             : register(c32); // x extinction, y start, z max dist, w frame index (0..63)
#include "deferred_height_fog.hlsl"
#include "deferred_light_shafts.hlsl"

float Hash(float2 uv)
{
    float2 pixel = floor(uv / max(March.zw, 1e-6)) + Fog.w * 5.588238;
    return frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y));
}

float HGPhase(float cosTheta, float g)
{
    float gg = g * g;
    float denom = max(1.0 + gg - 2.0 * g * cosTheta, 0.008);
    return (1.0 - gg) / (12.566370614 * denom * sqrt(denom));
}

#define VOLUME_CASCADE(index) \
    if (found < 0.5) \
    { \
        float3 c = float3(dot(CascadeRow[index * 3 + 0], p4), dot(CascadeRow[index * 3 + 1], p4), \
                          dot(CascadeRow[index * 3 + 2], p4)); \
        if (max(abs(c.x), abs(c.y)) < 1.0 && c.z > 0.0 && c.z < 1.0) \
        { \
            found = 1.0; \
            local = c; \
            tileMin = float2((index & 1) * 0.5, (index >> 1) * 0.5); \
            range = CascadeRange[index]; \
        } \
    }

float SunVisible(float3 position)
{
    float4 p4 = float4(position, 1.0);
    float found = 0.0, range = 1.0;
    float3 local = 0.0;
    float2 tileMin = 0.0;
    VOLUME_CASCADE(0)
    VOLUME_CASCADE(1)
    VOLUME_CASCADE(2)
    VOLUME_CASCADE(3)
    if (found < 0.5) return 1.0;
    float2 uv = tileMin + float2(local.x * 0.5 + 0.5, 0.5 - local.y * 0.5) * 0.5;
    uv = clamp(uv, tileMin + ShadowBias.z, tileMin + 0.5 - ShadowBias.z);
    float bias = ShadowBias.x / max(range, 1e-6);
    float sampled = tex2Dlod(CascadeAtlas, float4(uv, 0, 0)).r;
    return 1.0 - step(sampled, local.z - bias);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float depth = tex2Dlod(SceneDepth, float4(uv, 0, 0)).r;
    float4 p = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    bool sky = abs(world.w) < 1e-8;
    [branch] if (sky)
    {
        p.z = 0.5;
        world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                       dot(InverseVP[2], p), dot(InverseVP[3], p));
        if (abs(world.w) < 1e-8) return 0.0;
        world.xyz = normalize(world.xyz / world.w) * 1e5;
        world.w = 1.0;
    }

    float3 position = world.xyz / world.w;
    float distance = length(position);
    if (!(distance > 1e-4)) return 0.0;
    float3 ray = position / distance;
    float jitter = Hash(uv);
    float3 light = 0.0;

    [branch] if (Sun.w >= 1.0 && !sky)
    {
        float far = min(distance, March.x);
        float steps = Sun.w;
        float stepLength = far / steps;
        float cosTheta = dot(ray, Sun.xyz);
        // Strong forward Mie sunbeam lobe + gentle atmospheric wrap away from sun.
        float gFwd = clamp(March.y, 0.0, 0.90);
        float phase = 0.82 * HGPhase(cosTheta, gFwd) + 0.18 * HGPhase(cosTheta, -0.18);

        float transmittance = 1.0;
        float lit = 0.0;
        bool useHeight = FogHeight.y > 1e-6;

        [loop] for (int i = 0; i < 64; ++i)
        {
            if (i >= steps) break;
            float sampleDistance = ((float)i + jitter) * stepLength;
            float3 samplePos = ray * sampleDistance;

            // Street-canyon density boost near avenue level when height fog is active.
            float heightDensity = useHeight
                ? exp(-FogHeight.y * max(FogHeight.x + samplePos.y, 0.0))
                : 1.0;
            float localSigma = max(Scatter.w * lerp(0.50, 1.30, heightDensity), 1e-6);

            float fogPath = FogOpticalPath(sampleDistance, ray.y);
            float fogTransmission = exp(-max(Fog.x, 0.0) * fogPath);

            float vis = SunVisible(samplePos);
            float stepT = exp(-localSigma * stepLength);
            // Analytical Frostbite step integration preserves exact energy at any step count.
            lit += vis * transmittance * fogTransmission * (1.0 - stepT);
            transmittance *= stepT;
        }
        light = Scatter.rgb * (lit * phase);
    }

    light += LampShafts(ray, distance, jitter);
    return float4(light, distance);
}
