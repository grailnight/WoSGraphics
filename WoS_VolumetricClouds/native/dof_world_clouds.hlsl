// Native exWoS volumetric cloud pass for GAME/0x88DE5C40.depth_of_field_blur.pcps.
//
// This pass runs after the scene is drawn and receives both the colour buffer
// and the depth buffer, which is what makes real volumetric clouds possible:
// the ray march is clipped by the scene depth, so skyscrapers occlude and cut
// into the layer, and flying up into the layer puts the camera inside it.
//
// The camera position is not part of the engine's constant block, so the live
// menu DLL uploads it in c22 (world space, Y up, street level = 0). Without it
// the pass falls back to the game's untouched depth of field output.

float4 gCameraAxes[3]       : register(c0);
float4 gProjMatrixZ         : register(c6);
float4 gDepthOfFieldParams  : register(c8);
sampler2D gColorSampler     : register(s0);
sampler2D gDepthSampler     : register(s1);

float4 gCloudParams : register(c20); // layer bottom, coverage, cloud size, opacity
float4 gCloudShape  : register(c21); // thickness, detail, brightness, wind speed
float4 gCloudCamera : register(c22); // camera world position, w = valid flag

#ifndef CLOUD_MARCH_STEPS
#define CLOUD_MARCH_STEPS 24
#endif

float hash13(float3 p)
{
    p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float noise3(float3 x)
{
    float3 cell = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = hash13(cell);
    float n100 = hash13(cell + float3(1.0, 0.0, 0.0));
    float n010 = hash13(cell + float3(0.0, 1.0, 0.0));
    float n110 = hash13(cell + float3(1.0, 1.0, 0.0));
    float n001 = hash13(cell + float3(0.0, 0.0, 1.0));
    float n101 = hash13(cell + float3(1.0, 0.0, 1.0));
    float n011 = hash13(cell + float3(0.0, 1.0, 1.0));
    float n111 = hash13(cell + float3(1.0, 1.0, 1.0));

    float x00 = lerp(n000, n100, f.x);
    float x10 = lerp(n010, n110, f.x);
    float x01 = lerp(n001, n101, f.x);
    float x11 = lerp(n011, n111, f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}

// Density of the cloud volume at a world position, in engine units.
float CloudDensity(float3 world, float bottom, float top, float coverage,
                   float size, float detailMix, float3 windOffset)
{
    float height = saturate((world.y - bottom) / max(top - bottom, 1.0));
    float profile = smoothstep(0.0, 0.25, height) * smoothstep(1.0, 0.55, height);
    if (profile <= 0.002)
        return 0.0;

    float3 q = world / size + windOffset;
    float shape = noise3(q) * 0.62 + noise3(q * 2.17 + 13.1) * 0.38;
    float detail = noise3(q * 5.3 + 27.7);
    shape = lerp(shape, shape * 0.75 + detail * 0.25, detailMix);

    return saturate((shape * profile - (1.0 - coverage)) * 2.4);
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float4 scene = tex2D(gColorSampler, uv);
    float rawDepth = tex2D(gDepthSampler, uv).r;

    // Preserve the alpha/CoC produced by the original game shader.
    float denom = max(abs(1.0 - rawDepth - gProjMatrixZ.z), 0.00001);
    float viewDistance = gProjMatrixZ.w / denom;
    float signedCoC = gDepthOfFieldParams.x - viewDistance;
    float coc = saturate(abs(signedCoC) * gDepthOfFieldParams.y - gDepthOfFieldParams.z);
    float originalAlpha = (signedCoC >= 0.0 ? coc : -coc) * 0.5 + 0.5;

    if (gCloudCamera.w < 0.5)
        return float4(scene.rgb, originalAlpha);

    float2 screen = uv * 2.0 - 1.0;
    float3 forward = normalize(gCameraAxes[2].xyz);
    float3 rayDir = normalize(gCameraAxes[0].xyz * screen.x
                            - gCameraAxes[1].xyz * screen.y
                            + gCameraAxes[2].xyz);

    float bottom = gCloudParams.x;
    float top = bottom + max(gCloudShape.x, 10.0);
    float coverage = saturate(gCloudParams.y);
    float size = max(gCloudParams.z, 20.0);
    float opacity = saturate(gCloudParams.w);
    float detailMix = saturate(gCloudShape.y);
    float brightness = gCloudShape.z;

    // The depth buffer stops the march, so geometry cuts into the volume.
    // Sky pixels report the far plane and let the ray run to the layer exit.
    float axial = max(dot(rayDir, forward), 0.001);
    float sceneDistance = (rawDepth >= 0.99995) ? 1.0e7 : (viewDistance / axial);

    float3 origin = gCloudCamera.xyz;
    float vertical = (abs(rayDir.y) < 0.00001) ? 0.00001 : rayDir.y;
    float toBottom = (bottom - origin.y) / vertical;
    float toTop = (top - origin.y) / vertical;
    float enter = max(min(toBottom, toTop), 0.0);
    float leave = min(max(toBottom, toTop), sceneDistance);

    if (origin.y > bottom && origin.y < top)
        enter = 0.0;
    if (leave <= enter)
        return float4(scene.rgb, originalAlpha);

    float span = min(leave - enter, 20000.0);
    float stepSize = span / CLOUD_MARCH_STEPS;

    // Wind drifts the noise field; the DLL feeds elapsed seconds in gCloudShape.w.
    float3 windOffset = float3(gCloudShape.w, 0.0, gCloudShape.w * 0.35);

    float3 sunDirection = normalize(float3(-0.40, 0.55, -0.73));
    float sunAmount = saturate(dot(rayDir, sunDirection));
    float silver = pow(sunAmount, 8.0);

    float3 shadowColor = float3(0.30, 0.35, 0.44) * brightness;
    float3 litColor = float3(1.00, 0.94, 0.84) * brightness;

    float3 scattered = 0.0;
    float transmittance = 1.0;
    float3 p = origin + rayDir * (enter + stepSize * 0.5);

    [loop]
    for (int i = 0; i < CLOUD_MARCH_STEPS; ++i)
    {
        float density = CloudDensity(p, bottom, top, coverage, size, detailMix, windOffset);
        if (density > 0.003)
        {
            // Cheap single-tap self shadowing: look one big step toward the sun.
            float toward = CloudDensity(p + sunDirection * (top - bottom) * 0.35,
                                        bottom, top, coverage, size, detailMix, windOffset);
            float lit = saturate(1.0 - toward * 1.6);
            float3 luminance = lerp(shadowColor, litColor, lit) + litColor * silver * 0.35;

            float stepTransmittance = exp(-density * stepSize * 0.02);
            scattered += transmittance * luminance * (1.0 - stepTransmittance);
            transmittance *= stepTransmittance;
            if (transmittance < 0.02)
                break;
        }
        p += rayDir * stepSize;
    }

    float cloudAlpha = (1.0 - transmittance) * opacity;
    float3 result = scene.rgb * (1.0 - cloudAlpha) + scattered * opacity;
    float resultAlpha = lerp(originalAlpha, 1.0, cloudAlpha);
    return float4(result, resultAlpha);
}
