#include "../EngineCore/RenderCore/VansGBufferLayout.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../EngineCore/EditorCore/ShaderHotReload/VansEditorShaderHotReloadController.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>

namespace
{
using namespace VansGraphics;
namespace fs = std::filesystem;
constexpr std::array<const char*, 8> ProgramNames{
    "Skin", "Subsurface", "HIZSeed", "OcclusionHIZSeed", "ReflectionProbeCapture", "ClothProbeCapture",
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
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; create.pNext = &debug;
        create.pApplicationInfo = &app; create.enabledLayerCount = 1; create.ppEnabledLayerNames = &layer;
        create.enabledExtensionCount = 1; create.ppEnabledExtensionNames = &extension;
        Check(vkCreateInstance(&create, nullptr, &instance) == VK_SUCCESS && LoadVulkanInstanceLevelFunctions(instance), "Vulkan instance failed");
        auto makeMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        Check(makeMessenger && destroyMessenger && makeMessenger(instance, &debug, nullptr, &messenger) == VK_SUCCESS, "Validation messenger failed");
        uint32_t count = 0; Check(vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count, "No GPU");
        std::vector<VkPhysicalDevice> devices(count);
        Check(vkEnumeratePhysicalDevices(instance, &count, devices.data()) == VK_SUCCESS, "GPU enumeration failed");
        const auto physical = devices.front();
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
ProgramBytes ReadPrograms()
{
    ProgramBytes result;
    for (const char* name : ProgramNames)
    {
        auto& manager = VansShaderManager::Get();
        auto* shader = manager.FindShader(name);
        const auto expectedStages = manager.FindShaderEntry(name)->kind == VansManagedShaderKind::Compute ? 1u : 2u;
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
    std::set<std::string> applied;
    mutable std::size_t registryQueries = 0;
    std::uint64_t GetShaderProgramSourceRevision() const override
    { return VansShaderManager::Get().GetSourceRegistryRevision(); }
    std::vector<Vans::EditorAPI::ShaderProgramSourceSnapshot> QueryShaderProgramSources() const override
    {
        ++registryQueries;
        std::vector<Vans::EditorAPI::ShaderProgramSourceSnapshot> result;
        for (const char* name : ProgramNames)
        {
            auto* shader = VansShaderManager::Get().FindShader(name);
            if (!shader) continue;
            Vans::EditorAPI::ShaderProgramSourceSnapshot value;
            value.programId = name; value.sourceFolder = shader->GetShaderFolder();
            value.artifactRoot = shader->GetArtifactRoot().string();
            for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
                value.stages.push_back({module.m_ShaderType, module.m_ShaderTextResourceFileName, "main"});
            result.push_back(std::move(value));
        }
        return result;
    }
    Vans::EditorAPI::ShaderCandidateApplyResult ApplyShaderCandidateAtRenderSafePoint(
        const Vans::EditorAPI::ShaderCandidatePackage& package) override
    {
        std::map<VkShaderStageFlagBits, std::vector<uint32_t>> stages;
        for (const auto& stage : package.stages) stages[m_ShaderTypeMap.at(stage.stage)] = stage.spirv;
        Vans::EditorAPI::ShaderCandidateApplyResult result;
        result.programId = package.programId; result.sourceRevision = package.sourceRevision;
        result.applied = VansShaderManager::Get().ApplyCompiledShaderCandidate(package.programId, stages, result.error);
        if (result.applied) applied.insert(package.programId);
        return result;
    }
};
}

bool TestShaderStageSharingContract()
{
    try
    {
        validationErrors = 0;
        TemporarySources temporary;
        NativeDevice native; native.Initialize();
        auto& manager = VansShaderManager::Get(); RegisterEngineShaders();
        std::vector<VansShaderEntry> entries;
        for (const char* name : ProgramNames) entries.push_back(*manager.FindShaderEntry(name));
        manager.Clear();
        const auto engine = fs::current_path();
        const auto sources = temporary.path / "Source";
        const auto cache = temporary.path / "Cache";
        // Freeze the real authoring loader's canonical stage bytes before checking cook selection.
        for (const auto& entry : entries) manager.RegisterShader(entry);
        Check(manager.LoadAll(engine.generic_string() + "/", temporary.path / "CanonicalCache", native.device),
            "Canonical authoring load failed");
        const auto canonical = ReadPrograms();
        manager.Clear();
        std::cout << "SHADER_CANONICAL_BASELINE_PASS programs=" << ProgramNames.size() << '\n';
        Vans::VansShaderCompiler compiler;
        for (const auto& entry : entries)
        {
            const bool compute = entry.kind == VansManagedShaderKind::Compute;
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
            }
            manager.RegisterShader(entry);
        }
        Check(manager.LoadAll(sources.generic_string() + "/", cache, native.device), "Registered shader load failed");
        const auto original = ReadPrograms();
        Check(original == canonical, "Cook source selection changed canonical authoring stage bytes");
        Check(original.at("ReflectionProbeCapture").at(VK_SHADER_STAGE_VERTEX_BIT) ==
            original.at("ClothProbeCapture").at(VK_SHADER_STAGE_VERTEX_BIT), "Probe capture vertex programs differ");
        Check(original.at("ReflectionProbeCapture").at(VK_SHADER_STAGE_FRAGMENT_BIT) !=
            original.at("ClothProbeCapture").at(VK_SHADER_STAGE_FRAGMENT_BIT), "Probe material fragment programs were merged");
        Check(original.at("Skin").at(VK_SHADER_STAGE_VERTEX_BIT) == original.at("Subsurface").at(VK_SHADER_STAGE_VERTEX_BIT), "Surface vertex programs differ");
        Check(original.at("Skin").at(VK_SHADER_STAGE_FRAGMENT_BIT) != original.at("Subsurface").at(VK_SHADER_STAGE_FRAGMENT_BIT), "Material fragment programs were merged");
        Check(original.at("HIZSeed").at(VK_SHADER_STAGE_COMPUTE_BIT) == original.at("OcclusionHIZSeed").at(VK_SHADER_STAGE_COMPUTE_BIT), "HiZ seed programs differ");
        Check(original.at("SSGIProbeCache").at(VK_SHADER_STAGE_COMPUTE_BIT) !=
            original.at("SSGIUniformProbeSurface").at(VK_SHADER_STAGE_COMPUTE_BIT), "SSGI sibling stages were merged");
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
            for (const auto& path : sharedSources) { std::ofstream stream(path, std::ios::app); stream << "\n// shader stage contract reload\n"; }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (port.applied.size() != ProgramNames.size() && std::chrono::steady_clock::now() < deadline)
            {
                Vans::VansEventBus::Get().Flush(Vans::VansEventLane::Editor);
                controller.TickAndApply(port);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            controller.Shutdown();
        }
        Check(port.applied == std::set<std::string>(ProgramNames.begin(), ProgramNames.end()), "Shared source edit did not reload all programs");
        Check(ReadPrograms() == original, "Comment-only reload changed shader bytes");
        std::string error;
        const auto cooked = temporary.path / "Cooked";
        Check(manager.ExportCookedShaderArtifacts(cooked.string(), error), error.c_str());
        manager.Clear();
        fs::remove_all(sources);
        Check(!fs::exists(sources), "Source removal failed");
        Vans::VansShaderArtifactCache::ConfigureCookedRuntime(cooked);
        const auto compiles = Vans::VansShaderArtifactCache::Get().GetStats().compiles;
        for (const auto& entry : entries) manager.RegisterShader(entry);
        Check(manager.LoadAll(sources.generic_string() + "/", cache, native.device), "Source-free cooked program load failed");
        Check(ReadPrograms() == original && Vans::VansShaderArtifactCache::Get().GetStats().compiles == compiles,
            "Cooked load changed stage bytes or invoked compiler");
        const auto beforeRelease = manager.GetSourceRegistryRevision();
        manager.ReleaseLoadedShaderAssets();
        Check(manager.GetSourceRegistryRevision() > beforeRelease && port.QueryShaderProgramSources().empty(),
            "Releasing Shader sources did not publish an empty changed registry");
        manager.Clear();
        Check(validationErrors == 0, "Shader lifecycle produced Vulkan validation errors");
        std::cout << "SHADER_STAGE_CONTRACT_PASS programs=" << ProgramNames.size()
            << " sharedSources=" << sharedSources.size()
            << " nativeStages=10 reloadPrograms=6 cookedWithoutSources=6 canonicalBytes=exact validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    { std::cerr << "SHADER_STAGE_CONTRACT_FAIL: " << error.what() << '\n'; return false; }
}
