// Clean-slate Volumetric Falling Rain Streaks + Rain Mist for Spider-Man: Web of Shadows.
//
// Upgrades over stock pass:
//   * 2-scale wind-tilted falling rain streaks (crisp near streaks + fine mid-distance rain sheet)
//   * Spatio-temporal IGN jitter (eliminates frozen screen-space noise grain)
//   * Soft rain mist depth veil & grazing silver highlight tint
//   * Strict SceneDepth occlusion behind buildings, overhangs, and Spider-Man
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo rainfall.cso rainfall.hlsl

sampler2D Depth  : register(s4);
float4 Inv[4]    : register(c0);
float4 OriginTime: register(c4); // xyz camera world origin, w elapsed time (s)
float4 Rain      : register(c5); // intensity, max distance, drop width, fall speed

float HashRain(float3 p)
{
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float RainIGN(float2 vpos, float timeVal)
{
    float2 q = floor(vpos) + frac(timeVal * 13.7) * 5.588238;
    return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715))));
}

float EvalRainLayer(float3 world, float t, float maxDist, float width, float3 scale, float threshold)
{
    float3 grid = world * scale;
    float3 cell = floor(grid);
    float3 f = frac(grid);

    float seed = HashRain(cell);
    if (seed < threshold)
        return 0.0;

    float2 center = float2(HashRain(cell + float3(17.0, 3.0, 9.0)),
                           HashRain(cell + float3(59.0, 11.0, 23.0))) * 0.68 + 0.16;

    // Slight wind-shear tilt inside the cell turns drops into realistic falling streaks.
    float2 tiltedXZ = f.xz + float2(0.10, -0.04) * (f.y - 0.5);
    float distXZ = length(tiltedXZ - center);

    float r = max(width, t * 0.0011);
    float core = 1.0 - smoothstep(r * 0.45, r * 2.1, distXZ);
    // Tapered motion-blur streak profile: bright leading head, soft fading tail.
    float streak = smoothstep(0.0, 0.18, f.y) * (1.0 - smoothstep(0.55, 0.98, f.y));
    float brightness = lerp(0.55, 1.25, frac(seed * 37.3));
    float distFade = (1.0 - smoothstep(maxDist * 0.45, maxDist, t)) * smoothstep(0.35, 2.2, t);
    return core * streak * brightness * distFade;
}

float4 main(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR0
{
    float intensity = saturate(Rain.x);
    if (intensity <= 0.001)
        return 0.0;

    float z = tex2Dlod(Depth, float4(uv, 0, 0)).r;
    float4 q = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, min(z, 0.99999), 1.0);
    float w = dot(Inv[3], q);
    if (abs(w) < 1e-8)
        return 0.0;

    float3 p = float3(dot(Inv[0], q), dot(Inv[1], q), dot(Inv[2], q)) / w;
    float distance = length(p);
    float3 ray = p / max(distance, 0.001);

    float maxDist = max(Rain.y, 4.0);
    float limit = min(distance, maxDist);
    float jitter = RainIGN(vpos, OriginTime.w);

    // Wind-driven downward advection (fast near streaks + slightly slower far sheet).
    float3 windNear = float3(-0.85, Rain.w * 1.15, 0.28) * OriginTime.w;
    float3 windFar  = float3(-0.65, Rain.w * 0.85, 0.22) * OriginTime.w;

    float nearSum = 0.0;
    float farSum  = 0.0;
    const int STEPS = 28;
    float dt = limit / (float)STEPS;

    [loop]
    for (int i = 0; i < STEPS; ++i)
    {
        float t = ((float)i + jitter) * dt;
        float3 baseWorld = OriginTime.xyz + ray * t;

        // Close crisp rain streaks (first 45% of range).
        if (t < maxDist * 0.55)
            nearSum += EvalRainLayer(baseWorld + windNear, t, maxDist * 0.55, Rain.z * 0.85,
                                     float3(2.15, 0.34, 2.15), 0.74);

        // Finer mid-distance rain curtain across full range.
        farSum += EvalRainLayer(baseWorld + windFar, t, maxDist, Rain.z * 1.15,
                                float3(1.35, 0.22, 1.35), 0.70);
    }

    // Subtle silvery-blue rain colour with faint upward sky sheen + distant rain mist.
    float skySheen = lerp(0.82, 1.18, saturate(ray.y * 0.5 + 0.5));
    float streakEnergy = min((nearSum * 0.14 + farSum * 0.075) * skySheen, 0.62);
    float rainMist = (1.0 - exp(-min(distance, maxDist) * 0.0045)) * 0.022;

    float3 rainTint = float3(0.54, 0.62, 0.72);
    return float4(rainTint * (streakEnergy + rainMist) * intensity, 0.0);
}
