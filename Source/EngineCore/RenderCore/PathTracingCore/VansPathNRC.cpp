#include "VansPathNRC.h"
#include "../../Util/VansLog.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VansRenderBounds.h"
#include "../VansRenderDiagnostics.h"
#include "../../VansWindowsModulePath.h"
#include "../../../../External/NRC/Include/NrcVk.h"
#include <algorithm>
#include <cstring>
#include <delayimp.h>
#include <mutex>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
using namespace nrc::vulkan;
const auto& Directory()
{
    static const auto folder = Vans::VansCurrentModuleDirectory() / L"NRC" / L"";
    return folder;
}
bool Load()
{
    if (!Directory().is_absolute()) return false;
    const auto path = Vans::VansWindowsModulePath((Directory()/L"NRC_Vulkan.dll").native());
    HMODULE sdk = LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!sdk) return false;
    const bool bound = SUCCEEDED(__HrLoadAllImportsForDll("NRC_Vulkan.dll"));
    FreeLibrary(sdk);
    return bound;
}
bool Extend(const std::vector<VkExtensionProperties>& available, std::vector<const char*>& enabled,
    uint32_t (*list)(const char* const*&))
{
    const char* const* names = nullptr;
    const auto count = list(names);
    for (unsigned i=0;i<count;++i)
        if (std::none_of(available.begin(),available.end(),[&](const auto& e){return !strcmp(e.extensionName,names[i]);}))
            return false;
    for (unsigned i=0;i<count;++i)
        if (std::none_of(enabled.begin(),enabled.end(),[&](const auto* s){return !strcmp(s,names[i]);}))
            enabled.push_back(names[i]);
    return true;
}
void Check(nrc::Status status, const char* operation)
{
    if (status!=nrc::Status::OK)
        throw std::runtime_error(std::string("NRC ")+operation+" failed (SDK status "+std::to_string(unsigned(status))+")");
}
// Reconfiguration creates the replacement while the previous context is still alive.
std::mutex sdkLock;
unsigned users = 0;
}

const char* PTNrc::PrepareInstance(bool& requested, const std::vector<VkExtensionProperties>& available, std::vector<const char*>& enabled)
{
    const auto* optIn = RenderDiagnosticOption("FORESTENGINE_ENABLE_NRC");
    requested = requested || (optIn && !strcmp(optIn,"1"));
    if (!requested)
        return "RequiresDeviceRestart: start with FORESTENGINE_ENABLE_NRC=1 to enable NRC";
    static const bool loaded = Load();
    if (!loaded) return "NRC runtime missing or incompatible (ForestNRCRuntime)";
    return Extend(available,enabled,GetVulkanInstanceExtensions) ? nullptr : "NRC Vulkan instance extensions unavailable";
}

const char* PTNrc::PrepareDevice(const VkPhysicalDeviceVulkan12Features& features,
    const std::vector<VkExtensionProperties>& available, std::vector<const char*>& enabled)
{
    const char* const* names = nullptr;
    const auto count = GetVulkanDeviceFeatures(names);
    for (unsigned i=0;i<count;++i)
        if (strcmp(names[i],"VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES") &&
            strcmp(names[i],"VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES"))
            return "Unrecognized NRC SDK feature requirements";
    if (!features.uniformBufferStandardLayout || !features.scalarBlockLayout || !features.bufferDeviceAddress)
        return "NRC requires Vulkan scalar, uniform and buffer address features";
    return Extend(available,enabled,GetVulkanDeviceExtensions) ? nullptr : "NRC Vulkan device extensions unavailable";
}

struct PTNrc::Settings
{
    nrc::ContextSettings config;
    nrc::FrameSettings frame;
};
PTNrc::PTNrc() : settings(std::make_unique<Settings>()) {}
PTNrc::~PTNrc()
{
    if (context) Context::Destroy(*context);
    std::lock_guard guard(sdkLock);
    if (initialized && --users==0) Shutdown();
}

const char* PTNrc::Open(VansVKDevice& device)
{
    const auto reason = [](nrc::Status s) -> const char* {
        switch (s)
        {
        case nrc::Status::OK: return nullptr;
        case nrc::Status::UnsupportedDriver: return "NRC driver unsupported";
        case nrc::Status::UnsupportedHardware: return "NRC hardware unsupported";
        case nrc::Status::SDKVersionMismatch: return "NRC runtime/header version mismatch";
        default: VANS_LOG_WARN("[NRC] SDK startup status " << unsigned(s)); return "NRC runtime or Vulkan context initialization failed";
        }
    };
    {
        std::lock_guard guard(sdkLock);
        if (!users)
        {
            nrc::GlobalSettings global;
            global.depsDirectoryPath = Directory().c_str();
            global.enableDebugBuffers = true; // SDK resolve descriptor 8 cannot be null without robust null descriptors.
            global.loggerFn = [](const char* message,nrc::LogLevel level) {
                if (level>=nrc::LogLevel::Warning) { VANS_LOG_WARN("[NRC] " << message); }
            };
            if (const auto* failure = reason(Initialize(global))) return failure;
        }
        ++users;
        initialized = true;
    }
    const auto status = Context::Create(device.GetLogicDevice(),device.GetPhysicalDevice(),device.GetInstance(),context);
    // Diagnose only after a real failure. NVIDIA Windows encodes the driver branch in bits 31:22.
    // The pinned 0.16 package uses NVRTC 13.4 (PTX 9.4), beyond the R610 JIT.
    const auto& gpu = device.GetDeviceProperties();
    if (status==nrc::Status::InternalError && gpu.vendorID==0x10de && gpu.driverVersion &&
        (gpu.driverVersion >> 22)<615)
    {
        VANS_LOG_WARN("[NRC] Context::Create status 4 on NVIDIA " << (gpu.driverVersion >> 22)
            << "." << ((gpu.driverVersion >> 14)&255) << ", check PTX JIT support with ProbeNrcPtx.py");
        return "NRC 0.16 context failed (4). PTX 9.4 requires a CUDA 13.4 capable driver (R615+)";
    }
    return reason(status);
}

std::uint64_t PTNrc::Prepare(VansVKDevice& device, VkExtent2D size, const VansRenderAABB& bounds, const VansPathTracingConfig& config)
{
    auto& c = settings->config;
    auto& f = settings->frame;
    f.numTrainingIterations = config.realtime.trainingIterations;
    f.terminationHeuristicThreshold = config.realtime.terminationThreshold;
    f.skipDeltaVertices = true;
    c.includeDirectLighting = true;
    c.samplesPerPixel = config.samplesPerPixel;
    c.frameDimensions = {size.width,size.height};
    c.maxPathVertices = config.realtime.trainingMaxBounces;
    f.usedTrainingDimensions = c.trainingDimensions = nrc::ComputeIdealTrainingDimensions(c.frameDimensions,f.numTrainingIterations);
    training = {c.trainingDimensions.x,c.trainingDimensions.y};
    const auto lo = bounds.IsValid() ? bounds.min-glm::vec3(2.f) : glm::vec3(-512.f);
    const auto hi = bounds.IsValid() ? bounds.max+glm::vec3(2.f) : glm::vec3(512.f);
    c.sceneBoundsMin = {lo.x,lo.y,lo.z}; c.sceneBoundsMax = {hi.x,hi.y,hi.z};
    nrc::BuffersAllocationInfo info;
    Check(Context::GetBuffersAllocationInfo(c,info),"allocation estimate");
    const auto limit = device.GetDeviceProperties().limits.maxStorageBufferRange;
    std::uint64_t bytes = 0;
    for (const auto& buffer : info.allocationInfo)
    {
        if (buffer.elementCount*buffer.elementSize>limit) throw std::runtime_error("NRC storage exceeds Vulkan buffer range");
        bytes += buffer.elementCount*buffer.elementSize;
    }
    VANS_LOG("[NRC] training=" << training.width << "x" << training.height << " spp=" << c.samplesPerPixel << " bytes=" << bytes);
    return bytes;
}

void PTNrc::Allocate()
{
    Check(context->Configure(settings->config),"configure");
    const auto* resources = context->GetBuffers();
    using B = nrc::BufferIdx;
    unsigned i = 0;
    for (auto idx : {B::QueryPathInfo,B::TrainingPathInfo,B::TrainingPathVertices,B::QueryRadianceParams,B::Counter,B::QueryRadiance})
    {
        const auto& b = (*resources)[idx];
        buffers[i++] = {b.resource,b.allocatedOffset,b.allocatedSize};
    }
}

void PTNrc::Begin(VkCommandBuffer cmd, void* constants)
{
    if (failed || pending) throw std::runtime_error("Previous NRC frame did not complete");
    Check(context->BeginFrame(cmd,settings->frame),"begin");
    pending = true;
    NrcConstants data{};
    static_assert(sizeof(data)==ConstantBytes);
    Check(context->PopulateShaderConstants(data),"shader constants");
    memcpy(constants,&data,sizeof(data));
}
void PTNrc::QueryAndTrain(VkCommandBuffer cmd)
{
    Check(context->QueryAndTrain(cmd,nullptr),"query and train");
}
void PTNrc::End(VkQueue queue, bool executed)
{
    if (!pending) return;
    pending = false;
    failed = !executed || context->EndFrame(queue)!=nrc::Status::OK;
    if (failed) VANS_LOG_ERROR("[NRC] Frame discarded or EndFrame failed");
}
}
