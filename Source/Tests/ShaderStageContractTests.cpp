#include "../EngineCore/AssetCore/Storage/VansShaderAuthoringAssetStorage.h"
#include "../EngineCore/AssetCore/VansShaderAuthoringAsset.h"
#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/VansShaderUsage.h"
#include "../EngineCore/RenderCore/VansGBufferLayout.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathTracingReGIR.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VansShaderPrograms.h"
#include "../EngineCore/RenderCore/PathTracingCore/VansPathTracingConfig.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneShaderPrograms.h"
#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../EngineCore/EditorCore/ShaderHotReload/VansEditorShaderHotReloadController.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <cmath>
#include <cstring>
#include <spirv_cross/spirv_cross.hpp>
#include "../../EngineAssets/Shaders/PathTracing/PathTracingDI.h"

bool CollectBuiltInSurfacePrograms(const std::filesystem::path&, std::vector<VansGraphics::VansShaderEntry>&);
namespace
{
using namespace VansGraphics;
namespace fs = std::filesystem;
const auto SkinPass = Vans::ShaderProgramId(Vans::VansBuiltInAssetCatalog::SkinShader, VansPass::GBUFFER);
const auto SubsurfacePass = Vans::ShaderProgramId(Vans::VansBuiltInAssetCatalog::SubsurfaceShader, VansPass::GBUFFER);
const std::array ProgramNames{
    SkinPass.c_str(), SubsurfacePass.c_str(), "HIZSeed", "ReflectionProbeCapture", "ClothProbeCapture",
    "SSGIProbeCache", "SSGIUniformProbeSurface"};
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
unsigned validationErrors = 0;
VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    { ++validationErrors; std::cerr << data->pMessage << '\n'; }
    return VK_FALSE;
}
struct NativeDevice
{
    VkInstance instance{}; VkDevice device{}; VkDebugUtilsMessengerEXT messenger{};
    VkPhysicalDevice physical{}; VkQueue graphicsQueue{}; uint32_t queueFamily = 0;
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    ~NativeDevice()
    {
        if (device) vkDeviceWaitIdle(device);
        VansShaderManager::Get().Clear();
        Vans::VansShaderArtifactCache::ResetRuntimeConfiguration();
        if (device) vkDestroyDevice(device, nullptr);
        if (messenger) destroyMessenger(instance, messenger, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    void Initialize()
    {
        if (!vulkan_library) vulkan_library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        Check(vulkan_library && LoadVulkanExportedFunction() && LoadVulkanGlobalLevelFunctions(), "Vulkan loader unavailable");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_2;
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extension = "VK_EXT_debug_utils";
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = Validation;
        const auto synchronization = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
        validation.enabledValidationFeatureCount = 1; validation.pEnabledValidationFeatures = &synchronization;
        validation.pNext = &debug;
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; create.pNext = &validation;
        create.pApplicationInfo = &app; create.enabledLayerCount = 1; create.ppEnabledLayerNames = &layer;
        create.enabledExtensionCount = 1; create.ppEnabledExtensionNames = &extension;
        Check(vkCreateInstance(&create, nullptr, &instance) == VK_SUCCESS && LoadVulkanInstanceLevelFunctions(instance), "Vulkan instance failed");
        auto makeMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        Check(makeMessenger && destroyMessenger && makeMessenger(instance, &debug, nullptr, &messenger) == VK_SUCCESS, "Validation messenger failed");
        uint32_t count = 0; Check(vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count, "No GPU");
        std::vector<VkPhysicalDevice> devices(count);
        Check(vkEnumeratePhysicalDevices(instance, &count, devices.data()) == VK_SUCCESS, "GPU enumeration failed");
        physical = devices.front();
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> queues(count); vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, queues.data());
        uint32_t family = 0; while (family < count && !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        Check(family < count, "No graphics queue");
        VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan11Features features11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES}; features11.pNext = &features12;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &features11;
        auto getFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
        Check(getFeatures != nullptr, "Feature query unavailable"); getFeatures(physical, &features);
        float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; queue.queueFamilyIndex = family;
        queue.queueCount = 1; queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; info.pNext = &features;
        info.queueCreateInfoCount = 1; info.pQueueCreateInfos = &queue;
        Check(vkCreateDevice(physical, &info, nullptr, &device) == VK_SUCCESS && LoadVulkanDeviceLevelFunctions(device), "Vulkan device failed");
        queueFamily = family;
        vkGetDeviceQueue(device, family, 0, &graphicsQueue);
    }
};
struct TemporarySources
{
    fs::path path = fs::temp_directory_path() / ("ForestShaderStage-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporarySources() { Check(fs::create_directory(path), "Temporary directory creation failed"); }
    ~TemporarySources() { std::error_code ignored; fs::remove_all(path, ignored); }
};
using ProgramBytes = std::map<std::string, std::map<VkShaderStageFlagBits, std::vector<unsigned char>>>;

void CheckHlslPathTracing(NativeDevice& native, const fs::path& temporary, const std::string& program)
{
    const bool bsdf = program == "BSDF", lookup = program == "ReGIRLookup", regir = lookup || program == "ReGIR";
    Vans::VansShaderCompileRequest request;
    request.programId = regir && !lookup ? "PathTracing/ReGIR" : "PathTracing" + program + "Contract";
    request.sourceFolder = fs::current_path() / (regir && !lookup ? "EngineAssets/Shaders/PathTracing" : "Source/Tests/Fixtures/PathTracing");
    request.artifactRoot = temporary / "HlslCache" / request.programId;
    if (regir && !lookup) VansGraphics::AddShaderIncludeRoots(request,request.sourceFolder.parent_path());
    else request.includeRoots = {fs::current_path() / "External/RTXDI/Include", fs::current_path() / "External/NRC/Include",
        fs::current_path() / "EngineAssets/Shaders/PathTracing"};
    std::string error;
    Check(Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder,
        {program+".comp.hlsl"}, request.stages, error), error.c_str());
    auto& cache = Vans::VansShaderArtifactCache::Get();
    const auto prepared = cache.Prepare(request, false);
    for (const auto& diagnostic : prepared.compileResult.diagnostics) std::cerr << diagnostic << '\n';
    Check(prepared.success && prepared.compiled && prepared.compileResult.stages.size() == 1,
        "DXC path-tracing shader compilation failed");
    const auto& words = prepared.compileResult.stages.front().spirv;
    const spirv_cross::Compiler reflection(words);
    const auto resources = reflection.get_shader_resources();
    const unsigned bindings = regir ? 3u : 1u;
    Check(resources.storage_buffers.size() == bindings && resources.push_constant_buffers.size() == 1,
        "HLSL reflection lost its storage or push constants");
    for (const auto& b : resources.storage_buffers)
        Check(reflection.get_decoration(b.id, spv::DecorationDescriptorSet) == 0 &&
            reflection.get_decoration(b.id, spv::DecorationBinding) - (regir ? 32u : 0u) < bindings,
            "HLSL descriptor mapping changed");
    const auto& pushType = reflection.get_type(resources.push_constant_buffers[0].base_type_id);
    Check(reflection.get_declared_struct_size(pushType) == 16 &&
        reflection.type_struct_member_offset(pushType, 2) == 8, "HLSL push-constant ABI differs from C++");
    Check(cache.CommitActive(prepared) && cache.Prepare(request, false).cacheHit, "HLSL artifact cache miss");
    Vans::VansShaderArtifactSelection cooked;
    Check(cache.PrepareForCook(request, cooked, error) &&
        cache.ExportCookedArtifacts({cooked}, temporary / "HlslCooked", error), error.c_str());
    Check(cache.ConfigureCookedRuntime(temporary / "HlslCooked"), "HLSL cooked runtime setup failed");
    auto sourceFree = request; sourceFree.stages.clear(); sourceFree.sourceFolder.clear();
    const auto packaged = cache.LoadCooked(sourceFree);
    Check(packaged.success && packaged.compileResult.stages.front().spirv == words,
        "Source-free HLSL cook changed SPIR-V");
    cache.ResetRuntimeConfiguration();

    struct Resources
    {
        VkDevice device;
        VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped{};
        VkDescriptorSetLayout setLayout{}; VkDescriptorPool descriptors{};
        VkShaderModule shader{}; VkPipelineLayout layout{}; VkPipeline pipeline{};
        VkCommandPool commandPool{};
        ~Resources()
        {
            vkDeviceWaitIdle(device);
            if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
            if (shader) vkDestroyShaderModule(device, shader, nullptr);
            if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
            if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            if (mapped) vkUnmapMemory(device, memory);
            if (buffer) vkDestroyBuffer(device, buffer, nullptr);
            if (memory) vkFreeMemory(device, memory, nullptr);
        }
    } gpu{native.device};
    constexpr uint32_t count = 64;
    const VansGraphics::PTReGIRGrid grid(2.f,256.f,64,32);
    constexpr VkDeviceSize volumeOffset = (sizeof(ReGIR_Parameters)+255)&~255ull;
    constexpr VkDeviceSize proposalOffset = volumeOffset+256;
    const VkDeviceSize bytes = regir ? proposalOffset+grid.ProposalBytes() : count*sizeof(float)*4;
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = bytes; buffer.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    Check(vkCreateBuffer(gpu.device, &buffer, nullptr, &gpu.buffer) == VK_SUCCESS, "HLSL output buffer failed");
    VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(gpu.device, gpu.buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory{}; vkGetPhysicalDeviceMemoryProperties(native.physical, &memory);
    uint32_t memoryType = 0;
    constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (memoryType < memory.memoryTypeCount && (!(requirements.memoryTypeBits & (1u << memoryType)) ||
        (memory.memoryTypes[memoryType].propertyFlags & flags) != flags)) ++memoryType;
    Check(memoryType < memory.memoryTypeCount, "HLSL readback memory unavailable");
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = memoryType;
    Check(vkAllocateMemory(gpu.device, &allocation, nullptr, &gpu.memory) == VK_SUCCESS &&
        vkBindBufferMemory(gpu.device, gpu.buffer, gpu.memory, 0) == VK_SUCCESS &&
        vkMapMemory(gpu.device, gpu.memory, 0, bytes, 0, &gpu.mapped) == VK_SUCCESS, "HLSL readback allocation failed");
    std::memset(gpu.mapped, 0xcd, bytes);
    VkDescriptorSetLayoutBinding binding[3]{};
    for (unsigned i=0;i<bindings;++i)
        binding[i] = {regir ? 32+i : 0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = bindings; setInfo.pBindings = binding;
    Check(vkCreateDescriptorSetLayout(gpu.device, &setInfo, nullptr, &gpu.setLayout) == VK_SUCCESS, "HLSL set layout failed");
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, bindings};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1; pool.poolSizeCount = 1; pool.pPoolSizes = &size;
    Check(vkCreateDescriptorPool(gpu.device, &pool, nullptr, &gpu.descriptors) == VK_SUCCESS, "HLSL descriptor pool failed");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = gpu.descriptors; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &gpu.setLayout;
    VkDescriptorSet set{};
    Check(vkAllocateDescriptorSets(gpu.device, &allocate, &set) == VK_SUCCESS, "HLSL descriptor allocation failed");
    VkDescriptorBufferInfo info[] = {{gpu.buffer,0,bytes},{gpu.buffer,volumeOffset,256},
        {gpu.buffer,proposalOffset,grid.ProposalBytes()}};
    if (regir)
    {
        info[0].range = sizeof(grid.parameters);
        // Index zero is an infinite light outside the local sampling region.
        const float volumes[3][4] = {{0,0,0,1e6f},{-12,0,0,1},{12,0,0,1}};
        std::memcpy(gpu.mapped,&grid.parameters,sizeof(grid.parameters));
        std::memcpy(static_cast<char*>(gpu.mapped)+volumeOffset,volumes,sizeof(volumes));
    }
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set; write.dstBinding = binding[0].binding;
    write.descriptorCount = bindings; write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo = info;
    vkUpdateDescriptorSets(gpu.device, 1, &write, 0, nullptr);
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1; layout.pSetLayouts = &gpu.setLayout; layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &push;
    Check(vkCreatePipelineLayout(gpu.device, &layout, nullptr, &gpu.layout) == VK_SUCCESS, "HLSL pipeline layout failed");
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = words.size() * sizeof(uint32_t); module.pCode = words.data();
    Check(vkCreateShaderModule(gpu.device, &module, nullptr, &gpu.shader) == VK_SUCCESS, "HLSL shader module failed");
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.layout = gpu.layout; pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pipeline.stage.module = gpu.shader; pipeline.stage.pName = "main";
    Check(vkCreateComputePipelines(gpu.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &gpu.pipeline) == VK_SUCCESS,
        "HLSL Vulkan compute pipeline failed");
    VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commandPool.queueFamilyIndex = native.queueFamily;
    Check(vkCreateCommandPool(gpu.device, &commandPool, nullptr, &gpu.commandPool) == VK_SUCCESS, "HLSL command pool failed");
    VkCommandBufferAllocateInfo commandAllocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandAllocation.commandPool = gpu.commandPool; commandAllocation.commandBufferCount = 1;
    VkCommandBuffer command{};
    Check(vkAllocateCommandBuffers(gpu.device, &commandAllocation, &command) == VK_SUCCESS, "HLSL command allocation failed");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    Check(vkBeginCommandBuffer(command, &begin) == VK_SUCCESS, "HLSL begin failed");
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.layout, 0, 1, &set, 0, nullptr);
    struct Parameters { uint32_t count, candidates; float scale; uint32_t reserved; } parameters{count, bsdf ? 8192u : 4u, 2, 0};
    const uint32_t build[]{1,2,grid.slots,3457};
    vkCmdPushConstants(command, gpu.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(parameters),
        regir ? static_cast<const void*>(build) : &parameters);
    vkCmdDispatch(command, regir && !lookup ? (grid.slots+63)/64 : 1, 1, 1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    Check(vkEndCommandBuffer(command) == VK_SUCCESS, "HLSL end failed");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
    Check(vkQueueSubmit(native.graphicsQueue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
        vkQueueWaitIdle(native.graphicsQueue) == VK_SUCCESS, "HLSL execution failed");
    const auto* values = static_cast<const float*>(gpu.mapped);
    if (regir)
    {
        struct Proposal { uint32_t light; float weight; };
        const auto* output = reinterpret_cast<const Proposal*>(static_cast<char*>(gpu.mapped)+proposalOffset);
        if (lookup)
        {
            for (unsigned i=0;i<64;++i)
            {
                Check(output[64+i].light==1 && output[64+i].weight==17,"Central cell lookup failed");
                Check(output[128+i].light==1+i/32 && output[128+i].weight==2,"Outside-grid fallback failed");
                Check(output[192+i].weight==0,"Empty light list generated a proposal");
            }
            std::cout<<"PT_REGIR_LOOKUP center=64 outside=32+32 empty=0\n";
            return;
        }
        const auto& onion = grid.parameters.onionParams;
        const auto& outer = onion.layers[onion.numLayerGroups-1];
        Check(outer.outerRadius>=256.f && outer.outerRadius/outer.layerScale<256.f,"ReGIR coverage underflow or redundant layer");
        unsigned lowest=64,highest=0;
        double sum=0;
        for (unsigned cell=0;cell<grid.slots;cell+=64)
        {
            unsigned left=0;
            for (unsigned i=cell;i<cell+64;++i)
            {
                const auto p=output[i];
                Check((p.light==1 || p.light==2) && p.weight>0.f && std::isfinite(p.weight),"Invalid local proposal");
                if (!cell) Check(std::abs(p.weight-2.f)<1e-4f,"Asymmetric central cell");
                left+=p.light==1;
                sum+=p.weight;
            }
            lowest=std::min(lowest,left); highest=std::max(highest,left);
        }
        std::cout<<"PT_REGIR slots="<<grid.slots<<" bytes="<<grid.ProposalBytes()<<" radius="<<outer.outerRadius
            <<" leftMin="<<lowest<<" leftMax="<<highest<<" weighted="<<sum/grid.slots<<std::endl;
        Check(lowest<8 && highest>56 && std::abs(sum/grid.slots-2.)<.02,"ReGIR spatial preference or weighted energy failed");
        return;
    }
    if (bsdf)
    {
        float minimum = 1.0f, maximum = 0.0f;
        for (uint32_t i = 0; i < count; ++i)
        {
            Check(values[i * 4 + 3] == 0.0f, "BSDF produced invalid energy or inconsistent PDF");
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                const float energy = values[i * 4 + channel];
                minimum = std::min(minimum, energy); maximum = std::max(maximum, energy);
                if (!std::isfinite(energy) || energy < 0.0f || energy > 1.035f)
                    throw std::runtime_error("BSDF white furnace failed at case=" + std::to_string(i) +
                        " channel=" + std::to_string(channel) + " energy=" + std::to_string(energy));
            }
        }
        std::cout << "PATH_TRACING_BSDF_GPU_PASS cases=64 samples_per_case=8192 finite=all pdf=consistent furnace_min="
            << minimum << " furnace_max=" << maximum << '\n';
        return;
    }
    for (uint32_t i = 0; i < count; ++i)
        Check(std::abs(values[i * 4] - 20.0f) < 0.00001f && values[i * 4 + 1] == 4 &&
            values[i * 4 + 2] >= 0 && values[i * 4 + 2] < 4 && values[i * 4 + 3] == 1.25f,
            "RTXDI GPU energy, candidate count, selection or empty-reservoir contract failed");
    std::cout << "HLSL_PATH_TRACING_GPU_PASS dxc=spirv reflection=exact cooked=source_free reservoirs=64 energy=20 nrcPosition=1.25 empty=0\n";
}

ProgramBytes ReadPrograms()
{
    ProgramBytes result;
    for (const char* name : ProgramNames)
    {
        auto& manager = VansShaderManager::Get();
        auto* shader = manager.FindShader(name);
        const auto expectedStages = manager.FindShaderEntry(name)->kind == Vans::VansShaderProgramKind::Compute ? 1u : 2u;
        Check(shader && shader->m_ShaderModuleDataMap.size() == expectedStages, "Program lost a stage");
        for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
        {
            Check(module.m_ShaderModule && !module.m_ShaderSPIRVCode.empty(), "Native shader module missing");
            result[name][stage] = module.m_ShaderSPIRVCode;
        }
    }
    return result;
}
// 仅代替编辑器的帧安全调度；编译、依赖监听、cache 提交和 Vulkan 模块替换都走正式实现。
struct EditorPort final : Vans::EditorAPI::IShaderEditorAPI
{
    std::vector<std::string> programIds{ProgramNames.begin(), ProgramNames.end()};
    std::set<std::string> applied;
    std::string applyError;
    mutable std::size_t registryQueries = 0;
    std::uint64_t GetShaderProgramSourceRevision() const override
    { return VansShaderManager::Get().GetSourceRegistryRevision(); }
    std::vector<Vans::EditorAPI::ShaderProgramSourceSnapshot> QueryShaderProgramSources() const override
    {
        ++registryQueries;
        std::vector<Vans::EditorAPI::ShaderProgramSourceSnapshot> result;
        for (const auto& name : programIds)
        {
            auto* shader = VansShaderManager::Get().FindShader(name);
            if (!shader) continue;
            Vans::EditorAPI::ShaderProgramSourceSnapshot value;
            value.programId = name; value.sourceFolder = shader->GetShaderFolder();
            const auto& entry = *VansShaderManager::Get().FindShaderEntry(name);
            value.definitionPath = entry.definitionPath.string();
            if (entry.definition)
                value.publishedLayout = Vans::VansShaderAuthoringAssetStorage::EncodeLayout(*entry.definition, true);
            value.artifactRoot = shader->GetArtifactRoot().string();
            for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
                value.stages.push_back({module.m_ShaderType, module.m_ShaderTextResourceFileName, "main"});
            result.push_back(std::move(value));
        }
        return result;
    }
    bool ApplyShaderUpdatesAtRenderSafePoint(std::vector<Vans::EditorAPI::ShaderCandidatePackage> packages,
        std::string& error) override
    {
        VansShaderUpdate update;
        for (auto& package : packages)
            for (auto& stage : package.stages)
                update[package.programId][ResolveVulkanShaderStage(stage.stage)] = std::move(stage.spirv);
        const bool success = VansShaderManager::Get().ApplyCompiledShaders(update, error);
        applyError = error;
        if (success)
            for (const auto& package : packages) applied.insert(package.programId);
        return success;
    }
};

void CheckUndeclaredShadowReloadBoundary(VkDevice device, const fs::path& directory)
{
    fs::create_directories(directory);
    const auto vertex = directory / "Shadow.vert";
    const auto fragment = directory / "Shadow.frag";
    const auto write = [](const fs::path& path, std::string_view source)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream << source;
        stream.close();
        Check(static_cast<bool>(stream), "Cannot write undeclared Shadow reload source");
    };
    write(vertex, "#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,0.0,1.0);}\n");
    write(fragment, "#version 450\nvoid main(){}\n");
    VansShaderEntry entry;
    entry.name = "UndeclaredShadowReload";
    entry.assetGuid = "21000000-0000-4000-8000-000000000003";
    entry.relativePath = directory.generic_string();
    entry.artifactRoot = directory / "Artifacts";
    entry.colorAttachmentCount = 0;
    entry.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex.filename().string()},
        {VK_SHADER_STAGE_FRAGMENT_BIT, fragment.filename().string()}};
    // 未声明表面用途的内部程序不能获得网格实例或内置阴影位置资格。
    auto& manager = VansShaderManager::Get();
    std::string error;
    auto second = entry;
    second.name += "Second";
    second.assetGuid = "21000000-0000-4000-8000-000000000004";
    const bool installed = manager.InstallProjectShaderPrograms({entry, second}, device, true, error);
    Check(installed, error.c_str());
    auto* shader = manager.FindGraphicsShader(entry.name);
    Check(shader && manager.FindShaderEntry(entry.name)->materialPasses.empty(),
        "Undeclared Shadow fixture unexpectedly exports a material pass");
    VansMaterial material;
    material.SetPassShader(VansPass::SHADOW, shader);
    const auto binding = material.GetShadowPassBinding();
    Check(binding && binding->shader == shader && !binding->instancedDrawEligible && !binding->builtinShadowPosition,
        "Explicit undeclared Shadow binding was not published");
    VansMaterial alias;
    alias.SetPassShader(VansPass::PUNCTUAL_SHADOW,shader);
    Check(alias.GetPunctualShadowPassBinding()==binding,
        "Loaded shader did not own the canonical record shared by different materials and passes");
    const auto originalHash = shader->GetShaderBinaryHash();
    std::map<VkShaderStageFlagBits, VkShaderModule> originalModules;
    for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
        originalModules.emplace(stage, module.m_ShaderModule);
    Vans::VansShaderCompiler compiler;
    const auto compile = [&]
    {
        Vans::VansShaderCompileRequest request;
        request.programId = entry.name; request.sourceFolder = directory; request.artifactRoot = entry.artifactRoot;
        const bool resolved = Vans::VansShaderCompiler::ResolveProgramStages(directory,
            {vertex.filename(), fragment.filename()}, request.stages, error);
        Check(resolved, error.c_str());
        const auto result = compiler.Compile(compiler.CaptureInputs(request));
        Check(result.success, "Undeclared Shadow candidate did not compile");
        std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>> stages;
        for (const auto& stage : result.stages) stages.emplace(ResolveVulkanShaderStage(stage.stage), stage.spirv);
        return stages;
    };
    write(vertex, "#version 450\nlayout(push_constant) uniform CandidatePush{float offset;} candidatePush;\n"
        "void main(){gl_Position=vec4(candidatePush.offset,0.0,0.0,1.0);}\n");
    const auto incompatible = compile();
    Check(!manager.ApplyCompiledShaders({{entry.name, incompatible}}, error) &&
        error == entry.name + ": Shader interface differs from the active material pass" && shader->GetShaderBinaryHash() == originalHash,
        "Undeclared bound Shadow accepted an in-place push-constant ABI change");
    for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
        Check(originalModules.at(stage) == module.m_ShaderModule, "Rejected Shadow candidate replaced an active module");
    write(vertex, "#version 450\nvoid main(){gl_Position=vec4(0.25,0.0,0.0,1.0);}\n");
    const auto compatible = compile();
    Check(!manager.ApplyCompiledShaders({{entry.name, compatible}, {second.name, incompatible}}, error) &&
        error.find(second.name) == 0 && shader->GetShaderBinaryHash() == originalHash,
        "Invalid second program partially published a hot reload");
    for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
        Check(originalModules.at(stage) == module.m_ShaderModule, "Rejected batch retired a live module");
    Check(manager.ApplyCompiledShaders({{entry.name, compatible}}, error) && error.empty() &&
        shader->GetShaderBinaryHash() != originalHash && material.GetShadowPassBinding() == binding &&
        binding == alias.GetPunctualShadowPassBinding() && !binding->builtinShadowPosition &&
        !binding->instancedDrawEligible && shader->GetPushConstantSize() == 0,
        "Compatible shadow reload changed the declared eligibility or lost the shared binding");
    material.SetPassShader(VansPass::SHADOW,nullptr);
    alias.SetPassShader(VansPass::PUNCTUAL_SHADOW,nullptr);
    Check(binding->shader==shader && !binding->instancedDrawEligible,
        "Removing every material relation destroyed the shader-owned record");
    std::cout << "UNDECLARED_SHADOW_HOT_RELOAD_ABI_PASS no_exports push_rejected batch_rollback compatible_applied shader_owned_record position_unqualified record_retained\n";
}

void CheckProjectMaterialReloadRecovery(VkDevice device, const fs::path& directory)
{
    const auto sources = directory / "Shaders";
    fs::create_directories(sources);
    const auto vertex = sources / "Material.vert";
    const auto fragment = sources / "Material.frag";
    const auto dependency = sources / "Includes" / "Recovery.glsl";
    const auto write = [](const fs::path& path, std::string_view contents)
    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream << contents;
        stream.close();
        Check(static_cast<bool>(stream), "Cannot write isolated shader recovery source");
    };
    write(vertex, "#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,0.0,1.0);}\n");
    write(fragment, "#version 450\nlayout(location=0) out vec4 color;\nvoid main(){color=vec4(0.2);}\n");

    VansShaderEntry entry;
    entry.assetGuid = "21000000-0000-4000-8000-000000000001";
    entry.usage = "transparent";
    entry.name = entry.assetGuid + "/" + entry.usage;
    entry.relativePath = sources.generic_string();
    entry.artifactRoot = directory / "Artifacts";
    entry.materialPasses = {"transparent"};
    entry.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex.filename().string()},
        {VK_SHADER_STAGE_FRAGMENT_BIT, fragment.filename().string()}};
    auto& manager = VansShaderManager::Get();
    std::string error;
    auto second = entry;
    second.name += "Second";
    second.assetGuid = "21000000-0000-4000-8000-000000000004";
    const bool installed = manager.InstallProjectShaderPrograms({entry, second}, device, true, error);
    Check(installed, error.c_str());
    auto* shader = manager.FindShader(entry.name);
    Check(shader != nullptr, "Recovery material program did not load");
    const auto original = shader->GetShaderBinaryHash();
    EditorPort port;
    port.programIds = {entry.name};
    Vans::VansEditorShaderHotReloadController controller;
    controller.Initialize(port);
    const auto waitFor = [&](const auto& condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!condition() && std::chrono::steady_clock::now() < deadline)
        {
            Vans::VansEventBus::Get().Flush(Vans::VansEventLane::Editor);
            controller.TickAndApply(port);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    };

    fs::create_directories(dependency.parent_path());
    write(dependency, "layout(set=0,binding=0) uniform sampler2D recoveryTexture;\n"
        "float recoveryFactor(){return texture(recoveryTexture,vec2(0.5)).r;}\n");
    write(fragment, "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
        "#include \"Includes/Recovery.glsl\"\nlayout(location=0) out vec4 color;\n"
        "void main(){color=vec4(recoveryFactor());}\n");
    waitFor([&] { return !port.applyError.empty() || !port.applied.empty(); });
    Check(port.applyError == entry.name + ": Shader interface differs from the active material pass" &&
        port.applied.empty() && shader->GetShaderBinaryHash() == original,
        "Incompatible project material candidate replaced the live program");

    write(dependency, "float recoveryFactor(){return 0.75;}\n");
    waitFor([&] { return !port.applied.empty(); });
    Check(port.applied.count(entry.name) == 1 && port.applyError.empty() &&
        shader->GetShaderBinaryHash() != original,
        "Fixing only the rejected candidate's new include did not reload the material");
    std::cout << "EDITOR_MATERIAL_HOT_RELOAD_RECOVERY_PASS interface_rejected active_preserved include_retry\n";
    controller.Shutdown();

    auto changed = entry;
    changed.cullMode = VK_CULL_MODE_FRONT_AND_BACK;
    const auto revision = manager.GetSourceRegistryRevision();
    std::vector<VansShaderEntry> changes;
    Check(!ValidateRegisteredSceneShaderPrograms({changed}, manager, error) &&
        ValidateRegisteredSceneShaderPrograms({changed}, manager, error, &changes) &&
        changes.size() == 1,
        "Only a scene reload may stage a changed definition for the same Shader asset");
    auto unrelated = changed;
    unrelated.assetGuid = "21000000-0000-4000-8000-000000000002";
    Check(!ValidateRegisteredSceneShaderPrograms({unrelated}, manager, error, &changes),
        "Scene reload accepted a different asset under the active program name");

    auto missingStage = changed;
    missingStage.explicitStageFiles[VK_SHADER_STAGE_FRAGMENT_BIT] = "Missing.frag";
    std::vector<VansPreparedProjectShaderReplacement> replacements;
    const auto activeBinary = shader->GetShaderBinaryHash();
    Check(!manager.PrepareProjectShaderReplacements({missingStage}, device, replacements, error) &&
        replacements.empty() && manager.GetSourceRegistryRevision() == revision &&
        manager.FindShader(entry.name) == shader && shader->GetShaderBinaryHash() == activeBinary,
        "Shader definition preparation replaced the active program after loading failed");
    Check(manager.PrepareProjectShaderReplacements({changed}, device, replacements, error) &&
        replacements.size() == 1 && manager.FindShader(entry.name) == shader &&
        manager.FindShaderEntry(entry.name)->cullMode == entry.cullMode,
        "Preparing a shader definition changed the live render state before commit");
    manager.CommitProjectShaderReplacementsAtIdle(replacements);
    Check(replacements.empty() && manager.GetSourceRegistryRevision() == revision + 1 &&
        manager.FindShader(entry.name)->GetPipelineProgramDesc().graphicsState.cullMode == changed.cullMode,
        "Published Shader did not use the new pipeline configuration");

    auto capture = changed;
    capture.usage = "transparencyCapture";
    capture.materialPasses = {capture.usage};
    capture.name = capture.assetGuid + "/" + capture.usage;
    Check(ValidateRegisteredSceneShaderPrograms({capture}, manager, error, &changes) && changes.empty() &&
        manager.InstallProjectShaderPrograms({capture}, device, true, error), "Cannot install sibling usage");
    Check(manager.FindProjectShaderEntry(entry.assetGuid, entry.usage) &&
        manager.FindProjectShaderEntry(capture.assetGuid, capture.usage) &&
        manager.FindShader(entry.name) != manager.FindShader(capture.name) &&
        !manager.FindProjectShaderEntry(entry.assetGuid,"Unknown"),
        "Two usages of the same asset must have independent identities");
    std::cout << "EDITOR_PROJECT_SHADER_CONFIG_RELOAD_PASS same_asset stage_failure state_commit separate_usages collision\n";
}
}

static bool CheckPathTracingCompiler(const std::string& program)
{
    try
    {
        TemporarySources temporary;
        Vans::VansShaderCompileRequest request;
        request.programId = "PathTracing/"+program;
        if (program.rfind("Visible",0)==0) request.programId += VansGraphics::PTFrontProgramSuffix;
        request.sourceFolder = fs::current_path() / "EngineAssets/Shaders/PathTracing";
        request.artifactRoot = temporary.path;
        VansGraphics::AddShaderIncludeRoots(request, request.sourceFolder.parent_path());
        std::string error;
        if (!Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder,
                {program+".comp.hlsl"}, request.stages, error))
            throw std::runtime_error(error);
        // Compile from source. A last-known-good artifact would hide an incompatible DXC.
        const Vans::VansShaderCompiler compiler;
        const auto snapshot = compiler.CaptureInputs(request);
        std::cout << "PT compiler " << program << " " << snapshot.CompilerFingerprint() << '\n';
        const auto result = compiler.Compile(snapshot);
        for (const auto& message : result.diagnostics) std::cerr << message << '\n';
        Check(result.success && result.stages.size() == 1, "PT HLSL compilation failed");
        const auto& words = result.stages.front().spirv;
        const spirv_cross::Compiler reflection(words);
        Check(reflection.get_execution_model() == spv::ExecutionModelGLCompute &&
            !reflection.get_shader_resources().acceleration_structures.empty(), "Invalid PT compute program");
        const auto& capabilities = reflection.get_declared_capabilities();
        Check(std::find(capabilities.begin(), capabilities.end(), spv::CapabilityStorageBufferArrayNonUniformIndexing)
            != capabilities.end(), "Missing PT non-uniform storage buffer capability");
        Check(std::find(capabilities.begin(), capabilities.end(), spv::CapabilitySampledImageArrayNonUniformIndexing)
            != capabilities.end(), "Missing PT non-uniform sampled image capability");

        // DXC can decorate the index alone. The pointer used by OpLoad must carry NonUniform.
        // Set 0 contains the vertex/index streams, material textures/samplers and light cookies/samplers.
        const std::set<unsigned> descriptorArrays{3, 4, 6, 7, 24, 25};
        std::set<unsigned> checkedBindings;
        unsigned maxAtomics = 0;
        for (std::size_t offset = 5; offset < words.size();)
        {
            const unsigned count = words[offset] >> 16;
            Check(count && count <= words.size() - offset, "Malformed PT SPIR-V instruction");
            const unsigned op = words[offset] & 0xffffu;
            if (op == spv::OpAtomicUMax) ++maxAtomics;
            if ((op == spv::OpAccessChain || op == spv::OpInBoundsAccessChain) && count >= 5)
            {
                const auto resource = words[offset+3];
                if (reflection.has_decoration(resource, spv::DecorationBinding) &&
                    reflection.get_decoration(resource, spv::DecorationDescriptorSet) == 0)
                {
                    const auto binding = reflection.get_decoration(resource, spv::DecorationBinding);
                    if (descriptorArrays.count(binding))
                    {
                        Check(reflection.has_decoration(words[offset+2], spv::DecorationNonUniform),
                            "PT descriptor array pointer lost NonUniform");
                        checkedBindings.insert(binding);
                    }
                }
            }
            offset += count;
        }
        Check(checkedBindings == descriptorArrays, "Missing PT descriptor array access");
        if (program.rfind("Visible",0)==0 || program.rfind("CameraVolume",0)==0)
        {
            if (program.rfind("VisibleCameraVolume",0)==0)
                Check(maxAtomics==1, "Expected one camera depth limit atomic per hit");
            const auto resources = reflection.get_shader_resources();
            Check(std::any_of(resources.storage_buffers.begin(),resources.storage_buffers.end(),
                [&](const auto& buffer) {
                    return reflection.get_decoration(buffer.id,spv::DecorationDescriptorSet)==0 &&
                        reflection.get_decoration(buffer.id,spv::DecorationBinding)==56;
                }), "Missing PT camera volume storage");
        }
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return false;
    }
}

// PT 的帧图不生成遮挡金字塔。推送常量不能替代对静态资源接口的检查。
static bool CheckVegetationCullCompiler(const std::string& program, unsigned depthBinding)
{
    try
    {
        TemporarySources temporary;
        const Vans::VansShaderCompiler compiler;
        for (bool noDepth : {false, true})
        {
            Vans::VansShaderCompileRequest request;
            request.programId = program + (noDepth ? "NoHiZ" : "");
            request.sourceFolder = fs::current_path() / "EngineAssets/Shaders" / program;
            request.artifactRoot = temporary.path;
            VansGraphics::AddShaderIncludeRoots(request, request.sourceFolder.parent_path());
            std::string error;
            if (!Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder,
                    {program+".comp"}, request.stages, error))
                throw std::runtime_error(error);
            const auto result = compiler.Compile(compiler.CaptureInputs(request));
            for (const auto& message : result.diagnostics) std::cerr << message << '\n';
            Check(result.success && result.stages.size() == 1, "Vegetation culling compilation failed");
            const spirv_cross::Compiler reflection(result.stages.front().spirv);
            const auto resources = reflection.get_shader_resources();
            const bool localGrass = noDepth && program == "GrassCull";
            Check(!resources.storage_buffers.empty() && resources.uniform_buffers.empty() == localGrass,
                "Unexpected vegetation visibility or camera bindings");
            if (program == "GrassCull")
            {
                std::set<unsigned> bindings;
                for (const auto& buffer : resources.storage_buffers)
                {
                    Check(reflection.get_decoration(buffer.id,spv::DecorationDescriptorSet) == (localGrass ? 0u : 1u),
                        "Grass cull descriptor set does not match dispatch");
                    bindings.insert(reflection.get_decoration(buffer.id,spv::DecorationBinding));
                }
                Check(bindings == std::set<unsigned>{0,1,2,3,6} && resources.push_constant_buffers.size()==1,
                    "Grass cull local buffer layout mismatch");
                const auto& push = reflection.get_type(resources.push_constant_buffers.front().base_type_id);
                Check(reflection.get_declared_struct_size(push) == (localGrass ? 128u : 52u),
                    "Grass cull push constant size mismatch");
                if (localGrass)
                    Check(push.member_types.size()==15 && reflection.type_struct_member_offset(push,13)==56 &&
                        reflection.type_struct_member_offset(push,14)==64 &&
                        reflection.type_struct_member_matrix_stride(push,14)==16,
                        "Grass cull camera push constant offsets mismatch");
            }
            Check(resources.sampled_images.size() == (noDepth ? 0u : 1u) &&
                resources.separate_images.empty() && resources.storage_images.empty(),
                "Unexpected vegetation depth dependency");
            if (!noDepth)
            {
                const auto image = resources.sampled_images.front().id;
                Check(reflection.get_decoration(image,spv::DecorationDescriptorSet)==1 &&
                    reflection.get_decoration(image,spv::DecorationBinding)==depthBinding,
                    "Vegetation depth image binding mismatch");
            }
        }
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << program << " " << error.what() << '\n';
        return false;
    }
}

static bool CheckStaticGrassCompiler()
{
    try
    {
        TemporarySources temporary;
        const Vans::VansShaderCompiler compiler;
        Vans::VansShaderCompileRequest request;
        request.programId = "PathTracing/Grass";
        request.sourceFolder = fs::current_path() / "EngineAssets/Shaders/PathTracing";
        request.artifactRoot = temporary.path;
        VansGraphics::AddShaderIncludeRoots(request, request.sourceFolder.parent_path());
        std::string error;
        if (!Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder, {"Grass.comp"}, request.stages, error))
            throw std::runtime_error(error);
        const auto result = compiler.Compile(compiler.CaptureInputs(request));
        for (const auto& message : result.diagnostics) std::cerr << message << '\n';
        Check(result.success && result.stages.size() == 1, "Static PT grass compilation failed");
        const spirv_cross::Compiler reflection(result.stages.front().spirv);
        const auto resources = reflection.get_shader_resources();
        Check(resources.push_constant_buffers.size() == 1 && reflection.get_declared_struct_size(
            reflection.get_type(resources.push_constant_buffers.front().base_type_id)) == 24, "Static grass range mismatch");
        std::set<unsigned> slots;
        for (const auto& buffer : resources.storage_buffers)
        {
            Check(reflection.get_decoration(buffer.id,spv::DecorationDescriptorSet)==0, "Unexpected grass storage set");
            slots.insert(reflection.get_decoration(buffer.id,spv::DecorationBinding));
        }
        Check(resources.storage_buffers.size()==6 && slots==std::set<unsigned>{0,2,3,4,5,6} &&
            resources.uniform_buffers.size()==1 &&
            reflection.get_decoration(resources.uniform_buffers.front().id,spv::DecorationDescriptorSet)==0 &&
            reflection.get_decoration(resources.uniform_buffers.front().id,spv::DecorationBinding)==1,
            "PT static grass must use remap, scatter, placements, source and output geometry only");
        std::cout << "PT_STATIC_GRASS bindings=7 push=24\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return false;
    }
}

bool TestPathTracingCompilerContract()
{
    using namespace VansGraphics;
    VansPathTracingConfig config;
    config.mode = VansRenderMode::PathTracing;
    auto target = VansWindowsShaderTarget;
    target.packagePathTracing = &config;
    for (bool preview : {false, true})
        for (bool cloth : {false, true})
            for (auto denoiser : {VansPathDenoiser::DLSSRR, VansPathDenoiser::Off, VansPathDenoiser::DLSSRR})
            {
                target.debugPreviews = preview;
                target.lightingFeatures.cloth = cloth;
                config.realtime.denoiser = denoiser;
                std::set<std::string> programs;
                VisitBuiltInShaderPrograms(target, VansBuiltInShaderSet::Package,
                    [&](VansShaderEntry&& entry) { programs.insert(entry.name); });
                for (const std::string prefix : {"PathTracing/VisibleCameraVolume", "PathTracing/VisibleRealtime"})
                    if (bool(programs.count(prefix + PTFrontProgramSuffix)) != config.RequestsRR() ||
                        bool(programs.count(prefix + "Cloth" + PTFrontProgramSuffix)) != (config.RequestsRR() && cloth))
                        return false;
            }
    return CheckStaticGrassCompiler() &&
        CheckVegetationCullCompiler("GrassCull",5) &&
        CheckVegetationCullCompiler("TreeCull",4) &&
        CheckPathTracingCompiler("RealtimeCloth") &&
        CheckPathTracingCompiler("CameraVolumeCloth") &&
        CheckPathTracingCompiler("VisibleCameraVolume") &&
        CheckPathTracingCompiler("VisibleRealtime") &&
        CheckPathTracingCompiler("VisibleCameraVolumeCloth") &&
        CheckPathTracingCompiler("VisibleRealtimeCloth");
}

bool TestShaderStageSharingContract()
{
    try
    {
        validationErrors = 0;
        TemporarySources temporary;
        NativeDevice native; native.Initialize();
        for (auto program : {"Resampling","BSDF","ReGIR","ReGIRLookup"}) CheckHlslPathTracing(native,temporary.path,program);
        auto& manager = VansShaderManager::Get(); RegisterEngineShaders(VansWindowsShaderTarget);
        const auto engine = fs::current_path();
        std::vector<VansShaderEntry> surfaces;
        Check(CollectBuiltInSurfacePrograms(temporary.path / "CanonicalCache", surfaces), "Failed to select surface programs");
        for (auto& entry : surfaces)
        {
            if (entry.name != SkinPass && entry.name != SubsurfacePass) continue;
            entry.relativePath = fs::relative(entry.relativePath, engine).generic_string();
            for (auto& stage : entry.explicitStageFiles)
                stage.second = fs::relative(stage.second, engine / entry.relativePath).generic_string();
            entry.artifactRoot.clear();
            manager.RegisterShader(std::move(entry));
        }
        std::vector<VansShaderEntry> entries;
        for (const char* name : ProgramNames)
        {
            auto* entry = manager.FindShaderEntry(name);
            Check(entry != nullptr, name);
            entries.push_back(*entry);
        }
        manager.Clear();
        const auto sources = temporary.path / "Source";
        const auto cache = temporary.path / "Cache";
        // Freeze the real authoring loader's canonical stage bytes before checking cook selection.
        for (const auto& entry : entries) manager.RegisterShader(entry);
        Check(manager.LoadAll(engine.generic_string() + "/", temporary.path / "CanonicalCache", native.device),
            "Canonical authoring load failed");
        {
            const auto lightingEntry = MakeGIOffscreenLightingShaderEntry(false);
            const auto worldLightingEntry = MakeGIOffscreenLightingShaderEntry(true);
            auto lighting = manager.LoadBuiltInComputeInstance(lightingEntry, native.device);
            auto worldLighting = manager.LoadBuiltInComputeInstance(worldLightingEntry, native.device);
            Check(lighting && worldLighting &&
                lighting->GetPipelineProgramDesc().name == "GIOffscreenLighting" &&
                worldLighting->GetPipelineProgramDesc().name == "GIOffscreenWorldLighting" &&
                lighting->GetShaderBinaryHash() != worldLighting->GetShaderBinaryHash(),
                "Offscreen lighting variants shared the same program or compiled artifact");
            Check(!manager.FindShaderEntry(lightingEntry.name) && !manager.FindShaderEntry(worldLightingEntry.name),
                "Offscreen lighting instance escaped its bake scope");
        }
        const auto canonical = ReadPrograms();
        manager.Clear();
        std::cout << "SHADER_CANONICAL_BASELINE_PASS programs=" << ProgramNames.size() << '\n';
        Vans::VansShaderCompiler compiler;
        std::unordered_map<std::string, std::set<fs::path>> expectedCookInputs;
        for (auto& entry : entries)
        {
            const bool compute = entry.kind == Vans::VansShaderProgramKind::Compute;
            const bool probe = entry.name == "ReflectionProbeCapture" || entry.name == "ClothProbeCapture";
            const auto expectedCull = entry.name == "ClothProbeCapture" ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            Check(compute || (entry.depthTest && entry.depthWrite && entry.depthCompareOp == VK_COMPARE_OP_LESS_OR_EQUAL &&
                entry.cullMode == expectedCull && entry.colorAttachmentCount == (probe ? 1u : VansGBufferColorAttachmentCount) && !entry.enableAlphaBlend),
                "Registered graphics state changed");
            Check(!probe || (entry.frontFace == VK_FRONT_FACE_CLOCKWISE && entry.pushConstantSize == sizeof(float) * 28),
                "Probe capture raster or push constant contract changed");
            const size_t expectedComputePush = entry.name == "SSGIUniformProbeSurface" ? sizeof(float) : 0;
            Check(!compute || entry.pushConstantSize == expectedComputePush, "Compute push constant contract changed");
            Vans::VansShaderCompileRequest request;
            request.programId = entry.name; request.sourceFolder = engine / entry.relativePath;
            request.definitionPath = entry.definitionPath;
            request.includeRoots.push_back(engine / "EngineAssets/Shaders");
            std::vector<fs::path> stageFiles;
            for (const auto& stage : entry.explicitStageFiles) stageFiles.emplace_back(stage.second);
            std::string stageError;
            Check(Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder, stageFiles, request.stages, stageError),
                stageError.c_str());
            Check(request.stages.size() == (compute ? 1u : 2u), "Unexpected registered stage count");
            if (entry.name == "SSGIProbeCache")
            {
                Check(request.stages.front().sourcePath.filename() == "SSGIProbeCache.comp",
                    "Cook selected a sibling instead of the canonical SSGI cache source");
                std::vector<Vans::VansShaderStageCompileSource> rejected;
                Check(!Vans::VansShaderCompiler::ResolveProgramStages(request.sourceFolder,
                    {"SSGIProbeCache.comp", "SSGIUniformProbeSurface.comp"}, rejected, stageError) && rejected.empty(),
                    "One shader program accepted two compute stages");
            }
            const auto dependencies = compiler.ScanDependencies(request);
            Check(dependencies.unresolvedDependencies.empty(), "Source dependency unresolved");
            auto files = dependencies.resolvedDependencies;
            for (const auto& stage : request.stages) files.push_back(stage.sourcePath);
            for (const auto& source : files)
            {
                const auto relative = fs::relative(source, engine);
                Check(!relative.empty() && *relative.begin() != "..", "Dependency escaped engine root");
                const auto destination = sources / relative;
                fs::create_directories(destination.parent_path());
                fs::copy_file(source, destination, fs::copy_options::overwrite_existing);
                expectedCookInputs[entry.name].insert(fs::weakly_canonical(destination));
            }
            if (!entry.definitionPath.empty())
                entry.definitionPath = sources / fs::relative(entry.definitionPath, engine);
            manager.RegisterShader(entry);
        }
        using Clock = std::chrono::steady_clock;
        using Milliseconds = std::chrono::duration<double, std::milli>;
        const auto loadStart = Clock::now();
        Check(manager.LoadAll(sources.generic_string() + "/", cache, native.device), "Registered shader load failed");
        const auto loadMs = Milliseconds(Clock::now() - loadStart).count();
        double reloadMs = 0;
        const auto original = ReadPrograms();
        Check(original == canonical, "Cook source selection changed canonical authoring stage bytes");
        Check(original.at("ReflectionProbeCapture").at(VK_SHADER_STAGE_VERTEX_BIT) ==
            original.at("ClothProbeCapture").at(VK_SHADER_STAGE_VERTEX_BIT), "Probe capture vertex programs differ");
        Check(original.at("ReflectionProbeCapture").at(VK_SHADER_STAGE_FRAGMENT_BIT) !=
            original.at("ClothProbeCapture").at(VK_SHADER_STAGE_FRAGMENT_BIT), "Probe material fragment programs were merged");
        Check(original.at(SkinPass).at(VK_SHADER_STAGE_VERTEX_BIT) == original.at(SubsurfacePass).at(VK_SHADER_STAGE_VERTEX_BIT), "Surface vertex programs differ");
        Check(original.at(SkinPass).at(VK_SHADER_STAGE_FRAGMENT_BIT) != original.at(SubsurfacePass).at(VK_SHADER_STAGE_FRAGMENT_BIT), "Material fragment programs were merged");
        Check(original.at("SSGIProbeCache").at(VK_SHADER_STAGE_COMPUTE_BIT) !=
            original.at("SSGIUniformProbeSurface").at(VK_SHADER_STAGE_COMPUTE_BIT), "SSGI sibling stages were merged");
        auto& artifactCache = Vans::VansShaderArtifactCache::Get();
        const auto prepareCook = [&](const VansShaderEntry& entry)
        {
            std::vector<fs::path> files;
            for (const auto& stage : entry.explicitStageFiles)
                files.emplace_back(stage.second);
            std::string error;
            Vans::VansShaderArtifactSelection selection;
            std::vector<fs::path> sourceInputs;
            const bool ready = PrepareShaderProgramForCook(entry.name, sources / entry.relativePath, files,
                sources / "EngineAssets/Shaders", cache, selection, error, &sourceInputs, {}, entry.definitionPath);
            Check(ready, error.c_str());
            std::set<fs::path> actual;
            for (const auto& source : sourceInputs)
                actual.insert(fs::weakly_canonical(source));
            Check(actual == expectedCookInputs.at(entry.name), "Cook did not return its exact stage and include inputs");
            return selection;
        };
        std::vector<Vans::VansShaderArtifactSelection> frozenCook;
        for (const auto& entry : entries) frozenCook.push_back(prepareCook(entry));

        EditorPort port;
        std::set<fs::path> sharedSources;
        for (const auto& program : port.QueryShaderProgramSources()) for (const auto& stage : program.stages)
            if (stage.stage != "frag") sharedSources.insert(fs::weakly_canonical(stage.sourcePath));
        {
            Vans::VansEditorShaderHotReloadController controller; controller.Initialize(port);
            const auto initialQueries = port.registryQueries;
            for (int frame = 0; frame < 100; ++frame) controller.TickAndApply(port);
            Check(port.registryQueries == initialQueries, "Unchanged Shader registry was enumerated every frame");
            const auto beforeDuplicate = manager.GetSourceRegistryRevision();
            manager.RegisterShader(entries.front());
            Check(manager.GetSourceRegistryRevision() == beforeDuplicate, "Ignored duplicate changed the source registry revision");
            manager.RegisterComputeShader("RegistryRevisionContract", entries.back().relativePath);
            controller.TickAndApply(port);
            Check(port.registryQueries == initialQueries + 1, "Changed Shader registry did not refresh exactly once");
            for (const auto& path : sharedSources)
            {
                const auto relative = fs::relative(path, sources);
                Check(!relative.empty() && *relative.begin() != "..", "Hot reload test must stay in the isolated copy");
                std::ofstream stream(path, std::ios::app); stream << "\n// shader stage contract reload\n"; }
            const auto reloadStart = Clock::now();
            const auto deadline = reloadStart + std::chrono::seconds(20);
            while (port.applied.size() != ProgramNames.size() && std::chrono::steady_clock::now() < deadline)
            {
                Vans::VansEventBus::Get().Flush(Vans::VansEventLane::Editor);
                controller.TickAndApply(port);
                if (port.applied.size() != ProgramNames.size())
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            reloadMs = Milliseconds(Clock::now() - reloadStart).count();
            controller.Shutdown();
        }
        Check(port.applied == std::set<std::string>(ProgramNames.begin(), ProgramNames.end()), "Shared source edit did not reload all programs");
        Check(ReadPrograms() == original, "Comment-only reload changed shader bytes");
        CheckProjectMaterialReloadRecovery(native.device, temporary.path / "MaterialRecovery");
        CheckUndeclaredShadowReloadBoundary(native.device, temporary.path / "UndeclaredShadow");
        std::string error;
        const auto cooked = temporary.path / "Cooked";
        for (std::size_t i = 0; i < entries.size(); ++i)
            Check(prepareCook(entries[i]).artifactKey != frozenCook[i].artifactKey,
                "A shared-source edit did not change the current selection");
        const bool exported = artifactCache.ExportCookedArtifacts(frozenCook, cooked, error);
        Check(exported, error.c_str());
        manager.Clear();
        fs::remove_all(sources);
        Check(!fs::exists(sources), "Source removal failed");
        Check(Vans::VansShaderArtifactCache::ConfigureCookedRuntime(cooked), "Failed to read cooked shader manifest");
        const auto compiles = artifactCache.GetStats().compiles;
        for (const auto& selection : frozenCook)
        {
            Vans::VansShaderCompileRequest request;
            request.programId = selection.programId;
            request.artifactRoot = cache;
            const auto packaged = artifactCache.LoadCooked(request);
            Check(packaged.success && packaged.artifactRoot == fs::weakly_canonical(cooked) &&
                packaged.artifactKey == selection.artifactKey && packaged.binaryHash == selection.binaryHash,
                "Cook export did not preserve the frozen selection after hot reload");
        }
        for (const auto& entry : entries) manager.RegisterShader(entry);
        Check(manager.LoadAll(sources.generic_string() + "/", temporary.path / "UnusedCache", native.device),
            "Source-free cooked program load failed");
        Check(ReadPrograms() == original && Vans::VansShaderArtifactCache::Get().GetStats().compiles == compiles,
            "Cooked load changed stage bytes or invoked compiler");
        const auto beforeRelease = manager.GetSourceRegistryRevision();
        manager.ReleaseLoadedShaderAssets();
        Check(manager.GetSourceRegistryRevision() > beforeRelease && port.QueryShaderProgramSources().empty(),
            "Releasing Shader sources did not publish an empty changed registry");
        manager.Clear();
        Check(validationErrors == 0, "Shader lifecycle produced Vulkan validation errors");
        std::size_t nativeStages = 0;
        for (const auto& program : original) nativeStages += program.second.size();
        std::cout << "SHADER_STAGE_CONTRACT_PASS programs=" << ProgramNames.size()
            << " sharedSources=" << sharedSources.size() << " nativeStages=" << nativeStages
            << " coldLoadMs=" << loadMs << " reloadMs=" << reloadMs
            << " reloadPrograms=" << port.applied.size() << " cookedWithoutSources=" << frozenCook.size()
            << " canonicalBytes=exact validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    { std::cerr << "SHADER_STAGE_CONTRACT_FAIL: " << error.what() << '\n'; return false; }
}
