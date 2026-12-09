// Clean-slate Volumetric Billowing Rooftop Steam & Chimney Smoke.
//
// Fixes the "solid striped V-cone" look of the stock shader:
//   * Adaptive empty-space skipping packs 3x finer steps inside the actual plume
//     (zero horizontal slice striping!)
//   * Domain-warped 3-octave billowing puffs break the straight cone silhouette into
//     organic curling, separating wisps of smoke/steam as they rise
//   * Real 3D sun-offset self-shadowing gives every puff sunlit crests & cool undersides
//   * Airy, natural translucency instead of opaque white brush strokes
//
// Compile: fxc /T ps_3_0 /E main /O3 /Fo chimney_smoke.cso chimney_smoke.hlsl

sampler2D Depth    : register(s0);
float4 Inv[4]      : register(c0);
float4 BaseRadius  : register(c4);  // flue top (relative), radius at flue
float4 DriftHeight : register(c5);  // horizontal drift per m of height, plume height
float4 Motion      : register(c6);  // rise speed m/s, time s, radius growth/m, density
float4 SunDir      : register(c7);  // toward sun, sun valid
float4 SunColour   : register(c8);  // linear HDR, fade
float4 Ambient     : register(c9);  // linear HDR, march steps
float4 Tint        : register(c10); // smoke albedo, seed
float4 BoxMin      : register(c11); // plume bounds (relative)
float4 BoxMax      : register(c12);
float4 Shape       : register(c13); // noise freq, noise strength, base puff length, phase g

float Hash3(float3 p)
{
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float Noise3(float3 x)
{
    float3 i = floor(x), f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(Hash3(i + float3(0, 0, 0)), Hash3(i + float3(1, 0, 0)), f.x),
                     lerp(Hash3(i + float3(0, 1, 0)), Hash3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(Hash3(i + float3(0, 0, 1)), Hash3(i + float3(1, 0, 1)), f.x),
                     lerp(Hash3(i + float3(0, 1, 1)), Hash3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}

// Billow FBM: puffy rounded cloud/steam lobes with crisp swirling crevices.
float SmokePuffField(float3 p)
{
    float n0 = Noise3(p);
    float n1 = Noise3(p * 2.13 + float3(7.3, 11.7, 5.1));
    float b0 = 1.0 - abs(n0 * 2.0 - 1.0);
    float b1 = 1.0 - abs(n1 * 2.0 - 1.0);
    return b0 * b0 * 0.62 + b1 * b1 * 0.38;
}

// Isotropic white-hash jitter avoids horizontal IGN moire lines on un-denoised plumes.
float SmokeJitter(float2 vpos, float seed)
{
    float3 p3 = frac(float3(vpos.x, vpos.y, vpos.x + seed * 19.3) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float HGPhase(float cosView, float g)
{
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosView, 0.03);
    return (1.0 - g2) / (denom * sqrt(denom));
}

float3 Centre(float h)
{
    float k = h / max(DriftHeight.w, 0.1);
    return float3(DriftHeight.x, 0.0, DriftHeight.z) * h * (0.30 + 0.70 * k);
}

float4 main(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR0
{
    float z = tex2Dlod(Depth, float4(uv, 0, 0)).r;
    float4 q = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0);
    float4 far = float4(dot(Inv[0], q), dot(Inv[1], q), dot(Inv[2], q), dot(Inv[3], q));
    float3 ray = normalize(far.xyz / far.w);

    q.z = min(z, 0.99999);
    float4 hit = float4(dot(Inv[0], q), dot(Inv[1], q), dot(Inv[2], q), dot(Inv[3], q));
    float scene = z >= 0.99999 ? 1e7 : length(hit.xyz / hit.w);

    float3 inv = 1.0 / (abs(ray) > 1e-6 ? ray : 1e-6);
    float3 a = BoxMin.xyz * inv, b = BoxMax.xyz * inv;
    float3 lo = min(a, b), hi = max(a, b);
    float t0 = max(max(max(lo.x, lo.y), lo.z), 0.0);
    float t1 = min(min(min(hi.x, hi.y), hi.z), scene);
    if (t1 <= t0)
        return float4(0.0, 0.0, 0.0, 1.0);

    // Adaptive step budget: leap through empty AABB air, take fine steps inside the plume.
    const int MAX_ITERS = 44;
    float baseDt = (t1 - t0) / 36.0;
    float jitter = SmokeJitter(vpos, Tint.w + frac(Motion.y * 0.37));

    float cosView = dot(ray, SunDir.xyz);
    float g = clamp(Shape.w, 0.0, 0.80);
    float phase = 0.65 * HGPhase(cosView, g) + 0.35 * HGPhase(cosView, -0.22);

    float transmittance = 1.0;
    float3 light = 0.0;
    float t = t0 + jitter * baseDt;
    float heightMax = max(DriftHeight.w, 1.0);
    float riseOffset = Motion.y * Motion.x;

    [loop]
    for (int i = 0; i < MAX_ITERS; ++i)
    {
        if (t >= t1)
            break;

        float3 p = ray * t - BaseRadius.xyz;
        float h = p.y;
        if (h < -0.25 || h > heightMax)
        {
            t += baseDt * 1.5;
            continue;
        }

        float hc = max(h, 0.0);
        float sway = saturate(hc / heightMax);
        float3 c = Centre(hc);

        // Allow puffs to expand & curl wider organically with height.
        float radius = (BaseRadius.w + Motion.z * hc) * lerp(1.0, 1.45, sway);

        // Multi-frequency turbulent centerline meander breaks up the straight-cone look!
        float swirlPhase = hc * 0.24 - Motion.y * 0.48;
        float sx = (Noise3(float3(swirlPhase, Tint.w * 29.0, 1.7)) - 0.5) * 2.0;
        float sz = (Noise3(float3(swirlPhase, Tint.w * 29.0, 9.3)) - 0.5) * 2.0;
        c.x += sx * radius * (0.25 + 1.15 * sway);
        c.z += sz * radius * (0.25 + 1.15 * sway);

        float3 r = p - c;
        r.y = 0.0;
        float d = length(r) / max(radius, 0.08);

        // Skip empty air around the plume quickly; take fine slices inside!
        if (d > 1.25)
        {
            t += baseDt * 1.8;
            continue;
        }

        float dt = baseDt * 0.65;
        float freq = Shape.x * 0.85 / (0.45 + 0.32 * radius);
        float3 np = float3(r.x, hc - riseOffset, r.z) * freq + float3(0.0, 0.0, Tint.w * 13.0);

        // Domain-warped billowing puff density: carves real gaps & rolling curls!
        float warp = (Noise3(np * 0.55 + float3(3.1, -riseOffset * 0.15, 7.9)) - 0.5) * 1.35;
        float puff = SmokePuffField(np + float3(warp, warp * 0.65, -warp * 0.85));

        // Soft radial falloff + strong turbulent erosion (breaks straight V-edges completely!).
        float radial = saturate(1.0 - d * 0.92);
        radial = radial * radial * (3.0 - 2.0 * radial);

        // Erodes more strongly as smoke rises so it dissolves into distinct drifting wisps.
        float erodeAmt = lerp(0.55, 1.05, sway) * saturate(Shape.y * 0.85 + 0.25);
        float shapeVal = radial * 1.15 - (1.0 - puff) * erodeAmt;
        float cloud = smoothstep(0.04, 0.62, shapeVal);

        if (cloud > 0.002)
        {
            float life = saturate(1.0 - sway);
            float baseFade = saturate((h + 0.15) / max(Shape.z * 0.9, 0.12));
            float topFade = pow(max(life, 1e-4), 1.05) * smoothstep(0.0, 0.28, life);
            float softDepth = saturate((scene - t) * 1.5);

            // Airy translucent NYC rooftop steam/smoke density.
            float density = cloud * baseFade * topFade * softDepth * Motion.w * 1.45 / (0.55 + radius * 0.9);

            // Real 3D sun-offset self-shadowing gives every puff volume & sculpted creases!
            float3 sunOffset = SunDir.xyz * (radius * 0.65 * freq);
            float puffSun = SmokePuffField(np + sunOffset + float3(warp, warp * 0.65, -warp * 0.85));
            float sunOcc = saturate((puffSun - puff) * 1.85 + (1.0 - d * 0.6) * 0.45);
            float shadow = exp(-sunOcc * Motion.w * 1.75) * 0.72 + 0.28;

            float rimGlow = lerp(0.88, 1.32, saturate(d) * (0.45 + 0.55 * saturate(cosView)));
            float3 skyAmb = Ambient.rgb * lerp(0.68, 1.12, saturate(sway * 0.7 + puff * 0.3));
            float3 lit = Tint.rgb * (SunColour.rgb * (SunDir.w * shadow * phase * rimGlow) + skyAmb);

            float stepT = exp(-density * dt);
            light += transmittance * (1.0 - stepT) * lit;
            transmittance *= stepT;
            if (transmittance < 0.015)
                break;
        }
        t += dt;
    }

    float fade = SunColour.w;
    return float4(light * fade, lerp(1.0, transmittance, fade));
}
