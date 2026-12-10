#pragma once
// D3D9, DirectInput, and WndProc hooks + device vtable patching.

extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static LRESULT CALLBACK CloudWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (g_menu_visible && ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam))
        return TRUE;
    if (g_menu_visible && ImGui::GetCurrentContext()) {
        const ImGuiIO &io = ImGui::GetIO();
        if (io.WantCaptureMouse || io.WantCaptureKeyboard)
            return TRUE;
    }
    return g_original_wndproc
        ? CallWindowProcW(g_original_wndproc, hwnd, message, wparam, lparam)
        : DefWindowProcW(hwnd, message, wparam, lparam);
}

static void InitImGui(IDirect3DDevice9 *device)
{
    if (g_imgui_ready) return;
    D3DDEVICE_CREATION_PARAMETERS creation = {};
    if (FAILED(device->GetCreationParameters(&creation))) return;
    g_window = creation.hFocusWindow;
    if (!g_window) return;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 3.0f;
    style.FrameRounding = 2.0f;
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.05f, 0.20f, 0.38f, 1.0f);
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.18f, 0.58f, 0.95f, 1.0f);
    style.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.35f, 0.75f, 1.0f, 1.0f);

    if (!ImGui_ImplWin32_Init(g_window) || !ImGui_ImplDX9_Init(device)) return;
    g_original_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(CloudWndProc)));
    LoadSettings();
    RefreshPresets();
    g_imgui_ready = true;
}

static unsigned RehookDevice(IDirect3DDevice9*device);
static HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *params)
{
    // Module resets below still set targets, states and constants on their way
    // out, and the device returns to its defaults inside Reset: the eligibility
    // shadow learns nothing until the call is done, then both caches start clean.
    WosDeferredShadow::BeginDeviceReset();
    WosSmaa::Reset();WosConstCache::OnReset();
    WosTaa::Reset();
    WosDlss::Reset();
    WosWaterSSR::Reset();
    WosChimneySmoke::Reset();
    WosStreetSteam::Reset();
    WosSoftParticles::Reset();
    WosNightReflection::Reset();
    WosCloudLowRes::Reset();
    WosKarisBloom::Reset();
    WosDeferredControl::Reset();
    WosDeferred::Reset();
    WosNativeClear::Finish("RESET");
    WosNormals::Reset();
    WosPCSS::Reset();
    WosProbe::Finish("DEVICE_RESET");
    WosCascadeProbe::Reset();
    WosCascadeMaterial::Reset();
    WosNativeMaterialContext::Finish("RESET");
    WosRSMGeometry::Reset();
    WosIndirect::Reset();
    ReleaseDepthResources();
    if (g_imgui_ready) ImGui_ImplDX9_InvalidateDeviceObjects();
    const HRESULT result = g_original_reset(device, params);
    WosDeferredShadow::EndDeviceReset(result);RehookDevice(device);WosConstCache::OnReset();
    if(SUCCEEDED(result))WosNativeRSM::Initialize(device);
    if (g_imgui_ready && SUCCEEDED(result)) ImGui_ImplDX9_CreateDeviceObjects();
    return result;
}

static HRESULT STDMETHODCALLTYPE HookBeginScene(IDirect3DDevice9 *device)
{
    RehookDevice(device);
    WosDeferred::ReleaseMrtForNative(device);
    WosNativeClear::BeginIfActive();
    if(WosIndirect::enabled||WosDeferred::enabled){WosIndirectCamera::Begin(reinterpret_cast<uintptr_t>(_ReturnAddress()));if(reinterpret_cast<uintptr_t>(_ReturnAddress())==0x009dcf3a)WosIndirectMaterials::BeginFrame();}
    WosEngineProbe::BeforeBeginScene(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    try {WosCascadeProbe::Prepare(device,reinterpret_cast<uintptr_t>(_ReturnAddress()));if(WosCascadeProbe::ready&&!WosLocalShadow::valid)WosLocalShadow::Prepare(device);} catch(...) {WosCascadeProbe::Reset();WosCascadeProbe::status="Cascade preparation failed";}
    return g_original_begin_scene(device);
}

static HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9 *device)
{
    WosDeferred::Flush(device);
    InitImGui(device);
    ++g_frame_index;
    g_track_sampled = false;
    g_cam_captured_this_frame = false;
    g_cam_valid = false;
    g_inverse_projection_valid = false;
    g_depth_captured_this_frame = false;
    g_volumetric_last = g_volumetric_seen;
    g_volumetric_seen = false;
    WosNightReflection::UpdateSky(g_style_palette.valid, g_style_palette.zenith);
    WosVolumetric::UpdateSkyPalette(g_style_palette.valid, g_style_palette.fog, g_style_palette.horizon, g_style_palette.zenith);
    WosNightReflection::WriteStatus();
    WosDayCycle::Update();
    WosDayCycle::WriteStatus();
    if (WosCascadeProbe::SaCasters::CityHidden()) {
        WosChimneySmoke::Forget();
        WosStreetSteam::emitters.clear();
        WosNightLamps::lamps.clear();
        const void* saLightsRaw = nullptr;
        const unsigned saLightsCount = WosCascadeProbe::SaCasters::NightLights(&saLightsRaw);
        WosNightLamps::UpdateExternal(
            WosDayCycle::enabled && WosDayCycle::clockValid, WosDayCycle::CurrentHours(), WosNightReflection::night,
            static_cast<const WosNightLamps::ExternalLamp*>(saLightsRaw), saLightsCount);
    } else {
        WosNightLamps::Update(WosDayCycle::enabled && WosDayCycle::clockValid, WosDayCycle::CurrentHours(), WosNightReflection::night);
    }
    WosNightLamps::WriteStatus();
    MaybeEndDump();
    if ((GetAsyncKeyState(VK_F6) & 1) != 0) BeginDump();
    if ((GetAsyncKeyState(VK_F4) & 1) != 0) ToggleRecording();
    if ((GetAsyncKeyState(VK_F3) & 1) != 0) {
        g_menu_visible = !g_menu_visible;
        for (bool &button : g_di_buttons) button = false;
        g_di_wheel = 0.0f;
        if (g_menu_visible) {
            g_cursor_placed = false;
            ClipCursor(nullptr);
        }
    }
    if (g_imgui_ready) {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGuiIO &io = ImGui::GetIO();
        io.MouseDrawCursor = g_menu_visible;
        if (g_menu_visible && g_di_mouse_seen) {
            io.AddMousePosEvent(g_cursor_x, g_cursor_y);
            for (int button = 0; button < 3; ++button)
                io.AddMouseButtonEvent(button, g_di_buttons[button]);
            if (g_di_wheel != 0.0f) {
                io.AddMouseWheelEvent(0.0f, g_di_wheel);
                g_di_wheel = 0.0f;
            }
        }
        ImGui::NewFrame();
        if (g_menu_visible) DrawMenu();
        ImGui::EndFrame();
        ImGui::Render();
        WosProbe::suppress = true;
        {ImDrawData*drawData=ImGui::GetDrawData();if(drawData&&drawData->TotalVtxCount>0)ImGui_ImplDX9_RenderDrawData(drawData);}
        WosProbe::suppress = false;
    }
    return g_original_end_scene(device);
}

static HRESULT STDMETHODCALLTYPE HookSetPixelShader(IDirect3DDevice9 *device, IDirect3DPixelShader9 *shader)
{
    WosHookProfile::Setter prof;
    g_current_shader = shader;
    const HRESULT result=g_original_set_pixel_shader(device, shader);prof.Native();
    if(SUCCEEDED(result)){WosNativeRSM::RegisterPS(device,shader);WosDeferredShadow::OnSetPixelShader(shader);}
    return result;
}

static HRESULT STDMETHODCALLTYPE HookSetVertexShader(IDirect3DDevice9*d,IDirect3DVertexShader9*p){WosHookProfile::Setter prof;const HRESULT hr=g_original_set_vertex_shader(d,p);prof.Native();if(SUCCEEDED(hr)){WosNativeRSM::RegisterVS(d,p);WosDeferredShadow::OnSetVertexShader(p);}return hr;}
static HRESULT STDMETHODCALLTYPE HookSetTexture(IDirect3DDevice9*d,DWORD stage,IDirect3DBaseTexture9*t){WosHookProfile::Setter prof;t=WosNightReflection::Substitute(d,t);const HRESULT hr=g_original_set_texture(d,stage,t);prof.Native();if(SUCCEEDED(hr))WosNativeRSM::RegisterTexture(d,t);return hr;}
#include "../../../WoS_Water/native_water.h"
static HRESULT STDMETHODCALLTYPE HookCreatePixelShader(IDirect3DDevice9*d,const DWORD*bytes,IDirect3DPixelShader9**out){
    const HRESULT hr=g_original_create_pixel_shader(d,bytes,out);
    if(SUCCEEDED(hr)&&out&&!WosDeferred::busy){
        WosWater::Replace(d,out,g_original_create_pixel_shader,g_module);
        WosSoftParticles::Register(*out,bytes,true);
        WosNativeRSM::RegisterPS(d,*out);
        OnPixelShaderCreated(*out);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE HookCreateVertexShader(IDirect3DDevice9*d,const DWORD*bytes,IDirect3DVertexShader9**out){const HRESULT hr=g_original_create_vertex_shader(d,bytes,out);if(SUCCEEDED(hr)&&out){WosNativeRSM::RegisterVS(d,*out);WosSoftParticles::Register(*out,bytes,false);}return hr;}
static HRESULT STDMETHODCALLTYPE HookCreateTexture(IDirect3DDevice9*d,UINT w,UINT h,UINT levels,DWORD usage,D3DFORMAT format,D3DPOOL pool,IDirect3DTexture9**out,HANDLE*shared){const HRESULT hr=g_original_create_texture(d,w,h,levels,usage,format,pool,out,shared);if(SUCCEEDED(hr)&&out&&!WosDeferred::busy)WosNativeRSM::RegisterTexture(d,*out);return hr;}

// Bloom, cloud and sky passes ride on draws that use one of our exWoS shaders.
// Nearly every draw has some other shader, and for it each step below is a
// no-op that never touches the device, so one classification decides the
// whole block. Otherwise the steps run exactly as before, each re-testing the
// shader, because a pass may leave g_current_shader changed. The two scopes
// live until the draw hook returns, in the same order as the locals they were.
struct BloomPasses {
    std::optional<WosCloudLowRes::BloomScope> cloud;
    std::optional<WosVolumetric::SkyScope> lampSky;
    std::optional<WosKarisBloom::Scope> karisBloom;
    explicit BloomPasses(IDirect3DDevice9 *device)
    {
        const int sk = ClassifyShader(g_current_shader);
        if (sk == kShaderOther) return;
        const bool isBloom = (sk == kShaderBloom);
        WosDeferred::ReleaseMrtForNative(device);
        WosDeferred::BloomCitySSR(device, isBloom);
        WosWaterSSR::BloomDraw(device, isBloom);
        if (!WosCascadeProbe::SaCasters::CityHidden()) {
            WosChimneySmoke::BloomDraw(device, isBloom);
            WosStreetSteam::BloomDraw(device, isBloom);
        }
        WosVolumetricBridge::Draw(device, isBloom);
        cloud.emplace(device, isBloom,
            g_lighting.enabled && g_cam_valid && g_depth_valid && g_inverse_projection_valid, g_cam_pos, g_inverse_view_projection);
        lampSky.emplace(device, isBloom);
        karisBloom.emplace(device, isBloom);
        WosDeferred::ReleaseMrtForNative(device);
        if(!WosProbe::suppress&&!WosDeferred::busy&&sk==kShaderCloud)WosSkyIBL::Capture(device,WosIndirectCamera::CurrentScene(),WosDayCycle::SmoothActive(),WosDayCycle::NoonSkyWeight());
    }
    BloomPasses(const BloomPasses&) = delete;
    BloomPasses& operator=(const BloomPasses&) = delete;
};

static inline bool CanFastBypassDraw()
{
    if (!WosDeferred::fastDispatch) return false;
    if (WosHookProfile::enabled || WosShadowWork::enabled) return false;
    if (WosProbe::suppress || WosDeferred::busy || WosDeferred::mrtHeld || WosDeferred::pending) return false;
    if (g_recording || g_dump_file || WosProbe::trace || WosNativeRSM::bridge.Active()) return false;
    if (WosPCSS::enabled || WosNormals::active || WosCascadeProbe::continuous || WosCascadeProbe::active) return false;
    if (WosDayCycle::enabled && WosDayCycle::moveSun && !WosDayCycle::shadowPatched) return false;
    if (!g_cam_captured_this_frame || !g_depth_captured_this_frame || !WosIndirectCamera::frameReady) return false;
    if (!WosDeferredShadow::VerdictReady() || !WosDeferredShadow::IsZOff()) return false;
    if (ClassifyShader(g_current_shader) != kShaderOther) return false;
    if (WosWaterSSR::enabled && !WosWaterSSR::faulted && WosWaterSSR::WaterKind(g_current_shader) >= 0) return false;
    if (WosSoftParticles::enabled && !WosSoftParticles::faulted && !WosSoftParticles::pixelShaders.empty() &&
        WosSoftParticles::KindOf(WosSoftParticles::pixelShaders, g_current_shader) != 0) return false;
    return true;
}

static HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, UINT start, UINT count)
{
    if (CanFastBypassDraw()) {
        ++WosDeferred::fastDispatchHits;
        return g_original_draw_primitive(device, type, start, count);
    }
    ++WosDeferred::fastDispatchMisses;
    WosHookProfile::Draw prof;
    HRESULT result;
    {
    WosShadowWork::HookTimer hookTimer;
    NativeSmaaScope smaaScope(device);prof.Mark(WosHookProfile::Smaa);
    WosNativeMaterialContext::Observe(device,WosNativeMaterialContext::Kind::DP,reinterpret_cast<uintptr_t>(_ReturnAddress()),reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()),WosNativeMaterialContext::DrawArgs::Primitive(type,start,count));prof.Mark(WosHookProfile::MaterialContext);
    WosNativeRSM::DrawScope nativeRsmScope(device,WosNativeMaterialContext::Kind::DP,reinterpret_cast<uintptr_t>(_ReturnAddress()),reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()),WosNativeMaterialContext::DrawArgs::Primitive(type,start,count));prof.Mark(WosHookProfile::NativeRsm);
    if(WosIndirect::enabled||WosDeferred::enabled)WosIndirectCamera::Observe(device,count);
    if(!WosProbe::suppress&&!WosDeferred::busy){if(!WosCascadeProbe::SaCasters::CityHidden())WosChimneySmoke::Observe(device);WosDayCycle::ObserveDraw();}prof.Mark(WosHookProfile::CameraObserve);
    ApplyShaderConstants(device, count);prof.Mark(WosHookProfile::ShaderConstants);
    ProbeDraw(device, count);
    WosPCSS::DrawScope pcssScope(device);
    WosNormals::DrawScope normalScope(device);
    WosCascadeMaterial::DrawScope cascadeScope(device);prof.Mark(WosHookProfile::PreScopes);
    WosDeferred::DrawScope deferredScope(device,!nativeRsmScope.OwnsObservation());prof.Mark(WosHookProfile::Deferred);
    // Held G-buffer targets would make the GI material scope bypass the frame.
    if(WosIndirect::enabled&&!deferredScope.Handled())WosDeferred::ReleaseMrtForNative(device);
    WosIndirectMaterials::DrawScope materialScope(device,WosIndirect::enabled && !deferredScope.Handled() && !WosCascadeProbe::continuous && !WosCascadeProbe::active,true); hookTimer.kind=(materialScope.changed||materialScope.deferred)?WosShadowWork::HookGiTargets:(deferredScope.Handled()?WosShadowWork::HookDeferred:WosShadowWork::HookOther);prof.Mark(WosHookProfile::IndirectMaterials);
    BloomPasses bloomPasses(device);prof.Mark(WosHookProfile::BloomPasses);
    WosIndirect::DrawScope indirectScope(device);
    WosProbe::Draw(device, "DP", type, count, reinterpret_cast<uintptr_t>(_ReturnAddress()));prof.Mark(WosHookProfile::IndirectProbe);
    WosCascadeProbe::Replay(device,[&](){return g_original_draw_primitive(device, type, start, count);});prof.Mark(WosHookProfile::CascadeReplay);
    WosLocalShadow::Replay(device,WosLocalShadow::DrawArgs{0u,uint32_t(type),0u,0u,0u,uint32_t(start),uint32_t(count)},[&](){return g_original_draw_primitive(device, type, start, count);});prof.Mark(WosHookProfile::LocalReplay);
    WosRSMGeometry::DrawScope rsmScope(device,!nativeRsmScope.OwnsObservation());
    WosSoftParticles::Scope softScope(device);
    WosTaa::JitterScope taaJitter(device,!WosProbe::suppress&&!WosDeferred::busy&&WosIndirectCamera::frameReady);prof.Mark(WosHookProfile::PostScopes);
    result=nativeRsmScope.Execute([&](){return rsmScope.Execute([&](){return materialScope.Execute([&](){return deferredScope.Execute([&](){return taaJitter.Draw([&](){return WosWaterSSR::Draw(device,[&](){return softScope.Draw([&](){return WosHookProfile::TimeNative([&](){return g_original_draw_primitive(device, type, start, count);});});});});});});});});
    prof.Mark(WosHookProfile::Execute);
    smaaScope.success=SUCCEEDED(result);
    }
    prof.Mark(WosHookProfile::Destructors);
    return result;
}

static HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, INT base, UINT min_index, UINT vertices, UINT start, UINT primitives)
{
    if (CanFastBypassDraw()) {
        ++WosDeferred::fastDispatchHits;
        return g_original_draw_indexed_primitive(device, type, base, min_index, vertices, start, primitives);
    }
    ++WosDeferred::fastDispatchMisses;
    WosHookProfile::Draw prof;
    HRESULT result;
    {
    WosShadowWork::HookTimer hookTimer;
    NativeSmaaScope smaaScope(device);prof.Mark(WosHookProfile::Smaa);
    WosNativeMaterialContext::Observe(device,WosNativeMaterialContext::Kind::DIP,reinterpret_cast<uintptr_t>(_ReturnAddress()),reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()),WosNativeMaterialContext::DrawArgs::Indexed(type,base,min_index,vertices,start,primitives));prof.Mark(WosHookProfile::MaterialContext);
    WosNativeRSM::DrawScope nativeRsmScope(device,WosNativeMaterialContext::Kind::DIP,reinterpret_cast<uintptr_t>(_ReturnAddress()),reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()),WosNativeMaterialContext::DrawArgs::Indexed(type,base,min_index,vertices,start,primitives));prof.Mark(WosHookProfile::NativeRsm);
    if(WosIndirect::enabled||WosDeferred::enabled)WosIndirectCamera::Observe(device,primitives);
    if(!WosProbe::suppress&&!WosDeferred::busy){if(!WosCascadeProbe::SaCasters::CityHidden())WosChimneySmoke::Observe(device);WosDayCycle::ObserveDraw();}prof.Mark(WosHookProfile::CameraObserve);
    ApplyShaderConstants(device, primitives);prof.Mark(WosHookProfile::ShaderConstants);
    ProbeDraw(device, primitives);
    WosPCSS::DrawScope pcssScope(device);
    WosNormals::DrawScope normalScope(device);
    WosCascadeMaterial::DrawScope cascadeScope(device);prof.Mark(WosHookProfile::PreScopes);
    WosDeferred::DrawScope deferredScope(device,!nativeRsmScope.OwnsObservation());prof.Mark(WosHookProfile::Deferred);
    // Held G-buffer targets would make the GI material scope bypass the frame.
    if(WosIndirect::enabled&&!deferredScope.Handled())WosDeferred::ReleaseMrtForNative(device);
    WosIndirectMaterials::DrawScope materialScope(device,WosIndirect::enabled && !deferredScope.Handled() && !WosCascadeProbe::continuous && !WosCascadeProbe::active,true); hookTimer.kind=(materialScope.changed||materialScope.deferred)?WosShadowWork::HookGiTargets:(deferredScope.Handled()?WosShadowWork::HookDeferred:WosShadowWork::HookOther);prof.Mark(WosHookProfile::IndirectMaterials);
    BloomPasses bloomPasses(device);prof.Mark(WosHookProfile::BloomPasses);
    WosIndirect::DrawScope indirectScope(device);
    WosProbe::Draw(device, "DIP", type, primitives, reinterpret_cast<uintptr_t>(_ReturnAddress()));prof.Mark(WosHookProfile::IndirectProbe);
    WosCascadeProbe::Replay(device,[&](){return g_original_draw_indexed_primitive(device, type, base, min_index, vertices, start, primitives);});prof.Mark(WosHookProfile::CascadeReplay);
    WosLocalShadow::Replay(device,WosLocalShadow::DrawArgs{1u,uint32_t(type),uint32_t(base),uint32_t(min_index),uint32_t(vertices),uint32_t(start),uint32_t(primitives)},[&](){return g_original_draw_indexed_primitive(device, type, base, min_index, vertices, start, primitives);});prof.Mark(WosHookProfile::LocalReplay);
    WosRSMGeometry::DrawScope rsmScope(device,!nativeRsmScope.OwnsObservation());
    WosSoftParticles::Scope softScope(device);
    WosTaa::JitterScope taaJitter(device,!WosProbe::suppress&&!WosDeferred::busy&&WosIndirectCamera::frameReady);prof.Mark(WosHookProfile::PostScopes);
    result=nativeRsmScope.Execute([&](){return rsmScope.Execute([&](){return materialScope.Execute([&](){return deferredScope.Execute([&](){return taaJitter.Draw([&](){return WosWaterSSR::Draw(device,[&](){return softScope.Draw([&](){return WosHookProfile::TimeNative([&](){return g_original_draw_indexed_primitive(device, type, base, min_index, vertices, start, primitives);});});});});});});});});
    prof.Mark(WosHookProfile::Execute);
    smaaScope.success=SUCCEEDED(result);
    }
    prof.Mark(WosHookProfile::Destructors);
    return result;
}

// Post-processing quads come through the user-pointer draw calls, so the hooks
// below are what actually see the fullscreen passes.
static HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type,
                                                     UINT primitives, const void *vertices, UINT stride)
{
    NativeSmaaScope smaaScope(device);
    WosNativeRSM::DrawScope nativeRsmScope(device);
    if(WosIndirect::enabled||WosDeferred::enabled)WosIndirectCamera::Observe(device,primitives);
    ApplyShaderConstants(device, primitives);
    WosPCSS::DrawScope pcssScope(device);
    WosNormals::DrawScope normalScope(device);
    WosCascadeMaterial::DrawScope cascadeScope(device);
    WosDeferred::DrawScope deferredScope(device,!nativeRsmScope.OwnsObservation());
    // Held G-buffer targets would make the GI material scope bypass the frame.
    if(WosIndirect::enabled&&!deferredScope.Handled())WosDeferred::ReleaseMrtForNative(device);
    WosIndirectMaterials::DrawScope materialScope(device,WosIndirect::enabled && !deferredScope.Handled() && !WosCascadeProbe::continuous && !WosCascadeProbe::active,false);
    BloomPasses bloomPasses(device);
    WosIndirect::DrawScope indirectScope(device);
    WosProbe::Draw(device, "DPUP", type, primitives, reinterpret_cast<uintptr_t>(_ReturnAddress()));
    WosRSMGeometry::DrawScope rsmScope(device,!nativeRsmScope.OwnsObservation());
    WosSoftParticles::Scope softScope(device);
    WosTaa::JitterScope taaJitter(device,!WosProbe::suppress&&!WosDeferred::busy&&WosIndirectCamera::frameReady);
    const HRESULT result=nativeRsmScope.Execute([&](){return rsmScope.Execute([&](){return materialScope.Execute([&](){return deferredScope.Execute([&](){return taaJitter.Draw([&](){return softScope.Draw([&](){return g_original_draw_primitive_up(device, type, primitives, vertices, stride);});});});});});});
    smaaScope.success=SUCCEEDED(result);
    return result;
}

static HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type,
                                                            UINT min_index, UINT vertices, UINT primitives,
                                                            const void *indices, D3DFORMAT index_format,
                                                            const void *vertex_data, UINT stride)
{
    NativeSmaaScope smaaScope(device);
    WosNativeRSM::DrawScope nativeRsmScope(device);
    if(WosIndirect::enabled||WosDeferred::enabled)WosIndirectCamera::Observe(device,primitives);
    ApplyShaderConstants(device, primitives);
    WosPCSS::DrawScope pcssScope(device);
    WosNormals::DrawScope normalScope(device);
    WosCascadeMaterial::DrawScope cascadeScope(device);
    WosDeferred::DrawScope deferredScope(device,!nativeRsmScope.OwnsObservation());
    // Held G-buffer targets would make the GI material scope bypass the frame.
    if(WosIndirect::enabled&&!deferredScope.Handled())WosDeferred::ReleaseMrtForNative(device);
    WosIndirectMaterials::DrawScope materialScope(device,WosIndirect::enabled && !deferredScope.Handled() && !WosCascadeProbe::continuous && !WosCascadeProbe::active,false);
    BloomPasses bloomPasses(device);
    WosIndirect::DrawScope indirectScope(device);
    WosProbe::Draw(device, "DIPUP", type, primitives, reinterpret_cast<uintptr_t>(_ReturnAddress()));
    WosRSMGeometry::DrawScope rsmScope(device,!nativeRsmScope.OwnsObservation());
    WosSoftParticles::Scope softScope(device);
    WosTaa::JitterScope taaJitter(device,!WosProbe::suppress&&!WosDeferred::busy&&WosIndirectCamera::frameReady);
    const HRESULT result=nativeRsmScope.Execute([&](){return rsmScope.Execute([&](){return materialScope.Execute([&](){return deferredScope.Execute([&](){return taaJitter.Draw([&](){return softScope.Draw([&](){return g_original_draw_indexed_primitive_up(device, type, min_index, vertices, primitives,
                                                indices, index_format, vertex_data, stride);});});});});});});
    smaaScope.success=SUCCEEDED(result);
    return result;
}

static HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9 *device, DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    const uintptr_t caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    if(WosDeferred::busy) return WosNativeClear::originalClear(device,count,rects,flags,color,z,stencil);
    WosDeferred::ReleaseMrtForNative(device);
    WosDeferred::Flush(device);
    if(!WosProbe::suppress&&(flags&D3DCLEAR_ZBUFFER))WosPrimaryGIProvider::ClearDepth(device);
    WosRsmRuntime::ProductionBridge::NativeClearScope scope(WosNativeRSM::bridge,device,count,rects,flags,z,caller);
    const HRESULT hr=WosNativeClear::Invoke(device,count,rects,flags,color,z,stencil,caller);
    scope.Complete(hr);return hr;
}


using DeferredSetRTFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,DWORD,IDirect3DSurface9*);
using DeferredSetDSFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,IDirect3DSurface9*);
using DeferredStretchFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,IDirect3DSurface9*,const RECT*,IDirect3DSurface9*,const RECT*,D3DTEXTUREFILTERTYPE);
using DeferredFillFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,IDirect3DSurface9*,const RECT*,D3DCOLOR);
static DeferredSetRTFn deferredOriginalRT=nullptr;
static DeferredSetDSFn deferredOriginalDS=nullptr;
static DeferredStretchFn deferredOriginalStretch=nullptr;
static DeferredFillFn deferredOriginalFill=nullptr;
static bool DeferredBarrier(){return WosDeferred::pending&&!WosDeferred::busy&&!WosProbe::suppress;}
static HRESULT STDMETHODCALLTYPE DeferredSetRT(IDirect3DDevice9*d,DWORD slot,IDirect3DSurface9*s){
    WosDeferred::ReleaseMrtForNative(d);
    if(DeferredBarrier()&&(slot==0&&s!=WosDeferred::sceneColor))WosDeferred::Flush(d);
    HRESULT hr=deferredOriginalRT(d,slot,s);if(SUCCEEDED(hr))WosDeferredShadow::OnSetRenderTarget(slot,s);return hr;
}
static HRESULT STDMETHODCALLTYPE DeferredSetDS(IDirect3DDevice9*d,IDirect3DSurface9*s){
    WosDeferred::ReleaseMrtForNative(d);
    if(DeferredBarrier()&&s!=WosDeferred::sceneDepth)WosDeferred::Flush(d);
    HRESULT hr=deferredOriginalDS(d,s);if(SUCCEEDED(hr))WosDeferredShadow::OnSetDepthStencil(s);return hr;
}
// Eligibility shadow feeds: every setter the shadow relies on reports here.
using DeferredSetRSFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,D3DRENDERSTATETYPE,DWORD);
using DeferredSetVPFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,const D3DVIEWPORT9*);
static DeferredSetRSFn deferredOriginalRS=nullptr;
static DeferredSetVPFn deferredOriginalVP=nullptr;
static HRESULT STDMETHODCALLTYPE DeferredSetRS(IDirect3DDevice9*d,D3DRENDERSTATETYPE type,DWORD value){
    if(type==D3DRS_COLORWRITEENABLE1||type==D3DRS_COLORWRITEENABLE2||type==D3DRS_COLORWRITEENABLE3)WosDeferred::ReleaseMrtForNative(d);
    if(WosDeferredShadow::SameRenderState(d,type,value))return D3D_OK;
    WosHookProfile::Setter prof;HRESULT hr=deferredOriginalRS(d,type,value);prof.Native();if(SUCCEEDED(hr))WosDeferredShadow::OnSetRenderState(type,value);return hr;
}
static HRESULT STDMETHODCALLTYPE DeferredSetVP(IDirect3DDevice9*d,const D3DVIEWPORT9*value){
    WosHookProfile::Setter prof;HRESULT hr=deferredOriginalVP(d,value);prof.Native();if(SUCCEEDED(hr))WosDeferredShadow::OnSetViewport(value);return hr;
}
static HRESULT STDMETHODCALLTYPE DeferredStretch(IDirect3DDevice9*d,IDirect3DSurface9*a,const RECT*ar,IDirect3DSurface9*b,const RECT*br,D3DTEXTUREFILTERTYPE f){
    WosDeferred::ReleaseMrtForNative(d);
    if(DeferredBarrier()&&(a==WosDeferred::sceneColor||b==WosDeferred::sceneColor||a==WosDeferred::sceneDepth||b==WosDeferred::sceneDepth))WosDeferred::Flush(d);
    return deferredOriginalStretch(d,a,ar,b,br,f);
}
static HRESULT STDMETHODCALLTYPE DeferredFill(IDirect3DDevice9*d,IDirect3DSurface9*s,const RECT*r,D3DCOLOR c){
    WosDeferred::ReleaseMrtForNative(d);
    if(DeferredBarrier()&&s==WosDeferred::sceneColor)WosDeferred::Flush(d);
    return deferredOriginalFill(d,s,r,c);
}
// Diagnostic counters only. State blocks bypass every per-call hook, so their
// frequency decides whether device state may be cached between draws.
using DeferredCreateSBFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,D3DSTATEBLOCKTYPE,IDirect3DStateBlock9**);
using DeferredBeginSBFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using DeferredEndSBFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,IDirect3DStateBlock9**);
using DeferredSBApplyFn=HRESULT(STDMETHODCALLTYPE*)(IDirect3DStateBlock9*);
static DeferredCreateSBFn deferredOriginalCreateSB=nullptr;
static DeferredBeginSBFn deferredOriginalBeginSB=nullptr;
static DeferredEndSBFn deferredOriginalEndSB=nullptr;
static DeferredSBApplyFn deferredOriginalSBApply=nullptr;
static void PatchVtable(void **vtable, size_t index, void *hook, void **original);
static HRESULT STDMETHODCALLTYPE DeferredSBApply(IDirect3DStateBlock9*b){WosDeferred::ReleaseMrtForNative(WosDeferred::owner);WosDeferred::NoteStateBlockApply();HRESULT hr=deferredOriginalSBApply(b);WosDeferredShadow::OnApply();WosConstCache::OnApply();return hr;}
// All runtime state blocks share one vtable; the first block seen patches Apply.
static void DeferredWatchStateBlock(IDirect3DStateBlock9*block){
    if(!block||deferredOriginalSBApply)return;
    PatchVtable(*reinterpret_cast<void***>(block),5,reinterpret_cast<void*>(DeferredSBApply),reinterpret_cast<void**>(&deferredOriginalSBApply));
}
static HRESULT STDMETHODCALLTYPE DeferredCreateSB(IDirect3DDevice9*d,D3DSTATEBLOCKTYPE type,IDirect3DStateBlock9**out){
    WosDeferred::ReleaseMrtForNative(d);
    HRESULT hr=deferredOriginalCreateSB(d,type,out);
    if(SUCCEEDED(hr)){++WosDeferred::stateBlockCreates;DeferredWatchStateBlock(out?*out:nullptr);}
    return hr;
}
static HRESULT STDMETHODCALLTYPE DeferredBeginSB(IDirect3DDevice9*d){
    WosDeferred::ReleaseMrtForNative(d);
    HRESULT hr=deferredOriginalBeginSB(d);if(SUCCEEDED(hr)){++WosDeferred::stateBlockBegins;WosDeferredShadow::OnBeginStateBlock();WosConstCache::OnBeginStateBlock();}return hr;
}
static HRESULT STDMETHODCALLTYPE DeferredEndSB(IDirect3DDevice9*d,IDirect3DStateBlock9**out){
    HRESULT hr=deferredOriginalEndSB(d,out);
    if(SUCCEEDED(hr)){++WosDeferred::stateBlockEnds;DeferredWatchStateBlock(out?*out:nullptr);}
    WosDeferredShadow::OnEndStateBlock();WosConstCache::OnEndStateBlock();
    RehookDevice(d);
    return hr;
}

static void PatchVtable(void **vtable, size_t index, void *hook, void **original)
{
    if (vtable[index] == hook) return;
    DWORD old_protect = 0;
    VirtualProtect(&vtable[index], sizeof(void *), PAGE_EXECUTE_READWRITE, &old_protect);
    *original = InterlockedExchangePointer(&vtable[index], hook);
    VirtualProtect(&vtable[index], sizeof(void *), old_protect, &old_protect);
}

// d3d9 keeps a per-device copy of the vtable on the heap and writes its own
// state setters back into it: Reset rewrites slots 49..113 (ours: 57, 65, 92,
// 94, 98, 107, 109, 113), BeginStateBlock swaps in recording versions (37 too)
// and EndStateBlock writes plain ones again; the functions differ from call to
// call (tests/reset_vtable_probe.cpp, 2026-10-11). Patch ours again wherever
// d3d9 put one of its own functions back, taking that function as the new
// original, never while a state block records. A slot owned by another
// module is left alone: it may chain to us.
static bool InD3d9(const void*p){
    static uintptr_t base=0,end=0;
    if(!base){
        const HMODULE m=GetModuleHandleW(L"d3d9.dll");if(!m)return false;
        const auto*dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(m);
        const auto*nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const char*>(m)+dos->e_lfanew);
        base=reinterpret_cast<uintptr_t>(m);end=base+nt->OptionalHeader.SizeOfImage;
    }
    const uintptr_t v=reinterpret_cast<uintptr_t>(p);return v>=base&&v<end;
}
static unsigned RehookDevice(IDirect3DDevice9*device){
    if(!device||!deferredOriginalRS||WosDeferredShadow::recording)return 0;
    struct Slot{size_t index;void*hook;void**original;};
    const Slot slots[]={
        {37,reinterpret_cast<void*>(DeferredSetRT),reinterpret_cast<void**>(&deferredOriginalRT)},
        {39,reinterpret_cast<void*>(DeferredSetDS),reinterpret_cast<void**>(&deferredOriginalDS)},
        {47,reinterpret_cast<void*>(DeferredSetVP),reinterpret_cast<void**>(&deferredOriginalVP)},
        {57,reinterpret_cast<void*>(DeferredSetRS),reinterpret_cast<void**>(&deferredOriginalRS)},
        {65,reinterpret_cast<void*>(HookSetTexture),reinterpret_cast<void**>(&g_original_set_texture)},
        {92,reinterpret_cast<void*>(HookSetVertexShader),reinterpret_cast<void**>(&g_original_set_vertex_shader)},
        {94,reinterpret_cast<void*>(WosConstCache::SetVsF),reinterpret_cast<void**>(&WosConstCache::originalVsF)},
        {98,reinterpret_cast<void*>(WosConstCache::SetVsB),reinterpret_cast<void**>(&WosConstCache::originalVsB)},
        {107,reinterpret_cast<void*>(HookSetPixelShader),reinterpret_cast<void**>(&g_original_set_pixel_shader)},
        {109,reinterpret_cast<void*>(WosConstCache::SetPsF),reinterpret_cast<void**>(&WosConstCache::originalPsF)},
        {113,reinterpret_cast<void*>(WosConstCache::SetPsB),reinterpret_cast<void**>(&WosConstCache::originalPsB)}};
    void**vtable=*reinterpret_cast<void***>(device);
    bool stale=false;
    for(const auto&s:slots)if(*s.original&&vtable[s.index]!=s.hook){stale=true;break;}
    if(!stale){WosDeferredShadow::foreignSlots[0]=0;return 0;}
    unsigned patched=0;char what[64]="",foreign[64]="";
    auto note=[](char*text,size_t size,size_t index){
        const size_t used=std::strlen(text);
        if(used+5<size)std::snprintf(text+used,size-used,"%s%u",used?" ":"",(unsigned)index);};
    for(const auto&s:slots){
        if(!*s.original||vtable[s.index]==s.hook)continue;
        if(!InD3d9(vtable[s.index])){note(foreign,sizeof(foreign),s.index);continue;}
        PatchVtable(vtable,s.index,s.hook,s.original);++patched;note(what,sizeof(what),s.index);
    }
    std::memcpy(WosDeferredShadow::foreignSlots,foreign,sizeof(foreign));
    if(patched){
        WosTaa::host.setVS=g_original_set_vertex_shader;WosTaa::host.setPS=g_original_set_pixel_shader;
        WosDlss::host.setVS=g_original_set_vertex_shader;WosDlss::host.setPS=g_original_set_pixel_shader;
        WosWaterSSR::host.setPS=g_original_set_pixel_shader;
        WosDeferredShadow::rehooks+=patched;std::memcpy(WosDeferredShadow::rehookSlots,what,sizeof(what));
        // Calls made while d3d9 owned the slots were seen by neither the shadow
        // nor the constant filter.
        WosDeferredShadow::Invalidate();WosConstCache::Invalidate();
    }
    return patched;
}


static WosProbe::PresentFn deferredNativePresent=nullptr;
static HRESULT STDMETHODCALLTYPE DeferredControlPresentBridge(IDirect3DDevice9*d,const RECT*src,const RECT*dst,HWND wnd,const RGNDATA*dirty){
    WosDeferredControl::BeforePresent(d);
    return deferredNativePresent(d,src,dst,wnd,dirty);
}
static void DeferredAfterPresentBridge(IDirect3DDevice9*d,HRESULT hr){
    WosNativeRSM::AfterPresent(d,hr);
    WosDeferredControl::AfterPresent(d,hr);
}

static void HookDevice(IDirect3DDevice9 *device)
{
    void **vtable = *reinterpret_cast<void ***>(device);
    PatchVtable(vtable, 16, reinterpret_cast<void *>(HookReset), reinterpret_cast<void **>(&g_original_reset));
    WosSmaa::enabled=ReadFloatIn("SMAA","Enabled",1.0f)>0.5f;
    WosDeferred::LoadSettings();
    WosPrimaryGIProvider::Install();
    WosDeferredControl::reloadMaterials=WosDeferred::ReloadMaterials;
    WosDeferredControl::setIndirectEnabled=WosDeferredGIControl::SetEnabled;
    PatchVtable(vtable, 34, reinterpret_cast<void *>(DeferredStretch), reinterpret_cast<void **>(&deferredOriginalStretch));
    PatchVtable(vtable, 35, reinterpret_cast<void *>(DeferredFill), reinterpret_cast<void **>(&deferredOriginalFill));
    PatchVtable(vtable, 37, reinterpret_cast<void *>(DeferredSetRT), reinterpret_cast<void **>(&deferredOriginalRT));
    PatchVtable(vtable, 39, reinterpret_cast<void *>(DeferredSetDS), reinterpret_cast<void **>(&deferredOriginalDS));
    PatchVtable(vtable, 59, reinterpret_cast<void *>(DeferredCreateSB), reinterpret_cast<void **>(&deferredOriginalCreateSB));
    PatchVtable(vtable, 60, reinterpret_cast<void *>(DeferredBeginSB), reinterpret_cast<void **>(&deferredOriginalBeginSB));
    PatchVtable(vtable, 61, reinterpret_cast<void *>(DeferredEndSB), reinterpret_cast<void **>(&deferredOriginalEndSB));
    PatchVtable(vtable, 57, reinterpret_cast<void *>(DeferredSetRS), reinterpret_cast<void **>(&deferredOriginalRS));
    PatchVtable(vtable, 47, reinterpret_cast<void *>(DeferredSetVP), reinterpret_cast<void **>(&deferredOriginalVP));
    WosDeferredShadow::SetHooked(true);
    WosProbe::frameEnd = RendererFrameEnd;
    WosProbe::afterPresent = DeferredAfterPresentBridge;
    WosIndirect::nativeRsmRender=WosNativeRSM::Render;
    WosIndirect::nativeRsmReset=WosNativeRSM::Reset;
    WosNativeRSM::Initialize(device);
    PatchVtable(vtable, 17, reinterpret_cast<void *>(WosProbe::Present), reinterpret_cast<void **>(&WosProbe::originalPresent));
    if(WosProbe::originalPresent!=DeferredControlPresentBridge){deferredNativePresent=WosProbe::originalPresent;WosProbe::originalPresent=DeferredControlPresentBridge;}
    PatchVtable(vtable, 41, reinterpret_cast<void *>(HookBeginScene), reinterpret_cast<void **>(&g_original_begin_scene));
    PatchVtable(vtable, 42, reinterpret_cast<void *>(HookEndScene), reinterpret_cast<void **>(&g_original_end_scene));
    PatchVtable(vtable, 43, reinterpret_cast<void *>(HookClear), reinterpret_cast<void **>(&WosNativeClear::originalClear));
    PatchVtable(vtable, 81, reinterpret_cast<void *>(HookDrawPrimitive), reinterpret_cast<void **>(&g_original_draw_primitive));
    PatchVtable(vtable, 82, reinterpret_cast<void *>(HookDrawIndexedPrimitive), reinterpret_cast<void **>(&g_original_draw_indexed_primitive));
    PatchVtable(vtable, 83, reinterpret_cast<void *>(HookDrawPrimitiveUP), reinterpret_cast<void **>(&g_original_draw_primitive_up));
    PatchVtable(vtable, 84, reinterpret_cast<void *>(HookDrawIndexedPrimitiveUP), reinterpret_cast<void **>(&g_original_draw_indexed_primitive_up));
    PatchVtable(vtable, 107, reinterpret_cast<void *>(HookSetPixelShader), reinterpret_cast<void **>(&g_original_set_pixel_shader));
    PatchVtable(vtable, 92, reinterpret_cast<void *>(HookSetVertexShader), reinterpret_cast<void **>(&g_original_set_vertex_shader));
    PatchVtable(vtable, 65, reinterpret_cast<void *>(HookSetTexture), reinterpret_cast<void **>(&g_original_set_texture));
    WosConstCache::LoadSettings((WosProbe::Root()+"\\full_deferred\\settings.ini").c_str());
    PatchVtable(vtable, 94, reinterpret_cast<void *>(WosConstCache::SetVsF), reinterpret_cast<void **>(&WosConstCache::originalVsF));
    PatchVtable(vtable, 98, reinterpret_cast<void *>(WosConstCache::SetVsB), reinterpret_cast<void **>(&WosConstCache::originalVsB));
    PatchVtable(vtable, 109, reinterpret_cast<void *>(WosConstCache::SetPsF), reinterpret_cast<void **>(&WosConstCache::originalPsF));
    WosConstCache::psHooked=WosConstCache::originalPsF!=nullptr;
    PatchVtable(vtable, 113, reinterpret_cast<void *>(WosConstCache::SetPsB), reinterpret_cast<void **>(&WosConstCache::originalPsB));
    PatchVtable(vtable, 106, reinterpret_cast<void *>(HookCreatePixelShader), reinterpret_cast<void **>(&g_original_create_pixel_shader));
    PatchVtable(vtable, 91, reinterpret_cast<void *>(HookCreateVertexShader), reinterpret_cast<void **>(&g_original_create_vertex_shader));
    WosTaa::host.setVS=g_original_set_vertex_shader;WosTaa::host.setPS=g_original_set_pixel_shader;
    WosTaa::host.createVS=g_original_create_vertex_shader;WosTaa::host.drawUP=g_original_draw_primitive_up;
    WosTaa::enabled=ReadFloatIn("TAA","Enabled",1.0f)>0.5f;
    WosTaa::feedbackMax=ReadFloatIn("TAA","HistoryWeight",WosTaa::feedbackMax);
    WosTaa::sharpen=ReadFloatIn("TAA","Sharpen",WosTaa::sharpen);
    WosTaa::jitterScale=ReadFloatIn("TAA","Jitter",WosTaa::jitterScale);
    WosTaa::clipGamma=ReadFloatIn("TAA","ClipGamma",WosTaa::clipGamma);
    if(!WosTaa::LoadShaders(WosProbe::Root()+"\\taa")){WosTaa::faulted=true;WosTaa::status="TAA shaders missing in WoS_Deferred\\taa";}
    WosDlss::host.setVS=g_original_set_vertex_shader;WosDlss::host.setPS=g_original_set_pixel_shader;WosDlss::host.drawUP=g_original_draw_primitive_up;
    WosDlss::enabled=ReadFloatIn("DLSS","Enabled",0.0f)>0.5f;
    WosDlss::preset=int(ReadFloatIn("DLSS","Preset",float(WosDlss::preset)));
    WosDlss::qualityMode=int(ReadFloatIn("DLSS","QualityMode",float(WosDlss::qualityMode)));
    WosDlss::casStrength=ReadFloatIn("DLSS","CasStrength",WosDlss::casStrength);
    WosDlss::bloomStrength=ReadFloatIn("DLSS","BloomStrength",WosDlss::bloomStrength);
    WosDlss::bloomThreshold=ReadFloatIn("DLSS","BloomThreshold",WosDlss::bloomThreshold);
    WosDlss::froxelStrength=ReadFloatIn("DLSS","FroxelStrength",WosDlss::froxelStrength);
    WosDlss::froxelDensity=ReadFloatIn("DLSS","FroxelDensity",WosDlss::froxelDensity);
    if(WosDlss::enabled){WosTaa::enabled=true;WosSmaa::enabled=false;}
    {
        // Root() is <game>\WoS_Deferred; the helper lives in <game>\WoS_DLSS\bin.
        std::string game=WosProbe::Root();game.resize(game.find_last_of("\\/")+1);
        const std::string bin=game+"WoS_DLSS\\bin";
        wchar_t wide[MAX_PATH]={};MultiByteToWideChar(CP_ACP,0,(bin+"\\WoS_DLSS_Host.exe").c_str(),-1,wide,MAX_PATH);
        WosDlss::hostExe=wide;WosDlss::logPath=bin+"\\dlaa_game.log";
        if(!WosDlss::LoadShaders(WosProbe::Root()+"\\dlss")){WosDlss::faulted=true;WosDlss::status="DLAA shaders missing in WoS_Deferred\\dlss; TAA used";}
    }
    WosWaterSSR::host.setPS=g_original_set_pixel_shader;
    WosWaterSSR::directory=WosProbe::Root()+"\\water_ssr";
    WosWaterSSR::enabled=ReadFloatIn("WaterSSR","Enabled",1.0f)>0.5f;
    WosWaterSSR::strength=ReadFloatIn("WaterSSR","Strength",WosWaterSSR::strength);
    WosWaterSSR::rippleStrength=ReadFloatIn("WaterSSR","Ripples",WosWaterSSR::rippleStrength);
    WosWaterSSR::f0=ReadFloatIn("WaterSSR","F0",WosWaterSSR::f0);
    WosWaterSSR::roughness=ReadFloatIn("WaterSSR","Roughness",WosWaterSSR::roughness);
    WosWaterSSR::glint=ReadFloatIn("WaterSSR","Glint",WosWaterSSR::glint);
    WosWaterSSR::maxDistance=ReadFloatIn("WaterSSR","MaxDistance",WosWaterSSR::maxDistance);
    WosChimneySmoke::directory=WosProbe::Root()+"\\chimney_smoke";
    LoadChimneySmoke();
    WosStreetSteam::directory=WosProbe::Root()+"\\street_steam";
    LoadStreetSteam();
    WosStreetSteam::Install();
    // Lamps chain behind street steam in the chimney observer's extra slot.
    WosNightLamps::prevWanted = WosChimneySmoke::extraWanted;
    WosNightLamps::prevObserver = WosChimneySmoke::extraObserver;
    WosChimneySmoke::extraWanted = &WosNightLamps::Wanted;
    WosChimneySmoke::extraObserver = &WosNightLamps::Observe;
    WosNightLamps::directory = WosProbe::Root() + "\\night_lamps";
    LoadNightLamps();
    WosSoftParticles::directory=WosProbe::Root()+"\\soft_particles";
    LoadSoftParticles();
    WosNightReflection::directory=WosProbe::Root()+"\\night_reflection";
    LoadNightReflection();
    WosDayCycle::directory=WosProbe::Root()+"\\day_cycle";
    LoadDayCycle();
    WosCascadeProbe::sunToward=&WosDayCycle::SunToward;
    WosCloudLowRes::directory=WosProbe::Root()+"\\cloud_lowres";
    LoadCloudLowRes();
    WosKarisBloom::enabled=ReadFloatIn("KarisBloom","Enabled",1.0f)>0.5f;
    WosKarisBloom::strength=ReadFloatIn("KarisBloom","Strength",WosKarisBloom::strength);
    WosKarisBloom::threshold=ReadFloatIn("KarisBloom","Threshold",WosKarisBloom::threshold);
    WosKarisBloom::radius=ReadFloatIn("KarisBloom","Radius",WosKarisBloom::radius);
    WosKarisBloom::LoadShaders(WosProbe::Root()+"\\full_deferred");
#ifdef WOS_RELEASE_UI
    g_menu_advanced=ReadFloatIn("Menu","Advanced",0.0f)>0.5f;
#else
    g_menu_advanced=ReadFloatIn("Menu","Advanced",1.0f)>0.5f;
#endif
    WosWater::onReplaced=[](const char*name,IDirect3DPixelShader9*shader){for(int k=0;k<3;++k)if(!std::strcmp(name,WosWaterSSR::kindNames[k]))WosWaterSSR::RegisterWater(shader,k);};
    PatchVtable(vtable, 23, reinterpret_cast<void *>(HookCreateTexture), reinterpret_cast<void **>(&g_original_create_texture));
}

// [Device] On12=1 in clouds_menu.ini builds the D3D9 interface on D3D9On12 (Windows' D3D9-over-D3D12
// mapping layer) instead of the native runtime, for an FPS comparison. The game and every hook still
// talk D3D9. device_api.json records what was actually created. Default 0 keeps the native path.
struct WosD3D9On12Args { BOOL Enable9On12; IUnknown *pD3D12Device; IUnknown *ppD3D12Queues[2]; UINT NumQueues; UINT NodeMask; };
static_assert(sizeof(WosD3D9On12Args) == 24, "D3D9ON12_ARGS layout (x86)");
using Direct3DCreate9On12Fn = IDirect3D9 *(WINAPI *)(UINT, WosD3D9On12Args *, UINT);
static const GUID kIidDirect3DDevice9On12 = {0xe7fda234, 0xb589, 0x4049, {0x94, 0x0d, 0x88, 0x78, 0x97, 0x75, 0x31, 0xc8}};
static bool g_on12_requested = false;
static bool g_on12_created = false;
// 0 not requested, 1 owner module of Direct3DCreate9 not found, 2 no Direct3DCreate9On12 export,
// 3 Direct3DCreate9On12 returned null, 4 created.
static int g_on12_step = 0;
static std::string g_d3d9_owner;

static std::string ModulePath(HMODULE module)
{
    if (!module) return std::string();
    char path[MAX_PATH] = {};
    GetModuleFileNameA(module, path, MAX_PATH);
    std::string result(path);
    for (char &c : result) if (c == '\\') c = '/';
    return result;
}

static std::string LoadedModulePath(const wchar_t *name)
{
    return ModulePath(GetModuleHandleW(name));
}

static void WriteDeviceApiStatus(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, IDirect3DDevice9 *device, HRESULT result)
{
    IUnknown *on12 = nullptr;
    const bool device_on12 = device && SUCCEEDED(device->QueryInterface(kIidDirect3DDevice9On12, reinterpret_cast<void **>(&on12))) && on12;
    if (on12) on12->Release();
    // The deferred path needs an INTZ depth texture; without it the renderer quietly stays native.
    const HRESULT intz = api ? api->CheckDeviceFormat(adapter, type, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE,
                                                      static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'))) : E_POINTER;
    FILE *f = std::fopen((WosProbe::Root() + "\\device_api.json").c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "{\"requested_on12\":%d,\"created_on12\":%d,\"on12_step\":%d,\"device_on12\":%d,\"create_device_hr\":\"0x%08lX\",\"intz_hr\":\"0x%08lX\",\"d3d9_owner\":\"%s\",\"d3d9\":\"%s\",\"d3d9on12\":\"%s\",\"d3d12\":\"%s\",\"d3d11\":\"%s\"}\n",
                 g_on12_requested ? 1 : 0, g_on12_created ? 1 : 0, g_on12_step, device_on12 ? 1 : 0,
                 static_cast<unsigned long>(result), static_cast<unsigned long>(intz), g_d3d9_owner.c_str(),
                 LoadedModulePath(L"d3d9.dll").c_str(), LoadedModulePath(L"d3d9on12.dll").c_str(),
                 LoadedModulePath(L"d3d12.dll").c_str(), LoadedModulePath(L"d3d11.dll").c_str());
    std::fclose(f);
}

static IDirect3D9 *CreateOn12(UINT sdk_version)
{
    // Take Direct3DCreate9On12 from the same d3d9 module the game imports from.
    HMODULE d3d9 = nullptr;
    g_on12_step = 1;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(g_original_d3d_create9), &d3d9))
        return nullptr;
    g_d3d9_owner = ModulePath(d3d9);
    g_on12_step = 2;
    auto create = reinterpret_cast<Direct3DCreate9On12Fn>(GetProcAddress(d3d9, "Direct3DCreate9On12"));
    if (!create) return nullptr;
    static WosD3D9On12Args args = {};
    args.Enable9On12 = TRUE;
    g_on12_step = 3;
    IDirect3D9 *d3d = create(sdk_version, &args, 1);
    if (d3d) g_on12_step = 4;
    return d3d;
}

static HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9 *self, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags,
                                                   D3DPRESENT_PARAMETERS *params, IDirect3DDevice9 **device)
{
    const HRESULT result = g_original_create_device(self, adapter, type, window, flags, params, device);
    WriteDeviceApiStatus(self, adapter, type, SUCCEEDED(result) && device ? *device : nullptr, result);
    if (SUCCEEDED(result) && device && *device) HookDevice(*device);
    return result;
}

static IDirect3D9 *WINAPI HookDirect3DCreate9(UINT sdk_version)
{
    IDirect3D9 *d3d = nullptr;
    g_on12_requested = ReadFloatIn("Device", "On12", 0.0f) > 0.5f;
    if (g_on12_requested) {
        d3d = CreateOn12(sdk_version);
        g_on12_created = d3d != nullptr;
    }
    if (!d3d) d3d = g_original_d3d_create9(sdk_version);
    if (d3d) {
        void **vtable = *reinterpret_cast<void ***>(d3d);
        PatchVtable(vtable, 16, reinterpret_cast<void *>(HookCreateDevice), reinterpret_cast<void **>(&g_original_create_device));
    }
    return d3d;
}

static bool PatchImport(const char *dll_name, const char *function_name, void *hook, void **original)
{
    HMODULE executable = GetModuleHandleW(nullptr);
    if (!executable) return false;
    auto *base = reinterpret_cast<unsigned char *>(executable);
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const auto &directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress) return false;
    auto *imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress);
    for (; imports->Name; ++imports) {
        const char *dll = reinterpret_cast<const char *>(base + imports->Name);
        if (_stricmp(dll, dll_name) != 0) continue;
        HMODULE module = GetModuleHandleA(dll_name);
        void *export_address = module ? reinterpret_cast<void *>(GetProcAddress(module, function_name)) : nullptr;
        auto *names = imports->OriginalFirstThunk
            ? reinterpret_cast<IMAGE_THUNK_DATA *>(base + imports->OriginalFirstThunk)
            : nullptr;
        auto *functions = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imports->FirstThunk);
        for (size_t index = 0; functions[index].u1.Function; ++index) {
            bool matches = export_address && reinterpret_cast<void *>(functions[index].u1.Function) == export_address;
            if (names && names[index].u1.AddressOfData && !IMAGE_SNAP_BY_ORDINAL(names[index].u1.Ordinal)) {
                auto *by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names[index].u1.AddressOfData);
                matches = std::strcmp(reinterpret_cast<const char *>(by_name->Name), function_name) == 0;
            }
            if (!matches) continue;
            DWORD old_protect = 0;
            VirtualProtect(&functions[index].u1.Function, sizeof(void *), PAGE_READWRITE, &old_protect);
            *original = reinterpret_cast<void *>(functions[index].u1.Function);
            functions[index].u1.Function = reinterpret_cast<ULONG_PTR>(hook);
            VirtualProtect(&functions[index].u1.Function, sizeof(void *), old_protect, &old_protect);
            return true;
        }
    }
    return false;
}

static void FeedMouseDelta(LONG dx, LONG dy, LONG wheel)
{
    g_di_mouse_seen = true;
    const ImVec2 display = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2(1920.0f, 1080.0f);
    if (!g_cursor_placed) {
        g_cursor_x = display.x * 0.5f;
        g_cursor_y = display.y * 0.5f;
        g_cursor_placed = true;
    }
    g_cursor_x = (std::min)((std::max)(g_cursor_x + static_cast<float>(dx), 0.0f), display.x - 1.0f);
    g_cursor_y = (std::min)((std::max)(g_cursor_y + static_cast<float>(dy), 0.0f), display.y - 1.0f);
    if (wheel != 0) g_di_wheel += static_cast<float>(wheel) / static_cast<float>(WHEEL_DELTA);
}

using DIGetDeviceStateFn = HRESULT(STDMETHODCALLTYPE *)(IDirectInputDevice8A *, DWORD, LPVOID);
using DIGetDeviceDataFn = HRESULT(STDMETHODCALLTYPE *)(IDirectInputDevice8A *, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
using DICreateDeviceFn = HRESULT(STDMETHODCALLTYPE *)(IDirectInput8A *, REFGUID, LPDIRECTINPUTDEVICE8A *, LPUNKNOWN);
using DirectInput8CreateFn = HRESULT(WINAPI *)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

static DIGetDeviceStateFn g_original_di_get_state = nullptr;
static DIGetDeviceDataFn g_original_di_get_data = nullptr;
static DICreateDeviceFn g_original_di_create_device = nullptr;
static DirectInput8CreateFn g_original_di8_create = nullptr;

static int DeviceKind(void *device)
{
    const auto entry = g_di_devices.find(device);
    return entry == g_di_devices.end() ? 0 : entry->second;
}

static HRESULT STDMETHODCALLTYPE HookDIGetDeviceState(IDirectInputDevice8A *self, DWORD size, LPVOID data)
{
    const HRESULT result = g_original_di_get_state(self, size, data);
    if (!g_menu_visible || FAILED(result) || !data) return result;
    const int kind = DeviceKind(self);
    if (kind == 0) return result;
    if (kind == 1 && size >= sizeof(DIMOUSESTATE)) {
        auto *state = static_cast<DIMOUSESTATE *>(data);
        FeedMouseDelta(state->lX, state->lY, state->lZ);
        for (int button = 0; button < 3; ++button)
            g_di_buttons[button] = (state->rgbButtons[button] & 0x80) != 0;
    }
    // Swallow the input so Spider-Man neither turns nor swings while the menu is up.
    std::memset(data, 0, size);
    return result;
}

static HRESULT STDMETHODCALLTYPE HookDIGetDeviceData(IDirectInputDevice8A *self, DWORD object_size,
                                                     LPDIDEVICEOBJECTDATA objects, LPDWORD count, DWORD flags)
{
    const HRESULT result = g_original_di_get_data(self, object_size, objects, count, flags);
    if (!g_menu_visible || FAILED(result) || !count) return result;
    const int kind = DeviceKind(self);
    if (kind == 0) return result;
    if (kind == 1 && objects) {
        for (DWORD index = 0; index < *count; ++index) {
            const DIDEVICEOBJECTDATA &item = objects[index];
            const LONG value = static_cast<LONG>(item.dwData);
            switch (item.dwOfs) {
            case DIMOFS_X: FeedMouseDelta(value, 0, 0); break;
            case DIMOFS_Y: FeedMouseDelta(0, value, 0); break;
            case DIMOFS_Z: FeedMouseDelta(0, 0, value); break;
            case DIMOFS_BUTTON0: g_di_buttons[0] = (item.dwData & 0x80) != 0; break;
            case DIMOFS_BUTTON1: g_di_buttons[1] = (item.dwData & 0x80) != 0; break;
            case DIMOFS_BUTTON2: g_di_buttons[2] = (item.dwData & 0x80) != 0; break;
            default: break;
            }
        }
    }
    if ((flags & DIGDD_PEEK) == 0) *count = 0;
    return result;
}

static void HookInputDevice(void *device, int kind)
{
    if (!device) return;
    g_di_devices[device] = kind;
    void **vtable = *reinterpret_cast<void ***>(device);
    PatchVtable(vtable, 9, reinterpret_cast<void *>(HookDIGetDeviceState), reinterpret_cast<void **>(&g_original_di_get_state));
    PatchVtable(vtable, 10, reinterpret_cast<void *>(HookDIGetDeviceData), reinterpret_cast<void **>(&g_original_di_get_data));
}

static HRESULT STDMETHODCALLTYPE HookDICreateDevice(IDirectInput8A *self, REFGUID guid,
                                                    LPDIRECTINPUTDEVICE8A *device, LPUNKNOWN outer)
{
    const HRESULT result = g_original_di_create_device(self, guid, device, outer);
    if (SUCCEEDED(result) && device && *device) {
        if (IsEqualGUID(guid, GUID_SysMouse)) HookInputDevice(*device, 1);
        else if (IsEqualGUID(guid, GUID_SysKeyboard)) HookInputDevice(*device, 2);
    }
    return result;
}

static HRESULT WINAPI HookDirectInput8Create(HINSTANCE instance, DWORD version, REFIID iid, LPVOID *out, LPUNKNOWN outer)
{
    const HRESULT result = g_original_di8_create(instance, version, iid, out, outer);
    if (SUCCEEDED(result) && out && *out) {
        void **vtable = *reinterpret_cast<void ***>(*out);
        PatchVtable(vtable, 3, reinterpret_cast<void *>(HookDICreateDevice), reinterpret_cast<void **>(&g_original_di_create_device));
    }
    return result;
}

static void PatchGameImports()
{
    PatchImport("d3d9.dll", "Direct3DCreate9", reinterpret_cast<void *>(HookDirect3DCreate9),
                reinterpret_cast<void **>(&g_original_d3d_create9));
    PatchImport("dinput8.dll", "DirectInput8Create", reinterpret_cast<void *>(HookDirectInput8Create),
                reinterpret_cast<void **>(&g_original_di8_create));
}

