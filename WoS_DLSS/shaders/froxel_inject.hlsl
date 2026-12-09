// Vulkan 1.3 Compute Shader: Shadowed + Temporally Reprojected 3D Froxel Atmosphere
// Grid: 160 x 90 x 64 (RGBA16F: rgb = in-scattered radiance, a = extinction)
//
// Features:
//   - Real 4-cascade shadow sampling from shared 1024x1024 R32F CascadeAtlas
//     (produces volumetric god-ray sun shafts slicing cleanly between Manhattan skyscrapers)
//   - Temporal 3D voxel reprojection via PrevVP against previous frame's FroxelHistory
//   - Dual-lobe Henyey-Greenstein Mie + Rayleigh atmospheric phase + 2-octave 3D FBM mist
[[vk::binding(0, 0)]] RWTexture3D<float4> FroxelVolume;
[[vk::binding(1, 0)]] Texture3D<float4> FroxelHistory;
[[vk::binding(2, 0)]] Texture2D<float> CascadeAtlas;
[[vk::binding(3, 0)]] SamplerState LinearClamp;

cbuffer FroxelParams : register(b4) {
    float4 InverseVP[4];
    float4 PrevVP[4];
    float4 SunDir;         // xyz = unit sun direction, w = frame index
    float4 SunColor;       // rgb = sun radiance, w = anisotropy g
    float4 FogParams;      // x = density, y = heightFalloff, z = cameraY - baseHeight, w = maxDistance
    float4 FogColor;       // rgb = ambient fog colour, w = strength
    float4 CascadeRow[12]; // 4 cascades x 3 camera-relative dot-product rows
    float4 CascadeRange;   // world depth span per cascade
    float4 ShadowParams;   // x = depthBias, y = halfAtlasTexel, z = cascadeValid, w = shadowStrength
    float4 TemporalParams; // x = newFrameWeight (0.14..1.0), y = nearPlane, zw = reserved
    uint4  GridSize;       // xyz = (160, 90, 64), w = nearPlane*1000
};

static const float kPi = 3.14159265359;

float Hash3(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float Noise3(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n00 = lerp(Hash3(i + float3(0, 0, 0)), Hash3(i + float3(1, 0, 0)), f.x);
    float n10 = lerp(Hash3(i + float3(0, 1, 0)), Hash3(i + float3(1, 1, 0)), f.x);
    float n01 = lerp(Hash3(i + float3(0, 0, 1)), Hash3(i + float3(1, 0, 1)), f.x);
    float n11 = lerp(Hash3(i + float3(0, 1, 1)), Hash3(i + float3(1, 1, 1)), f.x);
    return lerp(lerp(n00, n10, f.y), lerp(n01, n11, f.y), f.z);
}

float Fbm3(float3 p) {
    return Noise3(p) * 0.65 + Noise3(p * 2.13 + float3(13.7, 5.1, 9.3)) * 0.35;
}

float HenyeyGreenstein(float cosTheta, float g) {
    float gg = g * g;
    return (1.0 - gg) / (4.0 * kPi * pow(max(1.0 + gg - 2.0 * g * cosTheta, 1e-4), 1.5));
}

float RayleighPhase(float cosTheta) {
    return (3.0 / (16.0 * kPi)) * (1.0 + cosTheta * cosTheta);
}

// Evaluate 4-cascade shadow visibility for a 3D air voxel (camera-relative position).
float SampleCascadeVisibility(float3 pos) {
    if (ShadowParams.z < 0.5) return 1.0;
    float4 p4 = float4(pos, 1.0);
    [unroll] for (int idx = 0; idx < 4; ++idx) {
        float3 c = float3(
            dot(CascadeRow[idx * 3 + 0], p4),
            dot(CascadeRow[idx * 3 + 1], p4),
            dot(CascadeRow[idx * 3 + 2], p4)
        );
        if (max(abs(c.x), abs(c.y)) < 0.995 && c.z > 0.0 && c.z < 1.0) {
            float2 tileMin = float2((idx & 1) * 0.5, (idx >> 1) * 0.5);
            float2 uv = tileMin + float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5) * 0.5;
            uv = clamp(uv, tileMin + ShadowParams.y, tileMin + 0.5 - ShadowParams.y);
            float range = max(CascadeRange[idx], 1e-4);
            float bias = (ShadowParams.x + 0.15) / range;
            // 2x2 soft bilinear PCF tap in cascade space smooths volumetric shaft edges.
            float2 d = float2(ShadowParams.y * 1.5, ShadowParams.y * 1.5);
            float s0 = step(c.z - bias, CascadeAtlas.SampleLevel(LinearClamp, uv + float2(-d.x, -d.y), 0.0));
            float s1 = step(c.z - bias, CascadeAtlas.SampleLevel(LinearClamp, uv + float2( d.x, -d.y), 0.0));
            float s2 = step(c.z - bias, CascadeAtlas.SampleLevel(LinearClamp, uv + float2(-d.x,  d.y), 0.0));
            float s3 = step(c.z - bias, CascadeAtlas.SampleLevel(LinearClamp, uv + float2( d.x,  d.y), 0.0));
            float vis = (s0 + s1 + s2 + s3) * 0.25;
            return lerp(1.0, vis, saturate(ShadowParams.w));
        }
    }
    return 1.0;
}

[numthreads(8, 8, 4)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= GridSize.x || tid.y >= GridSize.y || tid.z >= GridSize.z)
        return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(GridSize.xy);
    float nearDist = max(float(GridSize.w) * 0.001, 1.0);
    float farDist = max(FogParams.w, 60.0);

    // Temporal IGN sub-slice jitter smooths discrete cascade shadow & depth slice transitions.
    float ign = frac(52.9829189 * frac(dot(float2(tid.xy) + SunDir.w * 5.588238, float2(0.06711056, 0.00583715))));
    float sliceT = (float(tid.z) + 0.15 + 0.70 * ign) / float(GridSize.z);
    float dist = nearDist * pow(farDist / nearDist, sliceT);

    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.5, 1.0);
    float4 world = float4(
        dot(InverseVP[0], clip),
        dot(InverseVP[1], clip),
        dot(InverseVP[2], clip),
        dot(InverseVP[3], clip)
    );
    float3 ray = normalize(world.xyz / max(abs(world.w), 1e-6));
    float3 pos = ray * dist;

    // Height-exponential NYC street-canyon mist + 2-octave wind-drifted 3D FBM turbulence.
    float h = max(FogParams.z + pos.y, 0.0);
    float heightFactor = exp(-max(FogParams.y, 0.0) * h);
    float3 windPos = pos * 0.016 + float3(SunDir.w * 0.006, -SunDir.w * 0.001, SunDir.w * 0.003);
    float turb = 0.72 + 0.56 * Fbm3(windPos);
    float extinction = max(FogParams.x, 0.0) * heightFactor * turb;

    // Physical dual-lobe Mie forward sun shafts + Rayleigh sky scatter + real cascade shadows!
    float3 sunUnit = normalize(SunDir.xyz);
    float cosTheta = dot(ray, sunUnit);
    float g = clamp(SunColor.w, 0.0, 0.90);
    float miePhase = 0.74 * HenyeyGreenstein(cosTheta, g) + 0.26 * HenyeyGreenstein(cosTheta, -0.24);
    float rayleigh = RayleighPhase(cosTheta);

    float sunVis = SampleCascadeVisibility(pos);
    float sunAbove = smoothstep(-0.06, 0.12, sunUnit.y);
    float sunsetFactor = 1.0 - smoothstep(0.05, 0.48, saturate(sunUnit.y));
    float3 mieTint = lerp(float3(1.0, 0.98, 0.94), float3(1.18, 0.88, 0.62), sunsetFactor);

    float sunHeightAtten = exp(-max(FogParams.x, 0.0) * heightFactor * 24.0 / max(sunUnit.y + 0.18, 0.18));
    // Boost sun shaft contrast when real cascade shadows are active so god rays clearly sculpt NYC canyons.
    float shaftGain = ShadowParams.z > 0.5 ? 0.85 : 0.48;
    float3 sunScatter = SunColor.rgb * mieTint * (miePhase * shaftGain + rayleigh * 0.14) * sunVis * sunAbove * sunHeightAtten;
    float3 ambientScatter = FogColor.rgb * (0.28 + 0.14 * saturate(ray.y * 0.5 + 0.5));

    float4 current = float4((sunScatter + ambientScatter) * extinction * max(FogColor.w, 0.0), extinction);

    // Temporal 3D Froxel Reprojection: reproject current voxel into previous frame's 3D grid.
    float blend = saturate(TemporalParams.x);
    if (blend < 0.99) {
        // Use unjittered voxel center for stable reprojection.
        float centerT = (float(tid.z) + 0.5) / float(GridSize.z);
        float3 centerPos = ray * (nearDist * pow(farDist / nearDist, centerT));
        float4 p4 = float4(centerPos, 1.0);
        float4 prevClip = float4(
            dot(PrevVP[0], p4),
            dot(PrevVP[1], p4),
            dot(PrevVP[2], p4),
            dot(PrevVP[3], p4)
        );
        if (prevClip.w > 0.1) {
            float2 prevUV = float2(prevClip.x / prevClip.w * 0.5 + 0.5, 0.5 - prevClip.y / prevClip.w * 0.5);
            float prevZ = saturate(log(max(prevClip.w, nearDist) / nearDist) / log(farDist / nearDist));
            if (all(prevUV >= 0.005) && all(prevUV <= 0.995) && prevZ > 0.0 && prevZ < 1.0) {
                float4 history = FroxelHistory.SampleLevel(LinearClamp, float3(prevUV, prevZ), 0.0);
                current = lerp(history, current, blend);
            }
        }
    }

    FroxelVolume[tid] = current;
}
