#define NOMINMAX
#include "day_cycle.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace WosDayCycle;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s (line %d)\n", #c, __LINE__); ++fails; } } while (0)

static float Elev(const float d[3]) {
    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    return std::asin(std::fabs(d[1]) / l) * 180.0f / 3.14159265f;
}

static float CyclicDiff4(float a, float b) {
    float d = std::fabs(a - b);
    return d > 2.0f ? 4.0f - d : d;
}

int main() {
    const float base[3] = { 0.265f, 0.866f, -0.424f };   // live native direction, 2026-10-05
    float d[3];

    // --- 1. Sun & moon arc geometry ---
    SunArc(base, 12.0f, d);
    CHECK(std::fabs(d[0] - base[0]) < 1e-4f && std::fabs(d[1] - base[1]) < 1e-4f && std::fabs(d[2] - base[2]) < 1e-4f);
    SunArc(base, 0.0f, d);                               // the moon at its highest
    CHECK(std::fabs(d[1] - base[1]) < 1e-4f);
    SunArc(base, kSunriseHour, d);                       // 05:30 handover right on horizon clamp
    CHECK(std::fabs(Elev(d) - minElevation) < 0.05f);
    SunArc(base, kSunsetHour, d);                        // 18:30 handover right on horizon clamp
    CHECK(std::fabs(Elev(d) - minElevation) < 0.05f);
    float e6[3], e18[3];
    SunArc(base, 6.5f, e6);
    SunArc(base, 17.5f, e18);
    CHECK(std::fabs(Elev(e6) - Elev(e18)) < 0.05f);      // symmetric about noon
    CHECK(e6[0] * e18[0] + e6[2] * e18[2] < 0.0f);       // rises and sets on opposite sides
    float m22[3], m02[3];
    SunArc(base, 22.0f, m22);
    SunArc(base, 2.0f, m02);
    CHECK(std::fabs(Elev(m22) - Elev(m02)) < 0.05f);     // moon symmetric about midnight
    CHECK(m22[0] * m02[0] + m22[2] * m02[2] < 0.0f);
    SunArc(base, 9.0f, d);
    CHECK(Elev(d) > minElevation && Elev(d) < Elev(base));
    const float down[3] = { -0.265f, -0.866f, 0.424f };  // stored the other way round keeps its sign
    SunArc(down, 9.0f, d);
    CHECK(d[1] < 0.0f);

    // --- 2. 24-hour Phase4 curve continuity and key anchors ---
    CHECK(std::fabs(Phase4(0.0f) - 0.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(6.0f) - 1.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(12.0f) - 2.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(18.0f) - 3.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(23.0f) - 0.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(3.0f) - 0.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(10.0f) - 2.0f) < 1e-5f);
    CHECK(std::fabs(Phase4(14.0f) - 2.0f) < 1e-5f);

    float maxPhaseStep = 0.0f;
    for (int m = 0; m < 1440; ++m) {
        const float h0 = float(m) / 60.0f;
        const float h1 = float((m + 1) % 1440) / 60.0f;
        const float step = CyclicDiff4(Phase4(h0), Phase4(h1));
        maxPhaseStep = (std::max)(maxPhaseStep, step);
    }
    CHECK(maxPhaseStep < 0.025f);

    // --- 3. NoonSkyWeight continuity & Act 3 preservation ---
    CHECK(std::fabs(NoonSkyWeightFor(0.0f, 0)) < 1e-5f);
    CHECK(std::fabs(NoonSkyWeightFor(6.0f, 0)) < 1e-5f);
    CHECK(std::fabs(NoonSkyWeightFor(12.0f, 0) - 1.0f) < 1e-5f);
    CHECK(std::fabs(NoonSkyWeightFor(12.0f, 1) - 1.0f) < 1e-5f);
    CHECK(std::fabs(NoonSkyWeightFor(18.0f, 0)) < 1e-5f);
    float maxNoonStep = 0.0f;
    for (int m = 0; m < 1440; ++m) {
        const float h0 = float(m) / 60.0f;
        const float h1 = float((m + 1) % 1440) / 60.0f;
        CHECK(NoonSkyWeightFor(h0, 2) == 0.0f);          // Act 3 symbiote sky untouched
        maxNoonStep = (std::max)(maxNoonStep, std::fabs(NoonSkyWeightFor(h0, 0) - NoonSkyWeightFor(h1, 0)));
    }
    CHECK(maxNoonStep < 0.015f);

    // --- 4. Direct sun/moon handover at 05:30 and 18:30 (zero jump across 180-deg flip) ---
    CHECK(SunFade(kSunriseHour) == 0.0f && SunFade(kSunsetHour) == 0.0f);
    CHECK(MoonFade(kSunriseHour) == 0.0f && MoonFade(kSunsetHour) == 0.0f);
    CHECK(std::fabs(SunFade(12.0f) - 1.0f) < 1e-5f && SunFade(0.0f) == 0.0f);
    CHECK(std::fabs(MoonFade(0.0f) - 1.0f) < 1e-5f && MoonFade(12.0f) == 0.0f);
    CHECK(SunFade(6.0f) > 0.85f && SunFade(18.0f) > 0.85f);

    // Real WoS Act 0 OUTDOORS sun color/intensity keys (0=midnight, 1=dawn, 2=noon, 3=sunset)
    const float sunColKeys[16] = {
        0.55f, 0.65f, 0.90f, 1.0f,
        1.00f, 0.60f, 0.35f, 1.0f,
        1.00f, 0.96f, 0.90f, 1.0f,
        1.00f, 0.45f, 0.22f, 1.0f
    };
    const float sunIntKeys[4] = { 0.85f, 1.15f, 1.40f, 1.25f };
    float prevCol[3] = {}, rawCol[3] = {};
    EvalDirectLight4(sunColKeys, sunIntKeys, 0.0f, true, prevCol, rawCol);
    float maxLightStep = 0.0f;
    for (int m = 1; m <= 1440; ++m) {
        const float h = float(m % 1440) / 60.0f;
        float col[3] = {};
        EvalDirectLight4(sunColKeys, sunIntKeys, h, true, col, rawCol);
        // Raw colour must stay strictly positive so sunBestScore stays valid across zero crossings.
        CHECK(rawCol[0] + rawCol[1] + rawCol[2] > 0.1f);
        for (int c = 0; c < 3; ++c) {
            maxLightStep = (std::max)(maxLightStep, std::fabs(col[c] - prevCol[c]));
            prevCol[c] = col[c];
        }
    }
    CHECK(maxLightStep < 0.09f);
    // Exact zero at both handover instants
    float handoff[3] = {};
    EvalDirectLight4(sunColKeys, sunIntKeys, kSunriseHour, true, handoff, rawCol);
    CHECK(handoff[0] == 0.0f && handoff[1] == 0.0f && handoff[2] == 0.0f);
    EvalDirectLight4(sunColKeys, sunIntKeys, kSunsetHour, true, handoff, rawCol);
    CHECK(handoff[0] == 0.0f && handoff[1] == 0.0f && handoff[2] == 0.0f);

    // --- 5. General cyclic track interpolation (N=8 SM3_Fog g2 & N=24 hourly fog) ---
    const float g2Keys[8] = { 4.0f, 2.5f, 1.0f, 2.0f, 2.0f, 1.0f, 2.5f, 4.0f };
    for (int k = 0; k < 8; ++k) {
        CHECK(std::fabs(EvalFloatTrack(g2Keys, 8, float(k) * 3.0f) - g2Keys[k]) < 1e-4f);
    }
    float maxG2Step = 0.0f;
    for (int m = 0; m < 1440; ++m) {
        const float v0 = EvalFloatTrack(g2Keys, 8, float(m) / 60.0f);
        const float v1 = EvalFloatTrack(g2Keys, 8, float((m + 1) % 1440) / 60.0f);
        CHECK(v0 >= 1.0f - 1e-5f && v0 <= 4.0f + 1e-5f); // zero overshoot
        maxG2Step = (std::max)(maxG2Step, std::fabs(v0 - v1));
    }
    CHECK(maxG2Step < 0.025f);

    float fog24[24 * 4] = {};
    for (int h = 0; h < 24; ++h) {
        const float day = (h >= 7 && h <= 17) ? 0.8f : ((h == 6 || h == 18) ? 0.55f : 0.12f);
        fog24[h * 4 + 0] = day;
        fog24[h * 4 + 1] = day * 0.9f;
        fog24[h * 4 + 2] = 0.25f + day * 0.7f;
        fog24[h * 4 + 3] = 0.0f;
    }
    float maxFogStep = 0.0f;
    for (int m = 0; m < 1440; ++m) {
        float c0[4], c1[4];
        EvalVec4Track(fog24, 24, float(m) / 60.0f, c0);
        EvalVec4Track(fog24, 24, float((m + 1) % 1440) / 60.0f, c1);
        for (int c = 0; c < 3; ++c) {
            CHECK(c0[c] >= 0.0f && c0[c] <= 1.0f);
            maxFogStep = (std::max)(maxFogStep, std::fabs(c0[c] - c1[c]));
        }
    }
    CHECK(maxFogStep < 0.02f);

    std::printf("elevation 06:30 %.1f  09:00 %.1f  12:00 %.1f\n",
                Elev(e6), [&] { float t[3]; SunArc(base, 9.0f, t); return Elev(t); }(), Elev(base));
    std::printf("max 1-min steps: phase=%.4f noonW=%.4f light=%.4f g2=%.4f fog24=%.4f\n",
                maxPhaseStep, maxNoonStep, maxLightStep, maxG2Step, maxFogStep);
    std::printf(fails ? "FAILED %d\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}
