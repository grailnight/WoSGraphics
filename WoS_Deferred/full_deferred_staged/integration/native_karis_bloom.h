#pragma once
// Native D3D9 5-Mip HDR Karis Bloom (Jorge Jimenez 2014).
//
// Runs once per frame right before the native bloom composite (bloom.pcps) in Play - WoS.exe,
// reading the finished A16B16G16R16F SceneHDR from s0 (after SSR, water, smoke, steam, and
// volumetric shafts), building a clean 5-level half-res pyramid, and temporarily replacing s1
// (the legacy 2008 bloom texture) for the duration of the composite draw.
//
// Include after native_indirect.h (uses WosIndirect::State, WosIndirect::Quad, and the
// original D3D9 shader/texture pointers so g_current_shader and hook state stay untouched).

#include <d3d9.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace WosKarisBloom {

static constexpr unsigned kMips = 5;

static bool enabled = true;
static float strength = 0.65f;
static float threshold = 0.85f;
static float radius = 1.15f;
static bool faulted = false;
static bool busy = false;
static unsigned long frames = 0;
static unsigned long failures = 0;
static const char* status = "Karis Bloom waiting for HDR scene";
static std::string directory;

static IDirect3DDevice9* owner = nullptr;
static UINT sceneW = 0, sceneH = 0;
static UINT mipW[kMips] = {}, mipH[kMips] = {};
static IDirect3DTexture9* mipTex[kMips] = {};
static IDirect3DSurface9* mipSurf[kMips] = {};
static IDirect3DPixelShader9* downPS = nullptr;
static IDirect3DPixelShader9* upPS = nullptr;
static std::vector<unsigned char> downCode, upCode;

template<class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

static void ReleaseTargets()
{
    for (unsigned i = 0; i < kMips; ++i) {
        SafeRelease(mipSurf[i]);
        SafeRelease(mipTex[i]);
        mipW[i] = mipH[i] = 0;
    }
    SafeRelease(downPS);
    SafeRelease(upPS);
    owner = nullptr;
    sceneW = sceneH = 0;
}

static void Reset()
{
    ReleaseTargets();
    faulted = false;
    busy = false;
}

static bool ReadFileBytes(const std::string& path, std::vector<unsigned char>& out)
{
    out.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::rewind(f);
    if (n > 0 && n < (1 << 20) && (n % 4) == 0) {
        out.resize(size_t(n));
        if (std::fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
    }
    std::fclose(f);
    return !out.empty();
}

static bool LoadShaders(const std::string& dir)
{
    directory = dir;
    bool ok = ReadFileBytes(dir + "\\bloom_down.cso", downCode)
           && ReadFileBytes(dir + "\\bloom_up.cso", upCode);
    ReleaseTargets();
    if (!ok) {
        status = "Karis Bloom shaders missing in WoS_Deferred\\full_deferred";
        faulted = true;
    } else {
        faulted = false;
        status = "Karis Bloom ready";
    }
    return ok;
}

static bool Ensure(IDirect3DDevice9* d, UINT w, UINT h)
{
    if (owner == d && sceneW == w && sceneH == h && downPS && upPS && mipTex[0])
        return true;
    ReleaseTargets();
    if (downCode.empty() || upCode.empty()) {
        if (!directory.empty()) LoadShaders(directory);
        if (downCode.empty() || upCode.empty()) return false;
    }
    auto createPS = [&](const std::vector<unsigned char>& code, IDirect3DPixelShader9** out) {
        return g_original_create_pixel_shader
            ? g_original_create_pixel_shader(d, reinterpret_cast<const DWORD*>(code.data()), out)
            : d->CreatePixelShader(reinterpret_cast<const DWORD*>(code.data()), out);
    };
    if (FAILED(createPS(downCode, &downPS)) || FAILED(createPS(upCode, &upPS))) {
        ReleaseTargets();
        faulted = true;
        status = "Karis Bloom shader creation failed";
        return false;
    }
    UINT mw = w, mh = h;
    for (unsigned i = 0; i < kMips; ++i) {
        mw = (std::max)(UINT(1), mw >> 1);
        mh = (std::max)(UINT(1), mh >> 1);
        mipW[i] = mw;
        mipH[i] = mh;
        if (FAILED(d->CreateTexture(mw, mh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F,
                                    D3DPOOL_DEFAULT, &mipTex[i], nullptr)) ||
            FAILED(mipTex[i]->GetSurfaceLevel(0, &mipSurf[i]))) {
            ReleaseTargets();
            faulted = true;
            status = "Karis Bloom target allocation failed";
            return false;
        }
    }
    owner = d;
    sceneW = w;
    sceneH = h;
    return true;
}

// Scoped replacement for s1 (gSampler1) around the native bloom.pcps draw.
struct Scope {
    IDirect3DDevice9* dev = nullptr;
    IDirect3DBaseTexture9* prevS1 = nullptr;
    DWORD prevMin = 0, prevMag = 0, prevMip = 0, prevU = 0, prevV = 0;
    bool active = false;

    Scope(IDirect3DDevice9* d, bool isBloom)
    {
        if (!isBloom || !enabled || faulted || busy || !d || strength <= 0.001f || WosProbe::suppress)
            return;

        IDirect3DBaseTexture9* bound0 = nullptr;
        IDirect3DTexture9* hdr = nullptr;
        D3DSURFACE_DESC desc = {};
        if (FAILED(d->GetTexture(0, &bound0)) || !bound0) return;
        if (FAILED(bound0->QueryInterface(IID_IDirect3DTexture9, reinterpret_cast<void**>(&hdr))) || !hdr) {
            bound0->Release();
            return;
        }
        bool ok = SUCCEEDED(hdr->GetLevelDesc(0, &desc))
               && desc.Format == D3DFMT_A16B16G16R16F
               && desc.Width >= 64 && desc.Height >= 64
               && Ensure(d, desc.Width, desc.Height);
        if (!ok) {
            hdr->Release();
            bound0->Release();
            return;
        }

        busy = true;
        WosIndirect::State state(d);
        bool built = state.valid;
        auto check = [&](HRESULT hr) { built = SUCCEEDED(hr) && built; };

        if (built) {
            check(d->SetDepthStencilSurface(nullptr));
            for (unsigned i = 1; i < state.slots; ++i) check(d->SetRenderTarget(i, nullptr));
            check(g_original_set_vertex_shader ? g_original_set_vertex_shader(d, nullptr) : d->SetVertexShader(nullptr));
            check(d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1));
            check(d->SetRenderState(D3DRS_WRAP0, 0));
            for (auto rs : { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE,
                             D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
                             D3DRS_SRGBWRITEENABLE, D3DRS_FOGENABLE, D3DRS_CLIPPLANEENABLE,
                             D3DRS_SEPARATEALPHABLENDENABLE })
                check(d->SetRenderState(rs, 0));
            check(d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
            check(d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID));
            check(d->SetRenderState(D3DRS_COLORWRITEENABLE, 15));
            check(d->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff));
            check(d->SetRenderState(D3DRS_DITHERENABLE, FALSE));
            check(d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR));
            check(d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR));
            check(d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE));
            check(d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP));
            check(d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP));
            check(d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, 0));

            // 5-level Jimenez 13-tap downsample pyramid (Karis anti-firefly on mip 0).
            check(g_original_set_pixel_shader(d, downPS));
            IDirect3DTexture9* srcTex = hdr;
            UINT srcW = desc.Width, srcH = desc.Height;
            for (unsigned m = 0; m < kMips && built; ++m) {
                D3DVIEWPORT9 vp = { 0, 0, mipW[m], mipH[m], 0.0f, 1.0f };
                float texel[4] = { 1.0f / float(srcW), 1.0f / float(srcH), 0.0f, 0.0f };
                float params[4] = { threshold, (std::max)(threshold * 0.55f, 0.10f), m == 0 ? 1.0f : 0.0f, strength };
                check(d->SetRenderTarget(0, mipSurf[m]));
                check(d->SetViewport(&vp));
                check(g_original_set_texture ? g_original_set_texture(d, 0, srcTex) : d->SetTexture(0, srcTex));
                check(d->SetPixelShaderConstantF(0, texel, 1));
                check(d->SetPixelShaderConstantF(1, params, 1));
                if (built) built = WosIndirect::Quad(d, mipW[m], mipH[m]);
                srcTex = mipTex[m];
                srcW = mipW[m];
                srcH = mipH[m];
            }

            // 4-level additive 9-tap tent upsample (mip4 -> mip3 -> mip2 -> mip1 -> mip0)
            // with silky horizontal anamorphic streaks on the coarse levels (m >= 1).
            static const float upWeights[kMips - 1] = { 0.85f, 0.78f, 0.72f, 0.65f };
            static const float anaStrengths[kMips - 1] = { 0.0f, 0.32f, 0.58f, 0.78f };
            static const float anaStretch[kMips - 1]   = { 1.0f, 2.2f,  2.8f,  3.4f  };
            check(g_original_set_pixel_shader(d, upPS));
            check(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE));
            check(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE));
            check(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE));
            check(d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD));
            for (int m = int(kMips) - 2; m >= 0 && built; --m) {
                D3DVIEWPORT9 vp = { 0, 0, mipW[m], mipH[m], 0.0f, 1.0f };
                float texel[4] = { 1.0f / float(mipW[m + 1]), 1.0f / float(mipH[m + 1]),
                                   radius, upWeights[m] };
                float ana[4] = { anaStrengths[m], anaStretch[m], 0.015f, 0.0f };
                check(d->SetRenderTarget(0, mipSurf[m]));
                check(d->SetViewport(&vp));
                check(g_original_set_texture ? g_original_set_texture(d, 0, mipTex[m + 1]) : d->SetTexture(0, mipTex[m + 1]));
                check(d->SetPixelShaderConstantF(0, texel, 1));
                check(d->SetPixelShaderConstantF(1, ana, 1));
                if (built) built = WosIndirect::Quad(d, mipW[m], mipH[m]);
            }
            if (g_original_set_texture) g_original_set_texture(d, 0, nullptr);
            else d->SetTexture(0, nullptr);
        }

        const bool restored = state.valid && state.Restore();
        hdr->Release();
        bound0->Release();
        busy = false;

        if (built && restored) {
            dev = d;
            d->GetTexture(1, &prevS1);
            d->GetSamplerState(1, D3DSAMP_MINFILTER, &prevMin);
            d->GetSamplerState(1, D3DSAMP_MAGFILTER, &prevMag);
            d->GetSamplerState(1, D3DSAMP_MIPFILTER, &prevMip);
            d->GetSamplerState(1, D3DSAMP_ADDRESSU, &prevU);
            d->GetSamplerState(1, D3DSAMP_ADDRESSV, &prevV);

            if (g_original_set_texture) g_original_set_texture(d, 1, mipTex[0]);
            else d->SetTexture(1, mipTex[0]);
            d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            active = true;
            ++frames;
            status = "Native D3D9 5-Mip Karis Bloom active";
        } else {
            ++failures;
        }
    }

    ~Scope()
    {
        if (active && dev) {
            if (g_original_set_texture) g_original_set_texture(dev, 1, prevS1);
            else dev->SetTexture(1, prevS1);
            dev->SetSamplerState(1, D3DSAMP_MINFILTER, prevMin);
            dev->SetSamplerState(1, D3DSAMP_MAGFILTER, prevMag);
            dev->SetSamplerState(1, D3DSAMP_MIPFILTER, prevMip);
            dev->SetSamplerState(1, D3DSAMP_ADDRESSU, prevU);
            dev->SetSamplerState(1, D3DSAMP_ADDRESSV, prevV);
        }
        SafeRelease(prevS1);
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace WosKarisBloom
