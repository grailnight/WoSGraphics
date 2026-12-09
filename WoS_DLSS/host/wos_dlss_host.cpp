// WoS_DLSS_Host.exe: runs NVIDIA DLSS in DLAA mode for Spider-Man: Web of Shadows.
//
// The game is a 32-bit D3D9 program and DLSS only exists for x64, so the
// renderer (winmm.dll, running under DXVK) starts this helper and shares four
// images and one timeline semaphore with it (see ../shared/wos_dlss_ipc.h).
// Per frame the helper waits on the GPU for the game's copy-in, runs DLSS and
// signals; the game's copy-out waits for that signal. Nothing here makes the
// game's CPU wait.
//
// Usage: WoS_DLSS_Host.exe <game pid>
// Log:   host.log next to the executable (rewritten each start).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "../shared/wos_dlss_ipc.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace WosDlssIpc;

// ----------------------------------------------------------------------- log
static FILE* g_log = nullptr;
static void Log(const char* format, ...) {
    if (!g_log) return;
    SYSTEMTIME t; GetLocalTime(&t);
    std::fprintf(g_log, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args; va_start(args, format); std::vfprintf(g_log, format, args); va_end(args);
    std::fputc('\n', g_log); std::fflush(g_log);
}
static void NVSDK_CONV NgxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
    if (!message) return;
    std::string line(message);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    Log("ngx: %s", line.c_str());
}

// -------------------------------------------------------------------- vulkan
#define WOS_VK_GLOBAL(X) X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties)
#define WOS_VK_INSTANCE(X) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceFeatures2) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define WOS_VK_DEVICE(X) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateImage) X(vkDestroyImage) \
    X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) \
    X(vkDestroyImageView) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkImportSemaphoreWin32HandleKHR) X(vkWaitSemaphores) \
    X(vkSignalSemaphore) X(vkGetSemaphoreCounterValue) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkCmdPipelineBarrier) X(vkCmdBlitImage) X(vkCmdWriteTimestamp) X(vkCmdResetQueryPool) X(vkCreateQueryPool) \
    X(vkDestroyQueryPool) X(vkGetQueryPoolResults) X(vkQueueSubmit) X(vkQueueWaitIdle) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) X(vkDestroyPipeline) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) \
    X(vkMapMemory) X(vkUnmapMemory) X(vkCreateSampler) X(vkDestroySampler)
#define WOS_VK_DECLARE(name) static PFN_##name name = nullptr;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
WOS_VK_GLOBAL(WOS_VK_DECLARE)
WOS_VK_INSTANCE(WOS_VK_DECLARE)
WOS_VK_DEVICE(WOS_VK_DECLARE)

constexpr uint32_t kCmdRing = 8;
static const char* kProjectId = "6c0f2a9e-31d4-4b8e-9a57-3d1e0b7c5a42";

struct SharedImage {
    VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE;
    ImageDesc desc = {};
};

constexpr uint32_t kHiZMips = 5;
constexpr uint32_t kBloomMips = 5;
constexpr uint32_t kFroxelW = 160, kFroxelH = 90, kFroxelD = 64;
struct FroxelUboData {
    float inverseVP[16];
    float prevVP[16];
    float sunDir[4];
    float sunColor[4];
    float fogParams[4];
    float fogColor[4];
    float cascadeRows[48];
    float cascadeRange[4];
    float shadowParams[4];
    float temporalParams[4];
    uint32_t gridSize[4];
};
struct PostUboData {
    float inverseVP[16];
    float params[4];       // casStrength, froxelStrength, nearPlane, maxDistance
    float bloomParams[4];  // bloomStrength, frameIndex, 0, 0
    uint32_t sizes[4];     // outW, outH, renW, renH
};
struct ComputeSidecar {
    VkDescriptorSetLayout hizLayout = VK_NULL_HANDLE;
    VkPipelineLayout hizPipeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout froxelInjectLayout = VK_NULL_HANDLE;
    VkPipelineLayout froxelInjectPipeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout froxelIntLayout = VK_NULL_HANDLE;
    VkPipelineLayout froxelIntPipeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout bloomLayout = VK_NULL_HANDLE;
    VkPipelineLayout bloomDownPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout bloomUpPipeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout postLayout = VK_NULL_HANDLE;
    VkPipelineLayout postPipeLayout = VK_NULL_HANDLE;
    VkPipeline hizPipeline = VK_NULL_HANDLE;
    VkPipeline froxelInjectPipeline = VK_NULL_HANDLE;
    VkPipeline froxelIntPipeline = VK_NULL_HANDLE;
    VkPipeline bloomDownPipeline = VK_NULL_HANDLE;
    VkPipeline bloomUpPipeline = VK_NULL_HANDLE;
    VkPipeline casPipeline = VK_NULL_HANDLE;
    VkSampler linearClamp = VK_NULL_HANDLE;
    VkBuffer uboBuffer = VK_NULL_HANDLE; VkDeviceMemory uboMem = VK_NULL_HANDLE;
    uint8_t* uboMapped = nullptr; uint32_t uboStride = 512;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    // Per-generation resources
    VkImage hizImage = VK_NULL_HANDLE; VkDeviceMemory hizMem = VK_NULL_HANDLE;
    VkImageView hizViews[kHiZMips] = {};
    VkDescriptorSet hizSets[kHiZMips] = {};
    uint32_t hizW[kHiZMips] = {}, hizH[kHiZMips] = {};
    VkImage froxelRaw[2] = {}; VkDeviceMemory froxelRawMem[2] = {}; VkImageView froxelRawView[2] = {};
    VkImage froxelInt = VK_NULL_HANDLE; VkDeviceMemory froxelIntMem = VK_NULL_HANDLE; VkImageView froxelIntView = VK_NULL_HANDLE;
    VkDescriptorSet froxelInjectSets[kCmdRing][2] = {};
    VkDescriptorSet froxelIntSets[kCmdRing][2] = {};
    uint32_t froxelPing = 0;
    bool froxelHistoryValid = false;
    VkImage bloomImage = VK_NULL_HANDLE; VkDeviceMemory bloomMem = VK_NULL_HANDLE;
    VkImageView bloomViews[kBloomMips] = {};
    VkDescriptorSet bloomDownSets[kBloomMips] = {};
    VkDescriptorSet bloomUpSets[kBloomMips - 1] = {};
    uint32_t bloomW[kBloomMips] = {}, bloomH[kBloomMips] = {};
    VkImage casScratch = VK_NULL_HANDLE; VkDeviceMemory casMem = VK_NULL_HANDLE;
    VkImageView casView = VK_NULL_HANDLE;
    VkDescriptorSet casSets[kCmdRing] = {};
    bool hizReady = false, froxelReady = false, bloomReady = false, casReady = false;
};

static struct State {
    Shared* shared = nullptr; HANDLE mapping = nullptr, event = nullptr, game = nullptr;
    std::wstring folder;
    HMODULE vulkan = nullptr;
    VkInstance instance = VK_NULL_HANDLE; VkPhysicalDevice physical = VK_NULL_HANDLE; VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE; uint32_t family = 0;
    VkPhysicalDeviceMemoryProperties memory = {};
    float timestampPeriod = 0.0f; bool timestamps = false;
    VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer cmd[kCmdRing] = {}; uint32_t cmdSerial[kCmdRing] = {};
    VkQueryPool queries = VK_NULL_HANDLE;
    VkSemaphore local = VK_NULL_HANDLE;   // host-local timeline: value = last serial whose command buffer finished
    VkSemaphore timeline = VK_NULL_HANDLE; // shared with the game
    SharedImage images[kImageCount];
    SharedImage auxImages[kAuxImageCount];
    uint32_t auxCount = 0;
    ComputeSidecar compute;
    NVSDK_NGX_Parameter* params = nullptr; NVSDK_NGX_Handle* feature = nullptr;
    bool ngx = false, ready = false, resetNext = true;
    uint32_t generation = 0, renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0, qualityMode = 0;
    std::wstring dataPath; std::vector<const wchar_t*> pathList;
    NVSDK_NGX_FeatureCommonInfo featureInfo = {};
} s;

static void SetStatus(const char* text) {
    std::snprintf(s.shared->status, sizeof(s.shared->status), "%s", text);
    Log("status: %s", text);
}
static bool Fail(const char* what, long code = 0) {
    char text[200]; std::snprintf(text, sizeof(text), "%s (%ld / 0x%08lx)", what, code, code);
    SetStatus(text);
    s.shared->hostState = kHostFailed;
    return false;
}

static NVSDK_NGX_FeatureDiscoveryInfo Discovery() {
    NVSDK_NGX_FeatureDiscoveryInfo info = {};
    info.SDKVersion = NVSDK_NGX_Version_API;
    info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    info.Identifier.v.ProjectDesc.ProjectId = kProjectId;
    info.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    info.Identifier.v.ProjectDesc.EngineVersion = "1.0";
    info.ApplicationDataPath = s.dataPath.c_str();
    info.FeatureInfo = &s.featureInfo;
    return info;
}

static std::string FileVersion(const std::wstring& path) {
    DWORD ignored = 0, size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return "missing";
    std::vector<unsigned char> data(size);
    VS_FIXEDFILEINFO* info = nullptr; UINT length = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info)
        return "unknown";
    char text[64];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    return text;
}

static void InitComputeSidecar();
// Instance, the physical device DXVK uses, a device with what NGX asks for plus
// external memory/semaphore import, NGX itself.
static bool InitVulkan(const Config& config) {
    s.vulkan = LoadLibraryW(L"vulkan-1.dll");
    if (!s.vulkan) return Fail("vulkan-1.dll not found", GetLastError());
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(s.vulkan, "vkGetInstanceProcAddr"));
    if (!vkGetInstanceProcAddr) return Fail("vkGetInstanceProcAddr missing");
#define WOS_VK_LOAD_GLOBAL(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(VK_NULL_HANDLE, #name)); if (!name) return Fail("missing " #name);
    WOS_VK_GLOBAL(WOS_VK_LOAD_GLOBAL)

    const NVSDK_NGX_FeatureDiscoveryInfo discovery = Discovery();
    uint32_t ngxInstanceCount = 0; VkExtensionProperties* ngxInstance = nullptr;
    NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&discovery, &ngxInstanceCount, &ngxInstance);
    if (NVSDK_NGX_FAILED(result)) return Fail("NGX instance extension query failed", long(result));
    std::vector<const char*> instanceExtensions;
    for (uint32_t i = 0; i < ngxInstanceCount; ++i) { instanceExtensions.push_back(ngxInstance[i].extensionName); Log("instance extension (NGX): %s", ngxInstance[i].extensionName); }

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "WoS_DLSS_Host"; app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo instanceInfo = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    instanceInfo.pApplicationInfo = &app;
    instanceInfo.enabledExtensionCount = uint32_t(instanceExtensions.size()); instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
    VkResult vr = vkCreateInstance(&instanceInfo, nullptr, &s.instance);
    if (vr != VK_SUCCESS) return Fail("vkCreateInstance failed", vr);
#define WOS_VK_LOAD_INSTANCE(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(s.instance, #name)); if (!name) return Fail("missing " #name);
    WOS_VK_INSTANCE(WOS_VK_LOAD_INSTANCE)

    uint32_t count = 0; vkEnumeratePhysicalDevices(s.instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count); vkEnumeratePhysicalDevices(s.instance, &count, devices.data());
    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceIDProperties id = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
        VkPhysicalDeviceProperties2 properties = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id };
        vkGetPhysicalDeviceProperties2(candidate, &properties);
        const bool same = !std::memcmp(id.deviceUUID, config.deviceUUID, 16) && !std::memcmp(id.driverUUID, config.driverUUID, 16);
        Log("device %s %s", properties.properties.deviceName, same ? "(DXVK's)" : "");
        if (same) { s.physical = candidate; s.timestampPeriod = properties.properties.limits.timestampPeriod; }
    }
    if (!s.physical) return Fail("DXVK's GPU (device and driver UUID) not found");
    vkGetPhysicalDeviceMemoryProperties(s.physical, &s.memory);

    uint32_t familyCount = 0; vkGetPhysicalDeviceQueueFamilyProperties(s.physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount); vkGetPhysicalDeviceQueueFamilyProperties(s.physical, &familyCount, families.data());
    s.family = UINT32_MAX;
    for (uint32_t i = 0; i < familyCount; ++i)
        if ((families[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) { s.family = i; break; }
    if (s.family == UINT32_MAX) return Fail("no graphics+compute queue");
    s.timestamps = families[s.family].timestampValidBits != 0 && s.timestampPeriod > 0.0f;

    uint32_t ngxDeviceCount = 0; VkExtensionProperties* ngxDevice = nullptr;
    result = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(s.instance, s.physical, &discovery, &ngxDeviceCount, &ngxDevice);
    if (NVSDK_NGX_FAILED(result)) return Fail("NGX device extension query failed", long(result));
    std::vector<const char*> deviceExtensions = { VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME };
    for (uint32_t i = 0; i < ngxDeviceCount; ++i) {
        Log("device extension (NGX): %s", ngxDevice[i].extensionName);
        if (std::none_of(deviceExtensions.begin(), deviceExtensions.end(), [&](const char* e) { return !std::strcmp(e, ngxDevice[i].extensionName); }))
            deviceExtensions.push_back(ngxDevice[i].extensionName);
    }
    uint32_t available = 0; vkEnumerateDeviceExtensionProperties(s.physical, nullptr, &available, nullptr);
    std::vector<VkExtensionProperties> availableList(available); vkEnumerateDeviceExtensionProperties(s.physical, nullptr, &available, availableList.data());
    for (const char* wanted : deviceExtensions)
        if (std::none_of(availableList.begin(), availableList.end(), [&](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, wanted); })) {
            char text[160]; std::snprintf(text, sizeof(text), "device extension %s unavailable", wanted); return Fail(text);
        }

    // Enable the features DLSS kernels commonly rely on, where supported.
    VkPhysicalDeviceVulkan13Features have13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    VkPhysicalDeviceVulkan12Features have12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &have13 };
    VkPhysicalDeviceVulkan11Features have11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &have12 };
    VkPhysicalDeviceFeatures2 have = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &have11 };
    vkGetPhysicalDeviceFeatures2(s.physical, &have);
    if (!have12.timelineSemaphore) return Fail("timeline semaphores unsupported");
    VkPhysicalDeviceVulkan13Features use13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    VkPhysicalDeviceVulkan12Features use12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &use13 };
    VkPhysicalDeviceVulkan11Features use11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &use12 };
    VkPhysicalDeviceFeatures2 use = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &use11 };
    use.features.shaderStorageImageReadWithoutFormat = have.features.shaderStorageImageReadWithoutFormat;
    use.features.shaderStorageImageWriteWithoutFormat = have.features.shaderStorageImageWriteWithoutFormat;
    use.features.shaderImageGatherExtended = have.features.shaderImageGatherExtended;
    use.features.shaderInt16 = have.features.shaderInt16;
    use.features.shaderInt64 = have.features.shaderInt64;
    use.features.fragmentStoresAndAtomics = have.features.fragmentStoresAndAtomics;
    use11.storageBuffer16BitAccess = have11.storageBuffer16BitAccess;
    use11.uniformAndStorageBuffer16BitAccess = have11.uniformAndStorageBuffer16BitAccess;
    use12.timelineSemaphore = VK_TRUE;
    use12.bufferDeviceAddress = have12.bufferDeviceAddress;
    use12.shaderFloat16 = have12.shaderFloat16;
    use12.shaderInt8 = have12.shaderInt8;
    use12.storageBuffer8BitAccess = have12.storageBuffer8BitAccess;
    use12.scalarBlockLayout = have12.scalarBlockLayout;
    use12.hostQueryReset = have12.hostQueryReset;
    use12.descriptorIndexing = have12.descriptorIndexing;
    use12.runtimeDescriptorArray = have12.runtimeDescriptorArray;
    use12.shaderSampledImageArrayNonUniformIndexing = have12.shaderSampledImageArrayNonUniformIndexing;
    use12.shaderStorageImageArrayNonUniformIndexing = have12.shaderStorageImageArrayNonUniformIndexing;
    use12.descriptorBindingPartiallyBound = have12.descriptorBindingPartiallyBound;
    use12.descriptorBindingVariableDescriptorCount = have12.descriptorBindingVariableDescriptorCount;
    use12.vulkanMemoryModel = have12.vulkanMemoryModel;
    use12.vulkanMemoryModelDeviceScope = have12.vulkanMemoryModelDeviceScope;
    use13.synchronization2 = have13.synchronization2;
    use13.maintenance4 = have13.maintenance4;
    use13.shaderIntegerDotProduct = have13.shaderIntegerDotProduct;
    use13.subgroupSizeControl = have13.subgroupSizeControl;
    use13.computeFullSubgroups = have13.computeFullSubgroups;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    queueInfo.queueFamilyIndex = s.family; queueInfo.queueCount = 1; queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &use };
    deviceInfo.queueCreateInfoCount = 1; deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = uint32_t(deviceExtensions.size()); deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    vr = vkCreateDevice(s.physical, &deviceInfo, nullptr, &s.device);
    if (vr != VK_SUCCESS) return Fail("vkCreateDevice failed", vr);
#define WOS_VK_LOAD_DEVICE(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(s.device, #name)); if (!name) return Fail("missing " #name);
    WOS_VK_DEVICE(WOS_VK_LOAD_DEVICE)
    vkGetDeviceQueue(s.device, s.family, 0, &s.queue);

    VkCommandPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; poolInfo.queueFamilyIndex = s.family;
    if (vkCreateCommandPool(s.device, &poolInfo, nullptr, &s.pool) != VK_SUCCESS) return Fail("command pool");
    VkCommandBufferAllocateInfo allocate = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    allocate.commandPool = s.pool; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = kCmdRing;
    if (vkAllocateCommandBuffers(s.device, &allocate, s.cmd) != VK_SUCCESS) return Fail("command buffers");
    VkSemaphoreTypeCreateInfo timelineType = { VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
    timelineType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE; timelineType.initialValue = 0;
    VkSemaphoreCreateInfo semaphoreInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timelineType };
    if (vkCreateSemaphore(s.device, &semaphoreInfo, nullptr, &s.local) != VK_SUCCESS) return Fail("local timeline");
    if (s.timestamps) {
        VkQueryPoolCreateInfo queryInfo = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP; queryInfo.queryCount = 2 * kCmdRing;
        if (vkCreateQueryPool(s.device, &queryInfo, nullptr, &s.queries) != VK_SUCCESS) s.timestamps = false;
    }

    result = NVSDK_NGX_VULKAN_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", s.dataPath.c_str(), s.instance, s.physical, s.device,
                                                  vkGetInstanceProcAddr, vkGetDeviceProcAddr, &s.featureInfo, NVSDK_NGX_Version_API);
    s.shared->lastResult = int32_t(result);
    if (NVSDK_NGX_FAILED(result)) return Fail("NGX init failed", long(result));
    s.ngx = true;
    result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&s.params);
    if (NVSDK_NGX_FAILED(result) || !s.params) return Fail("NGX capability parameters failed", long(result));
    int dlss = 0, needsDriver = 0; unsigned major = 0, minor = 0;
    NVSDK_NGX_Parameter_GetI(s.params, NVSDK_NGX_Parameter_SuperSampling_Available, &dlss);
    NVSDK_NGX_Parameter_GetI(s.params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
    NVSDK_NGX_Parameter_GetUI(s.params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
    NVSDK_NGX_Parameter_GetUI(s.params, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
    Log("DLSS available %d, needs updated driver %d (min %u.%u)", dlss, needsDriver, major, minor);
    if (!dlss) return Fail(needsDriver ? "DLSS needs a newer NVIDIA driver" : "DLSS not available on this GPU/driver");
    InitComputeSidecar();
    return true;
}

static bool CreateLocalImage(VkFormat format, uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags usage,
                             VkImage& outImage, VkDeviceMemory& outMem) {
    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.imageType = VK_IMAGE_TYPE_2D; info.format = format;
    info.extent = { w, h, 1 }; info.mipLevels = mips; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(s.device, &info, nullptr, &outImage) != VK_SUCCESS) return false;
    VkMemoryRequirements req = {}; vkGetImageMemoryRequirements(s.device, outImage, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < s.memory.memoryTypeCount && type == UINT32_MAX; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (s.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) type = i;
    if (type == UINT32_MAX) { vkDestroyImage(s.device, outImage, nullptr); outImage = VK_NULL_HANDLE; return false; }
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    alloc.allocationSize = req.size; alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(s.device, &alloc, nullptr, &outMem) != VK_SUCCESS ||
        vkBindImageMemory(s.device, outImage, outMem, 0) != VK_SUCCESS) {
        if (outMem) vkFreeMemory(s.device, outMem, nullptr);
        vkDestroyImage(s.device, outImage, nullptr);
        outImage = VK_NULL_HANDLE; outMem = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static bool CreateLocalImage3D(VkFormat format, uint32_t w, uint32_t h, uint32_t d, VkImageUsageFlags usage,
                               VkImage& outImage, VkDeviceMemory& outMem, VkImageView& outView) {
    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.imageType = VK_IMAGE_TYPE_3D; info.format = format;
    info.extent = { w, h, d }; info.mipLevels = 1; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(s.device, &info, nullptr, &outImage) != VK_SUCCESS) return false;
    VkMemoryRequirements req = {}; vkGetImageMemoryRequirements(s.device, outImage, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < s.memory.memoryTypeCount && type == UINT32_MAX; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (s.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) type = i;
    if (type == UINT32_MAX) { vkDestroyImage(s.device, outImage, nullptr); outImage = VK_NULL_HANDLE; return false; }
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    alloc.allocationSize = req.size; alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(s.device, &alloc, nullptr, &outMem) != VK_SUCCESS ||
        vkBindImageMemory(s.device, outImage, outMem, 0) != VK_SUCCESS) {
        if (outMem) vkFreeMemory(s.device, outMem, nullptr);
        vkDestroyImage(s.device, outImage, nullptr);
        outImage = VK_NULL_HANDLE; outMem = VK_NULL_HANDLE;
        return false;
    }
    VkImageViewCreateInfo iv = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    iv.image = outImage; iv.viewType = VK_IMAGE_VIEW_TYPE_3D; iv.format = format;
    iv.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (vkCreateImageView(s.device, &iv, nullptr, &outView) != VK_SUCCESS) {
        vkFreeMemory(s.device, outMem, nullptr); vkDestroyImage(s.device, outImage, nullptr);
        outImage = VK_NULL_HANDLE; outMem = VK_NULL_HANDLE; outView = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static VkPipeline LoadComputePipeline(const std::wstring& spvPath, VkPipelineLayout layout) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, spvPath.c_str(), L"rb") != 0 || !f) return VK_NULL_HANDLE;
    std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::rewind(f);
    if (n <= 0 || (n % 4) != 0 || n > (4 << 20)) { std::fclose(f); return VK_NULL_HANDLE; }
    std::vector<uint32_t> code(size_t(n) / 4);
    const bool ok = std::fread(code.data(), 1, size_t(n), f) == size_t(n);
    std::fclose(f);
    if (!ok) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo sm = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    sm.codeSize = code.size() * 4; sm.pCode = code.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(s.device, &sm, nullptr, &mod) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo cp = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cp.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cp.stage.module = mod; cp.stage.pName = "main";
    cp.layout = layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    vkCreateComputePipelines(s.device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipe);
    vkDestroyShaderModule(s.device, mod, nullptr);
    return pipe;
}

static void InitComputeSidecar() {
    auto makeLayout = [&](const VkDescriptorSetLayoutBinding* b, uint32_t count, uint32_t pushBytes,
                          VkDescriptorSetLayout& outSet, VkPipelineLayout& outPipe) {
        VkDescriptorSetLayoutCreateInfo dsl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        dsl.bindingCount = count; dsl.pBindings = b;
        if (vkCreateDescriptorSetLayout(s.device, &dsl, nullptr, &outSet) != VK_SUCCESS) return false;
        VkPushConstantRange pc = { VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes };
        VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pl.setLayoutCount = 1; pl.pSetLayouts = &outSet;
        pl.pushConstantRangeCount = pushBytes ? 1u : 0u; pl.pPushConstantRanges = pushBytes ? &pc : nullptr;
        return vkCreatePipelineLayout(s.device, &pl, nullptr, &outPipe) == VK_SUCCESS;
    };
    const VkDescriptorSetLayoutBinding hizB[2] = {
        { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
    };
    const VkDescriptorSetLayoutBinding injB[5] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 3, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
    };
    const VkDescriptorSetLayoutBinding intB[3] = {
        { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
    };
    const VkDescriptorSetLayoutBinding bloomB[3] = {
        { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
    };
    const VkDescriptorSetLayoutBinding postB[7] = {
        { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 5, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
    };
    makeLayout(hizB, 2, 20, s.compute.hizLayout, s.compute.hizPipeLayout);
    makeLayout(injB, 5, 0, s.compute.froxelInjectLayout, s.compute.froxelInjectPipeLayout);
    makeLayout(intB, 3, 0, s.compute.froxelIntLayout, s.compute.froxelIntPipeLayout);
    makeLayout(bloomB, 3, 24, s.compute.bloomLayout, s.compute.bloomDownPipeLayout);
    if (s.compute.bloomLayout) {
        VkPushConstantRange pc = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 20 };
        VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pl.setLayoutCount = 1; pl.pSetLayouts = &s.compute.bloomLayout;
        pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pc;
        vkCreatePipelineLayout(s.device, &pl, nullptr, &s.compute.bloomUpPipeLayout);
    }
    makeLayout(postB, 7, 0, s.compute.postLayout, s.compute.postPipeLayout);

    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = VK_FILTER_LINEAR; si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(s.device, &si, nullptr, &s.compute.linearClamp);

    // Persistently mapped UBO ring: 2 * kCmdRing slots (Froxel, Post), 512 B aligned.
    s.compute.uboStride = 512;
    const VkDeviceSize uboBytes = VkDeviceSize(s.compute.uboStride) * (2 * kCmdRing);
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = uboBytes; bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(s.device, &bi, nullptr, &s.compute.uboBuffer) == VK_SUCCESS) {
        VkMemoryRequirements req = {}; vkGetBufferMemoryRequirements(s.device, s.compute.uboBuffer, &req);
        uint32_t type = UINT32_MAX;
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < s.memory.memoryTypeCount && type == UINT32_MAX; ++i)
            if ((req.memoryTypeBits & (1u << i)) && ((s.memory.memoryTypes[i].propertyFlags & want) == want)) type = i;
        if (type != UINT32_MAX) {
            VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
            alloc.allocationSize = req.size; alloc.memoryTypeIndex = type;
            if (vkAllocateMemory(s.device, &alloc, nullptr, &s.compute.uboMem) == VK_SUCCESS &&
                vkBindBufferMemory(s.device, s.compute.uboBuffer, s.compute.uboMem, 0) == VK_SUCCESS) {
                void* p = nullptr;
                if (vkMapMemory(s.device, s.compute.uboMem, 0, uboBytes, 0, &p) == VK_SUCCESS)
                    s.compute.uboMapped = static_cast<uint8_t*>(p);
            }
        }
    }

    if (s.compute.hizPipeLayout) s.compute.hizPipeline = LoadComputePipeline(s.folder + L"\\shaders\\hiz_downsample.spv", s.compute.hizPipeLayout);
    if (s.compute.froxelInjectPipeLayout) s.compute.froxelInjectPipeline = LoadComputePipeline(s.folder + L"\\shaders\\froxel_inject.spv", s.compute.froxelInjectPipeLayout);
    if (s.compute.froxelIntPipeLayout) s.compute.froxelIntPipeline = LoadComputePipeline(s.folder + L"\\shaders\\froxel_integrate.spv", s.compute.froxelIntPipeLayout);
    if (s.compute.bloomDownPipeLayout) s.compute.bloomDownPipeline = LoadComputePipeline(s.folder + L"\\shaders\\bloom_down.spv", s.compute.bloomDownPipeLayout);
    if (s.compute.bloomUpPipeLayout) s.compute.bloomUpPipeline = LoadComputePipeline(s.folder + L"\\shaders\\bloom_up.spv", s.compute.bloomUpPipeLayout);
    if (s.compute.postPipeLayout) s.compute.casPipeline = LoadComputePipeline(s.folder + L"\\shaders\\cas.spv", s.compute.postPipeLayout);
    Log("compute sidecar: Hi-Z=%s, ShadowFroxel=%s, KarisBloom=%s, CAS=%s",
        s.compute.hizPipeline ? "loaded" : "absent",
        (s.compute.froxelInjectPipeline && s.compute.froxelIntPipeline) ? "loaded" : "absent",
        (s.compute.bloomDownPipeline && s.compute.bloomUpPipeline) ? "loaded" : "absent",
        s.compute.casPipeline ? "loaded" : "absent");
}

static void ReleaseComputeTargets() {
    s.compute.hizReady = s.compute.froxelReady = s.compute.bloomReady = s.compute.casReady = false;
    s.compute.froxelPing = 0; s.compute.froxelHistoryValid = false;
    if (s.compute.descPool) { vkDestroyDescriptorPool(s.device, s.compute.descPool, nullptr); s.compute.descPool = VK_NULL_HANDLE; }
    for (uint32_t m = 0; m < kHiZMips; ++m) {
        if (s.compute.hizViews[m]) { vkDestroyImageView(s.device, s.compute.hizViews[m], nullptr); s.compute.hizViews[m] = VK_NULL_HANDLE; }
        s.compute.hizSets[m] = VK_NULL_HANDLE;
    }
    if (s.compute.hizImage) { vkDestroyImage(s.device, s.compute.hizImage, nullptr); s.compute.hizImage = VK_NULL_HANDLE; }
    if (s.compute.hizMem) { vkFreeMemory(s.device, s.compute.hizMem, nullptr); s.compute.hizMem = VK_NULL_HANDLE; }
    for (uint32_t p = 0; p < 2; ++p) {
        if (s.compute.froxelRawView[p]) { vkDestroyImageView(s.device, s.compute.froxelRawView[p], nullptr); s.compute.froxelRawView[p] = VK_NULL_HANDLE; }
        if (s.compute.froxelRaw[p]) { vkDestroyImage(s.device, s.compute.froxelRaw[p], nullptr); s.compute.froxelRaw[p] = VK_NULL_HANDLE; }
        if (s.compute.froxelRawMem[p]) { vkFreeMemory(s.device, s.compute.froxelRawMem[p], nullptr); s.compute.froxelRawMem[p] = VK_NULL_HANDLE; }
    }
    if (s.compute.froxelIntView) { vkDestroyImageView(s.device, s.compute.froxelIntView, nullptr); s.compute.froxelIntView = VK_NULL_HANDLE; }
    if (s.compute.froxelInt) { vkDestroyImage(s.device, s.compute.froxelInt, nullptr); s.compute.froxelInt = VK_NULL_HANDLE; }
    if (s.compute.froxelIntMem) { vkFreeMemory(s.device, s.compute.froxelIntMem, nullptr); s.compute.froxelIntMem = VK_NULL_HANDLE; }
    for (uint32_t m = 0; m < kBloomMips; ++m) {
        if (s.compute.bloomViews[m]) { vkDestroyImageView(s.device, s.compute.bloomViews[m], nullptr); s.compute.bloomViews[m] = VK_NULL_HANDLE; }
        s.compute.bloomDownSets[m] = VK_NULL_HANDLE;
        if (m + 1 < kBloomMips) s.compute.bloomUpSets[m] = VK_NULL_HANDLE;
    }
    if (s.compute.bloomImage) { vkDestroyImage(s.device, s.compute.bloomImage, nullptr); s.compute.bloomImage = VK_NULL_HANDLE; }
    if (s.compute.bloomMem) { vkFreeMemory(s.device, s.compute.bloomMem, nullptr); s.compute.bloomMem = VK_NULL_HANDLE; }
    if (s.compute.casView) { vkDestroyImageView(s.device, s.compute.casView, nullptr); s.compute.casView = VK_NULL_HANDLE; }
    if (s.compute.casScratch) { vkDestroyImage(s.device, s.compute.casScratch, nullptr); s.compute.casScratch = VK_NULL_HANDLE; }
    if (s.compute.casMem) { vkFreeMemory(s.device, s.compute.casMem, nullptr); s.compute.casMem = VK_NULL_HANDLE; }
    for (uint32_t i = 0; i < kCmdRing; ++i) {
        s.compute.froxelInjectSets[i][0] = s.compute.froxelInjectSets[i][1] = VK_NULL_HANDLE;
        s.compute.froxelIntSets[i][0] = s.compute.froxelIntSets[i][1] = VK_NULL_HANDLE;
        s.compute.casSets[i] = VK_NULL_HANDLE;
    }
}

static void SetupComputeTargets(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) {
    ReleaseComputeTargets();
    if (!s.compute.hizLayout || (!s.compute.hizPipeline && !s.compute.casPipeline)) return;
    VkDescriptorPoolSize sizes[4] = {
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kHiZMips + kBloomMips * 2 + 12 * kCmdRing + 16 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kHiZMips + kBloomMips * 2 + 8 * kCmdRing + 16 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 6 * kCmdRing + 16 },
        { VK_DESCRIPTOR_TYPE_SAMPLER, kBloomMips * 2 + 4 * kCmdRing + 16 }
    };
    VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dp.maxSets = kHiZMips + kBloomMips * 2 + 6 * kCmdRing + 16; dp.poolSizeCount = 4; dp.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(s.device, &dp, nullptr, &s.compute.descPool) != VK_SUCCESS) return;

    auto allocSet = [&](VkDescriptorSetLayout layout, VkDescriptorSet& outSet) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = s.compute.descPool; ai.descriptorSetCount = 1; ai.pSetLayouts = &layout;
        return vkAllocateDescriptorSets(s.device, &ai, &outSet) == VK_SUCCESS;
    };

    if (s.compute.hizPipeline && rw >= 32 && rh >= 32) {
        uint32_t w = (std::max)(1u, rw / 2), h = (std::max)(1u, rh / 2);
        if (CreateLocalImage(VK_FORMAT_R32G32_SFLOAT, w, h, kHiZMips,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                             s.compute.hizImage, s.compute.hizMem)) {
            bool ok = true;
            for (uint32_t m = 0; m < kHiZMips && ok; ++m) {
                s.compute.hizW[m] = (std::max)(1u, w >> m);
                s.compute.hizH[m] = (std::max)(1u, h >> m);
                VkImageViewCreateInfo iv = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                iv.image = s.compute.hizImage; iv.viewType = VK_IMAGE_VIEW_TYPE_2D; iv.format = VK_FORMAT_R32G32_SFLOAT;
                iv.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
                ok = vkCreateImageView(s.device, &iv, nullptr, &s.compute.hizViews[m]) == VK_SUCCESS;
            }
            for (uint32_t m = 0; m < kHiZMips && ok; ++m) {
                ok = allocSet(s.compute.hizLayout, s.compute.hizSets[m]);
                if (!ok) break;
                VkDescriptorImageInfo imgs[2] = {
                    { VK_NULL_HANDLE, (m == 0) ? s.images[kDepth].view : s.compute.hizViews[m - 1], (m == 0) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL },
                    { VK_NULL_HANDLE, s.compute.hizViews[m], VK_IMAGE_LAYOUT_GENERAL }
                };
                VkWriteDescriptorSet writes[2] = {
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.hizSets[m], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &imgs[0] },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.hizSets[m], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &imgs[1] }
                };
                vkUpdateDescriptorSets(s.device, 2, writes, 0, nullptr);
            }
            s.compute.hizReady = ok;
        }
    }

    if (s.compute.froxelInjectPipeline && s.compute.froxelIntPipeline && s.compute.uboMapped && s.compute.linearClamp) {
        if (CreateLocalImage3D(VK_FORMAT_R16G16B16A16_SFLOAT, kFroxelW, kFroxelH, kFroxelD,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                               s.compute.froxelRaw[0], s.compute.froxelRawMem[0], s.compute.froxelRawView[0]) &&
            CreateLocalImage3D(VK_FORMAT_R16G16B16A16_SFLOAT, kFroxelW, kFroxelH, kFroxelD,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                               s.compute.froxelRaw[1], s.compute.froxelRawMem[1], s.compute.froxelRawView[1]) &&
            CreateLocalImage3D(VK_FORMAT_R16G16B16A16_SFLOAT, kFroxelW, kFroxelH, kFroxelD,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                               s.compute.froxelInt, s.compute.froxelIntMem, s.compute.froxelIntView)) {
            VkImageView cascadeView = (s.auxCount > 0 && s.auxImages[kAuxCascadeAtlas].view)
                                    ? s.auxImages[kAuxCascadeAtlas].view : s.images[kDepth].view;
            bool ok = true;
            for (uint32_t slot = 0; slot < kCmdRing && ok; ++slot) {
                VkDescriptorBufferInfo fBuf = { s.compute.uboBuffer, VkDeviceSize(slot) * 2 * s.compute.uboStride, sizeof(FroxelUboData) };
                VkDescriptorImageInfo iSamp = { s.compute.linearClamp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
                VkDescriptorImageInfo iCas = { VK_NULL_HANDLE, cascadeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                for (uint32_t ping = 0; ping < 2 && ok; ++ping) {
                    const uint32_t prev = ping ^ 1u;
                    ok = allocSet(s.compute.froxelInjectLayout, s.compute.froxelInjectSets[slot][ping]) &&
                         allocSet(s.compute.froxelIntLayout, s.compute.froxelIntSets[slot][ping]);
                    if (!ok) break;
                    VkDescriptorImageInfo rawStore = { VK_NULL_HANDLE, s.compute.froxelRawView[ping], VK_IMAGE_LAYOUT_GENERAL };
                    VkDescriptorImageInfo histRead = { VK_NULL_HANDLE, s.compute.froxelRawView[prev], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkWriteDescriptorSet injW[5] = {
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelInjectSets[slot][ping], 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &rawStore },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelInjectSets[slot][ping], 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &histRead },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelInjectSets[slot][ping], 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iCas },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelInjectSets[slot][ping], 3, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &iSamp },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelInjectSets[slot][ping], 4, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &fBuf }
                    };
                    vkUpdateDescriptorSets(s.device, 5, injW, 0, nullptr);

                    VkDescriptorImageInfo rawRead = { VK_NULL_HANDLE, s.compute.froxelRawView[ping], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkDescriptorImageInfo intStore = { VK_NULL_HANDLE, s.compute.froxelIntView, VK_IMAGE_LAYOUT_GENERAL };
                    VkWriteDescriptorSet intW[3] = {
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelIntSets[slot][ping], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &rawRead },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelIntSets[slot][ping], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &intStore },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.froxelIntSets[slot][ping], 2, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &fBuf }
                    };
                    vkUpdateDescriptorSets(s.device, 3, intW, 0, nullptr);
                }
            }
            s.compute.froxelReady = ok;
        }
    }

    if (s.compute.casPipeline && s.compute.uboMapped && s.compute.linearClamp && ow >= 32 && oh >= 32) {
        const VkFormat fmt = VkFormat(s.images[kOutput].desc.format);
        if (CreateLocalImage(fmt, ow, oh, 1,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                             s.compute.casScratch, s.compute.casMem)) {
            VkImageViewCreateInfo iv = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
            iv.image = s.compute.casScratch; iv.viewType = VK_IMAGE_VIEW_TYPE_2D; iv.format = fmt;
            iv.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            if (vkCreateImageView(s.device, &iv, nullptr, &s.compute.casView) == VK_SUCCESS) {
                // Allocate 5-mip Karis Bloom pyramid (ow/2 x oh/2 down to 1/32).
                if (s.compute.bloomDownPipeline && s.compute.bloomUpPipeline) {
                    const uint32_t bw = (std::max)(1u, ow / 2), bh = (std::max)(1u, oh / 2);
                    if (CreateLocalImage(VK_FORMAT_R16G16B16A16_SFLOAT, bw, bh, kBloomMips,
                                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                                         s.compute.bloomImage, s.compute.bloomMem)) {
                        bool bok = true;
                        for (uint32_t m = 0; m < kBloomMips && bok; ++m) {
                            s.compute.bloomW[m] = (std::max)(1u, bw >> m);
                            s.compute.bloomH[m] = (std::max)(1u, bh >> m);
                            VkImageViewCreateInfo biv = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
                            biv.image = s.compute.bloomImage; biv.viewType = VK_IMAGE_VIEW_TYPE_2D; biv.format = VK_FORMAT_R16G16B16A16_SFLOAT;
                            biv.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
                            bok = vkCreateImageView(s.device, &biv, nullptr, &s.compute.bloomViews[m]) == VK_SUCCESS;
                        }
                        VkDescriptorImageInfo iSamp = { s.compute.linearClamp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
                        for (uint32_t m = 0; m < kBloomMips && bok; ++m) {
                            bok = allocSet(s.compute.bloomLayout, s.compute.bloomDownSets[m]);
                            if (!bok) break;
                            VkDescriptorImageInfo iIn = { VK_NULL_HANDLE, (m == 0) ? s.compute.casView : s.compute.bloomViews[m - 1],
                                                          (m == 0) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL };
                            VkDescriptorImageInfo iOut = { VK_NULL_HANDLE, s.compute.bloomViews[m], VK_IMAGE_LAYOUT_GENERAL };
                            VkWriteDescriptorSet bw3[3] = {
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomDownSets[m], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iIn },
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomDownSets[m], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &iOut },
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomDownSets[m], 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &iSamp }
                            };
                            vkUpdateDescriptorSets(s.device, 3, bw3, 0, nullptr);
                        }
                        for (uint32_t m = 0; m + 1 < kBloomMips && bok; ++m) {
                            bok = allocSet(s.compute.bloomLayout, s.compute.bloomUpSets[m]);
                            if (!bok) break;
                            VkDescriptorImageInfo iLow = { VK_NULL_HANDLE, s.compute.bloomViews[m + 1], VK_IMAGE_LAYOUT_GENERAL };
                            VkDescriptorImageInfo iHigh = { VK_NULL_HANDLE, s.compute.bloomViews[m], VK_IMAGE_LAYOUT_GENERAL };
                            VkWriteDescriptorSet uw3[3] = {
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomUpSets[m], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iLow },
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomUpSets[m], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &iHigh },
                                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.bloomUpSets[m], 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &iSamp }
                            };
                            vkUpdateDescriptorSets(s.device, 3, uw3, 0, nullptr);
                        }
                        s.compute.bloomReady = bok;
                    }
                }
                bool ok = true;
                for (uint32_t slot = 0; slot < kCmdRing && ok; ++slot) {
                    ok = allocSet(s.compute.postLayout, s.compute.casSets[slot]);
                    if (!ok) break;
                    VkDescriptorImageInfo iSrc = { VK_NULL_HANDLE, s.compute.casView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkDescriptorImageInfo iDst = { VK_NULL_HANDLE, s.images[kOutput].view, VK_IMAGE_LAYOUT_GENERAL };
                    VkDescriptorImageInfo iDep = { VK_NULL_HANDLE, s.images[kDepth].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkDescriptorImageInfo iFrox = { VK_NULL_HANDLE, s.compute.froxelIntView ? s.compute.froxelIntView : s.compute.casView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkDescriptorImageInfo iBloom = { VK_NULL_HANDLE, s.compute.bloomReady ? s.compute.bloomViews[0] : s.compute.casView,
                                                     s.compute.bloomReady ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
                    VkDescriptorImageInfo iSamp = { s.compute.linearClamp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
                    VkDescriptorBufferInfo pBuf = { s.compute.uboBuffer, VkDeviceSize(slot * 2 + 1) * s.compute.uboStride, sizeof(PostUboData) };
                    VkWriteDescriptorSet pw[7] = {
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iSrc },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &iDst },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iDep },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 3, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iFrox },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 4, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &iBloom },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 5, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &iSamp },
                        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.compute.casSets[slot], 6, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &pBuf }
                    };
                    vkUpdateDescriptorSets(s.device, 7, pw, 0, nullptr);
                }
                s.compute.casReady = ok;
            }
        }
    }
}

static void ReleaseShared() {
    ReleaseComputeTargets();
    if (s.feature) { NVSDK_NGX_VULKAN_ReleaseFeature(s.feature); s.feature = nullptr; }
    auto drop = [](SharedImage& image) {
        if (image.view) vkDestroyImageView(s.device, image.view, nullptr);
        if (image.image) vkDestroyImage(s.device, image.image, nullptr);
        if (image.memory) vkFreeMemory(s.device, image.memory, nullptr);
        image = SharedImage{};
    };
    for (SharedImage& image : s.images) drop(image);
    for (SharedImage& image : s.auxImages) drop(image);
    s.auxCount = 0;
}

static bool ImportImage(SharedImage& out, const ImageDesc& desc) {
    out.desc = desc;
    VkExternalMemoryImageCreateInfo external = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external };
    info.flags = desc.flags; info.imageType = VK_IMAGE_TYPE_2D; info.format = VkFormat(desc.format);
    info.extent = { desc.width, desc.height, 1 }; info.mipLevels = 1; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = desc.usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(s.device, &info, nullptr, &out.image) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements = {}; vkGetImageMemoryRequirements(s.device, out.image, &requirements);
    if (requirements.size > desc.allocationSize) { Log("image needs %llu bytes, export has %llu", requirements.size, desc.allocationSize); return false; }
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < s.memory.memoryTypeCount && type == UINT32_MAX; ++i)
        if ((requirements.memoryTypeBits & (1u << i)) && (s.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) type = i;
    if (type == UINT32_MAX) return false;
    VkMemoryDedicatedAllocateInfo dedicated = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
    dedicated.image = out.image;
    VkImportMemoryWin32HandleInfoKHR import = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated };
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT; import.handle = HANDLE(uintptr_t(desc.handle));
    VkMemoryAllocateInfo allocate = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import };
    allocate.allocationSize = desc.allocationSize; allocate.memoryTypeIndex = type;
    VkResult vr = vkAllocateMemory(s.device, &allocate, nullptr, &out.memory);
    if (vr != VK_SUCCESS) { Log("import allocation failed %d", vr); return false; }
    if (vkBindImageMemory(s.device, out.image, out.memory, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo view = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    view.image = out.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = info.format;
    view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vkCreateImageView(s.device, &view, nullptr, &out.view) == VK_SUCCESS;
}

static bool SubmitAndWait(VkCommandBuffer cmd) {
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    return vkQueueSubmit(s.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(s.queue) == VK_SUCCESS;
}

// A new generation: drop everything tied to the old images, import the new
// ones, create the DLSS feature for their size.
static bool ApplyConfig() {
    // Seqlock read: the game writes the generation last. It waits for our
    // acceptance before writing the next one, so a retry should never happen.
    Config config = {};
    for (int attempt = 0;; ++attempt) {
        const uint32_t before = s.shared->config.generation;
        MemoryBarrier();
        config = s.shared->config;
        MemoryBarrier();
        if (before == config.generation && before == s.shared->config.generation) break;
        if (attempt == 100) return Fail("configuration kept changing while being read");
        Sleep(1);
    }
    if (!s.device && !InitVulkan(config)) return false;
    vkDeviceWaitIdle(s.device);
    ReleaseShared();
    s.ready = false;
    char text[200];
    // The game's timeline is the same object in every generation. An NT handle
    // may be exported only once per semaphore (VUID-VkSemaphoreGetWin32HandleInfoKHR-
    // handleType-01128), so the game sends it with the first generation only;
    // later configurations repeat a value this process already closed.
    if (!s.timeline) {
        VkSemaphoreTypeCreateInfo timelineType = { VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
        timelineType.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo semaphoreInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timelineType };
        if (vkCreateSemaphore(s.device, &semaphoreInfo, nullptr, &s.timeline) != VK_SUCCESS) return Fail("timeline semaphore");
        VkImportSemaphoreWin32HandleInfoKHR import = { VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR };
        import.semaphore = s.timeline; import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        import.handle = HANDLE(uintptr_t(config.timelineHandle));
        const VkResult vr = vkImportSemaphoreWin32HandleKHR(s.device, &import);
        CloseHandle(import.handle);
        if (vr != VK_SUCCESS) {
            vkDestroySemaphore(s.device, s.timeline, nullptr); s.timeline = VK_NULL_HANDLE;
            return Fail("timeline import failed", vr);
        }
    }
    bool imported = true;
    for (uint32_t i = 0; i < kImageCount; ++i) {
        imported = imported && ImportImage(s.images[i], config.images[i]);
        CloseHandle(HANDLE(uintptr_t(config.images[i].handle)));
    }
    const uint32_t auxCount = (std::min)(config.auxImageCount, uint32_t(kAuxImageCount));
    for (uint32_t i = 0; i < auxCount; ++i) {
        imported = imported && ImportImage(s.auxImages[i], config.auxImages[i]);
        CloseHandle(HANDLE(uintptr_t(config.auxImages[i].handle)));
    }
    s.auxCount = auxCount;
    if (!imported) return Fail("shared image import failed");

    NVSDK_NGX_PerfQuality_Value ngxQuality = NVSDK_NGX_PerfQuality_Value_DLAA;
    const char* presetParam = NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA;
    const char* modeName = "DLAA";
    switch (config.qualityMode) {
        case kQualityMaxQuality:
            ngxQuality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
            presetParam = NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality;
            modeName = "DLSS Quality";
            break;
        case kQualityBalanced:
            ngxQuality = NVSDK_NGX_PerfQuality_Value_Balanced;
            presetParam = NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced;
            modeName = "DLSS Balanced";
            break;
        case kQualityMaxPerformance:
            ngxQuality = NVSDK_NGX_PerfQuality_Value_MaxPerf;
            presetParam = NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance;
            modeName = "DLSS Performance";
            break;
        case kQualityUltraPerformance:
            ngxQuality = NVSDK_NGX_PerfQuality_Value_UltraPerformance;
            presetParam = NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance;
            modeName = "DLSS UltraPerf";
            break;
        default: break;
    }

    VkCommandBuffer cmd = s.cmd[0];
    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(cmd, 0);
    vkBeginCommandBuffer(cmd, &begin);
    NVSDK_NGX_Parameter_SetUI(s.params, presetParam, unsigned(config.preset));
    NVSDK_NGX_DLSS_Create_Params create = {};
    create.Feature.InWidth = config.renderWidth; create.Feature.InHeight = config.renderHeight;
    create.Feature.InTargetWidth = config.outputWidth; create.Feature.InTargetHeight = config.outputHeight;
    create.Feature.InPerfQualityValue = ngxQuality;
    create.InFeatureCreateFlags = int(config.createFlags);
    NVSDK_NGX_Result result = NGX_VULKAN_CREATE_DLSS_EXT1(s.device, cmd, 1, 1, &s.feature, s.params, &create);
    vkEndCommandBuffer(cmd);
    s.shared->lastResult = int32_t(result);
    if (NVSDK_NGX_FAILED(result) || !s.feature) return Fail("DLSS feature creation failed", long(result));
    if (!SubmitAndWait(cmd)) return Fail("DLSS creation submit failed");
    for (uint32_t& serial : s.cmdSerial) serial = 0;

    s.renderWidth = config.renderWidth; s.renderHeight = config.renderHeight;
    s.outputWidth = config.outputWidth; s.outputHeight = config.outputHeight;
    s.qualityMode = config.qualityMode; s.generation = config.generation;
    SetupComputeTargets(config.renderWidth, config.renderHeight, config.outputWidth, config.outputHeight);
    s.resetNext = true; s.ready = true;
    const char* computeTag = (s.compute.hizReady && s.compute.froxelReady && s.compute.bloomReady && s.compute.casReady) ? " +VkCS(HiZ+ShadowFroxel+Bloom+CAS)"
                           : ((s.compute.hizReady && s.compute.froxelReady && s.compute.casReady) ? " +VkCS(HiZ+Froxel+CAS)"
                           : ((s.compute.hizReady && s.compute.casReady) ? " +VkCS(HiZ+CAS)"
                           : (s.compute.casReady ? " +VkCS(CAS)" : (s.compute.hizReady ? " +VkCS(HiZ)" : ""))));
    std::snprintf(s.shared->runtime, sizeof(s.shared->runtime), "%s %s, preset %c%s", modeName,
                  FileVersion(s.folder + L"\\nvngx_dlss.dll").c_str(),
                  config.preset ? char('A' + config.preset - 1) : 'D', computeTag);
    std::snprintf(text, sizeof(text), "%s ready %ux%u->%ux%u gen %u (%s)", modeName,
                  config.renderWidth, config.renderHeight, config.outputWidth, config.outputHeight,
                  config.generation, s.shared->runtime);
    SetStatus(text);
    s.shared->hostGeneration = config.generation;
    s.shared->hostState = kHostReady;
    return true;
}

static void Barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t srcFamily, uint32_t dstFamily,
                    VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = srcAccess; b.dstAccessMask = dstAccess; b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = srcFamily; b.dstQueueFamilyIndex = dstFamily; b.image = image;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Waits for this slot's previous use, then reads its GPU timestamps.
static bool ClaimSlot(uint32_t slot, uint32_t serial) {
    const uint32_t previous = s.cmdSerial[slot];
    if (previous) {
        const uint64_t value = previous;
        VkSemaphoreWaitInfo wait = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
        wait.semaphoreCount = 1; wait.pSemaphores = &s.local; wait.pValues = &value;
        if (vkWaitSemaphores(s.device, &wait, 2000000000ull) != VK_SUCCESS) { Log("slot %u still busy with serial %u", slot, previous); return false; }
        if (s.timestamps) {
            uint64_t stamps[2] = {};
            if (vkGetQueryPoolResults(s.device, s.queries, 2 * slot, 2, sizeof(stamps), stamps, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && stamps[1] >= stamps[0])
                s.shared->gpuMs = float(double(stamps[1] - stamps[0]) * s.timestampPeriod * 1e-6);
        }
    }
    s.cmdSerial[slot] = serial;
    return true;
}

// Last resort when a frame cannot be evaluated: wait for the game's input on
// the CPU, then release its output wait so the game's queue never hangs.
// Releases a frame without DLSS. Only after its input is reached: the input
// comes after every earlier output on the game's queue, so the signal never
// overtakes an earlier frame's value (a timeline must only grow). If the input
// never comes, the frame stays owed and the game's watchdog takes over.
static void SignalFromHost(const Frame& f) {
    const uint64_t input = f.inputReady;
    VkSemaphoreWaitInfo wait = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
    wait.semaphoreCount = 1; wait.pSemaphores = &s.timeline; wait.pValues = &input;
    if (vkWaitSemaphores(s.device, &wait, 2000000000ull) != VK_SUCCESS) { Log("frame %u: input never arrived; not released", f.serial); return; }
    uint64_t current = 0; vkGetSemaphoreCounterValue(s.device, s.timeline, &current);
    if (current < f.outputReady) {
        VkSemaphoreSignalInfo signal = { VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO };
        signal.semaphore = s.timeline; signal.value = f.outputReady;
        vkSignalSemaphore(s.device, &signal);
    }
}

static void ProcessFrame(const Frame& f) {
    if (!s.ready || f.generation != s.generation || !s.timeline) {
        Log("frame %u for generation %u while ready=%d generation %u: released from the host", f.serial, f.generation, int(s.ready), s.generation);
        if (s.timeline) SignalFromHost(f);
        return;
    }
    const uint32_t slot = f.serial % kCmdRing;
    if (!ClaimSlot(slot, f.serial)) { SignalFromHost(f); return; }
    VkCommandBuffer cmd = s.cmd[slot];
    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(cmd, 0);
    vkBeginCommandBuffer(cmd, &begin);
    if (s.timestamps) vkCmdResetQueryPool(cmd, s.queries, 2 * slot, 2);
    const uint32_t ext = VK_QUEUE_FAMILY_EXTERNAL, own = s.family;
    const VkAccessFlags any = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    // Ownership comes over in GENERAL; layouts change afterwards on our queue.
    for (const SharedImage& image : s.images) Barrier(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, ext, own, 0, any);
    for (uint32_t i : { kColor, kDepth, kMotion })
        Barrier(cmd, s.images[i].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, any, VK_ACCESS_SHADER_READ_BIT);
    const bool hasAuxCascade = (s.auxCount > 0 && s.auxImages[kAuxCascadeAtlas].image != VK_NULL_HANDLE && (f.frameFlags & 1u) != 0);
    if (hasAuxCascade) {
        Barrier(cmd, s.auxImages[kAuxCascadeAtlas].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, ext, own, 0, any);
        Barrier(cmd, s.auxImages[kAuxCascadeAtlas].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, any, VK_ACCESS_SHADER_READ_BIT);
    }
    if (s.timestamps) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.queries, 2 * slot);

    // Vulkan 1.3 Compute Hi-Z Min/Max Depth Pyramid from shared kDepth.
    if (s.compute.hizReady) {
        VkImageMemoryBarrier hb = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        hb.srcAccessMask = 0; hb.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; hb.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        hb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; hb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hb.image = s.compute.hizImage; hb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, kHiZMips, 0, 1 };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &hb);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.hizPipeline);
        for (uint32_t m = 0; m < kHiZMips; ++m) {
            const uint32_t pc[5] = {
                m == 0 ? s.renderWidth : s.compute.hizW[m - 1],
                m == 0 ? s.renderHeight : s.compute.hizH[m - 1],
                s.compute.hizW[m], s.compute.hizH[m], m == 0 ? 1u : 0u
            };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.hizPipeLayout, 0, 1, &s.compute.hizSets[m], 0, nullptr);
            vkCmdPushConstants(cmd, s.compute.hizPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
            vkCmdDispatch(cmd, (s.compute.hizW[m] + 15) / 16, (s.compute.hizH[m] + 15) / 16, 1);
            VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        }
    }

    // Vulkan 1.3 Compute Shadowed + Temporally Reprojected 3D Froxel Atmosphere (160x90x64).
    const bool runFroxel = s.compute.froxelReady && f.fogColor[3] > 0.001f;
    if (runFroxel) {
        const uint32_t curr = s.compute.froxelPing;
        const uint32_t prev = curr ^ 1u;
        const bool useHist = s.compute.froxelHistoryValid && !f.reset && !s.resetNext;

        FroxelUboData fu = {};
        std::memcpy(fu.inverseVP, f.inverseVP, sizeof(fu.inverseVP));
        std::memcpy(fu.prevVP, f.prevVP, sizeof(fu.prevVP));
        std::memcpy(fu.sunDir, f.sunDir, sizeof(fu.sunDir));
        std::memcpy(fu.sunColor, f.sunColor, sizeof(fu.sunColor));
        std::memcpy(fu.fogParams, f.fogParams, sizeof(fu.fogParams));
        std::memcpy(fu.fogColor, f.fogColor, sizeof(fu.fogColor));
        std::memcpy(fu.cascadeRows, f.cascadeRows, sizeof(fu.cascadeRows));
        std::memcpy(fu.cascadeRange, f.cascadeRange, sizeof(fu.cascadeRange));
        std::memcpy(fu.shadowParams, f.shadowParams, sizeof(fu.shadowParams));
        if (!hasAuxCascade) fu.shadowParams[2] = 0.0f;
        fu.temporalParams[0] = useHist ? (f.postParams[2] > 0.01f ? f.postParams[2] : 0.14f) : 1.0f;
        fu.temporalParams[1] = 1.0f;
        fu.gridSize[0] = kFroxelW; fu.gridSize[1] = kFroxelH; fu.gridSize[2] = kFroxelD; fu.gridSize[3] = 1000u;
        std::memcpy(s.compute.uboMapped + size_t(slot) * 2 * s.compute.uboStride, &fu, sizeof(fu));

        if (!useHist) {
            // Ensure history view is in SHADER_READ_ONLY_OPTIMAL before sampling (even though blend=1 ignores it).
            Barrier(cmd, s.compute.froxelRaw[prev], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, 0, VK_ACCESS_SHADER_READ_BIT);
        }
        Barrier(cmd, s.compute.froxelRaw[curr], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, 0, VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.froxelInjectPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.froxelInjectPipeLayout, 0, 1, &s.compute.froxelInjectSets[slot][curr], 0, nullptr);
        vkCmdDispatch(cmd, (kFroxelW + 7) / 8, (kFroxelH + 7) / 8, (kFroxelD + 3) / 4);

        Barrier(cmd, s.compute.froxelRaw[curr], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        Barrier(cmd, s.compute.froxelInt, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, 0, VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.froxelIntPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.froxelIntPipeLayout, 0, 1, &s.compute.froxelIntSets[slot][curr], 0, nullptr);
        vkCmdDispatch(cmd, (kFroxelW + 15) / 16, (kFroxelH + 15) / 16, 1);

        Barrier(cmd, s.compute.froxelInt, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        s.compute.froxelPing = prev;
        s.compute.froxelHistoryValid = true;
    } else {
        s.compute.froxelHistoryValid = false;
    }

    const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    auto resource = [&](uint32_t i, bool write) {
        const SharedImage& image = s.images[i];
        return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range, VkFormat(image.desc.format), image.desc.width, image.desc.height, write);
    };
    const bool runBloom = s.compute.bloomReady && f.postParams[0] > 0.001f;
    const bool runPost = s.compute.casReady && (f.casStrength > 0.001f || runFroxel || runBloom);
    if (runPost)
        Barrier(cmd, s.compute.casScratch, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, 0, any);
    NVSDK_NGX_Resource_VK color = resource(kColor, false), depth = resource(kDepth, false), motion = resource(kMotion, false);
    NVSDK_NGX_Resource_VK output = runPost
        ? NVSDK_NGX_Create_ImageView_Resource_VK(s.compute.casView, s.compute.casScratch, range, VkFormat(s.images[kOutput].desc.format), s.outputWidth, s.outputHeight, true)
        : resource(kOutput, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval = {};
    eval.Feature.pInColor = &color; eval.Feature.pInOutput = &output;
    eval.pInDepth = &depth; eval.pInMotionVectors = &motion;
    eval.InJitterOffsetX = f.jitterX; eval.InJitterOffsetY = f.jitterY;
    eval.InRenderSubrectDimensions = { s.renderWidth, s.renderHeight };
    eval.InReset = (f.reset || s.resetNext) ? 1 : 0;
    eval.InMVScaleX = f.mvScaleX; eval.InMVScaleY = f.mvScaleY;
    eval.InFrameTimeDeltaInMsec = f.frameMs;
    const NVSDK_NGX_Result result = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, s.feature, s.params, &eval);
    s.shared->lastResult = int32_t(result);
    if (NVSDK_NGX_FAILED(result)) {
        // Keep the frame visible: the aliased input instead of DLSS.
        if (++s.shared->evaluateFailures <= 8) Log("evaluate failed 0x%08x on serial %u", unsigned(result), f.serial);
        Barrier(cmd, s.images[kColor].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        Barrier(cmd, s.images[kOutput].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, any, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit = {};
        blit.srcSubresource = blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.srcOffsets[1] = { int32_t(s.renderWidth), int32_t(s.renderHeight), 1 };
        blit.dstOffsets[1] = { int32_t(s.outputWidth), int32_t(s.outputHeight), 1 };
        vkCmdBlitImage(cmd, s.images[kColor].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.images[kOutput].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        Barrier(cmd, s.images[kColor].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
        Barrier(cmd, s.images[kOutput].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_TRANSFER_WRITE_BIT, any);
    } else if (runPost) {
        Barrier(cmd, s.compute.casScratch, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, any, VK_ACCESS_SHADER_READ_BIT);

        // 5-Mip Physically-Based Jimenez 2014 Karis Compute Bloom pyramid (casScratch -> bloom[0..4] -> bloom[0]).
        if (runBloom) {
            VkImageMemoryBarrier bb = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            bb.srcAccessMask = 0; bb.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            bb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; bb.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bb.image = s.compute.bloomImage; bb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, kBloomMips, 0, 1 };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bb);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.bloomDownPipeline);
            for (uint32_t m = 0; m < kBloomMips; ++m) {
                struct DownPC { uint32_t dw, dh; float invW, invH, thresh; uint32_t first; } pc = {
                    s.compute.bloomW[m], s.compute.bloomH[m],
                    1.0f / float(m == 0 ? s.outputWidth : s.compute.bloomW[m - 1]),
                    1.0f / float(m == 0 ? s.outputHeight : s.compute.bloomH[m - 1]),
                    f.postParams[1] > 0.1f ? f.postParams[1] : 0.80f,
                    m == 0 ? 1u : 0u
                };
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.bloomDownPipeLayout, 0, 1, &s.compute.bloomDownSets[m], 0, nullptr);
                vkCmdPushConstants(cmd, s.compute.bloomDownPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
                vkCmdDispatch(cmd, (s.compute.bloomW[m] + 15) / 16, (s.compute.bloomH[m] + 15) / 16, 1);
                VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT };
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.bloomUpPipeline);
            for (int m = int(kBloomMips) - 2; m >= 0; --m) {
                struct UpPC { uint32_t dw, dh; float invLowW, invLowH, radius; } pc = {
                    s.compute.bloomW[m], s.compute.bloomH[m],
                    1.0f / float(s.compute.bloomW[m + 1]),
                    1.0f / float(s.compute.bloomH[m + 1]),
                    1.15f
                };
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.bloomUpPipeLayout, 0, 1, &s.compute.bloomUpSets[m], 0, nullptr);
                vkCmdPushConstants(cmd, s.compute.bloomUpPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
                vkCmdDispatch(cmd, (s.compute.bloomW[m] + 15) / 16, (s.compute.bloomH[m] + 15) / 16, 1);
                VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT };
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
            }
        } else if (s.compute.bloomReady) {
            VkImageMemoryBarrier bb = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            bb.srcAccessMask = 0; bb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            bb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; bb.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bb.image = s.compute.bloomImage; bb.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bb);
        }

        PostUboData pu = {};
        std::memcpy(pu.inverseVP, f.inverseVP, sizeof(pu.inverseVP));
        pu.params[0] = f.casStrength;
        pu.params[1] = runFroxel ? f.fogColor[3] : 0.0f;
        pu.params[2] = 1.0f;
        pu.params[3] = f.fogParams[3] > 10.0f ? f.fogParams[3] : 420.0f;
        pu.bloomParams[0] = runBloom ? f.postParams[0] : 0.0f;
        pu.bloomParams[1] = f.sunDir[3];
        pu.sizes[0] = s.outputWidth; pu.sizes[1] = s.outputHeight;
        pu.sizes[2] = s.renderWidth; pu.sizes[3] = s.renderHeight;
        std::memcpy(s.compute.uboMapped + size_t(slot * 2 + 1) * s.compute.uboStride, &pu, sizeof(pu));

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.casPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.compute.postPipeLayout, 0, 1, &s.compute.casSets[slot], 0, nullptr);
        vkCmdDispatch(cmd, (s.outputWidth + 15) / 16, (s.outputHeight + 15) / 16, 1);
    }
    if (s.timestamps) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.queries, 2 * slot + 1);
    if (hasAuxCascade) {
        Barrier(cmd, s.auxImages[kAuxCascadeAtlas].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_SHADER_READ_BIT, any);
        Barrier(cmd, s.auxImages[kAuxCascadeAtlas].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, own, ext, any, 0);
    }
    for (uint32_t i : { kColor, kDepth, kMotion })
        Barrier(cmd, s.images[i].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_ACCESS_SHADER_READ_BIT, any);
    for (const SharedImage& image : s.images) Barrier(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, own, ext, any, 0);
    vkEndCommandBuffer(cmd);

    const uint64_t waitValue = f.inputReady, signalValues[2] = { f.outputReady, f.serial };
    const VkSemaphore signals[2] = { s.timeline, s.local };
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo values = { VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO };
    values.waitSemaphoreValueCount = 1; values.pWaitSemaphoreValues = &waitValue;
    values.signalSemaphoreValueCount = 2; values.pSignalSemaphoreValues = signalValues;
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO, &values };
    submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &s.timeline; submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    submit.signalSemaphoreCount = 2; submit.pSignalSemaphores = signals;
    const VkResult vr = vkQueueSubmit(s.queue, 1, &submit, VK_NULL_HANDLE);
    if (vr != VK_SUCCESS) {
        Log("submit failed %d on serial %u", vr, f.serial);
        s.cmdSerial[slot] = 0;
        SignalFromHost(f);
        Fail("DLSS submit failed", vr);
        s.ready = false;
        return;
    }
    s.resetNext = false;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    const DWORD gamePid = DWORD(_wtoi(argv[1]));
    wchar_t exe[MAX_PATH] = {}; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    s.folder = exe; s.folder.resize(s.folder.find_last_of(L"\\/"));
    _wfopen_s(&g_log, (s.folder + L"\\host.log").c_str(), L"wt");
    Log("WoS_DLSS_Host started for game pid %lu", gamePid);

    wchar_t name[96];
    std::swprintf(name, 96, WOS_DLSS_SHARED_NAME, gamePid);
    s.mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (s.mapping) s.shared = static_cast<Shared*>(MapViewOfFile(s.mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    std::swprintf(name, 96, WOS_DLSS_EVENT_NAME, gamePid);
    s.event = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name);
    s.game = OpenProcess(SYNCHRONIZE, FALSE, gamePid);
    if (!s.shared || !s.event || !s.game || s.shared->magic != kMagic || s.shared->version != kVersion) {
        Log("shared state unavailable (mapping %p, event %p, game %p)", s.mapping, s.event, s.game);
        return 3;
    }
    s.shared->hostPid = GetCurrentProcessId();
    s.dataPath = s.folder + L"\\ngx_data";
    CreateDirectoryW(s.dataPath.c_str(), nullptr);
    s.pathList = { s.folder.c_str() };
    s.featureInfo.PathListInfo.Path = s.pathList.data(); s.featureInfo.PathListInfo.Length = 1;
    s.featureInfo.LoggingInfo.LoggingCallback = NgxLog;
    s.featureInfo.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
    SetStatus("helper started, waiting for the first configuration");

    const HANDLE waits[2] = { s.game, s.event };
    for (bool quit = false; !quit;) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, 100);
        if (woke == WAIT_OBJECT_0 || woke == WAIT_FAILED) break;
        s.shared->heartbeat = GetTickCount();
        const uint32_t generation = s.shared->config.generation;
        if (generation && generation != s.generation && s.shared->hostState != kHostFailed) {
            if (!ApplyConfig()) { s.generation = generation; Log("configuration %u rejected", generation); }
        }
        for (uint32_t done = s.shared->framesSubmitted; done != s.shared->framesWritten; done = s.shared->framesSubmitted) {
            const uint32_t serial = done + 1;
            Frame f = s.shared->ring[serial % kRing];
            MemoryBarrier();
            if (f.serial != serial) {
                // Exit: the game's watchdog sees the process end and releases the owed frames in order.
                Log("ring slot holds serial %u, expected %u; exiting", f.serial, serial);
                SetStatus("ring out of sync"); s.shared->hostState = kHostFailed; quit = true; break;
            }
            ProcessFrame(f);
            s.shared->framesSubmitted = serial;
        }
    }
    Log("shutting down");
    if (s.shared->hostState != kHostFailed) s.shared->hostState = kHostExited;
    if (s.device) {
        // Bounded: a batch whose input never comes (the game died first) would
        // keep vkDeviceWaitIdle waiting forever. Windows frees what is left.
        uint32_t newest = 0;
        for (uint32_t serial : s.cmdSerial) newest = (std::max)(newest, serial);
        const uint64_t value = newest;
        VkSemaphoreWaitInfo wait = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
        wait.semaphoreCount = 1; wait.pSemaphores = &s.local; wait.pValues = &value;
        if (newest && vkWaitSemaphores(s.device, &wait, 1000000000ull) != VK_SUCCESS) { Log("GPU work still pending; leaving cleanup to Windows"); return 0; }
        vkDeviceWaitIdle(s.device);
        ReleaseShared();
        if (s.timeline) vkDestroySemaphore(s.device, s.timeline, nullptr);
        if (s.params) NVSDK_NGX_VULKAN_DestroyParameters(s.params);
        if (s.ngx) NVSDK_NGX_VULKAN_Shutdown1(s.device);
    }
    return 0;
}
