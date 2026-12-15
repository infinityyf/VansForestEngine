#include "../EngineCore/RenderCore/VansGBufferLayout.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VansShaderPrograms.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneShaderPrograms.h"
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
#include <string_view>
#include <thread>
#include <unordered_map>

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
        for (const auto& stage : package.stages) stages[ResolveVulkanShaderStage(stage.stage)] = stage.spirv;
        Vans::EditorAPI::ShaderCandidateApplyResult result;
        result.programId = package.programId; result.sourceRevision = package.sourceRevision;
        result.applied = VansShaderManager::Get().ApplyCompiledShaderCandidate(package.programId, stages, result.error);
        applyError = result.error;
        if (result.applied) applied.insert(package.programId);
        return result;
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
    // 真实注册/编译的 reference 与 alias 起初使用相同顶点程序；后续逐个合法热改，
    // 验证位置证明在资源 owner 更新，旧不可变 record 仍保留原含义。
    auto reference=entry;reference.name="Shadow";
    reference.assetGuid="21000000-0000-4000-8000-000000000005";
    auto& manager = VansShaderManager::Get();
    std::string error;
    const bool installed = manager.InstallProjectShaderPrograms({reference,entry}, device, true, error);
    Check(installed, error.c_str());
    auto* shader = manager.FindGraphicsShader(entry.name);
    Check(shader && manager.FindShaderEntry(entry.name)->materialPasses.empty(),
        "Undeclared Shadow fixture unexpectedly exports a material pass");
    VansMaterial material;
    material.SetPassShader(VansPass::SHADOW, shader);
    const auto binding = material.GetShadowPassBinding();
    Check(binding && binding->shader == shader && binding->instancedDrawEligible && binding->builtinShadowPosition,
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
    Check(!manager.ApplyCompiledShaderCandidate(entry.name, incompatible, error) &&
        error == "Shader interface differs from the active material pass" && shader->GetShaderBinaryHash() == originalHash,
        "Undeclared bound Shadow accepted an in-place push-constant ABI change");
    for (const auto& [stage, module] : shader->m_ShaderModuleDataMap)
        Check(originalModules.at(stage) == module.m_ShaderModule, "Rejected Shadow candidate replaced an active module");
    write(vertex, "#version 450\nvoid main(){gl_Position=vec4(0.25,0.0,0.0,1.0);}\n");
    const auto compatible = compile();
    Check(manager.ApplyCompiledShaderCandidate(entry.name, compatible, error) && error.empty() &&
        shader->GetShaderBinaryHash() != originalHash && material.GetShadowPassBinding() != binding &&
        binding->shader == shader && binding->instancedDrawEligible && binding->builtinShadowPosition &&
        shader->GetPushConstantSize() == 0,
        "Compatible position-changing Shadow reload failed or overwrote its previous immutable proof");
    const auto changed=material.GetShadowPassBinding();
    Check(changed && !changed->builtinShadowPosition && changed==alias.GetPunctualShadowPassBinding(),
        "A legal custom position change retained builtin bounds qualification or missed an alias material");
    Check(manager.ApplyCompiledShaderCandidate(reference.name,compatible,error) && error.empty(),
        "Compatible registered reference reload was rejected");
    const auto requalified=material.GetShadowPassBinding();
    Check(requalified && requalified!=changed && requalified->builtinShadowPosition && !changed->builtinShadowPosition &&
        binding->builtinShadowPosition && alias.GetPunctualShadowPassBinding()==requalified,
        "Reference-program reload did not refresh dependent alias proof while preserving old records");
    material.SetPassShader(VansPass::SHADOW,nullptr);
    alias.SetPassShader(VansPass::PUNCTUAL_SHADOW,nullptr);
    Check(binding->shader==shader && binding->instancedDrawEligible,
        "Removing every material relation destroyed the shader-owned record");
    std::cout << "UNDECLARED_SHADOW_HOT_RELOAD_ABI_PASS no_exports push_rejected compatible_applied shader_owned_record position_requalified old_records_retained\n";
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
    entry.name = "EditorMaterialReloadRecovery";
    entry.assetGuid = "21000000-0000-4000-8000-000000000001";
    entry.relativePath = sources.generic_string();
    entry.artifactRoot = directory / "Artifacts";
    entry.materialPasses = {"transparent"};
    entry.explicitStageFiles = {{VK_SHADER_STAGE_VERTEX_BIT, vertex.filename().string()},
        {VK_SHADER_STAGE_FRAGMENT_BIT, fragment.filename().string()}};
    auto& manager = VansShaderManager::Get();
    std::string error;
    const bool installed = manager.InstallProjectShaderPrograms({entry}, device, true, error);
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
    Check(port.applyError == "Shader interface differs from the active material pass" &&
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

    auto renamed = changed;
    renamed.name = "EditorRenamedMaterial";
    Check(ValidateRegisteredSceneShaderPrograms({renamed}, manager, error, &changes) &&
        changes.size() == 1 && manager.PrepareProjectShaderReplacements(changes, device, replacements, error),
        "Shader program rename was not treated as a replacement for the same asset");
    manager.CommitProjectShaderReplacementsAtIdle(replacements);
    Check(!manager.FindShader(entry.name) && manager.FindShader(renamed.name) &&
        manager.FindProjectShaderEntryByAsset(entry.assetGuid)->name == renamed.name,
        "Shader rename retained the previous registered program");
    std::cout << "EDITOR_PROJECT_SHADER_CONFIG_RELOAD_PASS same_asset stage_failure state_commit rename collision\n";
}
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
                expectedCookInputs[entry.name].insert(fs::weakly_canonical(destination));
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
                sources / "EngineAssets/Shaders", cache, selection, error, &sourceInputs);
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
            << " reloadPrograms=" << port.applied.size() << " cookedWithoutSources=" << frozenCook.size()
            << " canonicalBytes=exact validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    { std::cerr << "SHADER_STAGE_CONTRACT_FAIL: " << error.what() << '\n'; return false; }
}
