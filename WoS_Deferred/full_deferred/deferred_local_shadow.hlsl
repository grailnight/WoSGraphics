// Perspective cubemap atlas PCSS for local street lamps & point lights.
// Static const Vogel disks compile into SM3.0 constant registers (zero temp register cost),
// rotated per-pixel with a lightweight IGN orthogonal vector to eliminate static shadow rings.
sampler2D LocalAtlas : register(s9);
sampler2D LocalStatic : register(s10);
float4 LocalParams : register(c36); // count, tile edge, emitter radius, strength
float4 LocalTune : register(c37);   // world bias, normal bias, near plane, static layer bound
float4 LocalPosition[2] : register(c38);

static const float2 LocalBlockerDisk[8] = {
    float2(0.2500, 0.0000), float2(-0.3193, 0.2925), float2(0.0489,-0.5569), float2(0.4024, 0.5249),
    float2(-0.7385,-0.1307), float2(0.6996,-0.4451), float2(-0.2340, 0.8704), float2(-0.4463,-0.8593)
};
static const float2 LocalFilterDisk[16] = {
    float2(0.1768, 0.0000), float2(-0.2258, 0.2068), float2(0.0346,-0.3938), float2(0.2846, 0.3712),
    float2(-0.5222,-0.0924), float2(0.4947,-0.3147), float2(-0.1655, 0.6155), float2(-0.3156,-0.6076),
    float2(0.6846, 0.2500), float2(-0.7123, 0.2940), float2(0.3434,-0.7337), float2(0.2537, 0.8089),
    float2(-0.7647,-0.4432), float2(0.8971,-0.1972), float2(-0.5475, 0.7788), float2(-0.1265,-0.9761)
};

float LocalDepth(float3 direction, float slot, float farPlane)
{
    float3 a = abs(direction);
    float face, x, y, z;
    if (a.x >= a.y && a.x >= a.z)
    {
        face = direction.x >= 0 ? 0 : 1;
        x = direction.x >= 0 ? -direction.z : direction.z;
        y = direction.y;
        z = a.x;
    }
    else if (a.y >= a.z)
    {
        face = direction.y >= 0 ? 2 : 3;
        x = direction.x;
        y = direction.y >= 0 ? direction.z : -direction.z;
        z = a.y;
    }
    else
    {
        face = direction.z >= 0 ? 4 : 5;
        x = direction.z >= 0 ? direction.x : -direction.x;
        y = direction.y;
        z = a.z;
    }
    float2 local = float2(x, -y) / max(z, 1e-8) * 0.5 + 0.5;
    local = clamp(local, 0.5 / LocalParams.y, 1.0 - 0.5 / LocalParams.y);
    float tile = slot * 6.0 + face;
    float2 uv = (float2(fmod(tile, 3.0), floor(tile / 3.0)) + local) / float2(3.0, 4.0);
    float d = tex2Dlod(LocalAtlas, float4(uv, 0, 0)).r;
    float held = tex2Dlod(LocalStatic, float4(uv, 0, 0)).r;
    d = LocalTune.w > 0.5 ? min(d, held) : d;
    float axial = LocalTune.z * farPlane / max(farPlane - d * (farPlane - LocalTune.z), 1e-6);
    return axial * length(direction) / max(z, 1e-8);
}

float LocalMapShadow(float3 position, float3 normal, float4 light, float2 uv)
{
    if (LocalParams.x < 0.5 || LocalParams.w <= 0.0) return 1.0;
    float slot = -1.0;
    [unroll] for (int j = 0; j < 2; ++j)
    {
        float3 d = LocalPosition[j].xyz - light.xyz;
        if (j < LocalParams.x && dot(d, d) < 0.0004 && abs(LocalPosition[j].w - light.w) < 0.00001)
            slot = j;
    }
    if (slot < 0.0) return 1.0;

    float3 delta = position + normal * LocalTune.y - light.xyz;
    float distance = length(delta);
    float farPlane = min(1.0 / max(light.w, 1e-6), 500.0);
    if (distance <= LocalTune.z * 2.0 || distance >= farPlane) return 1.0;

    float3 ray = delta / distance;
    float3 t0 = normalize(cross(ray, abs(ray.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
    float3 b0 = cross(ray, t0);

    // Rotate the tangent basis ONCE via IGN hash (zero extra live regs inside the loops!).
    float2 px = uv / max(Screen.xy, 1e-6);
    float h = frac(52.9829189 * frac(0.06711056 * px.x + 0.00583715 * px.y));
    float2 rot = normalize(float2(abs(h * 4.0 - 2.0) - 1.0, 1.0 - abs(frac(h + 0.25) * 4.0 - 2.0)) + 1e-5);
    float3 tangent = t0 * rot.x + b0 * rot.y;
    float3 bitangent = b0 * rot.x - t0 * rot.y;

    float search = min(LocalParams.z / max(distance, 0.1), 0.15);
    float blocker = 0.0, hits = 0.0;
    [loop] for (int i = 0; i < 8; ++i)
    {
        float2 disk = LocalBlockerDisk[i] * search;
        float depth = LocalDepth(ray + tangent * disk.x + bitangent * disk.y, slot, farPlane);
        if (depth < distance - LocalTune.x) { blocker += depth; hits += 1.0; }
    }
    if (hits < 0.5) return 1.0;
    blocker /= hits;

    float radius = clamp(LocalParams.z * (distance - blocker) / max(blocker * distance, 0.01),
                         1.0 / LocalParams.y, 0.10);
    float visibility = 0.0;
    [loop] for (int k = 0; k < 16; ++k)
    {
        float2 disk = LocalFilterDisk[k] * radius;
        float depth = LocalDepth(ray + tangent * disk.x + bitangent * disk.y, slot, farPlane);
        visibility += depth >= distance - LocalTune.x ? 1.0 : 0.0;
    }
    return lerp(1.0, visibility * 0.0625, saturate(LocalParams.w));
}
