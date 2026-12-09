#pragma once
// ImGui tabs, simple page, setup warnings, and DrawMenu().

// Each tab body is drawn inside a scrolling child so the window keeps a fixed
// size no matter how many sections a tab unfolds.
static void DrawAntiAliasTab()
{
    ImGui::SeparatorText("SMAA");
    if (ImGui::Checkbox("SMAA 1x High (native)", &WosSmaa::enabled)) {
        if (WosSmaa::enabled && WosDlss::enabled) { WosDlss::enabled = false; WriteFloatIn("DLSS", "Enabled", 0.0f); } // DLAA wants the raw image
        WriteFloatIn("SMAA", "Enabled", WosSmaa::enabled ? 1.0f : 0.0f);
    }
    ImGui::TextDisabled("%s | frames %lu | failures %lu", WosSmaa::status, WosSmaa::frames, WosSmaa::failures);

    ImGui::SeparatorText("TAA");
    bool taaChanged = ImGui::Checkbox("TAA (temporal anti-aliasing)", &WosTaa::enabled);
    if (WosTaa::enabled) {
        taaChanged |= ImGui::SliderFloat("TAA history weight", &WosTaa::feedbackMax, 0.80f, 0.98f, "%.3f");
        taaChanged |= ImGui::SliderFloat("TAA sharpen", &WosTaa::sharpen, 0.0f, 1.0f, "%.2f");
        taaChanged |= ImGui::SliderFloat("TAA jitter", &WosTaa::jitterScale, 0.0f, 1.0f, "%.2f");
        taaChanged |= ImGui::SliderFloat("TAA anti-ghosting box", &WosTaa::clipGamma, 0.75f, 3.0f, "%.2f");
        ImGui::Combo("TAA view", &WosTaa::debugView, "Normal\0Motion\0History weight\0Raw history\0\0");
    }
    if (ImGui::TreeNode("TAA: подробности")) {
        ImGui::TextWrapped("%s | frames %lu | resets %lu | skipped %lu | failures %lu", WosTaa::status, WosTaa::frames, WosTaa::historyResets, WosTaa::skipped, WosTaa::failures);
        ImGui::TextWrapped("draws jittered %lu, unjittered %lu | shaders %lu patched, %lu rejected", WosTaa::lastJitteredDraws, WosTaa::lastUnjitteredDraws, WosTaa::patchedShaders, WosTaa::rejectedShaders);
        ImGui::TreePop();
    }
    if (taaChanged) {
        if (!WosTaa::enabled && WosDlss::enabled) { WosDlss::enabled = false; WriteFloatIn("DLSS", "Enabled", 0.0f); } // DLAA needs TAA's jitter
        if (WosTaa::feedbackMin > WosTaa::feedbackMax) WosTaa::feedbackMin = WosTaa::feedbackMax;
        WriteFloatIn("TAA", "Enabled", WosTaa::enabled ? 1.0f : 0.0f);
        WriteFloatIn("TAA", "HistoryWeight", WosTaa::feedbackMax);
        WriteFloatIn("TAA", "Sharpen", WosTaa::sharpen);
        WriteFloatIn("TAA", "Jitter", WosTaa::jitterScale);
        WriteFloatIn("TAA", "ClipGamma", WosTaa::clipGamma);
    }

    ImGui::SeparatorText("DLAA (NVIDIA DLSS)");
    if (ImGui::Checkbox("DLAA (DXVK)", &WosDlss::enabled)) {
        // TAA supplies the jitter and stands in whenever DLAA cannot run.
        if (WosDlss::enabled) { WosTaa::enabled = true; WosSmaa::enabled = false; }
        WriteFloatIn("DLSS", "Enabled", WosDlss::enabled ? 1.0f : 0.0f);
        WriteFloatIn("TAA", "Enabled", WosTaa::enabled ? 1.0f : 0.0f);
        WriteFloatIn("SMAA", "Enabled", WosSmaa::enabled ? 1.0f : 0.0f);
    }
    if (WosDlss::enabled) {
        if (ImGui::Combo("DLSS mode", &WosDlss::qualityMode, "DLAA (100%)\0Quality (67%)\0Balanced (58%)\0Performance (50%)\0\0")) WriteFloatIn("DLSS", "QualityMode", float(WosDlss::qualityMode));
        if (ImGui::SliderFloat("DLSS sharpen (Vulkan CAS)", &WosDlss::casStrength, 0.0f, 1.0f, "%.2f")) WriteFloatIn("DLSS", "CasStrength", WosDlss::casStrength);
        if (ImGui::SliderFloat("Vulkan Karis Bloom", &WosDlss::bloomStrength, 0.0f, 1.5f, "%.2f")) WriteFloatIn("DLSS", "BloomStrength", WosDlss::bloomStrength);
        if (WosDlss::bloomStrength > 0.001f && ImGui::SliderFloat("Bloom threshold", &WosDlss::bloomThreshold, 0.35f, 2.0f, "%.2f")) WriteFloatIn("DLSS", "BloomThreshold", WosDlss::bloomThreshold);
        if (ImGui::SliderFloat("Vulkan Shadowed 3D Froxels", &WosDlss::froxelStrength, 0.0f, 1.0f, "%.2f")) WriteFloatIn("DLSS", "FroxelStrength", WosDlss::froxelStrength);
        if (WosDlss::froxelStrength > 0.001f && ImGui::SliderFloat("Froxel density", &WosDlss::froxelDensity, 0.0002f, 0.01f, "%.4f")) WriteFloatIn("DLSS", "FroxelDensity", WosDlss::froxelDensity);
        ImGui::Combo("DLAA view", &WosDlss::debugView, "DLAA\0Input (no AA)\0Motion vectors\0\0");
        ImGui::TextWrapped("%s", WosDlss::status);
        if (WosDlss::detail[0]) ImGui::TextDisabled("%s", WosDlss::detail);
    }
    if (ImGui::TreeNode("DLAA: подробности")) {
        ImGui::TextWrapped("preset %d (ini [DLSS] Preset, 11 = K) | frames %lu | resets %lu | skipped %lu | failures %lu | generations %lu",
                           WosDlss::preset, WosDlss::frames, WosDlss::resets, WosDlss::skipped, WosDlss::failures, WosDlss::generations);
        if (WosDlss::b.shared)
            ImGui::TextWrapped("helper: %s | GPU %.2f ms | evaluate failures %u | DXVK flush %.2f ms", WosDlss::b.shared->status, WosDlss::b.shared->gpuMs,
                               WosDlss::b.shared->evaluateFailures, WosDlss::flushMs);
        ImGui::TextDisabled("Only under DXVK (Play - DXVK Test.cmd). Logs: WoS_DLSS\\bin\\dlaa_game.log, host.log");
        ImGui::TreePop();
    }
}

static void DrawWaterTab()
{
    bool waterChanged = ImGui::Checkbox("Water reflections (shaderpack style)", &WosWaterSSR::enabled);
    if (WosWaterSSR::enabled) {
        ImGui::Spacing();
        waterChanged |= ImGui::SliderFloat("Water reflection strength", &WosWaterSSR::strength, 0.0f, 2.0f, "%.2f");
        waterChanged |= ImGui::SliderFloat("Water ripples", &WosWaterSSR::rippleStrength, 0.0f, 1.0f, "%.2f");
        waterChanged |= ImGui::SliderFloat("Water F0 (base reflectance)", &WosWaterSSR::f0, 0.0f, 0.2f, "%.3f");
        waterChanged |= ImGui::SliderFloat("Water sun glint", &WosWaterSSR::glint, 0.0f, 2.0f, "%.2f");
        waterChanged |= ImGui::SliderFloat("Water glint roughness", &WosWaterSSR::roughness, 0.03f, 0.4f, "%.3f");
        waterChanged |= ImGui::SliderFloat("Water ray length", &WosWaterSSR::maxDistance, 50.0f, 800.0f, "%.0f");
        ImGui::Combo("Water view", &WosWaterSSR::debugView, "Normal\0Ripple normal\0Reflection only\0Confidence / hit / sky\0\0");
    }
    ImGui::TextDisabled("%s | frames %lu | mask draws %lu | skipped %lu | failures %lu", WosWaterSSR::status, WosWaterSSR::frames, WosWaterSSR::lastMaskDraws, WosWaterSSR::skipped, WosWaterSSR::failures + WosWaterSSR::replayFailures);
    if (waterChanged) {
        WriteFloatIn("WaterSSR", "Enabled", WosWaterSSR::enabled ? 1.0f : 0.0f);
        WriteFloatIn("WaterSSR", "Strength", WosWaterSSR::strength);
        WriteFloatIn("WaterSSR", "Ripples", WosWaterSSR::rippleStrength);
        WriteFloatIn("WaterSSR", "F0", WosWaterSSR::f0);
        WriteFloatIn("WaterSSR", "Roughness", WosWaterSSR::roughness);
        WriteFloatIn("WaterSSR", "Glint", WosWaterSSR::glint);
        WriteFloatIn("WaterSSR", "MaxDistance", WosWaterSSR::maxDistance);
    }
}

// Smoke from chimneys: settings live in [ChimneySmoke] of clouds_menu.ini.
static void SaveChimneySmoke()
{
    WriteFloatIn("ChimneySmoke", "Enabled", WosChimneySmoke::enabled ? 1.0f : 0.0f);
    WriteFloatIn("ChimneySmoke", "Density", WosChimneySmoke::density);
    WriteFloatIn("ChimneySmoke", "Brightness", WosChimneySmoke::brightness);
    WriteFloatIn("ChimneySmoke", "PlumeHeight", WosChimneySmoke::plumeHeight);
    WriteFloatIn("ChimneySmoke", "StackHeight", WosChimneySmoke::stackHeight);
    WriteFloatIn("ChimneySmoke", "Spread", WosChimneySmoke::spread);
    WriteFloatIn("ChimneySmoke", "WindAngle", WosChimneySmoke::windAngle);
    WriteFloatIn("ChimneySmoke", "WindStrength", WosChimneySmoke::windStrength);
    WriteFloatIn("ChimneySmoke", "RiseSpeed", WosChimneySmoke::riseSpeed);
    WriteFloatIn("ChimneySmoke", "Turbulence", WosChimneySmoke::noiseStrength);
    WriteFloatIn("ChimneySmoke", "Detail", WosChimneySmoke::noiseFrequency);
    WriteFloatIn("ChimneySmoke", "MaxDistance", WosChimneySmoke::maxDistance);
    WriteFloatIn("ChimneySmoke", "StackDistance", WosChimneySmoke::stackDistance);
    WriteFloatIn("ChimneySmoke", "MaxPlumes", float(WosChimneySmoke::maxPlumes));
    WriteFloatIn("ChimneySmoke", "Steps", float(WosChimneySmoke::steps));
    for (int i = 0; i < 3; ++i) {
        char key[32];
        std::snprintf(key, sizeof(key), "HouseTint%d", i); WriteFloatIn("ChimneySmoke", key, WosChimneySmoke::houseTint[i]);
        std::snprintf(key, sizeof(key), "StackTint%d", i); WriteFloatIn("ChimneySmoke", key, WosChimneySmoke::stackTint[i]);
    }
}
static void LoadChimneySmoke()
{
    using namespace WosChimneySmoke;
    auto clamp = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)(hi, (std::max)(lo, v)) : lo; };
    enabled = ReadFloatIn("ChimneySmoke", "Enabled", 1.0f) > 0.5f;
    density = clamp(ReadFloatIn("ChimneySmoke", "Density", density), 0.0f, 4.0f);
    brightness = clamp(ReadFloatIn("ChimneySmoke", "Brightness", brightness), 0.0f, 4.0f);
    plumeHeight = clamp(ReadFloatIn("ChimneySmoke", "PlumeHeight", plumeHeight), 3.0f, 60.0f);
    stackHeight = clamp(ReadFloatIn("ChimneySmoke", "StackHeight", stackHeight), 20.0f, 400.0f);
    spread = clamp(ReadFloatIn("ChimneySmoke", "Spread", spread), 0.02f, 0.5f);
    windAngle = clamp(ReadFloatIn("ChimneySmoke", "WindAngle", windAngle), 0.0f, 360.0f);
    windStrength = clamp(ReadFloatIn("ChimneySmoke", "WindStrength", windStrength), 0.0f, 2.0f);
    riseSpeed = clamp(ReadFloatIn("ChimneySmoke", "RiseSpeed", riseSpeed), 0.0f, 8.0f);
    noiseStrength = clamp(ReadFloatIn("ChimneySmoke", "Turbulence", noiseStrength), 0.0f, 2.0f);
    noiseFrequency = clamp(ReadFloatIn("ChimneySmoke", "Detail", noiseFrequency), 0.2f, 4.0f);
    maxDistance = clamp(ReadFloatIn("ChimneySmoke", "MaxDistance", maxDistance), 50.0f, 2000.0f);
    stackDistance = clamp(ReadFloatIn("ChimneySmoke", "StackDistance", stackDistance), 200.0f, 6000.0f);
    maxPlumes = int(clamp(ReadFloatIn("ChimneySmoke", "MaxPlumes", float(maxPlumes)), 1.0f, 64.0f));
    steps = int(clamp(ReadFloatIn("ChimneySmoke", "Steps", float(steps)), 8.0f, 64.0f));
    for (int i = 0; i < 3; ++i) {
        char key[32];
        std::snprintf(key, sizeof(key), "HouseTint%d", i); houseTint[i] = clamp(ReadFloatIn("ChimneySmoke", key, houseTint[i]), 0.0f, 1.0f);
        std::snprintf(key, sizeof(key), "StackTint%d", i); stackTint[i] = clamp(ReadFloatIn("ChimneySmoke", key, stackTint[i]), 0.0f, 1.0f);
    }
}
// Street steam (SM3 port): settings live in [StreetSteam] of clouds_menu.ini.
static void LoadStreetSteam()
{
    using namespace WosStreetSteam;
    auto clamp = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)(hi, (std::max)(lo, v)) : lo; };
    enabled = ReadFloatIn("StreetSteam", "Enabled", 1.0f) > 0.5f;
    cameraSmoke = ReadFloatIn("StreetSteam", "CameraSmoke", 1.0f) > 0.5f;
    funnelSmoke = ReadFloatIn("StreetSteam", "FunnelSmoke", 1.0f) > 0.5f;
    density = clamp(ReadFloatIn("StreetSteam", "Density", density), 0.0f, 4.0f);
    brightness = clamp(ReadFloatIn("StreetSteam", "Brightness", brightness), 0.0f, 8.0f);
    ambientShare = clamp(ReadFloatIn("StreetSteam", "Ambient", ambientShare), 0.0f, 4.0f);
    sunShare = clamp(ReadFloatIn("StreetSteam", "Sun", sunShare), 0.0f, 4.0f);
    highAltitude = clamp(ReadFloatIn("StreetSteam", "HighAltitude", highAltitude), 0.0f, 1000.0f);
    funnelScale = clamp(ReadFloatIn("StreetSteam", "FunnelScale", funnelScale), 0.1f, 100.0f);
    windAngle = clamp(ReadFloatIn("StreetSteam", "WindAngle", windAngle), 0.0f, 360.0f);
    windScale = clamp(ReadFloatIn("StreetSteam", "WindScale", windScale), 0.0f, 10.0f);
    softRange = clamp(ReadFloatIn("StreetSteam", "SoftRange", softRange), 0.5f, 50.0f);
    maxDistance = clamp(ReadFloatIn("StreetSteam", "MaxDistance", maxDistance), 50.0f, 2000.0f);
    maxParticles = int(clamp(ReadFloatIn("StreetSteam", "MaxParticles", float(maxParticles)), 0.0f, 6000.0f));
}
// Cloud march resolution: settings live in [CloudLowRes] of clouds_menu.ini.
static void SaveCloudLowRes()
{
    WriteFloatIn("CloudLowRes", "Divisor", float(WosCloudLowRes::divisor));
    WriteFloatIn("CloudLowRes", "MarchedBlend", WosCloudLowRes::marchedBlend);
    WriteFloatIn("CloudLowRes", "SpatialMix", WosCloudLowRes::spatialMix);
    WriteFloatIn("CloudLowRes", "ClampExpand", WosCloudLowRes::clampExpand);
}
static void LoadCloudLowRes()
{
    using namespace WosCloudLowRes;
    auto clamp = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)(hi, (std::max)(lo, v)) : lo; };
    const int stored = int(ReadFloatIn("CloudLowRes", "Divisor", float(divisor)) + 0.5f);
    divisor = stored >= 4 ? 4 : stored >= 2 ? 2 : 1;
    marchedBlend = clamp(ReadFloatIn("CloudLowRes", "MarchedBlend", marchedBlend), 0.0f, 0.9f);
    spatialMix = clamp(ReadFloatIn("CloudLowRes", "SpatialMix", spatialMix), 0.0f, 1.0f);
    clampExpand = clamp(ReadFloatIn("CloudLowRes", "ClampExpand", clampExpand), 0.0f, 4.0f);
}
static void DrawCloudLowResSection()
{
    using namespace WosCloudLowRes;
    ImGui::SeparatorText("Разрешение облаков");
    int choice = divisor >= 4 ? 2 : divisor >= 2 ? 1 : 0;
    bool changed = ImGui::Combo("Марш облаков", &choice, "Каждый пиксель (как раньше)\0Половина + временное накопление\0Четверть + временное накопление\0\0");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Половина: за кадр маршится 1/16 пикселей экрана, остальное берётся из прошлых кадров.\n"
                          "Четверть: 1/64. Обрезка облаков зданиями всё равно считается в полном разрешении.");
    if (changed) divisor = choice == 2 ? 4 : choice == 1 ? 2 : 1;
    if (divisor >= 2) {
        changed |= ImGui::SliderFloat("Накопление", &marchedBlend, 0.0f, 0.9f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Сколько истории сохраняет пиксель, промаршированный в этом кадре.\n"
                              "Больше — глаже и меньше зерна, но медленнее реакция на смену освещения.");
        changed |= ImGui::SliderFloat("Сглаживание ожидающих", &spatialMix, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Насколько пиксели, ждущие своей очереди, тянутся к свежей интерполяции. 0 — чисто история.");
        changed |= ImGui::SliderFloat("Допуск истории", &clampExpand, 0.0f, 4.0f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Насколько история может выходить за диапазон свежих соседей. Меньше — меньше шлейфов, но видны блоки 2x2.");
    }
    ImGui::TextDisabled("%s | буфер %ux%u | марш %ux%u | кадров %lu | сбросов %lu | ошибок %lu",
                        status, bufferWidth, bufferHeight, marchWidth, marchHeight, framesRendered, historyResets, failures);
    if (changed) SaveCloudLowRes();
}

static void DrawSmokeTab()
{
    using namespace WosChimneySmoke;
    bool changed = ImGui::Checkbox("Chimney smoke", &enabled);
    if (enabled) {
        ImGui::SeparatorText("Дым");
        changed |= ImGui::SliderFloat("Плотность", &density, 0.0f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Яркость", &brightness, 0.0f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Высота шлейфа (дома)", &plumeHeight, 3.0f, 60.0f, "%.0f м");
        changed |= ImGui::SliderFloat("Высота шлейфа (заводская труба)", &stackHeight, 20.0f, 400.0f, "%.0f м");
        changed |= ImGui::SliderFloat("Расширение", &spread, 0.02f, 0.5f, "%.2f");
        changed |= ImGui::SliderFloat("Клубы", &noiseStrength, 0.0f, 2.0f, "%.2f");
        changed |= ImGui::SliderFloat("Детали клубов", &noiseFrequency, 0.2f, 4.0f, "%.2f");
        changed |= ImGui::ColorEdit3("Цвет дыма (дома)", houseTint);
        changed |= ImGui::ColorEdit3("Цвет дыма (заводская труба)", stackTint);
        ImGui::SeparatorText("Ветер");
        changed |= ImGui::SliderFloat("Направление", &windAngle, 0.0f, 360.0f, "%.0f°");
        changed |= ImGui::SliderFloat("Снос ветром", &windStrength, 0.0f, 2.0f, "%.2f");
        changed |= ImGui::SliderFloat("Скорость подъёма", &riseSpeed, 0.0f, 8.0f, "%.1f м/с");
        ImGui::SeparatorText("Качество");
        changed |= ImGui::SliderFloat("Дальность (дома)", &maxDistance, 50.0f, 2000.0f, "%.0f м");
        changed |= ImGui::SliderFloat("Дальность (заводская труба)", &stackDistance, 200.0f, 6000.0f, "%.0f м");
        changed |= ImGui::SliderInt("Шлейфов в кадре", &maxPlumes, 1, 64);
        changed |= ImGui::SliderInt("Шагов луча", &steps, 8, 64);
        if (ImGui::Button("Забыть найденные трубы")) Forget();
    }
    if (faulted && ImGui::Button("Повторить загрузку шейдера")) Reset();
    ImGui::TextDisabled("%s", status);
    ImGui::TextDisabled("труб известно %u | шлейфов в кадре %lu | совпадений %lu | VS с world %lu/%lu",
                        Known(Now()), plumesLastFrame, matchedDraws, layoutsUsable, layoutsParsed);
    if (changed) SaveChimneySmoke();
}

// Soft EFX particles: settings live in [SoftParticles] of clouds_menu.ini.
static void SaveSoftParticles()
{
    using namespace WosSoftParticles;
    WriteFloatIn("SoftParticles", "Enabled", enabled ? 1.0f : 0.0f);
    WriteFloatIn("SoftParticles", "FixNative", fixNative ? 1.0f : 0.0f);
    WriteFloatIn("SoftParticles", "SoftenPlain", softenPlain ? 1.0f : 0.0f);
    WriteFloatIn("SoftParticles", "Range", range);
    WriteFloatIn("SoftParticles", "RangePerMetre", rangePerMetre);
    WriteFloatIn("SoftParticles", "Strength", strength);
    WriteFloatIn("SoftParticles", "FeatherScale", featherScale);
}
static void LoadSoftParticles()
{
    using namespace WosSoftParticles;
    auto clamp = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)(hi, (std::max)(lo, v)) : lo; };
    enabled = ReadFloatIn("SoftParticles", "Enabled", 1.0f) > 0.5f;
    fixNative = ReadFloatIn("SoftParticles", "FixNative", 1.0f) > 0.5f;
    softenPlain = ReadFloatIn("SoftParticles", "SoftenPlain", 1.0f) > 0.5f;
    range = clamp(ReadFloatIn("SoftParticles", "Range", range), 0.05f, 8.0f);
    rangePerMetre = clamp(ReadFloatIn("SoftParticles", "RangePerMetre", rangePerMetre), 0.0f, 0.1f);
    strength = clamp(ReadFloatIn("SoftParticles", "Strength", strength), 0.0f, 1.0f);
    featherScale = clamp(ReadFloatIn("SoftParticles", "FeatherScale", featherScale), 0.25f, 8.0f);
}
// Night reflections (SM3 cube): settings live in [NightReflection] of clouds_menu.ini.
static void SaveNightReflection()
{
    using namespace WosNightReflection;
    WriteFloatIn("NightReflection", "Mode", float(mode));
    WriteFloatIn("NightReflection", "NightZenith", nightZenith);
    WriteFloatIn("NightReflection", "DayZenith", dayZenith);
}
// Day/night cycle (native clock tick restored): [DayCycle] of clouds_menu.ini.
static void SaveDayCycle()
{
    WriteFloatIn("DayCycle", "Enabled", WosDayCycle::enabled ? 1.0f : 0.0f);
    WriteFloatIn("DayCycle", "Rate", float(WosDayCycle::rate));
    WriteFloatIn("DayCycle", "MoveSun", WosDayCycle::moveSun ? 1.0f : 0.0f);
}
static void LoadDayCycle()
{
    WosDayCycle::enabled = ReadFloatIn("DayCycle", "Enabled", WosDayCycle::enabled ? 1.0f : 0.0f) > 0.5f;
    WosDayCycle::moveSun = ReadFloatIn("DayCycle", "MoveSun", WosDayCycle::moveSun ? 1.0f : 0.0f) > 0.5f;
    WosDayCycle::rate = int((std::min)((std::max)(ReadFloatIn("DayCycle", "Rate", float(WosDayCycle::rate)), 1.0f), 3600.0f) + 0.5f);
}
// Night street lamps: [NightLamps] of clouds_menu.ini.
static void SaveNightLamps()
{
    using namespace WosNightLamps;
    WriteFloatIn("NightLamps", "Mode", float(mode));
    WriteFloatIn("NightLamps", "MaxLights", float(maxLights));
    WriteFloatIn("NightLamps", "Intensity", intensity);
    WriteFloatIn("NightLamps", "RangeTall", rangeTall);
    WriteFloatIn("NightLamps", "RangeShort", rangeShort);
    WriteFloatIn("NightLamps", "MaxDistance", maxDistance);
    WriteFloatIn("NightLamps", "ShaftScale", shaftScale);
    WriteFloatIn("NightLamps", "ColorR", color[0]);
    WriteFloatIn("NightLamps", "ColorG", color[1]);
    WriteFloatIn("NightLamps", "ColorB", color[2]);
}
static void LoadNightLamps()
{
    using namespace WosNightLamps;
    auto rd = [](const char* key, float v, float lo, float hi) { return (std::min)((std::max)(ReadFloatIn("NightLamps", key, v), lo), hi); };
    mode = int(rd("Mode", float(mode), 0.0f, 2.0f) + 0.5f);
    maxLights = int(rd("MaxLights", float(maxLights), 0.0f, 14.0f) + 0.5f);
    intensity = rd("Intensity", intensity, 0.0f, 50.0f);
    rangeTall = rd("RangeTall", rangeTall, 1.0f, 60.0f);
    rangeShort = rd("RangeShort", rangeShort, 1.0f, 60.0f);
    maxDistance = rd("MaxDistance", maxDistance, 10.0f, 500.0f);
    shaftScale = rd("ShaftScale", shaftScale, 0.0f, 2.0f);
    color[0] = rd("ColorR", color[0], 0.0f, 4.0f);
    color[1] = rd("ColorG", color[1], 0.0f, 4.0f);
    color[2] = rd("ColorB", color[2], 0.0f, 4.0f);
}
static void LoadNightReflection()
{
    using namespace WosNightReflection;
    auto clamp = [](float v, float lo, float hi) { return std::isfinite(v) ? (std::min)(hi, (std::max)(lo, v)) : lo; };
    mode = int(clamp(ReadFloatIn("NightReflection", "Mode", float(mode)), 0.0f, 2.0f) + 0.5f);
    nightZenith = clamp(ReadFloatIn("NightReflection", "NightZenith", nightZenith), 0.0f, 10.0f);
    dayZenith = (std::max)(nightZenith, clamp(ReadFloatIn("NightReflection", "DayZenith", dayZenith), 0.0f, 10.0f));
}
static void DrawParticlesTab()
{
    using namespace WosSoftParticles;
    bool changed = ImGui::Checkbox("Soft particles", &enabled);
    if (enabled) {
        ImGui::SeparatorText("Эффекты игры с мягкими краями (zfeather) и декали");
        changed |= ImGui::Checkbox("Дать им настоящую глубину сцены", &fixNative);
        ImGui::TextDisabled("На PC игра подсовывает им мусор вместо глубины: такие частицы пропадают.");
        if (fixNative) changed |= ImGui::SliderFloat("Ширина края (множитель)", &featherScale, 0.25f, 8.0f, "%.2fx");
        ImGui::SeparatorText("Обычные частицы (дым, пыль, искры)");
        changed |= ImGui::Checkbox("Смягчать пересечения с геометрией", &softenPlain);
        if (softenPlain) {
            changed |= ImGui::SliderFloat("Ширина края", &range, 0.05f, 8.0f, "%.2f м");
            changed |= ImGui::SliderFloat("Прибавка с расстоянием", &rangePerMetre, 0.0f, 0.1f, "%.3f м/м");
            changed |= ImGui::SliderFloat("Сила", &strength, 0.0f, 1.0f, "%.2f");
        }
    }
    if (faulted && ImGui::Button("Повторить")) Reset();
    ImGui::TextDisabled("%s", status);
    ImGui::TextDisabled("zfeather %lu/%lu | обычные %lu/%lu | декали %lu/%lu | копий глубины %lu",
                        diag.handled[kFeather], diag.seen[kFeather], diag.handled[kPlain], diag.seen[kPlain],
                        diag.handled[kDecal], diag.seen[kDecal], diag.copies);
    ImGui::TextDisabled("пропущено: не основной вид %lu, нет камеры %lu, непрозрачные %lu, другой VS %lu",
                        diag.notMain, diag.noCamera, diag.opaque, diag.otherVS);
    if (changed) SaveSoftParticles();
}

// The deferred tabs all live behind the one master switch on the Свет tab.
// Say so instead of showing a dead panel.
static bool DeferredGate()
{
    if (WosDeferred::enabled) return true;
    ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.20f, 1.0f), "Отложенное освещение выключено");
    ImGui::TextWrapped("Включите «Deferred direct lighting» на вкладке «Свет» — без него эти настройки не действуют.");
    return false;
}

static void DrawDeferredLightTab(bool &deferredChanged)
{
    deferredChanged |= ImGui::Checkbox("Deferred direct lighting", &WosDeferred::enabled);
    ImGui::TextDisabled("%s", WosDeferred::status);
    if (!WosDeferred::enabled) return;

    ImGui::Spacing();
    deferredChanged |= ImGui::SliderFloat("Direct light intensity", &WosDeferred::intensity, 0.f, 3.f);
    deferredChanged |= ImGui::SliderFloat("Direct specular intensity", &WosDeferred::specularIntensity, 0.f, 2.f);
    deferredChanged |= ImGui::Combo("Deferred view", &WosDeferred::debugView, "Normal\0Direct light\0Surface coverage\0Normals\0Contact shadow\0Cascade shadow\0Cascade index\0Cloud shadow\0Ambient visibility\0");
    if (WosDeferred::debugView != 0)
        ImGui::TextColored(ImVec4(1.f, .7f, .2f, 1.f), "DIAGNOSTIC VIEW - choose Normal for gameplay");

    ImGui::SeparatorText("Ambient occlusion");
    ImGui::TextWrapped("Multiplies the engine environment term only. Sun and point lights are separate quantities in the resolve and are never touched.");
    deferredChanged |= ImGui::SliderFloat("Ambient occlusion", &WosDeferred::ambientStrength, 0.f, 1.f);
    if (WosDeferred::ambientStrength > 0.f) {
        deferredChanged |= ImGui::SliderFloat("Occlusion radius", &WosDeferred::ambientRadius, .5f, 32.f);
        deferredChanged |= ImGui::SliderFloat("Occlusion distance", &WosDeferred::ambientDistance, 20.f, 600.f);
        deferredChanged |= ImGui::SliderFloat("Occlusion bias", &WosDeferred::ambientBias, 0.f, .5f);
        deferredChanged |= ImGui::Checkbox("Sky height map (off-screen occluders)", &WosSkyHeight::enabled);
        if (WosSkyHeight::enabled) {
            deferredChanged |= ImGui::SliderFloat("Sky ray length", &WosSkyHeight::rayLength, 4.f, 120.f);
            deferredChanged |= ImGui::SliderFloat("Height map extent", &WosSkyHeight::extent, 64.f, 1024.f);
            deferredChanged |= ImGui::SliderInt("Height map interval", &WosSkyHeight::interval, 1, 30);
            ImGui::TextDisabled("%s (renders %u, binds %u)", WosSkyHeight::status, WosSkyHeight::renders, WosSkyHeight::binds);
        }
    }

    ImGui::SeparatorText("Soft lamp light");
    deferredChanged |= ImGui::SliderFloat("Lamp falloff smoothness", &WosDeferred::lampSmooth, 0.f, 1.f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = the game's linear falloff, 1 = smoothstep: soft edges, no kink at the range.");
    deferredChanged |= ImGui::SliderFloat("Lamp highlight reduction", &WosDeferred::lampSpecularCut, 0.f, 1.f);
    deferredChanged |= ImGui::SliderFloat("Lamp brightness reduction", &WosDeferred::lampDim, 0.f, .9f);
    deferredChanged |= ImGui::SliderFloat("Lamp radius scale", &WosDeferred::lampRadiusScale, 1.f, 2.f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Wider pools. Above 1 a pool can end at a mesh edge: the game picks each draw's lights by their native range.");

    ImGui::SeparatorText("Specular antialiasing");
    deferredChanged |= ImGui::SliderFloat("Specular AA strength", &WosDeferred::specularAA, 0.f, 4.f);
    if (WosDeferred::specularAA > 0) {
        deferredChanged |= ImGui::SliderFloat("Specular AA clamp", &WosDeferred::specularAAClamp, 0.f, 1.f);
        deferredChanged |= ImGui::SliderFloat("Specular AA edge", &WosDeferred::specularAAEdge, .005f, 1.f);
    }
    ImGui::TextDisabled("0 = off. Most visible with a low RoughnessFloor.");

    ImGui::SeparatorText("Material classes");
    deferredChanged |= ImGui::SliderFloat("Material class strength", &WosMaterialClasses::strength, 0.f, 1.f);
    if (WosMaterialClasses::strength > 0) {
        if (!WosMaterialClasses::loaded)
            ImGui::TextDisabled("texture_classes.bin not loaded: every surface uses the mask estimate.");
        else
            ImGui::TextDisabled("%u of %u primary draws classified, %u facades (windows as glass)",
                                WosMaterialClasses::lastClassified, WosMaterialClasses::lastSeen,
                                WosMaterialClasses::lastFacadeDraws);
        deferredChanged |= ImGui::SliderFloat("Rain smooths classes", &WosMaterialClasses::rainPull, 0.f, 1.f);
        if (ImGui::TreeNode("Class table (floor, ceiling, metal, reflectance)")) {
            for (unsigned c = 1; c < WosMaterialClasses::ClassCount; ++c) {
                if (!WosMaterialClasses::IsRow(c)) continue;
                ImGui::PushID(int(c));
                char label[64];
                std::snprintf(label, sizeof(label), "%s (%u)", WosMaterialClasses::Names[c], WosMaterialClasses::lastClassDraws[c]);
                deferredChanged |= ImGui::SliderFloat4(label, WosMaterialClasses::table[c], 0.f, 1.f, "%.2f");
                ImGui::PopID();
            }
            if (ImGui::Button("Reset class table")) {
                std::memcpy(WosMaterialClasses::table, WosMaterialClasses::defaults, sizeof(WosMaterialClasses::table));
                deferredChanged = true;
            }
            ImGui::TreePop();
        }
    }
    ImGui::TextDisabled("0 = off. Facade walls stay on the estimate; their windows use glass.");
    ImGui::TextDisabled("symbiote: goo reflects in its own violet specular colour.");

    ImGui::SeparatorText("PBR sky lighting");
    deferredChanged |= ImGui::Checkbox("Sky lighting", &WosSkyIBL::enabled);
    if (WosSkyIBL::enabled) {
        deferredChanged |= ImGui::SliderFloat("Sky diffuse", &WosSkyIBL::diffuseStrength, 0.f, 2.f);
        deferredChanged |= ImGui::SliderFloat("Sky reflections", &WosSkyIBL::specularStrength, 0.f, 3.f);
        ImGui::TextDisabled("Sky captures: %u, draws: %u", WosSkyIBL::captures, WosSkyIBL::binds);
        if (ImGui::TreeNode("Материалы (roughness и металл)")) {
            deferredChanged |= ImGui::SliderFloat("RoughnessFloor", &WosSkyIBL::material[0], float(0.05f), float(1));
            deferredChanged |= ImGui::SliderFloat("RoughnessCeiling", &WosSkyIBL::material[1], float(.05f), float(1));
            deferredChanged |= ImGui::SliderFloat("RoughnessVariance", &WosSkyIBL::material[2], float(0), float(1));
            deferredChanged |= ImGui::SliderFloat("DielectricF0", &WosSkyIBL::material[3], float(.001f), float(.16f));
            deferredChanged |= ImGui::SliderFloat("MetalStrength", &WosSkyIBL::material[4], float(0), float(1));
            deferredChanged |= ImGui::SliderFloat("MetalThreshold", &WosSkyIBL::material[5], float(0), float(1));
            deferredChanged |= ImGui::SliderFloat("MetalWidth", &WosSkyIBL::material[6], float(.01f), float(1));
            deferredChanged |= ImGui::SliderFloat("MetalTint", &WosSkyIBL::material[7], float(0), float(1));
            ImGui::TreePop();
        }
    }
}

static void DrawShadowTab(bool &deferredChanged)
{
    if (!DeferredGate()) return;

    ImGui::SeparatorText("Каскадные тени солнца");
    deferredChanged |= ImGui::Checkbox("Four dynamic cascades (PCSS)", &WosCascadeShadow::enabled);
    ImGui::TextDisabled("%s", WosCascadeShadow::status);
    if (WosCascadeShadow::enabled) {
        deferredChanged |= ImGui::Combo("Cascade mode", &WosCascadeShadow::mode, "Off\0Combine with native\0Replace native\0");
        int cascadeResolution = WosCascadeShadow::resolution >= 2048 ? 2 : (WosCascadeShadow::resolution >= 1024 ? 1 : 0);
        if (ImGui::Combo("Cascade resolution", &cascadeResolution, "512\0" "1024\0" "2048\0")) {
            WosCascadeShadow::resolution = cascadeResolution == 2 ? 2048 : (cascadeResolution == 1 ? 1024 : 512);
            deferredChanged = true;
        }
        deferredChanged |= ImGui::SliderFloat("Cascade distance", &WosCascadeShadow::distance, 20.f, 400.f);
        deferredChanged |= ImGui::Combo("Cascade stagger", &WosCascadeShadow::stagger, "Off (all every frame)\0Far pair alternates\0Aggressive (1 of 2, far 1 of 4)\0");
        ImGui::TextDisabled("Cascades refreshed last frame: %u of 4, forced early: %u", WosCascadeShadow::staggerUpdated, WosCascadeShadow::staggerForced);
#ifndef WOS_RELEASE_UI
        deferredChanged |= ImGui::Checkbox("SA district shadow casters", &WosCascadeShadow::saCasters);
        ImGui::TextDisabled("SA casters: %u available, %u draws, %u culled", WosShadowWork::cpuLast.saAvailable, WosShadowWork::cpuLast.saDraws, WosShadowWork::cpuLast.saCulled);
#endif
        deferredChanged |= ImGui::SliderFloat("Sun angular size", &WosCascadeShadow::sunAngle, 0.f, .2f);
        deferredChanged |= ImGui::SliderFloat("Blocker search distance", &WosCascadeShadow::searchDistance, 1.f, 120.f);
        deferredChanged |= ImGui::SliderFloat("Cascade depth bias", &WosCascadeShadow::depthBias, 0.f, 2.f);
        deferredChanged |= ImGui::SliderFloat("Cascade normal bias", &WosCascadeShadow::normalBias, 0.f, 8.f);
        deferredChanged |= ImGui::SliderFloat("Cascade strength", &WosCascadeShadow::strength, 0.f, 1.f);
        deferredChanged |= ImGui::Checkbox("Temporal PCSS (TAA/DLAA)", &WosCascadeShadow::temporalPcss);
        deferredChanged |= ImGui::Checkbox("Fast PCSS (8+12 taps)", &WosCascadeShadow::fastPcss);
    }

    ImGui::SeparatorText("Тени локальных источников");
    deferredChanged |= ImGui::Checkbox("Local light shadow maps", &WosLocalShadow::enabled);
    ImGui::TextDisabled("%s", WosLocalShadow::status);
    if (WosLocalShadow::enabled) {
        deferredChanged |= ImGui::SliderFloat("Local emitter radius", &WosLocalShadow::emitterRadius, 0.f, 1.f);
        deferredChanged |= ImGui::SliderFloat("Local shadow bias", &WosLocalShadow::bias, .001f, .2f);
        ImGui::TextDisabled("Local maps: %u lights, %u draws, %u skipped, %u failures", WosLocalShadow::count, WosLocalShadow::draws, WosLocalShadow::skipped, WosLocalShadow::failures);
    }

    ImGui::SeparatorText("Контактные тени");
    deferredChanged |= ImGui::Checkbox("Contact shadows (screen space)", &WosDeferred::contactEnabled);
    if (WosDeferred::contactEnabled) {
        deferredChanged |= ImGui::SliderFloat("Contact length", &WosDeferred::contactLength, .05f, 10.f);
        deferredChanged |= ImGui::SliderFloat("Contact thickness", &WosDeferred::contactThickness, .01f, 10.f);
        deferredChanged |= ImGui::SliderInt("Contact steps", &WosDeferred::contactSteps, 2, 32);
        deferredChanged |= ImGui::SliderFloat("Contact strength", &WosDeferred::contactStrength, 0.f, 1.f);
        deferredChanged |= ImGui::SliderFloat("Contact bias", &WosDeferred::contactBias, 0.f, 1.f);
        deferredChanged |= ImGui::SliderFloat("Contact max pixels", &WosDeferred::contactPixels, 4.f, 256.f);
        deferredChanged |= ImGui::SliderFloat("Contact softness", &WosDeferred::contactSoftness, 0.f, 1.f);
        deferredChanged |= ImGui::SliderFloat("Contact thickness growth", &WosDeferred::contactThicknessGrowth, 0.f, .1f);
        deferredChanged |= ImGui::Checkbox("Contact temporal noise (needs TAA)", &WosDeferred::contactTemporal);
    }

    ImGui::SeparatorText("Облака и солнце");
    deferredChanged |= ImGui::Checkbox("Cloud cover blocks the sun", &WosCloudLight::enabled);
    ImGui::TextDisabled("%s", WosCloudLight::Status());
    if (WosCloudLight::enabled) {
        deferredChanged |= ImGui::SliderFloat("Cloud sun blocking", &WosCloudLight::blocking, 0.f, 1.f);
        ImGui::TextDisabled("Sun transmittance now: %.2f", WosCloudLight::Transmittance());
    }
    deferredChanged |= ImGui::Checkbox("Cloud shadows on the city", &WosCloudShadow::enabled);
    ImGui::TextDisabled("%s", WosCloudShadow::Status());
    if (WosCloudShadow::enabled) {
        deferredChanged |= ImGui::SliderFloat("Cloud shadow strength", &WosCloudShadow::strength, 0.f, 1.f);
        deferredChanged |= ImGui::SliderInt("Cloud shadow samples", &WosCloudShadow::steps, 1, 16);
        deferredChanged |= ImGui::SliderFloat("Least sun under a solid deck", &WosCloudShadow::minimum, 0.f, 1.f);
        deferredChanged |= ImGui::Checkbox("Compensate the uniform blocking", &WosCloudShadow::compensate);
        ImGui::TextWrapped("With compensation on the march alone decides the direct sun; the uniform blocking above still scales the shafts and the sky inscatter.");
    }
}

static void DrawVolumetricTab(bool &deferredChanged)
{
    if (!DeferredGate()) return;

    deferredChanged |= ImGui::Checkbox("Volumetric sun shafts", &WosVolumetric::enabled);
    ImGui::TextDisabled("%s", WosVolumetric::status);

    ImGui::SeparatorText("Свет фонарей в воздухе");
    deferredChanged |= ImGui::Checkbox("Lamp light shafts", &WosVolumetric::localEnabled);
    if (WosVolumetric::localEnabled) {
        ImGui::TextDisabled("Lights: %u seen, %u drawn, %u through cube shadows", WosVolumetric::lastShaftObserved, WosVolumetric::lastShaftCount, WosVolumetric::lastShaftShadowed);
        deferredChanged |= ImGui::SliderFloat("Lamp density", &WosVolumetric::localDensity, 0.f, .5f, "%.3f");
        deferredChanged |= ImGui::SliderFloat("Lamp strength", &WosVolumetric::localStrength, 0.f, 8.f);
        deferredChanged |= ImGui::SliderFloat("Lamp core radius", &WosVolumetric::localCore, .1f, 10.f);
        deferredChanged |= ImGui::SliderFloat("Lamp radius scale", &WosVolumetric::localRadiusScale, .25f, 3.f);
        deferredChanged |= ImGui::SliderInt("Lamp max lights", &WosVolumetric::localMaxLights, 1, 24);
        deferredChanged |= ImGui::SliderInt("Lamp shadow samples", &WosVolumetric::localShadowSteps, 0, 48);
        deferredChanged |= ImGui::SliderFloat("Lamp max distance", &WosVolumetric::localMaxDistance, 20.f, 1000.f);
        if (!WosLocalShadow::enabled)
            ImGui::TextWrapped("Beams cut by geometry need \"Local light shadow maps\" on; without them every lamp is a soft glow.");
        ImGui::TextWrapped("\"Shaft view: Shafts only\" below shows the lamps alone too.");
    }
    if (!WosVolumetric::enabled && !WosVolumetric::localEnabled) return;

    ImGui::SeparatorText("Лучи");
    deferredChanged |= ImGui::SliderInt("Shaft samples", &WosVolumetric::steps, 4, 64);
    deferredChanged |= ImGui::SliderFloat("Shaft distance", &WosVolumetric::distance, 20.f, 600.f);
    deferredChanged |= ImGui::SliderFloat("Shaft density", &WosVolumetric::density, 0.f, .2f);
    deferredChanged |= ImGui::SliderFloat("Shaft strength", &WosVolumetric::strength, 0.f, 4.f);
    deferredChanged |= ImGui::SliderFloat("Shaft forward scattering", &WosVolumetric::anisotropy, 0.f, .95f);
    deferredChanged |= ImGui::SliderFloat("Shaft edge rejection", &WosVolumetric::rejection, 0.f, 4.f);
    deferredChanged |= ImGui::Combo("Shaft view", &WosVolumetric::debugView, "Normal\0Shafts only\0");

    ImGui::SeparatorText("Атмосферный туман");
    deferredChanged |= ImGui::Checkbox("Atmospheric fog", &WosVolumetric::fogEnabled);
    if (WosVolumetric::fogEnabled) {
        deferredChanged |= ImGui::SliderFloat("Fog density", &WosVolumetric::fogDensity, 0.f, .01f, "%.5f");
        deferredChanged |= ImGui::SliderFloat("Fog start", &WosVolumetric::fogStart, 0.f, 500.f);
        deferredChanged |= ImGui::SliderFloat("Fog distance", &WosVolumetric::fogDistance, 20.f, 2000.f);
        deferredChanged |= ImGui::ColorEdit3("Fog ambient colour", WosVolumetric::fogColour);
        deferredChanged |= ImGui::Checkbox("Height fog", &WosVolumetric::fogHeightEnabled);
        if (WosVolumetric::fogHeightEnabled) {
            deferredChanged |= ImGui::DragFloat("Fog base height", &WosVolumetric::fogBaseHeight, 1.f, -10000.f, 10000.f, "%.1f");
            deferredChanged |= ImGui::SliderFloat("Fog height falloff", &WosVolumetric::fogHeightFalloff, 0.f, .2f, "%.4f");
            ImGui::TextWrapped("World height: full density below base, thinning above. Zero falloff gives uniform fog.");
        }
    }
}

static void DrawRainTab(bool &deferredChanged)
{
    if (!DeferredGate()) return;

    deferredChanged |= ImGui::Checkbox("Wet roads and suit (experimental)", &WosDeferred::rainEnabled);
    if (!WosDeferred::rainEnabled) return;
    ImGui::Spacing();
    deferredChanged |= ImGui::SliderFloat("Rainfall", &WosDeferred::rainfallIntensity, 0, 1);
    deferredChanged |= ImGui::SliderFloat("Wetness", &WosDeferred::rainWetness, 0, 1);
    deferredChanged |= ImGui::SliderFloat("Puddle coverage", &WosDeferred::rainPuddles, 0, 1);
    deferredChanged |= ImGui::SliderFloat("Puddle size", &WosDeferred::rainSize, .2f, 30);
    deferredChanged |= ImGui::SliderFloat("Rain ripples", &WosDeferred::rainRipples, 0, 1);
    deferredChanged |= ImGui::SliderFloat("Puddle reflections", &WosDeferred::rainReflections, 0, 1);
}

static void DrawIndirectTab()
{
    ImGui::TextDisabled("%s", WosIndirect::status);
    if (!WosIndirect::enabled) {
        ImGui::TextWrapped("SSGI сейчас неактивен — ползунки появятся, когда проход включится.");
        return;
    }
    ImGui::Spacing();
    if (!WosIndirect::V2::loaded) WosIndirect::V2::Load();
    {
        auto &v = WosIndirect::V2::s;
        bool v2 = v.version == 2;
        bool changed = ImGui::Checkbox("SSGI v2 (visibility mask, Proper Shaders scheme)", &v2);
        v.version = v2 ? 2 : 1;
        if (v2) {
            int res = v.divisor >= 4 ? 1 : 0;
            if (ImGui::Combo("SSGI v2 trace resolution", &res, "Half\0Quarter\0\0")) { v.divisor = res ? 4 : 2; changed = true; }
            changed |= ImGui::SliderFloat("SSGI v2 intensity", &v.intensity, 0.f, 8.f);
            changed |= ImGui::SliderFloat("SSGI v2 radius", &v.radius, .5f, 20.f);
            changed |= ImGui::SliderInt("SSGI v2 slices", &v.slices, 1, 8);
            changed |= ImGui::SliderInt("SSGI v2 steps", &v.steps, 4, 16);
            changed |= ImGui::SliderFloat("SSGI v2 thickness", &v.thickness, 0.f, 3.f);
            changed |= ImGui::SliderFloat("SSGI v2 saturation", &v.saturation, 0.f, 2.f);
            changed |= ImGui::SliderFloat("SSGI v2 max indirect", &v.maxIndirect, .1f, 20.f);
            changed |= ImGui::SliderFloat("SSGI v2 multi-bounce", &v.multiBounce, 0.f, 1.f);
            changed |= ImGui::SliderFloat("SSGI v2 emissive boost", &v.emissiveStrength, 0.f, 4.f);
            changed |= ImGui::SliderFloat("SSGI v2 history weight", &v.historyWeight, 0.f, .98f);
            changed |= ImGui::SliderFloat("SSGI v2 anti-ghosting clamp", &v.clamp, 0.f, 4.f);
            ImGui::SliderFloat("SSGI max distance", &WosIndirect::maxDistance, 40.f, 400.f);
            ImGui::Combo("SSGI v2 view", &v.debugView, "Normal\0Added light x8\0Visibility (AO)\0Gathered light x8\0\0");
            if (changed) WosIndirect::V2::Save();
            ImGui::TextDisabled("Trace %ux%u, %u mip levels%s | history %u reprojected / %u restarted",
                                WosIndirect::V2::tw, WosIndirect::V2::th, WosIndirect::V2::levels,
                                WosIndirect::V2::mipsOk ? "" : " (mips off)", WosIndirect::historyFrames, WosIndirect::historyResets);
            return;
        }
        if (changed) WosIndirect::V2::Save();
    }
    ImGui::SliderFloat("SSGI bounce strength", &WosIndirect::bounce, 0.f, 1.5f);
    ImGui::SliderFloat("SSGI ray length", &WosIndirect::radius, 2.f, 20.f);
    ImGui::SliderFloat("SSGI max distance", &WosIndirect::maxDistance, 40.f, 400.f);
    bool ssgiChanged = ImGui::SliderFloat("SSGI history frames", &WosIndirect::ssgiHistory, 4.f, 48.f, "%.0f");
    ssgiChanged |= ImGui::SliderFloat("SSGI anti-ghosting", &WosIndirect::ssgiAntiGhost, 0.f, 1.f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Higher: stale bounce light fades faster, slightly more noise. 0 = off.");
    ssgiChanged |= ImGui::SliderFloat("SSGI multi-bounce", &WosIndirect::ssgiMultiBounce, 0.f, 1.f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Light already bounced once is bounced again next frame (PTGI-like). 0 = single bounce.");
    if (ssgiChanged) WosIndirect::SaveSSGISettings();
    ImGui::Combo("SSGI view", &WosIndirect::debugView, "Normal\0Added light x8\0History length\0");
    if (WosIndirect::debugView != 0)
        ImGui::TextColored(ImVec4(1.f, .7f, .2f, 1.f), "DIAGNOSTIC VIEW - choose Normal for gameplay");
    ImGui::TextDisabled("SSGI history: %u reprojected / %u restarted", WosIndirect::historyFrames, WosIndirect::historyResets);
}

static void DrawDiagnosticsTab(bool &deferredChanged)
{
    ImGui::SeparatorText("Проходы движка");
    ImGui::TextWrapped("%s", WosProbe::status);
    ImGui::TextWrapped("%s", WosPCSS::status);
    ImGui::TextWrapped("PCSS draws last frame: %u", WosPCSS::lastHits);
    ImGui::TextWrapped("%s", WosNormals::status);
    ImGui::TextWrapped("%s", WosCascadeProbe::status);
    ImGui::TextWrapped("%s | draws: %u", WosCascadeMaterial::status, WosCascadeMaterial::lastHits);

    ImGui::SeparatorText("Профилирование");
    deferredChanged |= ImGui::Checkbox("GPU profiler (timestamps)", &WosDeferredGpu::enabled);
    ImGui::TextWrapped("%s", WosDeferredGpu::status);
    if (ImGui::Checkbox("Eligibility state cache", &WosDeferredShadow::requested)) {
        WosDeferredShadow::SetEnabled(WosDeferredShadow::requested);
        deferredChanged = true;
    }
    ImGui::TextWrapped("%s", WosDeferredShadow::status);

    ImGui::SeparatorText("Streaming poll");
    if (WosStreaming::active) {
        int ms = WosStreaming::pollMs;
        if (ImGui::SliderInt("Пауза опроса стримера, мс", &ms, 1, 5)) WosStreaming::Apply(ms);
        ImGui::TextDisabled("1 — быстрее подгрузка районов и текстур, 5 — как в оригинале");
    }
    ImGui::TextWrapped("%s", WosStreaming::status);

    ImGui::SeparatorText("Трек камеры");
    if (g_recording)
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.2f, 1.0f), "F4: идёт запись, кадров: %d", static_cast<int>(g_track.size()));
    else
        ImGui::TextDisabled("F4: записать трек камеры");
}

// --- simple page ---------------------------------------------------------------
// One page for players: a quality level, a switch per effect, the weather and
// the tone mapper. Everything it touches is the same variable the advanced tabs
// edit, saved to the same ini keys, so the two views never disagree.
#ifdef WOS_RELEASE_UI
#define WOS_UI(ru, en) en
#else
#define WOS_UI(ru, en) ru
#endif

static bool g_menu_advanced = false;

struct QualityLevel {
    const char *name;
    bool cascades; int cascadeResolution; float cascadeDistance; int cascadeStagger; bool fastPcss;
    bool localShadows;
    bool contact; int contactSteps;
    float ambient; bool skyHeight;
    bool shafts; int shaftSteps;
    int cloudShadowSteps;
    int cloudDivisor;
    float waterDistance;
};
// High is the configuration the renderer was tuned and profiled with. Optimal
// keeps Ultra 2048 cascades and 6-step clouds while using temporal PCSS (8+12),
// stagger 1, and temporal 16-step volumetrics/contact shadows for max FPS.
static const QualityLevel kQualityLevels[] = {
    { "Low",     false,  512, 150.f, 2, true,  false, false,  8, 0.f, false, false, 12, 1, 4, 300.f },
    { "Medium",  true,  1024, 200.f, 2, true,  true,  true,   8, 1.f, false, true,  12, 2, 2, 500.f },
    { "High",    true,  1024, 400.f, 1, true,  true,  true,  16, 1.f, true,  true,  16, 3, 2, 800.f },
    { "Optimal", true,  2048, 400.f, 1, true,  true,  true,  16, 1.f, true,  true,  16, 6, 2, 800.f },
    { "Ultra",   true,  2048, 400.f, 0, false, true,  true,  24, 1.f, true,  true,  32, 6, 2, 800.f },
};
static const int kQualityCount = static_cast<int>(sizeof(kQualityLevels) / sizeof(kQualityLevels[0]));
static float g_ambient_restore = 1.0f;

static void ApplyQuality(const QualityLevel &q)
{
    WosDeferred::enabled = true;
    WosCascadeShadow::enabled = q.cascades;
    if (q.cascades && WosCascadeShadow::mode == 0) WosCascadeShadow::mode = 2;
    WosCascadeShadow::resolution = q.cascadeResolution;
    WosCascadeShadow::distance = q.cascadeDistance;
    WosCascadeShadow::stagger = q.cascadeStagger;
    WosCascadeShadow::temporalPcss = true;
    WosCascadeShadow::fastPcss = q.fastPcss;
    WosLocalShadow::enabled = q.localShadows;
    WosDeferred::contactEnabled = q.contact;
    WosDeferred::contactSteps = q.contactSteps;
    if (q.ambient > 0.f && WosDeferred::ambientStrength <= 0.f) WosDeferred::ambientStrength = g_ambient_restore;
    if (q.ambient <= 0.f && WosDeferred::ambientStrength > 0.f) { g_ambient_restore = WosDeferred::ambientStrength; WosDeferred::ambientStrength = 0.f; }
    WosSkyHeight::enabled = q.skyHeight;
    WosVolumetric::enabled = q.shafts;
    WosVolumetric::steps = q.shaftSteps;
    WosCloudShadow::steps = q.cloudShadowSteps;
    WosCloudLowRes::divisor = q.cloudDivisor;
    WosWaterSSR::maxDistance = q.waterDistance;
    WosDeferred::SaveSettings();
    WosDeferred::WriteStatus(true);
    SaveCloudLowRes();
    WriteFloatIn("WaterSSR", "MaxDistance", WosWaterSSR::maxDistance);
}

// The level the current settings equal, or -1 once anything was tuned by hand.
static int CurrentQuality()
{
    for (int i = 0; i < kQualityCount; ++i) {
        const QualityLevel &q = kQualityLevels[i];
        if (!WosDeferred::enabled || WosCascadeShadow::enabled != q.cascades || WosLocalShadow::enabled != q.localShadows ||
            WosDeferred::contactEnabled != q.contact || (WosDeferred::ambientStrength > 0.f) != (q.ambient > 0.f) ||
            WosSkyHeight::enabled != q.skyHeight || WosVolumetric::enabled != q.shafts ||
            WosCloudShadow::steps != q.cloudShadowSteps || WosCloudLowRes::divisor != q.cloudDivisor ||
            std::fabs(WosWaterSSR::maxDistance - q.waterDistance) > 0.5f)
            continue;
        if (q.cascades && (WosCascadeShadow::resolution != q.cascadeResolution ||
                           std::fabs(WosCascadeShadow::distance - q.cascadeDistance) > 0.5f ||
                           WosCascadeShadow::stagger != q.cascadeStagger ||
                           WosCascadeShadow::fastPcss != q.fastPcss))
            continue;
        if (q.contact && WosDeferred::contactSteps != q.contactSteps) continue;
        if (q.shafts && WosVolumetric::steps != q.shaftSteps) continue;
        return i;
    }
    return -1;
}

static void Experimental()
{
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.20f, 1.0f), "%s", WOS_UI("(эксперимент)", "(experimental)"));
}

static void DrawSimplePage(bool &changed, bool &deferredChanged)
{
    ImGui::SeparatorText(WOS_UI("Качество", "Quality"));
    const int current = CurrentQuality();
    for (int i = 0; i < kQualityCount; ++i) {
        if (i) ImGui::SameLine();
        const bool active = i == current;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(kQualityLevels[i].name, ImVec2(90.0f, 0.0f))) ApplyQuality(kQualityLevels[i]);
        if (active) ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", current < 0 ? WOS_UI("свои настройки", "custom") : "");
    ImGui::TextDisabled("%s", WOS_UI("Игра упирается в процессор: ниже уровень - меньше проходов теней.",
                                     "The game is CPU-bound: lower levels mostly skip shadow passes."));

    ImGui::SeparatorText(WOS_UI("Эффекты", "Effects"));
    deferredChanged |= ImGui::Checkbox(WOS_UI("Новое освещение (deferred)", "Enhanced lighting"), &WosDeferred::enabled);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", WOS_UI("Главный выключатель: тени, AO, материалы, лучи и туман работают только с ним.",
                                       "Master switch: shadows, AO, materials, sun shafts and fog need it."));
    ImGui::BeginDisabled(!WosDeferred::enabled);
    if (ImGui::BeginTable("##effects", 2)) {
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Тени солнца", "Sun shadows"), &WosCascadeShadow::enabled);
        if (WosCascadeShadow::enabled && WosCascadeShadow::mode == 0) WosCascadeShadow::mode = 2;
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Тени фонарей", "Lamp shadows"), &WosLocalShadow::enabled);
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Контактные тени", "Contact shadows"), &WosDeferred::contactEnabled);
        ImGui::TableNextColumn();
        bool ambient = WosDeferred::ambientStrength > 0.f;
        if (ImGui::Checkbox(WOS_UI("Ambient occlusion", "Ambient occlusion"), &ambient)) {
            if (ambient) WosDeferred::ambientStrength = g_ambient_restore > 0.f ? g_ambient_restore : 1.f;
            else { g_ambient_restore = WosDeferred::ambientStrength; WosDeferred::ambientStrength = 0.f; }
            deferredChanged = true;
        }
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Свет и отражения неба", "Sky light and reflections"), &WosSkyIBL::enabled);
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Тени облаков", "Cloud shadows"), &WosCloudShadow::enabled);
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Лучи солнца", "Sun shafts"), &WosVolumetric::enabled);
        ImGui::TableNextColumn();
        deferredChanged |= ImGui::Checkbox(WOS_UI("Атмосферный туман", "Atmospheric fog"), &WosVolumetric::fogEnabled);
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    if (ImGui::Checkbox(WOS_UI("Отражения в воде", "Water reflections"), &WosWaterSSR::enabled))
        WriteFloatIn("WaterSSR", "Enabled", WosWaterSSR::enabled ? 1.0f : 0.0f);

    int aa = WosDlss::enabled ? 4 : (WosSmaa::enabled ? 1 : 0) | (WosTaa::enabled ? 2 : 0);
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::Combo(WOS_UI("Сглаживание", "Anti-aliasing"), &aa, WOS_UI("Нет\0SMAA\0TAA\0SMAA + TAA\0DLAA (DXVK)\0\0", "Off\0SMAA\0TAA\0SMAA + TAA\0DLAA (DXVK)\0\0"))) {
        // DLAA runs on TAA's jitter, and TAA stands in whenever DLAA cannot run.
        WosDlss::enabled = aa == 4;
        WosSmaa::enabled = aa != 4 && (aa & 1) != 0;
        WosTaa::enabled = aa == 4 || (aa & 2) != 0;
        WriteFloatIn("SMAA", "Enabled", WosSmaa::enabled ? 1.0f : 0.0f);
        WriteFloatIn("TAA", "Enabled", WosTaa::enabled ? 1.0f : 0.0f);
        WriteFloatIn("DLSS", "Enabled", WosDlss::enabled ? 1.0f : 0.0f);
    }
    if (WosDlss::enabled) {
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::Combo(WOS_UI("DLSS \xd1\x80\xd0\xb5\xd0\xb6\xd0\xb8\xd0\xbc", "DLSS mode"), &WosDlss::qualityMode, "DLAA (100%)\0Quality (67%)\0Balanced (58%)\0Performance (50%)\0\0"))
            WriteFloatIn("DLSS", "QualityMode", float(WosDlss::qualityMode));
        ImGui::TextDisabled("%s", WosTaa::faulted ? "DLAA needs TAA's jitter, and TAA has stopped" : WosDlss::status);
    }

    ImGui::BeginDisabled(!WosDeferred::enabled);
    deferredChanged |= ImGui::Checkbox(WOS_UI("Дождь: мокрые улицы и лужи", "Rain: wet streets and puddles"), &WosDeferred::rainEnabled);
    if (WosDeferred::rainEnabled) {
        ImGui::SetNextItemWidth(200.0f);
        deferredChanged |= ImGui::SliderFloat(WOS_UI("Сила дождя", "Rainfall"), &WosDeferred::rainfallIntensity, 0.f, 1.f, "%.2f");
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText(WOS_UI("Погода", "Weather"));
    {
        const char *preview = g_selected_preset >= 0 && g_selected_preset < static_cast<int>(g_presets.size())
                                  ? g_presets[g_selected_preset].name.c_str() : WOS_UI("(свои облака)", "(custom clouds)");
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo(WOS_UI("Облака", "Clouds"), preview)) {
            for (int index = 0; index < static_cast<int>(g_presets.size()); ++index) {
                ImGui::PushID(index);
                if (ImGui::Selectable(g_presets[index].name.c_str(), index == g_selected_preset)) {
                    g_selected_preset = index;
                    ApplyPreset(g_presets[index]);
                    changed = true;
                }
                if (ImGui::IsItemHovered() && !g_presets[index].description.empty())
                    ImGui::SetTooltip("%s", g_presets[index].description.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }

    ImGui::SeparatorText(WOS_UI("Изображение", "Image"));
    ImGui::SetNextItemWidth(200.0f);
    changed |= ImGui::Combo(WOS_UI("Тонмаппер", "Tone mapper"), &g_lighting.tone_mode,
                            WOS_UI("Как в игре\0AgX\0ACES\0\0", "Original\0AgX\0ACES\0\0"));
    if (g_lighting.tone_mode != 0) {
        ImGui::SetNextItemWidth(200.0f);
        changed |= ImGui::SliderFloat(WOS_UI("Экспозиция, EV", "Exposure, EV"), &g_lighting.exposure_ev, -3.0f, 3.0f, "%.2f");
    }
    if (ImGui::Checkbox(WOS_UI("Нативный HDR Karis Bloom (5-mip)", "Native HDR Karis Bloom (5-mip)"), &WosKarisBloom::enabled))
        WriteFloatIn("KarisBloom", "Enabled", WosKarisBloom::enabled ? 1.0f : 0.0f);
    if (WosKarisBloom::enabled) {
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::SliderFloat(WOS_UI("Сила блума", "Bloom strength"), &WosKarisBloom::strength, 0.0f, 1.8f, "%.2f"))
            WriteFloatIn("KarisBloom", "Strength", WosKarisBloom::strength);
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::SliderFloat(WOS_UI("Порог блума", "Bloom threshold"), &WosKarisBloom::threshold, 0.20f, 2.50f, "%.2f"))
            WriteFloatIn("KarisBloom", "Threshold", WosKarisBloom::threshold);
    }

    ImGui::SeparatorText(WOS_UI("Экспериментальное", "Experimental"));
    ImGui::BeginDisabled(!WosDeferred::enabled);
    if (ImGui::Checkbox(WOS_UI("Свет фонарей в воздухе", "Lamp light shafts"), &WosVolumetric::localEnabled)) {
        WosLocalShadow::collectForShafts = WosVolumetric::localEnabled;
        deferredChanged = true;
    }
    Experimental();
    ImGui::EndDisabled();
    bool ssgi = WosIndirect::enabled;
    if (ImGui::Checkbox(WOS_UI("Отражённый свет (SSGI)", "Bounce light (SSGI)"), &ssgi)) {
        WosIndirect::enabled = ssgi;
        WosIndirect::Reset();
        if (ssgi) WosCascadeProbe::Reset();
        deferredChanged = true;
    }
    Experimental();
    if (ImGui::Checkbox(WOS_UI("Дым из труб", "Chimney smoke"), &WosChimneySmoke::enabled)) SaveChimneySmoke();
    Experimental();
    if (ImGui::Checkbox(WOS_UI("Мягкие частицы", "Soft particles"), &WosSoftParticles::enabled)) SaveSoftParticles();
    Experimental();
    bool nightReflection = WosNightReflection::mode != 0;
    if (ImGui::Checkbox(WOS_UI("Ночные отражения в окнах", "Night window reflections"), &nightReflection)) {
        WosNightReflection::mode = nightReflection ? 1 : 0;
        SaveNightReflection();
    }
    Experimental();
    if (ImGui::Checkbox(WOS_UI("Цикл дня и ночи", "Day/night cycle"), &WosDayCycle::enabled)) SaveDayCycle();
    Experimental();
    if (WosDayCycle::enabled) {
        if (ImGui::SliderInt(WOS_UI("Скорость (игровых сек/сек)", "Speed (game s per s)"), &WosDayCycle::rate, 1, 600)) SaveDayCycle();
        if (ImGui::Checkbox(WOS_UI("Солнце и луна движутся", "Sun and moon move"), &WosDayCycle::moveSun)) SaveDayCycle();
        const unsigned daySeconds = WosDayCycle::seconds % 86400;
        const int hour = int(daySeconds / 3600), minute = int(daySeconds / 60 % 60);
        ImGui::Text("%s %02d:%02d  %s", WOS_UI("Время", "Time"), hour, minute, WosDayCycle::tod);
        if (ImGui::Button("-1h")) WosDayCycle::SetTime(hour - 1, minute);
        ImGui::SameLine();
        if (ImGui::Button("+1h")) WosDayCycle::SetTime(hour + 1, minute);
        ImGui::SameLine();
        if (ImGui::Button("06:00")) WosDayCycle::SetTime(6, 0);
        ImGui::SameLine();
        if (ImGui::Button("12:00")) WosDayCycle::SetTime(12, 0);
        ImGui::SameLine();
        if (ImGui::Button("18:00")) WosDayCycle::SetTime(18, 0);
        ImGui::SameLine();
        if (ImGui::Button("00:00")) WosDayCycle::SetTime(0, 0);
    }
    {
        bool lampsOn = WosNightLamps::mode != 0;
        if (ImGui::Checkbox(WOS_UI("Фонари ночью", "Street lamps at night"), &lampsOn)) {
            WosNightLamps::mode = lampsOn ? 1 : 0;
            SaveNightLamps();
        }
        Experimental();
        if (lampsOn) {
            if (ImGui::SliderFloat(WOS_UI("Яркость фонарей", "Lamp brightness"), &WosNightLamps::intensity, 0.0f, 25.0f, "%.1f")) SaveNightLamps();
            if (ImGui::SliderInt(WOS_UI("Фонарей в кадре", "Lamps lit at once"), &WosNightLamps::maxLights, 1, 14)) SaveNightLamps();
        }
    }

    ImGui::Spacing();
    ImGui::TextDisabled("%s", WOS_UI("Тонкая настройка каждого эффекта - в расширенном режиме.",
                                     "Fine-tune every effect in Advanced settings."));
}

// Our sky, cloud and bloom shaders are exWoS mod folders; without them listed
// in exWoS.config.ini none of the effects has a pass to attach to. Say so and
// offer to add the lines, instead of leaving a menu that changes nothing.
static std::string ExWosConfigPath()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_module, path, MAX_PATH);
    std::string result(path);
    result.resize(result.find_last_of("\\/") + 1);
    return result + "exWoS\\exWoS.config.ini";
}

static std::string g_setup_status;

static void DrawSetupWarnings()
{
    // A few seconds of frames: the city and its post-process are drawn by then.
    if (!g_mod_shaders_seen && g_frame_index > 600) {
        const std::string config = ExWosConfigPath();
        const bool haveConfig = GetFileAttributesA(config.c_str()) != INVALID_FILE_ATTRIBUTES;
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.35f, 1.0f), "%s",
                           WOS_UI("Шейдеры мода не загружены - эффекты не работают.", "Mod shaders are not loaded - effects are inactive."));
        if (!haveConfig) {
            ImGui::TextWrapped("%s", WOS_UI("Не найден exWoS (exWoS\\exWoS.config.ini). Установите exWoS, затем перезапустите игру.",
                                            "exWoS was not found (exWoS\\exWoS.config.ini). Install exWoS, then restart the game."));
        } else {
            ImGui::TextWrapped("%s", WOS_UI("В exWoS.config.ini не включены Clouds_LiveMenu, GtaStyleLighting и Sky_NoLegacy.",
                                            "Clouds_LiveMenu, GtaStyleLighting and Sky_NoLegacy are not enabled in exWoS.config.ini."));
            if (ImGui::Button(WOS_UI("Включить их в exWoS.config.ini", "Enable them in exWoS.config.ini"))) {
                const bool ok = WritePrivateProfileStringA("mods", "Clouds_LiveMenu", "30", config.c_str()) &&
                                WritePrivateProfileStringA("mods", "GtaStyleLighting", "40", config.c_str()) &&
                                WritePrivateProfileStringA("mods", "Sky_NoLegacy", "50", config.c_str()) &&
                                WritePrivateProfileStringA("effects", "BloomPipeline", "1", config.c_str());
                g_setup_status = ok ? WOS_UI("Готово. Перезапустите игру.", "Done. Restart the game.")
                                    : WOS_UI("Не удалось записать exWoS.config.ini.", "Could not write exWoS.config.ini.");
            }
        }
        if (!g_setup_status.empty()) ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.45f, 1.0f), "%s", g_setup_status.c_str());
        ImGui::Separator();
    } else if (g_mod_shaders_seen && g_frame_index > 600 && !g_volumetric_last && g_cam_valid) {
        ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.20f, 1.0f), "%s",
                           WOS_UI("Включите Depth of Field в настройках графики игры: без него нет облаков и тумана.",
                                  "Enable Depth of Field in the game's graphics options: clouds and fog need it."));
        ImGui::Separator();
    }
}

static void DrawMenu()
{
    ImGui::SetNextWindowSize(ImVec2(520.0f, 620.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin(WOS_UI("WoS - Live Settings", "WoS Graphics"), &g_menu_visible, ImGuiWindowFlags_NoCollapse);

    bool changed = false;
    bool deferredChanged = false;

    // Reserve the footer first: the tab body is a child that fills whatever is
    // left, so every tab scrolls on its own and the window never jumps size.
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing();

    if (ImGui::Checkbox(WOS_UI("Расширенные настройки", "Advanced settings"), &g_menu_advanced))
        WriteFloatIn("Menu", "Advanced", g_menu_advanced ? 1.0f : 0.0f);
    ImGui::Separator();
    DrawSetupWarnings();

    if (!g_menu_advanced) {
        ImGui::BeginChild("##simple", ImVec2(0.0f, -footer), false);
        DrawSimplePage(changed, deferredChanged);
        ImGui::EndChild();
    } else if (ImGui::BeginTabBar("wos_tabs", ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_TabListPopupButton)) {
        struct Tab { const char *name; int id; };
        static const Tab tabs[] = {
            {"Пресеты", 0}, {"Облака", 1}, {"Атмосфера", 2}, {"Свет", 3},
            {"Тени", 4}, {"Туман", 5}, {"Дождь", 6}, {"Вода", 7},
            {"Сглаживание", 8}, {"GI", 9}, {"Дым", 11}, {"Частицы", 12},
#ifndef WOS_RELEASE_UI
            {"Диагностика", 10},
#endif
        };
        for (const Tab &tab : tabs) {
            if (!ImGui::BeginTabItem(tab.name)) continue;
            ImGui::BeginChild("##body", ImVec2(0.0f, -footer), false);
            switch (tab.id) {
            case 0: DrawPresetTab(changed); break;
            case 1: DrawVolumeTab(changed); break;
            case 2: DrawLightingTab(changed); break;
            case 3: DrawDeferredLightTab(deferredChanged); break;
            case 4: DrawShadowTab(deferredChanged); break;
            case 5: DrawVolumetricTab(deferredChanged); break;
            case 6: DrawRainTab(deferredChanged); break;
            case 7: DrawWaterTab(); break;
            case 11: DrawSmokeTab(); break;
            case 12: DrawParticlesTab(); break;
            case 8: DrawAntiAliasTab(); break;
            case 9: DrawIndirectTab(); break;
            default: DrawDiagnosticsTab(deferredChanged); break;
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::Separator();
    ImGui::TextDisabled("%s", WOS_UI("F3 — меню, F4 — трек камеры. Изменения применяются и сохраняются сразу.",
                                     "F3: this menu. Changes apply and save immediately."));

    if (deferredChanged) { WosDeferred::SaveSettings(); WosDeferred::WriteStatus(true); }
    if (changed) SaveSettings();
    ImGui::End();
}

