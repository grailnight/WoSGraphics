// Clean-slate Full-Resolution Sun Visibility Pass:
//   - 4-cascade PCSS with slope-scaled normal/depth bias (eliminates facade shadow acne)
//   - Temporal Interleaved Gradient Noise rotated Vogel blocker & filter disks
//   - Screen-space contact shadows with smooth edge/distance attenuation
//   - Procedural volumetric cloud shadow transmittance
//
// Output (D3DFMT_G16R16F):
//   normal / view 0, 1, 7, 8 : (sunVisibility, cloudTransmittance)
//   view 4 (contact debug)   : (contact,       cloudTransmittance)
//   view 5 (cascade debug)   : (cascade.x,     cloudTransmittance)
//   view 6 (cascade index)   : (cascade.x,     cascade.z)
// Compile: fxc /T ps_3_0 /E main /O3 /Fo deferred_sun_visibility.cso deferred_sun_visibility.hlsl
#include "deferred_cloud_shadow.hlsl"

sampler2D NormalShadowSet : register(s1);
sampler2D SceneDepth : register(s4);
sampler2D LightSets : register(s5);
sampler2D CascadeAtlas : register(s7);

float4 InverseVP[4] : register(c0);
float4 Screen : register(c4);
float4 Settings : register(c5);
float4 Contact : register(c6);
float4 ForwardVP[4] : register(c7);
float4 CascadeRow[12] : register(c11);
float4 CascadeTexel : register(c23);
float4 CascadeRange : register(c24);
float4 CascadeUv : register(c25);
float4 SunShadow : register(c26);
float4 ShadowBias : register(c27);
float4 ContactTune : register(c30);
float4 PcssTune : register(c31);

static const float2 BlockerDisk8[8] = {
    float2(0.2500, 0.0000), float2(-0.3193, 0.2925), float2(0.0489,-0.5569), float2(0.4024, 0.5249),
    float2(-0.7385,-0.1307), float2(0.6996,-0.4451), float2(-0.2340, 0.8704), float2(-0.4463,-0.8593)
};
static const float2 BlockerDisk12[12] = {
    float2(0.2041, 0.0000), float2(-0.2607, 0.2388), float2(0.0399,-0.4547), float2(0.3286, 0.4286),
    float2(-0.6030,-0.1067), float2(0.5712,-0.3634), float2(-0.1911, 0.7107), float2(-0.3644,-0.7016),
    float2(0.7906, 0.2887), float2(-0.8224, 0.3395), float2(0.3965,-0.8472), float2(0.2930, 0.9341)
};
static const float2 FilterDisk16[16] = {
    float2(0.1768, 0.0000), float2(-0.2258, 0.2068), float2(0.0346,-0.3938), float2(0.2846, 0.3712),
    float2(-0.5222,-0.0924), float2(0.4947,-0.3147), float2(-0.1655, 0.6155), float2(-0.3156,-0.6076),
    float2(0.6846, 0.2500), float2(-0.7123, 0.2940), float2(0.3434,-0.7337), float2(0.2537, 0.8089),
    float2(-0.7647,-0.4432), float2(0.8971,-0.1972), float2(-0.5475, 0.7788), float2(-0.1265,-0.9761)
};

float3 DecodeNormal(float2 packed)
{
    float2 f = packed * 2.0 - 1.0;
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

float4 Light(float index, float row)
{
    return tex2Dlod(LightSets, float4((index + 0.5) / 32.0, (row + 0.5) / Screen.z, 0, 0));
}

float HashTemporal(float2 uv, float frame)
{
    float2 pixel = uv / Screen.xy + frame * 5.588238;
    return frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y));
}

float PcssVisibilityFast(float2 uv, float2 tileMin, float receiver, float texel, float range,
                         float uvScale, float2 rotation, float slopeScale)
{
    float2 low = tileMin + ShadowBias.z;
    float2 high = tileMin + 0.5 - ShadowBias.z;
    float bias = (max(ShadowBias.x, texel * 0.90) + texel * 0.65 * slopeScale) / max(range, 1e-6);
    float searchWorld = max(SunShadow.x * SunShadow.y, texel);
    float searchUv = searchWorld * uvScale;
    float blockerSum = 0.0, blockerCount = 0.0;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float2 disk = BlockerDisk8[i];
        float2 offset = float2(disk.x * rotation.x - disk.y * rotation.y,
                               disk.x * rotation.y + disk.y * rotation.x) * searchUv;
        float sampled = tex2Dlod(CascadeAtlas, float4(clamp(uv + offset, low, high), 0, 0)).r;
        float hit = step(sampled, receiver - bias);
        blockerSum += sampled * hit;
        blockerCount += hit;
    }
    if (blockerCount < 0.5) return 1.0;
    float blocker = blockerSum / blockerCount;
    float penumbra = SunShadow.x * max(receiver - blocker, 0.0) * range;
    float radius = clamp(penumbra, texel * 1.15, searchWorld) * uvScale;
    float lit = 0.0;
    [unroll] for (int j = 0; j < 12; ++j)
    {
        float2 disk = BlockerDisk12[j];
        float2 offset = float2(disk.x * rotation.x - disk.y * rotation.y,
                               disk.x * rotation.y + disk.y * rotation.x) * radius;
        float sampled = tex2Dlod(CascadeAtlas, float4(clamp(uv + offset, low, high), 0, 0)).r;
        lit += 1.0 - step(sampled, receiver - bias);
    }
    return lit * (1.0 / 12.0);
}

float PcssVisibilityFull(float2 uv, float2 tileMin, float receiver, float texel, float range,
                         float uvScale, float2 rotation, float slopeScale)
{
    float2 low = tileMin + ShadowBias.z;
    float2 high = tileMin + 0.5 - ShadowBias.z;
    float bias = (max(ShadowBias.x, texel * 0.90) + texel * 0.65 * slopeScale) / max(range, 1e-6);
    float searchWorld = max(SunShadow.x * SunShadow.y, texel);
    float searchUv = searchWorld * uvScale;
    float blockerSum = 0.0, blockerCount = 0.0;
    [unroll] for (int i = 0; i < 12; ++i)
    {
        float2 disk = BlockerDisk12[i];
        float2 offset = float2(disk.x * rotation.x - disk.y * rotation.y,
                               disk.x * rotation.y + disk.y * rotation.x) * searchUv;
        float sampled = tex2Dlod(CascadeAtlas, float4(clamp(uv + offset, low, high), 0, 0)).r;
        float hit = step(sampled, receiver - bias);
        blockerSum += sampled * hit;
        blockerCount += hit;
    }
    if (blockerCount < 0.5) return 1.0;
    float blocker = blockerSum / blockerCount;
    float penumbra = SunShadow.x * max(receiver - blocker, 0.0) * range;
    float radius = clamp(penumbra, texel * 1.15, searchWorld) * uvScale;
    float lit = 0.0;
    [unroll] for (int j = 0; j < 16; ++j)
    {
        float2 disk = FilterDisk16[j];
        float2 offset = float2(disk.x * rotation.x - disk.y * rotation.y,
                               disk.x * rotation.y + disk.y * rotation.x) * radius;
        float sampled = tex2Dlod(CascadeAtlas, float4(clamp(uv + offset, low, high), 0, 0)).r;
        lit += 1.0 - step(sampled, receiver - bias);
    }
    return lit * 0.0625;
}

#define CASCADE_TEST(index) \
    if (found < 0.5) \
    { \
        float4 rx = CascadeRow[index * 3 + 0]; \
        float4 ry = CascadeRow[index * 3 + 1]; \
        float4 rz = CascadeRow[index * 3 + 2]; \
        float3 c = float3(dot(rx, p4), dot(ry, p4), dot(rz, p4)); \
        float margin = 4.0 * max(SunShadow.x * SunShadow.y, CascadeTexel[index]) * CascadeUv[index]; \
        if (max(abs(c.x), abs(c.y)) < 1.0 - margin - dither && c.z > 0.0 && c.z < 1.0) \
        { \
            found = 1.0; \
            rowX = rx; rowY = ry; rowZ = rz; \
            tileMin = float2((index & 1) * 0.5, (index >> 1) * 0.5); \
            texel = CascadeTexel[index]; \
            range = CascadeRange[index]; \
            uvScale = CascadeUv[index]; \
        } \
    }

float3 CascadeShadow(float3 position, float3 n, float3 l, float2 screenUv)
{
    float4 p4 = float4(position, 1.0);
    float hash = HashTemporal(screenUv, PcssTune.x);
    float dither = max(ShadowBias.w, 0.035) * hash;
    float found = 0.0;
    float4 rowX = 0.0, rowY = 0.0, rowZ = 0.0;
    float2 tileMin = 0.0;
    float texel = 0.0, range = 0.0, uvScale = 0.0;
    CASCADE_TEST(0)
    CASCADE_TEST(1)
    CASCADE_TEST(2)
    CASCADE_TEST(3)
    if (found < 0.5) return float3(1.0, 0.0, -1.0);

    // Full normal offset + grazing slope boost eliminates cascade self-shadow acne
    // on curved Central Park grass hills even when DepthBias == 0.
    float nl = saturate(dot(n, l));
    float sinSlope = sqrt(max(1.0 - nl * nl, 0.0));
    float normalOffset = ShadowBias.y * texel * (1.20 + 1.15 * sinSlope);
    float4 biased = float4(position + n * normalOffset, 1.0);
    float3 shadow = float3(dot(rowX, biased), dot(rowY, biased), dot(rowZ, biased));
    float2 local = float2(shadow.x * 0.5 + 0.5, 0.5 - shadow.y * 0.5);
    float2 atlasUv = tileMin + local * 0.5;
    float angle = hash * 6.2831853;
    float2 rotation = float2(cos(angle), sin(angle));
    float visibility = 1.0;
    [branch] if (PcssTune.y > 0.5)
        visibility = PcssVisibilityFast(atlasUv, tileMin, saturate(shadow.z), texel, range, uvScale, rotation, sinSlope);
    else
        visibility = PcssVisibilityFull(atlasUv, tileMin, saturate(shadow.z), texel, range, uvScale, rotation, sinSlope);
    return float3(saturate(1.0 - SunShadow.z * (1.0 - visibility)), 1.0, tileMin.x * 2.0 + tileMin.y * 4.0);
}

float4 ContactClip(float3 p)
{
    float4 p4 = float4(p, 1.0);
    return float4(dot(ForwardVP[0], p4), dot(ForwardVP[1], p4), dot(ForwardVP[2], p4), dot(ForwardVP[3], p4));
}

float ContactShadow(float3 position, float3 n, float3 l, float2 uv, float originW)
{
    float4 origin = ContactClip(position);
    if (origin.w <= 1e-6) return 1.0;
    // Gently fade screen-space contact shadows beyond 90m so distant silhouettes stay clean.
    float distFade = 1.0 - smoothstep(65.0, 110.0, origin.w);
    if (distFade <= 0.01) return 1.0;

    float k = origin.w * originW;
    float3 start = position + n * Contact.z;
    float4 c0 = ContactClip(start);
    float4 c1 = ContactClip(start + l * Settings.z);
    float minW = 0.25 * c0.w;
    if (c1.w < minW) c1 = lerp(c0, c1, (c0.w - minW) / max(c0.w - c1.w, 1e-6));
    float2 pixels = (c1.xy / c1.w - c0.xy / c0.w) * 0.5 / Screen.xy;
    float span = length(pixels);
    if (span < 1.0) return 1.0;
    float fraction = min(1.0, ContactTune.x / span);
    c1 = lerp(c0, c1, fraction);
    span *= fraction;

    float jitter = HashTemporal(uv, ContactTune.w);
    float steps = max(Contact.x, 1.0);
    float occlusion = 0.0;
    [loop] for (int i = 0; i < 32; ++i)
    {
        if (i >= steps) break;
        float f = ((float)i + jitter) / steps;
        float4 clip = lerp(c0, c1, f);
        float2 ndc = clip.xy / clip.w;
        float2 sampleUv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (any(sampleUv < 0.0) || any(sampleUv > 1.0)) break;
        float sampled = tex2Dlod(SceneDepth, float4(sampleUv, 0, 0)).r;
        float sampleW = dot(InverseVP[3], float4(ndc, sampled, 1.0));
        float sceneDepth = k / (abs(sampleW) < 1e-8 ? 1e-8 : sampleW);
        float behind = clip.w - sceneDepth;
        float bias = clip.w * lerp(4.5e-3, 2.2e-3, saturate(dot(n, l)));
        float thickness = Settings.w + clip.w * ContactTune.z;
        float entering = saturate((behind - bias) / max(bias, 1e-5));
        float leaving = saturate((thickness - behind) / max(0.5 * thickness, 1e-5));
        float own = smoothstep(1.2, 2.2, f * span);
        float edgeAtten = saturate(min(min(sampleUv.x, 1.0 - sampleUv.x), min(sampleUv.y, 1.0 - sampleUv.y)) * 16.0);
        occlusion = max(occlusion, own * entering * leaving * edgeAtten * saturate(1.0 - ContactTune.y * f));
    }
    return 1.0 - saturate(Contact.y * occlusion * distFade);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 ns = tex2D(NormalShadowSet, uv);
    float id = floor(ns.a + 0.5);
    if (id < 0.5 || id > Screen.z - 0.5)
        return float4(1, 1, 0, 1);
    float4 sun = Light(1, id);
    if (sun.w > 0.5)
        return float4(saturate(ns.z), 1, 0, 1);
    float4 dir = Light(0, id);
    float dl = dot(dir.xyz, dir.xyz);
    if (dl <= 1e-12)
        return float4(1, 1, 0, 1);

    float depth = tex2D(SceneDepth, uv).r;
    float4 p = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 world = float4(dot(InverseVP[0], p), dot(InverseVP[1], p),
                          dot(InverseVP[2], p), dot(InverseVP[3], p));
    if (abs(world.w) < 1e-8)
        return float4(1, 1, 0, 1);
    float3 position = world.xyz / world.w;
    float3 n = DecodeNormal(ns.xy);
    float3 l = dir.xyz * rsqrt(dl);

    float sunVisibility = abs(SunShadow.w) > 1.5 ? 1.0 : saturate(ns.z);
    float contact = 1.0;
    float cloud = 1.0;
    float3 cascade = float3(1.0, 0.0, -1.0);

    float needCascade = SunShadow.w > 0.5 && dot(n, l) > 0.0 &&
                        (SunShadow.w > 1.5 || sunVisibility > 0.002);
    if (needCascade)
    {
        cascade = CascadeShadow(position, n, l, uv);
        sunVisibility = SunShadow.w > 1.5 ? cascade.x : min(sunVisibility, cascade.x);
    }
    if (Settings.z > 0.0 && ContactTune.x > 0.0 && sunVisibility > 0.02)
    {
        contact = ContactShadow(position, n, l, uv, world.w);
        sunVisibility = min(sunVisibility, contact);
    }
    if (CloudMarch.w > 0.5 && (sunVisibility > 0.002 || Screen.w > 6.5))
        cloud = WoSCloudShadow(position, l);

    if (abs(Screen.w - 6.0) < 0.5) return float4(cascade.x, cascade.z, 0, 1);
    if (abs(Screen.w - 5.0) < 0.5) return float4(cascade.x, cloud, 0, 1);
    if (abs(Screen.w - 4.0) < 0.5) return float4(contact, cloud, 0, 1);
    return float4(sunVisibility, cloud, 0, 1);
}
