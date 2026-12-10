#include "../cloud_sun_sync.h"
#include "WoS_Deferred/smaa_native/smaa_runtime.h"
#include <windows.h>
#include <intrin.h>
#include <mmsystem.h>
#include <d3d9.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cctype>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "WoS_VolumetricClouds/tools/imgui/imgui.h"
#include "WoS_VolumetricClouds/tools/imgui/backends/imgui_impl_win32.h"
#include "WoS_VolumetricClouds/tools/imgui/backends/imgui_impl_dx9.h"

static HMODULE g_module = nullptr;
static HWND g_window = nullptr;
static WNDPROC g_original_wndproc = nullptr;
static bool g_menu_visible = false;
static bool g_imgui_ready = false;
static IDirect3DPixelShader9 *g_current_shader = nullptr;
// The game grabs the mouse through DirectInput in exclusive mode, so the OS cursor
// never moves. We steer our own cursor from the raw DirectInput deltas instead.
static bool g_di_mouse_seen = false;
static float g_cursor_x = 0.0f;
static float g_cursor_y = 0.0f;
static bool g_cursor_placed = false;
static bool g_di_buttons[3] = {};
static float g_di_wheel = 0.0f;
static std::unordered_map<void *, int> g_di_devices;
// Camera tracker (F4 toggles). Records the first eight vertex shader constant
// registers of the first world draw in each frame, so the registers that follow
// the camera can be told apart from the ones that only look like a matrix.
struct CameraSample {
    int frame;
    float registers[32];
};
static std::vector<CameraSample> g_track;
static bool g_recording = false;
static bool g_track_sampled = false;
static int g_frame_index = 0;
static std::unordered_map<IDirect3DPixelShader9 *, int> g_shader_kinds;

// The sky shader still carries the old flat cloud layer, which the volumetric
// march replaced. Every preset already shipped it at zero opacity, so the
// sliders are gone and the constants below keep it switched off for good.

// World-space height fog and sun shafts, evaluated inside the bloom composite.
// Distances are in world units, matching the packed camera position.
struct LightingSettings {
    float fog_density = 0.45f;
    float fog_falloff = 0.012f;      // per world unit
    float fog_base_height = 0.0f;    // absolute world height of the fog base
    float fog_start = 6.0f;          // world units of clear near field
    float fog_max = 0.90f;
    float fog_color[3] = { 0.62f, 0.66f, 0.72f };
    float fog_style = 1.0f;          // share of the fog colour taken from the style's native fog
    float inscatter_color[3] = { 1.00f, 0.84f, 0.62f };
    float inscatter = 0.55f;
    float inscatter_focus = 6.0f;
    float sky_haze = 0.60f;

    float sun_dir[3] = { 0.265f, 0.866f, -0.424f };  // the engine's measured day sun
    float shaft_strength = 0.85f;
    float shaft_length = 0.55f;
    float shaft_threshold = 0.32f;

    float fov = 70.0f;               // vertical FOV in degrees
    bool enabled = true;
    int debug_view = 0;              // 0 off, 1 fog, 2 world height, 3 camera status

    // Tone mapper of the bloom composite, see native/wos_tonemap.hlsli.
    int tone_mode = 1;               // 0 GTA (original chain), 1 AgX, 2 ACES
    float exposure_ev = 0.0f;        // compensation on top of the auto exposure
    float exposure_min_ev = -8.0f;   // how far a bright scene may be stopped down
    float exposure_max_ev = 0.5f;    // how far a dark scene may be opened up
    float agx_punch = 0.0f;
    float grade_amount = 0.5f;       // share of the GTA film grade in AgX and ACES
} g_lighting;

// Captured render camera. The engine keeps it in vertex shader constants c0..c2
// of the world geometry shaders, packed as (axis.xyz, position.component), with
// the third row pointing away from the view direction.
static float g_cam_right[3] = { 1.0f, 0.0f, 0.0f };
static float g_cam_up[3] = { 0.0f, 1.0f, 0.0f };
static float g_cam_forward[3] = { 0.0f, 0.0f, 1.0f };
// The volumetric pass works in engine world units: street level is y = 0 and
// rooftops sit around y = 210, so the layer starts just above the skyline.
struct VolumetricSettings {
    float bottom = 260.0f;
    float thickness = 260.0f;
    float coverage = 0.52f;
    float size = 420.0f;
    float opacity = 0.95f;
    float detail = 0.45f;
    float brightness = 1.00f;
    float wind = 8.0f;
    // Share of the shadow-side light taken from the active sky palette, i.e.
    // from the WoSTweaks style, instead of the stock blue. Presets set it.
    float style_tint = 0.80f;
} g_volumetric;
// The frame's native sky palette: gFogColor, gHorizonColor and gZenithColor
// (c5..c7) of the rvb_skybox draw. WoSTweaks styles write their sky and fog
// colours into the engine, and this is where they surface on the GPU side, so
// capturing them here is what lets clouds and fog follow the active style
// without knowing which style it is. Held across frames without a sky draw.
struct StylePalette {
    float fog[3] = {};
    float horizon[3] = {};
    float zenith[3] = {};
    bool valid = false;
} g_style_palette;
// Refreshed once per frame by WosCascadeShadowBridge::Arm. The lighting
// constants below are built long before any deferred header is included, so
// the cloud attenuation reaches them through this value rather than a call.
static float g_cloud_sun_transmittance = 1.0f;
// Set by the draw that uploads the cloud layer constants and consumed once per
// presented frame by the frame-end bridge. Neither of the engine's own frame
// flags can be used for this: g_volumetric_seen is reset by every EndScene, and
// g_frame_index counts EndScene calls rather than presented frames, so both
// read false or stale by the time the bridge runs.
static bool g_cloud_params_seen = false;
// The exact c20/c21 payload of the draw above. The cloud shadow evaluates the
// same density field, so it must march the same layer, not a copy of the menu
// values that may have moved since.
static float g_cloud_layer[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
static float g_cloud_frame_wind = 0.0f;
static float g_cloud_shape[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
// One-frame dump (F6) of the post-processing chain: which pixel shaders the
// engine actually runs, and what is bound to their sampler stages. Needed
// because the depth-of-field pass this mod targeted turned out never to run.
static FILE *g_dump_file = nullptr;
static ULONGLONG g_dump_until = 0;
static std::unordered_map<IDirect3DPixelShader9 *, int> g_dumped_shaders;

static bool g_volumetric_seen = false;
static bool g_volumetric_last = false;

static float g_cam_pos[3] = {};
static bool g_cam_valid = false;
static bool g_cam_captured_this_frame = false;

// Depth texture and projection constants, borrowed from the depth-of-field blur
// pass. That pass is the only place the engine binds both together, and it runs
// before the bloom composite, so the bloom shader can reuse them.
static IDirect3DBaseTexture9 *g_depth_texture = nullptr;
static bool g_depth_captured_this_frame = false;
static float g_far_plane = 0.0f;
static float g_tan_half_x = 0.0f;
static float g_tan_half_y = 0.0f;
static bool g_frustum_valid = false;
static float g_proj_z[4] = {};
static bool g_depth_valid = false;

using Direct3DCreate9Fn = IDirect3D9 *(WINAPI *)(UINT);
using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
using ResetFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
using EndSceneFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *);
using SetPixelShaderFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, IDirect3DPixelShader9 *);
using DrawPrimitiveFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitiveFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DrawPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, UINT, const void *, UINT);
using DrawIndexedPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE *)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, UINT, UINT, UINT,
                                                              const void *, D3DFORMAT, const void *, UINT);

static Direct3DCreate9Fn g_original_d3d_create9 = nullptr;
static CreateDeviceFn g_original_create_device = nullptr;
static ResetFn g_original_reset = nullptr;
static EndSceneFn g_original_end_scene = nullptr;
static EndSceneFn g_original_begin_scene = nullptr;
static SetPixelShaderFn g_original_set_pixel_shader = nullptr;
using SetVertexShaderFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,IDirect3DVertexShader9*);
using SetTextureFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,DWORD,IDirect3DBaseTexture9*);
using CreatePixelShaderFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,const DWORD*,IDirect3DPixelShader9**);
using CreateVertexShaderFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,const DWORD*,IDirect3DVertexShader9**);
using CreateTextureFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DTexture9**,HANDLE*);
static SetVertexShaderFn g_original_set_vertex_shader=nullptr;
static SetTextureFn g_original_set_texture=nullptr;
static CreatePixelShaderFn g_original_create_pixel_shader=nullptr;
static CreateVertexShaderFn g_original_create_vertex_shader=nullptr;
static CreateTextureFn g_original_create_texture=nullptr;
static DrawPrimitiveFn g_original_draw_primitive = nullptr;
static DrawIndexedPrimitiveFn g_original_draw_indexed_primitive = nullptr;
static DrawPrimitiveUPFn g_original_draw_primitive_up = nullptr;
static DrawIndexedPrimitiveUPFn g_original_draw_indexed_primitive_up = nullptr;
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/renderer_probe.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_clear_probe.h"

static std::string ConfigPath()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_module, path, MAX_PATH);
    std::string result(path);
    const size_t slash = result.find_last_of("\\/");
    result.resize(slash == std::string::npos ? 0 : slash + 1);
    result += "WoS_VolumetricClouds\\clouds_menu.ini";
    return result;
}

static float ReadFloatIn(const char *section, const char *name, float fallback)
{
    char fallback_text[32] = {}, value[32] = {};
    std::snprintf(fallback_text, sizeof(fallback_text), "%.6f", fallback);
    GetPrivateProfileStringA(section, name, fallback_text, value, sizeof(value), ConfigPath().c_str());
    return static_cast<float>(std::atof(value));
}

static float ReadFloat(const char *name, float fallback)
{
    return ReadFloatIn("Clouds", name, fallback);
}

static void WriteFloatIn(const char *section, const char *name, float value)
{
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%.6f", value);
    WritePrivateProfileStringA(section, name, text, ConfigPath().c_str());
}

static void ReadColour(const char *name, float *rgb)
{
    char key[64] = {};
    for (int channel = 0; channel < 3; ++channel) {
        std::snprintf(key, sizeof(key), "%s%d", name, channel);
        rgb[channel] = ReadFloatIn("Lighting", key, rgb[channel]);
    }
}

static void WriteColour(const char *name, const float *rgb)
{
    char key[64] = {};
    for (int channel = 0; channel < 3; ++channel) {
        std::snprintf(key, sizeof(key), "%s%d", name, channel);
        WriteFloatIn("Lighting", key, rgb[channel]);
    }
}

static void LoadLighting()
{
    g_lighting.fog_density = ReadFloatIn("Lighting", "FogDensity", g_lighting.fog_density);
    g_lighting.fog_falloff = ReadFloatIn("Lighting", "FogFalloff", g_lighting.fog_falloff);
    g_lighting.fog_base_height = ReadFloatIn("Lighting", "FogBaseHeight", g_lighting.fog_base_height);
    g_lighting.fog_start = ReadFloatIn("Lighting", "FogStart", g_lighting.fog_start);
    g_lighting.fog_max = ReadFloatIn("Lighting", "FogMax", g_lighting.fog_max);
    g_lighting.inscatter = ReadFloatIn("Lighting", "Inscatter", g_lighting.inscatter);
    g_lighting.inscatter_focus = ReadFloatIn("Lighting", "InscatterFocus", g_lighting.inscatter_focus);
    g_lighting.sky_haze = ReadFloatIn("Lighting", "SkyHaze", g_lighting.sky_haze);
    g_lighting.fog_style = ReadFloatIn("Lighting", "FogStyle", g_lighting.fog_style);
    g_lighting.shaft_strength = ReadFloatIn("Lighting", "ShaftStrength", g_lighting.shaft_strength);
    g_lighting.shaft_length = ReadFloatIn("Lighting", "ShaftLength", g_lighting.shaft_length);
    g_lighting.shaft_threshold = ReadFloatIn("Lighting", "ShaftThreshold", g_lighting.shaft_threshold);
    g_lighting.fov = ReadFloatIn("Lighting", "Fov", g_lighting.fov);
    g_lighting.enabled = ReadFloatIn("Lighting", "Enabled", g_lighting.enabled ? 1.0f : 0.0f) > 0.5f;
    for (int axis = 0; axis < 3; ++axis) {
        char key[64] = {};
        std::snprintf(key, sizeof(key), "SunDir%d", axis);
        g_lighting.sun_dir[axis] = ReadFloatIn("Lighting", key, g_lighting.sun_dir[axis]);
    }
    ReadColour("FogColor", g_lighting.fog_color);
    ReadColour("InscatterColor", g_lighting.inscatter_color);
    g_lighting.tone_mode = static_cast<int>(ReadFloatIn("Tonemap", "Mode", static_cast<float>(g_lighting.tone_mode)) + 0.5f);
    if (g_lighting.tone_mode < 0 || g_lighting.tone_mode > 2) g_lighting.tone_mode = 1;
    g_lighting.exposure_ev = ReadFloatIn("Tonemap", "ExposureEV", g_lighting.exposure_ev);
    g_lighting.exposure_min_ev = ReadFloatIn("Tonemap", "MinEV", g_lighting.exposure_min_ev);
    g_lighting.exposure_max_ev = ReadFloatIn("Tonemap", "MaxEV", g_lighting.exposure_max_ev);
    g_lighting.agx_punch = ReadFloatIn("Tonemap", "AgxPunch", g_lighting.agx_punch);
    g_lighting.grade_amount = ReadFloatIn("Tonemap", "GradeAmount", g_lighting.grade_amount);
}

static void SaveLighting()
{
    WriteFloatIn("Lighting", "FogDensity", g_lighting.fog_density);
    WriteFloatIn("Lighting", "FogFalloff", g_lighting.fog_falloff);
    WriteFloatIn("Lighting", "FogBaseHeight", g_lighting.fog_base_height);
    WriteFloatIn("Lighting", "FogStart", g_lighting.fog_start);
    WriteFloatIn("Lighting", "FogMax", g_lighting.fog_max);
    WriteFloatIn("Lighting", "Inscatter", g_lighting.inscatter);
    WriteFloatIn("Lighting", "InscatterFocus", g_lighting.inscatter_focus);
    WriteFloatIn("Lighting", "SkyHaze", g_lighting.sky_haze);
    WriteFloatIn("Lighting", "FogStyle", g_lighting.fog_style);
    WriteFloatIn("Lighting", "ShaftStrength", g_lighting.shaft_strength);
    WriteFloatIn("Lighting", "ShaftLength", g_lighting.shaft_length);
    WriteFloatIn("Lighting", "ShaftThreshold", g_lighting.shaft_threshold);
    WriteFloatIn("Lighting", "Fov", g_lighting.fov);
    WriteFloatIn("Lighting", "Enabled", g_lighting.enabled ? 1.0f : 0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        char key[64] = {};
        std::snprintf(key, sizeof(key), "SunDir%d", axis);
        WriteFloatIn("Lighting", key, g_lighting.sun_dir[axis]);
    }
    WriteColour("FogColor", g_lighting.fog_color);
    WriteColour("InscatterColor", g_lighting.inscatter_color);
    WriteFloatIn("Tonemap", "Mode", static_cast<float>(g_lighting.tone_mode));
    WriteFloatIn("Tonemap", "ExposureEV", g_lighting.exposure_ev);
    WriteFloatIn("Tonemap", "MinEV", g_lighting.exposure_min_ev);
    WriteFloatIn("Tonemap", "MaxEV", g_lighting.exposure_max_ev);
    WriteFloatIn("Tonemap", "AgxPunch", g_lighting.agx_punch);
    WriteFloatIn("Tonemap", "GradeAmount", g_lighting.grade_amount);
}

static void LoadSettings()
{
    g_volumetric.bottom = ReadFloat("VolumeBottom", g_volumetric.bottom);
    g_volumetric.thickness = ReadFloat("VolumeThickness", g_volumetric.thickness);
    g_volumetric.coverage = ReadFloat("VolumeCoverage", g_volumetric.coverage);
    g_volumetric.size = ReadFloat("VolumeSize", g_volumetric.size);
    g_volumetric.opacity = ReadFloat("VolumeOpacity", g_volumetric.opacity);
    g_volumetric.detail = ReadFloat("VolumeDetail", g_volumetric.detail);
    g_volumetric.brightness = ReadFloat("VolumeBrightness", g_volumetric.brightness);
    g_volumetric.wind = ReadFloat("VolumeWind", g_volumetric.wind);
    g_volumetric.style_tint = ReadFloat("StyleTint", g_volumetric.style_tint);
    LoadLighting();
}

static void WriteFloat(const char *name, float value)
{
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%.6f", value);
    WritePrivateProfileStringA("Clouds", name, text, ConfigPath().c_str());
}

static void SaveSettings()
{
    WriteFloat("VolumeBottom", g_volumetric.bottom);
    WriteFloat("VolumeThickness", g_volumetric.thickness);
    WriteFloat("VolumeCoverage", g_volumetric.coverage);
    WriteFloat("VolumeSize", g_volumetric.size);
    WriteFloat("VolumeOpacity", g_volumetric.opacity);
    WriteFloat("VolumeDetail", g_volumetric.detail);
    WriteFloat("VolumeBrightness", g_volumetric.brightness);
    WriteFloat("VolumeWind", g_volumetric.wind);
    WriteFloat("StyleTint", g_volumetric.style_tint);
    SaveLighting();
}

// --- presets -----------------------------------------------------------------
// Built-in presets are compiled in (embedded_presets.h, generated from
// WoS_VolumetricClouds/presets_builtin). Presets the player saves are ini files
// in WoS_VolumetricClouds\presets in the same format, listed after them.
// A preset only ever names cloud keys: lighting, tone mapper and the deferred
// renderer keep whatever the player tuned.
#include "embedded_presets.h"

struct SettingKey {
    const char *section;
    const char *name;
    float *value;
};

static std::vector<SettingKey> SettingKeys()
{
    return {
        { "Clouds", "VolumeBottom", &g_volumetric.bottom },
        { "Clouds", "VolumeThickness", &g_volumetric.thickness },
        { "Clouds", "VolumeCoverage", &g_volumetric.coverage },
        { "Clouds", "VolumeSize", &g_volumetric.size },
        { "Clouds", "VolumeOpacity", &g_volumetric.opacity },
        { "Clouds", "VolumeDetail", &g_volumetric.detail },
        { "Clouds", "VolumeBrightness", &g_volumetric.brightness },
        { "Clouds", "VolumeWind", &g_volumetric.wind },
        { "Clouds", "StyleTint", &g_volumetric.style_tint },
    };
}

struct PresetEntry {
    std::string name;
    std::string description;
    std::string text;
    bool builtin = false;
};
static std::vector<PresetEntry> g_presets;
static int g_selected_preset = -1;
static char g_preset_name[64] = "Мой пресет";
static std::string g_preset_status;

static std::string PresetDirectory()
{
    std::string path = ConfigPath();
    path.resize(path.find_last_of("\\/") + 1);
    return path + "presets\\";
}

// Minimal ini reader for preset text: "section.key" -> value.
static std::unordered_map<std::string, std::string> ParseIni(const std::string &text)
{
    std::unordered_map<std::string, std::string> values;
    std::string section;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == ';' || line[first] == '#') continue;
        line.erase(0, first);
        if (line[0] == '[') {
            section = line.substr(1, line.find(']') == std::string::npos ? std::string::npos : line.find(']') - 1);
            for (char &c : section) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        std::string key = line.substr(0, equals);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        for (char &c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        values[section + "." + key] = line.substr(equals + 1);
    }
    return values;
}

static std::string IniValue(const std::unordered_map<std::string, std::string> &values, const char *key,
                            const std::string &fallback)
{
    const auto found = values.find(key);
    return found == values.end() ? fallback : found->second;
}

static void AddPreset(const std::string &text, const std::string &fallback_name, bool builtin)
{
    const auto values = ParseIni(text);
    PresetEntry entry;
    entry.name = IniValue(values, "preset.name", fallback_name);
    entry.description = IniValue(values, "preset.description", "");
    entry.text = text;
    entry.builtin = builtin;
    g_presets.push_back(entry);
}

static void RefreshPresets()
{
    g_presets.clear();
    for (const EmbeddedPreset &preset : kEmbeddedPresets)
        AddPreset(preset.text, preset.file, true);

    std::vector<std::string> files;
    const std::string directory = PresetDirectory();
    WIN32_FIND_DATAA found = {};
    HANDLE search = FindFirstFileA((directory + "*.ini").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(found.cFileName);
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }
    std::sort(files.begin(), files.end(),
              [](const std::string &a, const std::string &b) { return _stricmp(a.c_str(), b.c_str()) < 0; });
    for (const std::string &file : files) {
        HANDLE handle = CreateFileA((directory + file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) continue;
        std::string text;
        char buffer[4096];
        DWORD read = 0;
        while (ReadFile(handle, buffer, sizeof(buffer), &read, nullptr) && read > 0 && text.size() < 65536)
            text.append(buffer, read);
        CloseHandle(handle);
        AddPreset(text, file.substr(0, file.size() - 4), false);
    }
    if (g_selected_preset >= static_cast<int>(g_presets.size())) g_selected_preset = -1;
}

static void ApplyPreset(const PresetEntry &preset)
{
    // Cloud keys the preset leaves out fall back to the defaults, not to
    // whatever the previous preset set, so a preset always looks the same no
    // matter which one preceded it.
    g_volumetric = VolumetricSettings{};
    const auto values = ParseIni(preset.text);
    for (const SettingKey &key : SettingKeys()) {
        std::string name = std::string(key.section) + "." + key.name;
        for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const auto found = values.find(name);
        if (found == values.end()) continue;
        const float parsed = static_cast<float>(std::atof(found->second.c_str()));
        if (std::isfinite(parsed)) *key.value = parsed;
    }
    SaveSettings();
    g_preset_status = "Применён: " + preset.name;
}

static void SaveCurrentAsPreset()
{
    // Cyrillic names reach this as UTF-8 and are stored byte for byte; the
    // list reads the file back raw, so they come out of the file as typed.
    std::string file;
    for (const char *c = g_preset_name; *c; ++c) {
        const unsigned char ch = static_cast<unsigned char>(*c);
        file.push_back(std::isalnum(ch) || ch >= 0x80 || ch == '-' || ch == '_' ? static_cast<char>(ch) : '_');
    }
    if (file.empty()) {
        g_preset_status = "Сначала введите имя пресета.";
        return;
    }
    const std::string path = PresetDirectory() + file + ".ini";
    for (size_t slash = path.find_first_of("\\/", 3); slash != std::string::npos;
         slash = path.find_first_of("\\/", slash + 1))
        CreateDirectoryA(path.substr(0, slash).c_str(), nullptr);
    for (const SettingKey &key : SettingKeys()) {
        char text[32] = {};
        std::snprintf(text, sizeof(text), "%.6f", *key.value);
        WritePrivateProfileStringA(key.section, key.name, text, path.c_str());
    }
    WritePrivateProfileStringA("Preset", "Name", g_preset_name, path.c_str());
    WritePrivateProfileStringA("Preset", "Description", "Сохранено из меню игры.", path.c_str());
    RefreshPresets();
    g_preset_status = "Сохранено: WoS_VolumetricClouds\\presets\\" + file + ".ini";
}


static bool ContainsMarker(const void *data, size_t size, const char *marker)
{
    const char *bytes = static_cast<const char *>(data);
    const size_t marker_size = std::strlen(marker);
    if (size < marker_size) return false;
    for (size_t i = 0; i + marker_size <= size; ++i)
        if (std::memcmp(bytes + i, marker, marker_size) == 0) return true;
    return false;
}

// Shaders are identified by the constant names left in their CTAB rather than by
// a bytecode hash, so rebuilding any of them does not silently break the hook.
enum ShaderKind {
    kShaderOther = 0,
    kShaderCloud,   // skybox variants carrying the live cloud constants
    kShaderDepth,   // depth-of-field blur: binds the depth texture and gProjMatrixZ
    kShaderBloom,   // our bloom composite, which wants camera, depth and fog
    kShaderVolumetric, // depth-of-field slot rebuilt as the world-space cloud march
};

// Set once any of our exWoS shaders is created; every effect hangs off them.
static bool g_mod_shaders_seen = false;

static IDirect3DPixelShader9 *g_last_classified_shader = nullptr;
static int g_last_classified_kind = kShaderOther;

static int ClassifyShader(IDirect3DPixelShader9 *shader)
{
    if (!shader) return kShaderOther;
    // A draw asks about the same shader several times over; remember the last.
    if (shader == g_last_classified_shader) return g_last_classified_kind;
    const auto found = g_shader_kinds.find(shader);
    if (found != g_shader_kinds.end()) { g_last_classified_shader = shader; g_last_classified_kind = found->second; return g_last_classified_kind; }

    UINT size = 0;
    int kind = kShaderOther;
    if (SUCCEEDED(shader->GetFunction(nullptr, &size)) && size > 0) {
        std::vector<unsigned char> bytecode(size);
        if (SUCCEEDED(shader->GetFunction(bytecode.data(), &size))) {
            const void *code = bytecode.data();
            // Checked first: the volumetric pass carries the cloud constants too,
            // and it still has to feed the depth texture to the bloom composite.
            if (ContainsMarker(code, size, "gCloudCamera"))
                kind = kShaderVolumetric;
            // Bloom also has cloud constants: match its specific marker first.
            else if (ContainsMarker(code, size, "gWoSFogParams"))
                kind = kShaderBloom;
            else if (ContainsMarker(code, size, "gCloudParams") &&
                     ContainsMarker(code, size, "gCloudShape"))
                kind = kShaderCloud;
            else if (ContainsMarker(code, size, "gDepthSampler") &&
                     ContainsMarker(code, size, "gProjMatrixZ"))
                kind = kShaderDepth;
        }
    }
    g_shader_kinds.emplace(shader, kind);
    if (kind != kShaderOther) g_mod_shaders_seen = true;
    g_last_classified_shader = shader; g_last_classified_kind = kind;
    return kind;
}

static bool IsCloudShader(IDirect3DPixelShader9 *shader)
{
    return ClassifyShader(shader) == kShaderCloud;
}

// Only the gradient sky (rvb_skybox) declares the palette; the cube-map skybox
// is a cloud shader too but leaves c5..c7 to whatever drew before it.
static std::unordered_map<IDirect3DPixelShader9 *, bool> g_sky_palette_shaders;

static bool HasSkyPalette(IDirect3DPixelShader9 *shader)
{
    if (!shader) return false;
    const auto found = g_sky_palette_shaders.find(shader);
    if (found != g_sky_palette_shaders.end()) return found->second;
    bool has = false;
    UINT size = 0;
    if (SUCCEEDED(shader->GetFunction(nullptr, &size)) && size > 0) {
        std::vector<unsigned char> bytecode(size);
        if (SUCCEEDED(shader->GetFunction(bytecode.data(), &size)))
            has = ContainsMarker(bytecode.data(), size, "gHorizonColor") &&
                  ContainsMarker(bytecode.data(), size, "gZenithColor") &&
                  ContainsMarker(bytecode.data(), size, "gFogColor");
    }
    g_sky_palette_shaders.emplace(shader, has);
    return has;
}

static void OnPixelShaderCreated(IDirect3DPixelShader9 *shader)
{
    if (!shader) return;
    if (g_last_classified_shader == shader) {
        g_last_classified_shader = nullptr;
        g_last_classified_kind = kShaderOther;
    }
    g_shader_kinds.erase(shader);
    g_sky_palette_shaders.erase(shader);
    ClassifyShader(shader);
}

static void CaptureStylePalette(IDirect3DDevice9 *device)
{
    if (!HasSkyPalette(g_current_shader)) return;
    float c[12] = {};
    if (FAILED(device->GetPixelShaderConstantF(5, c, 3))) return;
    for (int i = 0; i < 12; ++i)
        if (!std::isfinite(c[i]) || c[i] > 1000.0f) return;
    for (int i = 0; i < 3; ++i) {
        g_style_palette.fog[i] = (std::max)(c[i], 0.0f);
        g_style_palette.horizon[i] = (std::max)(c[4 + i], 0.0f);
        g_style_palette.zenith[i] = (std::max)(c[8 + i], 0.0f);
    }
    g_style_palette.valid = true;
}

// The sky shader's own chroma expansion (SkyPalette in rvb_skybox_gradient.hlsl),
// so the clouds pick up the hue the player actually sees in the sky.
static void ExpandSkyPalette(const float *color, float chroma, float scale, float *out)
{
    const float peak = (std::max)((std::max)(color[0], color[1]), color[2]);
    for (int i = 0; i < 3; ++i)
        out[i] = peak > 1e-5f ? std::pow(color[i] / peak, chroma) * peak * scale : 0.0f;
}

// Shadow-side cloud light for c17. The stock blue and the style colour meet at
// the same brightness on the engine's default day sky (horizon ~0.55/0.65/0.65,
// zenith ~0.68/0.76/0.86 gives about 0.22/0.34/0.42), so a slider at 1.0 on an
// unstyled day barely moves; a sunset or night style moves it a lot.
static void CloudAmbientConstant(float *out)
{
    const float stock[3] = { 0.24f, 0.30f, 0.40f };
    const float amount = (std::min)((std::max)(g_volumetric.style_tint, 0.0f), 1.0f);
    for (int i = 0; i < 3; ++i) out[i] = stock[i];
    out[3] = 0.0f;
    if (!g_style_palette.valid || amount <= 0.0f) return;
    float horizon[3], zenith[3];
    ExpandSkyPalette(g_style_palette.horizon, 2.4f, 1.0f, horizon);
    ExpandSkyPalette(g_style_palette.zenith, 4.0f, 0.68f, zenith);
    for (int i = 0; i < 3; ++i) {
        const float style = 0.7f * (0.4f * horizon[i] + 0.6f * zenith[i]);
        out[i] = stock[i] + (style - stock[i]) * amount;
    }
    out[3] = 11.0f;
}

static std::string TrackPath()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_module, path, MAX_PATH);
    std::string result(path);
    const size_t slash = result.find_last_of("\\/");
    result.resize(slash == std::string::npos ? 0 : slash + 1);
    result += "WoS_VolumetricClouds\\camera_track.csv";
    return result;
}

static void WriteTrack()
{
    FILE *file = std::fopen(TrackPath().c_str(), "w");
    if (!file) return;
    std::fprintf(file, "frame");
    for (int reg = 0; reg < 8; ++reg)
        std::fprintf(file, ",c%dx,c%dy,c%dz,c%dw", reg, reg, reg, reg);
    std::fprintf(file, "\n");
    for (const CameraSample &sample : g_track) {
        std::fprintf(file, "%d", sample.frame);
        for (int index = 0; index < 32; ++index)
            std::fprintf(file, ",%.5f", sample.registers[index]);
        std::fprintf(file, "\n");
    }
    std::fclose(file);
}

static void ToggleRecording()
{
    g_recording = !g_recording;
    if (g_recording) {
        g_track.clear();
        g_track.reserve(2048);
    } else {
        WriteTrack();
    }
}

static void ProbeDraw(IDirect3DDevice9 *device, UINT primitives)
{
    if (!g_recording || g_track_sampled || primitives < 300) return;
    if (g_track.size() >= 2048) {
        g_recording = false;
        WriteTrack();
        return;
    }

    CameraSample sample = {};
    sample.frame = g_frame_index;
    if (FAILED(device->GetVertexShaderConstantF(0, sample.registers, 8))) return;
    g_track.push_back(sample);
    g_track_sampled = true;
}

static float ElapsedSeconds()
{
    static const ULONGLONG start = GetTickCount64();
    return static_cast<float>(GetTickCount64() - start) * 0.001f;
}

// Feeds the world-space march: layer geometry in c20/c21 and the camera the
// engine never exposes to pixel shaders in c22.
static void ApplyVolumetricConstants(IDirect3DDevice9 *device)
{
    g_volumetric_seen = true;

    const float size = g_volumetric.size < 20.0f ? 20.0f : g_volumetric.size;
    const float wind = g_cloud_frame_wind;
    const float params[4] = { g_volumetric.bottom, g_volumetric.coverage, size, g_volumetric.opacity };
    const float shape[4] = { g_volumetric.thickness, g_volumetric.detail, g_volumetric.brightness, wind };
    const float camera[4] = { g_cam_pos[0], g_cam_pos[1], g_cam_pos[2], g_cam_valid ? 1.0f : 0.0f };
    device->SetPixelShaderConstantF(20, params, 1);
    device->SetPixelShaderConstantF(21, shape, 1);
    device->SetPixelShaderConstantF(22, camera, 1);
}

static bool DayCycleSmoothActive();
static float DayCycleNoonWeight();
static float DayCycleSolarMask();
static float DayCycleLunarMask();

// gCloudParams/gCloudShape drive the retired flat layer inside the sky shader.
// The fourth component of gCloudParams is its opacity: zero, so the layer never
// contributes, and the registers are never left to whatever drew before us.
// gCloudShape.w carries the continuous day-cycle midday sky weight (1 + [0..1])
// while the smooth day cycle is active, or 0 for legacy profile-marker detection.
static void ApplyCloudConstants(IDirect3DDevice9 *device)
{
    CaptureStylePalette(device);
    const float noonWeight = DayCycleSmoothActive() ? (1.0f + DayCycleNoonWeight()) : 0.0f;
    const float params[4] = { 0.030f, 0.66f, 0.66f, 0.0f };
    const float shape[4] = { 0.090f, 0.52f, 1.0f, noonWeight };
    device->SetPixelShaderConstantF(20, params, 1);
    device->SetPixelShaderConstantF(21, shape, 1);
}

// Only an orthonormal basis is accepted, which rejects the lightmap and particle
// matrices that otherwise occupy the same registers.
static bool IsOrthonormal(const float *rows)
{
    for (int row = 0; row < 3; ++row) {
        const float *r = rows + row * 4;
        const float length = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
        if (std::fabs(length - 1.0f) > 0.01f) return false;
    }
    for (int first = 0; first < 3; ++first) {
        const float *a = rows + first * 4;
        const float *b = rows + ((first + 1) % 3) * 4;
        if (std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) > 0.01f) return false;
    }
    return true;
}

// Locate the named pixel constant in CTAB. Vertex c0..c2 can be a skinning
// palette (the old tracker was following the player skeleton, not the camera).
template<typename Shader> static int FindCameraMatrixRegister(Shader *shader, const char *nameToFind, UINT minimumRegisters)
{
    static std::unordered_map<Shader *, int> cache;
    auto found = cache.find(shader);
    if (found != cache.end()) return found->second;
    UINT size = 0;
    int result = -1;
    if (!shader || FAILED(shader->GetFunction(nullptr, &size))) return -1;
    std::vector<unsigned char> code(size);
    if (FAILED(shader->GetFunction(code.data(), &size))) return -1;
    for (size_t at = 0; at + 32 <= size; at += 4) {
        if (std::memcmp(code.data() + at, "CTAB", 4)) continue;
        const size_t base = at + 4, available = size - base;
        auto u32 = [&](size_t offset) { unsigned value; std::memcpy(&value, code.data() + base + offset, 4); return value; };
        auto u16 = [&](size_t offset) { unsigned short value; std::memcpy(&value, code.data() + base + offset, 2); return value; };
        const size_t count = u32(12), info = u32(16);
        if (info > available || count > (available - info) / 20) break;
        for (size_t i = 0; i < count; ++i) {
            const size_t entry = info + i * 20, name = u32(entry);
            if (name > available || available - name < (std::strlen(nameToFind) + 1)) continue;
            if (std::memcmp(code.data() + base + name, nameToFind, (std::strlen(nameToFind) + 1))) continue;
            // Float registers; three column-major registers contain camera XYZ in W.
            const size_t type = u32(entry + 12);
            if (type > available || available - type < 8) continue;
            if (u16(entry + 4) == 2 && u16(entry + 8) >= minimumRegisters &&
                u16(type) == 3 && u16(type + 4) == 4 && u16(type + 6) == 4 && u16(entry + 6) <= 221)
                result = u16(entry + 6);
        }
        break;
    }
    cache.emplace(shader, result);
    return result;
}

static float g_inverse_view_projection[16] = {};
static bool g_inverse_projection_valid = false;

static bool CaptureInverseProjection(IDirect3DDevice9 *device)
{
    IDirect3DVertexShader9 *shader = nullptr;
    if (FAILED(device->GetVertexShader(&shader)) || !shader) return false;
    int reg = FindCameraMatrixRegister(shader, "viewProj", 4);
    shader->Release();
    if (reg < 0) return false;
    float packed[16];
    if (FAILED(device->GetVertexShaderConstantF(reg, packed, 4))) return false;
    // Column-major HLSL constants are rows of the column-vector world->clip map.
    double a[4][8] = {};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r][c] = packed[r * 4 + c];
        a[r][r + 4] = 1.0;
    }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        if (std::fabs(a[pivot][c]) < 1e-10) return false;
        for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[pivot][k]);
        const double scale = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= scale;
        for (int r = 0; r < 4; ++r) if (r != c) {
            const double factor = a[r][c];
            for (int k = 0; k < 8; ++k) a[r][k] -= factor * a[c][k];
        }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) {
        if (!std::isfinite(a[r][c + 4])) return false;
        g_inverse_view_projection[r * 4 + c] = static_cast<float>(a[r][c + 4]);
    }
    return true;
}
static void CaptureCamera(IDirect3DDevice9 *device, UINT primitives)
{
    // The sky shader supplies the actual view basis, independently of the player.
    if (ClassifyShader(g_current_shader) == kShaderCloud) {
        float axes[12] = {};
        if (SUCCEEDED(device->GetPixelShaderConstantF(0, axes, 3)) && IsOrthonormal(axes)) {
            for (int i = 0; i < 3; ++i) {
                g_cam_right[i] = axes[i];
                g_cam_up[i] = axes[4 + i];
                g_cam_forward[i] = axes[8 + i];
            }
            g_cam_valid = g_cam_captured_this_frame;
        }
        return;
    }
    if (g_cam_captured_this_frame || primitives <= 2) return;
    const int reg = FindCameraMatrixRegister(g_current_shader, "viewInverse", 3);
    if (reg < 0) return;
    float columns[12] = {};
    if (FAILED(device->GetPixelShaderConstantF(reg, columns, 3))) return;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(columns[i * 4 + 3])) return;
    for (int i = 0; i < 3; ++i) g_cam_pos[i] = columns[i * 4 + 3];
    g_inverse_projection_valid = CaptureInverseProjection(device);
    g_cam_captured_this_frame = g_inverse_projection_valid;
}
// The depth-of-field blur pass is the only place the engine binds the depth
// texture together with the projection constants needed to linearise it. Both
// are borrowed here and handed to the bloom composite later in the frame.
// The engine resolves the scene depth in a fullscreen pass that binds the INTZ
// depth texture at stage 0. The same pass carries the frustum corners in c3/c4
// and the depth ratio in c11.x, which is everything the world reconstruction
// needs - and it runs before the bloom composite that consumes them.
//
//   c3 = (min.x, min.y, z, 1), c4 = (max.x, max.y, z, 1)  frustum rectangle at z
//   c11.x = near / (far - near)
//
// The depth-of-field pass this data used to come from is never executed by the
// engine, which is why the fog was running blind.
static const D3DFORMAT kFormatINTZ = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));

static void CaptureSceneDepth(IDirect3DDevice9 *device, UINT primitives)
{
    if (g_depth_captured_this_frame || primitives > 2) return;

    D3DVIEWPORT9 viewport = {};
    if (FAILED(device->GetViewport(&viewport)) || viewport.Width < 640) return;

    IDirect3DBaseTexture9 *base = nullptr;
    if (FAILED(device->GetTexture(0, &base)) || !base) return;

    // Reject the 2048x2048 shadow map, which is INTZ as well.
    bool matches = false;
    IDirect3DTexture9 *texture = nullptr;
    if (SUCCEEDED(base->QueryInterface(IID_IDirect3DTexture9, reinterpret_cast<void **>(&texture)))) {
        D3DSURFACE_DESC desc = {};
        if (SUCCEEDED(texture->GetLevelDesc(0, &desc)))
            matches = desc.Format == kFormatINTZ && desc.Width == viewport.Width && desc.Height == viewport.Height;
        texture->Release();
    }
    if (!matches) {
        base->Release();
        return;
    }

    float bounds[8] = {};
    if (FAILED(device->GetPixelShaderConstantF(3, bounds, 2)) || bounds[2] <= 1.0f) {
        base->Release();
        return;
    }

    float ratio[4] = {};
    device->GetPixelShaderConstantF(11, ratio, 1); // Legacy value; no longer used for world depth.

    if (base != g_depth_texture) {
        if (g_depth_texture) g_depth_texture->Release();
        g_depth_texture = base; // GetTexture already added a reference
    } else {
        base->Release();
    }

    g_far_plane = bounds[2];
    g_tan_half_x = bounds[4] / bounds[2];
    // The projection is very slightly off centre vertically, so the half height
    // is the average of the two corners rather than either one.
    g_tan_half_y = 0.5f * (std::fabs(bounds[1]) + std::fabs(bounds[5])) / bounds[2];
    g_frustum_valid = true;

    // viewZ = projZ.w / ((1 - raw) - projZ.z), matching wos_world.hlsli.
    g_proj_z[2] = -ratio[0];
    g_proj_z[3] = ratio[0] * g_far_plane;

    g_depth_valid = true;
    g_depth_captured_this_frame = true;
}

static void CaptureDepthResources(IDirect3DDevice9 *device)
{
    IDirect3DBaseTexture9 *texture = nullptr;
    if (FAILED(device->GetTexture(1, &texture)) || !texture) return;

    if (texture != g_depth_texture) {
        if (g_depth_texture) g_depth_texture->Release();
        g_depth_texture = texture; // GetTexture already added a reference
    } else {
        texture->Release();
    }

    if (SUCCEEDED(device->GetPixelShaderConstantF(6, g_proj_z, 1)))
        g_depth_valid = true;
}

static void ReleaseDepthResources()
{
    if (g_depth_texture) {
        g_depth_texture->Release();
        g_depth_texture = nullptr;
    }
    g_depth_valid = false;
}

static void ApplyLightingConstants(IDirect3DDevice9 *device)
{
    D3DVIEWPORT9 viewport = {};
    const bool have_viewport = SUCCEEDED(device->GetViewport(&viewport)) && viewport.Height > 0;
    const float aspect = have_viewport
        ? static_cast<float>(viewport.Width) / static_cast<float>(viewport.Height)
        : 16.0f / 9.0f;
    // Measured from the engine's own frustum corners when available; the slider
    // is only a fallback for the frames before the depth pass is seen.
    float tan_y = std::tan(g_lighting.fov * 0.5f * 3.14159265f / 180.0f);
    float tan_x = tan_y * aspect;
    if (g_frustum_valid) {
        tan_x = g_tan_half_x;
        tan_y = g_tan_half_y;
    }

    const float right[4] = { g_cam_right[0], g_cam_right[1], g_cam_right[2], g_cam_pos[0] };
    const float up[4] = { g_cam_up[0], g_cam_up[1], g_cam_up[2], g_cam_pos[1] };
    const float forward[4] = { g_cam_forward[0], g_cam_forward[1], g_cam_forward[2], g_cam_pos[2] };
    const float projection[4] = { g_proj_z[2], g_proj_z[3], tan_x, tan_y };
    const float fog[4] = { g_lighting.fog_density, g_lighting.fog_falloff,
                           g_lighting.fog_base_height, g_lighting.fog_start };
    // The style's native fog replaces the menu colour by fog_style; the menu
    // colour stays the fallback until a gradient sky has been drawn.
    float fog_rgb[3] = { g_lighting.fog_color[0], g_lighting.fog_color[1], g_lighting.fog_color[2] };
    if (g_style_palette.valid) {
        const float amount = (std::min)((std::max)(g_lighting.fog_style, 0.0f), 1.0f);
        for (int i = 0; i < 3; ++i) fog_rgb[i] += (g_style_palette.fog[i] - fog_rgb[i]) * amount;
    }
    const float fog_color[4] = { fog_rgb[0], fog_rgb[1], fog_rgb[2], g_lighting.fog_max };
    const bool smoothDay = DayCycleSmoothActive();
    const float solarMask = smoothDay ? DayCycleSolarMask() : 1.0f;
    const float lunarMask = smoothDay ? DayCycleLunarMask() : 0.0f;
    const float cloudSunTransmittance = g_cloud_sun_transmittance;
    const float inscatter[4] = { g_lighting.inscatter_color[0], g_lighting.inscatter_color[1],
                                 g_lighting.inscatter_color[2], g_lighting.inscatter * cloudSunTransmittance * solarMask };
    float sun[4], cloudRadiance[4];
    WosCloudSunSync::Constants(g_lighting.sun_dir,g_lighting.inscatter_focus,sun,cloudRadiance);
    device->SetPixelShaderConstantF(16,cloudRadiance,1);
    float cloudAmbient[4];
    CloudAmbientConstant(cloudAmbient);
    device->SetPixelShaderConstantF(17, cloudAmbient, 1);
    const float shafts[4] = { g_lighting.shaft_strength * cloudSunTransmittance * solarMask, g_lighting.shaft_length,
                              g_lighting.shaft_threshold, g_lighting.sky_haze };

    const bool ready = g_lighting.enabled && g_cam_valid && g_depth_valid && g_inverse_projection_valid;
    const float status[4] = { ready ? 1.0f : 0.0f,
                              static_cast<float>(g_lighting.debug_view),
                              g_cam_valid ? 1.0f : 0.0f,
                              g_depth_valid ? 1.0f : 0.0f };

    device->SetPixelShaderConstantF(22, right, 1);
    device->SetPixelShaderConstantF(23, up, 1);
    device->SetPixelShaderConstantF(24, forward, 1);
    device->SetPixelShaderConstantF(25, projection, 1);
    device->SetPixelShaderConstantF(26, fog, 1);
    device->SetPixelShaderConstantF(27, fog_color, 1);
    device->SetPixelShaderConstantF(28, inscatter, 1);
    device->SetPixelShaderConstantF(29, sun, 1);
    device->SetPixelShaderConstantF(30, shafts, 1);
    device->SetPixelShaderConstantF(31, status, 1);
    device->SetPixelShaderConstantF(32, g_inverse_view_projection, 4);

    // w = 7 marks the registers as written by this hook; the shader falls back
    // to the GTA chain on anything else.
    const float tone[4] = { static_cast<float>(g_lighting.tone_mode), g_lighting.exposure_ev,
                            g_lighting.grade_amount, 7.0f };
    const float exposure[4] = { g_lighting.exposure_min_ev, g_lighting.exposure_max_ev,
                                g_lighting.agx_punch, smoothDay ? (2.0f + solarMask - lunarMask) : 0.0f };
    device->SetPixelShaderConstantF(14, tone, 1);
    device->SetPixelShaderConstantF(15, exposure, 1);

    const float size = g_volumetric.size < 20.0f ? 20.0f : g_volumetric.size;
    const float wind = g_cloud_frame_wind;
    const float cloud_params[4] = { g_volumetric.bottom, g_volumetric.coverage, size, g_volumetric.opacity };
    const float cloud_shape[4] = { g_volumetric.thickness, g_volumetric.detail, g_volumetric.brightness, wind };
    device->SetPixelShaderConstantF(20, cloud_params, 1);
    device->SetPixelShaderConstantF(21, cloud_shape, 1);
    g_volumetric_seen = true;
    g_cloud_params_seen = true;
    for (int i = 0; i < 4; ++i) { g_cloud_layer[i] = cloud_params[i]; g_cloud_shape[i] = cloud_shape[i]; }

    if (g_depth_texture) {
        device->SetTexture(3, g_depth_texture);
        // The depth surface must not be filtered or wrapped, and the engine's
        // state for this stage belongs to whatever used it last.
        device->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        device->SetSamplerState(3, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    }
}

// Dispatches per-draw work according to which shader is currently bound.
static std::string DumpPath()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_module, path, MAX_PATH);
    std::string result(path);
    const size_t slash = result.find_last_of("\\/");
    result.resize(slash == std::string::npos ? 0 : slash + 1);
    result += "WoS_VolumetricClouds\\post_chain.txt";
    return result;
}

// Constant and sampler names survive in the shader's CTAB, so printing the
// readable strings identifies a pass without needing the engine's symbols.
static void DumpShaderNames(IDirect3DPixelShader9 *shader)
{
    UINT size = 0;
    if (FAILED(shader->GetFunction(nullptr, &size)) || size == 0) return;
    std::vector<char> bytecode(size);
    if (FAILED(shader->GetFunction(bytecode.data(), &size))) return;

    std::fprintf(g_dump_file, "    names:");
    std::string word;
    int printed = 0;
    for (UINT i = 0; i < size && printed < 24; ++i) {
        const char c = bytecode[i];
        if (c >= 0x20 && c < 0x7F) {
            word.push_back(c);
            continue;
        }
        if (word.size() >= 4 && (std::isalpha(static_cast<unsigned char>(word[0])) || word[0] == '_')) {
            std::fprintf(g_dump_file, " %s", word.c_str());
            ++printed;
        }
        word.clear();
    }
    std::fprintf(g_dump_file, "\n");
}

static void DumpBoundTextures(IDirect3DDevice9 *device)
{
    for (DWORD stage = 0; stage < 8; ++stage) {
        IDirect3DBaseTexture9 *base = nullptr;
        if (FAILED(device->GetTexture(stage, &base)) || !base) continue;

        IDirect3DTexture9 *texture = nullptr;
        if (SUCCEEDED(base->QueryInterface(IID_IDirect3DTexture9, reinterpret_cast<void **>(&texture)))) {
            D3DSURFACE_DESC desc = {};
            if (SUCCEEDED(texture->GetLevelDesc(0, &desc))) {
                const DWORD format = static_cast<DWORD>(desc.Format);
                char fourcc[5] = {};
                for (int i = 0; i < 4; ++i) {
                    const char c = static_cast<char>((format >> (i * 8)) & 0xFF);
                    fourcc[i] = (c >= 0x20 && c < 0x7F) ? c : '.';
                }
                std::fprintf(g_dump_file, "    s%lu  %ux%u  format %lu (%s)\n",
                             stage, desc.Width, desc.Height, format, fourcc);
            }
            texture->Release();
        } else {
            std::fprintf(g_dump_file, "    s%lu  (not a 2D texture)\n", stage);
        }
        base->Release();
    }
}

// Fullscreen passes are drawn as one or two triangles, which keeps the dump to
// the post-processing chain instead of every piece of city geometry.
static void DumpConstants(IDirect3DDevice9 *device, bool vertex, int registers)
{
    std::vector<float> values(static_cast<size_t>(registers) * 4, 0.0f);
    const HRESULT result = vertex
        ? device->GetVertexShaderConstantF(0, values.data(), registers)
        : device->GetPixelShaderConstantF(0, values.data(), registers);
    if (FAILED(result)) return;

    std::fprintf(g_dump_file, "    %s constants:\n", vertex ? "vertex" : "pixel");
    for (int reg = 0; reg < registers; ++reg) {
        const float *v = &values[static_cast<size_t>(reg) * 4];
        // Skip empty registers so the interesting rows stay findable.
        if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f && v[3] == 0.0f) continue;
        std::fprintf(g_dump_file, "      c%-3d % 12.5f % 12.5f % 12.5f % 12.5f\n",
                     reg, v[0], v[1], v[2], v[3]);
    }
}

static void DumpPostDraw(IDirect3DDevice9 *device, UINT primitives)
{
    if (!g_dump_file) return;
    // One entry per distinct pixel shader keeps the frame readable while still
    // covering every pass, whatever primitive count it happens to use.
    if (g_dumped_shaders.find(g_current_shader) != g_dumped_shaders.end()) return;

    const int index = static_cast<int>(g_dumped_shaders.size());
    g_dumped_shaders.emplace(g_current_shader, index);

    std::fprintf(g_dump_file, "pass %d  shader %p  %u primitives\n", index, (void *)g_current_shader, primitives);
    if (g_current_shader) DumpShaderNames(g_current_shader);
    DumpBoundTextures(device);
    // Fullscreen passes carry the post-processing constants, including whatever
    // the engine uses to linearise the depth buffer.
    if (primitives <= 2) DumpConstants(device, false, 16);
    if (primitives > 500 && g_dumped_shaders.size() < 4) DumpConstants(device, true, 96);
    std::fprintf(g_dump_file, "\n");
}

static void BeginDump()
{
    if (g_dump_file) return;
    g_dumped_shaders.clear();
    g_dump_file = std::fopen(DumpPath().c_str(), "w");
    g_dump_until = GetTickCount64() + 400;
}

static void MaybeEndDump()
{
    if (!g_dump_file) return;
    if (GetTickCount64() < g_dump_until && g_dumped_shaders.size() < 250) return;
    std::fprintf(g_dump_file, "%d distinct pixel shaders\n", static_cast<int>(g_dumped_shaders.size()));
    std::fclose(g_dump_file);
    g_dump_file = nullptr;
}

static void ApplyShaderConstants(IDirect3DDevice9 *device, UINT primitives)
{
    CaptureCamera(device, primitives);

    DumpPostDraw(device, primitives);
    CaptureSceneDepth(device, primitives);

    switch (ClassifyShader(g_current_shader)) {
    case kShaderCloud: ApplyCloudConstants(device); break;
    case kShaderDepth: CaptureDepthResources(device); break;
    case kShaderVolumetric:
        CaptureDepthResources(device);
        ApplyVolumetricConstants(device);
        break;
    case kShaderBloom: ApplyLightingConstants(device); break;
    default: break;
    }
}

// Swatches of the live sky palette, which is where a WoSTweaks style shows up.
// HDR values are clamped only for display; the hover text has the real ones.
static void DrawStylePalette()
{
    if (!g_style_palette.valid) {
        ImGui::TextDisabled("Стиль WoSTweaks: небо ещё не отрисовано, облака в стандартных цветах.");
        return;
    }
    const auto swatch = [](const char *label, const float *rgb) {
        const float peak = (std::max)((std::max)(rgb[0], rgb[1]), (std::max)(rgb[2], 1.0f));
        ImGui::ColorButton(label, ImVec4(rgb[0] / peak, rgb[1] / peak, rgb[2] / peak, 1.0f),
                           ImGuiColorEditFlags_NoTooltip, ImVec2(18.0f, 18.0f));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s: %.3f  %.3f  %.3f", label, rgb[0], rgb[1], rgb[2]);
        ImGui::SameLine();
    };
    float ambient[4];
    CloudAmbientConstant(ambient);
    ImGui::TextUnformatted("Стиль WoSTweaks:");
    ImGui::SameLine();
    swatch("Горизонт", g_style_palette.horizon);
    swatch("Зенит", g_style_palette.zenith);
    swatch("Туман", g_style_palette.fog);
    const float sun[3] = { WosCloudSunSync::color[0], WosCloudSunSync::color[1], WosCloudSunSync::color[2] };
    swatch("Солнце", sun);
    ImGui::TextUnformatted("->");
    ImGui::SameLine();
    swatch("Тень облаков", ambient);
    ImGui::NewLine();
}

static void DrawPresetTab(bool &changed)
{
    ImGui::TextWrapped("Выберите пресет и нажмите «Применить». Пресет меняет только облака — "
                       "освещение, тонмаппинг и остальной рендер остаются как настроено.");
    ImGui::TextWrapped("Цвета берутся из активного стиля WoSTweaks (Environment RGB): солнечная сторона — "
                       "из его света, теневая — из его неба. Сколько неба брать, задаёт пресет "
                       "(«Цвет от стиля» на вкладке облаков). Стиль можно менять в любой момент, пресет "
                       "применять заново не нужно.");
    DrawStylePalette();
    ImGui::Spacing();

    const float list_height = ImGui::GetTextLineHeightWithSpacing() * 9.0f;
    if (ImGui::BeginListBox("##presets", ImVec2(-1.0f, list_height))) {
        for (int index = 0; index < static_cast<int>(g_presets.size()); ++index) {
            ImGui::PushID(index);
            const bool selected = index == g_selected_preset;
            if (ImGui::Selectable(g_presets[index].name.c_str(), selected,
                                  ImGuiSelectableFlags_AllowDoubleClick)) {
                g_selected_preset = index;
                if (ImGui::IsMouseDoubleClicked(0)) { ApplyPreset(g_presets[index]); changed = true; }
            }
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }

    const bool have_selection = g_selected_preset >= 0 && g_selected_preset < static_cast<int>(g_presets.size());
    if (have_selection && !g_presets[g_selected_preset].description.empty())
        ImGui::TextWrapped("%s", g_presets[g_selected_preset].description.c_str());

    ImGui::BeginDisabled(!have_selection);
    if (ImGui::Button("Применить")) { ApplyPreset(g_presets[g_selected_preset]); changed = true; }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Обновить список")) RefreshPresets();
    ImGui::SameLine();
    if (ImGui::Button("Сбросить облака")) {
        g_volumetric = VolumetricSettings{};
        changed = true;
        g_preset_status = "Возвращены стандартные облака.";
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("Сохранить текущие настройки облаков");
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputText("##preset_name", g_preset_name, sizeof(g_preset_name));
    ImGui::SameLine();
    if (ImGui::Button("Сохранить как пресет")) SaveCurrentAsPreset();
    if (!g_preset_status.empty()) ImGui::TextWrapped("%s", g_preset_status.c_str());
}

static void DrawCloudLowResSection();

static void DrawVolumeTab(bool &changed)
{
    if (!g_volumetric_last)
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.35f, 1.0f),
                           "Пасс depth_of_field_blur не вызывается движком");
    else if (!g_cam_valid)
        ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.20f, 1.0f), "Камера не найдена");
    else
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.45f, 1.0f), "Камера: %.0f  %.0f  %.0f",
                           g_cam_pos[0], g_cam_pos[1], g_cam_pos[2]);
    ImGui::Separator();

    changed |= ImGui::SliderFloat("Низ слоя", &g_volumetric.bottom, 0.0f, 3000.0f, "%.0f");
    changed |= ImGui::SliderFloat("Толщина", &g_volumetric.thickness, 20.0f, 1500.0f, "%.0f");
    changed |= ImGui::SliderFloat("Покрытие", &g_volumetric.coverage, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::SliderFloat("Размер облаков", &g_volumetric.size, 80.0f, 3000.0f, "%.0f");
    changed |= ImGui::SliderFloat("Непрозрачность", &g_volumetric.opacity, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::SliderFloat("Мелкие детали", &g_volumetric.detail, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::SliderFloat("Яркость", &g_volumetric.brightness, 0.45f, 1.55f, "%.2f");
    changed |= ImGui::SliderFloat("Ветер", &g_volumetric.wind, 0.0f, 120.0f, "%.1f");
    changed |= ImGui::SliderFloat("Цвет от стиля", &g_volumetric.style_tint, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("0 — стандартная голубая тень, 1 — тень целиком в цветах неба стиля WoSTweaks.");
    DrawStylePalette();

    ImGui::Spacing();
    if (ImGui::Button("У крыш")) {
        g_volumetric.bottom = 230.0f;
        g_volumetric.thickness = 200.0f;
        g_volumetric.coverage = 0.58f;
        g_volumetric.size = 340.0f;
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Высоко")) {
        g_volumetric.bottom = 520.0f;
        g_volumetric.thickness = 320.0f;
        g_volumetric.coverage = 0.45f;
        g_volumetric.size = 620.0f;
        changed = true;
    }
    ImGui::TextWrapped("Слой задаётся в мировых единицах: улица — 0, крыши — около 210.");
    DrawCloudLowResSection();
}

static void DrawLightingTab(bool &changed)
{
    // The fog needs both the camera and the borrowed depth texture. Say plainly
    // which one is missing rather than leaving a dead slider panel.
    if (!g_cam_valid || !g_depth_valid) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Нет данных: %s%s",
                           g_cam_valid ? "" : "камера ",
                           g_depth_valid ? "" : "глубина");
        ImGui::TextWrapped("Глубина берётся с пасса depth-of-field. Если её нет, "
                           "включите DOF в настройках игры.");
    } else {
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "Камера: %.0f %.0f %.0f",
                           g_cam_pos[0], g_cam_pos[1], g_cam_pos[2]);
    }
    ImGui::Separator();

    changed |= ImGui::Checkbox("Включить дымку и лучи", &g_lighting.enabled);
    ImGui::Spacing();

    ImGui::TextDisabled("Дымка");
    changed |= ImGui::SliderFloat("Плотность дымки", &g_lighting.fog_density, 0.0f, 3.0f, "%.2f");
    changed |= ImGui::SliderFloat("Спад по высоте", &g_lighting.fog_falloff, 0.0005f, 0.08f, "%.4f");
    changed |= ImGui::SliderFloat("Опорная высота дымки", &g_lighting.fog_base_height, -200.0f, 400.0f, "%.0f");
    ImGui::TextWrapped("Ниже опорной высоты дымка гуще. Это не нижняя граница облаков; высота облаков задаётся на вкладке объёма.");
    changed |= ImGui::SliderFloat("Чистая зона", &g_lighting.fog_start, 0.0f, 120.0f, "%.0f");
    changed |= ImGui::SliderFloat("Максимум", &g_lighting.fog_max, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::ColorEdit3("Цвет дымки", g_lighting.fog_color);
    changed |= ImGui::SliderFloat("Дымка по стилю", &g_lighting.fog_style, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("1 — цвет дымки берётся из тумана стиля WoSTweaks, 0 — из цвета выше.");
    changed |= ImGui::SliderFloat("Дымка на небе", &g_lighting.sky_haze, 0.0f, 1.0f, "%.2f");

    ImGui::Spacing();
    ImGui::TextDisabled("Солнце");
    ImGui::TextUnformatted(WosCloudSunSync::valid ? "Sun: synchronized with native directional light"
                           : WosCloudSunSync::held ? "Sun: holding the last native directional light"
                           : "Sun: manual fallback (no native directional light seen yet)");
    changed |= ImGui::SliderFloat3("Направление (резерв)", g_lighting.sun_dir, -1.0f, 1.0f, "%.2f");
    changed |= ImGui::ColorEdit3("Цвет подсвета", g_lighting.inscatter_color);
    changed |= ImGui::SliderFloat("Подсвет", &g_lighting.inscatter, 0.0f, 1.0f, "%.2f");
    changed |= ImGui::SliderFloat("Фокус подсвета", &g_lighting.inscatter_focus, 1.0f, 24.0f, "%.1f");

    ImGui::Spacing();
    ImGui::TextDisabled("Лучи");
    changed |= ImGui::SliderFloat("Сила лучей", &g_lighting.shaft_strength, 0.0f, 3.0f, "%.2f");
    changed |= ImGui::SliderFloat("Длина лучей", &g_lighting.shaft_length, 0.05f, 1.20f, "%.2f");
    changed |= ImGui::SliderFloat("Порог лучей", &g_lighting.shaft_threshold, 0.0f, 1.0f, "%.2f");

    ImGui::Spacing();
    ImGui::TextDisabled("Тонмаппинг и экспозиция");
    changed |= ImGui::Combo("Тонмаппер", &g_lighting.tone_mode, "GTA (исходный)\0AgX\0ACES\0\0");
    if (g_lighting.tone_mode == 0) {
        ImGui::TextWrapped("Исходная цепочка: ванильная экспозиция и Reinhard. Ползунки ниже в этом режиме не действуют.");
    } else {
        changed |= ImGui::SliderFloat("Компенсация экспозиции, EV", &g_lighting.exposure_ev, -3.0f, 3.0f, "%.2f");
        changed |= ImGui::SliderFloat("Предел затемнения, EV", &g_lighting.exposure_min_ev, -10.0f, 0.0f, "%.1f");
        changed |= ImGui::SliderFloat("Предел осветления, EV", &g_lighting.exposure_max_ev, 0.0f, 4.0f, "%.1f");
        ImGui::TextWrapped("Осветление выше нуля открывает тёмные сцены сильнее, чем игра. Ночь станет светлее.");
        if (g_lighting.tone_mode == 1)
            changed |= ImGui::SliderFloat("Контраст AgX (punchy)", &g_lighting.agx_punch, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Доля GTA-грейда", &g_lighting.grade_amount, 0.0f, 1.0f, "%.2f");
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Служебное");
    changed |= ImGui::SliderFloat("Вертикальный FOV", &g_lighting.fov, 45.0f, 100.0f, "%.1f");
    ImGui::Combo("Отладка", &g_lighting.debug_view,
                 "Обычный вид Плотность дымки Мировая высота Линейная глубина ");
    if (ImGui::Button("Сбросить освещение")) {
        g_lighting = LightingSettings{};
        changed = true;
    }
}
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_pcss.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_normals.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/cascade_probe.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/cascade_material.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_indirect.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_material_context.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/rsm_geometry_capture.h"
#include "WoS_Deferred/full_deferred_staged/integration/native/WoS_VolumetricClouds/live_menu/native_rsm.h"
#include "WoS_Deferred/full_deferred_staged/integration/shader_constant_cache.h"
#include "WoS_Deferred/full_deferred_staged/integration/deferred_runtime.h"
#include "WoS_Deferred/full_deferred_staged/integration/deferred_control.h"
#include "WoS_Deferred/full_deferred_staged/integration/primary_gi_provider.h"
#include "WoS_Deferred/full_deferred_staged/integration/deferred_gi_control.h"
#include "WoS_Deferred/full_deferred_staged/integration/deferred_local_shadow_replay.h"
#include "WoS_Deferred/taa_native/taa_runtime.h"
#include "WoS_Deferred/dlss_native/dlss_runtime.h"
#include "WoS_Water/ssr/water_ssr.h"
#include "WoS_Deferred/chimney_smoke/chimney_smoke.h"
#include "WoS_Deferred/street_steam/street_steam.h"
#include "WoS_Deferred/soft_particles/soft_particles.h"
#include "WoS_Deferred/cloud_lowres/cloud_lowres.h"
#include "WoS_Deferred/full_deferred_staged/integration/native_karis_bloom.h"
#include "WoS_Deferred/night_reflection/night_reflection.h"
#include "WoS_Deferred/day_cycle/day_cycle.h"
static bool DayCycleSmoothActive() { return WosDayCycle::SmoothActive(); }
static float DayCycleNoonWeight() { return WosDayCycle::NoonSkyWeight(); }
static float DayCycleSolarMask() { return WosDayCycle::SolarMask(); }
static float DayCycleLunarMask() { return WosDayCycle::LunarMask(); }
#include "WoS_Deferred/full_deferred_staged/integration/streaming_tune.h"
namespace WosCascadeShadowBridge {
static bool Prepare(IDirect3DDevice9*d,unsigned request){
    const double eye[3]={WosCascadeProbe::cameraPosition.x,WosCascadeProbe::cameraPosition.y,WosCascadeProbe::cameraPosition.z};
    return WosCascadeShadow::Prepare(d,request,WosCascadeProbe::plan,WosCascadeProbe::mainScene,eye,WosCascadeProbe::updateMask);
}
static const WosCascadeProbe::Sink kSink={Prepare,WosCascadeShadow::BeginReplay,WosCascadeShadow::SelectTile,WosCascadeShadow::EndReplay};
static const WosCascadeProbe::HeightSink kHeightSink={WosSkyHeight::Prepare,WosSkyHeight::Select};
static void Arm(){
    WosLocalShadow::FrameEnd();
    WosShadowWork::EndFrame(WosCascadeProbe::prepareCpuMs,WosCascadeProbe::replayCpuMs);WosHookProfile::EndFrame();
    WosCascadeShadow::sourceDraws=WosCascadeProbe::replayed;
    WosCascadeShadow::probeStatus=WosCascadeProbe::status;
    WosCascadeShadow::probeReady=WosCascadeProbe::ready?1u:0u;
    WosCascadeShadow::probeFailed=WosCascadeProbe::failed;
    WosCascadeShadow::probeCalls=WosCascadeProbe::prepareCalls;
    WosCascadeShadow::probeEntries=WosCascadeProbe::prepareEntries;
    WosCascadeShadow::skippedShader=WosCascadeProbe::skippedShader;
    WosCascadeShadow::skippedInstance=WosCascadeProbe::skippedInstance;
    WosCascadeShadow::staggerUpdated=WosCascadeProbe::staggerUpdated;
    WosCascadeShadow::staggerForced=WosCascadeProbe::staggerForced;
    WosCloudLight::coverage=g_volumetric.coverage;
    WosCloudLight::opacity=g_volumetric.opacity;
    WosCloudLight::sourceValid=g_cloud_params_seen;
    // Freeze wind once for the next frame; bloom and city read this same phase.
    g_cloud_frame_wind=g_volumetric.wind*ElapsedSeconds()/(std::max)(g_volumetric.size,20.f);
    WosCloudShadow::bottom=g_volumetric.bottom;
    WosCloudShadow::coverage=g_volumetric.coverage;
    WosCloudShadow::size=g_volumetric.size;
    WosCloudShadow::opacity=g_volumetric.opacity;
    WosCloudShadow::thickness=g_volumetric.thickness;
    WosCloudShadow::detail=g_volumetric.detail;
    WosCloudShadow::wind=g_cloud_frame_wind;
    WosCloudShadow::sourceValid=g_cloud_params_seen;
    g_cloud_params_seen=false;
    g_cloud_sun_transmittance=WosCloudLight::Transmittance();
    // The resolve scales the same radiance a second time, so it has to know
    // what the table lost already; without this the two darken the sun twice
    // and a covered sky goes black.
    WosCloudShadow::uniformTransmittance=g_cloud_sun_transmittance;
    WosDeferred::temporalAAActive=WosTaa::enabled&&!WosTaa::faulted;
    if(WosCascadeShadow::Armed()){
        WosCascadeProbe::sinkResolution=WosCascadeShadow::TileRequest();
        WosCascadeProbe::sinkDistance=WosCascadeShadow::distance;
        WosCascadeProbe::sinkStagger=WosCascadeShadow::stagger;
        WosCascadeProbe::saCasters=WosCascadeShadow::saCasters;
        WosCascadeProbe::sink=&kSink;WosCascadeProbe::heightSink=&kHeightSink;
    }
    else if(WosCascadeProbe::sink==&kSink){
        WosCascadeProbe::sink=nullptr;WosCascadeProbe::heightSink=nullptr;WosCascadeProbe::Reset();WosCascadeShadow::ReleaseAtlas();WosSkyHeight::Release();
    }
}
}

namespace WosVolumetricBridge {
static int lastFrame=-1;
// One call per frame, at the native bloom composite: the scene HDR target is
// complete and still linear there, and the classifier has already proven that
// this draw happens exactly once in a frame. A second bloom draw in some other
// scene would otherwise add a second set of shafts, so the frame index gates it.
static void Draw(IDirect3DDevice9*d,bool bloom){
    if(!bloom||WosProbe::suppress||WosDeferred::busy||(!WosVolumetric::Armed()&&!WosDeferred::rainEnabled))return;
    if(lastFrame==g_frame_index)return;
    if(!WosIndirectCamera::frameReady)return;
    // Volumetric and rain bind their shaders through the hooked SetPixelShader but
    // restore through a state block, so g_current_shader would be left on their
    // composite and SSGI, which tests the bloom shader after this, would skip.
    struct ShaderKeep{IDirect3DPixelShader9*s=g_current_shader;~ShaderKeep(){g_current_shader=s;}}keep;
    IDirect3DBaseTexture9*bound=nullptr;
    if(FAILED(d->GetTexture(0,&bound))||!bound)return;
    IDirect3DTexture9*hdr=nullptr;
    const bool isTexture=SUCCEEDED(bound->QueryInterface(IID_IDirect3DTexture9,reinterpret_cast<void**>(&hdr)));
    bound->Release();
    if(!isTexture||!hdr)return;
    D3DSURFACE_DESC desc={};
    IDirect3DTexture9*depth=nullptr;
    WosIndirectCamera::Camera camera;
    if(SUCCEEDED(hdr->GetLevelDesc(0,&desc))&&desc.Format==D3DFMT_A16B16G16R16F&&
       desc.Width>=320&&desc.Height>=200&&desc.Width<=4096&&desc.Height<=4096&&
       WosIndirectCamera::Acquire(desc.Width,desc.Height,camera,depth,WosIndirectCamera::CurrentScene())&&depth){
        bool rendered=WosVolumetric::Render(d,hdr,depth,camera.relativeInverse,camera.worldOrigin,camera.scene);
        if(WosDeferred::rainEnabled)
            rendered=WosRain::Render(d,hdr,depth,camera.relativeInverse,camera.worldOrigin,WosDeferred::Directory(),WosDeferred::rainfallIntensity)||rendered;
        if(rendered)lastFrame=g_frame_index;
    }
    if(depth)depth->Release();
    hdr->Release();
}
}
static void RendererFrameEnd(){WosSmaa::FrameEnd();WosTaa::FrameEnd();WosDlss::FrameEnd();WosNativeClear::BeginIfActive();WosNativeClear::Finish("PRESENT");WosNormals::FrameEnd();WosPCSS::FrameEnd();WosCascadeProbe::FrameEnd();WosCascadeMaterial::FrameEnd();WosRSMGeometry::FrameEnd();WosIndirect::FrameEnd();WosNativeMaterialContext::Finish("PRESENT");WosNativeRSM::FrameEnd();WosDeferred::FrameEnd();WosCascadeShadowBridge::Arm();WosCloudSunSync::Reset();}


// Constructed before the other draw scopes, destroyed after they restore state.
// The recognized native postprocess has already drawn; HUD draws come later.
struct NativeSmaaScope {
    IDirect3DDevice9*d; bool candidate=false,success=false;
    NativeSmaaScope(IDirect3DDevice9*dev):d(dev){
        candidate=((WosSmaa::enabled&&!WosSmaa::done&&!WosSmaa::faulted)||(WosTaa::enabled&&!WosTaa::faulted&&!WosTaa::attemptedThisFrame))
            &&!WosProbe::suppress&&!WosDeferred::busy&&!WosDeferredShadow::recording
            &&ClassifyShader(g_current_shader)==kShaderBloom;
    }
    ~NativeSmaaScope(){
        if(!candidate||!success)return;
        const bool suppress=WosProbe::suppress,busy=WosDeferred::busy;
        auto*shader=g_current_shader;
        WosProbe::suppress=true;WosDeferred::busy=true;
        if(WosSmaa::enabled&&!WosSmaa::done&&!WosSmaa::faulted)WosSmaa::Render(d);
        if(WosTaa::enabled&&!WosTaa::faulted&&!WosTaa::attemptedThisFrame){
            IDirect3DSurface9*rt=nullptr;D3DSURFACE_DESC desc={};
            if(SUCCEEDED(d->GetRenderTarget(0,&rt))&&rt&&SUCCEEDED(rt->GetDesc(&desc))){
                WosIndirectCamera::Camera camera;IDirect3DTexture9*depth=nullptr;
                if(WosIndirectCamera::Acquire(desc.Width,desc.Height,camera,depth,WosIndirectCamera::CurrentScene())){
                    if(WosDlss::enabled){
                        if(WosVolumetric::sunValid){for(int _i=0;_i<3;++_i){WosDlss::froxelSunDir[_i]=WosVolumetric::sunDirection[_i];WosDlss::froxelSunColor[_i]=WosVolumetric::sunColour[_i];}}
                        WosDlss::froxelAnisotropy=WosVolumetric::anisotropy;
                        WosDlss::froxelBaseHeight=WosVolumetric::fogBaseHeight;
                        WosDlss::froxelHeightFalloff=WosVolumetric::fogHeightFalloff;
                        WosDlss::froxelMaxDistance=WosVolumetric::fogDistance;
                        for(int _i=0;_i<3;++_i)WosDlss::froxelFogColor[_i]=WosVolumetric::fogColour[_i];
                        WosDlss::froxelCascadeValid=WosCascadeShadow::ExportForCompute(camera.worldOrigin,WosDlss::froxelCascadeRows,WosDlss::froxelCascadeRange,WosDlss::froxelShadowParams,WosDlss::froxelCascadeAtlas);
                    }
                    if(WosDlss::enabled&&WosDlss::Resolve(d,depth,camera.relativeInverse,camera.worldOrigin,WosTaa::frame.active,WosTaa::frame.pixel,WosTaa::frame.ndc)){
                        // DLAA took this frame: TAA keeps jittering and restarts its history if DLAA stops.
                        WosTaa::attemptedThisFrame=WosTaa::resolvedThisFrame=true;WosTaa::lastWidth=desc.Width;WosTaa::lastHeight=desc.Height;
                        WosTaa::historyValid=false;WosTaa::status="TAA idle: DLAA resolved this frame";
                    }
                    else WosTaa::Resolve(d,depth,camera.relativeInverse,camera.worldOrigin);
                }
                else{WosTaa::attemptedThisFrame=true;++WosTaa::skipped;WosTaa::historyValid=false;WosTaa::status="TAA waiting for the engine camera and scene depth";}
                if(depth)depth->Release();
            }
            if(rt)rt->Release();
        }
        g_current_shader=shader;
        WosDeferred::busy=busy;WosProbe::suppress=suppress;
        WosDeferredShadow::Invalidate();
    }
};

#include "wos_menu_ui.h"
#include "wos_d3d9_hooks.h"

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        WosStreaming::Install();
        PatchGameImports();
    }
    return TRUE;
}
