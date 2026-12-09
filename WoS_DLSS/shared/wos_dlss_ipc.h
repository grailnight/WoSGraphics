#pragma once
// Shared-memory contract between the renderer inside the game (x86, winmm.dll)
// and WoS_DLSS_Host.exe (x64). DLSS only ships for x64, so the game hands its
// frame to the helper through Vulkan memory exported from DXVK's device, and
// both sides order their GPU work with one exported timeline semaphore:
//
//   game  : copy colour/depth/motion (+ optional aux CascadeAtlas) into the
//           shared images, signal 2N+1, wait 2N+2, copy output back
//   helper: wait 2N+1, Hi-Z + Shadowed Temporal 3D Froxels + DLSS +
//           5-Mip Karis Bloom + Anti-Ringing CAS/Post, signal 2N+2
//
// Both builds compile this file; static_asserts pin the layout across x86/x64.
#include <stddef.h>
#include <stdint.h>

namespace WosDlssIpc {

constexpr uint32_t kMagic = 0x534C4457u; // "WDLS"
constexpr uint32_t kVersion = 5;
constexpr uint32_t kRing = 16;

enum ImageSlot : uint32_t { kColor = 0, kDepth = 1, kMotion = 2, kOutput = 3, kImageCount = 4 };
// Auxiliary shared images for x64 Vulkan 1.3 Compute passes:
// slot 0 = R32F copy of 2x2 CascadeAtlas (1024x1024) for shadowed 3D Froxel shafts.
enum AuxImageSlot : uint32_t { kAuxCascadeAtlas = 0, kAuxGbuffer1 = 1, kAuxGbuffer2 = 2, kAuxGbuffer3 = 3, kAuxImageCount = 4 };

enum QualityMode : uint32_t {
    kQualityDLAA = 0,
    kQualityMaxQuality = 1,
    kQualityBalanced = 2,
    kQualityMaxPerformance = 3,
    kQualityUltraPerformance = 4
};
enum HostState : uint32_t { kHostStarting = 0, kHostReady = 1, kHostFailed = 2, kHostExited = 3 };

#define WOS_DLSS_SHARED_NAME L"Local\\WoS_DLSS_%lu_shared"
#define WOS_DLSS_EVENT_NAME L"Local\\WoS_DLSS_%lu_frame"

#pragma pack(push, 8)
struct ImageDesc {
    uint32_t format;          // VkFormat
    uint32_t usage;           // VkImageUsageFlags
    uint32_t width, height;
    uint32_t flags;           // VkImageCreateFlags
    uint32_t reserved;
    uint64_t allocationSize;  // dedicated allocation size on the exporting side
    uint64_t handle;          // NT handle, valid in the helper process
};

struct Config {
    uint32_t generation;      // written last; helper re-imports when it differs
    uint32_t renderWidth, renderHeight;
    uint32_t outputWidth, outputHeight;
    uint32_t qualityMode;     // QualityMode (0..4)
    int32_t preset;           // NVSDK_NGX_DLSS_Hint_Render_Preset
    uint32_t createFlags;     // NVSDK_NGX_DLSS_Feature_Flags
    uint32_t auxImageCount;   // 0..kAuxImageCount
    uint32_t reserved;
    uint8_t deviceUUID[16];
    uint8_t driverUUID[16];
    uint64_t timelineHandle;  // NT handle of the timeline semaphore
    ImageDesc images[kImageCount];
    ImageDesc auxImages[kAuxImageCount];
};

struct Frame {
    uint32_t serial;          // N, 1-based; lives in ring[N % kRing]
    uint32_t generation;      // config the frame was recorded against
    uint64_t inputReady;      // 2N+1, signalled by the game after copy-in
    uint64_t outputReady;     // 2N+2, signalled by the helper after DLSS+Compute
    float jitterX, jitterY;   // render pixels, DLSS sign convention
    float mvScaleX, mvScaleY; // motion texture units -> pixels
    float frameMs;
    uint32_t reset;           // history must not be used
    float casStrength;        // Vulkan Compute anti-ringing CAS (0..1)
    uint32_t frameFlags;      // bit 0 = auxCascade copied this frame
    // Camera, sun, and fog parameters for Vulkan 1.3 Compute Shadowed Temporal 3D Froxels.
    float inverseVP[16];      // camera-relative inverse VP rows
    float prevVP[16];         // current camera-relative pos -> previous frame clip
    float sunDir[4];          // xyz = unit sun direction, w = frame index
    float sunColor[4];        // rgb = sun radiance, w = anisotropy g
    float fogParams[4];       // x = density, y = heightFalloff, z = cameraY - baseHeight, w = maxDistance
    float fogColor[4];        // rgb = ambient fog colour, w = froxelStrength (0 = off)
    // 4-cascade camera-relative shadow matrices (3 dot-product rows per cascade).
    float cascadeRows[48];
    float cascadeRange[4];    // world depth span per cascade
    float shadowParams[4];    // x = depthBias, y = halfAtlasTexel, z = cascadeValid (1/0), w = shadowStrength
    // Post-process compute parameters.
    float postParams[4];      // x = bloomStrength, y = bloomThreshold, z = froxelTemporalWeight, w = reserved
};

struct Shared {
    uint32_t magic, version;
    uint32_t gamePid, hostPid;
    Config config;
    // game -> helper
    volatile uint32_t framesWritten;
    uint32_t reserved0;
    Frame ring[kRing];
    // helper -> game
    volatile uint32_t hostState;
    volatile uint32_t hostGeneration;
    volatile uint32_t framesSubmitted;
    volatile uint32_t heartbeat;
    float gpuMs;
    int32_t lastResult;
    uint32_t evaluateFailures;
    uint32_t reserved1;
    char runtime[96];
    char status[256];
};
#pragma pack(pop)

static_assert(sizeof(ImageDesc) == 40, "ImageDesc layout");
static_assert(sizeof(Config) == 400, "Config layout");
static_assert(sizeof(Frame) == 488, "Frame layout");
static_assert(offsetof(Shared, config) == 16, "Shared::config offset");
static_assert(offsetof(Shared, ring) == 424, "Shared::ring offset");

inline uint64_t InputValue(uint32_t serial) { return uint64_t(serial) * 2ull - 1ull; }
inline uint64_t OutputValue(uint32_t serial) { return uint64_t(serial) * 2ull; }

} // namespace WosDlssIpc
