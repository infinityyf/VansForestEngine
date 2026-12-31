#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/VansShaderAuthoringAsset.h"
#include "../EngineCore/AssetCore/VansMaterialAuthoringAsset.h"
#include "../EngineCore/EditorCore/VansEditorMaterialSchemaService.h"
#include "../EngineCore/EditorCore/VansEditorAssetSaveService.h"
#include "../EngineCore/EditorCore/Windows/VansParticleGraphEditor.h"
#include "TimelineRefactorContractTests.h"
#include "../EngineCore/RenderCore/Timeline/VansRenderPropertyTimelineIntegration.h"
#include "../EngineCore/SceneCore/VansComponentTypeCatalog.h"
#include "../EngineCore/SceneCore/VansSceneLightComponentReader.h"
#include "../EngineCore/GameplayComposition/VansSceneGameplayComposition.h"
#include "../EngineCore/PostProcessCore/Serialization/VansPostProcessProfileJsonCodec.h"
#include "../EngineCore/SceneCore/Storage/VansSceneFileStorage.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include <cstring>
#include "../EngineCore/SceneCore/VansSceneEnvironmentAuthoring.h"
#include "../EngineCore/SceneCore/VansSceneRenderSettingsConfigReader.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/PhysicsCore/VansPhysics.h"
#include "../EngineCore/VansTimer.h"
#include <array>
#include <limits>
#include "../EngineCore/GameplayActionDebug/VansGameplayActionDebug.h"
#include "../EngineCore/GameplayActionCore/VansGameplayRuntime.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformGraph.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/Util/VansSceneViewMath.h"
#include "../EngineCore/EditorCore/VansEditorSelectionService.h"
#include "../EngineCore/EditorCore/VansEditorPropertyDescriptorRegistry.h"
#include "../EngineCore/EditorCore/Hierarchy/VansHierarchyViewModel.h"
#include "../EngineCore/EditorCore/VansEditorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansConsoleWindow.h"
#include "../EngineCore/EditorCore/Windows/VansGAFDebuggerWindow.h"
#include "../EngineCore/EditorCore/Windows/VansTimelineEditorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansGameplayActionEditorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansAnimGraphEditorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansAnimationClipEventsPanel.h"
#include "../EngineCore/TimelineCore/VansTimelineSerialization.h"
#include "../EngineCore/TimelineCore/VansTimelineSourceSchema.h"
#include "../EngineCore/EditorCore/Windows/VansProjectSelector.h"
#include "../EngineCore/EditorCore/Windows/VansProjectSettingsWindow.h"
#include "../EngineCore/EditorCore/Windows/VansProjectWindow.h"
#include "../EngineCore/EditorCore/Windows/VansScriptorWindow.h"
#include "../EngineCore/ScriptCore/VansLuaScriptInspectorService.h"
#include "../EngineCore/EditorCore/Windows/VansRenderTexturePreviewWindow.h"
#include "../EngineCore/EditorCore/VansEditorWorkspaces.h"
#include "../EngineCore/EditorCore/Windows/VansGBufferWindow.h"
#include "../EngineCore/EditorCore/Windows/VansRenderDebugWindow.h"
#include "../EngineCore/EditorCore/Windows/VansProfilerWindow.h"
#include "../EngineCore/EditorCore/Windows/VansInspectorValueControls.h"
#include "../EngineCore/EditorCore/Windows/VansParticleAuthoringControls.h"
#include "../EngineCore/EditorCore/Windows/VansInspectorWindow.h"
#include "../EngineCore/EditorCore/Windows/VansReflectionProbeWindow.h"
#include "../EngineCore/EditorCore/Windows/VansLightWindow.h"
#include "../EngineCore/EditorCore/Windows/VansPostProcessWindow.h"
#include "../EngineCore/AssetCore/VansRenderPassAsset.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentEditService.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "../EngineCore/EditorCore/VansEditorCameraController.h"
#include "../EngineCore/EditorCore/VansEditorHistoryService.h"
#include "../EngineCore/EditorCore/VansEditorHistoryAdapter.h"
#include "../EngineCore/EditorCore/VansEditorRuntimePreviewProjector.h"
#include "../EngineCore/EditorCore/VansEditorAuthoringCommandController.h"
#include "../EngineCore/EditorCore/VansEditorDebugViewState.h"
#include "../EngineCore/EditorCore/Windows/VansHiZCullWindow.h"
#include "../EngineCore/EditorCore/VansEditorShellCommandController.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansEditorWindowCatalog.h"
#include "../EngineCore/EditorCore/VansEditorWindowRegistry.h"
#include "../EngineCore/EditorCore/VansEditorShellMenu.h"
#include "../EngineCore/EditorCore/VansEditorPackageSession.h"
#include "../EngineCore/EditorCore/VansEditorPrefabSession.h"
#include "../EngineCore/EditorCore/VansEditorPlayCommandController.h"
#include "../EngineCore/EditorCore/VansEditorPlayToolbar.h"
#include "../EngineCore/EditorCore/VansEditorProjectSession.h"
#include "../EngineCore/EditorCore/VansEditorProjectSwitchController.h"
#include "../EngineCore/EditorCore/VansEditorSceneDocumentSession.h"
#include "../EngineCore/EditorCore/VansEditorSceneLoadController.h"
#include "../EngineCore/EditorCore/VansEditorSceneLoadSession.h"
#include "../EngineCore/EditorCore/VansEditorConfiguration.h"
#include "../EngineCore/EditorCore/VansEditorTheme.h"
#include "../EngineCore/EditorCore/VansEditorWidgets.h"
#include "../EngineCore/EditorCore/VansEditorAssetIconCatalog.h"
#include "../EngineCore/EditorCore/VansEditorIconPainter.h"
#include "../EngineCore/EngineAPILayer/Private/VansEditorSceneQuery.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/SceneCore/VansSceneProjectContext.h"
#include "../EngineCore/ProjectSystem/VansProjectSettingsData.h"
#include "../EngineCore/ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../EngineCore/NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "../EngineCore/AudioCore/VansAudioMixConfig.h"
#include "../EngineCore/PhysicsCore/VansCollisionLayerConfig.h"
#include "../EngineCore/PhysicsCore/Storage/VansCollisionLayerStorage.h"
#include "../EngineCore/AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineCore/AuthoringCore/VansAuthoringAssetCreationService.h"
#include "../EngineCore/EngineAPILayer/Public/IAIEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IAnimationPreviewEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IAssetAuthoringEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IAssetEditorAPI.h"
#include <chrono>
#include <thread>
#include "../EngineCore/EngineAPILayer/Public/IAudioEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IGAFEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IGIEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IMotionMatchingEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IParticleEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IPcgEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IPlayModeEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IProjectEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IReflectionProbeEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IRenderEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IRuntimeCommandHistoryEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IRuntimeFrameEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IRuntimePhysicsEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/ISceneSettingsEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IShaderEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IScriptLifecycleEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/ITimelineEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IUIEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IVehicleEditorAPI.h"
#include "../EngineCore/EngineAPILayer/Public/IWaterEditorAPI.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/RenderCore/VansCamera.h"
#include "../EngineCore/RenderCore/VansCameraControlArbiter.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/SceneRuntime/VansRuntimeWorld.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneCore/VansSceneDocument.h"
#include "../EngineCore/SceneCore/VansSceneSchema.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <nlohmann/json.hpp>

namespace
{
using namespace Vans;
using namespace Vans::EditorAPI;
using namespace VansGraphics;
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
glm::vec3 Vec(Vec3 v) { return {v.x, v.y, v.z}; }
class CameraDevice final : public VansGraphicsDevice
{
public:
    CameraDevice() { m_RenderWidth = 1280; m_RenderHeight = 720; }
    bool BeforeRendering() override { return true; }
    void Rendering() override {}
    bool HasDeviceLost() const override { return false; }
    bool CurrentFrameRequiresSurfaceResize() const override { return false; }
    void Present() override {}
    void AfterRendering() override {}
	bool OnWindowResize(uint32_t, uint32_t) override { return true; }
	void RetireAfterCurrentFrame(std::function<void()> destroy) override { destroy(); }
    void* GetNativeGraphicsDevice() override { return nullptr; }
    void* GetNativeCommandBuffer() override { return nullptr; }
};
class GeometryNode final : public VansRenderNode
{
public:
    explicit GeometryNode(VkDevice& device) : VansRenderNode(device, OPAQUE_NODE)
    {
        // 无绘制资源的查询 fixture，仍使用真实节点变换与 GPU 网格。
        modelBufferLayout = textureResourceLayout = frameBufferInputLayout = VK_NULL_HANDLE;
    }
};
class GeometryExecutor final : public IVansRenderThreadTransactionExecutor
{
public:
    explicit GeometryExecutor(VansVKDevice& device) : device(device) {}
    bool ExecuteRenderThreadTransaction(std::unique_ptr<IVansRenderThreadTransaction> transaction) override
    { ++reads; return transaction->Execute(device); }
    VansVKDevice& device;
    int reads = 0;
};

class RegistryWindowA final : public VansBaseWindowComponent {};
class RegistryWindowB final : public VansBaseWindowComponent {};
}

static void TestGafProjectConfigurationContract(
    Vans::EditorAPI::EngineAPIImpl& api, Vans::VansProjectManager& project)
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    using Json = nlohmann::json;
    const auto directory = std::filesystem::path(project.GetProjectRootPath()) / "ProjectSettings";
    std::string error;
    Check(project.GetGAFProjectConfiguration() != nullptr, "GAF fixture configuration is missing");
    VansGAFProjectConfiguration full = *project.GetGAFProjectConfiguration();
    full.settings.diagnostics = {false, 23, 7, 9};
    VansGAFConfiguredType type;
    type.moduleId = "Project.Script"; type.typeId = "Script.Action";
    type.displayName = "Script Action"; type.kind = "Extension";
    type.fields.push_back({"callback", "Core.Value.String", true,
        VansSerializedValue::String("Start"), {"Start", "Finish"}});
    type.fields.push_back({"parameters", "Core.Value.Object", false,
        VansSerializedValue::Object({{"nested", VansSerializedValue::Array({VansSerializedValue::Int(3)})}}), {}});
    full.configuredTypes = {type}; full.allowlist.extensions.insert(type.typeId);
    const auto documents = [](const VansGAFProjectConfiguration& configuration)
    {
        const auto values = VansGAFProjectConfiguration::EncodeDocuments(configuration);
        return Json::array({EncodeSerializedValueJson<Json>(values.settings),
            EncodeSerializedValueJson<Json>(values.schemaRegistry),
            EncodeSerializedValueJson<Json>(values.validationRules), EncodeSerializedValueJson<Json>(values.templates)});
    };
    const auto publicDocuments = [&](const VansGAFProjectConfiguration& configuration)
    {
        Json values = documents(configuration); values[0].erase("diagnostics"); values[1].erase("types");
        for (const char* key : {"operations", "extensions", "transitions"}) values[1]["allowlist"].erase(key);
        return values;
    };
    const auto diskBytes = [&]()
    {
        std::vector<std::string> values;
        for (const auto name : VansGAFProjectConfiguration::DocumentFileNames())
        {
            std::ifstream file(directory / std::string(name), std::ios::binary);
            Check(file.is_open(), "GAF fixture configuration file is missing");
            values.emplace_back(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
        return values;
    };
    const auto set = [&](const VansGAFProjectConfiguration& value)
    { Check(project.SetGAFProjectConfiguration(value, error), error.c_str()); };
    const auto reopen = [&](bool settings)
    {
        const std::string path = project.GetProjectRootPath();
        VansAssetDocumentRegistry::Get().Clear(); project.CloseProject();
        VansProjectOpenRequest request; request.m_ProjectRootPath = path;
        request.m_Options.m_UpdateRecentProjects = false; request.m_Options.m_LoadProjectSettings = settings;
        request.m_Options.m_AssetLoadMode = VansProjectAssetLoadMode::None;
        const auto opened = project.OpenProject(request); Check(opened.m_Opened, opened.m_Message.c_str());
    };
    bool preservedAll = true; unsigned stableCases = 0;
    const auto stable = [&](const char* name, const Json& value)
    { ++stableCases; std::cout << "EDITOR_GAF_CONFIG_STABLE " << Json{{"case", name}, {"value", value}}.dump() << '\n'; };
    const auto preserved = [&](const char* name, bool matches)
    {
        preservedAll = matches && preservedAll;
        std::cout << "EDITOR_GAF_CONFIG_PRESERVE " << Json{{"case", name}, {"preserved", matches}}.dump() << '\n';
    };
    set(full); Check(project.SaveProjectDocuments(error), error.c_str()); reopen(true);
    Check(documents(*project.GetGAFProjectConfiguration()) == documents(full), "GAF full configuration did not load from disk");
    const auto originalDisk = diskBytes();
    const auto snapshot = api.GetGAFProjectConfiguration(); Check(snapshot.available, "GAF editor configuration unavailable");
    const auto noEdit = api.ApplyGAFProjectConfiguration(snapshot); Check(noEdit.success, noEdit.message.c_str());
    Check(project.HasDirtyProjectDocuments() && diskBytes() == originalDisk, "GAF Apply changed its memory-only save boundary");
    Check(publicDocuments(*project.GetGAFProjectConfiguration()) == publicDocuments(full), "GAF no-op changed exposed configuration");
    stable("no-edit-public", publicDocuments(*project.GetGAFProjectConfiguration()));
    preserved("no-edit-full", documents(*project.GetGAFProjectConfiguration()) == documents(full));
    Check(project.SaveProjectDocuments(error), error.c_str()); reopen(true);
    preserved("save-reload-full", documents(*project.GetGAFProjectConfiguration()) == documents(full));

    // 由真实 Get 构造编辑输入，再从完整旧配置 Apply，验证删除与替换而非合并。
    VansGAFProjectConfiguration edited = full;
    edited.settings.defaultTagRoots = {"Contract"}; edited.settings.deterministicCook = false;
    edited.settings.stripEditorMetadata = false; edited.settings.treatCookWarningsAsErrors = true;
    edited.settings.templateDirectory = "Assets/ContractTemplates";
    edited.settings.performance.maximumActiveActionsPerHost = 17;
    edited.settings.performance.maximumTasksPerAction = 18;
    edited.settings.performance.maximumGraphTransitionsPerTick = 19;
    edited.settings.performance.maximumEffectsPerHost = 20;
    edited.settings.performance.maximumCueHistoryPerHost = 21;
    edited.settings.performance.minimumEffectPeriodSeconds = .03125;
    edited.settings.performance.maximumEffectPulsesPerTick = 22;
    edited.settings.performance.maximumPayloadBytes = 4096;
    edited.allowlist.nodeTypes.clear(); edited.allowlist.modules = {"Project.Script"};
    edited.allowlist.capabilities.clear(); edited.allowlist.policies.clear(); edited.allowlist.guards.clear();
    edited.allowlist.drivers.clear(); edited.allowlist.signals = {"Contract.Signal"}; edited.allowlist.valueTypes.clear();
    edited.validation.severityOverrides = {{"GAF-CONTRACT", "Info"}};
    edited.validation.saveBlockingCodes = {"GAF-SAVE"}; edited.validation.cookBlockingCodes = {"GAF-COOK"};
    edited.validation.ciBlockingCodes = {"GAF-CI"};
    const auto actionTemplate = edited.templates.at("ActionDefinition"); edited.templates.clear();
    edited.templates.emplace("ActionDefinition", actionTemplate);
    set(edited); const auto edits = api.GetGAFProjectConfiguration(); set(full);
    const auto beforeEditDisk = diskBytes(); const auto applied = api.ApplyGAFProjectConfiguration(edits);
    Check(applied.success, applied.message.c_str());
    Check(publicDocuments(*project.GetGAFProjectConfiguration()) == publicDocuments(edited), "GAF Apply merged or dropped an exposed edit");
    Check(diskBytes() == beforeEditDisk, "GAF edited configuration was implicitly saved");
    stable("replace-public", publicDocuments(*project.GetGAFProjectConfiguration()));
    preserved("replace-full", documents(*project.GetGAFProjectConfiguration()) == documents(edited));
    VansGAFProjectConfiguration latest = full; latest.settings.diagnostics.maximumActionTraceEntries = 71;
    latest.configuredTypes.front().fields.back().defaultValue = VansSerializedValue::Object({{"nested", VansSerializedValue::String("latest")}});
    latest.allowlist.operations.erase(latest.allowlist.operations.begin());
    set(latest); const auto stale = api.ApplyGAFProjectConfiguration(snapshot); Check(stale.success, stale.message.c_str());
    preserved("latest-hidden", documents(*project.GetGAFProjectConfiguration()) == documents(latest));

    set(full); const auto beforeOwner = documents(full); const auto ownerState = project.GetProjectDocumentStateId();
    auto orphan = snapshot;
    orphan.allowedModules.erase(std::remove(orphan.allowedModules.begin(), orphan.allowedModules.end(), "Project.Script"), orphan.allowedModules.end());
    const auto ownerRemoval = api.ApplyGAFProjectConfiguration(orphan);
    const bool ownerRejected = !ownerRemoval.success && ownerRemoval.message == "GAF configured Type is invalid or duplicated: Script.Action";
    if (ownerRejected) Check(documents(*project.GetGAFProjectConfiguration()) == beforeOwner &&
        project.GetProjectDocumentStateId() == ownerState, "GAF invalid owner removal partially published configuration");
    preserved("configured-owner-removal", ownerRejected);

    set(full);
    const auto rejected = [&](const char* name, const GAFProjectConfigurationSnapshot& input)
    {
        const auto before = documents(*project.GetGAFProjectConfiguration()); const auto bytes = diskBytes();
        const auto state = project.GetProjectDocumentStateId(); const auto savedState = project.GetProjectDocumentSavedStateId();
        const auto result = api.ApplyGAFProjectConfiguration(input);
        Check(!result.success && !result.message.empty(), "GAF invalid configuration was accepted");
        Check(documents(*project.GetGAFProjectConfiguration()) == before && diskBytes() == bytes &&
            project.GetProjectDocumentStateId() == state && project.GetProjectDocumentSavedStateId() == savedState,
            "GAF rejected configuration changed current memory, history or disk");
        stable(name, result.message);
    };
    const std::pair<const char*, std::vector<std::string> GAFProjectConfigurationSnapshot::*> lists[]{
        {"roots", &GAFProjectConfigurationSnapshot::defaultTagRoots}, {"nodes", &GAFProjectConfigurationSnapshot::allowedNodeTypes},
        {"modules", &GAFProjectConfigurationSnapshot::allowedModules}, {"capabilities", &GAFProjectConfigurationSnapshot::allowedCapabilities},
        {"policies", &GAFProjectConfigurationSnapshot::allowedPolicies}, {"guards", &GAFProjectConfigurationSnapshot::allowedGuards},
        {"drivers", &GAFProjectConfigurationSnapshot::allowedDrivers}, {"signals", &GAFProjectConfigurationSnapshot::allowedSignals},
        {"values", &GAFProjectConfigurationSnapshot::allowedValueTypes}, {"save", &GAFProjectConfigurationSnapshot::saveBlockingCodes},
        {"cook", &GAFProjectConfigurationSnapshot::cookBlockingCodes}, {"ci", &GAFProjectConfigurationSnapshot::ciBlockingCodes}};
    for (const auto& [name, member] : lists)
    {
        auto invalid = snapshot; (invalid.*member) = {"Duplicate", "Duplicate"}; rejected(name, invalid);
        (invalid.*member) = {""}; rejected(name, invalid);
    }
    auto invalid = snapshot; invalid.severityOverrides = {{"Duplicate", "Info"}, {"Duplicate", "Invalid"}};
    rejected("duplicate-override-first-error", invalid);
    invalid = snapshot; invalid.severityOverrides = {{"", "Info"}}; rejected("empty-override", invalid);
    invalid = snapshot; invalid.severityOverrides = {{"Invalid", "Invalid"}}; rejected("invalid-severity", invalid);
    invalid = snapshot; invalid.templates.push_back(invalid.templates.front()); invalid.templates.back().document.kind = GAFEditorValueKind::Null;
    rejected("duplicate-template-first-error", invalid);
    invalid = snapshot; invalid.templates.front().assetKind.clear(); rejected("empty-template-kind", invalid);
    invalid = snapshot; invalid.templates.front().document.kind = GAFEditorValueKind::Bool; rejected("non-object-template", invalid);
    invalid = snapshot; invalid.templates.front().document.kind = GAFEditorValueKind::Json;
    invalid.templates.front().document.canonicalJson = "{"; rejected("malformed-template", invalid);
    invalid = snapshot; invalid.templates.clear(); rejected("delete-all-templates", invalid);
    invalid = snapshot; invalid.performance.maximumTasksPerAction = 0; rejected("invalid-budget", invalid);
    invalid = snapshot; invalid.defaultTagRoots.clear(); rejected("delete-all-roots", invalid);

    // 未加载配置时的既有直接 API 初始化能力仍有效，不要求 UI 扩大编辑范围。
    reopen(false); Check(project.GetGAFProjectConfiguration() == nullptr, "GAF no-configuration fixture retained settings");
    const auto initial = api.ApplyGAFProjectConfiguration(snapshot); Check(initial.success, initial.message.c_str());
    const auto& initialized = *project.GetGAFProjectConfiguration();
    Check(initialized.configuredTypes.empty() && initialized.allowlist.operations.empty() &&
        initialized.allowlist.extensions.empty() && initialized.allowlist.transitions.empty() &&
        initialized.settings.diagnostics.maximumActionTraceEntries == VansGAFDiagnosticsSettings::DefaultMaximumActionTraceEntries &&
        publicDocuments(initialized) == publicDocuments(full), "GAF no-configuration initialization changed");
    stable("initialize-absent", publicDocuments(initialized));
    VansAssetDocumentRegistry::Get().Clear(); project.CloseProject();
    const auto closed = api.ApplyGAFProjectConfiguration(snapshot);
    Check(!closed.success && closed.message == "Open a project before editing GAF configuration", "GAF configuration accepted an absent project");
    stable("absent-project", closed.message);
    Check(preservedAll, "GAF configuration Apply discarded fields outside the editor surface");
    std::cout << "EDITOR_GAF_CONFIG_REFERENCE_PASS preserves=5 stable=" << stableCases << '\n';
}


static void TestGafDebuggerLifecycleContract(EngineAPIImpl& api,
    const std::filesystem::path& fixture, const std::string& actionPath)
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    using namespace VansGraphics;
    const auto action = api.OpenGAFAsset(actionPath);
    Check(action.success, "GAF lifecycle action is unavailable");
    // Use a latent graph: the immediate template can finish and retire before
    // a debugger snapshot, so it cannot establish an action-edge breakpoint.
    const auto create = [&](ProjectAssetCreationKind kind, const char* name) {
        ProjectAssetCreateRequest request; request.kind = kind; request.name = name;
        request.directoryPath = (fixture / "Assets").string();
        const auto result = api.CreateProjectAsset(request);
        Check(result.success, result.message.c_str()); return result;
    };
    const auto graphAsset = create(ProjectAssetCreationKind::ActionGraph, "DebuggerWait");
    const auto actionAsset = create(ProjectAssetCreationKind::ActionDefinition, "DebuggerAction");
    const std::string actionName = "Gameplay.Debugger.Contract";
    auto actionRoot = nlohmann::json::parse(action.canonicalJson);
    actionRoot["actionId"] = actionName;
    actionRoot["phases"]["execute"]["drivers"] = nlohmann::json::array({{
        {"type", "Core.Driver.Graph"}, {"inputs", {{"graph", {{"assetGuid", graphAsset.assetGuid}}}}}}});
    auto graphRoot = nlohmann::json::parse(api.OpenGAFAsset(graphAsset.assetPath).canonicalJson);
    graphRoot["graphId"] = "Graph.Debugger.Contract"; graphRoot["entryNode"] = "wait";
    graphRoot["nodes"].push_back({{"guid", "wait"}, {"type", "Core.Graph.WaitSignal"},
        {"properties", {{"signal", "Contract.Resume"}, {"timeoutSeconds", 60}, {"payloadOutput", nullptr}}},
        {"editor", {{"x", 0}, {"y", 0}}}});
    graphRoot["edges"] = nlohmann::json::array();
    for (const char* pin : {"Success", "Timeout", "Failure"})
        graphRoot["edges"].push_back({{"from", "wait"}, {"output", pin}, {"to", "complete"}, {"order", 0}});
    { std::ofstream stream(graphAsset.assetPath); stream << graphRoot.dump(2); }
    { std::ofstream stream(actionAsset.assetPath); stream << actionRoot.dump(2); }
    const auto imported = api.RefreshProjectAssets({graphAsset.assetPath, actionAsset.assetPath}, true);
    Check(imported.success, imported.message.c_str());
    VansScene scene;
    struct Cleanup
    {
        EngineAPIImpl& api; VansScene& scene; std::filesystem::path cwd;
        ~Cleanup()
        {
            GAFTraceCommand trace; trace.kind = GAFTraceCommandKind::CancelRecording; api.ControlGAFTrace(trace);
            trace.kind = GAFTraceCommandKind::CloseReplay; api.ControlGAFTrace(trace);
            GAFDebugCommand debug; debug.kind = GAFDebugCommandKind::ClearBreakpoints; api.ControlGAFDebugger(debug);
            api.SetPlayState(EnginePlayState::Edit); api.BindRuntime(nullptr, nullptr);
            scene.UnloadScene(nullptr); std::filesystem::current_path(cwd);
        }
    } cleanup{api, scene, std::filesystem::current_path()};
    std::string error;
    const bool initialized = VansSceneGameplayComposition::InitializeActionRuntime(scene,
        VansProjectManager::Get().CaptureSceneProjectContext(), error);
    Check(initialized, ("GAF debugger Scene runtime initialization: " + error).c_str());
    api.BindRuntime(&scene, nullptr);
    auto* runtime = scene.GetGameplayRuntime(); auto* world = scene.GetRuntimeWorld();
    Check(runtime && world && runtime->IsInitialized(), "GAF lifecycle runtime failed to initialize");
    const auto first = world->CreateEntity({"gaf-debug-first", "First"});
    const auto second = world->CreateEntity({"gaf-debug-second", "Second"});
    VansGameplayActionHostSetup setup; setup.grants.push_back({actionName, {}});
    const auto firstHost = runtime->CreateHost(first, setup, error);
    Check(firstHost != nullptr, ("GAF debugger first Host: " + error).c_str());
    const auto secondHost = runtime->CreateHost(second, setup, error);
    Check(secondHost != nullptr, ("GAF debugger second Host: " + error).c_str());
    Check(api.GetGAFRuntimeDebugSnapshot().hosts.size() == 2, "GAF debugger lost a local host");
    GAFDebugCommand breakpoint; breakpoint.kind = GAFDebugCommandKind::AddBreakpoint;
    breakpoint.breakpoint.expression = actionName;
    Check(api.ControlGAFDebugger(breakpoint).success, "GAF action breakpoint failed");
    for (const auto owner : {first, second})
    {
        VansActionContext context; context.SetEntity(VansActionContextSlots::Owner, owner);
        const auto activated = runtime->ActivateAction(owner,
            VansMakeStableId<VansActionIdTag>(actionName), context, {});
        Check(static_cast<bool>(activated), activated.message.c_str());
    }
    const auto stopped = api.GetGAFRuntimeDebugSnapshot();
    Check(stopped.available && stopped.breakpointHits.size() == 2 && api.GetPlayState() == EnginePlayState::Pause,
        "GAF local action breakpoints did not pause their owning runtime");
    breakpoint.kind = GAFDebugCommandKind::ClearBreakpoints;
    Check(api.ControlGAFDebugger(breakpoint).success, "GAF breakpoints failed to clear");

    const auto previousContext = ImGui::GetCurrentContext();
    const auto release = [previousContext](ImGuiContext* value) {
        ImGui::DestroyContext(value); ImGui::SetCurrentContext(previousContext); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.DisplaySize = ImVec2(2560, 2400);
    VansEditorConfiguration configuration;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    VansEditorTheme::Apply(configuration, 1.5f);
    bool* open = VansEditorWindow::WindowOpenState(VansEditorWindowId::GAFDebugger);
    struct RestoreOpen { bool* value; bool previous; ~RestoreOpen() { *value = previous; } } restore{open, *open};
    *open = true; VansGAFDebuggerWindow window;
    ImGuiWindow* panel = nullptr; ImGuiID seed = 0;
    const auto draw = [&](const char* control = nullptr) {
        ImGui::NewFrame();
        if (control)
        {
            const auto id = ImHashStr(control, 0, seed);
            ImGui::FocusWindow(panel); GImGui->NavWindow = panel; GImGui->NavId = id;
            GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = id;
            GImGui->NavActivateFlags = ImGuiActivateFlags_None;
            GImGui->NavInputSource = ImGuiInputSource_Keyboard;
        }
        ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(1500, 2000), ImGuiCond_Always);
        window.ShowWindow(api); ImGui::Render();
    };
    draw(); draw(); panel = ImGui::FindWindowByName("GAF Debugger");
    Check(panel != nullptr, "GAF lifecycle window was not submitted");
    auto* tabs = GImGui->TabBars.GetByKey(panel->GetID("##gaf-debugger-tabs"));
    Check(tabs && tabs->Tabs.Size == 2, "GAF lifecycle tabs are missing"); seed = tabs->Tabs[0].ID;
    draw("Resume"); draw(); Check(api.GetPlayState() == EnginePlayState::Play, "GAF Resume lost its native route");
    draw("Pause"); draw(); Check(api.GetPlayState() == EnginePlayState::Pause, "GAF Pause lost its native route");
    draw("Step"); draw();
    GAFDebugCommand invalid; invalid.kind = GAFDebugCommandKind::Step; invalid.stepSeconds = -1;
    Check(!api.ControlGAFDebugger(invalid).success && api.GetPlayState() == EnginePlayState::Pause,
        "GAF invalid single step changed playback");
    const bool overlay = VansGAFDebuggerWindow::CombatOverlayEnabled();
    draw("Scene Overlay"); draw(); Check(VansGAFDebuggerWindow::CombatOverlayEnabled() != overlay,
        "GAF overlay control lost its native route"); draw("Scene Overlay"); draw();

    std::filesystem::current_path(fixture);
    const auto tracePath = fixture / "GAFTrace.gaftrace";
    Check(!std::filesystem::exists(tracePath), "GAF lifecycle trace path is occupied");
    draw("Record"); draw(); Check(api.GetGAFRuntimeDebugSnapshot().recording, "GAF Record lost its native route");
    const auto blocked = fixture / "TraceBlocked"; { std::ofstream stream(blocked); stream << "preserve"; }
    GAFTraceCommand failure; failure.kind = GAFTraceCommandKind::StopAndSave;
    failure.path = (blocked / "Trace.gaftrace").string();
    const auto failed = api.ControlGAFTrace(failure);
    Check(!failed.success && !failed.message.empty() && failed.snapshot.recording &&
        api.GetGAFRuntimeDebugSnapshot().recording, "GAF failed save discarded the active recording");
    draw("Stop & Save"); draw();
    Check(!api.GetGAFRuntimeDebugSnapshot().recording && std::filesystem::is_regular_file(tracePath),
        "GAF save retry lost its recording or native route");
    VansGameplayTraceArchive archive;
    Check(VansGameplayTraceRecorder::Load(tracePath, archive, error), error.c_str());
    Check(archive.frames.size() >= 4 && archive.frames.front().hosts.size() == 2 &&
        archive.frames.front().hosts[0].actions.size() == 1, "GAF saved trace lost pre-failure runtime state");
    const auto bytes = [&] { std::ifstream stream(tracePath, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {}); };
    const auto saved = bytes();
    draw("Open Trace"); draw(); auto replay = api.GetGAFRuntimeDebugSnapshot();
    Check(replay.replay && replay.replayFrame == 0 && replay.hosts.size() == 2, "GAF Open Trace lost its native route");
    draw(">"); draw(); Check(api.GetGAFRuntimeDebugSnapshot().replayFrame == 1, "GAF next frame route failed");
    draw("<"); draw(); Check(api.GetGAFRuntimeDebugSnapshot().replayFrame == 0, "GAF previous frame route failed");
    draw("Close Trace"); draw(); Check(!api.GetGAFRuntimeDebugSnapshot().replay, "GAF close replay route failed");
    draw("Record"); draw(); draw("Cancel"); draw();
    Check(!api.GetGAFRuntimeDebugSnapshot().recording && bytes() == saved, "GAF Cancel overwrote the saved archive");
    GAFTraceCommand bounded; bounded.kind = GAFTraceCommandKind::StartRecording;
    bounded.path = tracePath.string(); bounded.maximumFrames = 2;
    Check(api.ControlGAFTrace(bounded).success, "GAF bounded recording did not start");
    for (int index = 0; index < 5; ++index) api.GetGAFRuntimeDebugSnapshot();
    const auto full = api.GetGAFRuntimeDebugSnapshot();
    Check(full.recording && full.message == "Gameplay trace recorder budget exceeded",
        "GAF recorder budget failure discarded its accepted prefix or diagnostic");
    draw("Stop & Save"); draw();
    Check(VansGameplayTraceRecorder::Load(tracePath, archive, error) && archive.frames.size() == 2,
        "GAF bounded recording could not save its accepted prefix");
    Check(std::filesystem::remove(tracePath) && std::filesystem::remove(blocked), "GAF lifecycle files were not removed");
    std::cout << "EDITOR_GAF_DEBUGGER_LIFECYCLE_PASS scene_runtime=1 hosts=2 breakpoint_pause=2 native_playback=3 overlay=2 trace_controls=7 failed_save_retry=1 budget_prefix_frames=" << archive.frames.size() << '\n';
}

static void TestGafReplayProjectionContract(EngineAPIImpl& api, const std::filesystem::path& path)
{
    const char* reasons[] = { "Completed", "Failed", "Cancelled", "Interrupted",
        "TimedOut", "CommitFailed", "OwnerDestroyed" };
    const char* errors[] = { "None", "InvalidDefinition", "Rejected", "Dependency", "Execution",
        "Timeout", "Cancelled", "Resource", "Budget", "Internal" };
    VansGameplayTraceArchive archive;
    archive.contentManifestHash = 17;
    archive.frames.resize(1);
    auto& frame = archive.frames.front();
    frame.frame = 23;
    frame.timeSeconds = 0.25;
    frame.contentManifestHash = archive.contentManifestHash;
    frame.hosts.resize(1);
    auto& host = frame.hosts.front();
    host.owner = { 1, 1 };
    host.enabled = true;
    for (std::uint32_t value = 0; value < 256; ++value)
    {
        VansActionInstanceSnapshot action;
        action.handle.value = { value + 1, 1 };
        action.sourceSpec.value = { value + 1, 1 };
        action.action = { value + 1 };
        action.context.SetEntity(VansActionContextSlots::Owner, host.owner);
        action.state = VansActionInstanceState::Ended;
        action.endReason = static_cast<VansActionEndReason>(value);
        action.error = static_cast<VansActionError>(value < 254 ? value : value == 254 ? 256 : 65535);
        host.actions.push_back(std::move(action));
    }
    std::string error;
    Check(VansGameplayTraceRecorder::Save(path, archive, error), error.c_str());
    const auto bytes = [&path]() {
        std::ifstream stream(path, std::ios::binary);
        Check(static_cast<bool>(stream), "GAF projection trace is unreadable");
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    const std::string saved = bytes();
    GAFTraceCommand command;
    command.kind = GAFTraceCommandKind::OpenReplay;
    command.path = path.string();
    const auto opened = api.ControlGAFTrace(command);
    Check(opened.success, opened.message.c_str());
    Check(opened.snapshot.available && opened.snapshot.replay &&
        opened.snapshot.frame == 23 && opened.snapshot.replayFrameCount == 1,
        "GAF trace did not open through the public API");
    const auto snapshot = api.GetGAFRuntimeDebugSnapshot();
    Check(snapshot.hosts.size() == 1 && snapshot.hosts.front().actions.size() == 256,
        "GAF trace lost projected actions");
    for (std::size_t value = 0; value < host.actions.size(); ++value)
    {
        const auto& action = snapshot.hosts.front().actions[value];
        const auto errorValue = static_cast<std::uint16_t>(host.actions[value].error);
        Check(action.endReason == (value < std::size(reasons) ? reasons[value] : "Unknown") &&
            action.error == (errorValue < std::size(errors) ? errors[errorValue] : "Internal") &&
            action.state == "Ended", "GAF trace enum projection changed");
        std::cout << "EDITOR_GAF_REPLAY_ENUM " << value << ' ' << action.endReason << ' '
            << errorValue << ' ' << action.error << '\n';
    }
    command.kind = GAFTraceCommandKind::SeekReplay;
    command.frame = 1;
    const auto rejected = api.ControlGAFTrace(command);
    Check(!rejected.success && rejected.snapshot.replay && rejected.snapshot.frame == 23,
        "GAF rejected seek changed replay state");
    command.kind = GAFTraceCommandKind::CloseReplay;
    const auto closed = api.ControlGAFTrace(command);
    Check(closed.success && !closed.snapshot.replay && !closed.snapshot.available &&
        !api.GetGAFRuntimeDebugSnapshot().replay, "GAF replay did not release its projection");
    Check(bytes() == saved, "GAF replay rewrote its source archive");
    Check(std::filesystem::remove(path), "GAF projection trace was not removed");
    std::cout << "EDITOR_GAF_REPLAY_PROJECTION_PASS reasons=256 errors=256 cleanup=1\n";
}


struct SceneSettingsAuthoringHost final : IVansSceneAuthoringHost
{
    VansSceneDocument& document;
    VansSceneEditService edits;
    explicit SceneSettingsAuthoringHost(VansSceneDocument& value) : document(value), edits(value) {}
    VansSceneDocument* SceneDocument() const override { return &document; }
    VansSceneAuthoringResult SetSceneValue(const DocumentPropertyPath& path, VansSerializedValue value) override
    { const auto result = edits.Set(path, std::move(value)); return { result.success, result.message }; }
    VansSceneAuthoringResult CommitSceneValues(std::vector<VansSceneAuthoringValue> values,
        std::uint64_t state, const VansSceneAuthoringCommit& commit) override
    { const auto result = edits.CommitValues(std::move(values), state, commit); return { result.success, result.message }; }
};

static void TestPostProcessSerializationContract()
{
    using namespace Vans;
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    using Value=VansSerializedValue;
    using Json=nlohmann::ordered_json;
    const auto capture=[](const Value& value){return EncodeSerializedValueJson<Json>(value);};
    VansSceneData data;data.sceneGuid=VansAssetGuid::New();data.settings=VansSceneSchema::MakeDefaultSettings();
    std::string error;
    auto document=VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(data)),{},error);
    Check(document!=nullptr,error.c_str());
    SceneSettingsAuthoringHost host{*document};VansScene scene;EngineAPIImpl api;
    struct Detach{EngineAPIImpl& api;~Detach(){api.BindSceneAuthoring(nullptr);api.BindRuntime(nullptr,nullptr);}} detach{api};
    api.BindSceneAuthoring(&host);api.BindRuntime(&scene,nullptr);
    auto& profile=scene.GetPostProcessProfile();
    const auto persisted=[&]()
    {
        const auto root=document->AuthoringRootSnapshot();
        const auto* settings=FindObjectField(root,"settings");
        const auto* value=settings?FindObjectField(*settings,"postProcess"):nullptr;
        Check(value!=nullptr,"Post-process Commit omitted its Scene settings");return capture(*value);
    };
    api.CommitPostProcessSettings();
    Check(persisted()==capture(VansPostProcessProfileJsonCodec::Encode(profile)),"Scene and Profile schemas differ");
    auto settings=api.GetPostProcessSettings();
    Check(settings.fields.size()==VansPostProcessFields().size(),"Editor omitted a post-process field");
    for(auto& field:settings.fields)
    {
        if(auto* value=std::get_if<float>(&field.value))
            *value=std::clamp(*value==0.0f?0.125f:*value*0.75f,field.minimum,field.maximum);
        else if(auto* value=std::get_if<int32_t>(&field.value))*value=static_cast<int32_t>(field.minimum);
        else if(auto* value=std::get_if<bool>(&field.value))*value=!*value;
    }
    profile.m_TimelineFadeColorR=0.2f;profile.m_TimelineFadeOpacity=0.8f;
    const auto before=capture(VansPostProcessProfileJsonCodec::Encode(profile));
    api.BreakCommandMergeGroup();api.ApplyPostProcessSettings(settings);
    const auto after=capture(VansPostProcessProfileJsonCodec::Encode(profile));
    Check(after!=before,"Editor fields did not reach the native Profile");
    const auto state=document->CurrentStateId();
    api.CommitPostProcessSettings();
    Check(document->CurrentStateId()!=state && persisted()==after,"Editor Commit lost post-process fields");
    const auto committed=document->CurrentStateId();api.CommitPostProcessSettings();
    Check(document->CurrentStateId()==committed,"Unchanged post-process Commit created another edit");
    unsigned reloads=0;
    const auto history=[&]{return VansEditorHistoryAdapter::Compose(api,api,api,api,api,api,document.get(),&host.edits,{},[&]{++reloads;});};
    Check(api.GetRuntimeCommandHistory().undoSequence==0,"Edit preview created duplicate runtime history");
    for(int repeat=0;repeat<2;++repeat)
    {
        Check(history().Undo().success && persisted()==before && capture(VansPostProcessProfileJsonCodec::Encode(profile))==before,
            "Unified post-process Undo lost authoring/runtime state");
        Check(history().Redo().success && persisted()==after && capture(VansPostProcessProfileJsonCodec::Encode(profile))==after,
            "Unified post-process Redo lost authoring/runtime state");
    }
    Check(reloads==0,"Post-process Undo/Redo reloaded the scene");
    auto play=settings;std::get<float>(FindPostProcessField(play,"exposure.exposureCompensation")->value)=1.5f;
    api.SetPlayState(EnginePlayState::Play);api.ApplyPostProcessSettings(play);
    api.Undo();Check(capture(VansPostProcessProfileJsonCodec::Encode(profile))==after,"Runtime post-process Undo lost state");
    api.Redo();Check(profile.m_ExposureCompensation==1.5f && persisted()==after,"Runtime post-process Redo changed authoring");
    api.Undo();api.SetPlayState(EnginePlayState::Edit);
    const auto savedPath=std::filesystem::temp_directory_path()/("ForestPostProcess-"+VansAssetGuid::New().ToString()+".json");
    struct RemoveFile { std::filesystem::path path; ~RemoveFile(){std::error_code error;std::filesystem::remove(path,error);} } remove{savedPath};
    Check(VansSceneFileStorage::WriteSceneDocument(savedPath,capture(document->AuthoringRootSnapshot()),error),error.c_str());
    const auto reopened=VansSceneDocumentLoader::Load(savedPath);
    Check(bool(reopened),"Saved post-process Scene could not reopen");
    const auto reopenedRoot=reopened.document->AuthoringRootSnapshot();
    const auto* reopenedSettings=FindObjectField(reopenedRoot,"settings");
    const auto* reopenedProfile=reopenedSettings?FindObjectField(*reopenedSettings,"postProcess"):nullptr;
    Check(reopenedProfile && capture(*reopenedProfile)==after,"Scene save/reopen changed post-process fields");
    Check(profile.m_TimelineFadeColorR==0.2f && profile.m_TimelineFadeOpacity==0.8f,"Author edit overwrote Timeline Fade");
    for(const auto* key:{"unknown","minEV100"})
    {
        auto invalid=VansPostProcessProfileJsonCodec::Encode(profile);
        SetSerializedObjectField(*FindObjectField(invalid,"exposure"),key,Value::Float(1.0));
        auto target=profile;
        Check(!VansPostProcessProfileJsonCodec::Decode(invalid,"InvalidProfile",target,error) &&
            capture(VansPostProcessProfileJsonCodec::Encode(target))==after,"Invalid/retired field mutated the accepted Profile");
    }
    auto invalid=VansPostProcessProfileJsonCodec::Encode(profile);
    SetSerializedObjectField(*FindObjectField(invalid,"exposure"),"exposureCompensation",Value::Float(std::numeric_limits<double>::quiet_NaN()));
    auto target=profile;
    Check(!VansPostProcessProfileJsonCodec::Decode(invalid,"InvalidProfile",target,error),"Post-process accepted NaN");
    api.ResetPostProcessSettings();api.CommitPostProcessSettings();
    Check(persisted()==capture(VansPostProcessProfileJsonCodec::Encode(VansPostProcessProfile{})),"Reset did not use domain defaults");
}

static void TestEnvironmentWindowAndPlayBoundaryContract()
{
    using namespace VansGraphics;
    VansScene scene;
    EngineAPIImpl api;
    Check(!api.GetLightingSettings().available, "Detached Light settings claimed availability");
    VansSceneData data; data.sceneGuid = VansAssetGuid::New(); data.settings = VansSceneSchema::MakeDefaultSettings();
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(data)), {}, error);
    Check(document != nullptr, error.c_str());
    SceneSettingsAuthoringHost host{*document};
    api.BindRuntime(&scene, nullptr); api.BindSceneAuthoring(&host);
    Check(api.GetLightingSettings().available, "Bound Scene did not expose its Light settings");
    struct Detach { EngineAPIImpl& api; ~Detach() {
        api.SetPlayState(EnginePlayState::Edit); api.BindSceneAuthoring(nullptr); api.BindRuntime(nullptr, nullptr);
    } } detach{api};
    const auto saved = [&]() { return EncodeSerializedValueJson<nlohmann::ordered_json>(document->AuthoringRootSnapshot()); };
    auto environment = api.GetEnvironmentSettings(); environment.skyLighting.intensity = 0.75f;
    auto post = api.GetPostProcessSettings(); std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value) = 1.5f;
    api.ApplyEnvironmentSettings(environment); api.CommitEnvironmentSettings();
    api.ApplyPostProcessSettings(post); api.CommitPostProcessSettings();
    const auto baseline = saved(); const auto state = document->CurrentStateId();
    for (auto play : {EnginePlayState::Play, EnginePlayState::Pause})
    {
        api.SetPlayState(play);
        Check(api.GetPlayState() == play, "CPU Scene did not enter the requested Play state");
        environment.skyLighting.intensity = 2.25f; api.ApplyEnvironmentSettings(environment);
        std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value) = 3.25f; api.ApplyPostProcessSettings(post);
        Check(api.GetEnvironmentSettings().skyLighting.intensity == 2.25f &&
            std::get<float>(Vans::EditorAPI::FindPostProcessField(api.GetPostProcessSettings(),"exposure.exposureCompensation")->value) == 3.25f, "Play environment preview stopped applying runtime edits");
        api.CommitEnvironmentSettings(); api.CommitPostProcessSettings();
        Check(!api.CommitWindWeatherSettings() && !api.CommitRainWeatherSettings(), "Play weather authoring commit was accepted");
        Check(saved() == baseline && document->CurrentStateId() == state,
            "Play/Pause environment commit changed the authoring document or its history");
    }
    api.SetPlayState(EnginePlayState::Edit);
    api.CommitEnvironmentSettings(); api.CommitPostProcessSettings();
    Check(saved() != baseline && document->CurrentStateId() != state,
        "Returning to Edit did not restore explicit environment authoring commits");

    const bool lightOpen = VansEditorWindow::IsWindowOpen(VansEditorWindowId::Light);
    const bool postOpen = VansEditorWindow::IsWindowOpen(VansEditorWindowId::PostProcess);
    struct RestoreOpen { bool light, post; ~RestoreOpen() {
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::Light) = light;
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::PostProcess) = post;
    } } restore{lightOpen,postOpen};
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Light) = true;
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::PostProcess) = true;
    VansEditorConfiguration configuration;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    for (float scale : {1.0f, 1.5f}) for (float width : {280.0f, 420.0f, 760.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* value) { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f/60.0f; io.DisplaySize = ImVec2(6000,6000);
        VansEditorTheme::Apply(configuration,scale);
        VansLightWindow light; VansPostProcessWindow postWindow;
        for (auto* window : {static_cast<VansBaseWindowComponent*>(&light), static_cast<VansBaseWindowComponent*>(&postWindow)})
        {
            const bool isLight = window == static_cast<VansBaseWindowComponent*>(&light);
            const char* name = isLight ? "Light Info" : "Post Process";
            const char* bodyName = isLight ? "/LightingProperties_" : "/PostProcessProperties_";
            const auto draw = [&]() { ImGui::NewFrame(); window->ShowWindow(api); ImGui::Render(); };
            draw();
            auto* shell = ImGui::FindWindowByName(name);
            Check(shell && shell->Size.x >= 400 && shell->Size.y >= 600, "Environment first-open window was unreadable");
            ImGui::SetWindowSize(shell, ImVec2(width*scale,2600*scale), ImGuiCond_Always);
            for (int settle=0; settle<6; ++settle) draw();
            ImGuiWindow* body = nullptr;
            for (auto* child : GImGui->Windows)
                if (child->Active && child->ParentWindow == shell && std::strstr(child->Name,bodyName)) body = child;
            Check(body && body->ScrollMax.x == 0, (std::string(name)+" introduced horizontal form overflow at width "+
                std::to_string(width)+" scale "+std::to_string(scale)+" overflow "+std::to_string(body?body->ScrollMax.x:-1)).c_str());
            ImGui::SetWindowCollapsed(shell,true,ImGuiCond_Always); draw();
            Check(shell->Collapsed, "Environment window did not respect native collapsed state");
            ImGui::SetWindowCollapsed(shell,false,ImGuiCond_Always); draw();
            auto* flag = VansEditorWindow::WindowOpenState(isLight?VansEditorWindowId::Light:VansEditorWindowId::PostProcess);
            *flag=false; draw(); Check(!shell->Active, "Closed environment window still submitted its body"); *flag=true; draw();
            api.BindRuntime(nullptr, nullptr);
            for (int settle=0; settle<6; ++settle) draw();
            Check(shell->ScrollMax.x == 0, "Unavailable environment hint overflowed a narrow window");
            Check(!body->Active, "Unavailable Scene still exposed environment editing controls");
            api.BindRuntime(&scene, nullptr); draw();
            Check(body->Active, "Environment window did not recover after Scene rebind");
        }
    }
    std::cout << "EDITOR_ENVIRONMENT_WINDOW_PASS windows=2 scales=2 widths=3 first_open=1 collapse_close=1 unavailable_rebind=1 play_pause_authoring_isolation=1\n";
}

static void TestReflectionProbeWindowDraftContract()
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    VansScene scene;
    EngineAPIImpl api;
    api.BindRuntime(&scene, nullptr);
    struct Detach { EngineAPIImpl& api; ~Detach() { api.BindRuntime(nullptr, nullptr); } } detach{api};
    const auto original = api.GetReflectionProbeSettings();
    Check(original.available, "CPU Scene did not expose reflection authoring settings");
    const bool open = VansEditorWindow::IsWindowOpen(VansEditorWindowId::ReflectionProbe);
    struct RestoreOpen { bool value; ~RestoreOpen() {
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::ReflectionProbe) = value;
    } } restore{open};
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::ReflectionProbe) = true;
    VansEditorConfiguration configuration;
    std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    for (float scale : {1.0f, 1.5f})
    for (float width : {420.0f, 760.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* value) {
            ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous);
        };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60.0f;
        io.DisplaySize = ImVec2(6000, 6000); io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        VansReflectionProbeWindow first, second;
        const auto logPath = std::filesystem::temp_directory_path() /
            ("EditorProbeDraft-" + Vans::VansAssetGuid::New().ToString() + ".txt");
        struct RemoveLog { std::filesystem::path path; ~RemoveLog() { std::error_code ec; std::filesystem::remove(path, ec); } } logCleanup{logPath};
        ImGuiWindow* shell = nullptr;
        ImGuiWindow* body = nullptr;
        const auto draw = [&](VansReflectionProbeWindow& window, ImGuiID activate = 0, bool capture = false) {
            std::filesystem::remove(logPath);
            ImGui::NewFrame();
            if (activate)
            {
                ImGui::FocusWindow(body); GImGui->NavWindow = body; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavActivateFlags = ImGuiActivateFlags_PreferInput;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            if (capture) ImGui::LogToFile(100, logPath.string().c_str());
            static_cast<VansBaseWindowComponent&>(window).ShowWindow(api);
            if (capture) ImGui::LogFinish();
            ImGui::Render();
            shell = ImGui::FindWindowByName("Reflection Probe Inspector");
            for (auto* child : GImGui->Windows)
                if (child->Active && child->ParentWindow == shell &&
                    std::strstr(child->Name, "/ReflectionProbeProperties_")) body = child;
            std::ifstream stream(logPath);
            return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        };
        draw(first);
        Check(shell && shell->Size.x >= 400 && shell->Size.y >= 600,
            "Reflection first open collapsed to an unreadable auto-fit window");
        ImGui::SetWindowSize(shell, ImVec2(width * scale, 2200 * scale), ImGuiCond_Always);
        // Child content/scrollbar extents lag the initial parent resize; measure the settled layout.
        for (int settle = 0; settle < 6; ++settle) draw(first);
        Check(body && body->ScrollMax.x == 0, ("Probe form introduced horizontal body overflow at width " +
            std::to_string(width) + " scale " + std::to_string(scale) + " overflow " +
            std::to_string(body ? body->ScrollMax.x : -1)).c_str());
        const auto inputId = ImHashStr("Capture Resolution", 0, shell->ID);
        draw(first, inputId); draw(first);
        Check(GImGui->ActiveId == inputId, "Reflection placement input lost its original control identity");
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); draw(first);
        io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); draw(first);
        io.AddInputCharactersUTF8("128"); draw(first); draw(first);
        io.AddKeyEvent(ImGuiKey_Enter, true); draw(first);
        io.AddKeyEvent(ImGuiKey_Enter, false); draw(first);
        const auto resolution = [](const std::string& log) {
            const auto begin = log.find("Capture Resolution");
            Check(begin != std::string::npos, "Probe capture resolution was omitted from the actual form");
            return log.substr(begin, 55);
        };
        Check(resolution(draw(first, 0, true)).find("128") != std::string::npos, "Reflection draft input did not reach its own window");
        const auto liveResolution = std::to_string(original.placement.uniformProbeResolution);
        Check(resolution(draw(second, 0, true)).find(liveResolution) != std::string::npos,
            "New reflection window inherited another window's unapplied placement draft");
        Check(resolution(draw(first, 0, true)).find("128") != std::string::npos,
            "Drawing another reflection window destroyed the first placement draft");
        Check(api.GetReflectionProbeSettings().placement.uniformProbeResolution == original.placement.uniformProbeResolution,
            "Editing a placement draft implicitly applied runtime configuration");
        api.BindRuntime(nullptr, nullptr); draw(first);
        api.BindRuntime(&scene, nullptr);
        Check(resolution(draw(first, 0, true)).find(liveResolution) != std::string::npos,
            "An unavailable Scene left a stale reflection placement draft for a subsequent Scene");
    }
    std::cout << "EDITOR_PROBE_WINDOW_PASS instances=2 draft_isolation=1 unavailable_reset=1 first_open=1 scales=2 widths=2\n";
}


static void TestEnvironmentSettingsContract()
{
    using Json = nlohmann::ordered_json;
    const auto json = [](const auto& settings) {
        return EncodeSerializedValueJson<Json>(WriteSceneEnvironmentSettings(settings));
    };
    VansScene scene;
    EngineAPIImpl api;
    struct Detach
    {
        EngineAPIImpl& api;
        ~Detach() { api.BindSceneAuthoring(nullptr); api.BindRuntime(nullptr, nullptr); }
    } detach{ api };
    using Settings = decltype(api.GetEnvironmentSettings());
    static_assert(sizeof(Settings) == sizeof(VansSceneEnvironmentSettingsConfig));
    static_assert(alignof(Settings) == alignof(VansSceneEnvironmentSettingsConfig));
    const Json defaults = json(VansSceneEnvironmentSettingsConfig{});
    std::size_t cases = 0;
    const auto record = [&](const std::string& name) {
        ++cases;
        std::cout << "EDITOR_ENVIRONMENT " << Json{{"case", name},
            {"generation", scene.GetEnvironmentSettingsGeneration()},
            {"settings", json(api.GetEnvironmentSettings())}}.dump() << '\n';
    };
    Check(json(api.GetEnvironmentSettings()) == defaults, "Detached environment defaults differ");
    record("unbound-defaults");
    api.BindRuntime(&scene, nullptr);
    Check(json(api.GetEnvironmentSettings()) == defaults, "Bound environment defaults differ");
    record("bound-defaults");
    VansSceneEnvironmentSettingsConfig source;
    source.skyLighting.intensity = 0.625f;
    source.planet.centerWorldMeters = { 123.125, -6340250.5, -32.75 };
    source.planet.bottomRadiusMeters = 6200000.125;
    source.planet.atmosphereHeightMeters = 90000.25;
    source.physicalAtmosphere.enabled = false;
    source.physicalAtmosphere.groundAlbedo = { 0.15f, 0.35f, 0.55f };
    source.physicalAtmosphere.rayleigh.densityScaleHeightMeters = 7654.25f;
    source.physicalAtmosphere.mie.absorptionPerMeterAtGround = { 1e-6f, 2e-6f, 3e-6f };
    source.physicalAtmosphere.ozone.centerAltitudeMeters = 24000.5f;
    source.physicalAtmosphere.aerialPerspective.distanceScale = 0.75f;
    source.physicalAtmosphere.mainLightVolumetricScatteringScale = 1.25f;
    source.physicalAtmosphere.celestialBodies.resize(2);
    for (std::size_t i = 0; i < source.physicalAtmosphere.celestialBodies.size(); ++i)
    {
        auto& body = source.physicalAtmosphere.celestialBodies[i];
        body.name = "Body-" + std::to_string(i);
        body.lightEntityId = i == 0 ? "00000000-0000-0000-0000-000000000001" : "00000000-0000-0000-0000-000000000002";
        body.disk.enabled = i == 0;
        body.disk.angularRadiusRadians = 0.01f + static_cast<float>(i) * 0.02f;
        body.disk.featherRadians = 0.002f;
        body.disk.radianceScale = 2.5f + static_cast<float>(i);
        body.disk.occlusionStrength = 4.5f;
    }
    source.heightFog.enabled = false;
    source.heightFog.groundHeightWorldMeters = -20.5f;
    source.heightFog.singleScatteringAlbedo = { 0.6f, 0.7f, 0.8f };
    source.heightFog.emissivePerMeter = { 0.001f, 0.002f, 0.003f };
    source.heightFog.receiveCloudShadows = false;
    source.volumetricClouds.enabled = false;
    source.volumetricClouds.cloudMinHeight = 1200.5f;
    source.volumetricClouds.density = 0.03125f;
    source.volumetricClouds.scatteringTintG = 0.75f;
    source.volumetricClouds.phiFwdMinStep = 96.5f;
    source.volumetricClouds.shadingDebugMode = 3.0f;
    source.volumetricClouds.shadow = { false, 0.6f, 0.4f };
    scene.SetEnvironmentSettings(source);
    const Json seeded = json(source);
    Check(json(api.GetEnvironmentSettings()) == seeded, "Environment projection lost native values");
    record("native-projection");
    auto copy = api.GetEnvironmentSettings();
    copy.physicalAtmosphere.celestialBodies.front().name = "Caller copy";
    copy.planet.centerWorldMeters[0] += 100.0;
    Check(json(scene.GetEnvironmentSettings()) == seeded, "Environment getter returned shared mutable data");
    record("independent-copy");
    const std::array<float, 7> intensities{ -2.0f, 0.0f, -0.0f, 2.75f,
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN() };
    const std::array<float, 7> expected{ 0.0f, 0.0f, -0.0f, 2.75f, 1.0f, 1.0f, 1.0f };
    for (std::size_t i = 0; i < intensities.size(); ++i)
    {
        auto edited = api.GetEnvironmentSettings();
        edited.skyLighting.intensity = intensities[i];
        auto wanted = source; wanted.skyLighting.intensity = expected[i];
        const auto generation = scene.GetEnvironmentSettingsGeneration();
        api.BreakCommandMergeGroup(); api.ApplyEnvironmentSettings(edited);
        Check(json(api.GetEnvironmentSettings()) == json(wanted) &&
            json(scene.GetEnvironmentSettings()) == json(wanted) &&
            std::signbit(scene.GetEnvironmentSettings().skyLighting.intensity) == std::signbit(expected[i]) &&
            scene.GetEnvironmentSettingsGeneration() == generation + 1,
            "Environment Apply changed clamp, field values or generation");
        record("apply-" + std::to_string(i));
        api.Undo(); Check(json(api.GetEnvironmentSettings()) == seeded, "Environment Undo lost the original value");
        record("undo-" + std::to_string(i));
        api.Redo(); Check(json(api.GetEnvironmentSettings()) == json(wanted), "Environment Redo changed the applied value");
        record("redo-" + std::to_string(i));
        api.Undo();
    }
    auto merged = api.GetEnvironmentSettings();
    api.BreakCommandMergeGroup();
    merged.volumetricClouds.coverage = 0.45f; api.ApplyEnvironmentSettings(merged);
    merged.heightFog.visibilityAtGroundMeters = 750.0f; api.ApplyEnvironmentSettings(merged);
    Check(json(api.GetEnvironmentSettings()) == json(merged), "Merged environment edit lost fields");
    record("merge");
    api.Undo(); Check(json(api.GetEnvironmentSettings()) == seeded, "Merged Undo stopped at the intermediate edit");
    record("merge-undo");
    api.Redo(); Check(json(api.GetEnvironmentSettings()) == json(merged), "Merged Redo lost its final value");
    record("merge-redo");

    VansSceneData data; data.sceneGuid = VansAssetGuid::New(); data.settings = VansSceneSchema::MakeDefaultSettings();
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(data)), {}, error);
    Check(document != nullptr, error.c_str());
    SceneSettingsAuthoringHost host{ *document };
    api.BindSceneAuthoring(&host);
    const auto documentJson = [&]() { return EncodeSerializedValueJson<Json>(document->AuthoringRootSnapshot()); };
    const Json before = documentJson();
    Settings commit; commit.physicalAtmosphere.enabled = false; commit.skyLighting.intensity = 2.0f; commit.volumetricClouds.shadow.atmosphereStrength = 0.75f;
    api.ApplyEnvironmentSettings(commit);
    Check(documentJson() == before && !document->IsDirty(), "Environment preview mutated authoring state");
    api.CommitEnvironmentSettings();
    const Json after = documentJson();
    Check(document->IsDirty() && after["settings"]["environment"] == json(commit), "Environment commit lost schema or values");
    VansSceneRenderSettingsConfig decoded;
    Check(VansSceneRenderSettingsConfigReader::Read(DecodeSerializedValueJson(after["settings"]), decoded, error) &&
        json(decoded.environment) == json(commit), "Committed environment does not round-trip through the scene reader");
    record("commit");
    Check(host.edits.Undo().success && documentJson() == before, "Environment document Undo differs");
    record("document-undo");
    Check(host.edits.Redo().success && documentJson() == after, "Environment document Redo differs");
    record("document-redo");
    api.BindSceneAuthoring(nullptr); api.BindRuntime(nullptr, nullptr);
    Check(json(api.GetEnvironmentSettings()) == defaults, "Detached environment retained scene state");
    record("detached-defaults");
    Check(cases == 32, "Environment case coverage changed");
    std::cout << "EDITOR_ENVIRONMENT_PASS cases=" << cases << '\n';
}


static void TestProjectPhysicsTimingContract(EngineAPIImpl& api, VansProjectManager& project)
{
    using Timing = decltype(api.GetProjectPhysicsTiming());
    using Json = nlohmann::ordered_json;
    const auto values = [](const auto& timing) {
        return std::array<double, 4>{ timing.fixedTimeStep, static_cast<double>(timing.maximumSubsteps),
            timing.clothFixedTimeStep, static_cast<double>(timing.clothMaximumSteps) };
    };
    static_assert(sizeof(Timing) == sizeof(VansEngine::VansPhysicsTiming));
    static_assert(alignof(Timing) == alignof(VansEngine::VansPhysicsTiming));
    Check(values(Timing{}) == values(VansEngine::VansPhysicsTiming{}), "Project timing defaults diverged");
    auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
    struct RestoreTiming
    {
        VansEngine::VansPhysicsTiming physics;
        double timer;
        ~RestoreTiming()
        {
            VansEngine::VansPhysicsSystem::GetInstance().SetTiming(physics);
            VansTimer::SetPhysicsDeltaTime(timer);
        }
    } restore{ physics.GetTiming(), VansTimer::GetPhysicsDeltaTime() };
    Check(project.IsProjectLoaded(), "Physics timing contract requires an isolated project");
    const auto root = project.GetProjectRootPath();
    const auto file = std::filesystem::path(root) / project.GetConfig().physicsSettings;
    Check(api.SaveProjectDocuments().success, "Physics fixture initial save failed");
    const auto bytes = [&]() {
        std::ifstream stream(file, std::ios::binary);
        Check(static_cast<bool>(stream), "Physics settings fixture is unreadable");
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    const auto saved = bytes();
    std::size_t cases = 0;
    const auto record = [&](const std::string& name, bool success, const std::string& message) {
        ++cases;
        std::cout << "EDITOR_PROJECT_TIMING " << Json{{"case", name}, {"success", success},
            {"message", message}, {"project", values(api.GetProjectPhysicsTiming())},
            {"runtime", values(physics.GetTiming())}, {"timer", VansTimer::GetPhysicsDeltaTime()}}.dump() << '\n';
    };
    auto timing = api.GetProjectPhysicsTiming();
    Check(values(timing) == values(project.GetProjectSettings().GetPhysicsTiming()), "Project timing projection differs");
    record("defaults", true, "");
    for (int index = 0; index < 2; ++index)
    {
        timing.fixedTimeStep = index == 0 ? 1.0f / 120.0f : 1.0f / 30.0f;
        timing.maximumSubsteps = index == 0 ? 16 : 1;
        timing.clothFixedTimeStep = index == 0 ? 0.005f : 0.02f;
        timing.clothMaximumSteps = index == 0 ? 1 : 16;
        const auto state = project.GetProjectDocumentStateId();
        const auto result = api.SetProjectPhysicsTiming(timing);
        Check(result.success && values(api.GetProjectPhysicsTiming()) == values(timing) &&
            values(physics.GetTiming()) == values(timing) &&
            VansTimer::GetPhysicsDeltaTime() == static_cast<double>(timing.fixedTimeStep) &&
            project.GetProjectDocumentStateId() == state + 1 && bytes() == saved,
            "Physics timing Apply did not update memory coherently");
        record("apply-" + std::to_string(index), result.success, result.message);
    }
    const auto state = project.GetProjectDocumentStateId();
    const auto noOp = api.SetProjectPhysicsTiming(timing);
    Check(noOp.success && project.GetProjectDocumentStateId() == state && bytes() == saved,
        "Identical physics timing changed project state");
    record("no-op", noOp.success, noOp.message);
    const auto reject = [&](const std::string& name, const Timing& invalid) {
        const auto before = project.GetProjectDocumentStateId();
        const auto savedState = project.GetProjectDocumentSavedStateId();
        const auto result = api.SetProjectPhysicsTiming(invalid);
        Check(!result.success && values(api.GetProjectPhysicsTiming()) == values(timing) &&
            values(physics.GetTiming()) == values(timing) &&
            VansTimer::GetPhysicsDeltaTime() == static_cast<double>(timing.fixedTimeStep) &&
            project.GetProjectDocumentStateId() == before && project.GetProjectDocumentSavedStateId() == savedState &&
            bytes() == saved, "Invalid physics timing changed published state");
        record(name, result.success, result.message);
    };
    const std::array<float, 5> invalidSteps{ 0.0f, -1.0f, std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() };
    for (std::size_t index = 0; index < invalidSteps.size(); ++index)
    {
        auto invalid = timing; invalid.fixedTimeStep = invalidSteps[index];
        reject("rigid-step-" + std::to_string(index), invalid);
        invalid = timing; invalid.clothFixedTimeStep = invalidSteps[index];
        reject("cloth-step-" + std::to_string(index), invalid);
    }
    for (const auto count : { 0u, 17u, std::numeric_limits<std::uint32_t>::max() })
    {
        auto invalid = timing; invalid.maximumSubsteps = count;
        reject("rigid-count-" + std::to_string(count), invalid);
        invalid = timing; invalid.clothMaximumSteps = count;
        reject("cloth-count-" + std::to_string(count), invalid);
    }
    const auto persisted = api.SaveProjectDocuments();
    Check(persisted.success && !project.HasDirtyProjectDocuments() && bytes() != saved,
        "Explicit physics timing save did not persist the edit");
    record("save", persisted.success, persisted.message);
    VansAssetDocumentRegistry::Get().Clear(); project.CloseProject();
    Check(values(api.GetProjectPhysicsTiming()) == values(Timing{}), "Closed-project timing defaults changed");
    const auto absent = api.SetProjectPhysicsTiming(timing);
    Check(!absent.success && absent.message == "No project loaded" && values(physics.GetTiming()) == values(timing) &&
        VansTimer::GetPhysicsDeltaTime() == static_cast<double>(timing.fixedTimeStep), "Absent-project timing Apply changed runtime");
    record("no-project", absent.success, absent.message);
    VansProjectOpenRequest open; open.m_ProjectRootPath = root;
    open.m_Options.m_UpdateRecentProjects = false; open.m_Options.m_LoadProjectSettings = true;
    open.m_Options.m_AssetLoadMode = VansProjectAssetLoadMode::None;
    Check(project.OpenProject(open).m_Opened && values(api.GetProjectPhysicsTiming()) == values(timing) &&
        !project.HasDirtyProjectDocuments(), "Saved physics timing did not survive reload");
    record("reload", true, "");
    Check(cases == 23, "Physics timing coverage count changed");
    std::cout << "EDITOR_PROJECT_TIMING_PASS cases=" << cases << '\n';
}


static void TestDirectionalSceneDirectScaleContract()
{
    using Value = VansSerializedValue;
    auto data = VansComponentTypeCatalog::CreateDefaultData("DirectionalLight");
    VansSceneDirectionalLightComponentConfig decoded;
    std::string error;
    Check(VansSceneLightComponentReader::ReadDirectionalLight(data, decoded, error) &&
        decoded.sceneDirectScale == 1.0f, "DirectionalLight factory omitted current sceneDirectScale");
    SetSerializedObjectField(data, "sceneDirectScale", Value::Float(0.375));
    const auto persisted = DecodeSerializedValueJson(nlohmann::ordered_json::parse(
        EncodeSerializedValueJson<nlohmann::ordered_json>(data).dump()));
    Check(VansSceneLightComponentReader::ReadDirectionalLight(persisted, decoded, error) &&
        decoded.sceneDirectScale == 0.375f, "DirectionalLight sceneDirectScale serialized round trip changed");
    const auto validData = data;
    const auto reject = [&](Value invalid)
    {
        auto candidate = validData;
        SetSerializedObjectField(candidate, "sceneDirectScale", std::move(invalid));
        decoded.sceneDirectScale = 0.375f;
        Check(!VansSceneLightComponentReader::ReadDirectionalLight(candidate, decoded, error) &&
            decoded.sceneDirectScale == 0.375f, "Invalid sceneDirectScale changed last decoded value");
    };
    reject(Value::Float(-0.1)); reject(Value::Float(1.1)); reject(Value::Bool(true));
    reject(Value::Float(std::numeric_limits<double>::infinity()));
    reject(Value::Float(std::numeric_limits<double>::quiet_NaN()));
    auto missing = validData; EraseSerializedObjectField(missing, "sceneDirectScale");
    Check(!VansSceneLightComponentReader::ReadDirectionalLight(missing, decoded, error),
        "DirectionalLight reader silently accepted the obsolete missing-field schema");
    float canonical = 0.5f;
    Check(TryNormalizeSceneDirectScale(-0.0, canonical) && canonical == 0.0f && !std::signbit(canonical),
        "Scene direct scale negative zero was not canonicalized");
    Check(!TryNormalizeSceneDirectScale(2.0, canonical) && canonical == 0.0f,
        "Rejected scene direct scale modified output");
    Check(InspectorControls::FriendlyLabel("sceneDirectScale") == u8"场景直射贡献" &&
        InspectorControls::IsNormalizedField("sceneDirectScale"), "Inspector scene-direct control label or range changed");

    VansScene scene; EngineAPIImpl api;
    struct Cleanup { VansScene& scene; EngineAPIImpl& api; ~Cleanup()
        { api.BindRuntime(nullptr,nullptr); scene.UnloadScene(nullptr); } } cleanup{scene,api};
    auto* lights = scene.GetLightManager();
    VansDirectionalLight source{}; source.m_Direction={0,1,0}; source.m_Color={1,1,1}; source.m_Intensity=8.0f;
    Check(lights->AddDirectionalLight(source), "Scene direct test light admission failed");
    api.BindRuntime(&scene,nullptr);
    for (float scale : {0.5f,0.0f,1.0f})
    {
        auto settings=api.GetLightingSettings();settings.directionalLights[0].sceneDirectScale=scale;
        api.BreakCommandMergeGroup();api.ApplyLightingSettings(settings);
        const auto frame=lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting());
        Check(api.GetLightingSettings().directionalLights[0].sceneDirectScale==scale &&
            lights->GetDirectionLights()[0].m_Intensity==8.0f &&
            lights->GetDirectionLights()[0].m_SceneDirectScale==scale &&
            frame.directionalLights[0].m_Intensity==8.0f*scale,
            "Scene direct API changed source strength or failed single prepared scaling");
    }
    auto settings=api.GetLightingSettings();settings.directionalLights[0].sceneDirectScale=0.25f;
    api.BreakCommandMergeGroup();api.ApplyLightingSettings(settings);
    api.Undo();Check(lights->GetDirectionLights()[0].m_SceneDirectScale==1.0f,"Scene direct Undo lost source value");
    api.Redo();Check(lights->GetDirectionLights()[0].m_SceneDirectScale==0.25f,"Scene direct Redo lost source value");
    for (float invalid : {-0.1f,1.1f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()})
    {
        auto candidate=api.GetLightingSettings();const auto history=api.GetRuntimeCommandHistory();
        candidate.directionalLights[0].sceneDirectScale=invalid;
        candidate.directionalLights[0].intensity=99.0f;candidate.directionalLights[0].cookie.strength=0.42f;
        api.ApplyLightingSettings(candidate);
        Check(lights->GetDirectionLights()[0].m_SceneDirectScale==0.25f &&
            lights->GetDirectionLights()[0].m_Intensity==8.0f && lights->Cookie(0,0).strength==1.0f &&
            api.GetRuntimeCommandHistory().undoSequence==history.undoSequence,
            "Rejected scene direct bulk edit changed source, Cookie or history");
    }
    Check(VansSceneGameplayComposition::InitializeActionRuntime(
        scene,VansProjectManager::Get().CaptureSceneProjectContext(),error),error.c_str());
    auto* world=scene.GetRuntimeWorld();Check(world!=nullptr,"Scene direct test world missing");
    const auto entity=world->CreateEntity({"scene-direct-test","Scene direct"});
    const auto component=world->AddComponent(entity,VansRuntimeComponentType_DirectionalLight,
        VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Directional});
    Check(component.IsValid(),"Scene direct component binding failed");
    RuntimeEntityPreviewChange preview;RuntimeLightEdit edit;
    edit.entityGuid="scene-direct-test";edit.writeSceneDirectScale=true;edit.sceneDirectScale=0.5f;
    preview.lights.push_back(edit);
    const auto history=api.GetRuntimeCommandHistory();
    Check(api.ApplyRuntimeEntityPreviewChange(preview) && lights->GetDirectionLights()[0].m_SceneDirectScale==0.5f &&
        api.GetRuntimeCommandHistory().undoSequence==history.undoSequence,"Scene direct preview changed history or failed");
    preview.lights[0].sceneDirectScale=2.0f;preview.lights[0].writeCookie=true;preview.lights[0].cookie.strength=0.75f;
    Check(!api.ApplyRuntimeEntityPreviewChange(preview) && lights->GetDirectionLights()[0].m_SceneDirectScale==0.5f &&
        lights->Cookie(0,0).strength==1.0f,"Rejected scene direct preview left partial changes");

    VansTimelineApplierRegistry appliers;
    Check(VansRegisterRenderPropertyTimelineIntegration(scene,*world,appliers,error) && appliers.Seal(false,error),error.c_str());
    const auto output=VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::Light)+".Output");
    auto* applier=appliers.At(appliers.SlotOf(output));Check(applier!=nullptr,"Scene direct Light applier missing");
    VansCompiledTimeline timeline;VansCompiledTimelineTrack track;VansCompiledTimelineSection section;
    VansTimelineChannel channel;channel.name="sceneDirectScale";channel.type=VansTimelineValueType::Float;
    VansTimelineKey key;key.tick=0;key.value=0.125f;channel.keys.push_back(key);section.channels.push_back(channel);
    VansTimelineApplyContext context{timeline,track,&section,{0,1},{0,1},false,{0,1},{},
        VansTimelineBlendMode::Override,VansTimelineCompletionMode::RestoreState};
    VansResolvedTimelineTarget target;target.entity=entity;target.component=component;target.rootOwner=entity;target.valid=true;
    VansTimelineSampleOutput sample;sample.active=true;sample.localTick=0;
    const VansTimelineOutputPayloadView payload{reinterpret_cast<const std::byte*>(&sample),sizeof(sample),alignof(decltype(sample))};
    const auto applied=applier->Apply(context,target,payload);
    Check(applied.status==VansTimelineApplyStatus::Applied && lights->GetDirectionLights()[0].m_SceneDirectScale==0.125f,
        "Actual Light Timeline did not apply sceneDirectScale");
    section.channels[0].keys[0].value=2.0f;
    const auto rejected=applier->Apply(context,target,payload);
    Check(rejected.status==VansTimelineApplyStatus::Failed && lights->GetDirectionLights()[0].m_SceneDirectScale==0.125f,
        "Light Timeline accepted invalid sceneDirectScale or changed previous output");
    Check(applier->Restore(applied.restore) && lights->GetDirectionLights()[0].m_SceneDirectScale==0.5f,
        "Light Timeline did not restore sceneDirectScale source");
    std::cout<<"EDITOR_DIRECTIONAL_SCENE_DIRECT_PASS reader=strict roundtrip=exact normalization=shared source=preserved api_history=pass preview=atomic timeline=apply_restore\n";
}

static void TestLightingCookieContract()
{
    using Json = nlohmann::ordered_json;
    const auto bits = [](float value) { std::uint32_t result = 0; std::memcpy(&result, &value, sizeof(result)); return result; };
    const auto cookie = [&](const auto& c) {
        return Json::array({ c.enabled, c.textureGuid, bits(c.strength), bits(c.sizeX), bits(c.sizeY),
            bits(c.scaleX), bits(c.scaleY), bits(c.offsetX), bits(c.offsetY), bits(c.rotationDegrees), c.repeat, c.useAlpha });
    };
    const auto cookies = [&](const LightingSettingsSnapshot& snapshot) {
        Json result = Json::array();
        const auto append = [&](const auto& lights) { for (const auto& light : lights) result.push_back(cookie(light.cookie)); };
        append(snapshot.directionalLights); append(snapshot.pointLights); append(snapshot.spotLights); append(snapshot.rectLights);
        return result;
    };
    VansScene scene; EngineAPIImpl api;
    struct Cleanup { VansScene& scene; EngineAPIImpl& api; ~Cleanup() { api.BindRuntime(nullptr, nullptr); scene.UnloadScene(nullptr); } } cleanup{scene, api};
    auto* lights = scene.GetLightManager();
    for (int i = 0; i < 2; ++i)
    {
        VansDirectionalLight directional{}; directional.m_Direction = {0,-1,0}; directional.m_Color = {1,1,1}; directional.m_Intensity = 1;
        VansPointLight point{}; point.m_Position = {float(i),2,3}; point.m_Color = {1,1,1}; point.m_Intensity = 2; point.m_Radius = 5;
        VansSpotLight spot{}; spot.m_Direction = {0,0,1}; spot.m_Color = {1,1,1}; spot.m_Intensity = 3; spot.m_Radius = 6; spot.m_OuterCutOff = 0.5f;
        VansRectLight rect{}; rect.m_Normal = {0,0,1}; rect.m_Right = {1,0,0}; rect.m_Up = {0,1,0}; rect.m_Color = {1,1,1};
        rect.m_LuminousFluxLumens = 4000; rect.m_HalfWidth = 1; rect.m_HalfHeight = 2; rect.m_Range = 8;
        if (i == 0) Check(lights->AddDirectionalLight(directional), "Directional capacity rejected legal first light");
        Check(lights->AddPointLight(point) && lights->AddSpotLight(spot) && lights->AddRectLight(rect), "Legal light admission failed");
    }
    const auto native = [&]() { Json result = Json::array(); for (unsigned kind = 0; kind < 4; ++kind)
        for (unsigned index = 0; index < (kind == 0 ? 1u : 2u); ++index) result.push_back(cookie(lights->Cookie(kind,index))); return result; };
    std::size_t cases = 0;
    const auto record = [&](const std::string& name) {
        ++cases; const auto frame = lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting()); Json gpu = Json::array();
        for (unsigned kind = 0; kind < 4; ++kind) for (unsigned index = 0; index < (kind == 0 ? 1u : 2u); ++index)
        {
            const auto slot = VansLightCookieOffset(kind) + index; const auto& value = frame.cookies.data[slot]; Json row = Json::array();
            for (int column = 0; column < 4; ++column) for (int component = 0; component < 4; ++component) row.push_back(bits(value.worldToLight[column][component]));
            for (int component = 0; component < 4; ++component) { row.push_back(bits(value.scaleOffset[component])); row.push_back(bits(value.projection[component])); row.push_back(bits(value.options[component])); }
            gpu.push_back(Json::array({slot,frame.cookies.textures[slot],row}));
        }
        const auto snapshot = api.GetLightingSettings(); const auto history = api.GetRuntimeCommandHistory();
        std::cout << "EDITOR_LIGHT_COOKIE " << Json{{"case",name},{"native",native()},{"snapshot",cookies(snapshot)},
            {"gpu",gpu},{"history",Json::array({history.undoSequence,history.redoSequence})}}.dump() << '\n';
    };
    Check(cookies(api.GetLightingSettings()).empty(), "Unbound lighting getter changed");
    RuntimeEntityPreviewChange empty; Check(!api.ApplyRuntimeEntityPreviewChange(empty), "Unbound light preview accepted"); record("unbound");
    api.BindRuntime(&scene,nullptr);
    auto defaults = api.GetLightingSettings(); Check(cookies(defaults) == native(), "Default Cookie projection changed");
    Check(cookie(defaults.directionalLights[0].cookie) == cookie(VansLightCookieSettings{}), "Cookie native/editor defaults differ"); record("defaults");
    auto edited = defaults; unsigned ordinal = 0;
    const auto author = [&](auto& list) { for (auto& light : list) { auto& c = light.cookie; const float n = float(++ordinal);
        c.enabled = true; c.textureGuid = "cookie-" + std::to_string(ordinal); c.strength = n * 0.1f;
        c.sizeX = n + 2; c.sizeY = n + 3; c.scaleX = n * 0.25f; c.scaleY = -n * 0.5f;
        c.offsetX = n * 0.125f; c.offsetY = -n * 0.125f; c.rotationDegrees = n * 13;
        c.repeat = (ordinal % 2) == 0; c.useAlpha = (ordinal % 3) == 0; } };
    author(edited.directionalLights); author(edited.pointLights); author(edited.spotLights); author(edited.rectLights);
    Check(cookies(api.GetLightingSettings()) == cookies(defaults), "Lighting snapshot aliases live cookie values"); record("independent-copy");
    api.BreakCommandMergeGroup(); api.ApplyLightingSettings(edited);
    Check(native() == cookies(edited) && cookies(api.GetLightingSettings()) == cookies(edited), "Bulk Cookie Apply changed fields"); record("applied");
    api.Undo(); Check(native() == cookies(defaults), "Cookie Undo lost state"); record("undo");
    api.Redo(); Check(native() == cookies(edited), "Cookie Redo lost state"); record("redo");
    auto merged = edited; api.BreakCommandMergeGroup(); merged.pointLights[0].cookie.strength = 0.11f; api.ApplyLightingSettings(merged);
    merged.pointLights[0].cookie.strength = 0.22f; api.ApplyLightingSettings(merged); record("merge");
    api.Undo(); Check(native() == cookies(edited), "Merged Cookie Undo lost initial state"); record("merge-undo");
    api.Redo(); Check(native() == cookies(merged), "Merged Cookie Redo lost final state"); record("merge-redo");
    auto shortList = merged; shortList.directionalLights.resize(1); shortList.pointLights.clear(); shortList.spotLights.clear(); shortList.rectLights.clear();
    shortList.directionalLights[0].cookie.strength = 0.9f; auto expected = merged; expected.directionalLights[0].cookie.strength = 0.9f;
    api.BreakCommandMergeGroup(); api.ApplyLightingSettings(shortList); Check(native() == cookies(expected), "Short lighting list changed untouched cookies"); record("short-list");
    auto oversized = edited; oversized.directionalLights.push_back({}); oversized.pointLights.push_back({}); oversized.spotLights.push_back({}); oversized.rectLights.push_back({});
    oversized.pointLights[0].shadow.priority = 900; oversized.pointLights[0].shadow.policy = 9; oversized.pointLights[0].shadow.resolution = 42;
    api.BreakCommandMergeGroup(); api.ApplyLightingSettings(oversized); const auto clamped = api.GetLightingSettings();
    Check(native() == cookies(edited) && clamped.pointLights[0].shadow.priority == 255 && clamped.pointLights[0].shadow.policy == 3 &&
        clamped.pointLights[0].shadow.resolution == 0, "Lighting count or shadow input limits changed"); record("oversized-list");
    const std::array<float,6> special{-0.0f,std::numeric_limits<float>::denorm_min(),std::numeric_limits<float>::max(),
        std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()};
    for (std::size_t index = 0; index < special.size(); ++index)
    {
        auto input = edited; const float value = special[index];
        const auto fill = [&](auto& list) { for (auto& light : list) { auto& c = light.cookie;
            c.strength = c.sizeX = c.sizeY = c.scaleX = c.scaleY = c.offsetX = c.offsetY = c.rotationDegrees = value; } };
        fill(input.directionalLights); fill(input.pointLights); fill(input.spotLights); fill(input.rectLights);
        api.BreakCommandMergeGroup(); api.ApplyLightingSettings(input);
        Check(native() == cookies(input) && cookies(api.GetLightingSettings()) == cookies(input), "Cookie float bits changed in projection/Apply");
        record("float-" + std::to_string(index));
    }
    api.BreakCommandMergeGroup(); api.ApplyLightingSettings(edited); record("restore-valid");
    std::string error; Check(VansSceneGameplayComposition::InitializeActionRuntime(
        scene,VansProjectManager::Get().CaptureSceneProjectContext(),error), error.c_str());
    auto* world = scene.GetRuntimeWorld(); Check(world != nullptr, "Scene runtime world missing");
    const std::array<std::uint16_t,4> types{VansRuntimeComponentType_DirectionalLight,VansRuntimeComponentType_PointLight,VansRuntimeComponentType_SpotLight,VansRuntimeComponentType_RectLight};
    for (unsigned kind = 0; kind < 4; ++kind)
    {
        const auto guid = "cookie-light-" + std::to_string(kind); const auto entity = world->CreateEntity({guid,guid});
        Check(world->AddComponent(entity,types[kind],VansRuntimeLightComponent{lights,0,static_cast<VansRuntimeLightKind>(kind)}).IsValid(), "Light component registration failed");
        RuntimeLightEdit edit; edit.entityGuid = guid; edit.type = static_cast<RuntimePreviewLightType>(kind); edit.writeCookie = true;
        edit.cookie.enabled = true; edit.cookie.strength = 0.625f; edit.cookie.sizeX = 7; edit.cookie.sizeY = 8;
        edit.cookie.scaleX = -2; edit.cookie.scaleY = 3; edit.cookie.offsetX = -0.0f; edit.cookie.offsetY = 0.5f;
        edit.cookie.rotationDegrees = 33; edit.cookie.repeat = true; edit.cookie.useAlpha = true;
        RuntimeEntityPreviewChange change; change.lights.push_back(edit); const auto history = api.GetRuntimeCommandHistory();
        Check(api.ApplyRuntimeEntityPreviewChange(change) && cookie(lights->Cookie(kind,0)) == cookie(edit.cookie) &&
            api.GetRuntimeCommandHistory().undoSequence == history.undoSequence, "Runtime light preview changed fields or history owner");
        record("preview-" + std::to_string(kind));
    }
    RuntimeEntityPreviewChange change; RuntimeLightEdit edit; edit.entityGuid = "cookie-light-0"; change.lights.push_back(edit);
    auto before = native(); Check(api.ApplyRuntimeEntityPreviewChange(change) && native() == before, "Disabled Cookie write changed values"); record("write-disabled");
    change.lights[0].entityGuid = "absent-cookie-light"; change.lights[0].writeCookie = true;
    Check(!api.ApplyRuntimeEntityPreviewChange(change) && native() == before, "Missing light preview changed values"); record("missing-light");
    change.lights[0].entityGuid = "cookie-light-0"; change.lights[0].cookie.textureGuid = "not-an-imported-texture";
    Check(!api.ApplyRuntimeEntityPreviewChange(change) && native() == before, "Invalid Cookie texture bypassed resource validation"); record("invalid-texture");
    api.BindRuntime(nullptr,nullptr); Check(!api.ApplyRuntimeEntityPreviewChange(change) && native() == before, "Detached Cookie preview changed values"); record("detached");
    Check(cases == 26, "Lighting Cookie case count changed"); std::cout << "EDITOR_LIGHT_COOKIE_PASS cases=" << cases << '\n';
}


static void TestRuntimePunctualLightIdentityContract()
{
    VansScene scene; EngineAPIImpl api;
    struct Cleanup { VansScene& scene; EngineAPIImpl& api; ~Cleanup() { api.BindRuntime(nullptr,nullptr);scene.UnloadScene(nullptr); } } cleanup{scene,api};
    std::uint32_t id=99,index=99;
    const auto missing=[&](const std::string& guid,PunctualShadowLightKind kind)
    {id=99;index=99;Check(!api.TryGetRuntimePunctualLightBinding(guid,kind,id,index) && id==0 && index==UINT32_MAX,"Unavailable light query retained outputs");};
    missing("target-spot",PunctualShadowLightKind::Spot);
    std::string error;Check(VansSceneGameplayComposition::InitializeActionRuntime(
        scene,VansProjectManager::Get().CaptureSceneProjectContext(),error),error.c_str());
    auto* world=scene.GetRuntimeWorld();Check(world!=nullptr,"Light identity world missing");auto* lights=scene.GetLightManager();
    VansPunctualShadowSettings disabled;disabled.castShadows=false;disabled.policy=VansShadowPolicy::Disabled;
    VansSpotLight spot{};spot.m_Direction={0,0,1};spot.m_Color={1,1,1};spot.m_Radius=22;spot.m_InnerCutOff=.3f;spot.m_OuterCutOff=.4f;
    lights->AddSpotLight(spot,disabled);lights->AddSpotLight(spot,disabled);
    const auto preceding=world->CreateEntity({"preceding-spot","Preceding"});
    const auto target=world->CreateEntity({"target-spot","Target"});
    Check(world->AddComponent(preceding,VansRuntimeComponentType_SpotLight,VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Spot}).IsValid(),"Preceding Spot registration failed");
    Check(world->AddComponent(target,VansRuntimeComponentType_SpotLight,VansRuntimeLightComponent{lights,1,VansRuntimeLightKind::Spot}).IsValid(),"Target Spot registration failed");
    api.BindRuntime(&scene,nullptr);
    const auto stable=lights->GetSpotShadowRegistrations()[1].stableLightId;
    const auto query=[&](std::uint32_t expectedIndex)
    {Check(api.TryGetRuntimePunctualLightBinding("target-spot",PunctualShadowLightKind::Spot,id,index) && id==stable && index==expectedIndex,"Spot identity/index query changed");};
    const auto before=lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting());query(1);
    const auto after=lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting());
    Check(after.frameSequence==before.frameSequence+1 && after.spotLights[1].m_Intensity==0 && lights->GetSpotShadowRegistrations()[1].stableLightId==stable &&
        !lights->GetSpotShadowRegistrations()[1].settings.castShadows && lights->GetSpotShadowRegistrations()[1].settings.policy==VansShadowPolicy::Disabled,
        "Read-only identity query changed light/registration/frame state");
    const auto source=[&](std::uint32_t expectedIndex,float expectedIntensity)
    {
        VansRenderPunctualShadowFrameInput frame;
        frame.camera.viewportWidth=64;frame.camera.viewportHeight=64;
        lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting(),&frame);
        Check(frame.IsComplete(),"Missing light shadow input");
        std::size_t matches=0;
        for(const auto& value:frame.lights)if(value.stableLightId==stable)
        {++matches;Check(value.type==VansPunctualShadowLightType::Spot && value.gpuLightIndex==expectedIndex && value.intensity==expectedIntensity &&
            !value.settings.castShadows && value.settings.policy==VansShadowPolicy::Disabled,"Zero/disabled same-packet source binding changed");}
        Check(matches==1,"Source stable light identity missing/duplicated");
    };
    source(1,0);
    RuntimeEntityPreviewChange change;RuntimeLightEdit edit;edit.type=RuntimePreviewLightType::Spot;edit.entityGuid="target-spot";edit.writeIntensity=true;
    change.lights.push_back(edit);
    for(float intensity:{20.f,0.f,20.f,0.f})
    {change.lights[0].intensity=intensity;Check(api.ApplyRuntimeEntityPreviewChange(change),"Spot intensity round-trip failed");query(1);source(1,intensity);}
    missing("missing",PunctualShadowLightKind::Spot);missing("target-spot",PunctualShadowLightKind::Point);
    missing("target-spot",static_cast<PunctualShadowLightKind>(255));
    const auto pointEntity=world->CreateEntity({"identity-point","Point"});VansPointLight point{};point.m_Radius=2;lights->AddPointLight(point,disabled);
    Check(world->AddComponent(pointEntity,VansRuntimeComponentType_PointLight,VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Point}).IsValid(),"Point registration failed");
    Check(api.TryGetRuntimePunctualLightBinding("identity-point",PunctualShadowLightKind::Point,id,index) && id==lights->GetPointShadowRegistrations()[0].stableLightId && index==0,"Point query failed");
    const auto rectEntity=world->CreateEntity({"identity-rect","Rect"});VansRectLight rect{};
    rect.m_HalfWidth=.25f; rect.m_HalfHeight=.5f; Check(lights->AddRectLight(rect,disabled),"Legal Rect source was rejected");
    Check(world->AddComponent(rectEntity,VansRuntimeComponentType_RectLight,VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Rect}).IsValid(),"Rect registration failed");
    Check(api.TryGetRuntimePunctualLightBinding("identity-rect",PunctualShadowLightKind::Rect,id,index) && id==lights->GetRectShadowRegistrations()[0].stableLightId && index==0,"Rect query failed");
    RuntimeEntityPreviewChange rectChange;RuntimeLightEdit rectEdit;
    rectEdit.type=RuntimePreviewLightType::Rect;rectEdit.entityGuid="identity-rect";rectEdit.writeLuminousFluxLumens=true;
    rectChange.lights.push_back(rectEdit);
    const auto rectStable=lights->GetRectShadowRegistrations()[0].stableLightId;
    for (float flux : {1000.0f,2000.0f,0.0f})
    {
        rectChange.lights[0].luminousFluxLumens=flux;
        Check(api.ApplyRuntimeEntityPreviewChange(rectChange),"Rect luminous-flux preview round-trip failed");
        const auto frame=lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting());
        const double expected=.01*double(flux)/(3.14159265358979323846*.5);
        Check(frame.prepared && frame.rectLights.size()==1 &&
            std::abs(double(frame.rectLights[0].m_Intensity)-expected)<1e-5 &&
            lights->GetRectLights()[0].m_LuminousFluxLumens==flux &&
            api.GetLightingSettings().rectLights[0].luminousFluxLumens==flux &&
            lights->GetRectShadowRegistrations()[0].stableLightId==rectStable,
            "Rect preview confused author lumens, GPU radiance or stable identity");
    }
    const auto validRectAuthor=lights->GetRectLights()[0];
    const auto validRectCookie=lights->Cookie(3,0);
    const bool validRectShadow=lights->GetRectShadowRegistrations()[0].settings.castShadows;
    const auto rejectRectPreview=[&](float value,bool width)
    {
        RuntimeEntityPreviewChange invalid; RuntimeLightEdit patch;
        patch.type=RuntimePreviewLightType::Rect;patch.entityGuid="identity-rect";
        patch.writeColor=true;patch.color={.2f,.3f,.4f};
        patch.writeCookie=true;patch.cookie.enabled=false;patch.cookie.strength=.314f;
        patch.writeRectShadow=true;patch.rectShadowIndex=0.0f;
        if (width) { patch.writeRectWidth=true;patch.rectWidth=value; }
        else { patch.writeLuminousFluxLumens=true;patch.luminousFluxLumens=value; }
        invalid.lights.push_back(patch);
        Check(!api.ApplyRuntimeEntityPreviewChange(invalid),"Invalid Rect preview author value was accepted");
        const auto& current=lights->GetRectLights()[0];
        Check(current.m_LuminousFluxLumens==validRectAuthor.m_LuminousFluxLumens &&
            current.m_HalfWidth==validRectAuthor.m_HalfWidth && current.m_Color==validRectAuthor.m_Color &&
            lights->Cookie(3,0).strength==validRectCookie.strength &&
            lights->Cookie(3,0).enabled==validRectCookie.enabled &&
            lights->GetRectShadowRegistrations()[0].settings.castShadows==validRectShadow,
            "Rejected Rect preview left partial light, cookie or shadow state");
    };
    rejectRectPreview(std::numeric_limits<float>::quiet_NaN(),false);
    rejectRectPreview(-1.0f,false);rejectRectPreview(0.0f,true);
    const auto rejectBulkRect=[&](float value,bool width)
    {
        auto invalid=api.GetLightingSettings();const auto previous=invalid;
        const auto history=api.GetRuntimeCommandHistory();
        invalid.pointLights[0].intensity=12345.0f;
        invalid.rectLights[0].cookie.strength=.271f;
        invalid.rectLights[0].shadow.castShadows=!validRectShadow;
        if (width) invalid.rectLights[0].width=value;
        else invalid.rectLights[0].luminousFluxLumens=value;
        api.ApplyLightingSettings(invalid);
        const auto current=api.GetLightingSettings();const auto afterHistory=api.GetRuntimeCommandHistory();
        Check(current.pointLights[0].intensity==previous.pointLights[0].intensity &&
            current.rectLights[0].luminousFluxLumens==previous.rectLights[0].luminousFluxLumens &&
            current.rectLights[0].width==previous.rectLights[0].width &&
            current.rectLights[0].cookie.strength==previous.rectLights[0].cookie.strength &&
            current.rectLights[0].shadow.castShadows==previous.rectLights[0].shadow.castShadows &&
            afterHistory.undoSequence==history.undoSequence && afterHistory.redoSequence==history.redoSequence,
            "Rejected bulk Rect edit changed other lights, author state or command history");
    };
    rejectBulkRect(std::numeric_limits<float>::quiet_NaN(),false);
    rejectBulkRect(-1.0f,false);rejectBulkRect(0.0f,true);
    // 控制尾部矩形灯时删除前面的灯，再复用旧槽；恢复必须跟随稳定组件。
    VansRectLight collateralRect{}; collateralRect.m_LuminousFluxLumens=2000.0f;
    Check(lights->AddRectLight(collateralRect,disabled),"Timeline collateral Rect admission failed");
    VansRectLight targetRect{}; targetRect.m_LuminousFluxLumens=3000.0f;
    Check(lights->AddRectLight(targetRect,disabled),"Timeline target Rect admission failed");
    const auto timelineEntity=world->CreateEntity({"timeline-swap-rect","Timeline Rect"});
    const auto timelineComponent=world->AddComponent(timelineEntity,VansRuntimeComponentType_RectLight,
        VansRuntimeLightComponent{lights,2,VansRuntimeLightKind::Rect});
    Check(timelineComponent.IsValid(),"Timeline Rect component registration failed");
    VansTimelineApplierRegistry appliers;
    Check(VansRegisterRenderPropertyTimelineIntegration(scene,*world,appliers,error) && appliers.Seal(false,error),error.c_str());
    const auto lightOutput=VansMakeStableId<VansTimelineOutputTypeTag>(std::string(TimelineNames::Light)+".Output");
    auto* lightApplier=appliers.At(appliers.SlotOf(lightOutput));
    Check(lightApplier!=nullptr,"Actual Light timeline applier is unavailable");
    VansCompiledTimeline timeline; VansCompiledTimelineTrack track; VansCompiledTimelineSection section;
    VansTimelineChannel fluxChannel; fluxChannel.name="luminousFluxLumens"; fluxChannel.type=VansTimelineValueType::Float;
    VansTimelineKey fluxKey; fluxKey.tick=0; fluxKey.value=9000.0f; fluxChannel.keys.push_back(fluxKey);
    section.channels.push_back(fluxChannel);
    VansTimelineApplyContext context{timeline,track,&section,{0,1},{0,1},false,{0,1},{},
        VansTimelineBlendMode::Override,VansTimelineCompletionMode::RestoreState};
    VansResolvedTimelineTarget timelineTarget;timelineTarget.entity=timelineEntity;
    timelineTarget.component=timelineComponent;timelineTarget.rootOwner=timelineEntity;timelineTarget.valid=true;
    VansTimelineSampleOutput timelineSample;timelineSample.active=true;timelineSample.localTick=0;
    const VansTimelineOutputPayloadView payload{reinterpret_cast<const std::byte*>(&timelineSample),
        sizeof(timelineSample),alignof(decltype(timelineSample))};
    const auto applied=lightApplier->Apply(context,timelineTarget,payload);
    Check(applied.status==VansTimelineApplyStatus::Applied && applied.restore.handle.IsValid() &&
        lights->GetRectLights()[2].m_LuminousFluxLumens==9000.0f,"Actual Light timeline flux Apply failed");
    for (float invalidFlux : {std::numeric_limits<float>::quiet_NaN(),-1.0f})
    {
        section.channels[0].keys[0].value=invalidFlux;
        const auto rejected=lightApplier->Apply(context,timelineTarget,payload);
        Check(rejected.status==VansTimelineApplyStatus::Failed && !rejected.restore.handle.IsValid() &&
            lights->GetRectLights()[2].m_LuminousFluxLumens==9000.0f,
            "Light timeline accepted invalid flux or changed the previous valid output");
    }
    section.channels[0].keys[0].value=9000.0f;
    auto widthChannel=fluxChannel;widthChannel.name="width";widthChannel.keys[0].value=0.0f;
    section.channels.push_back(widthChannel);
    const auto rejectedWidth=lightApplier->Apply(context,timelineTarget,payload);
    Check(rejectedWidth.status==VansTimelineApplyStatus::Failed && !rejectedWidth.restore.handle.IsValid() &&
        lights->GetRectLights()[2].m_LuminousFluxLumens==9000.0f &&
        lights->GetRectLights()[2].m_HalfWidth==targetRect.m_HalfWidth,
        "Light timeline accepted a zero-width emitter or left a partial candidate");
    section.channels.pop_back();
    std::cout<<"EDITOR_RECT_AUTHOR_VALIDATION_PASS runtime_preview=nan_negative_zero_rejected bulk=atomic_history_unchanged timeline=owner_validated\n";
    Check(lights->RemoveRectLight(0),"Timeline preceding Rect removal failed");
    scene.UpdateLightComponentIndex(2,0,VansLightType::RECT);
    Check(world->DestroyEntity(rectEntity),"Timeline preceding Rect entity removal failed");
    VansRectLight replacementRect{};replacementRect.m_LuminousFluxLumens=4000.0f;
    Check(lights->AddRectLight(replacementRect,disabled),"Timeline old Rect slot reuse failed");
    Check(lightApplier->Restore(applied.restore) && lights->GetRectLights()[0].m_LuminousFluxLumens==3000.0f &&
        lights->GetRectLights()[1].m_LuminousFluxLumens==2000.0f && lights->GetRectLights()[2].m_LuminousFluxLumens==4000.0f,
        "Light timeline Restore used a stale dense slot or overwrote the replacement light");
    std::cout<<"EDITOR_LIGHT_TIMELINE_SWAP_PASS actual_applier=1 component_remap=2_to_0 reused_old_slot=preserved author_flux=restored\n";
    Check(lights->RemoveSpotLight(0),"Preceding Spot removal failed");scene.UpdateLightComponentIndex(1,0,VansLightType::SPOT);
    Check(world->DestroyEntity(preceding),"Preceding entity removal failed");query(0);source(0,0);
    Check(world->DestroyEntity(target),"Target entity removal failed");missing("target-spot",PunctualShadowLightKind::Spot);
    const auto replacement=world->CreateEntity({"target-spot","Replacement"});lights->AddSpotLight(spot,disabled);
    Check(world->AddComponent(replacement,VansRuntimeComponentType_SpotLight,VansRuntimeLightComponent{lights,1,VansRuntimeLightKind::Spot}).IsValid(),"Replacement Spot registration failed");
    Check(api.TryGetRuntimePunctualLightBinding("target-spot",PunctualShadowLightKind::Spot,id,index) && id!=stable && index==1,"Replacement retained removed stable identity");
    api.BindRuntime(nullptr,nullptr);missing("target-spot",PunctualShadowLightKind::Spot);
    std::cout<<"EDITOR_RUNTIME_LIGHT_IDENTITY_PASS readonly=pass zero_shadow_disabled=bound on_off=20_0_20_0 remap=stable replacement=new_id unavailable=cleared\n";
}

static void TestRuntimeLightTransformSyncContract()
{
    VansScene scene;
    struct Cleanup
    {
        VansScene& scene;
        std::vector<std::uint32_t> transforms;
        ~Cleanup()
        {
            scene.UnloadScene(nullptr);
            for (auto id : transforms) if (VansTransformStore::IsAllocated(id)) VansTransformStore::Release(id);
        }
    } cleanup{scene};
    std::string error;
    Check(VansSceneGameplayComposition::InitializeActionRuntime(
        scene,VansProjectManager::Get().CaptureSceneProjectContext(),error),error.c_str());
    auto* world=scene.GetRuntimeWorld();auto* lights=scene.GetLightManager();
    const auto transform=[&](VansEntityHandle owner,const glm::vec3& position)
    {
        const auto id=VansTransformStore::Allocate();cleanup.transforms.push_back(id);
        auto value=VansTransformStore::Read(id);value.m_Position=position;
        value.m_Rotation={0,37,0};value.m_Scale={2,3,4};VansTransformStore::Write(id,value);
        Check(world->AddComponent(owner,VansRuntimeComponentType_Transform,
            VansRuntimeTransformComponent{id}).IsValid(),"Light sync Transform registration failed");
        return id;
    };
    const auto preceding=world->CreateEntity({"light-sync-preceding","Preceding"});
    transform(preceding,{-8,-7,-6});
    Check(lights->AddPointLight(VansPointLight{}),"Light sync preceding Point admission failed");
    const auto precedingComponent=world->AddComponent(preceding,VansRuntimeComponentType_PointLight,
        VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Point});
    const auto owner=world->CreateEntity({"light-sync-owner","Four Lights"});
    const auto ownerTransform=transform(owner,{3,4,5});
    Check(lights->AddDirectionalLight(VansDirectionalLight{}) && lights->AddPointLight(VansPointLight{}) &&
        lights->AddSpotLight(VansSpotLight{}),"Light sync source admission failed");
    VansRectLight rect{};rect.m_HalfWidth=.5f;rect.m_HalfHeight=.75f;
    Check(lights->AddRectLight(rect),"Light sync Rect admission failed");
    const std::array<std::uint16_t,4> types{VansRuntimeComponentType_DirectionalLight,VansRuntimeComponentType_PointLight,
        VansRuntimeComponentType_SpotLight,VansRuntimeComponentType_RectLight};
    std::array<VansComponentHandle,4> components;
    for (unsigned kind=0;kind<types.size();++kind)
    {
        const int index=kind==1?1:0;
        components[kind]=world->AddComponent(owner,types[kind],
            VansRuntimeLightComponent{lights,index,static_cast<VansRuntimeLightKind>(kind)});
        Check(components[kind].IsValid(),"Light sync shared-owner component registration failed");
        auto& cookie=lights->Cookie(kind,index);cookie.enabled=true;cookie.textureGuid="sync-cookie";
    }
    const auto vectorsClose=[](const glm::vec3& actual,const glm::vec3& expected)
    {return glm::length(actual-expected)<1.e-5f;};
    const glm::vec3 expectedForward{std::sin(glm::radians(37.0f)),0,std::cos(glm::radians(37.0f))};
    const glm::vec3 expectedRight{expectedForward.z,0,-expectedForward.x};
    const auto verify=[&](const glm::vec3& position,const glm::vec2& scale)
    {
        Check(vectorsClose(lights->GetDirectionLights()[0].m_Direction,-expectedForward) &&
            vectorsClose(lights->GetPointLights()[1].m_Position,position) &&
            vectorsClose(lights->GetSpotLight()[0].m_Position,position) &&
            vectorsClose(lights->GetSpotLight()[0].m_Direction,expectedForward),"Light sync position/direction changed");
        const auto& current=lights->GetRectLights()[0];
        Check(vectorsClose(current.m_Position,position) && vectorsClose(current.m_Right,expectedRight) &&
            vectorsClose(current.m_Up,{0,1,0}) && vectorsClose(current.m_Normal,expectedForward) &&
            glm::length(current.m_WorldScale-scale)<1.e-5f,"Light sync Rect axes/absolute scale changed");
        const auto frame=lights->BuildRenderLightFrameData(lights->PrepareDirectionalLighting());
        for (unsigned kind=0;kind<types.size();++kind)
        {
            const auto& cookie=frame.cookies.data[VansLightCookieOffset(kind)+(kind==1?1:0)];
            Check(cookie.options.x>0 && vectorsClose(glm::vec3(cookie.worldToLight*glm::vec4(position,1)),{0,0,0}),
                "Light sync Cookie origin did not follow its owner");
            if (kind!=0) Check(vectorsClose(glm::vec3(cookie.worldToLight*glm::vec4(position+expectedRight,1)),{1,0,0}),
                "Light sync Cookie orientation changed");
        }
    };
    scene.SyncLightTransforms();verify({3,4,5},{2,3});
    Check(world->RemoveComponent(precedingComponent) && world->DestroyEntity(preceding),
        "Light sync dense-swap removal failed");
    // 组件稠密交换后仍从当前 header.owner 取 Transform，禁用不改变同步合同。
    Check(world->SetEntityActive(owner,false),"Light sync owner disable failed");
    for (auto component:components) Check(world->SetComponentEnabled(component,false),"Light sync component disable failed");
    auto moved=VansTransformStore::Read(ownerTransform);moved.m_Position={6,7,8};moved.m_Scale={-2,3,4};
    VansTransformStore::Write(ownerTransform,moved);scene.SyncLightTransforms();verify({6,7,8},{2,3});
    Check(vectorsClose(lights->GetPointLights()[0].m_Position,{-8,-7,-6}),"Light sync wrote a removed component's manager slot");
    // 父级 Resolve 已提交的世界位姿必须在同次灯光同步中生效。
    const auto parent=world->CreateEntity({"light-sync-parent","Parent"});
    const auto parentTransform=transform(parent,{10,20,30});
    auto parentValue=VansTransformStore::Read(parentTransform);parentValue.m_Rotation={0,0,0};parentValue.m_Scale={1,1,1};
    VansTransformStore::Write(parentTransform,parentValue);moved.m_Scale={2,3,4};VansTransformStore::Write(ownerTransform,moved);
    VansTransformGraph graph;
    Check(world->SetParent(owner,parent) && graph.SetParent(ownerTransform,parentTransform,VansTransformReparentMode::KeepLocal) &&
        graph.Resolve(),"Light sync parent Resolve failed");
    scene.SyncLightTransforms();verify({16,27,38},{2,3});
    parentValue.m_Position={30,40,50};VansTransformStore::Write(parentTransform,parentValue);
    graph.MarkWorldDirty(parentTransform);Check(graph.Resolve(),"Light sync parent movement Resolve failed");
    scene.SyncLightTransforms();verify({36,47,58},{2,3});
    const auto unavailable=world->CreateEntity({"light-sync-unavailable","No Transform"});
    Check(world->AddComponent(unavailable,VansRuntimeComponentType_PointLight,
        VansRuntimeLightComponent{lights,0,VansRuntimeLightKind::Point}).IsValid(),"Light sync missing-Transform registration failed");
    const auto invalid=world->CreateEntity({"light-sync-invalid","Invalid Bindings"});transform(invalid,{99,99,99});
    Check(world->AddComponent(invalid,VansRuntimeComponentType_SpotLight,VansRuntimeLightComponent{}).IsValid() &&
        world->AddComponent(invalid,VansRuntimeComponentType_RectLight,
            VansRuntimeLightComponent{lights,-1,VansRuntimeLightKind::Rect}).IsValid(),"Light sync invalid-binding fixture failed");
    scene.SyncLightTransforms();verify({36,47,58},{2,3});
    Check(vectorsClose(lights->GetPointLights()[0].m_Position,{-8,-7,-6}),"Light sync missing Transform changed a live light");
    std::cout<<"EDITOR_RUNTIME_LIGHT_TRANSFORM_SYNC_PASS kinds=4 shared_owner=4 dense_swap=1 disabled=preserved parent_moves=2 cookies=4 missing_transform=skipped invalid_bindings=skipped\n";
}

static void TestGafWindowPresentation(Vans::EditorAPI::EngineAPIImpl& api, const std::string& path)
{
    using namespace VansGraphics;
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60.0f;
    io.DisplaySize = ImVec2(2560, 1440);
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    VansEditorTheme::Apply(configuration, 1.5f);
    const auto before = api.OpenGAFAsset(path);
    Check(before.success && before.graph.available, "GAF presentation requires a real graph document");
    VansGameplayActionEditorWindow editor; editor.Open(path);
    const auto draw = [&](bool userLayout = false, ImGuiID activate = 0, ImGuiWindow* focus = nullptr)
    {
        ImGui::NewFrame();
        if (activate)
        {
            ImGui::FocusWindow(focus); GImGui->NavWindow = focus; GImGui->NavId = activate;
            GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
            GImGui->NavInputSource = ImGuiInputSource_Keyboard;
        }
        if (userLayout)
        {
            ImGui::SetNextWindowPos(ImVec2(60, 80), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(1400, 900), ImGuiCond_Always);
        }
        editor.ShowWindow(api); ImGui::Render();
    };
    draw(); draw();
    auto* window = ImGui::FindWindowByName("###GameplayActionEditor");
    Check(window && window->Size.x >= 2000 && window->Size.y >= 1000,
        "Real GAF Editor first opening collapsed into an auto-sized strip");
    Check(window->Pos.x >= 0 && window->Pos.y >= 0 && window->Pos.x + window->Size.x <= io.DisplaySize.x &&
        window->Pos.y + window->Size.y <= io.DisplaySize.y, "GAF default geometry escaped the native client");
    auto* tabs = GImGui->TabBars.GetByKey(window->GetID("##gaf-tabs"));
    Check(tabs != nullptr, "GAF document tabs were lost");
    ImVec2 graphHit; bool found = false;
    for (auto& tab : tabs->Tabs)
        if (std::string(ImGui::TabBarGetTabName(tabs, &tab)) == "Graph")
        { graphHit = ImVec2(tabs->BarRect.Min.x + tab.Offset + tab.Width * .5f, tabs->BarRect.GetCenter().y); found = true; }
    Check(found, "Existing ActionGraph has no Graph tab");
    io.AddMousePosEvent(graphHit.x, graphHit.y); draw();
    io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
    auto* selected = ImGui::TabBarFindTabByID(tabs, tabs->SelectedTabId);
    Check(selected && std::string(ImGui::TabBarGetTabName(tabs, selected)) == "Graph", "GAF Graph tab lost native mouse activation");
    const auto child = [&](const char* name) -> ImGuiWindow*
    {
        for (auto* candidate : GImGui->Windows)
            if (candidate->ParentWindow == window && std::strstr(candidate->Name, name)) return candidate;
        return nullptr;
    };
    auto* outline = child("##graph-outline"); auto* palette = child("##graph-palette");
    auto* canvas = child("##graph-canvas"); auto* inspector = child("##graph-inspector");
    auto* results = child("##graph-results");
    Check(outline && palette && canvas && inspector && results,
        "GAF graph lost an outline, palette, canvas, property or results region");
    Check(outline->Pos.y + outline->Size.y <= palette->Pos.y &&
        canvas->Pos.y + canvas->Size.y <= results->Pos.y &&
        results->Pos.y + results->Size.y <= window->Pos.y + window->Size.y &&
        palette->Pos.x + palette->Size.x <= canvas->Pos.x &&
        canvas->Pos.x + canvas->Size.x <= inspector->Pos.x,
        "GAF workspace regions overlap or hide the bottom results");
    const auto click = [&](ImVec2 point)
    {
        io.AddMousePosEvent(point.x, point.y); draw();
        io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
    };
    // 点击真实目录第一行；用真实作者文档计数和 Undo 验证重排没有丢掉原操作。
    const auto catalog = api.GetGAFGraphNodeCatalog();
    Check(!catalog.empty() && catalog.front().allowed, "GAF palette fixture has no allowed first node");
    click(ImVec2(palette->DC.CursorStartPos.x + 45 * 1.5f,
        palette->DC.CursorStartPos.y + ImGui::GetFontSize() + ImGui::GetStyle().ItemSpacing.y + configuration.style.rowHeight * 1.5f * .5f));
    const auto added = api.OpenGAFAsset(path);
    Check(added.graph.nodes.size() == before.graph.nodes.size() + 1 && added.graph.nodes.back().type == catalog.front().type,
        "Grouped GAF palette did not add the selected existing node type");
    Check(inspector->ContentSize.y > ImGui::GetTextLineHeight() * 3,
        "Selected GAF node has no visible inspector content");
    const float iconHeight = VansEditorTheme::Metrics().toolbarHeight - 4 * VansEditorTheme::ContentScale();
    click(ImVec2(window->DC.CursorStartPos.x + iconHeight * 1.5f + ImGui::GetStyle().ItemSpacing.x,
        window->DC.CursorStartPos.y + iconHeight * .5f));
    const auto undone = api.OpenGAFAsset(path);
    Check(undone.canonicalJson == before.canonicalJson, "GAF icon Undo did not restore palette addition");
    // 缩略导航只改变视图，不能把查看操作变成作者事务。
    const ImVec2 mapHit(canvas->InnerRect.Max.x - 20 * 1.5f, canvas->InnerRect.Max.y - 20 * 1.5f);
    io.AddMousePosEvent(mapHit.x, mapHit.y); draw();
    io.AddMouseButtonEvent(0, true); draw();
    Check(GImGui->ActiveId == canvas->GetID("##graph-minimap"), "GAF minimap test missed the real hit region");
    draw(); draw();
    std::vector<ImVec2> heldGeometry;
    for (const auto& vertex : canvas->DrawList->VtxBuffer) heldGeometry.push_back(vertex.pos);
    draw(); draw();
    Check(heldGeometry.size() == static_cast<std::size_t>(canvas->DrawList->VtxBuffer.Size),
        "Stationary minimap hold changed the canvas geometry count");
    for (int index = 0; index < canvas->DrawList->VtxBuffer.Size; ++index)
        Check(heldGeometry[index].x == canvas->DrawList->VtxBuffer[index].pos.x &&
            heldGeometry[index].y == canvas->DrawList->VtxBuffer[index].pos.y,
            "Stationary minimap hold continuously drifted the viewport");
    io.AddMouseButtonEvent(0, false); draw();
    Check(api.OpenGAFAsset(path).canonicalJson == undone.canonicalJson, "GAF minimap changed authoring data");
    draw(true); draw();
    Check(window->Pos.x == 60 && window->Pos.y == 80 && window->Size.x == 1400 && window->Size.y == 900,
        "Document default geometry overwrote the user's position or size");
    const auto after = api.OpenGAFAsset(path);
    Check(after.success && after.canonicalJson == before.canonicalJson && after.dirty == before.dirty,
        "Opening or resizing the GAF presentation changed author data");
    click(ImVec2(palette->DC.CursorStartPos.x + 45 * 1.5f,
        palette->DC.CursorStartPos.y + ImGui::GetFontSize() + ImGui::GetStyle().ItemSpacing.y + configuration.style.rowHeight * 1.5f * .5f));
    const auto pending = api.OpenGAFAsset(path);
    Check(pending.dirty && pending.graph.nodes.size() == before.graph.nodes.size() + 1,
        "Collapsed close fixture needs an actual unsaved GAF graph edit");
    ImGui::SetWindowCollapsed(window, true, ImGuiCond_Always); draw();
    Check(window->Collapsed, "GAF close fixture did not collapse the real document window");
    click(ImVec2(window->Pos.x + window->Size.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * .5f,
        window->Pos.y + ImGui::GetStyle().FramePadding.y + ImGui::GetFontSize() * .5f));
    auto* closePrompt = ImGui::FindWindowByName("Unsaved GAF Asset");
    Check(closePrompt && closePrompt->Active && closePrompt->ParentWindow == window &&
        std::strcmp(ImGui::GetWindowDisplayName(closePrompt), u8"未保存的 GAF 资源") == 0,
        "Collapsed GAF close lost its owner-scoped confirmation");
    draw(false, closePrompt->GetID("Cancel"), closePrompt); draw();
    Check(editor.IsOpen() && GImGui->OpenPopupStack.empty() &&
        api.OpenGAFAsset(path).canonicalJson == pending.canonicalJson,
        "Cancelling a collapsed GAF close lost its document or draft");
    Check(api.UndoGAFAsset(path).success && api.OpenGAFAsset(path).canonicalJson == before.canonicalJson,
        "Collapsed GAF close fixture failed to restore author data");
    editor.Close();
    std::cout << "EDITOR_GAF_PRESENTATION_PASS real_window=1 first_size=usable graph_tab=mouse regions=5 palette=actual_add undo=actual_icon minimap=actual_hit+stationary_hold+view_only user_layout=preserved authoring=restored collapsed_close=owner_modal+cancel+draft_retained\n";
}

static void TestProjectSettingsPresentationContract(Vans::EditorAPI::EngineAPIImpl& api)
{
    using namespace VansGraphics;
    const auto original = api.GetProjectConfigSnapshot();
    Check(original.projectLoaded, "Settings presentation needs an isolated project");
    Check(api.SaveProjectDocuments().success, "Settings fixture initial save failed");
    const auto file = std::filesystem::path(original.projectRootPath) / "ForestProject.json";
    const auto bytes = [&]() {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    const auto diskBefore = bytes();
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    const bool originalOpen = VansEditorWindow::IsWindowOpen(VansEditorWindowId::ProjectSettings);
    struct RestoreOpen {
        bool open;
        ~RestoreOpen() { *VansEditorWindow::WindowOpenState(VansEditorWindowId::ProjectSettings) = open; }
    } restoreOpen{originalOpen};
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::ProjectSettings) = true;
    for (float scale : {1.0f, 1.5f, 2.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* value) { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60.0f;
        io.DisplaySize = ImVec2(2560, 1800); io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        VansEditorDebugViewState debug;
        VansProjectSettingsWindow editor(debug);
        ImGuiWindow* window = nullptr;
        float width = 760.0f;
        const auto draw = [&](ImGuiID activate = 0, bool input = false) {
            ImGui::NewFrame();
            if (activate) {
                ImGui::FocusWindow(window); GImGui->NavWindow = window; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavActivateFlags = input ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width * scale, 740.0f * scale), ImGuiCond_Always);
            editor.ShowWindow(api); ImGui::Render();
        };
        draw(); draw();
        window = ImGui::FindWindowByName("Project Settings");
        auto* tabs = GImGui->TabBars.GetByKey(window->GetID("ProjectSettingsTabs"));
        Check(tabs && tabs->Tabs.Size == 8, "Settings category lost from real window");
        // 通过原生 Tab ID 驱动全部分类，窄窗口和 DPI 不应造成横向内容溢出。
        for (float logicalWidth : {760.0f, 420.0f}) {
            width = logicalWidth;
            for (int index = 0; index < tabs->Tabs.Size; ++index) {
                const auto id = tabs->Tabs[index].ID;
                draw(id); draw(); draw();
                Check(tabs->SelectedTabId == id, "Settings tab keyboard navigation failed");
                std::cout << "EDITOR_SETTINGS_LAYOUT scale=" << scale << " width=" << width
                    << " tab=" << index << " content=" << window->ContentSize.x << " inner=" << window->InnerRect.GetWidth() << '\n';
                Check(window->ContentSize.x <= window->InnerRect.GetWidth() + 1.0f,
                    "Settings page overflowed horizontal content bounds");
                if (index == 6) {
                    auto* gafTabs = GImGui->TabBars.GetByKey(ImHashStr("GAFProjectConfigurationTabs", 0, id));
                    Check(gafTabs && gafTabs->Tabs.Size == 4,
                        "Reconstructed settings window lost GAF categories for the same project");
                    for (const auto& gafTab : gafTabs->Tabs) {
                        draw(gafTab.ID); draw(); draw();
                        Check(gafTabs->SelectedTabId == gafTab.ID &&
                            window->ContentSize.x <= window->InnerRect.GetWidth() + 1.0f,
                            "GAF category navigation or compact width failed");
                    }
                }
                if (index == 2 && logicalWidth == 760.0f)
                    Check(window->ContentSize.y < 42.0f * VansEditorTheme::Metrics().rowHeight,
                        "Rendering settings hidden labels inflated the compact vertical layout");
            }
        }
        Check(bytes() == diskBefore && !api.GetProjectConfigSnapshot().dirty,
            "Browsing settings changed project configuration");
        width = 760;
        const auto general = tabs->Tabs[0].ID;
        draw(general); draw();
        const auto enterField = [&](const char* label, const std::string& text, ImGuiID scope) {
            const auto inputId = ImHashStr(label, 0, scope);
            draw(inputId, true); draw();
            Check(GImGui->ActiveId == inputId, "Settings field lost original input ID");
            io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); draw();
            io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
            // ImGui 将按键释放和字符输入分帧消费；待字符帧到达后再检查真实输入状态。
            io.AddInputCharactersUTF8(text.c_str()); draw(); draw();
            if (!GImGui->InputTextState.TextA.Data || std::string(GImGui->InputTextState.TextA.Data) != text)
                throw std::runtime_error(std::string("Settings keyboard text mismatch: ") + label + " expected=" + text +
                    " actual=" + (GImGui->InputTextState.TextA.Data ? GImGui->InputTextState.TextA.Data : "<none>"));
            io.AddKeyEvent(ImGuiKey_Enter, true); draw();
            io.AddKeyEvent(ImGuiKey_Enter, false); draw();
        };
        const auto enterScene = [&](const char* text) { enterField("Default Scene", text, general); };
        const std::string scene = "Scenes/FrostEdSettingsContract.json";
        enterScene(scene.c_str());
        Check(api.GetProjectConfigSnapshot().defaultScene == original.defaultScene && bytes() == diskBefore,
            "Editing a settings field bypassed Apply");
        draw(ImHashStr("Apply Default Scene", 0, general)); draw();
        Check(api.GetProjectConfigSnapshot().defaultScene == scene && api.GetProjectConfigSnapshot().dirty && bytes() == diskBefore,
            "Settings Apply did not preserve memory/disk separation");
        draw(window->GetID("Save Project Documents")); draw();
        Check(!api.GetProjectConfigSnapshot().dirty && bytes() != diskBefore,
            "Settings Save button failed to persist applied configuration");
        enterScene(original.defaultScene.c_str());
        draw(ImHashStr("Apply Default Scene", 0, general)); draw();
        draw(window->GetID("Save Project Documents")); draw();
        Check(api.GetProjectConfigSnapshot().defaultScene == original.defaultScene && bytes() == diskBefore,
            "Settings UI did not restore the isolated project");

        // 路径、物理字段走原生输入和按钮，观察真实 Project API 与磁盘，避免只验证外观。
        const auto paths = tabs->Tabs[1].ID;
        draw(paths); draw();
        using Snapshot = Vans::EditorAPI::ProjectConfigSnapshot;
        struct PathField { const char* label; std::string Snapshot::* value; std::string candidate; };
        const auto suffix = std::to_string(static_cast<int>(scale * 100));
        const std::array<PathField, 5> pathFields{{
            {"Assets Root", &Snapshot::assetsRoot, "Assets/Contract" + suffix},
            {"Artifact Root", &Snapshot::importedArtifactRoot, "Library/ContractArtifacts" + suffix},
            {"Render Settings", &Snapshot::renderSettingsPath, "ProjectSettings/ContractRender" + suffix + ".json"},
            {"Physics Settings", &Snapshot::physicsSettingsPath, "ProjectSettings/ContractPhysics" + suffix + ".json"},
            {"Collision Layers", &Snapshot::collisionLayerSettingsPath, "ProjectSettings/ContractLayers" + suffix + ".json"}
        }};
        const auto applyPaths = ImHashStr("Apply Paths", 0, paths);
        for (const auto& field : pathFields) {
            const auto stateBefore = api.GetProjectConfigSnapshot().stateId;
            enterField(field.label, "../OutsideProject.json", paths);
            draw(applyPaths); draw();
            const auto rejected = api.GetProjectConfigSnapshot();
            Check(rejected.stateId == stateBefore && !rejected.dirty && bytes() == diskBefore,
                "Invalid path input mutated applied project state or disk");
            enterField(field.label, original.*(field.value), paths);
        }
        for (const auto& field : pathFields) enterField(field.label, field.candidate, paths);
        Check(!api.GetProjectConfigSnapshot().dirty && bytes() == diskBefore,
            "Editing path drafts bypassed Apply");
        draw(applyPaths); draw();
        auto appliedPaths = api.GetProjectConfigSnapshot();
        Check(bytes() == diskBefore, "Path Apply wrote before explicit Save");
        Check(appliedPaths.dirty, "Path Apply did not publish the valid draft");
        for (const auto& field : pathFields)
            Check(appliedPaths.*(field.value) == field.candidate, "Path Apply dropped an existing field");
        draw(window->GetID("Save Project Documents")); draw();
        Check(!api.GetProjectConfigSnapshot().dirty && bytes() != diskBefore,
            "Path Save did not persist applied paths");
        for (const auto& field : pathFields) enterField(field.label, original.*(field.value), paths);
        draw(applyPaths); draw(); draw(window->GetID("Save Project Documents")); draw();
        Check(!api.GetProjectConfigSnapshot().dirty && bytes() == diskBefore,
            "Path UI failed to restore the isolated project configuration");

        const auto physics = tabs->Tabs[5].ID;
        draw(physics); draw();
        const auto timingBefore = api.GetProjectPhysicsTiming();
        const auto sameTiming = [](const auto& lhs, const auto& rhs) {
            return lhs.fixedTimeStep == rhs.fixedTimeStep && lhs.maximumSubsteps == rhs.maximumSubsteps &&
                lhs.clothFixedTimeStep == rhs.clothFixedTimeStep && lhs.clothMaximumSteps == rhs.clothMaximumSteps;
        };
        const auto physicsPath = std::filesystem::path(original.projectRootPath) / original.physicsSettingsPath;
        const auto physicsBytes = [&]() {
            std::ifstream stream(physicsPath, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        };
        const auto physicsDiskBefore = physicsBytes();
        const auto applyPhysics = ImHashStr("Apply Physics", 0, physics);
        enterField("Maximum Substeps", "0", physics);
        draw(applyPhysics); draw();
        Check(sameTiming(api.GetProjectPhysicsTiming(), timingBefore) && physicsBytes() == physicsDiskBefore &&
            !api.GetProjectConfigSnapshot().dirty, "Invalid physics draft was applied or saved");
        enterField("Fixed Timestep", "0.01", physics);
        enterField("Maximum Substeps", "6", physics);
        enterField("Cloth Fixed Time Step", "0.005", physics);
        enterField("Cloth Maximum Steps", "4", physics);
        Check(sameTiming(api.GetProjectPhysicsTiming(), timingBefore), "Physics input bypassed Apply");
        draw(applyPhysics); draw();
        const auto timingAfter = api.GetProjectPhysicsTiming();
        Check(timingAfter.fixedTimeStep == .01f && timingAfter.maximumSubsteps == 6 &&
            timingAfter.clothFixedTimeStep == .005f && timingAfter.clothMaximumSteps == 4 &&
            api.GetProjectConfigSnapshot().dirty && physicsBytes() == physicsDiskBefore,
            "Physics Apply changed values or violated memory/disk separation");
        draw(window->GetID("Save Project Documents")); draw();
        Check(!api.GetProjectConfigSnapshot().dirty && physicsBytes() != physicsDiskBefore,
            "Physics Save did not persist applied timing");
        const auto floatText = [](float value) { char text[32]; std::snprintf(text, sizeof(text), "%.9g", value); return std::string(text); };
        enterField("Fixed Timestep", floatText(timingBefore.fixedTimeStep), physics);
        enterField("Maximum Substeps", std::to_string(timingBefore.maximumSubsteps), physics);
        enterField("Cloth Fixed Time Step", floatText(timingBefore.clothFixedTimeStep), physics);
        enterField("Cloth Maximum Steps", std::to_string(timingBefore.clothMaximumSteps), physics);
        draw(applyPhysics); draw(); draw(window->GetID("Save Project Documents")); draw();
        Check(sameTiming(api.GetProjectPhysicsTiming(), timingBefore) && physicsBytes() == physicsDiskBefore &&
            bytes() == diskBefore && !api.GetProjectConfigSnapshot().dirty, "Physics UI failed to restore original timing");

        draw(general); draw(); enterScene("Scenes/UnappliedDraft.json");
        draw(paths); draw();
        editor.ResetProjectDrafts(); draw();
        draw(general); draw();
        const auto inputId = ImHashStr("Default Scene", 0, general);
        draw(inputId, true); draw();
        Check(GImGui->ActiveId == inputId && GImGui->InputTextState.TextA.Data &&
            std::string(GImGui->InputTextState.TextA.Data) == original.defaultScene && bytes() == diskBefore &&
            !api.GetProjectConfigSnapshot().dirty,
            "Project close/reset retained an unapplied window draft or changed project data");
        std::cout << "EDITOR_SETTINGS_PRESENTATION_PASS scale=" << scale
            << " categories=8 gaf_subcategories=4 widths=2 original_id=1 keyboard_edit=1 apply_memory=1 save_disk=1 restore=1"
            << " paths=5 rejected_paths=5 physics_fields=4 invalid_physics=1 project_draft_reset=1\n";
    }
}

static void TestComponentInspectorPresentationContract(Vans::EditorAPI::IEngineEditorAPI& api)
{
    using namespace Vans;
    using namespace VansGraphics;
    using Value = VansSerializedValue;
    using Json = nlohmann::ordered_json;
    VansSceneData scene;
    scene.sceneGuid = VansAssetGuid::New();
    scene.settings = VansSceneSchema::MakeDefaultSettings();
    VansSceneEntityData entity;
    entity.id = VansAssetGuid::New(); entity.name = "Component form";
    entity.components.push_back(VansSceneSchema::MakeTransform()); scene.entities.push_back(entity);
    const auto base = DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(scene));
    const auto beforeSelection = VansEditorSelectionService::Get().Snapshot();
    struct RestoreSelection
    {
        EditorSelectionSnapshot before;
        ~RestoreSelection() { VansEditorSelectionService::Get().Apply(EditorSelectionOperation::Replace,
            before.objects, before.active, "ComponentInspectorContractRestore"); }
    } restoreSelection{beforeSelection};
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    Json inventory = Json::array(), overflow = Json::array(), invalidFixtures = Json::array(); unsigned draws = 0;
    for (const float scale : {1.0f, 1.5f})
    {
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = ImVec2(4000, 16000); io.DeltaTime = 1.0f/60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    VansEditorTheme::Apply(configuration, scale);
    VansEditorSceneDocumentSession documents;
    VansInspectorWindow inspector(static_cast<Vans::EditorAPI::IAudioEditorAPI&>(api), documents);
    for (const auto& descriptor : VansComponentTypeCatalog::All())
    {
        if (!descriptor.sceneAuthoringSupported) continue;
        const std::string type(descriptor.authoringType);
        auto root = base;
        auto& authored = FindObjectField(root, "entities")->arrayItems.front();
        SetSerializedObjectField(authored, "name", Value::String(type + " fields"));
        auto& components = FindObjectField(authored, "components")->arrayItems;
        Value data = type == "Transform" ? *FindObjectField(components.front(), "data") :
            VansComponentTypeCatalog::CreateDefaultData(type);
        // 导入/领域工具拥有的非 Addable 组件没有 catalog factory；场景 fixture 使用其现行作者字段。
        if (type == "ModelRenderer") SetSerializedObjectField(data, "model", Value::Object({{"guid", Value::String(VansAssetGuid::New().ToString())}}));
        if (type == "Cloth" || type == "HairPhysics")
        {
            auto renderer = VansComponentTypeCatalog::CreateDefaultData("ModelRenderer");
            SetSerializedObjectField(renderer, "model", Value::Object({{"guid", Value::String(VansAssetGuid::New().ToString())}}));
            components.push_back(Value::Object({{"id", Value::String(VansAssetGuid::New().ToString())},
                {"type", Value::String("ModelRenderer")}, {"version", Value::Int(1)}, {"enabled", Value::Bool(true)}, {"data", renderer}}));
            if (type == "Cloth") SetSerializedObjectField(*FindObjectField(data, "meshBinding"),
                "geometryFingerprint", Value::String("0123456789abcdef"));
        }
        if (type == "MultiMeshRoot") data = Value::Object({{"model", Value::Object({{"guid", Value::String(VansAssetGuid::New().ToString())}})}, {"submeshCount", Value::Int(2)}});
        if (type == "Timeline") data = Value::Object({{"timeline", Value::Object({{"guid", Value::String(VansAssetGuid::New().ToString())}})},
            {"playOn", Value::String("Manual")}, {"bindingRootMode", Value::String("OwnerRelative")}, {"loopMode", Value::String("None")},
            {"loopCount", Value::Int(1)}, {"playbackSpeed", Value::Float(1)}, {"restoreStateOnStop", Value::Bool(true)},
            {"bindingOverrides", Value::Array({})}, {"parameters", Value::Object({})}});
        if (type == "UIController") data = Value::Object({{"preload", Value::Array({})}, {"autoOpen", Value::Array({})}});
        if (type == "AIAgent") data = Value::Object({{"behavior", Value::Object({{"guid", Value::String(VansAssetGuid::New().ToString())}})},
            {"targetTag", Value::String("Player")}, {"readyAnimationState", Value::String("Ready")}, {"movementParameter", Value::String("Speed")},
            {"idleSpeedThreshold", Value::Float(.1)}, {"runSpeedThreshold", Value::Float(3)}, {"maxMovementState", Value::Int(2)},
            {"sight", Value::Object({{"enabled", Value::Bool(true)}, {"blackboardKey", Value::String("VisibleTarget")},
                {"range", Value::Float(30)}, {"horizontalFovDegrees", Value::Float(120)}, {"eyeHeight", Value::Float(1.6)},
                {"loseTargetGraceSeconds", Value::Float(1)}, {"occlusionLayer", Value::String("Default")}})}});
        if (type != "Transform") components.push_back(Value::Object({{"id", Value::String(VansAssetGuid::New().ToString())},
            {"type", Value::String(type)}, {"version", Value::Int(1)}, {"enabled", Value::Bool(true)}, {"data", data}}));
        auto document = VansSceneDocument::CreateInMemory(root, {}, error);
        if (!document) { if (scale == 1.0f) invalidFixtures.push_back({{"component",type},{"error",error}}); continue; }
        documents.ReplaceDocument(std::move(document), {});
        VansEditorSelectionService::Get().SelectEntity(entity.id.ToString(), "ComponentInspectorContract");
        const auto stable = documents.Document()->CreateSnapshot();
        Json fields = Json::array();
        const auto collect = [&](const auto& self, const Value& value, const std::string& pointer) -> void
        {
            fields.push_back(pointer);
            for (const auto& [name, child] : value.objectFields) self(self, child, pointer+"/"+name);
            for (std::size_t i=0;i<value.arrayItems.size();++i) self(self, value.arrayItems[i], pointer+"/"+std::to_string(i));
        };
        collect(collect, data, "");
        if (scale == 1.0f) inventory.push_back({{"component",type},{"default_factory",descriptor.defaultDataFactory!=nullptr},{"fields",fields}});
            for (const float width : {200.0f,280.0f,420.0f,760.0f})
                for (const float height : {12000.0f,640.0f})
                {
                    for (unsigned frame=0;frame<3;++frame)
                    {
                        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);
                        ImGui::SetNextWindowSize(ImVec2(width*scale,height*scale),ImGuiCond_Always);
                        static_cast<VansBaseWindowComponent&>(inspector).ShowWindow(api); ImGui::Render(); ++draws;
                    }
                    for (auto* window : GImGui->Windows)
                    {
                        if (!window->Active || (std::strcmp(window->Name,"Inspector") && !std::strstr(window->Name,"/EntityProperties_"))) continue;
                        if (window->ContentSize.x > window->InnerRect.GetWidth()+1.0f)
                            overflow.push_back({{"component",type},{"scale",scale},{"width",width},{"height",height},
                                {"window",window->Name},{"content",window->ContentSize.x},{"available",window->InnerRect.GetWidth()}});
                        if (std::strstr(window->Name,"/EntityProperties_"))
                            Check(window->ClipRect.GetHeight()>0, "Inspector controls displaced their entire scroll body");
                    }
                    Check(documents.Document()->CurrentStateId()==stable.stateId &&
                        SerializedValuesEqual(documents.Document()->CreateSnapshot().Root(),stable.Root()) &&
                        !documents.EditService()->CanUndo(), (type+" display changed the document or history").c_str());
                }
    }
    }
    std::cout << "EDITOR_COMPONENT_INSPECTOR_INVENTORY " << inventory.dump() << '\n';
    std::cout << "EDITOR_COMPONENT_INSPECTOR_OVERFLOW " << overflow.dump() << '\n';
    std::cout << "EDITOR_COMPONENT_INSPECTOR_INVALID_FIXTURES " << invalidFixtures.dump() << '\n';
    Check(invalidFixtures.empty(), "Component Inspector fixture does not satisfy the owning scene schema");
    Check(overflow.empty(), "Component Inspector exceeded its available width; see overflow inventory");
    Check(draws > 0, "No authorable component was drawn");
    std::cout << "EDITOR_COMPONENT_INSPECTOR_PASS types=" << inventory.size() << " scales=2 widths=4 heights=2 frames=" << draws << " authored_unchanged=1\n";
}

static void TestAssetInspectorContract(Vans::EditorAPI::IEngineEditorAPI& api, bool particlesOnly = false, bool wetness = false)
{
    using namespace Vans;
    using namespace VansGraphics;
    VansRenderPassAsset asset;
    asset.passId = "editor.capacity";
    asset.shaders = {VansAssetGuid::New()};
    VansRenderTargetAsset target;
    target.name = "color";
    target.width = target.height = 256;
    target.usage = RenderTargetColorAttachment;
    asset.targets = {target};
    for (std::uint32_t index = 1; index <= 16; ++index)
        asset.buffers.push_back({"buffer" + std::to_string(index), "uniformInput", "custom", index, 16, 1});
    const auto textureGuid = VansAssetGuid::New();
    for (std::uint32_t index = 1; index <= 15; ++index)
        asset.textures.push_back({"texture" + std::to_string(index), textureGuid, index + 16});
    std::filesystem::path path;
    std::string error;
    std::shared_ptr<VansOpenAssetDocument> document;
    auto& selection = VansEditorSelectionService::Get();
    const auto beforeSelection = selection.Snapshot();
    struct RestoreSelection
    {
        EditorSelectionSnapshot before;
        ~RestoreSelection()
        {
            VansEditorSelectionService::Get().Apply(EditorSelectionOperation::Replace,
                before.objects, before.active, "RenderPassContractRestore");
        }
    } restore{beforeSelection};
    VansEditorConfiguration configuration;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(2000, 2400);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    VansEditorTheme::Apply(configuration, 1.0f);
    VansEditorSceneDocumentSession sceneDocuments;
    VansInspectorWindow inspector(static_cast<Vans::EditorAPI::IAudioEditorAPI&>(api), sceneDocuments);
    ImGuiWindow* body = nullptr;
    const auto draw = [&](const char* collection = nullptr, const char* caption = nullptr,
        ImGuiID activate = 0, ImGuiWindow* navigation = nullptr) {
        ImGui::NewFrame();
        if (caption)
        {
            auto* shell = ImGui::FindWindowByName("Inspector");
            ImGuiID id = ImHashStr(path.u8string().c_str(), 0, shell->ID);
            const std::string pointer = std::string("/asset/") + collection;
            id = ImHashStr(pointer.c_str(), 0, id);
            id = ImHashStr(InspectorControls::FriendlyLabel(collection).c_str(), 0, id);
            id = ImHashStr(caption, 0, id);
            activate = id;
        }
        if (activate)
        {
            ImGui::FocusWindow(navigation ? navigation : body);
            GImGui->NavWindow = navigation ? navigation : body;
            GImGui->NavId = activate;
            GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
            GImGui->NavInputSource = ImGuiInputSource_Keyboard;
        }
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(900, 2100), ImGuiCond_Always);
        static_cast<VansBaseWindowComponent&>(inspector).ShowWindow(api);
        ImGui::Render();
        for (auto* child : GImGui->Windows)
            if (child->Active && std::strstr(child->Name, "/AssetProperties_"))
                body = child;
    };
    const auto objectId = [](ImGuiID parent, const char* pointer) {
        return ImHashStr("##Object", 0, ImHashStr(pointer, 0, parent));
    };
    const auto openAsset = [&](const char* filename, VansSerializedValue source) {
        path = std::filesystem::temp_directory_path() / filename;
        document = VansAssetDocumentRegistry::Get().CreateInMemory(path, source,
            VansSerializedValue::Object({}), false, error);
        Check(document != nullptr, error.c_str());
        selection.SelectAsset(path, "AssetInspectorContract");
        draw(); draw(); draw();
        Check(SerializedValuesEqual(document->sourceDocument.SerializedRootSnapshot(), source),
            "Opening an asset Inspector changed the authored source");
    };
    const auto rootId = [&]() {
        return ImHashStr(path.u8string().c_str(), 0, ImGui::FindWindowByName("Inspector")->ID);
    };
    using Value = VansSerializedValue;
    const auto checkMaterialFields = [&] {
        VansMaterialAuthoringAsset asset;
        asset.guid = VansAssetGuid::New().ToString();
        asset.SetShader(wetness ? "ac681341-3387-5905-8480-50e83ed1a74f" : VansBuiltInAssetCatalog::LitShader);
        const auto snapshot = api.GetShaderAuthoringSchema(asset.ShaderGuid().ToString());
        Check(snapshot.definition != nullptr, snapshot.message.c_str());
        const auto& shader = *snapshot.definition;
        if (wetness)
        {
            const auto* field = shader.FindField("Wetness");
            Check(field && std::abs(ReadSerializedNumber(field->defaultValue) - .4) < 1.e-5,
                "Wetness default is not reflected");
            SetSerializedObjectField(asset.parameters, "Wetness", Value::Float(0.));
        }
        SetSerializedObjectField(asset.parameters, "alphaTest", Value::Bool(false));
        openAsset("EditorTypedValues.mat", WriteMaterialAuthoringAssetRoot(asset));
        const auto control = [&](const char* key, const char* caption) {
            draw(nullptr, nullptr, ImHashStr(caption, 0, ImHashStr(key, 0, rootId())));
        };
        const auto read = [&] {
            VansMaterialAuthoringAsset current;
            Check(ReadMaterialAuthoringAsset(document->sourceDocument.SerializedRootSnapshot(), current, error), error.c_str());
            return current;
        };
        if (wetness)
        {
            control("Wetness", u8"还原");
            Check(!FindObjectField(read().parameters, "Wetness"), "Wetness reset was not drawn or did not remove override");
            Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success, "Wetness undo failed");
            auto restored = read();
            const auto* value = FindObjectField(restored.parameters, "Wetness");
            Check(value && ReadSerializedNumber(*value) == 0.0, "Explicit zero lost after Undo");
            const auto lit = api.GetShaderAuthoringSchema(VansBuiltInAssetCatalog::LitShader);
            Check(lit.definition != nullptr, "Missing standard shader for transfer");
            const auto dropped = ChangeMaterialShader(restored, shader, VansBuiltInAssetCatalog::LitShader, *lit.definition);
            Check(dropped == std::vector<std::string>{"Wetness"}, "Shader change did not report unmatched overrides");
            Check(!FindObjectField(restored.parameters, "Wetness") &&
                FindObjectField(restored.parameters, "alphaTest") &&
                !ReadSerializedBoolField(restored.parameters, "alphaTest", true), "Wrong cross-shader transfer");
        }
        control("alphaTest", shader.FindField("alphaTest")->label.c_str());
        Check(ReadSerializedBoolField(read().parameters, "alphaTest", false) &&
            !FindObjectField(read().parameters, "doubleSided"), "Independent boolean edit failed");
        control("doubleSided", shader.FindField("doubleSided")->label.c_str());
        Check(ReadSerializedBoolField(read().parameters, "doubleSided", false), "Second boolean edit failed");
        Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success, "Material Undo failed");
        Check(!FindObjectField(read().parameters, "doubleSided") &&
            ReadSerializedBoolField(read().parameters, "alphaTest", false), "Undo changed another field");
        std::cout << "EDITOR_MATERIAL_FIELDS_PASS wetness=" << wetness << " independent=2 undo=1\n";
    };
    if (wetness) { checkMaterialFields(); return; }
    const auto particleSchema = api.GetParticleAuthoringSchema();
    const auto* particleDefault = FindObjectField(particleSchema.defaults, "asset");
    const auto* emitterDefault = FindObjectField(particleSchema.defaults, "emitter");
    const auto* modules = FindObjectField(particleSchema.defaults, "modules");
    Check(particleDefault && emitterDefault && modules && modules->arrayItems.size() == 16,
        "Particle Editor did not receive the complete module catalog");
    nlohmann::json fields = nlohmann::json::array();
    std::size_t references = 0;
    for (const auto& field : particleSchema.fields)
    {
        fields.push_back({{"path", field.pathPattern}, {"choices", field.choices},
            {"limits", field.hasLimits}, {"minimum", field.minimum}, {"maximum", field.maximum},
            {"textureReference", field.textureReference}});
        if (!field.textureReference) continue;
        const std::string prefix = "/emitters/*";
        Check(field.pathPattern.rfind(prefix, 0) == 0, "Particle texture reference has an invalid owner path");
        auto relative = field.pathPattern.substr(prefix.size());
        std::replace(relative.begin(), relative.end(), '*', '0');
        const auto* stored = FindSerializedPointer(*emitterDefault, relative);
        Check(stored && stored->kind == Value::Kind::String &&
            InspectorControls::ParticleAssetIsTextureReference(particleSchema, "/asset/emitters/0" + relative),
            "Particle texture metadata did not reach its canonical serialized field and Inspector control");
        ++references;
    }
    Check(references == 7, "Particle texture metadata omitted a renderer texture input");
    openAsset("EditorParticleForms.particle", *particleDefault);
    draw("emitters", "Add Item");
    const auto particleRoot = document->sourceDocument.SerializedRootSnapshot();
    const auto* emitters = FindObjectField(particleRoot, "emitters");
    Check(emitters && emitters->arrayItems.size() == 1 &&
        SerializedValuesEqual(emitters->arrayItems.front(), *emitterDefault),
        "Particle Add Item did not use the canonical emitter constructor defaults");
    std::cout << "EDITOR_M6_PARTICLE_CATALOG " << nlohmann::json{
        {"fields", fields}, {"defaults", EncodeSerializedValueJson<nlohmann::json>(particleSchema.defaults)}}.dump() << '\n';
    const auto* elements = FindObjectField(particleSchema.defaults, "arrayElements");
    Check(elements != nullptr, "Particle collection constructor catalog is missing");
    openAsset("EditorParticleCollections.particle", Value::Object({{"emitters", Value::Array({Value::Object({
        {"outputs", Value::Array({Value::Object({{"spriteCard", Value::Object({{"sequences", Value::Array({})}})}})})},
        {"initialize", Value::Array({Value::Object({{"module", Value::String("InitColor")},
            {"alphaScales", Value::Array({})}})})}})})}}));
    const auto arrayId = [](ImGuiID parent, const char* pointer, const char* label) {
        return ImHashStr(label, 0, ImHashStr(pointer, 0, parent));
    };
    const auto emitterArrayId = arrayId(rootId(), "/asset/emitters", "Emitters");
    const auto emitterId = objectId(emitterArrayId, "/asset/emitters/0");
    const auto outputsId = arrayId(emitterId, "/asset/emitters/0/outputs", "Outputs");
    const auto rendererId = objectId(outputsId, "/asset/emitters/0/outputs/0");
    const auto cardId = objectId(rendererId, "/asset/emitters/0/outputs/0/spriteCard");
    const auto sequenceId = arrayId(cardId, "/asset/emitters/0/outputs/0/spriteCard/sequences", "Sequences");
    draw(nullptr, nullptr, ImHashStr("Add Item", 0, sequenceId));
    auto collections = document->sourceDocument.SerializedRootSnapshot();
    const auto* sequence = FindSerializedPointer(collections, "/emitters/0/outputs/0/spriteCard/sequences/0");
    Check(sequence && SerializedValuesEqual(*sequence, *FindObjectField(*elements, "sequences")),
        "Empty Particle sequence collection did not offer a canonical Add Item");
    const auto initializeId = arrayId(emitterId, "/asset/emitters/0/initialize", "Initialize");
    const auto colorId = objectId(initializeId, "/asset/emitters/0/initialize/0");
    const auto scalesId = arrayId(colorId, "/asset/emitters/0/initialize/0/alphaScales", "Alpha Scales");
    draw(nullptr, nullptr, ImHashStr("Add Item", 0, scalesId));
    collections = document->sourceDocument.SerializedRootSnapshot();
    const auto* scale = FindSerializedPointer(collections, "/emitters/0/initialize/0/alphaScales/0");
    Check(scale && SerializedValuesEqual(*scale, *FindObjectField(*elements, "alphaScales")),
        "Empty Particle alpha curve collection did not offer a canonical Add Item");
    Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success &&
        FindSerializedPointer(document->sourceDocument.SerializedRootSnapshot(),
            "/emitters/0/initialize/0/alphaScales")->arrayItems.empty(),
        "Particle alpha curve Add Item could not be undone independently");
    Check(VansAssetDocumentEditService::Redo(document->sourceDocument).success &&
        SerializedValuesEqual(document->sourceDocument.SerializedRootSnapshot(), collections),
        "Particle alpha curve Add Item could not be redone exactly");
    std::cout << "EDITOR_M6_PARTICLE_FIELDS_PASS modules=16 texture_references=7 emitter_constructor=1 empty_collections=2 history=1\n";
    {
        using InspectorControls::ParticleStage;
        using InspectorControls::ParticleStageContains;
        using InspectorControls::ParticleOutputFieldVisible;
        Check(ParticleStageContains(ParticleStage::All,"outputs") &&
            ParticleStageContains(ParticleStage::Spawn,"maxParticles") &&
            ParticleStageContains(ParticleStage::Initialize,"initialize") &&
            !ParticleStageContains(ParticleStage::Initialize,"update") &&
            ParticleStageContains(ParticleStage::Update,"update") &&
            ParticleStageContains(ParticleStage::Output,"outputs") &&
            !ParticleStageContains(ParticleStage::Output,"spawn"), "Particle stage filter leaked another stage");
        {
            using namespace InspectorControls;
            Value curve=Value::Object({{"mode",Value::String("Curve")},{"value",Value::Float(.25)},
                {"keys",Value::Array({})},{"minKeys",Value::Array({})},{"maxKeys",Value::Array({})}});
            SeedParticleCurve(curve);
            auto& values=*FindObjectField(curve,"keys");
            Check(values.arrayItems.size()==2 && ParticleCurveFieldVisible(curve,"keys") &&
                !ParticleCurveFieldVisible(curve,"min") && !ParticleCurveFieldVisible(curve,"maxKeys"),
                "Curve mode did not seed and select its own keys");
            *FindSerializedPointer(values,"/1/value")=Value::Float(.75);
            Check(InsertParticleKey(values,false,.5f,1)==1 && FindSerializedPointer(values,"/1/value")->floatValue==.5 &&
                InsertParticleKey(values,false,.5f,1)==-1 && InsertParticleKey(values,false,2,1)==-1 &&
                InsertParticleKey(values,false,2,3600)==3 && FindSerializedPointer(values,"/3/value")->floatValue==.75,
                "Curve insertion lost its slope, endpoint, or time bounds");
            *FindObjectField(curve,"mode")=Value::String("RandomBetweenCurves");
            SeedParticleCurve(curve);
            Check(FindObjectField(curve,"minKeys")->arrayItems.size()==2 &&
                FindObjectField(curve,"maxKeys")->arrayItems.size()==2 && values.arrayItems.size()==4,
                "Mode switch destroyed inactive particle keys");
            auto stops=Value::Array({});
            Check(InsertParticleKey(stops,true,0,1)==0 && InsertParticleKey(stops,true,1,1)==1,
                "Could not seed gradient");
            *FindSerializedPointer(stops,"/0/color/0")=Value::Float(4);
            *FindSerializedPointer(stops,"/1/color/3")=Value::Float(0);
            Check(InsertParticleKey(stops,true,.25f,1)==1 &&
                FindSerializedPointer(stops,"/1/color/0")->floatValue==3.25 &&
                FindSerializedPointer(stops,"/1/color/3")->floatValue==.75,
                "Gradient interpolation lost HDR or alpha");
            openAsset("EditorParticleTracks.particle",Value::Object({{"emitters",Value::Array({Value::Object({
                {"update",Value::Array({Value::Object({{"module",Value::String("UpdateColorOverLifetime")},
                    {"gradient",Value::Object({{"stops",stops}})}}),
                    Value::Object({{"module",Value::String("UpdateSizeOverLifetime")},{"curve",Value::Array({
                        values.arrayItems[0],values.arrayItems[1],values.arrayItems[2]})}})})}})})}}));
            const auto originalTracks = document->sourceDocument.SerializedRootSnapshot();
            draw(nullptr,nullptr,0);
            Check(SerializedValuesEqual(originalTracks,document->sourceDocument.SerializedRootSnapshot()),
                "Drawing a particle track edited the source");
            std::cout << "EDITOR_PARTICLE_TRACK_PASS curve=1 gradient=1 hdr=1 modes=1 seconds=1 readOnlyDraw=1\n";
        }
        openAsset("EditorParticleOrder.particle", Value::Object({{"emitters",Value::Array({Value::Object({
            {"initialize",Value::Array({Value::Object({{"module",Value::String("InitLifetime")}}),
                Value::Object({{"module",Value::String("InitColor")}})})}})})}}));
        const auto owner = objectId(arrayId(rootId(),"/asset/emitters","Emitters"),"/asset/emitters/0");
        const auto stack = arrayId(owner,"/asset/emitters/0/initialize","Initialize");
        const auto before = document->sourceDocument.SerializedRootSnapshot();
        draw(nullptr,nullptr,ImHashStr(u8"初始化 2",0,owner));
        Check(SerializedValuesEqual(before,document->sourceDocument.SerializedRootSnapshot()),
            "Changing the particle stage mutated the source");
        draw(nullptr,nullptr,ImHashStr("Down",0,ImHashStr("/asset/emitters/0/initialize/0",0,stack)));
        const auto after = document->sourceDocument.SerializedRootSnapshot();
        const auto* first = FindSerializedPointer(after,"/emitters/0/initialize/0/module");
        const auto* second = FindSerializedPointer(after,"/emitters/0/initialize/1/module");
        Check(first && second && first->stringValue=="InitColor" && second->stringValue=="InitLifetime" &&
            VansAssetDocumentEditService::Undo(document->sourceDocument).success &&
            SerializedValuesEqual(before,document->sourceDocument.SerializedRootSnapshot()) &&
            VansAssetDocumentEditService::Redo(document->sourceDocument).success &&
            SerializedValuesEqual(after,document->sourceDocument.SerializedRootSnapshot()),
            "Particle stack reorder did not survive undo and redo");
        std::cout << "EDITOR_PARTICLE_STAGE_PASS selection=1 order=1 undo=1 redo=1\n";
        const auto volume = Value::Object({{"type", Value::String("Volume")}});
        const auto sixWay = Value::Object({{"type",Value::String("Billboard")},{"lightingMode",Value::String("SixWayLit")}});
        Check(ParticleOutputFieldVisible(volume,"volumetric") && !ParticleOutputFieldVisible(volume,"textureGuid") &&
            ParticleOutputFieldVisible(sixWay,"sixWayLighting") && !ParticleOutputFieldVisible(sixWay,"spriteCard") &&
            !ParticleOutputFieldVisible(sixWay,"volumetric"),"Particle output exposed an inactive material");
        openAsset("EditorParticleOutputs.particle",Value::Object({{"emitters",Value::Array({Value::Object({
            {"outputs",Value::Array({volume})}})})}}));
        const auto outputOwner = objectId(arrayId(rootId(),"/asset/emitters","Emitters"),"/asset/emitters/0");
        const auto outputStack = arrayId(outputOwner,"/asset/emitters/0/outputs","Outputs");
        draw(nullptr,nullptr,ImHashStr(u8"输出 1",0,outputOwner));
        draw(nullptr,nullptr,ImHashStr("Add Item",0,outputStack));
        const auto edited = document->sourceDocument.SerializedRootSnapshot();
        const auto* added = FindSerializedPointer(edited,"/emitters/0/outputs/1");
        const auto* outputDefault = FindObjectField(*elements,"outputs");
        Check(added && outputDefault && SerializedValuesEqual(*added,*outputDefault),
            "The output editor did not add the catalog default");
        Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success,
            "The new output did not create an undo operation");
        const auto revertedOutputs = document->sourceDocument.SerializedRootSnapshot();
        Check(!FindSerializedPointer(revertedOutputs,"/emitters/0/outputs/1") &&
            VansAssetDocumentEditService::Redo(document->sourceDocument).success &&
            SerializedValuesEqual(edited,document->sourceDocument.SerializedRootSnapshot()),
            "New particle output did not survive undo and redo");
        std::cout << "EDITOR_PARTICLE_OUTPUT_PASS activeFields=1 add=1 undo=1 redo=1\n";
    }
    {
        auto source = *particleDefault;
        SetSerializedObjectField(source,"emitters",Value::Array({*emitterDefault}));
        openAsset("EditorParticleGraph.particle",source);
        const auto pristine=document->sourceDocument.CurrentStateId();
        draw(nullptr,nullptr,ImHashStr("###OpenParticleGraph",0,rootId()));
        draw(); draw();
        const auto* graphWindow=ImGui::FindWindowByName("###ParticleGraph");
        Check(graphWindow && graphWindow->Active && graphWindow->DrawList->VtxBuffer.Size>0,
            "The Inspector did not open the particle graph");
        const auto child = [&](const char* key)
        {
            for (auto* w : GImGui->Windows)
                if (w->Active && w->ParentWindow==graphWindow && std::strstr(w->Name,key)) return w;
            return static_cast<ImGuiWindow*>(nullptr);
        };
        auto* board=child("##Board");
        auto* canvas=child("##Workspace");
        Check(board && canvas && canvas->DrawList->VtxBuffer.Size>120 &&
            document->sourceDocument.CurrentStateId()==pristine && SerializedValuesEqual(source,
            document->sourceDocument.SerializedRootSnapshot()),"Opening the canvas wrote metadata or did not draw the flow");
        draw(nullptr,nullptr,ImHashStr(u8"+ 发射器",0,board->ID),board);
        auto added=document->sourceDocument.SerializedRootSnapshot();
        const auto* newEmitter=FindSerializedPointer(added,"/emitters/1/nodeId");
        Check(newEmitter && FindSerializedPointer(added,"/emitters/0/outputs/0/nodeId") &&
            newEmitter->intValue!=FindSerializedPointer(added,"/emitters/0/nodeId")->intValue,
            "Canvas Add Emitter did not atomically persist stable identities");
        Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success &&
              SerializedValuesEqual(source,document->sourceDocument.SerializedRootSnapshot()),
              "Graph undo retained derived metadata");
        draw();
        Check(VansAssetDocumentEditService::Redo(document->sourceDocument).success &&
              SerializedValuesEqual(added,document->sourceDocument.SerializedRootSnapshot()),
              "Graph redo changed node identities");
        draw();
        auto& graph=*FindObjectField(added,"graph");
        const auto sourceId=ParticleGraphEdit::Allocate(added);
        FindObjectField(graph,"parameters")->arrayItems.push_back(Value::Object({{"id",Value::Int(sourceId)},
            {"type",Value::String("Float")},{"name",Value::String("Rate")},{"value",Value::Float(8)}}));
        ParticleGraphEdit::Connect(added,uint32_t(newEmitter->intValue),"/spawn/rate",sourceId);
        Check(ParticleGraphEdit::DuplicateEmitter(added,1,error),"Emitter copy rejected");
        auto& links=FindObjectField(graph,"bindings")->arrayItems;
        Check(links.size()==2 && ReadSerializedIntField(links[0],"source")==ReadSerializedIntField(links[1],"source") &&
              ReadSerializedIntField(links[0],"target")!=ReadSerializedIntField(links[1],"target") &&
              ReadSerializedIntField(links[1],"target")==FindSerializedPointer(added,"/emitters/2/nodeId")->intValue,
              "Emitter copy lost its input or aliased source identity");
        auto preview=api.CreateParticlePreview();
        Check(preview->Compile(added,error) && preview->Snapshot().bindings==2,"Copied links could not compile");
        const auto soloId=static_cast<uint32_t>(ReadSerializedIntField(links[1],"target"));
        const auto unchanged=added;
        Check(preview->Compile(added,error,soloId) &&
              preview->Tick(Vans::EditorAPI::ParticlePreviewAction::Advance,.5f,error) &&
              preview->Snapshot().alive==4 && preview->Snapshot().outputs==1 &&
              SerializedValuesEqual(added,unchanged),"Solo changed source data or left other emitters active");
        const auto soloRevision=preview->Snapshot().revision;
        Check(!preview->Compile(added,error,UINT32_MAX) && preview->Snapshot().revision==soloRevision &&
              preview->Compile(added,error) && preview->Snapshot().revision>soloRevision,
              "Solo selection failed to invalidate the preview or lost the good frame");
        auto removed=added;
        FindObjectField(removed,"emitters")->arrayItems.pop_back();
        ParticleGraphEdit::PruneRemovedNodes(added,removed);
        Check(preview->Compile(removed,error) && preview->Snapshot().bindings==1,"Removed node left a dangling binding");
        ParticleGraphEdit::Connect(removed,uint32_t(ReadSerializedIntField(links[0],"target")),"/spawn/rate",0);
        Check(preview->Compile(removed,error) && preview->Snapshot().bindings==0,"Disconnect retained a parameter edge");
        std::cout << "EDITOR_PARTICLE_GRAPH_PASS openClean=1 actualCanvas=1 add=1 undo=1 redo=1 copy=1 prune=1 disconnect=1 solo=1\n";
    }
    if (particlesOnly) return;
    path = std::filesystem::temp_directory_path() / "EditorRenderPassCapacity.vrenderpass";
    document = VansAssetDocumentRegistry::Get().CreateInMemory(path, WriteRenderPassAsset(asset),
        VansSerializedValue::Object({}), false, error);
    Check(document != nullptr, error.c_str());
    selection.SelectAsset(path, "RenderPassContract");
    const auto replace = [&]() {
        const auto result = VansAssetDocumentEditService::ReplaceRoot(document->sourceDocument, WriteRenderPassAsset(asset));
        Check(result.success, result.message.c_str());
        draw(); draw();
    };
    const auto decode = [&]() {
        VansRenderPassAsset value;
        Check(ReadRenderPassAsset(document->sourceDocument.SerializedRootSnapshot(), value, error), error.c_str());
        return value;
    };
    draw(); draw(); draw();
    Check(body != nullptr, "RenderPass Inspector properties were not visible");
    auto state = document->sourceDocument.CurrentStateId();
    draw("textures", "Add Texture");
    Check(document->sourceDocument.CurrentStateId() == state,
        "RenderPass offered a sampled texture beyond the available descriptor bindings");
    asset.buffers.pop_back();
    replace();
    draw("textures", "Add Texture");
    auto root = document->sourceDocument.SerializedRootSnapshot();
    auto* textures = FindObjectField(root, "textures");
    Check(textures && textures->arrayItems.size() == 16 &&
        FindObjectField(textures->arrayItems.back(), "binding")->intValue == 16,
        "RenderPass failed to reuse a free descriptor binding for a new texture");
    Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success,
        "RenderPass texture insertion could not be undone");
    Check(decode().textures.size() == 15, "RenderPass undo did not restore its original resource count");
    Check(VansAssetDocumentEditService::Redo(document->sourceDocument).success, "RenderPass resource redo failed");
    root = document->sourceDocument.SerializedRootSnapshot();
    textures = FindObjectField(root, "textures");
    Check(textures && textures->arrayItems.size() == 16, "RenderPass redo did not restore the added resource");
    SetSerializedObjectField(textures->arrayItems.back(), "asset",
        VansSerializedValue::Object({{"guid", VansSerializedValue::String(textureGuid.ToString())}}));
    Check(VansAssetDocumentEditService::ReplaceRoot(document->sourceDocument, std::move(root)).success,
        "RenderPass texture reference could not be completed");
    Check(decode().textures.size() == 16, "Completed RenderPass texture failed the asset decoder");
    state = document->sourceDocument.CurrentStateId();
    draw("buffers", "Add Buffer");
    Check(document->sourceDocument.CurrentStateId() == state,
        "RenderPass offered a buffer while every descriptor binding was occupied");
    asset.textures.clear();
    asset.buffers.push_back({"buffer16", "uniformInput", "custom", 16, 16, 1});
    replace();
    state = document->sourceDocument.CurrentStateId();
    draw("buffers", "Add Buffer");
    Check(document->sourceDocument.CurrentStateId() == state && decode().buffers.size() == 16,
        "RenderPass Inspector exceeded the sixteen-buffer asset limit");
    asset.buffers.pop_back();
    replace();
    draw("buffers", "Add Buffer");
    Check(decode().buffers.size() == 16 && decode().buffers.back().binding == 16,
        "RenderPass could not add its last supported buffer using a free binding");
    std::cout << "EDITOR_RENDERPASS_CAPACITY_PASS buffers=16 bindings=31 free_binding_reuse=2 undo_redo=1\n";

    asset.buffers.clear();
    const auto secondShader = VansAssetGuid::New();
    asset.shaders.push_back(secondShader);
    auto depth = target;
    depth.name = "depth";
    depth.format = VansRenderTargetFormat::D32;
    depth.usage = RenderTargetDepthAttachment;
    depth.clear[0] = 1;
    asset.targets.push_back(depth);
    asset.parameters.push_back({"window", 0, {0, 0, 1, 1}});
    replace();
    const auto assetId = ImHashStr(path.u8string().c_str(), 0,
        ImGui::FindWindowByName("Inspector")->ID);
    const auto targetsId = objectId(assetId, "/asset/targets");
    const auto depthId = objectId(targetsId, "/asset/targets/depth");
    const auto usageId = ImHashStr("/asset/targets/depth/usage", 0, depthId);
    draw(nullptr, nullptr, ImHashStr("sampled", 0, usageId));
    Check((decode().targets.back().usage & RenderTargetSampled) != 0,
        "RenderPass depth usage did not expose the typed sampled flag");
    Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success &&
        (decode().targets.back().usage & RenderTargetSampled) == 0,
        "RenderPass depth usage could not be undone");
    Check(VansAssetDocumentEditService::Redo(document->sourceDocument).success &&
        (decode().targets.back().usage & RenderTargetSampled) != 0,
        "RenderPass depth usage could not be redone");
    const auto choose = [&](const char* pointer, const char* choice) {
        draw(nullptr, nullptr, ImHashStr("##value", 0, ImHashStr(pointer, 0, depthId)));
        auto* popup = ImGui::FindWindowByName("##Combo_00");
        Check(popup && popup->Active, "RenderPass depth field did not open its typed choice menu");
        draw(nullptr, nullptr, ImHashStr(choice, 0, popup->ID), popup);
    };
    choose("/asset/targets/depth/lifetime", "persistent");
    Check(decode().targets.back().lifetime == VansRenderTargetLifetime::Persistent,
        "RenderPass depth lifetime choice was not committed");
    choose("/asset/targets/depth/load", "load");
    Check(decode().targets.back().load == VansRenderTargetLoad::Load,
        "RenderPass depth load choice was not committed");
    const auto shadersId = ImHashStr("Shaders", 0, ImHashStr("/asset/shaders", 0, assetId));
    draw(nullptr, nullptr, ImHashStr("Down", 0, ImHashStr("/asset/shaders/0", 0, shadersId)));
    Check(decode().shaders.front() == secondShader,
        "RenderPass shader Down did not reorder the draw programs");
    draw(nullptr, nullptr, ImHashStr("Up", 0, ImHashStr("/asset/shaders/1", 0, shadersId)));
    Check(decode().shaders.front() == asset.shaders.front(),
        "RenderPass shader Up did not restore the original order");
    std::cout << "EDITOR_RENDERPASS_STRUCTURES_PASS depth_usage=1 depth_enums=2 shader_order=2 history=1\n";

    checkMaterialFields();

    const auto project = api.GetProjectConfigSnapshot();
    path = std::filesystem::path(project.projectRootPath) / project.assetsRoot / "AIInspectorContract.vaibehavior";
    Check(!std::filesystem::exists(path), "AI Inspector contract source is occupied");
    const auto behavior = DecodeSerializedValueJson(nlohmann::json::parse(R"({
        "magic":"VAI_BEHAVIOR","name":"Inspector Contract",
        "blackboard":[{"name":"Activate","type":"bool","default":false},
            {"name":"Release","type":"bool","default":false},
            {"name":"Target","type":"entity","default":null}],
        "bindings":{"activationRequested":"Activate","gameplayReleased":"Release","target":"Target"},
        "maxTransitionsPerUpdate":4,"initialState":"Dormant",
        "states":[{"id":"Dormant","task":"Hold","transitions":[]}]
    })"));
    const auto meta = DecodeSerializedValueJson(nlohmann::json{
        {"guid", VansAssetGuid::New().ToString()}, {"importer", "AIBehaviorImporter"},
        {"version", 1}, {"settings", nlohmann::json::object()}, {"subAssets", nlohmann::json::object()}});
    document = VansAssetDocumentRegistry::Get().CreateInMemory(path, behavior, meta, false, error);
    Check(document != nullptr, error.c_str()); selection.SelectAsset(path, "AIInspectorContract");
    const bool behaviorInitiallyDirty = document->sourceDocument.IsDirty();
    draw(); draw();
    auto invalidBehavior = behavior;
    SetSerializedObjectField(invalidBehavior, "maxTransitionsPerUpdate", VansSerializedValue::Int(0));
    Check(VansAssetDocumentEditService::ReplaceRoot(document->sourceDocument, invalidBehavior).success,
        "AI Inspector invalid draft was not authored");
    draw(); draw();
    auto* inspectorShell = ImGui::FindWindowByName("Inspector");
    draw(nullptr, nullptr, inspectorShell->GetID("Apply"), inspectorShell);
    Check(document->lastError.find("maxTransitionsPerUpdate") != std::string::npos &&
        document->sourceDocument.IsDirty() && !std::filesystem::exists(path),
        "AI Inspector bypassed the behavior save gate or wrote an invalid draft");
    Check(VansAssetDocumentEditService::Undo(document->sourceDocument).success, "AI Inspector draft undo failed");
    draw(); draw();
    Check(document->lastError.empty() && document->sourceDocument.IsDirty() == behaviorInitiallyDirty &&
        SerializedValuesEqual(document->sourceDocument.SerializedRootSnapshot(), behavior) &&
        !std::filesystem::exists(path), "AI Inspector Undo retained stale save errors or changed its source");
    std::cout << "EDITOR_AI_BEHAVIOR_INSPECTOR_PASS validated_apply=1 undo_clears_error=1 no_invalid_write=1\n";
    path = std::filesystem::temp_directory_path() /
        ("EditorShaderSource-" + VansAssetGuid::New().ToString() + ".frag");
    struct RemoveShaderSource
    {
        std::filesystem::path path;
        ~RemoveShaderSource() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    } removeSource{path};
    const std::string sourceText = "#version 450\nvoid main() {}\n";
    { std::ofstream output(path, std::ios::binary); output << sourceText; }
    selection.SelectAsset(path, "ShaderSourceInspectorContract");
    draw(); draw();
    const auto raw = VansAssetDocumentRegistry::Get().Find(path);
    Check(raw && !raw->sourceDocument.IsLoaded() && !raw->metaDocument.IsLoaded() &&
        !raw->IsDirty() && body && !body->Active && std::filesystem::file_size(path) == sourceText.size(),
        "An unregistered shader source became an editable asset document");
    std::cout << "EDITOR_M6_SOURCE_FILE_PASS unregistered_file=info_only no_document_mutation=1\n";
}

static void TestProfilerPresentationContract(Vans::EditorAPI::IEngineEditorAPI& api)
{
#if VANS_PROFILER_ENABLED
    using namespace Vans;
    using namespace VansGraphics;
    auto& profiler = VansProfiler::Get();
    const bool wasPaused = profiler.IsPaused();
    profiler.SetPaused(false);
    const bool wasRecording = profiler.IsCaptureEnabled();
    const bool wasOpen = VansEditorWindow::IsWindowOpen(VansEditorWindowId::Profiler);
    struct RestoreProfiler
    {
        bool paused, recording, open;
        ~RestoreProfiler()
        {
            auto& profiler = VansProfiler::Get();
            profiler.SetPaused(false);
            profiler.SetCaptureEnabled(recording);
            profiler.SetPaused(paused);
            *VansEditorWindow::WindowOpenState(VansEditorWindowId::Profiler) = open;
        }
    } restore{wasPaused, wasRecording, wasOpen};
    profiler.SetCaptureEnabled(true);
    for (int frame = 0; frame < 8; ++frame)
    {
        profiler.BeginFrame();
        {
            VansCpuScopeTimer outer("B06 retained outer", ProfileCategory::Editor);
            VansCpuScopeTimer child("B06 retained child", ProfileCategory::Other);
            std::this_thread::yield();
        }
        profiler.EndFrame();
    }
    profiler.SetPaused(true);
    profiler.BeginFrame();
    Check(!profiler.GetTrace().events.empty(), "Profiler presentation fixture has no retained events");
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Profiler) = true;
    VansEditorConfiguration configuration;
    std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* value) { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(3000 * scale, 1600 * scale);
        io.DeltaTime = 1.0f / 60.0f;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        VansProfilerWindow window;
        const auto draw = [&](float width, float height, ImGuiID activate = 0) {
            ImGui::NewFrame();
            if (activate)
            {
                auto* shell = ImGui::FindWindowByName("Profiler");
                ImGui::FocusWindow(shell);
                GImGui->NavWindow = shell;
                GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width * scale, height * scale), ImGuiCond_Always);
            window.ShowWindow(api);
            ImGui::Render();
        };
        draw(1400, 280); draw(1400, 280); draw(1400, 280);
        auto* shell = ImGui::FindWindowByName("Profiler");
        ImGuiWindow* calls = nullptr;
        ImGuiWindow* tracks = nullptr;
        for (auto* child : GImGui->Windows)
        {
            if (child->Active && child->ParentWindow == shell && std::strstr(child->Name, "/ProfilerTimelineCalls_"))
                calls = child;
            if (child->Active && std::strstr(child->Name, "/ProfilerTracks_"))
                tracks = child;
        }
        const auto* callTable = calls ? ImGui::TableFindByID(calls->GetID("ProfilerCallTree")) : nullptr;
        std::cout << "EDITOR_PROFILER_LAYOUT scale=" << scale << " calls=" << (calls != nullptr)
            << " tracks=" << (tracks != nullptr) << " rows=" << (callTable ? callTable->CurrentRow : -1) << '\n';
        Check(calls && tracks && callTable && callTable->ColumnsCount == 3 && callTable->CurrentRow >= 1 &&
            calls->Pos.x < tracks->Pos.x && calls->Pos.y < tracks->Pos.y + tracks->Size.y,
            "Profiler Timeline did not show retained calls beside its history and tracks");
        draw(700, 190); draw(700, 190); draw(700, 190);
        Check(shell->ContentSize.x <= shell->InnerRect.GetWidth() + 1.0f,
            "Compact Profiler toolbar overflowed its available width");
        tracks = nullptr;
        for (auto* child : GImGui->Windows)
            if (child->Active && std::strstr(child->Name, "/ProfilerTracks_"))
                tracks = child;
        Check(tracks && tracks->ClipRect.GetHeight() > 0 && tracks->ClipRect.Min.y < shell->InnerRect.Max.y,
            "Compact Profiler controls displaced the entire timeline");
        draw(700, 190, shell->GetID("Filters"));
        draw(700, 190);
        Check(ImGui::IsPopupOpen("ProfilerFilters", ImGuiPopupFlags_AnyPopupId),
            "Compact Profiler lost its filters and precise range controls");
        const auto* popup = GImGui->OpenPopupStack.back().Window;
        Check(popup && popup->Size.x >= 300.0f * scale &&
            popup->Viewport == shell->Viewport,
            "Profiler filters lost their field width or escaped the owning viewport");
        std::cout << "EDITOR_PROFILER_PRESENTATION_PASS scale=" << scale
            << " retained_calls=1 overview=table+history+tracks compact=tracks+filters\n";
    }
#endif
}

static void TestTextureDiagnosticsPresentationContract()
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    using namespace VansGraphics;
    // 只替代渲染窄接口的数据端；运行真实窗口。GPU 内容正确性由原生/渲染合同证明。
    struct RenderPort final : IRenderEditorAPI
    {
        VansSceneAuthoringResult PrepareSceneRenderResourceEdit(const SceneDocumentSnapshot&, VansAuthoringPublication, const std::string&) override { return {}; }
        RenderTexturePreview GetViewportPreview(ViewportId id) const override { return {}; }
        UpscalerSettingsSnapshot GetUpscalerSettings() const override { return {}; }
        std::vector<UpscalerCapabilitiesSnapshot> GetUpscalerCapabilities() const override { return {}; }
        ApplyUpscalerSettingsResult ApplyUpscalerSettings( const UpscalerSettingsSnapshot& settings) override { return {}; }
        CommandRecordingSettingsSnapshot GetCommandRecordingSettings() const override { return {}; }
        VansGraphics::VansSparseVolumeQuality GetVolumeQuality() const override { return {}; }
        bool ApplyVolumeQuality(const VansGraphics::VansSparseVolumeQuality&,std::string&) override { return false; }
        TransparencySettingsSnapshot GetTransparencySettings() const override { return {}; }
        PathTracingSettingsSnapshot GetPathTracingSettings() const override { return {}; }
        ApplyPathTracingSettingsResult ApplyPathTracingSettings(const VansGraphics::VansPathTracingConfig&) override { return {}; }
        ApplyTransparencySettingsResult ApplyTransparencySettings(const TransparencySettingsSnapshot& settings) override { return {}; }
        ProjectRenderResourceSettingsSnapshot GetProjectRenderResourceSettings() const override { return {}; }
        void ApplyProjectRenderPassSettings(const std::vector<std::string>& assetGuids) override {}
        void ApplyTextureStreamingMode(VansTextureStreamingMode mode) override {}
        std::optional<AssetDocumentEditResult> PrepareMaterialAssetEdit( const std::filesystem::path& sourcePath, const VansSerializedValue& before, const VansSerializedValue& after, VansAuthoringPublication publication) override { return {}; }
        void ProcessPendingRenderResourceChanges() override {}
        ApplyCommandRecordingSettingsResult SetCommandRecordingSettings( const CommandRecordingSettingsSnapshot& settings) override { return {}; }
        void FinishRenderTextureDiagnostics() override {}
        RenderTexturePreview QueryReflectionProbePreview(ReflectionProbePreviewRequest request) const override { return {}; }
        std::uint32_t GetAmbientSkyCacheDebugMode() const override { return {}; }
        void SetAmbientSkyCacheDebugMode(std::uint32_t mode) override {}
        void RequestPunctualShadowDebugPreview() override {}
        PunctualShadowDebugSnapshot GetPunctualShadowDebugSnapshot() const override { return {}; }
        void ApplyPunctualScreenSpaceShadowSettings( const PunctualScreenSpaceShadowSettingsSnapshot& settings) override {}
        RenderBackendDiagnostics GetRenderBackendDiagnostics( bool includeRenderGraphSummary = false) const override { return {}; }
        PipelineRegistryStatsSnapshot GetPipelineRegistryStats() const override { return {}; }
        RenderDocStatusSnapshot GetRenderDocStatus() const override { return {}; }
        void SetRenderDocAPIValidationEnabled(bool enabled) override {}
        void SetRenderDocReferenceAllResources(bool enabled) override {}
        void CaptureNextRenderDocFrame() override {}
        void OpenRenderDocUI() override {}
        MainCameraHiZCullDebugSnapshot hiZSnapshot;
        MainCameraHiZCullDebugSnapshot GetMainCameraHiZCullDebugSnapshot() const override { return hiZSnapshot; }
        std::vector<RenderTextureSourceInfo> sources;
        std::vector<RenderTexturePreview> previews;
        mutable std::vector<RenderTextureDiagnosticGroup> diagnostics;
        mutable std::string search;
        RenderTexturePreviewViewSpec lastView;
        std::string lastKey;
        std::vector<std::uint64_t> removed;
        bool reject = false;
        std::uint64_t next = 100;
        std::vector<RenderTextureSourceInfo> QueryAvailableRenderTextures(RenderTextureSearch value) const override
        {
            search = value.name; std::vector<RenderTextureSourceInfo> result;
            for (const auto& source : sources) if (source.name.find(search) != std::string::npos) result.push_back(source);
            return result;
        }
        RenderTexturePreviewRegistrationResult RegisterRenderTexturePreview(const std::string& key, const RenderTexturePreviewViewSpec& view) override
        {
            lastKey = key; lastView = view;
            if (reject) return {false, 0, u8"所选资源已失效，无法固定预览。"};
            RenderTexturePreview preview; preview.registration = next++; preview.generation = 1; preview.frameSerial = 27;
            preview.resourceKey = key; preview.name = "Pinned Texture"; preview.width = 2048; preview.height = 1024;
            preview.texture = reinterpret_cast<EditorTextureHandle>(static_cast<std::uintptr_t>(17)); preview.status = "Ready";
            previews.push_back(preview); return {true, preview.registration, {}};
        }
        void UnregisterRenderTexturePreview(std::uint64_t id) override
        {
            removed.push_back(id);
            previews.erase(std::remove_if(previews.begin(), previews.end(), [id](const auto& preview) { return preview.registration == id; }), previews.end());
        }
        std::vector<RenderTexturePreview> QueryRegisteredRenderTexturePreviews() const override { return previews; }
        std::vector<RenderTexturePreview> QueryRenderTextureDiagnostics(RenderTextureDiagnosticGroup group, std::string_view = {}, std::uint32_t = 0, std::uint32_t = 0) const override
        { diagnostics.push_back(group); return previews; }
    };
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    const auto ids = {VansEditorWindowId::RenderTexturePreview, VansEditorWindowId::GBuffer, VansEditorWindowId::WaterGBuffer};
    std::vector<bool> visibility; for (auto id : ids) { visibility.push_back(VansEditorWindow::IsWindowOpen(id)); *VansEditorWindow::WindowOpenState(id) = true; }
    struct RestoreVisibility { std::vector<bool> before; ~RestoreVisibility() { int i = 0; for (auto id : {VansEditorWindowId::RenderTexturePreview, VansEditorWindowId::GBuffer, VansEditorWindowId::WaterGBuffer}) *VansEditorWindow::WindowOpenState(id) = before[i++]; } } restore{visibility};
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = ImVec2(2560, 1800); io.DeltaTime = 1.0f / 60.0f;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; VansEditorTheme::Apply(configuration, scale);
        RenderPort port;
        for (const char* name : {"Color", "Depth"})
        {
            RenderTextureSourceInfo source; source.name = name; source.resourceKey = std::string("contract:") + name;
            source.owner = "Contract"; source.format = std::string(name) == "Depth" ? "D32_SFLOAT" : "RGBA16_FLOAT";
            source.width = 2048; source.height = 1024; source.mips = 6; source.layers = 4; source.previewable = true; source.status = "Ready";
            port.sources.push_back(source);
        }
        RenderTexturePreview external; external.registration = 99; external.name = "External Preview"; external.resourceKey = "external:owner"; external.status = "Not produced";
        port.previews.push_back(external);
        VansRenderTexturePreviewWindow window;
        ImGuiWindow* shell = nullptr; ImGuiWindow* list = nullptr; ImGuiWindow* settings = nullptr;
        std::string visible; float width = 1200;
        // ImGui 会在顶层 End 时结束日志；使用内存回调接收完整文本，不访问系统剪贴板。
        ImGui::GetPlatformIO().Platform_ClipboardUserData = &visible;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext* context, const char* text) {
            *static_cast<std::string*>(context->PlatformIO.Platform_ClipboardUserData) = text;
        };
        const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* target = nullptr, bool input = false) {
            ImGui::NewFrame();
            if (activate) {
                ImGui::FocusWindow(target); GImGui->NavWindow = target; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavActivateFlags = input ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            visible.clear(); ImGui::LogToClipboard(); ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width * scale, 800 * scale), ImGuiCond_Always);
            window.ShowWindow(static_cast<IRenderEditorAPI&>(port)); ImGui::LogFinish(); ImGui::Render();
        };
        const auto key = [&](ImGuiKey code, bool ctrl = false) {
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(code, true); draw();
            io.AddKeyEvent(code, false); if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false); draw(); draw();
        };
        draw(); draw(); shell = ImGui::FindWindowByName("RenderTexture Preview");
        const auto locate = [&] {
            list = settings = nullptr;
            for (auto* candidate : GImGui->Windows) if (candidate->Active) {
                if (std::strstr(candidate->Name, "/RenderTextureSources_")) list = candidate;
                if (std::strstr(candidate->Name, "/TextureSettingsPanel_")) settings = candidate;
            }
            Check(list && settings, "Texture catalogue/settings regions missing");
        };
        locate();
        draw(ImHashStr("Depth", 0, ImHashStr("contract:Depth", 0, list->ID)), list); draw();
        draw(shell->GetID("Pin preview"), settings); draw();
        Check(port.lastKey == "contract:Depth" && port.lastView.channel == RenderTexturePreviewChannel::R && port.previews.size() == 2,
            "Depth default channel or original Pin command was lost");
        const auto edit = [&](const char* id, const char* value) {
            draw(shell->GetID(id), settings, true); draw(); key(ImGuiKey_A, true);
            io.AddInputCharactersUTF8(value); draw(); draw(); key(ImGuiKey_Enter);
        };
        edit("Layer", "2"); edit("Mip", "3"); edit("Minimum", "-2"); edit("Maximum", "4");
        edit("Exposure", "2.5"); edit("Gamma", "2.2");
        draw(shell->GetID("Opaque visualization"), settings); draw();
        draw(shell->GetID("Previous produced frame"), settings); draw();
        draw(shell->GetID("Channel"), settings); draw();
        Check(!GImGui->OpenPopupStack.empty(), "Texture channel popup did not open");
        auto* popup = GImGui->OpenPopupStack.back().Window; Check(popup, "Texture channel popup absent");
        draw(popup->GetID("B"), popup); draw();
        draw(shell->GetID("Pin preview"), settings); draw();
        Check(port.lastView.layer == 2 && port.lastView.mipLevel == 3 && port.lastView.channel == RenderTexturePreviewChannel::B &&
            port.lastView.minimum == -2 && port.lastView.maximum == 4 && std::abs(port.lastView.exposure - 2.5f) < .001f &&
            std::abs(port.lastView.gamma - 2.2f) < .001f && !port.lastView.opaque && port.lastView.previousFrame,
            "Texture display controls did not reach the existing registration API");
        port.reject = true; draw(shell->GetID("Pin preview"), settings); draw();
        Check(visible.find(u8"资源已失效") != std::string::npos && port.previews.size() == 3, "Texture registration failure was hidden or published a preview");
        port.reject = false;
        draw(shell->GetID("Display at 1:1 scale"), settings); draw(); draw();
        bool scrollable = false;
        for (auto* child : GImGui->Windows) if (child->Active && child->ScrollMax.x > 1000 * scale / 2) scrollable = true;
        Check(scrollable, "One-to-one preview did not preserve native image width with scrolling");
        draw(shell->GetID("Display at 1:1 scale"), settings); draw(); draw();
        for (float logicalWidth : {1200.0f, 820.0f, 480.0f}) {
            // 窄窗口切成纵向布局后，下一帧才产生纵向滚动条，随后再提交其实际可用宽度。
            width = logicalWidth; io.DisplaySize.x = width * scale; draw(); draw(); draw();
            Check(visible.find(u8"渲染资源") != std::string::npos && visible.find(u8"显示设置") != std::string::npos && visible.find(u8"纹理预览") != std::string::npos,
                "Texture responsive workspace dropped a required region");
            for (auto* child : GImGui->Windows) if (child->Active && (child == shell || child->RootWindow == shell))
            {
                Check(child->ContentSize.x <= child->InnerRect.GetWidth() + 1, "Texture workspace has horizontal control overflow");
            }
        }
        width = 1200; io.DisplaySize.x = 2560; draw(); draw(); locate();
        // 搜索仍由原 API 接收输入，来源选择保持 resourceKey 身份。
        ImGuiWindow* catalog = list->ParentWindow;
        draw(shell->GetID("Search resource / owner"), catalog, true); draw(); key(ImGuiKey_A, true);
        io.AddInputCharactersUTF8("missing"); draw(); draw();
        Check(port.search == "missing" && visible.find(u8"没有匹配") != std::string::npos, "Texture source search/empty feedback lost");
        ImGuiWindow* previewPanel = nullptr;
        for (auto* candidate : GImGui->Windows)
            if (candidate->Active && std::strstr(candidate->Name, "/TexturePreviewPanel_")) previewPanel = candidate;
        Check(previewPanel, "Texture preview panel unavailable for Unpin");
        draw(ImHashStr("Unpin", 0, ImHashStr("100", 0, shell->ID)), previewPanel); draw();
        Check(port.previews.size() == 2 && port.removed == std::vector<std::uint64_t>{100},
            "Original Unpin identity or explicit removal was lost in preview grid");
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::RenderTexturePreview) = false; draw();
        Check(port.previews.size() == 1 && port.previews.front().registration == 99 && port.removed.size() == 2,
            "Closing texture browser leaked owned registrations or removed another owner");
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::RenderTexturePreview) = true;
        VansGBufferWindow buffers; ImGui::NewFrame(); visible.clear(); ImGui::LogToClipboard(); buffers.ShowWindow(static_cast<IRenderEditorAPI&>(port));
        ImGui::LogFinish(); ImGui::Render();
        Check(port.diagnostics == std::vector<RenderTextureDiagnosticGroup>{RenderTextureDiagnosticGroup::GBuffer, RenderTextureDiagnosticGroup::WaterGBuffer} &&
            visible.find("Not produced") != std::string::npos, "GBuffer groups or unavailable-resource state was dropped");

        std::vector<RenderTexturePreview> tiles(4, port.previews.front());
        for (std::size_t i = 0; i < tiles.size(); ++i)
        {
            auto& tile = tiles[i];
            tile.name = "Buffer " + std::to_string(i);
            tile.resourceKey = "contract:buffer:" + std::to_string(i);
            tile.texture = reinterpret_cast<EditorTextureHandle>(static_cast<std::uintptr_t>(50 + i));
            tile.width = i % 2 ? 1024 : 2048;
            tile.height = 1024;
            tile.format = "RGBA16_FLOAT";
            tile.frameSerial = 40 + i;
        }
        std::string tileSelection = tiles.front().resourceKey;
        for (float logicalWidth : {480.0f, 820.0f})
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(15, 15), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(logicalWidth * scale, 440.0f * scale), ImGuiCond_Always);
            ImGui::Begin("B06 Preview Tiles");
            DrawDiagnosticTextureGrid("Tiles", tiles, &tileSelection);
            const auto* drawing = ImGui::GetWindowDrawList();
            std::array<ImRect, 4> images{};
            for (const auto& command : drawing->CmdBuffer)
            {
                const auto texture = reinterpret_cast<std::uintptr_t>(command.GetTexID());
                if (texture < 50 || texture > 53)
                    continue;
                Check(command.ElemCount == 6, "Diagnostic image was not drawn as a single quad");
                const auto vertex = command.VtxOffset + drawing->IdxBuffer[command.IdxOffset];
                images[texture - 50] = ImRect(drawing->VtxBuffer[vertex].pos, drawing->VtxBuffer[vertex + 2].pos);
            }
            for (std::size_t i = 0; i < images.size(); ++i)
            {
                const auto& image = images[i];
                Check(image.GetHeight() > 0 && std::abs(image.GetWidth() / image.GetHeight() -
                    static_cast<float>(tiles[i].width) / tiles[i].height) < 0.001f,
                    "B06 grid dropped, stretched or cropped a diagnostic image");
            }
            Check(std::abs(images[0].GetCenter().x - images[2].GetCenter().x) < 1.1f &&
                std::abs(images[1].GetCenter().x - images[3].GetCenter().x) < 1.1f &&
                images[2].Min.y > images[0].Max.y && images[3].Min.y > images[1].Max.y,
                "B06 diagnostic textures lost the two-by-two row alignment");
            ImGui::End();
            ImGui::Render();
        }

        VansEditorWindowCatalog diagnosticWindows;
        VansEditorWorkspaces diagnosticWorkspace;
        diagnosticWorkspace.Initialize(nullptr, diagnosticWindows);
        diagnosticWorkspace.Request({VansEditorWorkspace::RenderDiagnostics});
        diagnosticWorkspace.ApplyPending(diagnosticWindows);
        VansRenderDebugWindow renderDebug(diagnosticWorkspace);
        port.previews = std::move(tiles);
        auto* renderDebugOpen = VansEditorWindow::WindowOpenState(VansEditorWindowId::RenderDebug);
        const bool renderDebugWasOpen = *renderDebugOpen;
        for (bool showCentral : {false, true})
        {
            *renderDebugOpen = showCentral;
            port.diagnostics.clear();
            ImGui::NewFrame();
            renderDebug.ShowWindow(static_cast<IRenderEditorAPI&>(port));
            ImGui::Render();
            auto* sidebar = ImGui::FindWindowByName(VansEditorWorkspaces::DiagnosticResourcesWindow);
            const auto* resourceTable = sidebar ? ImGui::TableFindByID(sidebar->GetID("DiagnosticResourceList")) : nullptr;
            Check(resourceTable && resourceTable->LastFrameActive == ImGui::GetFrameCount() &&
                resourceTable->CurrentRow == 4 &&
                std::string_view(ImGui::TableGetColumnName(resourceTable, resourceTable->ColumnsCount - 1)) == u8"生成帧",
                "B06 sidebar lost its resource list when the central preview was hidden");
            Check(port.diagnostics == std::vector<RenderTextureDiagnosticGroup>{RenderTextureDiagnosticGroup::GBuffer},
                "B06 did not share one diagnostic group query between the grid and resources on each frame");
        }
        *renderDebugOpen = renderDebugWasOpen;
        std::cout << "EDITOR_B06_GRID_PASS scale=" << scale << " widths=2 aspect=preserved sidebar=independent group_queries=1\n";

        VansEditorDebugViewState hiZViewState;
        VansHiZCullWindow hiZ(hiZViewState);
        port.hiZSnapshot.available = true;
        port.hiZSnapshot.enabled = true;
        port.hiZSnapshot.historyValid = true;
        port.hiZSnapshot.candidateCount = 64;
        port.hiZSnapshot.hizCulledCount = 64;
        for (int row = 0; row < 64; ++row)
        {
            MainCameraHiZCulledNodeSnapshot node;
            node.name = "Culled node " + std::to_string(row);
            node.cullClass = "Opaque";
            port.hiZSnapshot.culledNodes.push_back(std::move(node));
        }
        auto* hiZOpen = VansEditorWindow::WindowOpenState(VansEditorWindowId::HiZCull);
        struct ResetHiZVisibility
        {
            bool* state;
            bool previous;
            ~ResetHiZVisibility() { *state = previous; }
        } resetHiZVisibility{hiZOpen, *hiZOpen};
        *hiZOpen = true;

        const auto drawHiZ = [&]() {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(50.0f * scale, 50.0f * scale), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(730.0f * scale, 400.0f * scale), ImGuiCond_Always);
            hiZ.ShowWindow(static_cast<IRenderEditorAPI&>(port));
            ImGui::Render();
        };
        drawHiZ(); drawHiZ(); drawHiZ();
        auto* hiZShell = ImGui::FindWindowByName("HiZ Occlusion Culling");
        const auto* hiZTable = hiZShell ? ImGui::TableFindByID(hiZShell->GetID("HiZCulledNodes")) : nullptr;
        Check(hiZTable && hiZTable->InnerWindow && hiZTable->InnerWindow->ScrollMax.y > 0.0f,
            "HiZ compact table did not expose a scroll range");
        auto* body = hiZTable->InnerWindow;
        const float beforeScroll = body->Scroll.y;
        io.AddMousePosEvent(body->Pos.x + 125.0f * scale, body->Pos.y + 48.0f * scale);
        drawHiZ(); drawHiZ();
        io.AddMouseWheelEvent(0.0f, -7.0f);
        drawHiZ(); drawHiZ(); drawHiZ();
        std::cout << "EDITOR_HIZ_SCROLL_VERIFY scale=" << scale << " scroll_before=" << beforeScroll
            << " actual=" << body->Scroll.y << " available=" << body->ScrollMax.y
            << " hovered=" << (GImGui->HoveredWindow ? GImGui->HoveredWindow->Name : "(none)") << '\n';
        Check(body->Scroll.y > beforeScroll + ImGui::GetTextLineHeightWithSpacing(),
            "HiZ wheel did not advance the visible rows");
        auto culledNodes = std::move(port.hiZSnapshot.culledNodes);
        port.hiZSnapshot.culledNodes.clear();
        port.hiZSnapshot.hizCulledCount = 0;
        port.hiZSnapshot.periodicRefreshResult = true;
        const float scrolled = body->Scroll.y;
        drawHiZ(); drawHiZ(); drawHiZ();
        Check(body->Scroll.y == scrolled, "A periodic forced-visibility result reset the HiZ list offset");
        port.hiZSnapshot.culledNodes = std::move(culledNodes);
        port.hiZSnapshot.hizCulledCount = 64;
        port.hiZSnapshot.periodicRefreshResult = false;
        drawHiZ();
        io.AddMouseWheelEvent(0.0f, 7.0f);
        drawHiZ(); drawHiZ();
        Check(body->Scroll.y < 1.0f, "HiZ reverse wheel did not return to the first row");
        port.hiZSnapshot.culledNodes.clear();
        port.hiZSnapshot.hizCulledCount = 0;
        drawHiZ(); drawHiZ(); drawHiZ();
        Check(body->ScrollMax.y == 0.0f, "HiZ retained stale rows after a normal empty result");
        std::cout << "EDITOR_HIZ_REFRESH_PASS scale=" << scale << " periodic_refresh_offset=" << scrolled << " normal_empty=1\n";
        std::cout << "EDITOR_TEXTURE_DIAGNOSTICS_PASS scale=" << scale << " widths=3 fields=9 search=1 depth_channel=1 registration_error=1 close_ownership=1 one_to_one=1 gbuffer_groups=2\n";
    }
}

static void TestScriptorPresentationContract(Vans::EditorAPI::EngineAPIImpl& api)
{
    using namespace VansGraphics;
    namespace fs = std::filesystem;
    const auto rootsBefore = api.GetProjectScriptSearchPaths();
    const auto root = fs::path(api.GetProjectRootPath()) / "Scripts" / "FrostEdScriptContract";
    Check(fs::create_directories(root), "Script UI fixture must be isolated");
    const auto write = [](const fs::path& path, const std::string& text) {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc); stream << text;
        Check(stream.good(), "Could not write script UI fixture");
    };
    const auto read = [](const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    const std::string original = "return { value = 1 }\n", second = "return { value = 2 }\n";
    std::string large;
    while (large.size() < 300 * 1024) large += "-- Large script preserves every source byte\n";
    write(root / "A.lua", original); write(root / "B.lua", second);
    write(root / "Large.lua", large); write(root / "Nul.lua", std::string("a\0b", 3));
    Check(api.SetProjectScriptSearchPaths({"Scripts/FrostEdScriptContract"}).success && api.SaveProjectDocuments().success,
        "Could not configure isolated script search root");
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    const bool openBefore = VansEditorWindow::IsWindowOpen(VansEditorWindowId::Scriptor);
    struct RestoreScriptWindow { bool open; ~RestoreScriptWindow() { *VansEditorWindow::WindowOpenState(VansEditorWindowId::Scriptor) = open; } } restore{openBefore};
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Scriptor) = true;
    for (float scale : {1.0f, 1.5f, 2.0f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = ImVec2(2560, 1800); io.DeltaTime = 1.0f / 60.0f;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        VansScriptorWindow editor;
        ImGuiWindow* shell = nullptr; ImGuiWindow* list = nullptr; ImGuiWindow* code = nullptr;
        float width = 900;
        std::string visible;
        const auto logPath = root / "ui.log";
        const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* target = nullptr, bool input = false) {
            ImGui::NewFrame();
            if (activate) {
                ImGui::FocusWindow(target); GImGui->NavWindow = target; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavActivateFlags = input ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            { std::ofstream clear(logPath, std::ios::trunc); }
            ImGui::LogToFile(-1, logPath.string().c_str());
            ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width * scale, 680 * scale), ImGuiCond_Always);
            editor.ShowWindow(api); ImGui::LogFinish(); ImGui::Render(); visible = read(logPath);
        };
        draw(); draw(); shell = ImGui::FindWindowByName("Scripts");
        for (auto* window : GImGui->Windows) if (window->ParentWindow == shell) {
            if (window->ChildId == shell->GetID("ScriptList")) list = window;
            if (window->ChildId == shell->GetID("ScriptEditor")) code = window;
        }
        Check(list && code && visible.find("100%") != std::string::npos, "Script panels or percentage display missing");
        const auto select = [&](int index, const char* name) { draw(ImHashStr(name, 0, list->GetID(index)), list); draw(); };
        const auto source = code->GetID("##source");
        const auto focus = [&]() { draw(source, code, true); draw(); Check(GImGui->ActiveId == source, "Script source lost original input ID"); };
        const auto key = [&](ImGuiKey key, bool ctrl = false) {
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(key, true); draw();
            io.AddKeyEvent(key, false); if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false); draw(); draw();
        };
        const auto replace = [&](const std::string& text) {
            focus(); key(ImGuiKey_A, true); io.AddInputCharactersUTF8(text.c_str()); draw(); draw();
        };
        select(0, "A.lua");
        for (float logicalWidth : {900.0f, 560.0f, 360.0f}) {
            width = logicalWidth;
            // 小工作区允许公共文档最小尺寸按视口收缩；不能用被约束回 800px 的窗口冒充窄布局。
            io.DisplaySize.x = width * scale; draw(); draw();
            Check(shell->ContentSize.x <= shell->InnerRect.GetWidth() + 1.0f &&
                list->ContentSize.x <= list->InnerRect.GetWidth() + 1.0f && code->ContentSize.x <= code->InnerRect.GetWidth() + 1.0f,
                "Script workspace overflowed compact horizontal bounds");
            Check(logicalWidth < 420 ? code->Pos.y > list->Pos.y : code->Pos.x > list->Pos.x,
                "Script narrow layout did not preserve both file and code regions");
        }
        width = 900; io.DisplaySize.x = 2560; draw(); draw();
        const std::string edited = u8"-- 中文脚本\nreturn { value = 3 }\n";
        replace(edited);
        Check(editor.HasUnsavedChanges(), "Script source draft is invisible to global authoring gates");
        Check(read(root / "A.lua") == original, "Script input wrote before Save");
        key(ImGuiKey_Z, true);
        Check(GImGui->InputTextState.TextA.Data && std::string(GImGui->InputTextState.TextA.Data) != edited,
            "Script native Undo had no effect");
        key(ImGuiKey_Y, true);
        Check(GImGui->InputTextState.TextA.Data && std::string(GImGui->InputTextState.TextA.Data) == edited,
            "Script native Redo did not restore edited text");
        select(1, "B.lua");
        auto* modal = ImGui::FindWindowByName(u8"保存脚本修改###Unsaved Script");
        Check(modal && modal->Active, "Dirty script switch silently discarded the draft");
        draw(modal->GetID("Cancel"), modal); draw();
        Check(read(root / "A.lua") == original, "Cancelling file switch wrote the script");
        select(1, "B.lua");
        draw(modal->GetID("Save and Open"), modal); draw();
        Check(read(root / "A.lua") == edited && read(root / "B.lua") == second,
            "Save-and-open lost UTF-8 edits or overwrote the next file");
        replace("return { discarded = true }\n");
        select(0, "A.lua"); draw(modal->GetID("Discard and Open"), modal); draw();
        Check(read(root / "B.lua") == second, "Discard branch saved an unwanted draft");
        replace("return { reverted = false }\n");
        draw(code->GetID("Revert"), code); draw(); focus();
        Check(GImGui->InputTextState.TextA.Data && std::string(GImGui->InputTextState.TextA.Data) == edited,
            "Revert did not reload saved text");
        select(2, "Large.lua"); focus(); key(ImGuiKey_End, true);
        io.AddInputCharactersUTF8("-- tail\n"); draw(); draw();
        key(ImGuiKey_S, true); draw();
        Check(read(root / "Large.lua") == large + "-- tail\n", "Large script save truncated source beyond the former fixed buffer");
        select(3, "Nul.lua");
        Check(visible.find("NUL") != std::string::npos && read(root / "Nul.lua") == std::string("a\0b", 3),
            "Invalid text load hid its error or modified the source");
        // 失败写入使用当前 fixture 中的同名目录，不碰作者项目或系统权限。
        select(1, "B.lua"); replace("return { retry = true }\n");
        fs::remove(root / "B.lua"); Check(fs::create_directory(root / "B.lua"), "Could not create owned write-rejection fixture");
        draw(code->GetID("Save"), code); draw();
        Check(visible.find(u8"保存失败") != std::string::npos && fs::is_directory(root / "B.lua"),
            "Save failure hid feedback or replaced the owned directory");
        Check(fs::remove(root / "B.lua"), "Could not remove owned empty rejection directory");
        draw(code->GetID("Save"), code); draw();
        Check(read(root / "B.lua") == "return { retry = true }\n", "Save failure discarded the retryable draft");
        Check(!editor.HasUnsavedChanges(), "Saved script remained dirty for global authoring gates");
        const std::string globalDraft = u8"-- 全局保存草稿\nreturn { global = true }\n";
        replace(globalDraft);
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::Scriptor) = false;
        draw();
        Check(editor.HasUnsavedChanges(), "Hiding the script window discarded its pending draft");
        VansEditorAuthoringCommandContext exitContext; exitContext.assetsDirty = editor.HasUnsavedChanges();
        VansEditorAuthoringCommandOperations exitOperations; bool exited = false;
        exitOperations.requestExit = [&] { exited = true; }; exitOperations.logWarning = [](const std::string&) {};
        Check(VansEditorAuthoringCommandController::Execute(VansEditorAuthoringCommand::Exit, exitContext, exitOperations) ==
            VansEditorAuthoringCommandOutcome::ExitRejectedDirtyAssets && !exited,
            "Global authoring gate accepted an unsaved script draft");
        Check(editor.SavePendingChanges(api) && !editor.HasUnsavedChanges() && read(root / "B.lua") == globalDraft &&
            editor.SavePendingChanges(api), "Global save could not persist a hidden script draft or repeat a no-op");
        *VansEditorWindow::WindowOpenState(VansEditorWindowId::Scriptor) = true; draw();
        Check(!api.GetProjectConfigSnapshot().dirty, "Script UI dirtied project configuration");
        write(root / "A.lua", original); write(root / "B.lua", second); write(root / "Large.lua", large);
        std::cout << "EDITOR_SCRIPTOR_PASS scale=" << scale
            << " widths=3 original_ids=1 utf8=1 undo_redo=1 switch_save_cancel_discard=1 revert=1 large_source=1 read_error=1 save_retry=1 hidden_draft=retained global_save=1 exit_gate=1\n";
    }
    Check(api.SetProjectScriptSearchPaths(rootsBefore).success && api.SaveProjectDocuments().success,
        "Script UI fixture did not restore the project roots");
}

static void TestProjectCreationDialogContract(Vans::EditorAPI::EngineAPIImpl& api, bool hasRig)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    const auto previousSelection = Vans::VansEditorSelectionService::Get().Snapshot();
    for (float scale : {1.0f, 1.25f, 1.5f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* context) {
            ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60;
        io.DisplaySize = ImVec2(2560, 1440); io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        VansProjectWindow editor;
        const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* target = nullptr) {
            ImGui::NewFrame();
            if (activate)
            {
                ImGui::FocusWindow(target); GImGui->NavWindow = target; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavDisableHighlight = false; GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            editor.ShowWindow(api); ImGui::Render();
        };
        draw(); draw();
        const auto expectModal = [&](const char* name) {
            auto* modal = ImGui::FindWindowByName(name);
            Check(modal && modal->Active && !GImGui->OpenPopupStack.empty(), "Project creation lost its actual modal");
            Check(modal->ID == ImHashStr(name) && modal->ContentSize.x <= modal->InnerRect.GetWidth() + 1 &&
                std::abs(modal->Pos.x + modal->Size.x * .5f - 1280) <= 1 &&
                std::abs(modal->Pos.y + modal->Size.y * .5f - 720) <= 1,
                "Project creation modal changed native identity, overflowed or lost centering");
            return modal;
        };
        editor.RequestAssetCreation(ProjectAssetCreationKind::Timeline); draw(); draw(); draw();
        auto* modal = expectModal("Create Timeline");
        Check(std::strcmp(ImGui::GetWindowDisplayName(modal), u8"创建 Timeline") == 0,
            "Timeline creation still exposes its internal persistent label");
        draw(modal->GetID("Name"), modal); draw();
        auto* input = ImGui::GetInputTextState(modal->GetID("Name"));
        Check(input && GImGui->ActiveId == input->ID, "Timeline creation name is not a native editable input");
        input->SelectAll(); io.AddInputCharactersUTF8("../invalid-name"); draw();
        draw(modal->GetID("Create"), modal); draw();
        modal = expectModal("Create Timeline");
        const auto errorColor = VansEditorTheme::ColorU32(VansEditorColor::Error);
        const auto hasError = [&] { return std::any_of(modal->DrawList->VtxBuffer.begin(), modal->DrawList->VtxBuffer.end(),
            [&](const ImDrawVert& vertex) { return vertex.col == errorColor; }); };
        Check(hasError(), "Invalid Timeline name failed without visible feedback");
        draw(modal->GetID("Name"), modal); draw();
        input = ImGui::GetInputTextState(modal->GetID("Name")); Check(input, "Timeline correction lost its input");
        input->SelectAll(); io.AddInputCharactersUTF8(u8"已更正的名称"); draw(); draw();
        Check(!hasError(), "Editing a creation draft kept stale failure feedback");
        draw(modal->GetID("Cancel"), modal); draw();
        Check(GImGui->OpenPopupStack.empty(), "Timeline creation Cancel left a modal open");

        editor.RequestAssetCreation(ProjectAssetCreationKind::AnimatorController); draw(); draw(); draw();
        modal = expectModal("Create Animator");
        Check(std::strcmp(ImGui::GetWindowDisplayName(modal), u8"创建动画控制器") == 0,
            "Animator creation still exposes its internal persistent label");
        if (!hasRig)
        {
            draw(modal->GetID("Create"), modal); draw();
            expectModal("Create Animator");
            Check(!std::filesystem::exists(std::filesystem::u8path(api.GetProjectRootPath()) / "Assets/New Animator.vanimator"),
                "Animator modal accepted its missing required Rig");
        }
        else
        {
            draw(modal->GetID("Animation Rig"), modal); draw();
            Check(GImGui->OpenPopupStack.Size == 2, "Animator Rig reference lost its native combo popup");
            io.AddKeyEvent(ImGuiKey_Escape, true); draw();
            io.AddKeyEvent(ImGuiKey_Escape, false); draw();
        }
        draw(modal->GetID("Cancel"), modal); draw();
        Check(GImGui->OpenPopupStack.empty(), "Animator creation Cancel left a modal open");
    }
    Vans::VansEditorSelectionService::Get().Apply(EditorSelectionOperation::Replace, previousSelection.objects,
        previousSelection.active, previousSelection.source);
    std::cout << "EDITOR_PROJECT_CREATION_MODAL_PASS scales=3 timeline=invalid+correction+cancel animator_rig="
        << (hasRig ? "available+combo" : "missing+disabled") << " ids=preserved bounds=contained\n";
}

static void TestEditorProjectContract(bool particleCreationOnly=false)
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    namespace fs = std::filesystem;
    using Json = nlohmann::ordered_json;
    auto& project = VansProjectManager::Get();
    Check(!project.IsProjectLoaded(), "GAF simulation contract requires an isolated project");
    EngineAPIImpl api;
    GAFSimulationRequest request;
    const auto closed = api.SimulateGAFAction(request);
    Check(!closed.success && closed.message == "Open a project before running the Gameplay Action Simulator",
        "GAF simulation accepted an absent project");
    const fs::path parent = fs::weakly_canonical(fs::temp_directory_path());
    const fs::path fixture = parent / ("ForestEditorProject-" + VansAssetGuid::New().ToString());
    Check(fs::create_directory(fixture), "GAF simulation fixture already exists");
    struct Cleanup
    {
        fs::path path, parent;
        bool Clear()
        {
            VansAssetDocumentRegistry::Get().Clear();
            if (VansProjectManager::Get().IsProjectLoaded()) VansProjectManager::Get().CloseProject();
            if (path.empty()) return true;
            std::error_code error;
            const auto resolved = fs::weakly_canonical(path, error);
            if (error || resolved != path || resolved.parent_path() != parent) return false;
            fs::remove_all(path, error);
            if (error) return false;
            path.clear();
            return true;
        }
        ~Cleanup() { if (!Clear()) std::cerr << "GAF simulation fixture cleanup failed\n"; }
    } cleanup{fixture, parent};
    const fs::path sourceRoot = fs::path(__FILE__).parent_path().parent_path().parent_path();
    std::string error;
    Check(project.ConfigureEngineRoot(sourceRoot, error), error.c_str());
    VansProjectConfig config; config.SetDefaults("GAF Simulation Contract");
    for (const char* directory : {"Assets", "Scenes", "Scripts", "ProjectSettings"})
        fs::create_directory(fixture / directory);
    Check(config.SaveToFile((fixture / "ForestProject.json").string()), "GAF fixture config write failed");
    VansProjectSettings settings; settings.SetDefaults();
    Check(VansProjectSettingsStorage::SaveRenderSettings((fixture / config.renderSettings).string(),
        settings.BuildRenderSettingsData(), error), error.c_str());
    Check(VansProjectSettingsStorage::SavePhysicsSettings((fixture / config.physicsSettings).string(),
        settings.BuildPhysicsSettingsData(), error), error.c_str());
    Check(VansNavigationSettingsStorage::Save(fixture / config.navigationSettings,
        settings.GetNavigationSettings(), error), error.c_str());
    VansEngine::VansCollisionLayerConfig layers; layers.ResetToDefaults();
    Check(VansEngine::VansCollisionLayerStorage::SaveAtomic((fixture / config.collisionLayerSettings).string(),
        layers, error), error.c_str());
    VansEngine::VansAudioMixConfig audio; audio.displayName = "GAF Simulation Contract";
    Check(VansEngine::VansAudioMixConfigStorage::SaveAtomic(fixture / config.audioSettings, audio, error), error.c_str());
    Check(VansGAFProjectConfiguration::EnsureProjectFiles(fixture / "ProjectSettings",
        sourceRoot / "EngineAssets/GAF/ProjectSettings", error), error.c_str());
    VansProjectOpenRequest open; open.m_ProjectRootPath = fixture.string();
    open.m_Options.m_UpdateRecentProjects = false;
    const auto opened = project.OpenProject(open); Check(opened.m_Opened, opened.m_Message.c_str());
    if (particleCreationOnly)
    {
        ProjectAssetCreateRequest input;
        input.kind = ProjectAssetCreationKind::Particle;
        input.directoryPath = (fixture / "Assets").string();
        const auto made = api.CreateProjectAsset(input);
        Check(made.success, made.message.c_str());
        const fs::path file = made.assetPath;
        const auto metadata = VansAssetMeta::MetaPathFor(file);
        const auto entry = project.GetAssetDatabase()->Find(file);
        Check(entry && entry->generation==1 && entry->guid.ToString()==made.assetGuid &&
              fs::is_regular_file(metadata) && file.extension()==".particle","Particle publication missing source or metadata");
        const auto page = api.GetProjectDirectorySnapshot(file.parent_path());
        Check(page && std::any_of(page->entries.begin(),page->entries.end(),[&](const auto& item) {
            return item.path==file && item.opensAuthoring && item.type==AssetType::Particle;
        }), "Particle tile did not expose graph authoring");
        auto trial=api.CreateParticlePreview();
        auto doc=VansAssetDocumentRegistry::Get().GetOrOpen(file);
        Check(doc && doc->sourceDocument.IsLoaded(),"Cannot load new particle");
        const auto source=doc->sourceDocument.SerializedRootSnapshot();
        Check(trial->Compile(source,error) && trial->Snapshot().bindings==2 &&
            trial->Tick(ParticlePreviewAction::Advance,.5f,error) && trial->Snapshot().alive==24,
            "New particle graph did not play its published defaults");
        auto candidate=source;
        const auto path="/graph/parameters/0/value";
        *FindSerializedPointer(candidate,path)=VansSerializedValue::Float(10);
        Check(VansAssetDocumentEditService::ReplaceRoot(doc->sourceDocument,candidate).success,
            "Graph parameter edit failed");
        const auto saved=VansEditorAssetSaveService::Get().SaveAsset(api,doc);
        Check(saved.ok && saved.wroteFile && !doc->sourceDocument.IsDirty(),saved.message.c_str());
        VansAssetDocument reloaded;
        Check(reloaded.Load(file,error) && trial->Compile(reloaded.SerializedRootSnapshot(),error) &&
            trial->Tick(ParticlePreviewAction::Advance,.5f,error) && trial->Snapshot().alive==5 &&
            project.GetAssetDatabase()->Find(file)->guid.ToString()==made.assetGuid,
            "Particle save/reload lost identity or linked value");
        *FindSerializedPointer(candidate,path)=VansSerializedValue::Float(-1);
        Check(VansAssetDocumentEditService::ReplaceRoot(doc->sourceDocument,candidate).success &&
            !VansEditorAssetSaveService::Get().SaveAsset(api,doc).ok && reloaded.Load(file,error) &&
            ReadSerializedNumber(*FindSerializedPointer(reloaded.SerializedRootSnapshot(),path))==10,
            "Invalid graph edit reached the published file");
        std::cout << "EDITOR_PARTICLE_PROJECT_PASS create=1 guid=1 opensGraph=1 save=1 reload=1 defaultCount=24 editedCount=5 invalidRejected=1\n";
        return;
    }
    TestDirectionalSceneDirectScaleContract();
    TestLightingCookieContract();
    TestRuntimePunctualLightIdentityContract();
    TestRuntimeLightTransformSyncContract();
    const auto create = [&](ProjectAssetCreationKind kind, const char* name, const std::string& rigGuid = {})
    {
        ProjectAssetCreateRequest input;
        input.kind = kind;
        input.name = name;
        input.animationRigGuid = rigGuid;
        input.directoryPath = (fixture / "Assets").string();
        const auto created = api.CreateProjectAsset(input); Check(created.success, created.message.c_str());
        const auto record = project.GetAssetDatabase()->Find(created.assetPath);
        Check(record && record->guid.ToString() == created.assetGuid && record->generation == 1,
            "Project asset creation did not publish the new identity exactly once");
        return created.assetPath;
    };

    const auto directory = fixture / "Assets" / "BrowserContract";
    fs::create_directory(directory);
    const auto emptyPage = api.GetProjectDirectorySnapshot(directory);
    Check(emptyPage->error.empty() && emptyPage->entries.empty() &&
        api.GetProjectDirectorySnapshot(directory) == emptyPage,
        "A stable directory did not reuse its immutable snapshot");
    fs::create_directory(directory / "Empty");
    const auto external = directory / "External.vtimeline";
    ProjectAssetCreateRequest timeline;
    timeline.directoryPath = directory.string();
    timeline.kind = ProjectAssetCreationKind::Timeline;
    timeline.name = "Cutscene";
    const auto createdTimeline = api.CreateProjectAsset(timeline);
    Check(createdTimeline.success && !createdTimeline.assetGuid.empty(), createdTimeline.message.c_str());
    const auto duplicate = api.CreateProjectAsset(timeline);
    Check(!duplicate.success && duplicate.assetPath.empty(), "Timeline conflict silently created a second file");
    fs::copy_file(createdTimeline.assetPath, external);
    const auto meta = VansAssetMeta::MetaPathFor(external);
    Check(!api.ResolveAssetPath(external) && !fs::exists(meta),
        "A catalog lookup implicitly imported an external file");

    const auto waitForEntry = [&](const fs::path& path, bool present)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < until)
        {
            const auto page = api.GetProjectDirectorySnapshot(directory);
            const auto entry = std::find_if(page->entries.begin(), page->entries.end(),
                [&](const auto& candidate) { return candidate.path == path; });
            if ((entry != page->entries.end()) == present && page->error.empty())
                return page;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        throw std::runtime_error("Project directory change was not visible in time");
    };

    const auto unindexed = waitForEntry(external, true);
    Check(std::any_of(unindexed->entries.begin(), unindexed->entries.end(),
        [&](const auto& entry) { return entry.path == directory / "Empty" && entry.directory; }),
        "Empty physical folders were dropped from the catalog");
    Check(std::any_of(unindexed->entries.begin(), unindexed->entries.end(),
        [&](const auto& entry) { return entry.path == external && entry.assetGuid.empty(); }),
        "An unregistered physical file was not visible without an asset identity");
    const auto imported = api.RefreshProjectAssets({external}, true);
    Check(imported.success, imported.message.c_str());
    const auto identity = api.ResolveAssetPath(external);
    const auto registered = api.GetProjectDirectorySnapshot(directory);
    Check(identity && std::any_of(registered->entries.begin(), registered->entries.end(),
        [&](const auto& entry) { return entry.path == external && entry.assetGuid == identity->guid; }),
        "Explicit import did not update the directory and path identity together");
    const auto renamed = directory / "Renamed.vtimeline";
    fs::rename(external, renamed);
    waitForEntry(renamed, true);
    waitForEntry(external, false);
    Check(!api.ResolveAssetPath(external), "A renamed external asset retained its former path identity");
    fs::remove(renamed);
    waitForEntry(renamed, false);

    for (int index = 0; index < 512; ++index)
        std::ofstream(directory / ("Note-" + std::to_string(index) + ".txt"));
    auto populated = waitForEntry(directory / "Note-511.txt", true);
    int stableReads = 0;
    for (int read = 0; read < 120 && stableReads < 60; ++read)
    {
        auto page = api.GetProjectDirectorySnapshot(directory);
        stableReads = page == populated ? stableReads + 1 : 0;
        populated = std::move(page);
    }
    Check(stableReads == 60, "A populated stable directory was repeatedly enumerated");

    ProjectAssetCreateRequest animator;
    animator.directoryPath = (fixture / "Assets").string();
    animator.kind = ProjectAssetCreationKind::AnimatorController;
    Check(!api.CreateProjectAsset(animator).success &&
        !fs::exists(fixture / "Assets" / "New Animator.vanimator"),
        "Animator creation left a file without a required Rig");

    TestProjectCreationDialogContract(api, false);
    VansGraphics::VansAnimationRigAsset rig;
    rig.name = "Contract Rig";
    rig.skeletonGuid = VansAssetGuid::New().ToString();
    const auto rigPath = fixture / "Assets" / "ContractRig.vanimrig";
    Check(VansGraphics::VansAnimationRigStorage::SaveAtomic(rigPath, rig, error), error.c_str());
    const auto importedRig = api.RefreshProjectAssets({rigPath}, true);
    Check(importedRig.success, importedRig.message.c_str());
    const auto rigRecord = api.ResolveAssetPath(rigPath);
    Check(rigRecord.has_value(), "The new Rig is missing from the index");
    const auto animatorPath = create(ProjectAssetCreationKind::AnimatorController, "", rigRecord->guid);
    Check(fs::is_regular_file(animatorPath), "Animator with a published Rig could not be created");

    for (const auto kind : {ProjectAssetCreationKind::BoneMask, ProjectAssetCreationKind::Particle,
        ProjectAssetCreationKind::ClothMaterial, ProjectAssetCreationKind::SkinProfile,
        ProjectAssetCreationKind::AudioReverbPreset, ProjectAssetCreationKind::AudioBusSnapshot,
        ProjectAssetCreationKind::AudioDuckingRules})
    {
        const auto path = create(kind, "");
        Check(fs::is_regular_file(path) && fs::is_regular_file(VansAssetMeta::MetaPathFor(path)),
            "Asset creation returned success without publishing both source and metadata");
    }
    const auto firstSkin = directory / "Neutral Skin.skinprofile";
    const auto occupiedMeta = VansAssetMeta::MetaPathFor(firstSkin);
    { std::ofstream sentinel(occupiedMeta); sentinel << "{}"; }
    ProjectAssetCreateRequest skin;
    skin.directoryPath = directory.string();
    skin.kind = ProjectAssetCreationKind::SkinProfile;
    const auto numbered = api.CreateProjectAsset(skin);
    Check(numbered.success && fs::path(numbered.assetPath).stem() == "Neutral Skin 1" &&
        !fs::exists(firstSkin), "A metadata-only collision was not preserved");
    const auto rollbackPath = directory / "Invalid Skin.skinprofile";
    const VansNamedAuthoringAsset rollbackRequest{
        directory, fixture / "Assets", "Invalid Skin", VansAssetType::SkinProfile, false};
    const auto rolledBack = VansAuthoringAssetCreationService::CreateNamed(
        *project.GetAssetDatabase(), project.GetAssetObjectRepository(), rollbackRequest,
        [](const auto&, auto, auto& source, auto&) {
            source = VansSerializedValue::Object({{"scattering", VansSerializedValue::String("invalid")}});
            return true;
        });
    Check(!rolledBack && !fs::exists(rollbackPath) && !fs::exists(VansAssetMeta::MetaPathFor(rollbackPath)) &&
        !project.GetAssetDatabase()->Find(rollbackPath),
        "Bootstrap failure left an asset source, metadata, or live registration");
    std::cout << "EDITOR_ASSET_CREATE_AND_BROWSER_PASS stableReads=60 minimumFiles=512\n";

    const auto action = create(ProjectAssetCreationKind::ActionDefinition, "SimulationAction");
    const auto graph = create(ProjectAssetCreationKind::ActionGraph, "SimulationGraph");
    TestGafWindowPresentation(api, graph);
    const auto original = api.OpenGAFAsset(action); Check(original.success && original.cookable, "GAF Action template is not cookable");
    const std::string actionId = Json::parse(original.canonicalJson).at("actionId").get<std::string>();
    const auto record = project.GetAssetDatabase()->Find(action); Check(record.has_value(), "GAF simulation asset is not indexed");
    const auto readSource = [&]() { std::ifstream file(action, std::ios::binary); return std::string(std::istreambuf_iterator<char>(file), {}); };
    const std::string sourceBytes = readSource();
    bool inferredAll = true;
    unsigned stableCases = 0;
    const auto run = [&](const char* label, bool automatic)
    {
        const auto result = api.SimulateGAFAction(request);
        Json actions = Json::array();
        for (const auto& step : result.steps) for (const auto& host : step.hosts)
            for (const auto& value : host.actions)
                actions.push_back({value.actionId, value.state, value.endReason, value.error, value.elapsedSeconds, value.trace});
        const Json output{{"case", label}, {"mode", int(request.mode)}, {"success", result.success},
            {"canActivate", result.canActivate}, {"activated", result.activated}, {"disposition", result.disposition},
            {"error", result.error}, {"reason", result.reasonCode}, {"message", result.message},
            {"steps", result.steps.size()}, {"actions", actions}};
        std::cout << (automatic ? "EDITOR_GAF_SIMULATION_AUTO " : "EDITOR_GAF_SIMULATION_STABLE ") << output.dump() << '\n';
        if (!automatic) ++stableCases;
        return result;
    };
    const auto allowed = [&](const GAFSimulationResult& result, const std::string& reference)
    {
        return result.success && result.canActivate && result.actionReference == reference && result.error == "None" &&
            result.activated == (request.mode == GAFSimulationMode::Execute) &&
            result.steps.size() == (request.mode == GAFSimulationMode::Execute ? request.tickCount + 1 : 1);
    };
    request.tickCount = 3;
    for (const auto mode : {GAFSimulationMode::CanActivate, GAFSimulationMode::Execute})
    {
        request.mode = mode; request.sourcePath = action;
        for (const auto& reference : {actionId, action, record->guid.ToString()})
        {
            request.actionReference = reference;
            const auto result = run(reference == actionId ? "explicit-id" : reference == action ? "explicit-path" : "explicit-guid", false);
            Check(allowed(result, reference), "GAF explicit Action reference did not preserve execution");
        }
        request.actionReference = "Gameplay.Simulation.Missing";
        const auto missing = run("explicit-missing", false);
        Check(!missing.success && missing.actionReference == request.actionReference, "GAF silently replaced an explicit invalid reference");
        request.actionReference.clear();
        inferredAll = allowed(run("current-action", true), actionId) && inferredAll;
        request.sourcePath = graph;
        const auto nonAction = run("graph-without-action", false);
        Check(!nonAction.success && nonAction.message == "Select an Action reference when simulating a non-Action asset",
            "GAF non-Action source no longer requires an explicit Action");
        request.actionReference = actionId;
        Check(allowed(run("graph-explicit-action", false), actionId), "GAF graph simulation lost its explicit Action");
    }
    GAFEditorFieldEditRequest edit; edit.sourcePath = action; edit.fieldPath = "/actionId";
    edit.value.kind = GAFEditorValueKind::String; edit.value.stringValue = "Gameplay.Simulation.Unsaved";
    const auto changed = api.SetGAFAssetField(edit);
    Check(changed.success && changed.document.dirty && changed.document.cookable, "GAF working-copy identity edit failed");
    request.sourcePath = action;
    for (const auto mode : {GAFSimulationMode::CanActivate, GAFSimulationMode::Execute})
    {
        request.mode = mode; request.actionReference = edit.value.stringValue;
        Check(allowed(run("working-copy-explicit", false), edit.value.stringValue), "GAF explicit simulation did not use the working copy");
        request.actionReference.clear();
        inferredAll = allowed(run("working-copy-automatic", true), edit.value.stringValue) && inferredAll;
        request.actionReference = actionId;
        Check(!run("working-copy-old-id", false).success, "GAF simulation resolved the stale on-disk identity");
    }
    Check(readSource() == sourceBytes, "GAF simulation implicitly saved the working copy");
    const auto reverted = api.RevertGAFAsset(action);
    Check(reverted.success && !reverted.document.dirty && reverted.document.canonicalJson == original.canonicalJson,
        "GAF simulation changed authoring revert behavior");
    request.actionReference = actionId; request.payloadJson = "{";
    Check(!run("malformed-payload", false).success, "GAF accepted malformed simulation payload");
    request.payloadJson = "{}"; request.tickCount = 10001;
    Check(!run("tick-budget", false).success, "GAF accepted excessive simulation steps");
    // The settings presentation fixture deliberately changes Assets Root and
    // later reopens that project. Exercise this catalog before that mutation.
    TestProjectCreationDialogContract(api, true);
    TestGafDebuggerLifecycleContract(api, fixture, action);
    TestProjectSettingsPresentationContract(api);
    TestComponentInspectorPresentationContract(api);
    TestAssetInspectorContract(api);
    TestProfilerPresentationContract(api);
    TestTextureDiagnosticsPresentationContract();
    TestScriptorPresentationContract(api);
    TestProjectPhysicsTimingContract(api, project);
    TestGafReplayProjectionContract(api, fixture / "Projection.vgaftrace");
    TestGafProjectConfigurationContract(api, project);
    api.CloseProject();
    Check(!api.GetProjectDirectorySnapshot(directory)->error.empty(),
        "Closing the project preserved access to its former browser pages");
    Check(cleanup.Clear() && !fs::exists(fixture), "GAF simulation fixture was not removed");
    Check(inferredAll, "Gameplay simulator did not infer the current ActionDefinition actionId");
    std::cout << "EDITOR_GAF_SIMULATION_REFERENCE_PASS automatic=4 stable=" << stableCases << " cleanup=1\n";
}


static void TestAnimationClipEventsPresentation(const VansGraphics::VansEditorConfiguration& configuration)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = ImVec2(2560, 1440);
    for (const float scale : {1.0f, 1.5f})
    {
        VansEditorTheme::Apply(configuration, scale);
        AnimationClipEventDocument document; document.duration = 5;
        document.clipName = "Original clip";
        for (int row = 0; row < 48; ++row)
            document.events.push_back({static_cast<std::uint64_t>(row + 1), row * .1f,
                "Event" + std::to_string(row), "null"});
        bool dirty = false, open = false;
        int saveRequests = 0, closeRequests = 0;
        std::string error;
        ImVec2 requestedSize;
        ImGuiWindow* modal = nullptr;
        ImGuiTable* table = nullptr;
        const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* focus = nullptr)
        {
            ImGui::NewFrame();
            ImGui::Begin("AnimationClipEventsContractHost", nullptr, ImGuiWindowFlags_NoSavedSettings);
            if (!open) { ImGui::OpenPopup("Clip Events"); open = true; }
            if (requestedSize.x > 0) ImGui::SetNextWindowSize(requestedSize, ImGuiCond_Always);
            VansEditorWidgets::PrepareDialogWindow();
            if (ImGui::BeginPopupModal("Clip Events", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking))
            {
                modal = ImGui::GetCurrentWindow();
                const int clipDepth = modal->DrawList->_ClipRectStack.Size;
                if (activate)
                {
                    ImGui::FocusWindow(focus);
                    GImGui->NavWindow = focus; GImGui->NavId = activate;
                    GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                    GImGui->NavActivateFlags = ImGuiActivateFlags_PreferInput;
                    GImGui->NavInputSource = ImGuiInputSource_Keyboard;
                }
                const auto action = DrawAnimationClipEventsPanel(document, dirty, document.clipName.c_str(), error);
                if (action == VansAnimationClipEventsAction::Save) ++saveRequests;
                if (action == VansAnimationClipEventsAction::Close) { ++closeRequests; ImGui::CloseCurrentPopup(); }
                table = GImGui->Tables.GetByKey(modal->GetID("##clip-events"));
                Check(ImGui::GetCurrentWindow() == modal && GImGui->LastItemData.Rect.Max.y <= modal->InnerRect.Max.y,
                    "Clip event rows or errors pushed footer actions outside the dialog");
                Check(modal->DrawList->_ClipRectStack.Size == clipDepth, "Clip event values leaked clipping into the footer");
                ImGui::EndPopup();
            }
            ImGui::End(); ImGui::Render();
        };
        draw(); draw(); draw();
        Check(modal && table && table->ColumnsCount == 4 && table->InnerWindow->ScrollMax.y > 0,
            "Clip events did not retain a bounded, independently scrolling four-column table");
        Check(!dirty && saveRequests == 0 && document.events.size() == 48,
            "Viewing Clip events mutated the DTO or requested a save");
        Check(std::abs(modal->Pos.x + modal->Size.x * .5f - 1280) <= 1 &&
            std::abs(modal->Pos.y + modal->Size.y * .5f - 720) <= 1,
            "Clip event dialog is not centered on appearance");
        Check(std::strcmp(ImGui::GetWindowDisplayName(modal), u8"动画事件 / Clip Events") == 0 &&
            modal->ID == ImHashStr("Clip Events"), "Clip event caption changed its native persistent identity");
        // Keyboard activation reaches the real production InputText at its pre-table ID.
        const int firstRow = 0;
        const auto rowId = ImHashData(&firstRow, sizeof(firstRow), modal->ID);
        const auto nameId = ImHashStr("Name", 0, rowId);
        draw(nameId, table->InnerWindow); draw();
        Check(GImGui->ActiveId == nameId, "Clip event table lost the original Name field identity");
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); draw();
        io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8("Renamed event"); draw();
        io.AddKeyEvent(ImGuiKey_Enter, true); draw(); io.AddKeyEvent(ImGuiKey_Enter, false); draw();
        Check(dirty && document.events[0].name == "Renamed event" && document.events[1].name == "Event1",
            "Clip event name edit failed or changed another row");
        draw(ImHashStr("Remove", 0, rowId), table->InnerWindow); draw();
        Check(document.events.size() == 47 && document.events.front().id == 2,
            "Clip event table removed the wrong row or lost the original removal command");
        requestedSize = ImVec2(configuration.style.dialogMinimumSize[0] * scale,
            configuration.style.dialogMinimumSize[1] * scale);
        error = "Existing save validation failed: reopen the changed clip before saving events. " + std::string(400, 'x');
        draw(); draw(); draw();
        Check(modal->ContentSize.x <= modal->InnerRect.GetWidth() + 1 &&
            modal->Pos.x + modal->Size.x <= io.DisplaySize.x && modal->Pos.y + modal->Size.y <= io.DisplaySize.y,
            "Narrow Clip event dialog overflowed its bounds");
        draw(modal->GetID("Add Event"), modal); draw();
        Check(document.events.size() == 48 && document.events.back().id == 0 &&
            document.events.back().time == 0 && document.events.back().name == "NewEvent" &&
            document.events.back().payloadJson == "null", "Clip event add changed its existing defaults");
        draw(modal->GetID("Save Clip Events"), modal); draw();
        Check(saveRequests == 1 && dirty && closeRequests == 0,
            "Event view saved itself, cleared dirty prematurely or closed on a save request");
        draw(modal->GetID("Discard and Close"), modal); draw();
        Check(closeRequests == 1 && saveRequests == 1 && GImGui->OpenPopupStack.empty(),
            "Event discard requested a save or failed to close its modal");
        open = false;
    }
    std::cout << "EDITOR_CLIP_EVENTS_PRESENTATION_PASS dpi=1+1.5 rows=48 bounded_table=1 widths=default+minimum original_ids=edit+remove+add+save+discard footer=visible error=scrollable save=owner_only\n";
}

static void TestAnimGraphPresentationContract(const VansGraphics::VansEditorConfiguration& configuration)
{
    using namespace Vans;
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    namespace ne = ax::NodeEditor;
    EngineAPIImpl api;
    AnimatorDocumentDTO asset; asset.name = "Presentation Animator";
    asset.animationRigGuid = VansAssetGuid::New().ToString();
    AnimatorGraphDTO graph; graph.id = "main"; graph.name = "Main";
    graph.graph = std::make_unique<AnimationGraphDTO>();
    auto entry = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::Entry);
    auto output = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::Output);
    entry->m_EditorLayout.x = .375f; entry->m_EditorLayout.y = .625f;
    output->m_EditorLayout.x = 800.375f; output->m_EditorLayout.y = .625f;
    const int entryId = graph.graph->AddNode(std::move(entry));
    const int outputId = graph.graph->AddNode(std::move(output));
    graph.graph->AddLink(entryId, 0, outputId, 0);
    asset.graphs.push_back(std::move(graph));
    AnimatorGraphDTO post; post.id = "post"; post.name = "Target Post Process";
    post.role = AnimatorGraphDTO::Role::TargetPostProcess; post.graph = std::make_unique<AnimationGraphDTO>();
    auto targetInput = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::TargetPoseInput);
    auto targetOutput = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::Output);
    targetOutput->m_EditorLayout.x = 400;
    const int targetInputId = post.graph->AddNode(std::move(targetInput));
    const int targetOutputId = post.graph->AddNode(std::move(targetOutput));
    post.graph->AddLink(targetInputId, 0, targetOutputId, 0);
    asset.graphs.push_back(std::move(post));
    AnimationLayerDTO layer; layer.id = "base"; layer.name = "Base"; layer.kind = Vans::EditorAPI::VansAnimationLayerKind::Base;
    asset.layers.push_back(layer);
    AnimationGraphSetDTO set; set.id = "default"; set.name = "Default"; set.bindings.push_back({"base", "main", true});
    asset.graphSets.push_back(set); asset.defaultGraphSetId = "default";
    for (const auto type : {AnimatorParamType::Float, AnimatorParamType::Bool, AnimatorParamType::Int,
        AnimatorParamType::Trigger, AnimatorParamType::Vector3, AnimatorParamType::Quaternion})
    {
        AnimatorParameterDTO parameter; parameter.name = "Parameter" + std::to_string(static_cast<int>(type));
        parameter.type = type; asset.parameters.push_back(parameter);
    }
    asset.clipRefs.push_back({"Existing clip", VansAssetGuid::New().ToString(), "Assets/Existing.vclip"});
    const auto encoded = api.EncodeAnimatorDocument(asset);
    Check(encoded.success, encoded.message.c_str());
    auto& registry = VansAssetDocumentRegistry::Get();
    struct ClearDocuments { ~ClearDocuments() { VansAssetDocumentRegistry::Get().Clear(); } } clearDocuments;
    const auto path = std::filesystem::temp_directory_path() / "ForestAnimGraphPresentation.vanimator";
    std::string error;
    auto document = registry.CreateInMemory(path, DecodeSerializedValueJson(nlohmann::json::parse(encoded.canonicalJson)),
        VansSerializedValue::Object({}), false, error);
    Check(document != nullptr, error.c_str());
    const auto originalState = document->sourceDocument.CurrentStateId();
    const bool originalDirty = document->IsDirty(); // CreateInMemory 创建的未保存资源本就为 dirty。
    const auto originalRoot = EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot());
    const auto checkUnchanged = [&](const char* stage)
    {
        if (document->sourceDocument.CurrentStateId() != originalState || document->IsDirty() != originalDirty)
        {
            std::cout << "EDITOR_ANIMGRAPH_UNEXPECTED_EDIT stage=" << stage << " diff=" << nlohmann::json::diff(originalRoot,
                EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot())).dump() << '\n';
            Check(false, "Animator inspection or view command changed authoring data");
        }
    };
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60.0f;
    io.DisplaySize = ImVec2(2560, 1440); io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    VansEditorTheme::Apply(configuration, 1.5f);
    VansAnimGraphEditorWindow editor; editor.Open(path.string());
    float requestedWidth = 0;
    ne::Config nodeConfig; nodeConfig.SettingsFile = nullptr;
    std::unique_ptr<ne::EditorContext, decltype(&ne::DestroyEditor)> unrelated(ne::CreateEditor(&nodeConfig), ne::DestroyEditor);
    const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* focus = nullptr, bool input = false)
    {
        ImGui::NewFrame();
        if (focus) ImGui::FocusWindow(focus);
        if (activate)
        {
            GImGui->NavWindow = focus; GImGui->NavId = activate;
            GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
            GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            if (input) GImGui->NavActivateFlags = ImGuiActivateFlags_PreferInput;
        }
        ne::SetCurrentEditor(unrelated.get());
        if (requestedWidth > 0) ImGui::SetNextWindowSize(ImVec2(requestedWidth, 1200), ImGuiCond_Always);
        editor.ShowWindow(api);
        Check(ne::GetCurrentEditor() == unrelated.get(), "AnimGraph leaked its node editor context into another document");
        ImGui::Render();
    };
    draw(); draw(); draw();
    checkUnchanged("open");
    auto* shell = ImGui::FindWindowByName("###AnimGraphEditor");
    Check(editor.IsOpen() && shell && shell->Size.x >= 2000 && shell->Size.y >= 1000,
        "AnimGraph default workspace is unavailable or too narrow");
    const auto child = [](ImGuiWindow* parent, const char* name) -> ImGuiWindow*
    {
        for (auto* window : GImGui->Windows)
            if (window->ParentWindow == parent && std::strstr(window->Name, name)) return window;
        return nullptr;
    };
    auto* left = child(shell, "LeftPanel"); auto* workspace = child(shell, "AnimationWorkspace");
    auto* properties = child(shell, "NodeProperties"); auto* canvas = child(workspace, "GraphCanvas");
    Check(left && workspace && properties && canvas && left->Pos.x + left->Size.x <= workspace->Pos.x &&
        workspace->Pos.x + workspace->Size.x <= properties->Pos.x, "AnimGraph three-column workspace overlaps or is incomplete");
    Check(left->GetID("Name") != left->GetID("Name##Node"), "Animator and selected node share one text input ID");
    auto* nodeProperties = child(properties, "##animator-node-properties");
    Check(nodeProperties, "AnimGraph node inspector has no independent scrolling body");
    const float emptyPropertiesHeight = nodeProperties->ContentSize.y;
    // 从实际画布几何找到节点标题命中区，再用原生鼠标单击；不直接改私有选择状态。
    const ImU32 headerColor = VansEditorTheme::ColorU32(VansEditorColor::Surface2);
    const auto nodeHeaders = [&](std::size_t expected = 2)
    {
        std::vector<ImRect> headers;
        for (auto* candidate : GImGui->Windows)
        {
            if (!candidate->Active || (candidate->Flags & ImGuiWindowFlags_Popup)) continue;
            auto* ancestor = candidate;
            while (ancestor && ancestor != canvas) ancestor = ancestor->ParentWindow;
            if (!ancestor) continue;
            const auto& vertices = candidate->DrawList->VtxBuffer;
            for (int index = 0; index + 3 < vertices.Size; ++index)
            {
                const auto& a = vertices[index]; const auto& b = vertices[index+1];
                const auto& c = vertices[index+2]; const auto& d = vertices[index+3];
                if (a.col == headerColor && b.col == headerColor && c.col == headerColor && d.col == headerColor &&
                    b.pos.x-a.pos.x > 100 && b.pos.y == a.pos.y && c.pos.x == b.pos.x &&
                    c.pos.y-a.pos.y > ImGui::GetFontSize()*1.2f && c.pos.y-a.pos.y < ImGui::GetFontSize()*4 &&
                    d.pos.x == a.pos.x && d.pos.y == c.pos.y)
                    headers.emplace_back(a.pos, c.pos);
            }
        }
        std::sort(headers.begin(), headers.end(), [](const ImRect& a, const ImRect& b) { return a.Min.x < b.Min.x; });
        if (headers.size() != expected) {
            std::cout << "EDITOR_ANIMGRAPH_HEADER_COUNT expected=" << expected << " actual=" << headers.size();
            for (const auto& header : headers) std::cout << " rect=" << header.Min.x << ',' << header.Min.y << ',' << header.Max.x << ',' << header.Max.y;
            std::cout << '\n';
        }
        Check(headers.size() == expected, "Animator fixture has an unexpected number of visible node headers");
        return headers;
    };
    for (const float scale : {1.5f, 1.25f, 1.5f})
    {
        if (VansEditorTheme::ContentScale() != scale) VansEditorTheme::Apply(configuration, scale);
        draw(); draw(); draw();
        const auto headers = nodeHeaders();
        // NodeEditor 的取景动画有独立 zoom；用绘制头宽度消除 zoom 后比较逻辑间距。
        const float viewZoom = headers[0].GetWidth() / (170 * scale + ImGui::GetStyle().FramePadding.x * 2);
        std::cout << "EDITOR_ANIMGRAPH_NODE_LAYOUT scale=" << scale << " first=" << headers[0].Min.x
            << ',' << headers[0].Max.x << " second=" << headers[1].Min.x << ',' << headers[1].Max.x
            << " view_zoom=" << viewZoom << '\n';
        Check(std::abs((headers[1].Min.x - headers[0].Min.x) / viewZoom / scale - 800) <= 1 &&
            headers[0].Max.x < headers[1].Min.x, "AnimGraph node positions and sizes use different DPI units");
        checkUnchanged("dpi_reprojection_fractional_layout");
    }
    const auto fittedHeaders = nodeHeaders();
    Check(canvas->InnerRect.Contains(fittedHeaders.front().Min) && canvas->InnerRect.Contains(fittedHeaders.back().Max),
        "Animator initial fit used incomplete node bounds and clipped the outer nodes");
    const auto nodeHit = nodeHeaders().front().GetCenter();
    Check(canvas->InnerRect.Contains(nodeHit), "Animator fixture has no visible node header to click");
    io.AddMousePosEvent(nodeHit.x, nodeHit.y); draw();
    io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
    Check(nodeProperties->ContentSize.y > emptyPropertiesHeight + ImGui::GetTextLineHeight()*2,
        "Single-click node selection did not reach the real property panel");
    checkUnchanged("single_click");
    auto* tabs = GImGui->TabBars.GetByKey(left->GetID("##animator-sections"));
    Check(tabs && tabs->Tabs.Size == 3, "Animator structure, parameters or clips tab was lost");
    const auto selectTab = [&](int index)
    {
        const auto& tab = tabs->Tabs[index];
        const ImVec2 hit(tabs->BarRect.Min.x + tab.Offset + tab.Width * .5f, tabs->BarRect.GetCenter().y);
        const ImGuiID expected = tab.ID;
        io.AddMousePosEvent(hit.x, hit.y); draw();
        io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
        Check(tabs->SelectedTabId == expected, "Animator task tab lost mouse activation");
        checkUnchanged("task_tab");
    };
    const auto undo = [&]()
    {
        draw(0, left); draw();
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_Z, true); draw();
        io.AddKeyEvent(ImGuiKey_Z, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); draw(); draw();
        checkUnchanged("parameter_or_clip_undo");
    };
    const auto read = [&]()
    {
        auto decoded = api.DecodeAnimatorDocument(EncodeSerializedValueJson<nlohmann::json>(
            document->sourceDocument.SerializedRootSnapshot()).dump());
        Check(decoded.success, decoded.message.c_str());
        return std::move(decoded.document);
    };
    // Original outline command identity selects the existing graph and reveals document settings.
    auto* outline = child(left, "##animator-structure");
    const int graphSetRow = 3000;
    draw(ImHashStr("[Default] Default", 0, ImHashData(&graphSetRow, sizeof(graphSetRow), left->ID)), outline);
    draw(); draw();
    auto* inspectorTabs = GImGui->TabBars.GetByKey(left->GetID("##animator-inspector"));
    Check(inspectorTabs && inspectorTabs->Tabs.Size == 2 &&
        inspectorTabs->SelectedTabId == ImHashStr("###document-properties", 0, inspectorTabs->ID),
        "Graph outline command did not select the document inspector");
    auto* documentProperties = child(properties, "##animator-document-properties");
    Check(documentProperties && documentProperties->WasActive, "Document settings disappeared after relocation");
    checkUnchanged("outline_navigation");
    // Navigation stays visible while the right properties scroll to the selected Graph Set.
    Check(outline->ContentSize.y < outline->Size.y && documentProperties->Scroll.y > 0,
        "Outline still contains configuration forms or failed to reveal its selected settings");
    // Return to the top and activate an original checkbox ID in its new owner window.
    ImGui::SetScrollY(documentProperties, 0); draw(); draw();
    draw(left->GetID("Restore Import Root Pose"), documentProperties); draw(); draw();
    Check(read()->normalizeRootPose != asset.normalizeRootPose,
        "Document inspector changed the original property command identity");
    undo();
    // Merely rendering another node selection must not repeatedly steal a manually selected document page.
    draw(); draw();
    Check(inspectorTabs->SelectedTabId == ImHashStr("###document-properties", 0, inspectorTabs->ID),
        "Document inspector was overridden without a new canvas selection");
    for (int frame = 0; frame < 30; ++frame) draw();
    const auto reselectHit = nodeHeaders().front().GetCenter();
    io.AddMousePosEvent(reselectHit.x, reselectHit.y); draw();
    io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
    Check(inspectorTabs->SelectedTabId == ImHashStr("###node-properties", 0, inspectorTabs->ID),
        "Clicking the same node after outline navigation did not restore its inspector");
    checkUnchanged("node_reselection_after_outline");
    selectTab(1);
    for (const float width : {2400.0f, 1200.0f})
    {
        requestedWidth = width; draw(); draw();
        auto* table = GImGui->Tables.GetByKey(left->GetID("##animator-parameter-table"));
        std::cout << "EDITOR_ANIMGRAPH_PARAMETER_LAYOUT width=" << width << " left=" << left->Size.x
            << " font=" << ImGui::GetFontSize() << " table=" << (table ? table->ColumnsCount : -1) << '\n';
        Check(table && table->ColumnsCount == (width > 2000 ? 4 : 2),
            "Animator parameter rows do not adapt to the available column width");
        auto* body = child(left, "##animator-parameters");
        Check(body && body->ContentSize.x <= body->Size.x + 1,
            "Animator parameter table overflowed its scroll region");
        const int row = 1;
        const ImGuiID checkbox = ImHashStr("##val", 0, ImHashData(&row, sizeof(row), left->ID));
        draw(checkbox, body); draw(); draw();
        Check(read()->parameters[1].boolVal, "Animator parameter table lost the original checkbox command identity");
        Check(read()->parameters.size() == 6 && read()->clipRefs.size() == 1,
            "Parameter edit changed unrelated Animator rows");
        undo();
    }
    requestedWidth = 2400; draw(); draw();
    selectTab(2);
    auto* clips = child(left, "##animator-clips");
    const int clipRow = 1000;
    draw(ImHashStr("X", 0, ImHashData(&clipRow, sizeof(clipRow), left->ID)), clips); draw(); draw();
    Check(read()->clipRefs.empty() && read()->parameters.size() == 6,
        "Animator clip table changed or lost the existing remove action");
    undo();
    selectTab(0);
    // 等待原生取景动画完成；Alt 使用节点库既有的无吸附拖动，避免把网格吸附误认为 DPI 错误。
    for (int frame = 0; frame < 30; ++frame) draw();
    io.AddKeyEvent(ImGuiMod_Alt, true); draw();
    // 消除画布 zoom 后拖动 150/60 像素；150% DPI 下应增加 100/40 逻辑单位，允许鼠标取整误差。
    const auto dragHeader = nodeHeaders().front();
    const auto dragOrigin = dragHeader.GetCenter();
    const float dragZoom = dragHeader.GetWidth() / (170 * 1.5f + ImGui::GetStyle().FramePadding.x * 2);
    io.AddMousePosEvent(dragOrigin.x, dragOrigin.y); draw();
    io.AddMouseButtonEvent(0, true); draw();
    io.AddMousePosEvent(dragOrigin.x + 150 * dragZoom, dragOrigin.y + 60 * dragZoom); draw(); draw();
    io.AddMouseButtonEvent(0, false); draw(); draw();
    io.AddKeyEvent(ImGuiMod_Alt, false); draw();
    VansEditorTheme::Apply(configuration, 1.25f); draw(); draw();
    const auto moved = read();
    const auto& movedLayout = moved->graphs[0].graph->GetNode(entryId)->m_EditorLayout;
    std::cout << "EDITOR_ANIMGRAPH_NODE_DRAG zoom=" << dragZoom << " position=" << movedLayout.x << ',' << movedLayout.y << '\n';
    Check(std::abs(movedLayout.x - 100.375f) <= 1 && std::abs(movedLayout.y - 40.625f) <= 1,
        "Node drag saved pixel coordinates or lost the original fractional authoring position");
    undo();
    VansEditorTheme::Apply(configuration, 1.5f); draw(); draw();
    checkUnchanged("dpi_drag_undo");
    // 真实按钮和 F 均在节点画布 Begin/End 之外触发，必须绑定本窗口的节点上下文。
    draw(shell->GetID("##fit-all-nodes"), shell);
    draw(shell->GetID("##fit-selected-nodes"), shell);
    io.AddKeyEvent(ImGuiKey_F, true); draw(0, canvas);
    io.AddKeyEvent(ImGuiKey_F, false); draw();
    checkUnchanged("fit");
    const auto popup = [&]() -> ImGuiWindow* {
        Check(!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().Window,
            "Expected existing Animator popup did not open");
        return GImGui->OpenPopupStack.back().Window;
    };
    const auto enterText = [&](ImGuiWindow* window, const char* label, const char* text, ImGuiID seed = 0) {
        const ImGuiID id = seed ? ImHashStr(label, 0, seed) : window->GetID(label);
        draw(id, window, true); draw();
        if (GImGui->ActiveId != id)
            std::cout << "EDITOR_ANIMGRAPH_FIELD_ID label=" << label << " expected=" << id << " active=" << GImGui->ActiveId << '\n';
        Check(GImGui->ActiveId == id, "Localized popup lost original text field identity");
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); draw();
        io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8(text); draw();
        io.AddKeyEvent(ImGuiKey_Enter, true); draw(); io.AddKeyEvent(ImGuiKey_Enter, false); draw();
    };
    const auto escapePopup = [&]() {
        io.AddKeyEvent(ImGuiKey_Escape, true); draw();
        io.AddKeyEvent(ImGuiKey_Escape, false); draw(); draw();
    };
    selectTab(1);
    auto* parameters = child(left, "##animator-parameters");
    draw(left->GetID("+ Add Parameter"), parameters); draw(); draw();
    auto* parameterPopup = popup();
    Check(std::abs(parameterPopup->Size.x - configuration.style.dialogMinimumSize[0] * 1.5f) <= 1 &&
        parameterPopup->ContentSize.x <= parameterPopup->InnerRect.GetWidth() + 1,
        "Parameter popup is not a bounded aligned form");
    draw(parameterPopup->GetID("Add"), parameterPopup); draw();
    Check(!GImGui->OpenPopupStack.empty(), "Empty parameter name bypassed existing validation");
    checkUnchanged("empty_parameter_rejected");
    enterText(parameterPopup, "Name", "PresentationAdded");
    draw(parameterPopup->GetID("Add"), parameterPopup); draw(); draw();
    Check(read()->parameters.size() == 7 && read()->parameters.back().name == "PresentationAdded" &&
        read()->parameters.back().type == AnimatorParamType::Float && GImGui->OpenPopupStack.empty(),
        "Translated parameter Add failed, changed defaults or left popup open");
    undo();
    selectTab(2);
    clips = child(left, "##animator-clips");
    draw(left->GetID("+ Add Clip"), clips); draw(); draw();
    auto* clipPopup = popup();
    enterText(clipPopup, "Name", "UnregisteredClip");
    enterText(clipPopup, "Path (.vclip)", "Assets/DoesNotExist.vclip");
    draw(clipPopup->GetID("Add"), clipPopup); draw(); draw();
    Check(!GImGui->OpenPopupStack.empty() && read()->clipRefs.size() == 1,
        "Clip popup bypassed the existing registered asset/type validation");
    escapePopup(); Check(GImGui->OpenPopupStack.empty(), "Clip popup lost Escape cancellation");
    checkUnchanged("invalid_clip_rejected");
    selectTab(0);
    // 右键打开实际 NodeEditor 菜单，再通过原生子菜单与原创建 ID 操作。
    const auto createFromMenu = [&](const char* category, const char* label) {
        for (int frame = 0; frame < 30; ++frame) draw();
        const ImVec2 position(canvas->InnerRect.Min.x + 80, canvas->InnerRect.Min.y + 100);
        io.AddMousePosEvent(position.x, position.y); draw();
        io.AddMouseButtonEvent(1, true); draw(); io.AddMouseButtonEvent(1, false); draw(); draw();
        auto* rootPopup = popup();
        Check(std::abs(rootPopup->Pos.x - position.x) < 50 && std::abs(rootPopup->Pos.y - position.y) < 50,
            "Node context popup used canvas coordinates as screen coordinates");
        const ImGuiID originalItem = rootPopup->GetID(label);
        draw(rootPopup->GetID("AddNode"), rootPopup); draw(); draw();
        auto* categories = popup(); Check(categories != rootPopup, "Add Node submenu failed to open");
        draw(categories->GetID(category), categories); draw(); draw();
        auto* items = popup(); Check(items != categories, "Node category submenu failed to open");
        draw(originalItem, items); draw(); draw();
        Check(GImGui->OpenPopupStack.empty(), "Creating a node failed to close nested native menus");
        // 新节点仍是原作者草稿；未配置必需字段时不能把它视作已提交的合法文档。
        const auto headers = nodeHeaders(3);
        const auto createdHeader = *std::min_element(headers.begin(), headers.end(),
            [](const ImRect& a, const ImRect& b) { return a.Min.y < b.Min.y; });
        Check(std::abs(createdHeader.Min.x - position.x) < 40 && std::abs(createdHeader.Min.y - position.y) < 40,
            "New node did not land at the requested screen position after canvas conversion");
        const ImVec2 hit = createdHeader.GetCenter();
        std::cout << "EDITOR_ANIMGRAPH_CREATE_HIT label=" << label << " requested=" << position.x << ',' << position.y
            << " actual_header=" << hit.x << ',' << hit.y << '\n';
        io.AddMousePosEvent(hit.x, hit.y); draw();
        io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw(); draw();
        Check(inspectorTabs->SelectedTabId == ImHashStr("###node-properties", 0, inspectorTabs->ID),
            "New node could not be selected for its existing required configuration");
    };
    // 从已绘制的方形端口取得实际命中位置，完成原生连线；孤立草稿不能冒充合法提交。
    const auto connectCreatedNode = [&](std::size_t inputCount) {
        auto headers = nodeHeaders(3);
        const auto created = std::min_element(headers.begin(), headers.end(),
            [](const ImRect& a, const ImRect& b) { return a.Min.y < b.Min.y; });
        const ImRect addedHeader = *created; headers.erase(created);
        const auto pins = [&](const ImRect& header) {
            std::vector<ImVec2> result;
            const ImU32 color = VansEditorTheme::ColorU32(VansEditorColor::Info);
            for (auto* candidate : GImGui->Windows) {
                if (!candidate->Active || (candidate->Flags & ImGuiWindowFlags_Popup)) continue;
                auto* ancestor = candidate;
                while (ancestor && ancestor != canvas) ancestor = ancestor->ParentWindow;
                if (!ancestor) continue;
                const auto& vertices = candidate->DrawList->VtxBuffer;
                for (int index = 0; index + 3 < vertices.Size; ++index) {
                    const auto& a = vertices[index]; const auto& b = vertices[index+1];
                    const auto& c = vertices[index+2]; const auto& d = vertices[index+3];
                    const float width = b.pos.x-a.pos.x, height = c.pos.y-a.pos.y;
                    if (a.col == color && b.col == color && c.col == color && d.col == color &&
                        width > 3 && width < ImGui::GetFontSize() && std::abs(width-height) < .1f &&
                        b.pos.y == a.pos.y && c.pos.x == b.pos.x && d.pos.x == a.pos.x && d.pos.y == c.pos.y &&
                        a.pos.x >= header.Min.x && c.pos.x <= header.Max.x && a.pos.y > header.Max.y &&
                        c.pos.y < header.Max.y + ImGui::GetFontSize()*6)
                        result.emplace_back((a.pos.x+c.pos.x)*.5f, (a.pos.y+c.pos.y)*.5f);
                }
            }
            std::sort(result.begin(), result.end(), [](const ImVec2& a, const ImVec2& b) {
                return std::abs(a.x-b.x) < 1 ? a.y < b.y : a.x < b.x;
            });
            return result;
        };
        const auto source = pins(headers[0]), target = pins(headers[1]), added = pins(addedHeader);
        std::cout << "EDITOR_ANIMGRAPH_PIN_COUNTS source=" << source.size() << " target=" << target.size()
            << " added=" << added.size() << '\n';
        Check(source.size() == 1 && target.size() == 1 && added.size() == inputCount+1,
            "Node port drawing lost the expected existing pose pins");
        // 原始直连占用 Output 输入；先通过原生选择/Delete 删除，再接入新节点。
        const ImVec2 link((source[0].x+target[0].x)*.5f, (source[0].y+target[0].y)*.5f);
        io.AddMousePosEvent(link.x, link.y); draw();
        io.AddMouseButtonEvent(0, true); draw(); io.AddMouseButtonEvent(0, false); draw();
        io.AddKeyEvent(ImGuiKey_Delete, true); draw(); io.AddKeyEvent(ImGuiKey_Delete, false); draw();
        const auto connect = [&](ImVec2 from, ImVec2 to) {
            io.AddMousePosEvent(from.x, from.y); draw(); io.AddMouseButtonEvent(0, true); draw();
            io.AddMousePosEvent(to.x, to.y); draw(); draw();
            io.AddMouseButtonEvent(0, false); draw(); draw();
        };
        for (std::size_t index = 0; index < inputCount; ++index) connect(source[0], added[index]);
        connect(added.back(), target[0]);
    };
    createFromMenu("Blend", "Blend List By Enum");
    checkUnchanged("enum_draft_requires_parameter");
    nodeProperties = child(properties, "##animator-node-properties");
    enterText(nodeProperties, "Enum Parameter", "Parameter2", left->ID);
    connectCreatedNode(2);
    auto withEnum = read();
    Check(withEnum->graphs[0].graph->GetNodes().size() == 3, "Grouped menu lost an existing standard-graph node");
    bool enumDefaults = false;
    for (const auto& pair : withEnum->graphs[0].graph->GetNodes())
        if (pair.second->GetType() == VansAnimGraphNodeType::BlendListByEnum)
            enumDefaults = pair.second->m_EnumValues == std::vector<int>{0} && pair.second->m_BlendTimes == std::vector<float>{.2f, .2f};
    Check(enumDefaults, "Node classification changed Blend List By Enum initialization");
    undo();
    outline = child(left, "##animator-structure");
    draw(left->GetID("[Target Post Process] Target Post Process"), outline); draw(); draw();
    createFromMenu("IK", "Limb IK");
    checkUnchanged("ik_draft_requires_chain");
    nodeProperties = child(properties, "##animator-node-properties");
    draw(left->GetID("Add ID"), nodeProperties); draw();
    const int chainRow = 24000;
    enterText(nodeProperties, "ID", "left_leg", ImHashData(&chainRow, sizeof(chainRow), left->ID));
    connectCreatedNode(1);
    auto withIK = read();
    Check(withIK->graphs[1].graph->GetNodes().size() == 3 && withIK->graphs[0].graph->GetNodes().size() == 2,
        "Post-process menu created a node in the wrong graph or lost its IK entry");
    undo();
    ne::SetCurrentEditor(nullptr);
    ImGui::SetWindowCollapsed(shell, true, ImGuiCond_Always); draw();
    Check(shell->Collapsed, "Animator close fixture did not collapse its real document window");
    editor.Close();
    Check(editor.IsOpen() == originalDirty, "Animator close lost the original unsaved-document gate");
    draw(); draw();
    auto* unsaved = popup();
    Check(unsaved->ParentWindow == shell && std::strcmp(ImGui::GetWindowDisplayName(unsaved), u8"未保存的修改") == 0 &&
        std::abs(unsaved->Pos.x + unsaved->Size.x * .5f - 1280) <= 1 &&
        std::abs(unsaved->Pos.y + unsaved->Size.y * .5f - 720) <= 1,
        "Unsaved changes prompt lost its localized centered presentation");
    draw(unsaved->GetID("Cancel"), unsaved); draw(); draw();
    Check(editor.IsOpen() && GImGui->OpenPopupStack.empty(), "Cancel closed the Animator or left its modal open");
    checkUnchanged("cancel_close");
    Check(!std::filesystem::exists(path), "Popup presentation unexpectedly saved its in-memory fixture");
    std::cout << "EDITOR_ANIMGRAPH_POPUPS_PASS parameter=empty_reject+add+undo clip=invalid_reject+escape nodes=standard+postprocess+original_ids+undo close=collapsed_owner_modal+cancel source_file=absent\n";
    std::cout << "EDITOR_ANIMGRAPH_PRESENTATION_PASS real_window=1 dpi=1.5+1.25 columns=3 selection=single_mouse tabs=3_mouse parameter_types=6 widths=2 bool_edit=2 clip_remove=1 node_drag=logical+fraction_preserved undo=8 fit=toolbar+keyboard context=restored authoring=restored\n";
}


static void TestAnimGraphNodeCatalogPresentation(const VansGraphics::VansEditorConfiguration& configuration)
{
    using namespace Vans;
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    namespace ne = ax::NodeEditor;
    EngineAPIImpl api;
    auto& registry = VansAssetDocumentRegistry::Get();
    struct ClearDocuments { ~ClearDocuments() { VansAssetDocumentRegistry::Get().Clear(); } } clearDocuments;
    nlohmann::json invalid = nlohmann::json::array(), overflow = nlohmann::json::array(), inventory = nlohmann::json::array();
    unsigned rendered = 0, inspected = 0, renamed = 0, cachePairs = 0, comparisons = 0;
    const auto child = [](ImGuiWindow* parent, const char* part) -> ImGuiWindow*
    {
        for (auto* window : GImGui->Windows)
            if (window->ParentWindow == parent && std::strstr(window->Name, part)) return window;
        return nullptr;
    };
    for (const float scale : {1.0f, 1.5f})
    {
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* context) { ImGui::DestroyContext(context); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DisplaySize = ImVec2(4000, 16000); io.DeltaTime = 1.0f/60;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorTheme::Apply(configuration, scale);
        for (const auto& [type, name] : VansAnimGraphNodeTypeNames)
        {
            const unsigned variants = type == VansAnimGraphNodeType::Goal || type == VansAnimGraphNodeType::AimConstraint ? 4 :
                type == VansAnimGraphNodeType::BlendSpace2D ? 3 :
                type == VansAnimGraphNodeType::Blend || type == VansAnimGraphNodeType::Clip ||
                type == VansAnimGraphNodeType::AdditiveBlend || type == VansAnimGraphNodeType::PoseHistoryBlend ||
                type == VansAnimGraphNodeType::LayeredBlendPerBone || type == VansAnimGraphNodeType::StateMachine ? 2 : 1;
            for (unsigned variant=0; variant<variants; ++variant)
            {
            const bool procedural = type == VansAnimGraphNodeType::TargetPoseInput || type == VansAnimGraphNodeType::Goal ||
                type == VansAnimGraphNodeType::AimConstraint || type == VansAnimGraphNodeType::Grounding ||
                type == VansAnimGraphNodeType::LimbIK || type == VansAnimGraphNodeType::ChainIK ||
                type == VansAnimGraphNodeType::PoseCheckpoint || type == VansAnimGraphNodeType::RotationDistribution ||
                type == VansAnimGraphNodeType::ComponentBoneTransform || type == VansAnimGraphNodeType::SplineIK;
            AnimatorDocumentDTO asset; asset.name = std::string("Node catalog ") + name;
            asset.animationRigGuid = VansAssetGuid::New().ToString();
            for (const auto& parameter : std::vector<std::pair<const char*, AnimatorParamType>>{
                {"Float", AnimatorParamType::Float}, {"Int", AnimatorParamType::Int}, {"Bool", AnimatorParamType::Bool},
                {"Position", AnimatorParamType::Vector3}, {"Rotation", AnimatorParamType::Quaternion}, {"Trigger", AnimatorParamType::Trigger}})
            {
                AnimatorParameterDTO value; value.name = parameter.first; value.type = parameter.second; asset.parameters.push_back(value);
            }
            asset.clipRefs.push_back({"Clip", VansAssetGuid::New().ToString(), "Assets/Clip.vclip"});
            const auto makeGraph = [](const char* id, bool post)
            {
                AnimatorGraphDTO graph; graph.id = id; graph.name = id;
                graph.role = post ? AnimatorGraphDTO::Role::TargetPostProcess : AnimatorGraphDTO::Role::Pose;
                graph.graph = std::make_unique<AnimationGraphDTO>();
                auto input = AnimationGraphDTO::CreateNodeByType(post ? VansAnimGraphNodeType::TargetPoseInput : VansAnimGraphNodeType::Entry);
                auto output = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::Output);
                output->m_EditorLayout.x = 800;
                const int from = graph.graph->AddNode(std::move(input)), to = graph.graph->AddNode(std::move(output));
                graph.graph->AddLink(from, 0, to, 0);
                return graph;
            };
            asset.graphs.push_back(makeGraph("main", false));
            if (procedural) asset.graphs.push_back(makeGraph("post", true));
            auto& target = *asset.graphs[procedural ? 1 : 0].graph;
            int selectedId = type == VansAnimGraphNodeType::Output ? 2 : 1;
            if (type != VansAnimGraphNodeType::Entry && type != VansAnimGraphNodeType::Output && type != VansAnimGraphNodeType::TargetPoseInput)
            {
                auto node = AnimationGraphDTO::CreateNodeByType(type);
                node->SetName(name); node->m_EditorLayout.x = 400;
                node->m_ClipName = "Clip"; node->m_ParamName = (type == VansAnimGraphNodeType::Switch || type == VansAnimGraphNodeType::BlendListByEnum) ? "Int" : "Float";
                node->m_Thresholds = {0, 1}; node->m_WeightParameters = {"Float", "Float"};
                node->m_XParamName = node->m_YParamName = "Float";
                node->m_BlendSpaceSamples = {{0,0}, {1,0}, {0,1}};
                node->m_EnumValues = {0,1}; node->m_BlendTimes = {.2f,.2f,.2f};
                node->m_CacheName = "Pose";
                node->m_SlotId = "slot";
                node->m_BoneScaleName = node->m_BoneTransformName = "Root";
                node->m_BonePositionParameter = "Position";
                node->m_HistoryRevisionParameter = "Int"; node->m_HistoryAlphaParameter = "Float";
                node->m_LayerMask.id = "layer-mask"; node->m_LayerMask.name = "Layer Mask";
                node->m_Goal.goalId = "goal"; node->m_Goal.source = AnimationGoalSource::Fixed;
                node->m_Target.source = AnimationGoalSource::Fixed;
                node->m_ChainId = "chain"; node->m_ChainIds = {"chain"};
                node->m_CheckpointId = "checkpoint"; node->m_CheckpointBones = {"Root"};
                node->m_RotationProfileId = "rotation";
                if (type == VansAnimGraphNodeType::SplineIK)
                {
                    node->m_SplineChainId = "spline"; node->m_ControlPoints.resize(1);
                    node->m_ControlPoints.front().source = AnimationGoalSource::Fixed;
                }
                node->m_GroundingSettings.contacts = {"foot"}; node->m_GroundingSettings.query.profile = "ground";
                node->m_GroundingSettings.plantSignal = "Plant";
                if (type == VansAnimGraphNodeType::StateMachine)
                {
                    AnimatorStateDTO state; state.name = "Idle"; state.clipName = "Clip"; node->m_States.push_back(state);
                    state.name = "Run";
                    if (variant) { state.conduit=true; state.clipName.clear(); state.entryConditionParameter="Bool"; }
                    node->m_States.push_back(state); node->m_DefaultStateName = "Idle";
                    AnimatorTransitionDTO transition; transition.fromState = "Idle"; transition.toState = "Run";
                    transition.hasExitTime=variant!=0;
                    for (const char* parameter : {"Float","Bool","Int","Trigger"})
                    {
                        TransitionConditionDTO condition; condition.paramName=parameter;
                        condition.op=CompareOp::Equal; transition.conditions.push_back(condition);
                    }
                    for (const auto source : {AnimatorConditionSource::MachineWeight,AnimatorConditionSource::StateElapsedTime})
                    {
                        TransitionConditionDTO condition; condition.source=source; condition.floatVal=.5f;
                        transition.conditions.push_back(condition);
                    }
                    node->m_Transitions.push_back(transition);
                    if (variant) { transition.fromState="Run"; transition.toState="Idle"; transition.hasExitTime=false; node->m_Transitions.push_back(transition); }
                }
                if (type == VansAnimGraphNodeType::Goal)
                {
                    node->m_Goal.source = static_cast<AnimationGoalSource>(variant);
                    node->m_Goal.binding = "GoalBinding"; node->m_Goal.boneName = "Root";
                    node->m_Goal.positionParameter = "Position"; node->m_Goal.rotationParameter = "Rotation";
                }
                if (type == VansAnimGraphNodeType::AimConstraint)
                {
                    node->m_AimSettings.mode = static_cast<AnimationAimConstraintMode>(variant);
                    node->m_DirectionParameter = "Position"; node->m_DirectionWeightParameter = "Float";
                    if (variant==2) node->m_PivotBone="Root";
                    if (variant==3) {node->m_GeometryBone="Weapon"; node->m_AimSettings.barrelLocal={0,1,0};}
                }
                if (variant && type == VansAnimGraphNodeType::Blend)
                    node->m_MapAlpha = node->m_InterpolateAlpha = true;
                if (variant && type == VansAnimGraphNodeType::BlendSpace2D)
                {
                    node->m_BlendSpaceSamples={{0,0},{1,0},{0,1},{1,1}};
                    node->m_BilinearGrid=variant==1;
                    if (variant==2) {node->m_SampleGrid.columns=2; node->m_SampleGrid.rows=2; node->m_SampleGrid.cells.resize(4,{{0,1}});}
                }
                if (variant && type == VansAnimGraphNodeType::Clip)
                {
                    node->m_SampleTime=.2f; node->m_SampleTimeOutputs=true; node->m_SampleEpochParameter="Int";
                    node->m_SampleFromZeroOnEpoch=true; node->m_LoopParameter="Bool";
                    node->m_AdditiveReferenceTime=.1f; node->m_AdditiveMode=VansGraphics::VansAdditivePoseMode::LocalLinear;
                }
                if (variant && type == VansAnimGraphNodeType::AdditiveBlend)
                {
                    node->m_AdditiveMode=VansGraphics::VansAdditivePoseMode::LocalSphericalLeft;
                    node->m_UseAdditiveBoneMask=true; node->m_AdditiveBoneMask.id="additive-mask";
                    node->m_AdditiveBoneMask.name="Additive Mask"; node->m_AdditiveBoneMask.defaultWeight=1;
                }
                if (variant && type == VansAnimGraphNodeType::PoseHistoryBlend)
                {
                    node->m_HistoryModeParameter=node->m_HistoryMaskIndexParameter="Int";
                    node->m_HistoryActiveParameter="Bool"; node->m_HistoryOutputWeightParameter="Float";
                    VansBoneMaskDocumentDTO mask; mask.id="history-mask"; mask.name="History Mask"; mask.defaultWeight=1;
                    node->m_HistoryMasks.push_back(mask); mask.id="damping-mask"; node->m_HistoryDampingMask=mask;
                    node->m_HistoryDampingSeconds=.1f;
                }
                if (variant && type == VansAnimGraphNodeType::LayeredBlendPerBone)
                    node->m_MeshSpaceRotationOnly=true;
                selectedId = target.AddNode(std::move(node));
                if (type == VansAnimGraphNodeType::UseCachedPose || type == VansAnimGraphNodeType::SaveCachedPose)
                {
                    auto other = AnimationGraphDTO::CreateNodeByType(type == VansAnimGraphNodeType::UseCachedPose ?
                        VansAnimGraphNodeType::SaveCachedPose : VansAnimGraphNodeType::UseCachedPose);
                    other->m_CacheName = "Pose"; other->m_EditorLayout.x = 1200;
                    target.AddNode(std::move(other));
                }
                const auto directLinks = target.GetLinks();
                for (const auto& link : directLinks) target.RemoveLink(link.linkId);
                auto* selected = target.GetNode(selectedId);
                for (const auto& pin : selected->GetPins())
                    if (pin.kind == AnimGraphPinKind::Input) target.AddLink(1, 0, selectedId, pin.pinIndex);
                if (type == VansAnimGraphNodeType::UseCachedPose || type == VansAnimGraphNodeType::SaveCachedPose)
                {
                    const int writer = type == VansAnimGraphNodeType::SaveCachedPose ? selectedId : selectedId+1;
                    const int reader = type == VansAnimGraphNodeType::UseCachedPose ? selectedId : selectedId+1;
                    if (writer != selectedId) target.AddLink(1, 0, writer, 0);
                    target.AddLink(reader, 0, 2, 0);
                }
                else target.AddLink(selectedId, 0, 2, 0);
            }
            AnimationLayerDTO layer; layer.id = "base"; layer.name = "Base"; layer.kind = VansAnimationLayerKind::Base;
            asset.layers.push_back(layer);
            if (type == VansAnimGraphNodeType::Slot)
            {
                AnimationSlotDTO slot; slot.id="slot"; slot.name="Slot"; slot.layerId="base"; slot.group="body";
                asset.slots.push_back(slot);
            }
            AnimationGraphSetDTO set; set.id = "default"; set.name = "Default"; set.bindings.push_back({"base","main",true});
            asset.graphSets.push_back(set); asset.defaultGraphSetId = "default";
            const auto encoded = api.EncodeAnimatorDocument(asset);
            if (!encoded.success) { if (scale == 1) invalid.push_back({{"type",name},{"variant",variant},{"error",encoded.message}}); continue; }
            const auto path = std::filesystem::temp_directory_path() / ("ForestNodeCatalog_" + std::string(name) + ".vanimator");
            Check(!std::filesystem::exists(path), "Node catalog must not overwrite an existing source file");
            registry.Clear(); std::string error;
            auto document = registry.CreateInMemory(path, DecodeSerializedValueJson(nlohmann::json::parse(encoded.canonicalJson)),
                VansSerializedValue::Object({}), false, error);
            Check(document != nullptr, error.c_str());
            const auto stableState = document->sourceDocument.CurrentStateId();
            const auto stableRoot = document->sourceDocument.SerializedRootSnapshot();
            VansAnimGraphEditorWindow editor; editor.Open(path.string());
            float width = 2400*scale, height = 1200*scale;
            const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* focus = nullptr, bool input = false)
            {
                ImGui::NewFrame();
                if (focus) ImGui::FocusWindow(focus);
                if (activate)
                {
                    GImGui->NavWindow = focus; GImGui->NavId = activate;
                    GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                    GImGui->NavInputSource = ImGuiInputSource_Keyboard;
                    if (input) GImGui->NavActivateFlags = ImGuiActivateFlags_PreferInput;
                }
                ImGui::SetNextWindowPos(ImVec2(0,0), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width,height), ImGuiCond_Always);
                editor.ShowWindow(api); ImGui::Render(); ++rendered;
            };
            draw(); draw(); draw();
            auto* shell = ImGui::FindWindowByName("###AnimGraphEditor");
            Check(shell && editor.IsOpen(), (std::string(name)+" did not decode into the real graph editor").c_str());
            auto* left = child(shell,"LeftPanel");
            if (procedural)
            {
                auto* outline = child(left,"##animator-structure");
                draw(left->GetID("[Target Post Process] post"),outline); draw(); draw();
            }
            auto* canvas = child(child(shell,"AnimationWorkspace"),"GraphCanvas");
            Check(canvas != nullptr, "Node catalog canvas missing");
            for (unsigned frame=0; frame<30; ++frame) draw();
            // 只从真实节点头绘制几何取鼠标坐标；不访问窗口私有选中状态。
            const auto nodeHeaders = [&]()
            {
            std::vector<ImRect> headers;
            const ImU32 color = VansEditorTheme::ColorU32(VansEditorColor::Surface2);
            for (auto* window : GImGui->Windows)
            {
                if (!window->Active) continue;
                auto* ancestor = window; while (ancestor && ancestor != canvas) ancestor = ancestor->ParentWindow;
                if (!ancestor) continue;
                const auto& vertices = window->DrawList->VtxBuffer;
                for (int index=0;index+3<vertices.Size;++index)
                {
                    const auto& a=vertices[index]; const auto& b=vertices[index+1]; const auto& c=vertices[index+2]; const auto& d=vertices[index+3];
                    if (a.col==color && b.col==color && c.col==color && d.col==color && b.pos.x-a.pos.x>80 &&
                        b.pos.y==a.pos.y && c.pos.x==b.pos.x && c.pos.y-a.pos.y>ImGui::GetFontSize()*1.2f &&
                        c.pos.y-a.pos.y<ImGui::GetFontSize()*4 && d.pos.x==a.pos.x && d.pos.y==c.pos.y)
                        headers.emplace_back(a.pos,c.pos);
                }
            }
            std::sort(headers.begin(),headers.end(),[](const ImRect& a,const ImRect& b){return a.Min.x<b.Min.x;});
            Check(headers.size()==target.GetNodes().size(), (std::string(name)+" node headers missing").c_str());
            return headers;
            };
            const auto headers=nodeHeaders();
            const size_t selectedIndex = selectedId == 1 ? 0 : selectedId == 2 ? headers.size()-1 : 1;
            const auto hit = headers[selectedIndex].GetCenter();
            io.AddMousePosEvent(canvas->ClipRect.Min.x+10,canvas->ClipRect.Min.y+10); draw();
            io.AddMousePosEvent(hit.x,hit.y); draw(); io.AddMouseButtonEvent(0,true); draw();
            io.AddMouseButtonEvent(0,false); draw(); draw(); draw(); draw();
            auto* body = child(child(shell,"NodeProperties"),"##animator-node-properties");
            if (!body || body->ContentSize.y<=ImGui::GetFontSize()*4)
            {
                auto* tabs = GImGui->TabBars.GetByKey(left->GetID("##animator-inspector"));
                invalid.push_back({{"type",name},{"scale",scale},{"stage","selection"},{"height",body?body->ContentSize.y:0},
                    {"selected_tab",tabs?tabs->SelectedTabId:0},{"node_tab",tabs?ImHashStr("###node-properties",0,tabs->ID):0},
                    {"hit",{hit.x,hit.y}},{"canvas",{canvas->ClipRect.Min.x,canvas->ClipRect.Min.y,canvas->ClipRect.Max.x,canvas->ClipRect.Max.y}}});
                continue;
            }
            if (type==VansAnimGraphNodeType::BlendSpace2D && variant==2)
                for (int index=0;index<4;++index)
                    left->StateStorage.SetInt(ImHashStr("Grid Point",0,ImHashData(&index,sizeof(index),left->ID)),1);
            if (type==VansAnimGraphNodeType::StateMachine)
            {
                height=12000*scale; draw(); draw(); draw();
                const int stateScope=8100+1;
                const auto stateId=ImHashStr("Run",0,ImHashData(&stateScope,sizeof(stateScope),left->ID));
                draw(stateId,child(body,"##states-list")); draw(); draw(); draw();
                const int transitionScope=9100;
                const auto transitionId=ImHashStr("Idle -> Run",0,ImHashData(&transitionScope,sizeof(transitionScope),left->ID));
                draw(transitionId,child(body,"##transitions-list")); draw(); draw(); draw();
            }
            for (unsigned page=0;page<(type==VansAnimGraphNodeType::StateMachine?6u:1u);++page)
            {
            if (type==VansAnimGraphNodeType::StateMachine)
            {
                height=12000*scale; draw(); draw(); draw();
                const int conditionScope=10100+static_cast<int>(page);
                const auto seed=ImHashStr("TransitionInspector",0,left->ID);
                const char* label=page==0?"Float":page==1?"Bool":page==2?"Int":page==3?"Trigger":"(unbound)";
                const auto conditionId=ImHashStr(label,0,ImHashData(&conditionScope,sizeof(conditionScope),seed));
                auto* list=child(body,"##conditions-list"); Check(list && list->Active,"State transition details were not selected");
                draw(conditionId,list); draw(); draw(); draw();
            }
            for (const float logicalWidth : {1000.0f,1600.0f,2400.0f})
                for (const float logicalHeight : {640.0f,12000.0f})
                {
                    width=logicalWidth*scale; height=logicalHeight*scale; draw(); draw(); draw();
                    for (auto* window : GImGui->Windows)
                    {
                        if (!window->Active || !std::strstr(window->Name,"##animator-node-properties")) continue;
                        if (window->ContentSize.x>window->InnerRect.GetWidth()+1)
                            overflow.push_back({{"type",name},{"scale",scale},{"width",logicalWidth},{"height",logicalHeight},{"variant",variant},
                                {"content",window->ContentSize.x},{"available",window->InnerRect.GetWidth()}});
                    }
                    Check(document->sourceDocument.CurrentStateId()==stableState &&
                        SerializedValuesEqual(document->sourceDocument.SerializedRootSnapshot(),stableRoot),
                        (std::string(name)+" inspection changed authored data").c_str());
                }
            }
            width=2400*scale; height=1200*scale;
            ImGui::SetScrollY(body,0); draw(); draw(); draw();
            const auto selectHeader = [&](std::size_t index)
            {
                const auto rectangles=nodeHeaders(); const auto point=rectangles.at(index).GetCenter();
                io.AddMousePosEvent(point.x,point.y); draw(); io.AddMouseButtonEvent(0,true); draw();
                io.AddMouseButtonEvent(0,false); draw(); draw(); draw(); draw();
                body=child(child(shell,"NodeProperties"),"##animator-node-properties");
            };
            const auto enterText = [&](const char* label, const std::string& text)
            {
                const auto id=left->GetID(label);
                draw(id,body,true); draw();
                Check(GImGui->ActiveId==id,(std::string(name)+" lost the field ID "+label).c_str());
                io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(ImGuiKey_A,true); draw();
                io.AddKeyEvent(ImGuiKey_A,false); io.AddKeyEvent(ImGuiMod_Ctrl,false);
                io.AddInputCharactersUTF8(text.c_str()); draw();
                io.AddKeyEvent(ImGuiKey_Enter,true); draw(); io.AddKeyEvent(ImGuiKey_Enter,false); draw(); draw();
            };
            const auto history = [&](bool redo)
            {
                io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(redo?ImGuiKey_Y:ImGuiKey_Z,true); draw(0,canvas);
                io.AddKeyEvent(redo?ImGuiKey_Y:ImGuiKey_Z,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); draw(); draw(); draw();
            };
            const auto sameRoot = [&](const VansSerializedValue& expected,const char* stage)
            {
                const auto actual=document->sourceDocument.SerializedRootSnapshot();
                if (!SerializedValuesEqual(actual,expected))
                    std::cout<<"EDITOR_ANIMGRAPH_CATALOG_DIFF type="<<name<<" variant="<<variant<<" stage="<<stage<<" diff="<<
                        nlohmann::json::diff(EncodeSerializedValueJson<nlohmann::json>(expected),EncodeSerializedValueJson<nlohmann::json>(actual)).dump()<<'\n';
                Check(SerializedValuesEqual(actual,expected),(std::string(name)+" changed unrelated fields at "+stage).c_str());
            };
            const std::string originalName=target.GetNode(selectedId)->GetName();
            const std::string editedName=std::string(u8"节点_")+name;
            enterText("Name##Node",editedName);
            target.GetNode(selectedId)->SetName(editedName);
            const auto encodedName=api.EncodeAnimatorDocument(asset); Check(encodedName.success,encodedName.message.c_str());
            const auto namedRoot=DecodeSerializedValueJson(nlohmann::json::parse(encodedName.canonicalJson));
            sameRoot(namedRoot,"name"); history(false); sameRoot(stableRoot,"undo");
            history(true); sameRoot(namedRoot,"redo"); history(false); sameRoot(stableRoot,"restore");
            target.GetNode(selectedId)->SetName(originalName); ++renamed;
            if (type==VansAnimGraphNodeType::SaveCachedPose)
            {
                selectHeader(1); enterText("Cache Name","RenamedPose");
                sameRoot(stableRoot,"unmatched_cache_draft");
                selectHeader(3); enterText("Cache Name","RenamedPose");
                target.GetNode(3)->m_CacheName=target.GetNode(4)->m_CacheName="RenamedPose";
                const auto encodedCache=api.EncodeAnimatorDocument(asset); Check(encodedCache.success,encodedCache.message.c_str());
                const auto cachedRoot=DecodeSerializedValueJson(nlohmann::json::parse(encodedCache.canonicalJson));
                sameRoot(cachedRoot,"cache_pair"); history(false); sameRoot(stableRoot,"cache_undo");
                history(true); sameRoot(cachedRoot,"cache_redo"); history(false); sameRoot(stableRoot,"cache_restore");
                target.GetNode(3)->m_CacheName=target.GetNode(4)->m_CacheName="Pose"; ++cachePairs;
            }
            if (type==VansAnimGraphNodeType::IfCondition)
                for (const int index : {6,7})
                {
                    selectHeader(selectedIndex); draw(left->GetID("Operation"),body); draw(); draw();
                    Check(!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().Window,"Comparison popup did not open");
                    auto* popup=GImGui->OpenPopupStack.back().Window;
                    const char* label=index==6?"abs >=":"abs <";
                    const ImGuiID id=ImHashStr(label,0,ImHashData(&index,sizeof(index),popup->ID));
                    draw(id,popup); draw(); draw();
                    target.GetNode(selectedId)->m_CompareOp=static_cast<CompareOp>(index);
                    const auto encodedOperation=api.EncodeAnimatorDocument(asset); Check(encodedOperation.success,encodedOperation.message.c_str());
                    const auto operationRoot=DecodeSerializedValueJson(nlohmann::json::parse(encodedOperation.canonicalJson));
                    sameRoot(operationRoot,"comparison"); history(false); sameRoot(stableRoot,"comparison_undo");
                    history(true); sameRoot(operationRoot,"comparison_redo"); history(false); sameRoot(stableRoot,"comparison_restore");
                    target.GetNode(selectedId)->m_CompareOp=CompareOp::Greater; ++comparisons;
                }
            if (scale==1) inventory.push_back({{"type",name},{"variant",variant},{"graph",procedural?"post":"main"},{"nodes",target.GetNodes().size()}});
            ++inspected;
            }
        }
    }
    std::cout << "EDITOR_ANIMGRAPH_CATALOG_INVALID " << invalid.dump() << '\n';
    std::cout << "EDITOR_ANIMGRAPH_CATALOG_OVERFLOW " << overflow.dump() << '\n';
    std::cout << "EDITOR_ANIMGRAPH_CATALOG_INVENTORY " << inventory.dump() << '\n';
    Check(invalid.empty(), "Animator node catalog input is invalid");
    Check(overflow.empty(), "Animator node catalog properties exceed their available width");
    Check(inspected==94 && renamed==94 && cachePairs==2 && comparisons==4, "Animator catalog variants or authoring operations are incomplete");
    std::cout << "EDITOR_ANIMGRAPH_CATALOG_PASS types=33 variants=47 scales=2 widths=3 heights=2 frames=" << rendered << " authored_unchanged=1 chinese_rename=94 cache_pairs=2 comparisons=4 state_condition_pages=24\n";
}

static void TestTimelinePresentationContract(const VansGraphics::VansEditorConfiguration& configuration)
{
    using namespace Vans;
    using namespace VansGraphics;
    VansTimelineAsset asset;
    asset.durationTicks=1000;asset.playbackRange={0,1000};asset.workRange=asset.playbackRange;
    VansTimelineBinding binding;binding.id="presentation-binding";
    binding.stableId=VansMakeStableId<VansTimelineBindingTag>(binding.id);binding.targetGuid="presentation-entity";
    asset.bindings.push_back(binding);
    VansTimelineTrack track;track.id="presentation-track";track.name="Transform track";
    track.type=VansTimelineTrackTypeRef::FromName(std::string(TimelineNames::Transform));track.bindingId=binding.id;
    track.extensionData=VansSerializedValue::Object({});
    VansTimelineSection section;section.id="presentation-section";section.name="Existing section";
    section.durationTicks=section.sourceOutTick=1000;
    VansTimelineChannel channel;channel.id="presentation-channel";channel.name="position";
    channel.type=VansTimelineValueType::Vec3;
    channel.keys.push_back({"presentation-key",0,VansTimelineVec3{{1,2,3}},VansTimelineInterpolation::Constant});
    section.channels.push_back(channel);track.sections.push_back(section);asset.tracks.push_back(track);
    VansTimelineMarker marker;marker.id="presentation-marker";marker.label="Existing marker";asset.markers.push_back(marker);
    auto& registry=VansAssetDocumentRegistry::Get();
    struct ClearDocuments {~ClearDocuments(){VansAssetDocumentRegistry::Get().Clear();}} clearDocuments;
    const auto path=std::filesystem::temp_directory_path()/std::filesystem::u8path(u8"ForestTimelinePresentation_中文路径.vtimeline");
    const auto capturePath=std::filesystem::temp_directory_path()/("ForestTimelineUI-"+VansAssetGuid::New().ToString()+".log");
    Check(!std::filesystem::exists(capturePath), "Timeline text capture must be uniquely owned");
    struct RemoveTextCapture {
        std::filesystem::path path;
        ~RemoveTextCapture() { std::error_code error; std::filesystem::remove(path,error); }
    } removeCapture{capturePath};
    std::string error;
    auto document=registry.CreateInMemory(path,VansTimelineSerialization::EncodeSerialized(asset),VansSerializedValue::Object({}),false,error);
    Check(document!=nullptr,error.c_str());
    const auto previous=ImGui::GetCurrentContext();
    const auto release=[previous](ImGuiContext* context){ImGui::DestroyContext(context);ImGui::SetCurrentContext(previous);};
    std::unique_ptr<ImGuiContext,decltype(release)> context(ImGui::CreateContext(),release);
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DeltaTime=1.0f/60.0f;
    io.DisplaySize=ImVec2(1600,1000);io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
    VansEditorTheme::Apply(configuration,1.5f);
    EditorAPI::EngineAPIImpl api;
    VansTimelineEditorWindow timeline;timeline.Open(path.string());
    bool sharedDock=false;
    const ImGuiID timelineDock=ImHashStr("TimelineSharedDockContract");
    std::string capturedText;
    struct TimelineCapture {
        bool enabled=false;
        std::string path;
        const char* (*previousCaption)(const char*)=nullptr;
    } capture{false,capturePath.u8string(),GImGui->WindowDisplayNameFn};
    io.UserData=&capture;
    GImGui->WindowDisplayNameFn=[](const char* name)->const char* {
        auto& target=*static_cast<TimelineCapture*>(ImGui::GetIO().UserData);
        // ImGui 在每个顶层 End 停止记录；属性移到同一文档的辅助窗口后独立续录。
        if(target.enabled && std::strcmp(name,"Timeline Properties")==0 && !GImGui->LogEnabled)
            ImGui::LogToFile(-1,target.path.c_str());
        return target.previousCaption?target.previousCaption(name):name;
    };
    const auto draw=[&](ImGuiID activate=0,ImGuiWindow* focus=nullptr,bool captureText=false,bool preferInput=false)
    {
        ImGui::NewFrame();
        if(sharedDock) {
            if(!ImGui::DockBuilderGetNode(timelineDock)) {
                ImGui::DockBuilderAddNode(timelineDock,ImGuiDockNodeFlags_DockSpace);
                ImGui::DockBuilderSetNodeSize(timelineDock,ImVec2(1550,850));
                ImGui::DockBuilderDockWindow("Timeline Editor",timelineDock);
                ImGui::DockBuilderDockWindow("Timeline Properties",timelineDock);
                ImGui::DockBuilderFinish(timelineDock);
            }
            ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(ImVec2(1600,950));
            ImGui::Begin("TimelineSharedDockHost");ImGui::DockSpace(timelineDock,ImVec2(1550,850));ImGui::End();
        }
        if(activate)
        {
            ImGui::FocusWindow(focus);GImGui->NavWindow=focus;GImGui->NavId=activate;
            GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=activate;
            GImGui->NavInputSource=ImGuiInputSource_Keyboard;
            if(preferInput) GImGui->NavActivateFlags=ImGuiActivateFlags_PreferInput;
        }
        if(!sharedDock) {
        ImGui::SetWindowPos("Timeline Properties",ImVec2(1070,0),ImGuiCond_Always);
        ImGui::SetWindowSize("Timeline Properties",ImVec2(530,900),ImGuiCond_Always);
        ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(1050,900),ImGuiCond_Always);
        }
        if (captureText) ImGui::LogToFile(-1,capturePath.u8string().c_str());
        capture.enabled=captureText;
        static_cast<VansBaseWindowComponent&>(timeline).ShowWindow(api);
        capture.enabled=false;
        if (captureText) {
            ImGui::LogFinish(); std::ifstream input(capturePath,std::ios::binary);
            capturedText=std::string(std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()); }
        ImGui::Render();
    };
    draw();draw();draw();
    draw(0,nullptr,true);
    Check(capturedText.find(u8"ForestTimelinePresentation_中文路径.vtimeline")!=std::string::npos,
        "Timeline footer did not convert its native source path to UTF-8 text");
    auto* shell=ImGui::FindWindowByName("Timeline Editor");
    Check(shell!=nullptr,"Real Timeline window failed to open its in-memory authoring document");
    const auto child=[](ImGuiWindow* parent,const char* name)->ImGuiWindow*
    {
        if(!parent)return nullptr;
        for(auto* window:GImGui->Windows)
            if(window->ParentWindow==parent && window->ChildId==parent->GetID(name))return window;
        return nullptr;
    };
    auto* outliner=child(shell,"Timeline.Outliner");auto* canvas=child(shell,"Timeline.Canvas");
    auto* rows=child(outliner,"Timeline.Outliner.Rows");auto* lanes=child(canvas,"Timeline.Canvas.Rows");
    auto* markers=child(outliner,"Timeline.Markers");
    Check(rows && lanes && markers,"Timeline lost a track, canvas or marker region");
    Check(std::abs(rows->DC.CursorStartPos.y-lanes->DC.CursorStartPos.y)<=1.0f,
        "Timeline ruler and outliner rows do not share a vertical origin");
    Check(std::abs(rows->Size.y-lanes->Size.y)<=1.0f,"Timeline scrolling regions have different heights");
    Check(child(shell,"Timeline.Inspector")==nullptr,
        "Timeline kept a duplicate properties column inside its bottom workspace region");
    auto* curves=child(shell,"Timeline.Curves");
    Check(curves && curves->Pos.y>=canvas->Pos.y+canvas->Size.y &&
        std::abs(outliner->Size.x/(shell->WorkRect.GetWidth())-configuration.style.animationLayout.trackTreeRatio)<.01f,
        "Timeline track tree or lower curve region does not use the animation layout");
    const float rowHeight=VansEditorTheme::Metrics().rowHeight;
    Check(std::abs(rows->ContentSize.y-rowHeight*3)<=1.0f,"Timeline native row spacing drifted from the canvas row height");
    Check(markers->Pos.y+markers->Size.y<=outliner->Pos.y+outliner->Size.y+1,
        "Existing marker list was pushed outside the visible outliner");
    const auto read=[&](){VansTimelineAsset result;Check(VansTimelineSerialization::DecodeSerialized(
        document->sourceDocument.SerializedRootSnapshot(),result,error),error.c_str());return result;};
    const auto click=[&](float x,float y)
    {io.AddMousePosEvent(x,y);draw();io.AddMouseButtonEvent(0,true);draw();io.AddMouseButtonEvent(0,false);draw();};
    const float rowY=rows->DC.CursorStartPos.y+rowHeight*.5f;
    click(rows->WorkRect.Max.x-rowHeight*.5f,rowY);
    Check(read().tracks[0].sections.size()==2 && !read().tracks[0].locked,
        "Timeline painted plus hit the lock region or failed to add its existing section operation");
    draw(shell->GetID("Undo"),shell);draw();
    Check(read().tracks[0].sections.size()==1,"Timeline toolbar Undo failed to restore section count");
    click(rows->WorkRect.Max.x-rowHeight*1.5f,rowY);
    Check(read().tracks[0].locked && read().tracks[0].sections.size()==1,
        "Timeline lock pictogram activated the wrong row operation");
    const auto lockedRevision=document->sourceDocument.CurrentStateId();
    click(rows->WorkRect.Max.x-rowHeight*.5f,rowY);
    Check(document->sourceDocument.CurrentStateId()==lockedRevision,
        "Timeline plus on a locked track changed the working copy");
    draw(shell->GetID("Undo"),shell);draw();
    Check(!read().tracks[0].locked,"Timeline lock change did not preserve Undo");

    auto& selection=VansEditorSelectionService::Get();
    const auto previousSelection=selection.Snapshot();
    selection.SelectEntity("selected-scene-entity","TimelinePresentation");
    draw(outliner->GetID("Timeline"),outliner);draw();
    auto* properties=child(ImGui::FindWindowByName("Timeline Properties"),"Timeline.Inspector");
    Check(properties!=nullptr,"Timeline properties pane is missing");
    draw(properties->GetID("Add selected entity binding"),properties);draw();
    const auto withBinding=read();
    Check(withBinding.bindings.size()==2 && withBinding.bindings.back().targetGuid=="selected-scene-entity" &&
        withBinding.tracks.front().bindingId==binding.id,
        "Timeline did not add a stable binding for the scene selection");
    selection.SelectEntity("replacement-scene-entity","TimelinePresentation");
    draw(properties->GetID("Rebind selected entity"),properties);draw();
    const auto rebound=read();
    Check(rebound.bindings.size()==2 && rebound.bindings.back().id==withBinding.bindings.back().id &&
        rebound.bindings.back().targetGuid=="replacement-scene-entity",
        "Timeline rebind replaced a binding identity or picked the wrong target");
    draw(shell->GetID("Undo"),shell);draw();
    Check(read().bindings.back().targetGuid=="selected-scene-entity","Timeline rebind did not preserve Undo");
    draw(shell->GetID("Undo"),shell);draw();
    Check(read().bindings.size()==1,"Timeline binding insertion did not preserve Undo");
    draw(outliner->GetID("Timeline"),outliner);draw();
    draw(properties->GetID("Add owner binding"),properties);draw();
    Check(read().bindings.size()==2 && read().bindings.back().targetGuid=="owner" &&
        read().bindings.back().kind==VansTimelineBindingKind::SceneEntity,
        "Timeline did not author the runtime owner anchor");
    const auto ownerRevision=document->sourceDocument.CurrentStateId();
    draw(outliner->GetID("Timeline"),outliner);draw();
    draw(properties->GetID("Add owner binding"),properties);draw();
    Check(document->sourceDocument.CurrentStateId()==ownerRevision,
        "Selecting the owner anchor twice created a duplicate binding");
    draw(shell->GetID("Undo"),shell);draw();
    Check(read().bindings.size()==1,"Timeline owner binding did not preserve Undo");
    struct PhaseProjectionCase {double offset; VansTimelineTick sourceKey,projected,edited; bool reverse;};
    bool snapDisabled=false;
    for(const auto fixture : {PhaseProjectionCase{.25,50,166,80,false},
        PhaseProjectionCase{23*.3,18,37,48,false},PhaseProjectionCase{23*.3,60,151,30,true}})
    {
    timeline.Close();
    auto phaseAsset = asset;
    auto& phaseSection = phaseAsset.tracks.front().sections.front();
    phaseSection.sourceOutTick = 113; phaseSection.sourceOffsetTicks = fixture.offset; phaseSection.playRate = .3; phaseSection.reverse=fixture.reverse;
    phaseSection.loopMode = VansTimelineLoopMode::PingPong; phaseSection.loopCount = 3;
    auto& phaseKeys = phaseSection.channels.front().keys;
    phaseKeys.push_back({"phase-middle",fixture.sourceKey,VansTimelineVec3{{4,5,6}},VansTimelineInterpolation::Linear});
    phaseKeys.push_back({"phase-last",112,VansTimelineVec3{{7,8,9}},VansTimelineInterpolation::Linear});
    Check(static_cast<bool>(VansAssetDocumentEditService::ReplaceRoot(document->sourceDocument,
        VansTimelineSerialization::EncodeSerialized(phaseAsset),document->sourceDocument.CurrentStateId())),
        "Timeline phase projection fixture could not replace its owned document");
    timeline.Open(path.string());
    ImGui::GetStyle().AntiAliasedFill = false;
    draw(); draw(); draw();
    lanes = child(canvas,"Timeline.Canvas.Rows");
    const auto textColor = VansEditorTheme::ColorU32(VansEditorColor::Text);
    std::vector<ImVec2> diamonds;
    for (int i=0;i+3<lanes->DrawList->VtxBuffer.Size;++i)
    {
        const auto& a=lanes->DrawList->VtxBuffer[i]; const auto& b=lanes->DrawList->VtxBuffer[i+1];
        const auto& c=lanes->DrawList->VtxBuffer[i+2]; const auto& d=lanes->DrawList->VtxBuffer[i+3];
        if (a.col==textColor && b.col==textColor && c.col==textColor && d.col==textColor &&
            std::abs(a.pos.x-c.pos.x)<.01f && std::abs(b.pos.y-d.pos.y)<.01f &&
            std::abs(c.pos.y-a.pos.y-12)<.01f && std::abs(b.pos.x-d.pos.x-12)<.01f)
            diamonds.push_back(ImVec2(a.pos.x,b.pos.y));
    }
    std::sort(diamonds.begin(),diamonds.end(),[](ImVec2 a,ImVec2 b){return a.x<b.x;});
    const ImVec2 expectedPhaseHit(lanes->DC.CursorStartPos.x+fixture.projected*.64f,lanes->DC.CursorStartPos.y+rowHeight*2.5f);
    const auto hit=std::find_if(diamonds.begin(),diamonds.end(),[&](ImVec2 point){
        return std::abs(point.x-expectedPhaseHit.x)<.2f && std::abs(point.y-expectedPhaseHit.y)<.2f;});
    if(hit==diamonds.end()) {
        std::cout<<"EDITOR_TIMELINE_PHASE_GEOMETRY expected="<<expectedPhaseHit.x<<","<<expectedPhaseHit.y;
        for(const auto point:diamonds) std::cout<<" actual="<<point.x<<","<<point.y;
        std::cout<<"\n";
    }
    Check(hit!=diamonds.end(),"Timeline projected its actual key diamond without the source-clock phase");
    const auto phaseHit=*hit;
    if(!snapDisabled) {draw(shell->GetID("Snap"),shell); draw(); snapDisabled=true;}
    io.AddMousePosEvent(phaseHit.x,phaseHit.y); draw();
    io.AddMouseButtonEvent(0,true); draw();
    io.AddMousePosEvent(phaseHit.x+64,phaseHit.y); draw(); draw();
    io.AddMouseButtonEvent(0,false); draw(); draw();
    const auto phaseKeyTick=[&] {
        const auto value=read(); for(const auto& key:value.tracks.front().sections.front().channels.front().keys)
            if(key.id=="phase-middle") return key.tick;
        return VansTimelineTick{-1};
    };
    Check(phaseKeyTick()==fixture.edited,"Timeline mouse drag did not map the shifted key back into its source clock");
    const auto curveRevision=document->sourceDocument.CurrentStateId();
    draw();draw();
    curves=child(shell,"Timeline.Curves");
    for (const auto color : {IM_COL32(218,124,101,255),IM_COL32(144,185,119,255),IM_COL32(117,167,211,255)})
        Check(std::any_of(curves->DrawList->VtxBuffer.begin(),curves->DrawList->VtxBuffer.end(),
            [&](const auto& vertex){return vertex.col==color;}),
            "Selected Timeline vector channel did not draw all three sampled components");
    Check(document->sourceDocument.CurrentStateId()==curveRevision,
        "Read-only Timeline curve preview changed its authoring document");
    draw(shell->GetID("Undo"),shell); draw(); Check(phaseKeyTick()==fixture.sourceKey,"Mapped key drag did not Undo atomically");
    draw(shell->GetID("Redo"),shell); draw(); Check(phaseKeyTick()==fixture.edited,"Mapped key drag did not Redo atomically");
    draw(shell->GetID("Undo"),shell); draw();
    }
    timeline.Close();
    VansTimelineEditService catalogEdit; Check(static_cast<bool>(catalogEdit.Open(path)),"Timeline catalog UI needs its owned authoring document");
    std::vector<VansTimelineAsset> catalogFixtures;
    Check(TestTimelineCatalogAuthoring(catalogEdit,&catalogFixtures),"Registered Timeline authoring fixtures failed");
    Check(catalogFixtures.size()==catalogEdit.TrackExtensions().All().size(),"Timeline UI fixtures omitted a registered type");
    std::size_t catalogFields=0,derivedFields=0,editedBools=0;
    for(const auto& fixture:catalogFixtures)
    {
        const auto& track=fixture.tracks.front();
        const auto* descriptor=catalogEdit.TrackExtensions().Resolve(track.type.typeId);
        Check(descriptor!=nullptr,"Timeline UI fixture has no registered descriptor");
        timeline.Close();
        Check(static_cast<bool>(VansAssetDocumentEditService::ReplaceRoot(document->sourceDocument,
            VansTimelineSerialization::EncodeSerialized(fixture),document->sourceDocument.CurrentStateId())),"Could not stage catalog UI fixture");
        timeline.Open(path.string()); draw();draw();draw();
        outliner=child(shell,"Timeline.Outliner"); rows=child(outliner,"Timeline.Outliner.Rows");
        properties=child(ImGui::FindWindowByName("Timeline Properties"),"Timeline.Inspector");
        click(rows->DC.CursorStartPos.x+100,rows->DC.CursorStartPos.y+rowHeight*.5f);draw();
        const auto rootBefore=document->sourceDocument.CurrentStateId();
        {std::ofstream resetCapture(capturePath,std::ios::trunc);}
        draw(0,nullptr,true);
        if(track.type.stableName==TimelineNames::Property) {
            const auto* accessor=VansTimelineFindSourceField(track.extensionData,"descriptorId");
            Check(accessor && capturedText.find(accessor->stringValue)!=std::string::npos,"Timeline Property did not present its registered accessor");
            derivedFields+=descriptor->sourceSchema.fields.size();
        } else {
            for(const auto& field:descriptor->sourceSchema.fields) {
                if(capturedText.find(field.name)==std::string::npos) {
                    std::cout<<"EDITOR_TIMELINE_CATALOG_MISSING type="<<track.type.stableName<<" field="<<field.name<<" text="<<capturedText<<"\n";
                    Check(false,"Timeline schema field has no actual inspector control");
                }
                ++catalogFields;
            }
        }
        Check(document->sourceDocument.CurrentStateId()==rootBefore,"Viewing Timeline catalog fields changed the authoring document");
        if(track.type.stableName!=TimelineNames::Property && !descriptor->sourceSchema.fields.empty()) {
            const auto trackSeed=ImHashStr(track.id.c_str(),0,properties->ID);
            const auto treeSeed=ImHashStr(u8"轨道参数###Extension data",0,trackSeed);
            draw(treeSeed,properties);draw();
            for(const auto& field:descriptor->sourceSchema.fields) {
                if(field.type!=VansTimelineValueType::Bool) continue;
                const auto fieldSeed=ImHashStr(field.name.c_str(),0,treeSeed);
                const auto fieldId=ImHashStr(field.name.c_str(),0,fieldSeed);
                const auto before=read();const auto* oldValue=VansTimelineFindSourceField(before.tracks.front().extensionData,field.name);
                Check(oldValue && oldValue->kind==VansSerializedValue::Kind::Bool,"Timeline Boolean UI fixture has no Boolean value");
                const bool expected=!oldValue->boolValue;
                draw(fieldId,properties);draw();
                const auto after=read();const auto* value=VansTimelineFindSourceField(after.tracks.front().extensionData,field.name);
                if(!value || value->kind!=VansSerializedValue::Kind::Bool || value->boolValue!=expected)
                    std::cout<<"EDITOR_TIMELINE_CATALOG_EDIT_MISS type="<<track.type.stableName<<" field="<<field.name<<" id="<<fieldId<<"\n";
                Check(value && value->kind==VansSerializedValue::Kind::Bool && value->boolValue==expected,"Timeline Boolean control did not update its declared field");
                if(editedBools==0) {
                    ImGui::FocusWindow(properties);io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(ImGuiKey_Z,true);draw();
                    io.AddKeyEvent(ImGuiKey_Z,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);draw();
                } else {draw(shell->GetID("Undo"),shell);draw();}
                Check(VansTimelineSerialization::Encode(read())==VansTimelineSerialization::Encode(before),"Timeline schema Boolean edit did not Undo atomically from its current window");
                ++editedBools;
            }
        }
        if(track.type.stableName==TimelineNames::MaterialSwitch) {
            click(rows->DC.CursorStartPos.x+100,rows->DC.CursorStartPos.y+rowHeight*1.5f);draw();
            {std::ofstream resetCapture(capturePath,std::ios::trunc);}
            draw(0,nullptr,true);
            Check(capturedText.find(u8"片段资源")!=std::string::npos,"Material Switch section lost its typed material picker");
        }
        std::cout<<"EDITOR_TIMELINE_CATALOG_TYPE_PASS type="<<track.type.stableName<<" fields="<<descriptor->sourceSchema.fields.size()<<" controls=actual_window authoring_unchanged_after_undo=1\n";
    }
    std::cout<<"EDITOR_TIMELINE_CATALOG_PASS tracks="<<catalogFixtures.size()<<" schema_controls="<<catalogFields<<" derived_accessor_fields="<<derivedFields<<" bool_edits="<<editedBools<<" scope=presentation+authoring_not_runtime_business\n";
    selection.Apply(EditorSelectionOperation::Replace,previousSelection.objects,previousSelection.active,previousSelection.source);
    const auto hiddenRevision=document->sourceDocument.CurrentStateId();
    ImGui::SetWindowCollapsed("Timeline Editor",true,ImGuiCond_Always);draw();draw();
    Check(ImGui::FindWindowByName("Timeline Properties")->Active && properties->Active &&
        document->sourceDocument.CurrentStateId()==hiddenRevision,
        "Timeline properties lost its owner or changed data when the main window collapsed");
    ImGui::SetWindowCollapsed("Timeline Editor",false,ImGuiCond_Always);draw();
    timeline.Close();
    draw();
    Check(!ImGui::FindWindowByName("Timeline Properties")->Active,"Timeline companion survived its document close");
    io.ConfigFlags|=ImGuiConfigFlags_DockingEnable;
    sharedDock=true;timeline.Open(path.string());draw();draw();draw();draw();draw();
    Check(shell->DockTabIsVisible && !ImGui::FindWindowByName("Timeline Properties")->DockTabIsVisible,
        "Timeline properties took the main document's tab when both share a dock node");
    timeline.Close();draw();
    Check(!std::filesystem::exists(path),"Timeline presentation contract unexpectedly saved its in-memory fixture");
    std::cout<<"EDITOR_TIMELINE_PRESENTATION_PASS real_window=1 dpi=1.5 rows=aligned markers=visible add=actual_hit lock=blocks_add binding=add+rebind+owner owner_duplicate=blocked undo=5 source_phase=projection+mouse_drag+undo+redo projection_cases=3 source_file=absent\n";
}

static void TestHierarchyIconRows(float scale)
{
    using namespace VansGraphics;
    ImGui::GetIO().DisplaySize = ImVec2(1200 * scale, 700 * scale);
    for (float width : {148.0f, 324.0f})
    {
        for (int frame = 0; frame < 2; ++frame)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width * scale, 166 * scale), ImGuiCond_Always);
            ImGui::Begin("Hierarchy Row Contract", nullptr, ImGuiWindowFlags_NoSavedSettings);
            const auto row = [&](const char* id, const char* caption, VansEditorIcon icon,
                ImGuiTreeNodeFlags flags, bool expanded)
            {
                auto* draw = ImGui::GetWindowDrawList();
                const int start = draw->VtxBuffer.Size;
                const auto owner = ImGui::GetID(id);
                ImGui::SetNextItemOpen(expanded, ImGuiCond_Always);
                const bool open = VansEditorWidgets::IconTreeNode(id, caption, icon,
                    flags | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
                Check(ImGui::GetItemID() == owner && ImGui::IsItemVisible() &&
                    ImGui::GetItemRectSize().y == ImGui::GetTextLineHeight(),
                    "Hierarchy icon row changed its native item or clipper height");
                if (flags == ImGuiTreeNodeFlags_None)
                    Check(open == expanded, "Hierarchy icon row discarded the explicit expansion");
                const float iconRight = ImGui::GetItemRectMin().x +
                    ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight();
                const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
                const bool captionPastIcon = std::any_of(draw->VtxBuffer.begin() + start, draw->VtxBuffer.end(),
                    [&](const ImDrawVert& v) { return v.col == textColor && v.pos.x > iconRight; });
                Check(captionPastIcon && VansEditorWidgets::IconTreeCaptionOffset() >
                    ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight(),
                    "Hierarchy caption was clipped or overlapped its icon");
            };
            row("parent",u8"父节点",VansEditorIcon::Cube,ImGuiTreeNodeFlags_None,true);
            ImGui::Indent();
            row("socket",u8"[Socket] 中文挂点",VansEditorIcon::Bone,
                ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Selected,false);
            ImGui::Unindent();
            row("collapsed","Collapsed child",VansEditorIcon::Cube,ImGuiTreeNodeFlags_None,false);
            ImGui::End();
            ImGui::Render();
        }
    }
    std::cout << "EDITOR_HIERARCHY_ICON_ROWS_PASS scale=" << scale
        << " widths=148,324 stable_row_id=1 clipper_height=1 caption_gap=1\n";
}

static void TestToolTilePresentation(float scale)
{
    using namespace VansGraphics;
    struct Tile { const char* id; const char* caption; VansEditorIcon icon; };
    const Tile tiles[] = {
        {"Raise",u8"抬高",VansEditorIcon::Raise}, {"Lower",u8"降低",VansEditorIcon::Lower},
        {"Smooth",u8"平滑",VansEditorIcon::Smooth}, {"Flatten",u8"压平",VansEditorIcon::Flatten},
        {"Noise",u8"噪声",VansEditorIcon::Noise}, {"Paint",u8"绘制",VansEditorIcon::Paint},
        {"Erase",u8"擦除",VansEditorIcon::Erase}, {"Smooth Circle",u8"柔圆",VansEditorIcon::BrushSmoothCircle},
        {"Linear Circle",u8"线性",VansEditorIcon::BrushLinearCircle}, {"Sphere",u8"球面",VansEditorIcon::BrushSphere},
        {"Tip",u8"尖峰",VansEditorIcon::BrushTip}, {"Soft Square",u8"软方",VansEditorIcon::BrushSoftSquare},
        {"Ridge",u8"山脊",VansEditorIcon::BrushRidge}, {"Crater Rim",u8"环形",VansEditorIcon::BrushCrater},
        {"Rocky Noise",u8"岩石",VansEditorIcon::BrushRocky}
    };
    auto& io=ImGui::GetIO(); io.DisplaySize=ImVec2(1600*scale,1000*scale);
    for (float width : {160.0f,280.0f,520.0f}) {
        std::vector<ImRect> rects; int selected=0, activations=0;
        const auto draw=[&](bool disabled=false, ImGuiID activate=0) {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(10,10)); ImGui::SetNextWindowSize(ImVec2(width*scale,700*scale));
            ImGui::Begin("##tool-tile-test");
            if(activate) {
                auto* window=ImGui::GetCurrentWindow(); ImGui::FocusWindow(window);
                GImGui->NavWindow=window; GImGui->NavId=activate;
                GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=activate;
                GImGui->NavInputSource=ImGuiInputSource_Keyboard;
            }
            rects.clear(); ImGui::BeginDisabled(disabled);
            for(int index=0;index<static_cast<int>(std::size(tiles));++index) {
                if(index) VansEditorWidgets::SameLineIfFits(VansEditorWidgets::ToolTileWidth());
                const auto& tile=tiles[index]; const ImGuiID id=ImGui::GetID(tile.id);
                if(VansEditorWidgets::ToolTile(tile.id,tile.caption,tile.icon,selected==index)) {selected=index;++activations;}
                Check(GImGui->LastItemData.ID==id,"Tool tile changed its original command identity");
                rects.emplace_back(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
                Check(rects.back().Min.x>=ImGui::GetCurrentWindow()->WorkRect.Min.x &&
                    rects.back().Max.x<=ImGui::GetCurrentWindow()->WorkRect.Max.x+1,"Tool tile escaped the narrow panel");
            }
            ImGui::EndDisabled();
            float radius=12.0f; const auto origin=ImGui::GetCursorScreenPos();
            const float available=ImGui::GetContentRegionAvail().x;
            const ImGuiID radiusId=ImGui::GetID("Radius");
            VansEditorWidgets::CompactPropertyRow(u8"半径",[&] {return ImGui::DragFloat("Radius",&radius,.25f,.25f,256,"%.2f m");});
            Check(GImGui->LastItemData.ID==radiusId,"Compact property changed its original numeric field identity");
            if(available>=VansEditorTheme::Metrics().labelMinimum*2.5f)
                Check(ImGui::GetItemRectMin().x>origin.x && ImGui::GetItemRectMin().y<=origin.y+1,
                    "Compact terrain scalar unnecessarily stacked in a usable tool panel");
            else Check(ImGui::GetItemRectMin().y>origin.y+ImGui::GetFontSize(),
                    "Very narrow compact property did not preserve its fallback layout");
            // 原 label 仍参与原生总 ItemRect；值框/NavRect 才是交互区域，重复标签由公共控件裁剪。
            Check(GImGui->LastItemData.NavRect.Max.x<=origin.x+available+1 &&
                ImGui::GetCurrentWindow()->DC.CursorMaxPos.x<=origin.x+available+1,
                "Compact property escaped its panel");
            ImGui::End(); ImGui::Render();
        };
        draw();draw();
        Check(rects.back().Min.y>rects.front().Min.y,"Tool tiles did not wrap in the available panel width");
        for(int index=0;index<static_cast<int>(std::size(tiles));++index) {
            const auto point=rects[index].GetCenter(); const int before=activations;
            io.AddMousePosEvent(point.x,point.y);draw();
            io.AddMouseButtonEvent(0,true);draw();io.AddMouseButtonEvent(0,false);draw();
            Check(selected==index && activations==before+1,"Tool tile mouse selection was missed or repeated");
        }
        auto* window=ImGui::FindWindowByName("##tool-tile-test");
        const int before=activations; draw(false,window->GetID("Raise"));
        Check(selected==0 && activations==before+1,"Tool tile lost keyboard activation");
        // 禁用资格由帧开始的原生导航处理；不能向 disabled item 强写 NavActivateId 绕过该步骤。
        draw(true); io.AddKeyEvent(ImGuiKey_Space,true);draw(true);
        io.AddKeyEvent(ImGuiKey_Space,false);draw(true);
        Check(selected==0 && activations==before+1,"Disabled terrain tool accepted keyboard activation");
        const auto disabledPoint=rects[1].GetCenter();
        io.AddMousePosEvent(disabledPoint.x,disabledPoint.y);draw(true);
        io.AddMouseButtonEvent(0,true);draw(true);io.AddMouseButtonEvent(0,false);draw(true);
        Check(selected==0 && activations==before+1,"Disabled terrain tool accepted mouse activation");
    }
    // 紧凑开关沿用原 Checkbox 的鼠标、键盘和禁用语义，窄面板允许换行。
    for (float width : {160.0f,280.0f,520.0f}) {
        bool checked=false; ImVec2 hit; ImGuiID id=0;
        const auto drawBoolean=[&](bool disabled=false, bool activate=false) {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(10,10));
            ImGui::SetNextWindowSize(ImVec2(width*scale,220*scale));
            ImGui::Begin("##compact-boolean-contract");
            auto* window=ImGui::GetCurrentWindow();
            id=window->GetID("Enable Terrain RVT");
            if(activate) {
                ImGui::FocusWindow(window); GImGui->NavWindow=window; GImGui->NavId=id;
                GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=id;
                GImGui->NavInputSource=ImGuiInputSource_Keyboard;
            }
            const auto origin=ImGui::GetCursorScreenPos();
            const auto available=ImGui::GetContentRegionAvail().x;
            const int clipDepth=window->DrawList->_ClipRectStack.Size;
            ImGui::BeginDisabled(disabled);
            VansEditorWidgets::BooleanProperty("Enable Terrain RVT",u8"启用 RVT",&checked,true);
            ImGui::EndDisabled();
            Check(GImGui->LastItemData.ID==id && window->DrawList->_ClipRectStack.Size==clipDepth,
                "Compact boolean lost native identity or leaked clipping");
            const auto minimum=ImGui::GetItemRectMin();
            hit=ImVec2(minimum.x+ImGui::GetFrameHeight()*.5f,minimum.y+ImGui::GetFrameHeight()*.5f);
            if(available>=VansEditorTheme::Metrics().labelMinimum*2.5f)
                Check(minimum.x>origin.x && minimum.y<=origin.y+1,"Compact boolean stacked in a usable panel");
            else Check(minimum.y>origin.y+ImGui::GetFontSize(),"Compact boolean lost narrow-panel wrapping");
            Check(window->DC.CursorMaxPos.x<=origin.x+available+1,"Compact boolean expanded its panel");
            ImGui::End(); ImGui::Render();
        };
        drawBoolean();drawBoolean();
        io.AddMousePosEvent(hit.x,hit.y);drawBoolean();
        io.AddMouseButtonEvent(0,true);drawBoolean();io.AddMouseButtonEvent(0,false);drawBoolean();
        Check(checked,"Compact boolean missed its visible checkbox mouse hit");
        drawBoolean(false,true);Check(!checked,"Compact boolean lost original keyboard activation");
        drawBoolean(true);io.AddMousePosEvent(hit.x,hit.y);drawBoolean(true);
        io.AddMouseButtonEvent(0,true);drawBoolean(true);io.AddMouseButtonEvent(0,false);drawBoolean(true);
        io.AddKeyEvent(ImGuiKey_Space,true);drawBoolean(true);io.AddKeyEvent(ImGuiKey_Space,false);drawBoolean(true);
        Check(!checked,"Disabled compact boolean accepted input");
    }
    std::cout<<"EDITOR_COMPACT_BOOLEAN_PASS scale="<<scale<<" widths=3 mouse=1 keyboard=1 disabled=1 original_id=1 clip=restored\n";
    std::cout<<"EDITOR_TOOL_TILES_PASS scale="<<scale<<" widths=160+280+520 mouse=15 keyboard=1 disabled=mouse+keyboard original_ids=1 compact=columns+stacked\n";
}

static void TestEditorPopupViewportContract(float scale)
{
    using namespace VansGraphics;
    ImGui::GetIO().DisplaySize = ImVec2(2560, 1440);
    ImGui::NewFrame(); ImGui::Begin("##PopupViewportOwner", nullptr, ImGuiWindowFlags_NoSavedSettings);
    auto* window = ImGui::GetCurrentWindow();
    struct RestoreViewport {
        ImGuiWindow* window; ImGuiViewportP* previous;
        ~RestoreViewport() {
            ImGui::SetWindowViewport(window, previous); ImGui::SetCurrentViewport(window, previous); }
    } restore{window, window->Viewport};
    ImGuiViewportP owner;
    owner.ID = ImHashStr("DetachedPopupOwner");
    for (const ImVec2 position : {ImVec2(2800, 80), ImVec2(-1700, 120)})
        for (const ImVec2 size : {ImVec2(1100, 800), ImVec2(640, 360)})
            for (bool compact : {false, true})
            {
                owner.Pos = owner.WorkPos = position; owner.Size = owner.WorkSize = size;
                ImGui::SetWindowViewport(window, &owner); ImGui::SetCurrentViewport(window, &owner);
                GImGui->NextWindowData.ClearFlags();
                if (compact) VansEditorWidgets::PrepareCompactPopup(true);
                else VansEditorWidgets::PrepareDialogWindow();
                const auto& next = GImGui->NextWindowData;
                const float margin = VansEditorTheme::Metrics().toolbarHeight * 2;
                const ImVec2 available(std::max(1.0f, size.x - margin), std::max(1.0f, size.y - margin));
                std::cout << "EDITOR_POPUP_VIEWPORT_SAMPLE scale=" << scale << " compact=" << compact
                    << " owner=" << position.x << ',' << position.y << '/' << size.x << ',' << size.y
                    << " center=" << next.PosVal.x << ',' << next.PosVal.y << " min="
                    << next.SizeConstraintRect.Min.x << ',' << next.SizeConstraintRect.Min.y << " max="
                    << next.SizeConstraintRect.Max.x << ',' << next.SizeConstraintRect.Max.y << '\n';
                Check(next.PosVal.x == position.x + size.x * .5f && next.PosVal.y == position.y + size.y * .5f &&
                    next.SizeConstraintRect.Max.x <= available.x && next.SizeConstraintRect.Max.y <= available.y &&
                    next.SizeConstraintRect.Min.x <= next.SizeConstraintRect.Max.x &&
                    next.SizeConstraintRect.Min.y <= next.SizeConstraintRect.Max.y,
                    "Detached popup used the main viewport position/constraints");
            }
    ImGui::SetWindowViewport(window, restore.previous); ImGui::SetCurrentViewport(window, restore.previous);
    GImGui->NextWindowData.ClearFlags();
    ImGui::End(); ImGui::Render();
    std::cout << "EDITOR_POPUP_VIEWPORT_PASS scale=" << scale
        << " owners=positive+negative sizes=2 helpers=compact+dialog constraints=owner_workarea\n";
}

static void TestEditorIconStateContract(float scale)
{
    using namespace VansGraphics;
    auto& io = ImGui::GetIO();
    ImRect hit;
    ImGuiID stableId = 0;
    bool hovered = false, active = false, pressed = false;
    int vertices = 0;
    const auto draw = [&](bool selected = false, bool disabled = false)
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20));
        ImGui::SetNextWindowSize(ImVec2(360 * scale, 180 * scale));
        ImGui::Begin("##IconStates", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::BeginDisabled(disabled);
        auto* list = ImGui::GetWindowDrawList();
        const int first = list->VtxBuffer.Size;
        pressed = VansEditorWidgets::IconButton("##refresh-state", "Refresh", VansEditorIcon::Refresh, selected);
        hit = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        const auto id = ImGui::GetItemID();
        Check(stableId == 0 || stableId == id, "Icon state changed the native item identity");
        stableId = id;
        hovered = ImGui::IsItemHovered(); active = ImGui::IsItemActive();
        vertices = list->VtxBuffer.Size - first;
        ImGui::EndDisabled(); ImGui::End(); ImGui::Render();
    };
    io.AddMousePosEvent(-100, -100); draw(); draw();
    const auto size = hit.GetSize(); const int normal = vertices;
    io.AddMousePosEvent(hit.GetCenter().x, hit.GetCenter().y); draw(); draw();
    Check(hovered && !active && vertices > normal, "Icon hover lost its border/state feedback");
    io.AddMouseButtonEvent(0, true); draw();
    Check(active && !pressed && vertices > normal, "Icon mouse-down lost native pressed feedback");
    io.AddMouseButtonEvent(0, false); draw();
    Check(pressed, "Icon click no longer activates on native release");
    io.AddMousePosEvent(-100, -100); draw(true);
    Check(!hovered && !active && vertices > normal && hit.GetSize().x == size.x && hit.GetSize().y == size.y,
        "Selected icon changed its hit area or lost its persistent background");
    draw(false, true);
    io.AddMousePosEvent(hit.GetCenter().x, hit.GetCenter().y); io.AddMouseButtonEvent(0, true); draw(false, true);
    Check(!pressed && !active && !hovered, "Disabled icon accepted mouse activation");
    io.AddMouseButtonEvent(0, false); draw(false, true);
    Check(!pressed, "Disabled icon accepted release activation");
    io.AddMousePosEvent(-100, -100); draw();
    std::cout << "EDITOR_ICON_STATES_PASS scale=" << scale
        << " normal=borderless hover=border down=border selected=background disabled=no_input id=stable hit=stable\n";
}

static void TestEditorVisualMetricsContract(const VansGraphics::VansEditorConfiguration& configuration, float scale)
{
    using namespace VansGraphics;
    using Json = nlohmann::json;
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(2560, 1440);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##VisualMetrics", nullptr, ImGuiWindowFlags_NoSavedSettings);
    const auto pair = [](ImVec2 value) { return Json::array({value.x, value.y}); };
    const auto& style = ImGui::GetStyle();
    const auto& metrics = VansEditorTheme::Metrics();
    Json report = {{"content_scale", scale}, {"framebuffer_scale", pair(io.DisplayFramebufferScale)},
        {"frame_height", ImGui::GetFrameHeight()}, {"frame_step", ImGui::GetFrameHeightWithSpacing()},
        {"text_height", ImGui::GetTextLineHeight()}, {"text_step", ImGui::GetTextLineHeightWithSpacing()},
        {"row_height", metrics.rowHeight}, {"header_height", metrics.headerHeight},
        {"toolbar_height", metrics.toolbarHeight}, {"frame_padding", pair(style.FramePadding)},
        {"window_padding", pair(style.WindowPadding)}, {"item_spacing", pair(style.ItemSpacing)},
        {"inner_spacing", pair(style.ItemInnerSpacing)}, {"cell_padding", pair(style.CellPadding)},
        {"indent", style.IndentSpacing}, {"scrollbar", style.ScrollbarSize}, {"grab_minimum", style.GrabMinSize},
        {"window_minimum", pair(style.WindowMinSize)}, {"dock_separator", style.DockingSeparatorSize},
        {"borders", {style.WindowBorderSize, style.ChildBorderSize, style.FrameBorderSize, style.PopupBorderSize, style.TabBorderSize}},
        {"document_minimum", {metrics.documentMinimumSize[0], metrics.documentMinimumSize[1]}},
        {"dialog_minimum", {metrics.dialogMinimumSize[0], metrics.dialogMinimumSize[1]}},
        {"label_range", {metrics.labelMinimum, metrics.labelMaximum}},
        {"stacked_property_width", metrics.stackedPropertyWidth},
        {"asset_icon", metrics.assetIconSize}};
    for (int role = 0; role < 5; ++role)
    {
        auto* font = VansEditorTheme::Font(static_cast<VansEditorFont>(role));
        report["fonts"].push_back({{"role", role}, {"size", font->FontSize}, {"ascent", font->Ascent},
            {"descent", font->Descent}, {"line_origin_to_baseline", font->Ascent}});
    }
    const auto measure = [&](const char* key) { report["hits"][key] = pair(ImGui::GetItemRectSize()); };
    VansEditorWidgets::IconButton("##metric-icon", "Save", VansEditorIcon::Save); measure("icon_button");
    VansEditorWidgets::ToolbarButton("##metric-play", ImVec2(configuration.toolbar.buttonWidth * scale,
        configuration.toolbar.buttonHeight * scale)); measure("play_button");
    VansEditorWidgets::ToolTile("##metric-tool", "Raise", VansEditorIcon::Raise, false); measure("tool_tile");
    VansEditorWidgets::IconTreeNode("##metric-tree", "Object", VansEditorIcon::Cube,
        ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen); measure("tree_row");
    VansEditorAssetIconCatalog::Tile("##metric-asset", "Asset", ".vmesh", Vans::EditorAPI::AssetType::Model, false);
    measure("asset_tile");
    for (float width : {220.0f, 760.0f})
    {
        ImGui::PushID(static_cast<int>(width));
        ImGui::BeginChild("##metric-property", ImVec2(width * scale, 140 * scale));
        const float start = ImGui::GetCursorScreenPos().y;
        float scalar = 0, xyz[] = {0, 0, 0};
        VansEditorWidgets::PropertyRow("Scalar", [&] { return ImGui::DragFloat("##scalar", &scalar); });
        const float scalarStep = ImGui::GetCursorScreenPos().y - start;
        const float vectorStart = ImGui::GetCursorScreenPos().y;
        VansEditorWidgets::PropertyRow("Position", [&] {
            return VansEditorWidgets::VectorProperty("##xyz", xyz, 3, .1f, 0, 0, "%.3f"); });
        report["property_rows"].push_back({{"pane_width", width * scale}, {"scalar_step", scalarStep},
            {"xyz_step", ImGui::GetCursorScreenPos().y - vectorStart}, {"xyz_hit", pair(ImGui::GetItemRectSize())}});
        ImGui::EndChild(); ImGui::PopID();
    }
    Check(report["hits"]["icon_button"][1].get<float>() > report["frame_height"].get<float>() &&
        report["hits"]["asset_tile"][0].get<float>() >= metrics.assetIconSize * 2,
        "Editor icon hit area became smaller than the visible content");
    std::cout << "EDITOR_VISUAL_METRICS " << report.dump() << '\n';
    Check(std::abs(ImGui::GetFrameHeightWithSpacing() -
        (VansEditorTheme::Font(VansEditorFont::Body)->FontSize + std::floor(configuration.style.framePadding[1] * scale) * 2 +
            std::floor(configuration.style.itemSpacing[1] * scale))) < .01f,
        "DPI coordinate mapping lost ImGui padding/spacing truncation");

    // 图标证据只由合同测试导出；产品窗口、资源与渲染流程不增加测试入口。
    const char* evidence = std::getenv("FORESTENGINE_EDITOR_VISUAL_EVIDENCE");
    const bool exportMeshes = evidence && *evidence && scale == 1.0f;
    Json atlas = Json::array();
    auto* draw = ImGui::GetWindowDrawList();
    const auto flags = draw->Flags;
    // 将抗锯齿边缘展开为顶点，证据可直接检查几何，不依赖字体纹理中的线段 LUT。
    draw->Flags &= ~ImDrawListFlags_AntiAliasedLinesUseTex;
    Json undo, refresh;
    for (int family = 0; family < 2; ++family)
    {
        const int last = family == 0 ? static_cast<int>(VansEditorIcon::FrameSelection) :
            static_cast<int>(Vans::EditorAPI::AssetType::AIBehavior);
        for (int icon = 0; icon <= last; ++icon)
            for (float side : {16.0f, 24.0f, 36.0f})
            {
                Json normal;
                for (bool disabled : {false, true})
                {
                    const ImVec2 origin(32, 32);
                    const int firstVertex = draw->VtxBuffer.Size, firstIndex = draw->IdxBuffer.Size;
                    const auto firstVertexIndex = draw->_VtxCurrentIdx;
                    ImGui::BeginDisabled(disabled);
                    if (family == 0) DrawEditorIcon(static_cast<VansEditorIcon>(icon), origin, side * scale);
                    else VansEditorAssetIconCatalog::Draw(static_cast<Vans::EditorAPI::AssetType>(icon), origin, side * scale);
                    ImGui::EndDisabled();
                    Check(draw->VtxBuffer.Size > firstVertex && draw->IdxBuffer.Size > firstIndex,
                        "An Editor icon or registered asset type produced an empty silhouette");
                    Json mesh = {{"family", family}, {"icon", icon}, {"side", side * scale}, {"disabled", disabled},
                        {"vertices", Json::array()}, {"indices", Json::array()}};
                    for (int i = firstVertex; i < draw->VtxBuffer.Size; ++i)
                    {
                        const auto& v = draw->VtxBuffer[i];
                        const float x = v.pos.x - origin.x, y = v.pos.y - origin.y;
                        Check(std::isfinite(x) && std::isfinite(y) && x >= -3 * scale && y >= -3 * scale &&
                            x <= side * scale + 3 * scale && y <= side * scale + 3 * scale,
                            "Editor icon escaped its cell/anti-aliasing margin");
                        mesh["vertices"].push_back({x, y, v.col});
                    }
                    for (int i = firstIndex; i < draw->IdxBuffer.Size; ++i)
                        mesh["indices"].push_back(static_cast<int>(draw->IdxBuffer[i]) - static_cast<int>(firstVertexIndex));
                    if (!disabled) normal = mesh;
                    else
                    {
                        if (normal["indices"] != mesh["indices"] || normal["vertices"].size() != mesh["vertices"].size())
                            std::cerr << "EDITOR_ICON_STATE_MISMATCH family=" << family << " icon=" << icon << " side=" << side
                                << " normal=" << normal["vertices"].size() << '/' << normal["indices"].size()
                                << " disabled=" << mesh["vertices"].size() << '/' << mesh["indices"].size() << '\n';
                        Check(normal["indices"] == mesh["indices"] && normal["vertices"].size() == mesh["vertices"].size(),
                            "Disabled Editor icon changed its silhouette");
                        for (std::size_t i = 0; i < mesh["vertices"].size(); ++i)
                            Check(normal["vertices"][i][0] == mesh["vertices"][i][0] &&
                                normal["vertices"][i][1] == mesh["vertices"][i][1] &&
                                (normal["vertices"][i][2].get<ImU32>() & IM_COL32_A_MASK) >=
                                    (mesh["vertices"][i][2].get<ImU32>() & IM_COL32_A_MASK),
                                "Disabled Editor icon moved or lost native alpha dimming");
                    }
                    if (family == 0 && side == 24 && !disabled)
                    {
                        if (icon == static_cast<int>(VansEditorIcon::Undo)) undo = mesh["vertices"];
                        if (icon == static_cast<int>(VansEditorIcon::Refresh)) refresh = mesh["vertices"];
                    }
                    if (exportMeshes) atlas.push_back(std::move(mesh));
                    draw->PrimUnreserve(draw->IdxBuffer.Size - firstIndex, draw->VtxBuffer.Size - firstVertex);
                    // PrimUnreserve 只回收尚未使用的存储；此处还须还原已写入图标的游标。
                    draw->_VtxCurrentIdx = firstVertexIndex;
                    draw->_VtxWritePtr = draw->VtxBuffer.Data + draw->VtxBuffer.Size;
                    draw->_IdxWritePtr = draw->IdxBuffer.Data + draw->IdxBuffer.Size;
                }
            }
    }
    draw->Flags = flags;
    Check(!undo.empty() && !refresh.empty() && undo != refresh,
        "Refresh still uses the Undo silhouette");
    if (exportMeshes)
    {
        const auto path = std::filesystem::u8path(evidence) / "editor_icon_meshes.json";
        Check(!std::filesystem::exists(path), "Visual evidence would overwrite an existing file");
        std::ofstream output(path, std::ios::binary);
        output << atlas.dump();
        output.close();
        Check(output.good(), "Could not persist Editor icon geometry evidence");
    }
    ImGui::End();
    ImGui::Render();
    std::cout << "EDITOR_VISUAL_METRICS_PASS scale=" << scale << " icon_families=2 sizes=16+24+36 states=normal+disabled\n";
}

static void TestEditorPresentationContract(const VansGraphics::VansEditorConfiguration& configuration)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    const auto previous = ImGui::GetCurrentContext();
    const auto release = [previous](ImGuiContext* value)
    { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous); };
    std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
    // 直接驱动生产 ImGui 窗口，不操作桌面；覆盖 DPI、长路径及 Open/Create 两个表单。
    struct VansStartupLayoutAPI final : IProjectEditorAPI
    {
        std::vector<Vans::EditorAPI::RecentProjectEntry> recent{{"A project with a long descriptive name", "D:/Projects/"+std::string(120,'x')+"/ForestProject", "2026-10-24"}};
        std::vector<Vans::EditorAPI::RecentProjectEntry> GetRecentProjects() const override { return recent; }
        ProjectOpenResult OpenProject(const ProjectOpenRequest&) override { throw std::runtime_error("Unexpected Open"); }
        void CloseProject() override { throw std::runtime_error("Unexpected Close"); }
        ProjectConfigSnapshot GetProjectConfigSnapshot() const override { throw std::runtime_error("Unexpected project query"); }
        const std::vector<std::string>& GetProjectScriptSearchPaths() const override { throw std::runtime_error("Unexpected script root query"); }
        ProjectConfigEditResult SetProjectDefaultScene(const std::string&) override { throw std::runtime_error("Unexpected scene edit"); }
        ProjectConfigEditResult SetProjectPathField(ProjectPathField,const std::string&) override { throw std::runtime_error("Unexpected path edit"); }
        ProjectConfigEditResult SetProjectScriptSearchPaths(const std::vector<std::string>&) override { throw std::runtime_error("Unexpected script edit"); }
        ProjectConfigEditResult SetProjectAssetDirectory(const std::string&,const std::string&) override { throw std::runtime_error("Unexpected asset edit"); }
        ProjectConfigEditResult SaveProjectDocuments() override { throw std::runtime_error("Unexpected Save"); }
        VansEngine::VansPhysicsTiming GetProjectPhysicsTiming() const override { throw std::runtime_error("Unexpected timing query"); }
        ProjectConfigEditResult SetProjectPhysicsTiming(const VansEngine::VansPhysicsTiming&) override { throw std::runtime_error("Unexpected timing edit"); }
        bool SetCurrentProjectScenePath(const std::string&) override { throw std::runtime_error("Unexpected current scene edit"); }
        std::string GetProjectRootPath() const override { throw std::runtime_error("Unexpected root query"); }
    } startupAPI;
    const auto layoutRecent = startupAPI.recent;
    namespace fs = std::filesystem;
    const auto tempParent = fs::weakly_canonical(fs::temp_directory_path());
    const auto selectorRoot = tempParent / ("ForestSelectorContract-" + Vans::VansAssetGuid::New().ToString());
    Check(fs::create_directory(selectorRoot), "Selector fixture already exists");
    struct SelectorFixtureCleanup {
        fs::path path, parent;
        ~SelectorFixtureCleanup() {
            std::error_code error;
            const auto resolved = fs::weakly_canonical(path, error);
            if (!error && resolved == path && resolved.parent_path() == parent) fs::remove_all(resolved, error);
        }
    } selectorCleanup{selectorRoot, tempParent};
    for(float scale:{1.0f,1.25f,1.5f,2.0f})
    {
        const auto releaseDpi=[main=context.get()](ImGuiContext* value)
        { ImGui::DestroyContext(value);ImGui::SetCurrentContext(main); };
        std::unique_ptr<ImGuiContext,decltype(releaseDpi)> dpi(ImGui::CreateContext(),releaseDpi);
        ImGui::SetCurrentContext(dpi.get());
        auto& dpiIO=ImGui::GetIO();dpiIO.IniFilename=nullptr;
        dpiIO.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
        dpiIO.DeltaTime=1.0f/60.0f;
        VansEditorTheme::Apply(configuration,scale);
        TestEditorVisualMetricsContract(configuration, scale);
        TestEditorIconStateContract(scale);
        TestEditorPopupViewportContract(scale);
        Check(dpiIO.Fonts->Fonts.Size==5,"DPI layout context shared another context's font atlas");
        std::cout << "EDITOR_FONT_ATLAS scale=" << scale << " width=" << dpiIO.Fonts->TexWidth
            << " height=" << dpiIO.Fonts->TexHeight << " rgba_bytes="
            << static_cast<std::size_t>(dpiIO.Fonts->TexWidth)*dpiIO.Fonts->TexHeight*4 << '\n';
        Check(dpiIO.Fonts->TexWidth<=16384 && dpiIO.Fonts->TexHeight<=16384,
            "Editor font atlas exceeded the supported texture size at tested DPI");
        for(int role=0;role<5;++role)
            for(ImWchar glyph:{0x4E2D,0x8F91,0x6D4F,0x9F99})
                Check(dpiIO.Fonts->Fonts[role]->FindGlyphNoFallback(glyph)!=nullptr,
                    "Editor caption or Chinese object name lost a required glyph");
        TestToolTilePresentation(scale);
        TestHierarchyIconRows(scale);
        Vans::VansProjectSelector selector;
        startupAPI.recent = layoutRecent;
        for(float width:{1600.0f,1280.0f,640.0f})
        {
            dpiIO.DisplaySize=ImVec2(width*scale,900*scale);
            const auto drawStartup=[&](ImGuiID activate=0,ImGuiWindow* target=nullptr)
            {
                ImGui::NewFrame();
                if(activate)
                {
                    ImGui::FocusWindow(target);GImGui->NavWindow=target;GImGui->NavId=activate;
                    GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=activate;
                    GImGui->NavDisableHighlight=false;GImGui->NavInputSource=ImGuiInputSource_Keyboard;
                }
                Check(selector.Render(startupAPI)==Vans::ProjectSelectorResult::None,"Startup layout triggered a project operation");
                ImGui::Render();
            };
            drawStartup();drawStartup();drawStartup();
            auto* shell=ImGui::FindWindowByName("##ProjectSelector");
            ImGuiWindow* recent=nullptr;ImGuiWindow* actions=nullptr;
            for(auto* window:GImGui->Windows)
                if(window->ParentWindow==shell)
                {
                    if(window->ChildId==shell->GetID("##RecentPanel")) recent=window;
                    if(window->ChildId==shell->GetID("##ActionPanel")) actions=window;
                }
            Check(recent && actions,"Startup lost one of its original two panels");
            Check(recent->Pos.x>=shell->Pos.x && actions->Pos.x+actions->Size.x<=shell->Pos.x+shell->Size.x+1,
                "Startup panels overflowed the viewport");
            Check(recent->Size.x+actions->Size.x<850*scale || actions->Pos.y>recent->Pos.y,
                "Startup form expanded back to two full-screen halves");
            Check(recent->ContentSize.x<=recent->Size.x+1,"Long project name/path overflowed its recent row");
            auto* tabs=GImGui->TabBars.GetByKey(actions->GetID("##ProjectTabs"));
            Check(tabs && tabs->Tabs.Size==2,"Startup Open/Create tabs were lost");
            const ImGuiID createId=tabs->Tabs[1].ID;
            drawStartup(createId,actions);drawStartup();
            std::cout << "EDITOR_STARTUP_LAYOUT scale=" << scale << " width=" << width
                << " create=" << (tabs->SelectedTabId==createId) << " content=" << actions->ContentSize.x
                << " panel=" << actions->Size.x << '\n';
            Check(tabs->SelectedTabId==createId && actions->ContentSize.x<=actions->Size.x+1,
                "Native Create navigation or bounded form layout failed");
            drawStartup(tabs->Tabs[0].ID,actions);drawStartup();
        }
        // 选择页只发出打开/创建意图，不直接执行项目 I/O。实际加载由 Shell 原有路径负责。
        using Result = Vans::ProjectSelectorResult;
        dpiIO.DisplaySize = ImVec2(1280 * scale, 900 * scale);
        auto* shell = ImGui::FindWindowByName("##ProjectSelector");
        ImGuiWindow* actions = nullptr; ImGuiWindow* recent = nullptr;
        for (auto* child : GImGui->Windows) if (child->ParentWindow == shell) {
            if (child->ChildId == shell->GetID("##ActionPanel")) actions = child;
            if (child->ChildId == shell->GetID("##RecentPanel")) recent = child;
        }
        Check(actions && recent, "Selector workflow lost panels");
        auto* tabs = GImGui->TabBars.GetByKey(actions->GetID("##ProjectTabs"));
        std::string visibleText;
        const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* target = nullptr, bool input = false) {
            ImGui::NewFrame();
            if (activate) {
                ImGui::FocusWindow(target); GImGui->NavWindow = target; GImGui->NavId = activate;
                GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
                GImGui->NavActivateFlags = input ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
                GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            }
            // End 会结束并清空 ImGui 的内存日志；使用隔离文件检查实际提交的 UI 文字。
            const auto logPath = selectorRoot / "ui-text.log";
            { std::ofstream clear(logPath, std::ios::trunc); }
            ImGui::LogToFile(-1, logPath.string().c_str());
            const auto result = selector.Render(startupAPI);
            ImGui::LogFinish();
            std::ifstream log(logPath, std::ios::binary);
            visibleText.assign(std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>());
            ImGui::Render(); return result;
        };
        const auto enter = [&](const char* label, const std::string& value, ImGuiID tab) {
            const auto id = ImHashStr(label, 0, tab);
            draw(id, actions, true); draw();
            Check(GImGui->ActiveId == id, "Selector input lost original ID or keyboard focus");
            dpiIO.AddKeyEvent(ImGuiMod_Ctrl, true); dpiIO.AddKeyEvent(ImGuiKey_A, true); draw();
            dpiIO.AddKeyEvent(ImGuiKey_A, false); dpiIO.AddKeyEvent(ImGuiMod_Ctrl, false);
            dpiIO.AddInputCharactersUTF8(value.c_str()); draw();
            dpiIO.AddKeyEvent(ImGuiKey_Enter, true); draw();
            dpiIO.AddKeyEvent(ImGuiKey_Enter, false); draw();
        };
        draw(); draw();
        const auto openTab = tabs->Tabs[0].ID, createTab = tabs->Tabs[1].ID;
        // 禁用项不能通过真实导航获得激活；直接注入 NavActivateId 会绕过 ImGui 导航门禁。
        dpiIO.AddKeyEvent(ImGuiKey_Space, true);
        const auto emptyOpen = draw();
        dpiIO.AddKeyEvent(ImGuiKey_Space, false); draw();
        Check(emptyOpen == Result::None, "Empty Open Project accepted native keyboard input");
        const auto absent = (selectorRoot / "Absent").generic_u8string();
        enter("##BrowsePath", absent, openTab);
        const auto missingResult = draw(ImHashStr("Open Project", 0, openTab), actions);
        Check(missingResult == Result::None &&
            visibleText.find(u8"没有找到 ForestProject.json") != std::string::npos,
            "Missing project did not remain in selector with visible error");
        const auto config = selectorRoot / "ForestProject.json";
        { std::ofstream file(config); file << "{}"; }
        enter("##BrowsePath", selectorRoot.generic_u8string(), openTab);
        Check(visibleText.find(u8"没有找到 ForestProject.json") == std::string::npos,
            "Correcting a project path retained stale failure feedback");
        Check(draw(ImHashStr("Open Project", 0, openTab), actions) == Result::OpenExisting &&
            selector.GetSelectedProjectPath() == selectorRoot.generic_u8string() + "/",
            "Open Project intent lost normalized path");
        selector.ReportOpenFailure("contract configuration invalid"); draw();
        Check(visibleText.find("contract configuration invalid") != std::string::npos,
            "Backend project error was hidden by selector overlay");
        draw(createTab, actions); draw();
        dpiIO.AddKeyEvent(ImGuiKey_Space, true);
        const auto emptyCreate = draw();
        dpiIO.AddKeyEvent(ImGuiKey_Space, false); draw();
        Check(emptyCreate == Result::None, "Empty Create Project accepted native keyboard input");
        enter("##NewName", u8"Contract_项目", createTab);
        enter("##NewLocation", selectorRoot.generic_u8string(), createTab);
        Check(visibleText.find("contract configuration invalid") == std::string::npos,
            "Correcting a create draft retained stale backend feedback");
        Check(draw(ImHashStr("Create Project", 0, createTab), actions) == Result::CreateNew &&
            selector.GetNewProjectName() == u8"Contract_项目" &&
            selector.GetSelectedProjectPath() == selectorRoot.generic_u8string() + u8"/Contract_项目/" &&
            !fs::exists(selectorRoot / fs::u8path(u8"Contract_项目")),
            "Create Project intent changed UTF-8 name/path or performed I/O from the view");
        startupAPI.recent = {{"Valid", selectorRoot.generic_u8string(), "today"}, {"Missing", absent, "yesterday"}};
        selector.RefreshRecentProjects(startupAPI); draw(); draw();
        const auto selectFirst = ImHashStr("##entry0", 0, recent->GetID(0));
        Check(draw(selectFirst, recent) == Result::None, "Single recent selection opened a project");
        std::reverse(startupAPI.recent.begin(), startupAPI.recent.end());
        selector.RefreshRecentProjects(startupAPI); draw();
        Check(draw(recent->GetID("Open Selected"), recent) == Result::OpenExisting &&
            selector.GetSelectedProjectPath() == selectorRoot.generic_u8string() + "/",
            "Recent list refresh changed selected project identity");
        fs::remove(config);
        Check(draw(recent->GetID("Open Selected"), recent) == Result::None &&
            visibleText.find(u8"项目目录已不存在") != std::string::npos,
            "Removed recent project emitted an open request or hid its error");
        Check(draw(shell->GetID("Quit"), shell) == Result::Cancelled, "Selector Quit intent failed");
        std::cout << "EDITOR_SELECTOR_WORKFLOW_PASS scale=" << scale
            << " empty_disabled=2 keyboard_utf8=1 missing_visible=1 backend_error=1 correction_clears=1"
            << " open_intent=1 create_intent=1 view_io=0 recent_identity=1 removed_rejected=1 quit=1\n";
    }
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = ImVec2(1280, 900); io.DeltaTime = 1.0f/60.0f;
    VansEditorTheme::Apply(configuration, 1.0f);
    Check(io.Fonts->Fonts.Size == 5, "Editor font roles did not create independent atlas fonts");
    for(int role=0; role<5; ++role)
        Check(VansEditorTheme::Font(static_cast<VansEditorFont>(role))->FindGlyphNoFallback(0x4E2D) != nullptr,
            "Editor font role lost Chinese fallback");
    const auto linear = VansEditorTheme::FromSRGB(0x808080, 0.4f);
    Check(std::abs(linear.x-0.2158605f)<0.00001f && linear.w==0.4f,
        "Editor palette bypassed sRGB swapchain encoding or transformed alpha");
    const auto trackColor=VansEditorTheme::FromSRGB(ImVec4(.5f,.25f,1.0f,.32f));
    Check(std::abs(trackColor.x-.21404114f)<.00001f && trackColor.z==1.0f && trackColor.w==.32f,
        "Canvas display colors lost floating-point precision or transformed opacity");
    const auto& style = ImGui::GetStyle();
    Check(style.WindowRounding==0 && style.FrameRounding==0 && style.ChildRounding==0 &&
        style.TabRounding==0 && style.ScrollbarRounding==0 && style.GrabRounding==0 && style.PopupRounding<=2,
        "Editor sharp geometry drifted");
    Check(style.FrameBorderSize > 0 && style.Colors[ImGuiCol_BorderShadow].w > 0,
        "FrostEd inputs lost their inset frame edges");
    // Popup 必须在父属性裁剪恢复前结束；真实鼠标选择同时验证原控件 ID 与后续控件。
    for (const bool compact : {false, true})
    for (const float width : {260.0f, 640.0f})
    {
        bool selected = false, popupVisible = false;
        ImVec2 comboHit, optionHit;
        ImGuiID comboId = 0;
        const auto drawCombo = [&]()
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width, 300), ImGuiCond_Always);
            ImGui::Begin("EditorPropertyComboContract", nullptr, ImGuiWindowFlags_NoSavedSettings);
            auto* parent = ImGui::GetCurrentWindow();
            const int clipDepth = parent->DrawList->_ClipRectStack.Size;
            comboId = ImGui::GetID("Existing combo");
            popupVisible = false;
            {
                VansEditorWidgets::VansPropertyCombo combo("Existing combo", selected ? "Chosen" : "Original", 0, u8"资源", compact);
                if (combo)
                {
                    popupVisible = true;
                    if (ImGui::Selectable("Chosen", selected)) selected = true;
                    optionHit = GImGui->LastItemData.Rect.GetCenter();
                }
                else
                {
                    Check(GImGui->LastItemData.ID == comboId, "Property combo changed its original input identity");
                    comboHit = ImVec2(ImGui::GetItemRectMin().x + 15,
                        ImGui::GetItemRectMin().y + ImGui::GetFrameHeight() * .5f);
                }
            }
            Check(ImGui::GetCurrentWindow() == parent && parent->DrawList->_ClipRectStack.Size == clipDepth,
                "Property combo leaked popup ownership or clipped the next property");
            ImGui::Button("Following control");
            Check(GImGui->LastItemData.ID == parent->GetID("Following control"),
                "Property combo leaked its popup ID stack");
            Check(parent->DC.CursorMaxPos.x <= parent->WorkRect.Max.x + 1,
                "Property combo expanded its parent beyond the value column");
            ImGui::End(); ImGui::Render();
        };
        drawCombo(); drawCombo();
        io.AddMousePosEvent(comboHit.x, comboHit.y); drawCombo();
        io.AddMouseButtonEvent(0, true); drawCombo();
        io.AddMouseButtonEvent(0, false); drawCombo(); drawCombo();
        Check(popupVisible, "Property combo no longer opens on a real mouse click");
        io.AddMousePosEvent(optionHit.x, optionHit.y); drawCombo();
        io.AddMouseButtonEvent(0, true); drawCombo();
        io.AddMouseButtonEvent(0, false); drawCombo(); drawCombo();
        Check(selected && !popupVisible, "Property combo selection failed or kept its popup open");
    }
    std::cout << "EDITOR_PROPERTY_COMBO_PASS widths=2 densities=2 mouse=open+select parent_clip=restored id=preserved\n";
    {
        using Vans::EditorAPI::AssetType;
        class ReferenceCatalog final : public Vans::EditorAPI::IAssetEditorAPI
        {
        public:
            std::vector<Vans::EditorAPI::AssetEntry> QueryAssets(Vans::EditorAPI::AssetTypeFilter filter) const override
            {
                Check(filter.type == AssetType::Audio && !filter.includeUnknown, "Inspector reference lost its type filter");
                return entries;
            }
            std::optional<Vans::EditorAPI::AssetEntry> ResolveAssetPath(const std::filesystem::path&) const override
            { return {}; }
            std::shared_ptr<const Vans::EditorAPI::ProjectDirectorySnapshot> GetProjectDirectorySnapshot(
                const std::filesystem::path&) override { return {}; }
            Vans::EditorAPI::AssetGuidResolution ResolveAssetGuid(const std::string& guid) const override
            {
                for (const auto& entry : entries)
                    if (entry.guid == guid)
                    {
                        Vans::EditorAPI::AssetGuidResolution result;
                        result.found = true;
                        result.asset = entry;
                        return result;
                    }
                return {};
            }
            const std::vector<Vans::EditorAPI::AssetEntry> entries{
                {"50f32af0-1302-4877-9333-6c48d80282ef", "Other.wav", "Assets/Other.wav", AssetType::Audio},
                {"2e117b06-61a2-4a0b-8c25-afc48be4396a", std::string(180, 'W') + ".wav",
                    "Assets/FolderOnly/Long.wav", AssetType::Audio}};
        } catalog;
        const Vans::ObjectReferenceSlotDescriptor slot = Vans::VansEditorPropertyDescriptorRegistry::ProjectAssetReferenceSlot(AssetType::Audio);
        auto reference = Vans::VansSerializedValue::Object({{"guid", Vans::VansSerializedValue::String("")}});
        std::string search = "old search";
        ImVec2 comboHit, clearHit, optionHit;
        ImRect comboRect;
        bool visible = false;
        int changes = 0;
        const auto drawReference = [&]()
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 252.0f, 20.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(248.0f, 325.0f), ImGuiCond_Always);
            ImGui::Begin("InspectorReferenceContract", nullptr, ImGuiWindowFlags_NoSavedSettings);
            auto* parent = ImGui::GetCurrentWindow();
            changes += InspectorControls::DrawSerializedAssetReference(&catalog, "Source", reference,
                "/entities/0/components/0/data/source", slot, search) ? 1 : 0;
            Check(ImGui::GetCurrentWindow() == parent, "Inspector asset combo leaked its popup");
            auto* popup = GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window;
            visible = popup && !popup->Hidden;
            if (visible)
            {
                Check(popup->Viewport == parent->Viewport && popup->Size.x <= comboRect.GetWidth() + 1.0f &&
                    popup->Pos.x + popup->Size.x <= io.DisplaySize.x,
                    "A long asset name expanded the reference popup beyond its host");
                const float row = ImGui::GetTextLineHeightWithSpacing();
                clearHit = ImVec2(popup->Pos.x + 25.0f, popup->Pos.y + ImGui::GetStyle().WindowPadding.y +
                    ImGui::GetFrameHeightWithSpacing() + row * 0.4f);
                optionHit = ImVec2(clearHit.x, clearHit.y + row);
            }
            else if (!popup)
            {
                comboRect = GImGui->LastItemData.Rect;
                comboHit = comboRect.GetCenter();
            }
            ImGui::End();
            ImGui::Render();
        };
        const auto click = [&](ImVec2 point)
        {
            io.AddMousePosEvent(point.x, point.y); drawReference();
            io.AddMouseButtonEvent(0, true); drawReference();
            io.AddMouseButtonEvent(0, false); drawReference(); drawReference(); drawReference();
        };
        drawReference(); drawReference();
        click(comboHit);
        Check(visible && search.empty() && changes == 0, "Opening an asset reference reused stale search or edited it");
        io.AddInputCharactersUTF8("folderonly");
        drawReference(); drawReference();
        Check(search == "folderonly", "Asset filter lost keyboard focus");
        click(optionHit);
        Check(changes == 1 && !visible &&
            Vans::ReadObjectReferenceSlotHandle(reference, slot).guid == catalog.entries.back().guid,
            "Selecting a path-filtered asset failed or selected an unrelated asset");
        click(comboHit);
        Check(visible && search.empty(), "Asset reference search was not reset on reopening");
        click(clearHit);
        Check(changes == 2 && !visible && Vans::ReadObjectReferenceSlotHandle(reference, slot).guid.empty(),
            "Clearing an asset reference failed");
    }
    std::cout << "EDITOR_ASSET_REFERENCE_PICKER_PASS long_name=bounded path_search=1 select=1 clear=1 search_reset=1\n";
    // Native menu labels continue to own IDs; translated captions only size and draw the text.
    bool menuOpen = false; int menuActions = 0, disabledActions = 0;
    ImVec2 menuHit, actionHit, disabledHit;
    const auto drawCaptionMenu = [&]()
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20,20), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(700,300), ImGuiCond_Always);
        ImGui::Begin("EditorCaptionMenuContract", nullptr, ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoSavedSettings);
        if (ImGui::BeginMenuBar())
        {
            const ImGuiID expectedMenu = ImGui::GetID("OriginalFile");
            menuOpen = VansEditorWidgets::BeginMenu("OriginalFile", u8"文件");
            if (!menuOpen)
            {
                Check(GImGui->LastItemData.ID == expectedMenu, "Menu caption changed its native menu identity");
                menuHit = GImGui->LastItemData.Rect.GetCenter();
            }
            else
            {
                const auto original = ImGui::GetID("OriginalSave");
                if (VansEditorWidgets::MenuItem("OriginalSave", u8"保存当前动画事件", "Ctrl+S", false, true, VansEditorIcon::Save)) ++menuActions;
                Check(GImGui->LastItemData.ID == original, "Menu item caption changed its original command identity");
                actionHit = GImGui->LastItemData.Rect.GetCenter();
                if (VansEditorWidgets::MenuItem("OriginalUnavailable", u8"当前不可用", nullptr, false, false, VansEditorIcon::Undo)) ++disabledActions;
                disabledHit = GImGui->LastItemData.Rect.GetCenter();
                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }
        ImGui::End(); ImGui::Render();
    };
    const auto clickMenu = [&](ImVec2 hit)
    {
        io.AddMousePosEvent(hit.x,hit.y); drawCaptionMenu();
        io.AddMouseButtonEvent(0,true); drawCaptionMenu();
        io.AddMouseButtonEvent(0,false); drawCaptionMenu(); drawCaptionMenu();
    };
    drawCaptionMenu(); drawCaptionMenu();
    clickMenu(menuHit);
    Check(menuOpen, "Translated native menu did not open on mouse activation");
    clickMenu(disabledHit);
    Check(menuOpen && disabledActions == 0 && menuActions == 0, "Translated disabled menu command became active");
    clickMenu(actionHit);
    Check(menuActions == 1 && !menuOpen, "Translated menu action did not execute once and close its popup");
    clickMenu(menuHit);
    Check(menuOpen, "Translated menu did not reopen");
    io.AddKeyEvent(ImGuiKey_Escape,true); drawCaptionMenu();
    io.AddKeyEvent(ImGuiKey_Escape,false); drawCaptionMenu(); drawCaptionMenu();
    Check(!menuOpen && menuActions == 1, "Translated menu lost native Escape dismissal");
    std::cout << "EDITOR_MENU_CAPTION_PASS native_ids=preserved mouse=open+disabled+execute keyboard=escape commands=1\n";
    ImGuiID captionControl = 0;
    auto* captionCallback = GImGui->WindowDisplayNameFn;
    for (bool localized : {false, true})
    {
        GImGui->WindowDisplayNameFn = localized ? captionCallback : nullptr;
        ImGui::NewFrame(); ImGui::Begin("Inspector");
        auto* window = ImGui::GetCurrentWindow();
        Check(window->ID == ImHashStr("Inspector"), "Localized caption changed the persisted window ID");
        if (!localized) captionControl = ImGui::GetID("Name");
        else Check(ImGui::GetID("Name") == captionControl, "Localized caption changed child control IDs");
        ImGuiTabItem tab; tab.Window = window;
        Check(std::strcmp(ImGui::TabBarGetTabName(nullptr, &tab), localized ? u8"属性" : "Inspector") == 0,
            "Dock tab did not use its presentation caption");
        ImGui::End(); ImGui::Render();
    }
    Check(std::strstr(ImGui::SaveIniSettingsToMemory(), "[Window][Inspector]") != nullptr,
        "Localized caption changed the saved layout window name");
    ImGui::NewFrame();
    ImGui::Begin("Previous asset###DocumentCaptionContract");
    ImGuiWindow* previousDocumentWindow = ImGui::GetCurrentWindow();
    ImGui::End();
    ImGui::Render();
    ImGui::NewFrame();
    constexpr const char* liveCaption = "Current asset *###DocumentCaptionContract";
    ImGui::Begin(liveCaption);
    auto* current = ImGui::GetCurrentWindow();
    Check(current == previousDocumentWindow &&
        std::strcmp(ImGui::GetWindowDisplayName(current, liveCaption), liveCaption) == 0,
        "Floating window presentation did not use the currently submitted document caption");
    ImGui::End();
    ImGui::Render();
    std::cout << "EDITOR_DOCUMENT_CAPTION_PASS dynamic_title=live identity=stable\n";
    bool enabled=true; bool opened=true; bool changed=false;
    ImVec2 checkbox; ImGuiID headerId=0;
    // 真实鼠标按下/释放确保 enabled 命中不会同时折叠组件。
    const auto drawHeader = [&]()
    {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(20,20),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(500,300),ImGuiCond_Always);
        ImGui::Begin("EditorComponentHeader",nullptr,ImGuiWindowFlags_NoSavedSettings);
        headerId=ImGui::GetID("Light");
        const float availableWidth=ImGui::GetContentRegionAvail().x;
        const auto result=VansEditorWidgets::ComponentHeader("Light",enabled);
        const auto origin=GImGui->LastItemData.Rect.Min;
        checkbox=ImVec2(origin.x+availableWidth-ImGui::GetFrameHeight()*1.9f,
            origin.y+ImGui::GetFrameHeight()*0.5f);
        changed=result.enabledChanged; opened=result.open;
        Check(GImGui->LastItemData.ID==headerId,"Component header lost item identity");
        ImGui::End(); ImGui::Render();
    };
    drawHeader(); drawHeader();
    io.AddMousePosEvent(checkbox.x,checkbox.y); drawHeader();
    io.AddMouseButtonEvent(0,true); drawHeader();
    io.AddMouseButtonEvent(0,false); drawHeader();
    Check(!enabled && changed && opened,"Component enable click toggled foldout or missed the checkbox");
    float value=1.0f;
    for(float width:{280.0f,560.0f})
    {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(20,20),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(width,400),ImGuiCond_Always);
        ImGui::Begin("EditorPropertyContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
        const ImVec2 before=ImGui::GetCursorScreenPos();
        VansEditorWidgets::BeginProperty("Property");
        const ImVec2 after=ImGui::GetCursorScreenPos();
        ImGui::DragFloat("##value",&value);
        Check(GImGui->LastItemData.ID==ImGui::GetID("##value"),"Property wrapper changed value identity");
        Check(width<320 ? after.y>before.y : after.x>before.x,"Property width did not select stacked/two-column layout");
        Check(GImGui->LastItemData.Rect.Max.x<=ImGui::GetWindowPos().x+ImGui::GetWindowWidth(),"Property value overflowed its window");
		const ImGuiID labeledId = ImGui::GetID("Existing label");
		VansEditorWidgets::PropertyRow("Existing label", [&] { return ImGui::DragFloat("Existing label", &value); });
		Check(GImGui->LastItemData.ID == labeledId, "Property row changed original native control identity");
		Check(ImGui::GetCurrentWindow()->DC.CursorMaxPos.x <= ImGui::GetWindowPos().x + width,
			"Hidden property label enlarged horizontal content");
		const ImGuiID bodyId = ImGui::GetID("Existing body field");
		auto* storage = ImGui::GetStateStorage();
		VansEditorWidgets::VansScrollableBody body("PropertyScroll", ImGui::GetFrameHeightWithSpacing());
		Check(ImGui::GetID("Existing body field") == bodyId && ImGui::GetStateStorage() == storage,
			"Property scrolling changed control IDs or foldout storage");
		for (int row = 0; row < 30; ++row) ImGui::Text("Property %d", row);
		body.Close();
		ImGui::Button("Persistent action");
		Check(ImGui::GetItemRectMax().y < ImGui::GetWindowPos().y + ImGui::GetWindowHeight(),
			"Property content pushed persistent action outside its window");
        ImGui::End(); ImGui::Render();
    }
    float vectorValues[3] = {1.0f, 2.0f, 3.0f};
    ImVec2 axisHit; ImGuiID axisId = 0;
    const auto drawVector = [&]()
    {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(20,20),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(200,400),ImGuiCond_Always);
        ImGui::Begin("EditorVectorContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
        const ImVec2 origin=ImGui::GetCursorScreenPos();
        axisHit=ImVec2(origin.x+80,origin.y+ImGui::GetFrameHeight()*0.5f);
        ImGui::PushID("##vector"); ImGui::PushID(0); axisId=ImGui::GetID(""); ImGui::PopID(); ImGui::PopID();
        ImGui::SetNextItemWidth(-1);
        VansEditorWidgets::VectorProperty("##vector",vectorValues,3,0.01f);
        Check(ImGui::GetItemRectSize().y>ImGui::GetFrameHeight()*2,
            "Narrow vector fields did not stack their axes");
        ImGui::End(); ImGui::Render();
    };
    drawVector(); drawVector();
    io.AddMousePosEvent(axisHit.x,axisHit.y); drawVector();
    io.AddMouseButtonEvent(0,true); drawVector();
    Check(GImGui->ActiveId==axisId,"Stacked vector changed the original native axis ID");
    io.AddMouseButtonEvent(0,false); drawVector();
    Check(vectorValues[0]==1.0f && vectorValues[1]==2.0f && vectorValues[2]==3.0f,
        "Vector presentation mutated idle values");
    ImGui::NewFrame(); ImGui::SetNextWindowSize(ImVec2(280,400),ImGuiCond_Always);
    ImGui::Begin("EditorVectorContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
    VansEditorWidgets::VectorProperty("##vector",vectorValues,3,0.01f);
    Check(ImGui::GetItemRectSize().y <= ImGui::GetFrameHeight()+1.0f,
        "Vector value column stacked despite enough space for all three axes");
    ImGui::End(); ImGui::Render();
    // 在真实滚动子区编辑文本，验证去框后的鼠标焦点和原生 Esc 回退。
    char text[64]="unchanged";
    ImVec2 textHit; ImGuiID textId=0; ImGuiWindow* textWindow=nullptr;
    const auto drawText=[&]()
    {
        ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(20,20),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(400,300),ImGuiCond_Always);
        ImGui::Begin("EditorFocusContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
        textId=ImGui::GetID("##EditableText");
        VansEditorWidgets::VansScrollableBody body("FocusBody",ImGui::GetFrameHeightWithSpacing());
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##EditableText",text,sizeof(text));
        textWindow=ImGui::GetCurrentWindow();
        textHit=ImVec2(ImGui::GetItemRectMin().x+40,ImGui::GetItemRectMin().y+ImGui::GetFrameHeight()*0.5f);
        body.Close(); ImGui::Button("Focus footer");
        ImGui::End(); ImGui::Render();
    };
    const auto hasFocusOutline=[&]()
    {
        const auto color=ImGui::GetColorU32(VansEditorTheme::Color(VansEditorColor::Accent));
        for(const auto& vertex:textWindow->DrawList->VtxBuffer)
            if(vertex.col==color) return true;
        return false;
    };
    drawText();drawText();
    Check(!hasFocusOutline(),"Idle field drew an active focus outline");
    io.AddMousePosEvent(textHit.x,textHit.y);drawText();
    io.AddMouseButtonEvent(0,true);drawText();
    io.AddMouseButtonEvent(0,false);drawText();
    Check(GImGui->ActiveId==textId && hasFocusOutline(),"Mouse editing lost identity or visible focus in a scroll body");
    io.AddInputCharactersUTF8("edited");drawText();
    Check(std::string(text)!="unchanged","Native text editing stopped accepting characters");
    io.AddKeyEvent(ImGuiKey_Escape,true);drawText();
    io.AddKeyEvent(ImGuiKey_Escape,false);drawText();
    Check(std::string(text)=="unchanged","Input presentation changed native Escape rollback");
    ImVec2 historyHit;ImGuiID historyId=0;bool historyClicked=false;
    const auto drawHistory=[&](bool disabled)
    {
        ImGui::NewFrame();ImGui::SetNextWindowPos(ImVec2(20,20),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(400,300),ImGuiCond_Always);
        ImGui::Begin("EditorHistoryCaptionContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
        historyId=ImGui::GetID("Undo Rig Edit");
        ImGui::BeginDisabled(disabled);
        historyClicked=VansEditorWidgets::HistoryButton("Undo Rig Edit","Undo");
        Check(GImGui->LastItemData.ID==historyId,"Compact history caption changed the original command ID");
        historyHit=ImVec2(ImGui::GetItemRectMin().x+10,ImGui::GetItemRectMin().y+ImGui::GetFrameHeight()*0.5f);
        ImGui::EndDisabled();ImGui::End();ImGui::Render();
    };
    drawHistory(false);drawHistory(false);
    io.AddMousePosEvent(historyHit.x,historyHit.y);drawHistory(false);
    io.AddMouseButtonEvent(0,true);drawHistory(false);
    io.AddMouseButtonEvent(0,false);drawHistory(false);
    Check(historyClicked,"Compact history caption lost native button activation");
    io.AddMouseButtonEvent(0,true);drawHistory(true);
    io.AddMouseButtonEvent(0,false);drawHistory(true);
    Check(!historyClicked,"Disabled history action became executable");
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(640,360),ImGuiCond_Always);
    ImGui::Begin("EditorColumnFlowContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
    Check(ImGui::BeginTable("Columns",2,ImGuiTableFlags_SizingStretchSame),"Column flow table did not open");
    ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
    ImGui::Button("Wide input",ImVec2(260,0));const auto wide=ImGui::GetItemRectMin();
    VansEditorWidgets::SameLineIfFits(80);ImGui::Button("Port",ImVec2(80,0));
    Check(ImGui::GetItemRectMin().y>wide.y && ImGui::GetItemRectMax().x<=ImGui::GetCurrentWindow()->WorkRect.Max.x,
        "Port action wrapped against the whole window instead of its table column");
    ImGui::Button("Short",ImVec2(70,0));const auto shortButton=ImGui::GetItemRectMin();
    VansEditorWidgets::SameLineIfFits(80);ImGui::Button("Fits",ImVec2(80,0));
    Check(ImGui::GetItemRectMin().y==shortButton.y,"Column flow wrapped a fitting action unnecessarily");
    ImGui::EndTable();ImGui::End();ImGui::Render();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(1280,360),ImGuiCond_Always);
    ImGui::Begin("EditorColumnPropertyContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
    Check(ImGui::BeginTable("Columns",2,ImGuiTableFlags_SizingStretchSame),"Column property table did not open");
    ImGui::TableNextRow();ImGui::TableSetColumnIndex(1);
    const auto fieldOrigin=ImGui::GetCursorScreenPos();
    const float fieldRight=fieldOrigin.x+ImGui::GetContentRegionAvail().x;
    char fieldValue[64]="Existing value";
    const ImGuiID fieldId=ImGui::GetID("Value");
    VansEditorWidgets::PropertyRow("Value",[&]{return ImGui::InputText("Value",fieldValue,sizeof(fieldValue));});
    Check(GImGui->LastItemData.ID==fieldId && ImGui::GetItemRectMin().x>=fieldOrigin.x &&
        ImGui::GetItemRectMin().x<fieldRight-100 && ImGui::GetCurrentWindow()->DC.CursorMaxPos.x<=fieldRight+1,
        "Property value was shifted outside its table column or lost its original ID");
    ImGui::EndTable();ImGui::End();ImGui::Render();
    ImGui::NewFrame();
    ImGui::Begin("EditorPanelIdentityContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
    ImGui::BeginChild("OriginalPanel",ImVec2(150,100));
    const VansEditorWidgets::VansPanelIdentity originalIdentity;
    const ImGuiID originalPropertyId=ImGui::GetID("NodeProperty");
    ImGui::GetStateStorage()->SetInt(originalPropertyId,81);
    ImGui::EndChild();
    ImGui::SameLine();ImGui::BeginChild("MovedPanel",ImVec2(150,100));
    const ImGuiID movedPropertyId=ImGui::GetID("NodeProperty");
    auto* movedStorage=ImGui::GetStateStorage();
    {
        VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
        Check(ImGui::GetID("NodeProperty")==originalPropertyId &&
            ImGui::GetStateStorage()->GetInt(originalPropertyId)==81,
            "Moving graph properties lost input identity or foldout state");
    }
    Check(ImGui::GetID("NodeProperty")==movedPropertyId && ImGui::GetStateStorage()==movedStorage,
        "Graph property identity leaked into the next panel");
    ImGui::EndChild();ImGui::End();ImGui::Render();
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(640,480));
    ImGui::Begin("EditorPcgIdentityContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
    for(const char* oldTable:{"PlantLayers","SplineEditor"})
    {
        Check(ImGui::BeginTable(oldTable,2),"PCG identity fixture table did not open");
        ImGui::TableNextRow();ImGui::TableNextColumn();
        const ImGuiID oldField=ImGui::GetID("Field");
        ImGui::GetStateStorage()->SetInt(oldField,37);
        ImGui::EndTable();
        ImGui::PushID(oldTable);
        const VansEditorWidgets::VansPanelIdentity originalPanel;
        Check(ImGui::GetID("Field")==oldField,"PCG table migration changed its command seed");
        ImGui::Begin("EditorPcgCompanionContract",nullptr,ImGuiWindowFlags_NoSavedSettings);
        const auto companionId=ImGui::GetID("Field");auto* companionStorage=ImGui::GetStateStorage();
        {
            VansEditorWidgets::VansPanelIdentityScope identity(originalPanel);
            VansEditorWidgets::VansScrollableBody body("##pcg-contract-body",0);
            Check(ImGui::GetID("Field")==oldField && ImGui::GetStateStorage()->GetInt(oldField)==37,
                "Cross-window PCG properties lost native IDs or foldout storage");
            body.Close();
        }
        Check(ImGui::GetID("Field")==companionId && ImGui::GetStateStorage()==companionStorage,
            "PCG companion identity leaked into its host window");
        ImGui::End();ImGui::PopID();
    }
    ImGui::End();ImGui::Render();
    ImGui::NewFrame();
    ImGui::Begin("EditorDockHostContract");
    const ImGuiID dock=ImHashStr("EditorInitialDockContract");
    Check(VansEditorWorkspaces::BuildDockLayout(dock, ImVec2(1280, 900)), "Editor did not build the initial dock layout");
    auto* node=ImGui::DockBuilderGetNode(dock);
    Check(node && node->IsSplitNode(),"Editor did not construct initial workspace");
    const auto dockId=[](const char* name) {
        if(const auto* window=ImGui::FindWindowByName(name)) return window->DockId;
        const auto* settings=ImGui::FindWindowSettingsByID(ImHashStr(name));
        return settings?settings->DockId:ImGuiID(0);
    };
    Check(dockId("PCG Properties")!=0 && dockId("PCG Properties")==dockId("Inspector") &&
        dockId("PCG Workbench")!=0 && dockId("PCG Workbench")==dockId("Project"),
        "PCG companion panels were not assigned to the existing right and bottom regions");
    for (const char* name : {"###AnimGraphEditor", "Timeline Editor"})
    {
        const auto* settings = ImGui::FindWindowSettingsByID(ImHashStr(name));
        Check(!settings || settings->DockId == 0, "Three-column document was nested inside the default Scene column");
    }
    auto* userDock = node;
    while (userDock->IsSplitNode()) userDock = userDock->ChildNodes[0];
    ImGui::DockBuilderDockWindow("###AnimGraphEditor", userDock->ID);
    const ImGuiID userDockId = ImGui::FindWindowSettingsByID(ImHashStr("###AnimGraphEditor"))->DockId;
    const auto first=node->ChildNodes[0]->ID;
    Check(!VansEditorWorkspaces::BuildDockLayout(dock, ImVec2(1920, 1080)), "Editor rebuilt a user layout without an explicit request");
    Check(ImGui::DockBuilderGetNode(dock)->ChildNodes[0]->ID==first,"Editor overwrote an existing Dock layout");
    Check(ImGui::FindWindowSettingsByID(ImHashStr("###AnimGraphEditor"))->DockId == userDockId,
        "Ordinary frames discarded the user's explicit AnimGraph docking");
    Check(VansEditorWorkspaces::BuildDockLayout(dock, ImVec2(1920, 1080), VansEditorWorkspace::Scene, true), "Editor ignored explicit layout restoration");
    Check(std::abs(ImGui::DockBuilderGetNode(dock)->Size.x-1920.0f)<1.0f, "Restored layout retained stale dimensions");
    Check(ImGui::FindWindowSettingsByID(ImHashStr("###AnimGraphEditor"))->DockId == 0,
        "Explicit default restoration kept AnimGraph nested inside the old Scene layout");
    Check(VansEditorWorkspaces::BuildDockLayout(dock, ImVec2(1920, 1080), VansEditorWorkspace::Graph, true),
        "Graph workspace defaults did not build");
    Check(!ImGui::DockBuilderGetNode(dock)->IsSplitNode(),
        "Graph's existing multi-column document was nested inside Scene sidebars");
    for (const char* document : {"###GameplayActionEditor", "###AnimGraphEditor"})
        Check(ImGui::FindWindowSettingsByID(ImHashStr(document))->DockId == dock,
            "An actual graph authoring document was omitted from the Graph workspace");
    std::cout << "EDITOR_GRAPH_WORKSPACE_DOCUMENT_PASS gaf=full_workspace animgraph=full_workspace scene_layout=separate\n";
    for(const auto workspace : {VansEditorWorkspace::Terrain,VansEditorWorkspace::Animation})
    {
        Check(VansEditorWorkspaces::BuildDockLayout(dock,ImVec2(1920,1080),workspace,true),
            "Specialized authoring workspace failed to restore defaults");
        const auto region=[&](const char* name) { return ImGui::DockBuilderGetNode(
            ImGui::FindWindowSettingsByID(ImHashStr(name))->DockId); };
        const bool terrain=workspace==VansEditorWorkspace::Terrain;
        auto* left=region(terrain?"Terrain":"Skeleton Debug");
        auto* resources=region(terrain?"PCG":"Project");
        auto* right=region(terrain?"PCG Properties":"Timeline Properties");
        auto* bottom=region(terrain?"PCG Workbench":"Timeline Editor");
        Check(left!=resources && right!=bottom && bottom==region("Profiler"),
            "Workspace nested authoring resources or properties inside a competing tab group");
        const auto& metrics=VansEditorTheme::Metrics();
        Check(std::abs(left->Size.x/1920-(terrain?metrics.terrainLayout.leftRatio:metrics.animationLayout.leftRatio))<.005f &&
            std::abs(right->Size.x/1920-(terrain?metrics.terrainLayout.rightRatio:metrics.animationLayout.rightRatio))<.005f,
            "Workspace side regions inherited Scene proportions");
    }
    ImGui::End(); ImGui::Render();
    VansEditorWindowCatalog workspaceWindows;
    *workspaceWindows.OpenState(VansEditorWindowId::Console) = true;
    VansEditorWorkspaces workspaces;
    workspaces.Initialize(nullptr, workspaceWindows);
    const ImGuiID workspaceDock = ImHashStr("EditorWorkspaceLayoutSwitchContract");
    bool graphDocumentsOpen = false;
    bool focusDebuggerOnce = false;
    const auto drawWorkspace = [&](ImVec2 dockSize = ImVec2(1280, 820), bool minimized = false) {
        workspaces.ApplyPending(workspaceWindows);
        ImGui::NewFrame();
        auto* viewport = ImGui::GetMainViewport();
        // 主宿主的最小化由 Shell 传入 KeepAliveOnly；不能只模拟独立平台窗的 viewport 标志。
        viewport->Flags &= ~ImGuiViewportFlags_IsMinimized;
        ImGui::SetNextWindowSize(ImVec2(dockSize.x + 40, dockSize.y + 80), ImGuiCond_Always);
        ImGui::Begin("EditorWorkspaceSwitchContractHost");
        workspaces.DrawDockSpace(workspaceDock, dockSize,
            minimized ? ImGuiDockNodeFlags_KeepAliveOnly : ImGuiDockNodeFlags_None);
        for (const char* name : {"Scene", "Inspector", "Hierarchy", "Asset Folders", "Project", "Console"})
        {
            ImGui::Begin(name);
            ImGui::End();
        }
        if (workspaces.Active() == VansEditorWorkspace::RenderDiagnostics)
        {
            ImGui::Begin(VansEditorWorkspaces::DiagnosticToolsWindow);
            ImGui::End();
            ImGui::Begin(VansEditorWorkspaces::DiagnosticResourcesWindow);
            ImGui::End();
        }
        if (workspaceWindows.IsOpen(VansEditorWindowId::RenderDebug))
        {
            ImGui::Begin("Render Debug");
            ImGui::End();
        }
        if (workspaceWindows.IsOpen(VansEditorWindowId::Profiler))
        {
            ImGui::Begin("Profiler");
            ImGui::End();
        }
        if (graphDocumentsOpen)
        {
            if (focusDebuggerOnce)
            {
                ImGui::SetWindowFocus("GAF Debugger");
                focusDebuggerOnce = false;
            }
            for (const char* name : {"###GameplayActionEditor", "###AnimGraphEditor", "GAF Debugger"})
            {
                ImGui::Begin(name);
                ImGui::End();
            }
        }
        ImGui::End();
        ImGui::Render();
        workspaces.FinishFrame(workspaceWindows);
    };
    drawWorkspace();
    const auto sceneProjectDock = dockId("Project");
    Check(dockId("Console") == sceneProjectDock, "Scene workspace lost the shared bottom dock");
    ImGui::DockBuilderDockWindow("Console", dockId("Inspector"));
    const auto sceneCustomInspectorDock = dockId("Inspector");
    *workspaceWindows.OpenState(VansEditorWindowId::AIDebug) = true;

    workspaces.Request({VansEditorWorkspace::RenderDiagnostics});
    drawWorkspace();
    Check(dockId(VansEditorWorkspaces::DiagnosticToolsWindow) == dockId("Hierarchy") &&
        dockId(VansEditorWorkspaces::DiagnosticResourcesWindow) == dockId("Inspector") &&
        dockId(VansEditorWorkspaces::DiagnosticResourcesWindow) != dockId(VansEditorWorkspaces::DiagnosticToolsWindow),
        "Diagnostics navigation and resource inspection did not occupy their own sidebar docks");
    drawWorkspace();
    drawWorkspace();
    Check(ImGui::FindWindowByName(VansEditorWorkspaces::DiagnosticToolsWindow)->DockTabIsVisible &&
        ImGui::FindWindowByName(VansEditorWorkspaces::DiagnosticResourcesWindow)->DockTabIsVisible,
        "New diagnostics workspace did not select its sidebar tabs");
	for (const char* name : {"Shadow Debugger", "GI Inspector", "HiZ Occlusion Culling"})
		Check(dockId(name) == dockId("Render Debug"), "Diagnostics tool missed the workspace's central dock");
	workspaceWindows.OpenAndRequestFocus(VansEditorWindowId::GI);
	const char* focusTarget = workspaceWindows.TakeRequestedFocus();
	Check(workspaceWindows.IsOpen(VansEditorWindowId::GI) && focusTarget &&
		std::string_view(focusTarget) == "GI Inspector" && !workspaceWindows.TakeRequestedFocus(),
		"Opening a diagnostic tool failed to queue its stable focus ID once");
    Check(workspaces.Active() == VansEditorWorkspace::RenderDiagnostics &&
        workspaceWindows.IsOpen(VansEditorWindowId::RenderDebug) &&
        !workspaceWindows.IsOpen(VansEditorWindowId::AIDebug) &&
        dockId("Render Debug") == dockId("Scene") &&
        dockId("Console") != dockId("Project") && dockId("Console") != dockId("Render Debug"),
        "Diagnostics workspace did not apply its own tool states and independent console dock");
#if VANS_PROFILER_ENABLED
    Check(workspaceWindows.IsOpen(VansEditorWindowId::Profiler) && dockId("Profiler") != 0 &&
        dockId("Profiler") != dockId("Project") && dockId("Profiler") != dockId("Console") &&
        dockId("Profiler") != dockId("Render Debug"),
        "Diagnostics preset did not open the Profiler in an independent panel");
    drawWorkspace();
    const auto dockShare = [&](const char* name, bool horizontal) {
        const auto* panel = ImGui::DockBuilderGetNode(dockId(name));
        const auto* root = ImGui::DockBuilderGetNode(workspaceDock);
        return horizontal ? panel->Size.x / root->Size.x : panel->Size.y / root->Size.y;
    };
    const float inspectorShare = dockShare("Inspector", true);
    const float profilerShare = dockShare("Profiler", false);
    const auto* renderDock = ImGui::DockBuilderGetNode(dockId("Render Debug"));
    const auto* resourceDock = ImGui::DockBuilderGetNode(dockId("Inspector"));
    const auto* profileDock = ImGui::DockBuilderGetNode(dockId("Profiler"));
    Check(std::abs(renderDock->Pos.x - profileDock->Pos.x) < 1.0f &&
        std::abs(resourceDock->Pos.x + resourceDock->Size.x - (profileDock->Pos.x + profileDock->Size.x)) < 1.0f &&
        std::abs(renderDock->Size.y - resourceDock->Size.y) < 1.0f && resourceDock->Pos.y < profileDock->Pos.y,
        "B06 default Profiler did not span the bottom of the preview and resource columns");
    const ImVec2 compactDockSize(820, 490);
    drawWorkspace(compactDockSize);
    drawWorkspace(compactDockSize);
    Check(std::abs(dockShare("Inspector", true) - inspectorShare) < 0.015f &&
        std::abs(dockShare("Profiler", false) - profilerShare) < 0.015f &&
        dockShare("Render Debug", false) > 0.58f,
        "Shrinking diagnostics let fixed-pixel panels displace the live buffer grid");
    drawWorkspace();
    drawWorkspace();
    Check(std::abs(dockShare("Inspector", true) - inspectorShare) < 0.015f &&
        std::abs(dockShare("Profiler", false) - profilerShare) < 0.015f,
        "Growing diagnostics changed the user's original panel proportions");
#endif
    ImGui::DockBuilderDockWindow("Console", dockId("Inspector"));
    ImGui::SetWindowFocus("Inspector");
    drawWorkspace();
    drawWorkspace();
    *workspaceWindows.OpenState(VansEditorWindowId::RenderDebug) = false;

    workspaces.Request({VansEditorWorkspace::Scene});
    drawWorkspace();
    Check(workspaceWindows.IsOpen(VansEditorWindowId::AIDebug) &&
        !workspaceWindows.IsOpen(VansEditorWindowId::RenderDebug) && dockId("Console") == sceneCustomInspectorDock &&
        dockId("Console") != dockId("Project"),
        "Returning to Scene lost the user's console dock or window visibility");

    ImGui::SetWindowFocus("Hierarchy");
    workspaces.Request({VansEditorWorkspace::RenderDiagnostics});
    drawWorkspace();
    Check(!workspaceWindows.IsOpen(VansEditorWindowId::RenderDebug) && dockId("Console") == dockId("Inspector") &&
        dockId(VansEditorWorkspaces::DiagnosticToolsWindow) == dockId("Hierarchy") &&
        dockId(VansEditorWorkspaces::DiagnosticResourcesWindow) == dockId("Inspector"),
        "Diagnostics workspace did not retain its own changes or sidebars");
    drawWorkspace();
    drawWorkspace();
    drawWorkspace();
    Check(ImGui::FindWindowByName(VansEditorWorkspaces::DiagnosticToolsWindow)->DockTabIsVisible &&
        ImGui::FindWindowByName("Inspector")->DockTabIsVisible,
        "Diagnostics workspace did not restore its chosen tabs independently of Scene focus");
    workspaces.Request({std::nullopt, true});
    drawWorkspace();
    Check(workspaceWindows.IsOpen(VansEditorWindowId::RenderDebug) && dockId("Console") != dockId("Inspector"),
        "Restoring the diagnostics preset did not reset its own layout");

    workspaces.Request({VansEditorWorkspace::Scene});
    drawWorkspace();
    Check(workspaceWindows.IsOpen(VansEditorWindowId::AIDebug) && dockId("Console") == sceneCustomInspectorDock,
        "Restoring diagnostics changed the other profile");
    // 使用真实 DockSpace 的最终几何，覆盖全部预设的缩小/放大往返，不能只验诊断工作区。
    for (unsigned index = 0; index < static_cast<unsigned>(VansEditorWorkspace::Count); ++index)
    {
        const auto preset = static_cast<VansEditorWorkspace>(index);
        workspaces.Request({preset, true});
        const ImVec2 fullSize(2560, 1329), compactSize(1280, 789);
        drawWorkspace(fullSize); drawWorkspace(fullSize);
        const auto share = [&](const char* name, bool horizontal) {
            const auto* panel = ImGui::DockBuilderGetNode(dockId(name));
            const auto* root = ImGui::DockBuilderGetNode(workspaceDock);
            Check(panel && root, "Workspace resize lost a required dock");
            return horizontal ? panel->Size.x / root->Size.x : panel->Size.y / root->Size.y;
        };
        const float left = share("Hierarchy", true), right = share("Inspector", true);
        const float bottom = share("Project", false);
        drawWorkspace(compactSize); drawWorkspace(compactSize);
        Check(std::abs(share("Hierarchy", true) - left) < .015f &&
            std::abs(share("Inspector", true) - right) < .015f &&
            std::abs(share("Project", false) - bottom) < .015f && share("Scene", true) > .45f,
            (std::string("Shrinking workspace displaced its main view: ") + VansEditorWorkspaces::Label(preset)).c_str());
        drawWorkspace(fullSize); drawWorkspace(fullSize);
        Check(std::abs(share("Hierarchy", true) - left) < .015f &&
            std::abs(share("Inspector", true) - right) < .015f &&
            std::abs(share("Project", false) - bottom) < .015f,
            (std::string("Growing workspace changed its original split proportions: ") + VansEditorWorkspaces::Label(preset)).c_str());
        drawWorkspace(ImVec2(64, 1), true); drawWorkspace(ImVec2(64, 1), true);
        // 真实恢复还会出现平台已非最小化、宿主仍只有 1 像素的过渡帧。
        drawWorkspace(ImVec2(fullSize.x, 1)); drawWorkspace(ImVec2(0, 0));
        drawWorkspace(fullSize); drawWorkspace(fullSize);
        Check(std::abs(share("Hierarchy", true) - left) < .015f &&
            std::abs(share("Inspector", true) - right) < .015f &&
            std::abs(share("Project", false) - bottom) < .015f,
            (std::string("Minimize/restore changed workspace split proportions: ") + VansEditorWorkspaces::Label(preset)).c_str());
        std::cout << "EDITOR_WORKSPACE_RESIZE_PASS preset=" << index << " full=2560x1329 compact=1280x789 roundtrip=preserved minimize=preserved\n";
    }
    graphDocumentsOpen = true;
    workspaces.Request({VansEditorWorkspace::Graph, true});
    // 新窗口先完成既有四帧恢复窗口，再模拟用户主动选择，避免与初始恢复相竞争。
    drawWorkspace(); drawWorkspace(); drawWorkspace(); drawWorkspace();
    for (const char* document : {"###GameplayActionEditor", "###AnimGraphEditor", "Project"})
    {
        ImGui::SetWindowFocus(document);
        drawWorkspace(); drawWorkspace();
        Check(ImGui::FindWindowByName(document)->DockTabIsVisible, "Graph tab selection fixture failed");
        workspaces.Request({VansEditorWorkspace::Scene});
        drawWorkspace(); drawWorkspace();
        workspaces.Request({VansEditorWorkspace::Graph});
        focusDebuggerOnce = true;
        drawWorkspace(); drawWorkspace(); drawWorkspace(); drawWorkspace();
        Check(ImGui::FindWindowByName(document)->DockTabIsVisible,
            (std::string("Returning to Graph discarded the selected authoring document/tool tab: ") + document).c_str());
        Check(ImGui::GetCurrentContext()->NavWindow &&
            ImGui::GetCurrentContext()->NavWindow->RootWindow == ImGui::FindWindowByName(document)->RootWindow,
            "Graph's visible tab retained hidden debugger navigation focus");
    }
    std::cout << "EDITOR_GRAPH_WORKSPACE_TAB_PASS selections=3 roundtrip=preserved stale_focus=recovered\n";
    Check(VansEditorAssetIconCatalog::TypeForDisplayName("animationClip")==Vans::EditorAPI::AssetType::AnimationClip &&
        VansEditorAssetIconCatalog::TypeForDisplayName("unknown-extension")==Vans::EditorAPI::AssetType::Unknown,
        "Editor icon lookup changed type or Unknown behavior");
    std::cout << "EDITOR_PRESENTATION_PASS fonts=5+Chinese palette=srgb geometry=sharp+beveled startup=2_tabs+3_widths+4_dpi+long_path focus=mouse+native_escape header=enable+drag_identity history=caption+native_id+disabled properties=stacked+columns dock=preserved icons=typed\n";
}

static void TestGafBreakpointPickerContract()
{
    using namespace Vans;
    using namespace Vans::EditorAPI;
    using namespace VansGraphics;
    const auto previousContext = ImGui::GetCurrentContext();
    const auto releaseContext = [previousContext](ImGuiContext* value)
    {
        ImGui::DestroyContext(value);
        ImGui::SetCurrentContext(previousContext);
    };
    std::unique_ptr<ImGuiContext, decltype(releaseContext)> context(ImGui::CreateContext(), releaseContext);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = ImVec2(4096, 8192);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr; int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    bool* open = VansEditorWindow::WindowOpenState(VansEditorWindowId::GAFDebugger);
    struct RestoreOpen
    {
        bool* value; bool previous;
        ~RestoreOpen() { *value = previous; }
    } restore{open, *open};
    *open = true;
    EngineAPIImpl api;
    VansGAFDebuggerWindow window;
    const auto clear = [&]()
    {
        GAFDebugCommand command; command.kind = GAFDebugCommandKind::ClearBreakpoints;
        Check(api.ControlGAFDebugger(command).success, "GAF breakpoint clear failed");
    };
    bool internalAccepted = false;
    for (int value = static_cast<int>(VansActionError::None); value <= static_cast<int>(VansActionError::Internal); ++value)
    {
        GAFDebugCommand command; command.kind = GAFDebugCommandKind::AddBreakpoint;
        command.breakpoint.kind = GAFDebugBreakpointKind::Error;
        command.breakpoint.expression = VansActionErrorCategoryName(static_cast<VansActionError>(value));
        const auto result = api.ControlGAFDebugger(command);
        std::cout << "EDITOR_GAF_CATEGORY " << command.breakpoint.expression << " accepted=" << result.success << '\n';
        if (value == static_cast<int>(VansActionError::Internal)) internalAccepted = result.success;
        else Check(result.success, "GAF rejected an existing error category");
        clear();
    }
    ImVec2 windowSize(1100, 920);
    // 通过真实 ImGui 导航激活控件，不访问窗口私有字段或替换 API。
    const auto draw = [&](ImGuiID activate = 0, ImGuiWindow* focus = nullptr, bool input = false)
    {
        ImGui::NewFrame();
        if (activate)
        {
            ImGui::FocusWindow(focus);
            GImGui->NavWindow = focus;
            GImGui->NavId = activate;
            GImGui->NavActivateId = GImGui->NavActivateDownId = GImGui->NavActivatePressedId = activate;
            GImGui->NavActivateFlags = input ? ImGuiActivateFlags_PreferInput : ImGuiActivateFlags_None;
            GImGui->NavInputSource = ImGuiInputSource_Keyboard;
            GImGui->NavDisableHighlight = false;
            GImGui->NavDisableMouseHover = true;
        }
        ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_Always);
        ImGui::SetNextWindowSize(windowSize, ImGuiCond_Always);
        window.ShowWindow(api);
        ImGui::Render();
    };
    draw(); draw(); draw();
    ImGuiWindow* panel = ImGui::FindWindowByName("GAF Debugger");
    Check(panel != nullptr, "GAF debugger window was not drawn");
    ImGuiTabBar* tabs = GImGui->TabBars.GetByKey(panel->GetID("##gaf-debugger-tabs"));
    Check(tabs && !tabs->Tabs.empty(), "GAF runtime tab was not drawn");
    const ImGuiID runtimeId = tabs->Tabs[0].ID;
    ImGuiID tabSeed = runtimeId;
    const auto controlId = [&](const char* label) { return ImHashStr(label, 0, tabSeed); };
    const auto choose = [&](const char* label, int index, const char* text)
    {
        draw(controlId(label), panel);
        ImGuiWindow* popup = ImGui::FindWindowByName("##Combo_00");
        Check(popup && popup->LastFrameActive == ImGui::GetFrameCount(), "GAF combo did not open");
        draw();
        ImGui::SetScrollY(popup, (std::max)(0.0f, (index - 3) * ImGui::GetTextLineHeightWithSpacing()));
        draw();
        draw(ImHashStr(text, 0, popup->GetID(index)), popup);
        draw();
        Check(GImGui->OpenPopupStack.empty(), "GAF combo choice label is missing or not selectable");
    };
    const auto addAndRead = [&]()
    {
        draw(controlId("Add Breakpoint"), panel);
        draw();
        GAFDebugCommand query; query.kind = GAFDebugCommandKind::Query;
        const auto result = api.ControlGAFDebugger(query);
        Check(result.success && result.breakpoints.size() == 1, "GAF picker did not add exactly one breakpoint");
        return result.breakpoints.front();
    };
    const std::pair<GAFDebugBreakpointKind, const char*> freeform[]{
        {GAFDebugBreakpointKind::Action, "Action"}, {GAFDebugBreakpointKind::Node, "Node"},
        {GAFDebugBreakpointKind::Event, "Event"}, {GAFDebugBreakpointKind::Attribute, "Attribute"},
        {GAFDebugBreakpointKind::Window, "Window"}};
    for (const auto& [kind, name] : freeform)
    {
        clear();
        choose("##breakpoint-kind", static_cast<int>(kind), name);
        draw(controlId("##breakpoint-expression"), panel, true);
        io.AddInputCharactersUTF8("Picker.Contract");
        draw();
        const auto result = addAndRead();
        Check(result.kind == kind && result.expression == "Picker.Contract", "GAF kind switch lost its freeform expression");
    }
    choose("##breakpoint-kind", static_cast<int>(GAFDebugBreakpointKind::State), "State");
    const char* states[]{"Created", "Queued", "Resolving", "BuildingContext", "Validating", "Preparing",
        "Committing", "Committed", "Running", "Waiting", "Transitioning", "Ending", "Ended"};
    for (int index = 0; index < static_cast<int>(std::size(states)); ++index)
    {
        clear(); choose("##breakpoint-expression", index, states[index]);
        const auto result = addAndRead();
        Check(result.kind == GAFDebugBreakpointKind::State && result.expression == states[index],
            "GAF state choice selected a different state");
    }
    clear();
    for (const std::string expression : {std::string("Unknown"), std::string("running"),
        std::string(" Running"), std::string("Running "), std::string("Running\0", 8)})
    {
        GAFDebugCommand command; command.kind = GAFDebugCommandKind::AddBreakpoint;
        command.breakpoint.kind = GAFDebugBreakpointKind::State; command.breakpoint.expression = expression;
        const auto result = api.ControlGAFDebugger(command);
        Check(!result.success && result.breakpoints.empty() && result.message == "Gameplay breakpoint state is invalid",
            "GAF state parser accepted an invalid name or changed its failure result");
    }
    std::cout << "EDITOR_GAF_STATE_INVALID_PASS cases=5\n";
    std::cout << "EDITOR_GAF_PICKER_EXISTING_PATHS_PASS kinds=7 freeform=5 states=13\n";
    choose("##breakpoint-kind", static_cast<int>(GAFDebugBreakpointKind::Error), "Error");
    for (int value = static_cast<int>(VansActionError::InvalidDefinition); value <= static_cast<int>(VansActionError::Internal); ++value)
    {
        clear();
        const char* category = VansActionErrorCategoryName(static_cast<VansActionError>(value));
        choose("##breakpoint-expression", value - 1, category);
        const auto result = addAndRead();
        Check(result.kind == GAFDebugBreakpointKind::Error && result.expression == category,
            "GAF error choice selected a different category");
        GAFDebugCommand disable; disable.kind = GAFDebugCommandKind::SetBreakpointEnabled;
        disable.breakpointId = result.id; disable.enabled = false;
        const auto disabled = api.ControlGAFDebugger(disable);
        Check(disabled.success && !disabled.breakpoints.front().enabled, "GAF category breakpoint disable failed");
        GAFDebugCommand remove; remove.kind = GAFDebugCommandKind::RemoveBreakpoint; remove.breakpointId = result.id;
        const auto removed = api.ControlGAFDebugger(remove);
        Check(removed.success && removed.breakpoints.empty(), "GAF category breakpoint remove failed");
    }
    Check(internalAccepted, "GAF API rejected the canonical Internal category");
    for (const char* expression : {"", "execution", " Execution", "DefinitionMissing", "BudgetExceeded", "InternalInvariant"})
    {
        GAFDebugCommand command; command.kind = GAFDebugCommandKind::AddBreakpoint;
        command.breakpoint.kind = GAFDebugBreakpointKind::Error; command.breakpoint.expression = expression;
        const auto result = api.ControlGAFDebugger(command);
        Check(!result.success && result.breakpoints.empty(), "GAF accepted an invalid error expression");
    }
    std::cout << "EDITOR_GAF_BREAKPOINT_PICKER_PASS states=13 errors=9 api_categories=10 invalid=6\n";

    // Exercise the actual row controls: enabling replaces the API snapshot,
    // while the following label/removal control must retain the same identity.
    GAFDebugCommand add; add.kind = GAFDebugCommandKind::AddBreakpoint;
    add.breakpoint.kind = GAFDebugBreakpointKind::Action;
    add.breakpoint.expression = "Contract.First";
    const auto first = api.ControlGAFDebugger(add);
    Check(first.success && first.breakpoints.size() == 1, "GAF row fixture failed");
    const auto firstId = first.breakpoints.front().id;
    add.breakpoint.expression = "Contract.Second";
    Check(api.ControlGAFDebugger(add).success, "GAF second row fixture failed");
    draw();
    const int rowId = static_cast<int>(firstId);
    const auto rowSeed = ImHashData(&rowId, sizeof(rowId), runtimeId);
    draw(ImHashStr("##enabled", 0, rowSeed), panel); draw();
    GAFDebugCommand query; query.kind = GAFDebugCommandKind::Query;
    auto rows = api.ControlGAFDebugger(query).breakpoints;
    Check(rows.size() == 2 && rows[0].id == firstId && !rows[0].enabled &&
        rows[1].enabled && rows[1].expression == "Contract.Second",
        "GAF native row toggle changed another breakpoint");
    draw(ImHashStr("x", 0, rowSeed), panel); draw();
    rows = api.ControlGAFDebugger(query).breakpoints;
    Check(rows.size() == 1 && rows[0].expression == "Contract.Second" && rows[0].enabled,
        "GAF native removal used the replaced row snapshot");
    clear();

    VansEditorConfiguration configuration; std::string error;
    Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
    std::size_t layouts = 0;
    const auto checkWidth = [&] {
        draw(); draw(); draw();
        const float available = panel->Size.x - panel->WindowPadding.x * 2.0f - panel->ScrollbarSizes.x;
        if (panel->ContentSize.x > available + 2.0f)
            std::cout << "EDITOR_GAF_DEBUG_OVERFLOW width=" << panel->Size.x << " content=" <<
                panel->ContentSize.x << " available=" << available << '\n';
        Check(panel->ContentSize.x <= available + 2.0f, "GAF Debugger content overflowed its resized panel");
        ++layouts;
    };
    const char* targets[]{"None", "Entity", "Location", "Ray", "Entity Set"};
    for (const float scale : {1.0f, 1.25f, 1.5f})
    {
        VansEditorTheme::Apply(configuration, scale);
        for (const float width : {360.0f, 760.0f, 1200.0f})
        {
            windowSize = ImVec2(width * scale, 2400.0f * scale);
            tabSeed = runtimeId;
            draw(runtimeId, panel); draw();
            choose("##breakpoint-kind", static_cast<int>(GAFDebugBreakpointKind::Attribute), "Attribute");
            checkWidth();
            const auto simulatorId = tabs->Tabs[1].ID;
            draw(simulatorId, panel); draw();
            Check(tabs->SelectedTabId == simulatorId, "GAF Simulator tab lost activation");
            tabSeed = simulatorId;
            choose("Mode", 1, "Execute");
            for (int target = 0; target < static_cast<int>(std::size(targets)); ++target)
            {
                choose("Type", target, targets[target]);
                if (target == static_cast<int>(GAFSimulationTargetKind::EntitySet))
                    draw(controlId("Add Entity"), panel);
                checkWidth();
            }
            choose("Mode", 0, "Can Activate"); checkWidth();
        }
    }
    std::cout << "EDITOR_GAF_DEBUGGER_PRESENTATION_PASS row_toggle=1 row_remove=1 scales=3 widths=3 target_kinds=5 modes=2 layouts=" << layouts << '\n';
}


void TestHierarchyViewModelContract()
{
    using namespace Vans;
    using Value=VansSerializedValue;
    const std::string owner="10000000-0000-0000-0000-000000000001";
    const std::string child="10000000-0000-0000-0000-000000000002";
    const std::string socketChild="10000000-0000-0000-0000-000000000003";
    const std::string boneChild="10000000-0000-0000-0000-000000000004";
    const std::string sibling="10000000-0000-0000-0000-000000000005";
    const std::string component="20000000-0000-0000-0000-000000000001";
    const std::string boneA="30000000-0000-0000-0000-000000000001";
    const std::string boneB="30000000-0000-0000-0000-000000000002";
    const std::string socket="40000000-0000-0000-0000-000000000001";
    const auto parent=[&](const char* kind,const std::string& anchor=std::string{})
    {
        std::vector<std::pair<std::string,Value>> fields={{"kind",Value::String(kind)},{"entityGuid",Value::String(owner)}};
        if(!anchor.empty()) {fields.emplace_back("animationComponentGuid",Value::String(component));fields.emplace_back("anchorGuid",Value::String(anchor));}
        return Value::Object(std::move(fields));
    };
    const auto entity=[](const std::string& id,Value parent,bool animated=false)
    {return Value::Object({{"id",Value::String(id)},{"name",Value::String(id)},{"parent",std::move(parent)},
        {"components",Value::Array(animated?std::vector<Value>{Value::Object({{"type",Value::String("Animation")}})}:std::vector<Value>{})}});};
    const auto snapshot=[](Value root)
    {return SceneDocumentSnapshot(std::make_shared<const Value>(std::move(root)),{}, {},1);};
    auto root=Value::Object({{"entities",Value::Array({entity(owner,Value::Null(),true),entity(child,parent("entity")),
        entity(socketChild,parent("socket",socket)),entity(boneChild,parent("bone",boneA)),entity(sibling,Value::Null())})}});
    SetSerializedObjectField(FindObjectField(root, "entities")->arrayItems[2], "name", Value::String(u8"照明锚点"));
    EditorAPI::SceneSkeletonHierarchySnapshot skeletons;EditorAPI::SceneSkeletonHierarchyRig rig;
    rig.entityGuid=owner;rig.animationComponentGuid=component;
    EditorAPI::SceneSkeletonHierarchyBone a;a.guid=boneA;a.name="RootBone";a.parentIndex=-1;
    auto b=a;b.guid=boneB;b.name="ChildBone";b.parentIndex=0;rig.bones={a,b};
    EditorAPI::SceneSkeletonHierarchySocket s;s.guid=socket;s.name="WeaponSocket";s.boneGuid=boneA;s.parentBoneIndex=0;rig.sockets={s};skeletons.rigs={rig};
    VansHierarchyViewModel model;const auto original=snapshot(root);model.SetDocument(original);model.SetSkeletons(skeletons);model.UpdateVisibleRows();
    Check(model.VisibleRows().size()==2,"Collapsed Hierarchy exposed attached/hidden children");
    const auto anchor=[&](const std::string& guid){return "@anchor/"+component+"/"+guid;};
    model.SetFilter("weaponsocket");
    Check(model.UpdateVisibleRows() && model.VisibleRows().size() == 3 &&
        model.FindVisibleRow(anchor(socket)) == 2 && model.VisibleRows()[1].hasFilteredChildren,
        "Hierarchy filter lost a case-insensitive socket match or its ancestors");
    model.SetFilter(u8"照明");
    Check(model.UpdateVisibleRows() && model.VisibleRows().size() == 4 &&
        model.FindVisibleRow(socketChild) == 3 && !model.IsExpanded(owner),
        "Hierarchy filter missed a UTF-8 name or changed the original expansion");
    model.SetFilter("nonexistent object");
    Check(model.UpdateVisibleRows() && model.VisibleRows().empty(), "Hierarchy filter retained unrelated rows");
    model.SetFilter({});
    Check(model.UpdateVisibleRows() && model.VisibleRows().size() == 2, "Clearing the filter lost the original tree");
    model.SetExpanded(owner,true);model.SetExpanded(anchor(boneA),true);model.SetExpanded(anchor(socket),true);model.UpdateVisibleRows();
    const std::vector<std::string> expected={owner,anchor(boneA),anchor(boneB),anchor(socket),socketChild,boneChild,child,sibling};
    const std::vector<unsigned> depths={0,1,2,2,3,2,1,0};
    Check(model.VisibleRows().size()==expected.size(),"Hierarchy mixed tree lost an entity/bone/socket");
    for(std::size_t i=0;i<expected.size();++i)
    {
        const auto& row=model.VisibleRows()[i];const auto& node=model.Nodes()[row.node];
        Check(node.key==expected[i] && row.depth==depths[i],"Hierarchy flattened order/depth changed");
        Check(VansHierarchyViewModel::ObjectKey(node.handle)==node.key,"Hierarchy row handle lost stable identity");
        if(node.kind==VansHierarchyViewModel::Kind::Bone)
            Check(node.icon==VansGraphics::VansEditorIcon::Bone,"Bone row lost its own pictogram");
        if(node.kind==VansHierarchyViewModel::Kind::Socket)
            Check(node.icon==VansGraphics::VansEditorIcon::Socket,"Socket row was rendered as a bone/entity");
    }
    const auto* unchanged=model.VisibleRows().data();model.SetDocument(original);model.SetSkeletons(skeletons);
    Check(!model.UpdateVisibleRows(),"Unchanged Hierarchy unnecessarily invalidated presentation metrics");
    Check(unchanged==model.VisibleRows().data(),"Unchanged Hierarchy view lost its visible row storage");
    {
        auto camera=entity(owner,Value::Null());
        const auto componentValue=[](const char* type){return Value::Object({{"type",Value::String(type)}});};
        SetSerializedObjectField(camera,"components",Value::Array({componentValue("Script"),componentValue("Camera")}));
        auto reversed=camera;auto* components=FindObjectField(reversed,"components");
        std::reverse(components->arrayItems.begin(),components->arrayItems.end());
        VansHierarchyViewModel icons;
        for(auto candidate:{camera,reversed})
        {
            icons.SetDocument(snapshot(Value::Object({{"entities",Value::Array({candidate})}})));
            Check(icons.Nodes()[0].icon==VansGraphics::VansEditorIcon::Camera,
                "Entity icon depended on component order instead of actual component semantics");
        }
        auto misleading=entity(owner,Value::Null());
        SetSerializedObjectField(misleading,"name",Value::String("MainCamera"));
        icons.SetDocument(snapshot(Value::Object({{"entities",Value::Array({misleading})}})));
        Check(icons.Nodes()[0].icon==VansGraphics::VansEditorIcon::Cube,
            "Entity icon invented a Camera component from the display name");
        SetSerializedObjectField(misleading,"components",Value::Array({componentValue("Script"),componentValue("ModelRenderer")}));
        icons.SetDocument(snapshot(Value::Object({{"entities",Value::Array({misleading})}})));
        Check(icons.Nodes()[0].icon==VansGraphics::VansEditorIcon::Cube,
            "A behavior script obscured the model entity's primary icon");
    }
    model.SetExpanded(owner,false);model.UpdateVisibleRows();Check(!model.FindVisibleRow(socketChild),"Collapsed child remained addressable as a visible row");
    model.Reveal(socketChild);model.UpdateVisibleRows();Check(model.FindVisibleRow(socketChild)==4,"External selection did not reveal socket ancestors");
    skeletons.rigs[0].sockets[0].name="UpdatedSocket";model.SetSkeletons(skeletons);model.UpdateVisibleRows();
    const auto socketRow=model.FindVisibleRow(anchor(socket));Check(socketRow && model.Nodes()[model.VisibleRows()[*socketRow].node].name=="UpdatedSocket","Hierarchy ignored a changed rig topology value");
    auto* entities=FindObjectField(root,"entities");entities->arrayItems.erase(entities->arrayItems.begin()+1);
    model.SetDocument(snapshot(root));model.UpdateVisibleRows();Check(!model.FindVisibleRow(child),"Replaced document retained a removed visible row");
    model.SetDocument(SceneDocumentSnapshot{});model.UpdateVisibleRows();Check(model.VisibleRows().empty(),"Scene close retained Hierarchy rows");
    // 大型/深层作者树无需 UI 或运行时；可见行寻址不依赖是否提交过 ImGui item。
    const auto guid=[](unsigned i){auto n=std::to_string(i+1);return "50000000-0000-0000-0000-"+std::string(12-n.size(),'0')+n;};
    std::vector<Value> deep;
    for(unsigned i=0;i<2048;++i)
    {
        auto p=i?Value::Object({{"kind",Value::String("entity")},{"entityGuid",Value::String(guid(i-1))}}):Value::Null();
        deep.push_back(entity(guid(i),std::move(p)));model.SetExpanded(guid(i),true);
    }
    model.SetSkeletons({});model.SetDocument(snapshot(Value::Object({{"entities",Value::Array(std::move(deep))}})));model.UpdateVisibleRows();
    Check(model.VisibleRows().size()==2048 && model.VisibleRows().back().depth==2047,"Deep Hierarchy traversal truncated or overflowed");
    auto cyclic = Value::Object({{"entities", Value::Array({
        entity(guid(0), Value::Object({{"kind", Value::String("entity")}, {"entityGuid", Value::String(guid(1))}})),
        entity(guid(1), Value::Object({{"kind", Value::String("entity")}, {"entityGuid", Value::String(guid(0))}}))})}});
    model.SetDocument(snapshot(std::move(cyclic)));
    model.Reveal(guid(0));
    model.UpdateVisibleRows();
    Check(model.VisibleRows().empty(), "Cyclic hierarchy invented a root or failed to terminate");
    std::cout<<"EDITOR_HIERARCHY_VIEW_MODEL_PASS mixedTree=8 depth=2048 reveal=PASS sourceReplacement=PASS cycle=PASS\n";
}

static void TestPreparedScenePropertyContract()
{
    VansSceneData scene;
    scene.sceneGuid = VansAssetGuid::New();
    scene.settings = VansSceneSchema::MakeDefaultSettings();
    VansSceneEntityData entity;
    entity.id = VansAssetGuid::New();
    entity.name = "Before";
    entity.components.push_back(VansSceneSchema::MakeTransform());
    scene.entities.push_back(entity);
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(
        DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(scene)), {}, error);
    Check(document != nullptr, error.c_str());
    VansSceneEditService edits(*document);
    VansAuthoringPublication publication;
    const auto nameIn = [](const VansSerializedValue& root)
    {
        return ReadSerializedStringField(FindObjectField(root, "entities")->arrayItems.front(), "name");
    };
    std::string candidateName;
    const auto prepare = [&](const SceneDocumentSnapshot& snapshot, VansAuthoringPublication next)
    {
        candidateName = nameIn(snapshot.Root());
        publication = std::move(next);
        return VansSceneAuthoringResult{true, {}};
    };
    const auto name = [&] { return nameIn(document->CreateSnapshot().Root()); };
    const auto path = MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/0/name");
    auto queued = edits.Set(path, VansSerializedValue::String("After"), prepare);
    Check(queued.preparing && publication.current() && candidateName == "After" &&
        name() == "Before" && !edits.CanUndo(), "Prepared edit exposed uncommitted state");
    publication.reject("Candidate failed");
    Check(name() == "Before" && !edits.CanUndo() && !publication.current() &&
        edits.PreparedEditError() == "Candidate failed", "Rejected candidate changed history");
    queued = edits.Set(path, VansSerializedValue::String("After"), prepare);
    Check(queued.preparing && publication.current(), "Rejected edit could not be retried");
    publication.publish();
    Check(name() == "After" && edits.CanUndo() && !edits.IsPreparingEdit(), "Edit was not published atomically");

    queued = edits.Undo();
    Check(queued.preparing && publication.current() && candidateName == "Before" &&
        name() == "After" && edits.CanUndo() && !edits.CanRedo(), "Undo moved history before GPU preparation");
    publication.reject("Undo failed");
    Check(name() == "After" && edits.CanUndo() && !edits.CanRedo(), "Failed Undo changed history");
    queued = edits.Undo();
    Check(queued.preparing && publication.current(), "Rejected Undo could not be retried");
    publication.publish();
    Check(name() == "Before" && !edits.CanUndo() && edits.CanRedo(), "Undo did not publish history with the document");

    queued = edits.Redo();
    Check(queued.preparing && publication.current() && candidateName == "After" &&
        name() == "Before" && edits.CanRedo(), "Redo exposed uncommitted state");
    publication.publish();
    Check(name() == "After" && edits.CanUndo() && !edits.CanRedo(), "Redo did not publish atomically");

    queued = edits.Set(path, VansSerializedValue::String("Pending"), prepare);
    Check(queued.preparing && publication.current(), "Could not start stale-candidate scenario");
    Check(static_cast<bool>(edits.Set(path, VansSerializedValue::String("Newer"))), "Could not apply a newer scene edit");
    Check(!publication.current(), "An older resource candidate survived a newer edit");
    publication.reject("Scene changed");
    Check(name() == "Newer" && edits.CanUndo(), "Discarding a stale candidate overwrote a newer edit");
    const auto stable = document->CreateSnapshot();
    auto editedEntity = FindObjectField(stable.Root(), "entities")->arrayItems.front();
    auto& transformData = *FindObjectField(FindObjectField(editedEntity, "components")->arrayItems.front(), "data");
    SetSerializedObjectField(transformData, "peer", VansSerializedValue::Null());
    ObjectReferenceAssignment assignment;
    assignment.targetPath = MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/0/components/0/data/peer");
    assignment.slot.expectedDomain = EditorObjectDomain::SceneEntity;
    assignment.slot.storagePolicy = ObjectReferenceStoragePolicy::EditorObjectReference;
    assignment.value.domain = EditorObjectDomain::SceneEntity;
    assignment.value.guid = entity.id.ToString();
    assignment.value.entityGuid = assignment.value.guid;
    const auto entityPath = MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/0");
    queued = edits.SetAndAssignObjectReference(entityPath, editedEntity, assignment, prepare);
    Check(queued.preparing && publication.current() && document->CurrentStateId() == stable.stateId,
        "Typed reference bypassed resource preparation or exposed its candidate");
    publication.reject("Reference resources failed");
    Check(document->CurrentStateId() == stable.stateId && SerializedValuesEqual(document->CreateSnapshot().Root(), stable.Root()),
        "Rejected typed reference changed the authored document");
    queued = edits.SetAndAssignObjectReference(entityPath, editedEntity, assignment, prepare);
    Check(queued.preparing && publication.current(), "Typed reference retry was rejected");
    publication.publish();
    const auto assigned = document->CreateSnapshot();
    const auto* components = FindObjectField(FindObjectField(assigned.Root(), "entities")->arrayItems.front(), "components");
    const auto* peer = FindObjectField(*FindObjectField(components->arrayItems.front(), "data"), "peer");
    Check(peer && ReadObjectReferenceSlotHandle(*peer, assignment.slot).guid == entity.id.ToString(),
        "Typed prepared reference lost its validated target identity");
    queued = edits.Undo();
    Check(queued.preparing && publication.current(), "Typed reference Undo did not prepare resources");
    publication.publish();
    Check(SerializedValuesEqual(document->CreateSnapshot().Root(), stable.Root()), "Typed reference Undo failed to restore the source");
    queued = edits.Redo();
    Check(queued.preparing && publication.current(), "Typed reference Redo did not prepare resources");
    publication.publish();
    Check(SerializedValuesEqual(document->CreateSnapshot().Root(), assigned.Root()), "Typed reference Redo lost the assigned source");
    assignment.value.guid = VansAssetGuid::New().ToString();
    assignment.value.entityGuid = assignment.value.guid;
    const auto invalid = edits.SetAndAssignObjectReference(entityPath, editedEntity, assignment, prepare);
    Check(!invalid && !edits.IsPreparingEdit() && SerializedValuesEqual(document->CreateSnapshot().Root(), assigned.Root()),
        "Missing scene reference reached resource publication or changed the document");
    std::cout << "EDITOR_PREPARED_SCENE_PROPERTY_PASS staged=1 reject=1 retry=1 undo=1 redo=1 stale=1 typed_reference=reject+retry+undo+redo+missing\n";
}

bool TestEditorGraphScaleContract(const char* fixturePath)
{
    try
    {
        using namespace Vans; using namespace VansGraphics; using namespace Vans::EditorAPI;
        VANS_INIT_MAIN_THREAD(); VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        std::string error;
        Check(VansProjectManager::Get().ConfigureEngineRoot(
            std::filesystem::path(__FILE__).parent_path().parent_path().parent_path(),error),error.c_str());
        EngineAPIImpl api; AnimatorDocumentDTO asset; asset.name="Pressure 2000 Nodes 5000 Links";
        asset.animationRigGuid="4dbe6fc1-88c9-4b06-82b5-e4c6c9f37004";
        AnimatorParameterDTO mode; mode.name="Mode"; mode.type=AnimatorParamType::Int; asset.parameters.push_back(mode);
        AnimatorGraphDTO main; main.id="main"; main.name="Pressure"; main.graph=std::make_unique<AnimationGraphDTO>();
        auto& graph=*main.graph;
        const auto add=[&](VansAnimGraphNodeType type,const std::string& name)
        {
            auto node=AnimationGraphDTO::CreateNodeByType(type); node->m_Name=name;
            const int ordinal=static_cast<int>(graph.nodes.size());
            node->m_EditorLayout.x=static_cast<float>((ordinal%40)*400);
            node->m_EditorLayout.y=static_cast<float>((ordinal/40)*320);
            return graph.AddNode(std::move(node));
        };
        const int entry=add(VansAnimGraphNodeType::Entry,"Pressure Entry");
        const int cache=add(VansAnimGraphNodeType::SaveCachedPose,"Pressure Cache");
        graph.GetNode(cache)->m_CacheName="PressurePose"; Check(graph.AddLink(entry,0,cache,0)>=0,"Cache input rejected");
        std::vector<int> readers;
        for(int index=0;index<996;++index)
        {
            const int id=add(VansAnimGraphNodeType::UseCachedPose,"Pressure Reader "+std::to_string(index));
            graph.GetNode(id)->m_CacheName="PressurePose";readers.push_back(id);
        }
        int previous=entry;
        for(int index=0;index<999;++index)
        {
            const int id=add(VansAnimGraphNodeType::BlendListByEnum,"Pressure Blend "+std::to_string(index));
            auto* blend=graph.GetNode(id);blend->m_ParamName="Mode";blend->m_EnumValues={0,1,2,3};blend->m_BlendTimes={0,0,0,0,0};
            Check(graph.AddLink(previous,0,id,0)>=0,"Blend chain input rejected");
            for(int pin=1;pin<=4;++pin)Check(graph.AddLink(readers[(index*4+pin-1)%readers.size()],0,id,pin)>=0,"Enum input rejected");
            previous=id;
        }
        const int additive=add(VansAnimGraphNodeType::AdditiveBlend,"Pressure Additive");
        graph.GetNode(additive)->m_UseParam=false;
        Check(graph.AddLink(previous,0,additive,0)>=0 && graph.AddLink(readers.front(),0,additive,1)>=0,"Additive input rejected");
        const int speed=add(VansAnimGraphNodeType::SpeedScale,"Pressure Speed");
        graph.GetNode(speed)->m_UseParam=false;
        Check(graph.AddLink(additive,0,speed,0)>=0,"Speed input rejected");
        const int output=add(VansAnimGraphNodeType::Output,"Pressure Output");
        Check(graph.AddLink(speed,0,output,0)>=0,"Output input rejected");
        Check(graph.nodes.size()==2000 && graph.links.size()==5000,"Graph pressure fixture size is wrong");
        asset.graphs.push_back(std::move(main));
        AnimationLayerDTO layer;layer.id="base";layer.name="Base";layer.kind=Vans::EditorAPI::VansAnimationLayerKind::Base;
        asset.layers.push_back(layer);AnimationGraphSetDTO set;set.id="default";set.name="Default";
        set.bindings.push_back({"base","main",true});asset.graphSets.push_back(set);asset.defaultGraphSetId="default";
        const auto encoded=api.EncodeAnimatorDocument(asset);Check(encoded.success,encoded.message.c_str());
        const std::filesystem::path path=std::filesystem::absolute(fixturePath);
        Check(path.extension()==".vanimator" && std::filesystem::is_directory(path.parent_path()),"Graph fixture needs an existing owned directory");
        {std::ofstream file(path,std::ios::binary);file<<encoded.canonicalJson;Check(file.good(),"Graph fixture write failed");}
        auto& registry=VansAssetDocumentRegistry::Get();
        struct Clear{~Clear(){VansAssetDocumentRegistry::Get().Clear();}}clear;
        auto document=registry.GetOrOpen(path);Check(document && document->sourceDocument.IsLoaded(),"Graph source did not load");
        const auto stable=document->sourceDocument.SerializedRootSnapshot();const auto stableState=document->sourceDocument.CurrentStateId();
        const auto read=[&](){auto decoded=api.DecodeAnimatorDocument(EncodeSerializedValueJson<nlohmann::json>(
            document->sourceDocument.SerializedRootSnapshot()).dump());Check(decoded.success,decoded.message.c_str());return std::move(decoded.document);};
        const auto unchanged=[&](){Check(document->sourceDocument.CurrentStateId()==stableState &&
            EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot())==
            EncodeSerializedValueJson<nlohmann::json>(stable),"Graph view navigation changed authoring/history");};
        const auto previousContext=ImGui::GetCurrentContext();
        const auto release=[previousContext](ImGuiContext* context){ImGui::DestroyContext(context);ImGui::SetCurrentContext(previousContext);};
        std::unique_ptr<ImGuiContext,decltype(release)> context(ImGui::CreateContext(),release);
        auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DeltaTime=1.0f/60;io.DisplaySize=ImVec2(2560,1440);
        io.BackendFlags|=ImGuiBackendFlags_RendererHasVtxOffset;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorConfiguration configuration;Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(),configuration,error),error.c_str());
        VansEditorTheme::Apply(configuration,1.5f);VansAnimGraphEditorWindow editor;editor.Open(path.string());
        int frames=0;const auto draw=[&](ImGuiID activate=0,ImGuiWindow* focus=nullptr)
        {
            ImGui::NewFrame();if(focus)ImGui::FocusWindow(focus);
            if(activate){GImGui->NavWindow=focus;GImGui->NavId=activate;GImGui->NavActivateId=GImGui->NavActivateDownId=
                GImGui->NavActivatePressedId=activate;GImGui->NavInputSource=ImGuiInputSource_Keyboard;}
            ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);ImGui::SetNextWindowSize(ImVec2(2560,1400),ImGuiCond_Always);
            editor.ShowWindow(api);ImGui::Render();++frames;
        };
        draw();draw();draw();
        auto* shell=ImGui::FindWindowByName("###AnimGraphEditor");Check(editor.IsOpen() && shell,"Real graph window did not open");
        const auto child=[](ImGuiWindow* parent,const char* name)->ImGuiWindow*
        {for(auto* window:GImGui->Windows)if(window->ParentWindow==parent && std::strstr(window->Name,name))return window;return nullptr;};
        auto* workspace=child(shell,"AnimationWorkspace");auto* canvas=child(workspace,"GraphCanvas");
        auto* left=child(shell,"LeftPanel");auto* properties=child(shell,"NodeProperties");
        auto* nodeProperties=child(properties,"##animator-node-properties");Check(canvas && left && nodeProperties,"Graph workspace panes missing");
        const auto headers=[&]()
        {
            std::vector<ImRect> result;const ImU32 color=VansEditorTheme::ColorU32(VansEditorColor::Surface2);
            for(auto* window:GImGui->Windows)
            {
                auto* ancestor=window;while(ancestor && ancestor!=canvas)ancestor=ancestor->ParentWindow;
                if(!ancestor || !window->Active)continue;
                const auto& vertices=window->DrawList->VtxBuffer;
                for(int index=0;index+3<vertices.Size;++index)
                {
                    const auto& a=vertices[index];const auto& b=vertices[index+1];const auto& c=vertices[index+2];const auto& d=vertices[index+3];
                    if(a.col==color && b.col==color && c.col==color && d.col==color &&
                        b.pos.y==a.pos.y && c.pos.x==b.pos.x && d.pos.x==a.pos.x && d.pos.y==c.pos.y &&
                        c.pos.y>a.pos.y+1 && b.pos.x>a.pos.x+4 && (b.pos.x-a.pos.x)/(c.pos.y-a.pos.y)>2)
                    {ImRect rect(a.pos,c.pos);if(canvas->InnerRect.Contains(rect.GetCenter()))result.push_back(rect);}
                }
            }
            return result;
        };
        const float emptyHeight=nodeProperties->ContentSize.y;
        auto visible=headers();Check(!visible.empty(),"Pressure graph has no visible node header");
        const auto hit=visible[visible.size()/2].GetCenter();
        io.AddMousePosEvent(hit.x,hit.y);draw();io.AddMouseButtonEvent(0,true);draw();io.AddMouseButtonEvent(0,false);draw();draw();
        Check(nodeProperties->ContentSize.y>emptyHeight+ImGui::GetTextLineHeight(),"Pressure graph node click did not select its properties");unchanged();
        draw(shell->GetID("##fit-selected-nodes"),shell);
        for(int frame=0;frame<30;++frame)draw();
        visible=headers();Check(!visible.empty(),"Fit selection lost all graph nodes");unchanged();
        std::vector<double> samples;int vertices=0;
        for(int frame=0;frame<5;++frame){const auto begin=std::chrono::steady_clock::now();draw();
            samples.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
            vertices=std::max(vertices,ImGui::GetDrawData()->TotalVtxCount);}
        std::sort(samples.begin(),samples.end());
        const auto largest=std::max_element(visible.begin(),visible.end(),[](const ImRect& a,const ImRect& b){return a.GetWidth()<b.GetWidth();});
        Check(largest->GetWidth()>100,"Fit selection did not zoom to a usable real node");
        const auto dragStart=largest->GetCenter();
        io.AddMousePosEvent(dragStart.x,dragStart.y);draw();io.AddMouseButtonEvent(0,true);draw();
        io.AddMousePosEvent(dragStart.x+36,dragStart.y+24);draw();draw();io.AddMouseButtonEvent(0,false);draw();draw();
        const auto moved=read();int movedNodes=0;
        for(const auto& [id,node]:asset.graphs.front().graph->nodes)
        {
            const auto* after=moved->graphs.front().graph->GetNode(id);
            if(after->m_EditorLayout.x!=node->m_EditorLayout.x || after->m_EditorLayout.y!=node->m_EditorLayout.y)++movedNodes;
        }
        std::cout<<"EDITOR_GRAPH_SCALE_LAYOUT moved_nodes="<<movedNodes<<" baseline_state="<<stableState
            <<" current_state="<<document->sourceDocument.CurrentStateId()<<'\n';
        Check(movedNodes==1,"Real node drag did not edit exactly one layout");
        const auto movedRoot=EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot());
        const auto shortcut=[&](ImGuiKey key)
        {draw(0,canvas);io.AddKeyEvent(ImGuiMod_Ctrl,true);io.AddKeyEvent(key,true);draw();
            io.AddKeyEvent(key,false);io.AddKeyEvent(ImGuiMod_Ctrl,false);draw();draw();};
        shortcut(ImGuiKey_Z);unchanged();shortcut(ImGuiKey_Y);
        Check(EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot())==movedRoot,"Graph Redo lost exact layout");
        shortcut(ImGuiKey_Z);unchanged();
        const auto center=canvas->InnerRect.GetCenter();io.AddMousePosEvent(center.x,center.y);draw();
        io.AddMouseWheelEvent(0,1);draw();draw();io.AddMouseWheelEvent(0,-1);draw();draw();unchanged();
        draw(shell->GetID("##fit-all-nodes"),shell);for(int frame=0;frame<30;++frame)draw();unchanged();
        const auto final=read();Check(final->graphs.front().graph->nodes.size()==2000 && final->graphs.front().graph->links.size()==5000,
            "Graph navigation changed node/link inventory");
        editor.Close();Check(!editor.IsOpen(),"Unmodified pressure graph refused close");
        editor.Open(path.string());draw();draw();draw();unchanged();editor.Close();Check(!editor.IsOpen(),"Reopened graph refused close");
        std::cout<<"EDITOR_GRAPH_SCALE nodes=2000 links=5000 median_draw_ms="<<samples[2]<<" max_vertices="<<vertices
            <<" frames="<<frames<<" visible_headers="<<visible.size()<<" selection_fit_zoom_refit_close_reopen=PASS drag_undo_redo=PASS readonly_history=PASS\n";
        return true;
    }
    catch(const std::exception& error){std::cerr<<"EDITOR_GRAPH_SCALE_FAIL "<<error.what()<<'\n';return false;}
}

bool TestMaterialInspectorContract(const char* projectPath)
{
    try
    {
        using namespace Vans;
        VANS_INIT_MAIN_THREAD();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        auto& project = VansProjectManager::Get();
        Check(!project.IsProjectLoaded(), "Inspector contract needs a separate process");
        std::string error;
        Check(project.ConfigureEngineRoot(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path(), error),
            error.c_str());
        struct Close
        {
            ~Close()
            {
                VansAssetDocumentRegistry::Get().Clear();
                auto& manager = VansProjectManager::Get();
                if (manager.IsProjectLoaded()) manager.CloseProject();
            }
        } close;
        VansProjectOpenRequest request;
        request.m_ProjectRootPath = projectPath;
        request.m_Options.m_UpdateRecentProjects = false;
        const auto opened = project.OpenProject(request);
        Check(opened.m_Opened, opened.m_Message.c_str());
        EditorAPI::EngineAPIImpl api;
        TestAssetInspectorContract(api, false, true);
        return true;
    }
    catch (const std::exception& issue)
    {
        std::cerr << "EDITOR_MATERIAL_FIELDS_FAIL " << issue.what() << '\n';
        return false;
    }
}

bool TestEditorInspectorScaleContract(const char* projectPath)
{
    try
    {
        using namespace Vans; using namespace VansGraphics; using Value=VansSerializedValue;
        VANS_INIT_MAIN_THREAD(); VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        auto& project=VansProjectManager::Get(); Check(!project.IsProjectLoaded(),"Inspector scale needs a separate process");
        std::string error;
        Check(project.ConfigureEngineRoot(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path(),error),error.c_str());
        struct Close {~Close(){VansAssetDocumentRegistry::Get().Clear();if(VansProjectManager::Get().IsProjectLoaded())VansProjectManager::Get().CloseProject();}} close;
        VansProjectOpenRequest request;request.m_ProjectRootPath=projectPath;request.m_Options.m_UpdateRecentProjects=false;
        const auto opened=project.OpenProject(request);Check(opened.m_Opened,opened.m_Message.c_str());
        const auto metadata=VansLuaScriptInspectorService::BuildDefaultFieldData(projectPath,{"Scripts"},"Scripts/Pressure.lua","Pressure");
        Check(metadata && metadata.fields.size()==10000 && metadata.descriptors.size()==10000,"Actual Lua pressure metadata is incomplete");
        VansSceneData scene;scene.sceneGuid=VansAssetGuid::New();scene.settings=VansSceneSchema::MakeDefaultSettings();
        VansSceneEntityData entity;entity.id=VansAssetGuid::New();entity.name="Pressure Properties";
        entity.components.push_back(VansSceneSchema::MakeTransform());scene.entities.push_back(entity);
        auto root=DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(scene));
        auto& components=FindObjectField(FindObjectField(root,"entities")->arrayItems.front(),"components")->arrayItems;
        std::vector<std::pair<std::string,Value>> fields;fields.reserve(10001);
        for(int index=0;index<10000;++index){const auto suffix=std::to_string(index);fields.emplace_back("P_"+std::string(5-suffix.size(),'0')+suffix,Value::Float(0));}
        fields.emplace_back("_Unlisted",Value::Float(7));
        components.push_back(Value::Object({{"id",Value::String(VansAssetGuid::New().ToString())},{"type",Value::String("Script")},
            {"version",Value::Int(1)},{"enabled",Value::Bool(true)},{"data",Value::Object({{"path",Value::String("Scripts/Pressure.lua")},
            {"entry",Value::String("Pressure")},{"fields",Value::Object(std::move(fields))}})}}));
        auto document=VansSceneDocument::CreateInMemory(root,{},error);Check(document!=nullptr,error.c_str());
        VansEditorSceneDocumentSession documents;documents.ReplaceDocument(std::move(document),{});
        const auto stable=documents.Document()->CreateSnapshot();
        const auto selection=VansEditorSelectionService::Get().Snapshot();
        struct Restore {EditorSelectionSnapshot before;~Restore(){VansEditorSelectionService::Get().Apply(EditorSelectionOperation::Replace,before.objects,before.active,before.source);}} restore{selection};
        VansEditorSelectionService::Get().SelectEntity(entity.id.ToString(),"InspectorScale");
        const auto previous=ImGui::GetCurrentContext();const auto release=[previous](ImGuiContext* value){ImGui::DestroyContext(value);ImGui::SetCurrentContext(previous);};
        std::unique_ptr<ImGuiContext,decltype(release)> context(ImGui::CreateContext(),release);
        auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DeltaTime=1.0f/60;io.DisplaySize=ImVec2(1600,1000);io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
        VansEditorConfiguration configuration;Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(),configuration,error),error.c_str());
        VansEditorTheme::Apply(configuration,1.5f);Vans::EditorAPI::EngineAPIImpl api;VansInspectorWindow inspector(api,documents);
        int frames=0;
        const auto draw=[&](ImGuiID activate=0){
            ImGui::NewFrame();
            if(activate){auto* shell=ImGui::FindWindowByName("Inspector");ImGui::FocusWindow(shell);GImGui->NavWindow=shell;GImGui->NavId=activate;
                GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=activate;GImGui->NavActivateFlags=ImGuiActivateFlags_PreferInput;GImGui->NavInputSource=ImGuiInputSource_Keyboard;}
            ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);ImGui::SetNextWindowSize(ImVec2(760,900),ImGuiCond_Always);
            static_cast<VansBaseWindowComponent&>(inspector).ShowWindow(api);ImGui::Render();++frames;
        };
        for(int frame=0;frame<3;++frame)draw();
        auto* shell=ImGui::FindWindowByName("Inspector");ImGuiWindow* body=nullptr;
        for(auto* window:GImGui->Windows)if(window->ParentWindow==shell && window->ChildId==shell->GetID("EntityProperties"))body=window;
        Check(body && body->ContentSize.y>10000*ImGui::GetFontSize(),"Real Inspector did not render all declared pressure fields");
        const float fullHeight=body->ContentSize.y;
        std::vector<double> times;
        for(int frame=0;frame<5;++frame){const auto begin=std::chrono::steady_clock::now();draw();times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());}
        std::sort(times.begin(),times.end());
        std::cout<<"EDITOR_INSPECTOR_SCALE_MEASURE declared_fields=10000 serialized_fields=10001 median_draw_ms="<<times[2]<<" content_height="<<fullHeight<<'\n';
        draw(shell->GetID("##PropertyFilter"));io.AddInputCharactersUTF8("P_09999");draw();draw();
        io.AddKeyEvent(ImGuiKey_Enter,true);draw();io.AddKeyEvent(ImGuiKey_Enter,false);draw();draw();
        Check(body->ContentSize.y<fullHeight/100,"Large Inspector property filtering did not reduce the actual scroll body");
        Check(documents.Document()->CurrentStateId()==stable.stateId &&
            SerializedValuesEqual(documents.Document()->CreateSnapshot().Root(),stable.Root()) && !documents.EditService()->CanUndo(),
            "Large Inspector default merging, normalization or filtering changed authoring/history");
        std::cout<<"EDITOR_INSPECTOR_SCALE_PASS fields=10000 unknown=preserved filter=actual_text authoring=unchanged history=unchanged frames="<<frames<<" scope=cpu_ui_only\n";
        return true;
    }
    catch(const std::exception& exception){std::cerr<<"EDITOR_INSPECTOR_SCALE_FAIL "<<exception.what()<<'\n';return false;}
}

bool TestEditorBrowserScaleContract(const char* projectPath)
{
    try
    {
        using namespace Vans;
        using namespace VansGraphics;
        namespace fs = std::filesystem;
        VANS_INIT_MAIN_THREAD(); VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        auto& project = VansProjectManager::Get();
        Check(!project.IsProjectLoaded(), "Browser pressure requires a separate process");
        const fs::path source = fs::path(__FILE__).parent_path().parent_path().parent_path();
        std::string error;
        Check(project.ConfigureEngineRoot(source, error), error.c_str());
        struct CloseProject { ~CloseProject() {
            VansAssetDocumentRegistry::Get().Clear();
            if (VansProjectManager::Get().IsProjectLoaded()) VansProjectManager::Get().CloseProject();
        } } closeProject;
        VansProjectOpenRequest request; request.m_ProjectRootPath = projectPath;
        request.m_Options.m_UpdateRecentProjects = false;
        const auto opened = project.OpenProject(request); Check(opened.m_Opened, opened.m_Message.c_str());
        EditorAPI::EngineAPIImpl api;
        const auto directory = fs::path(project.GetProjectRootPath()) / "Assets";
        auto page = api.GetProjectDirectorySnapshot(directory);
        const auto pressureCount = std::count_if(page->entries.begin(), page->entries.end(), [](const auto& entry) {
            return !entry.directory && entry.extension == ".pressure" && entry.name.rfind("Resource_", 0) == 0; });
        Check(page->error.empty() && pressureCount == 100000, "Browser pressure requires 100000 actual fixture files");
        const auto previousSelection = VansEditorSelectionService::Get().Snapshot();
        struct RestoreSelection { EditorSelectionSnapshot value; ~RestoreSelection() {
            VansEditorSelectionService::Get().Apply(EditorSelectionOperation::Replace, value.objects, value.active, value.source);
        } } restoreSelection{previousSelection};
        const auto previousContext = ImGui::GetCurrentContext();
        const auto release = [previousContext](ImGuiContext* value) { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previousContext); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.DeltaTime = 1.0f / 60;
        io.DisplaySize = ImVec2(2560,1440); io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        VansEditorConfiguration configuration;
        Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
        VansEditorTheme::Apply(configuration, 1.5f);
        VansProjectWindow browser;
        int frames = 0;
        const auto draw = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0,0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(400,900), ImGuiCond_Always);
            ImGui::SetWindowPos("Project", ImVec2(410,0), ImGuiCond_Always);
            ImGui::SetWindowSize("Project", ImVec2(1600,900), ImGuiCond_Always);
            browser.ShowWindow(api); ImGui::Render(); ++frames;
        };
        for (int frame = 0; frame < 4; ++frame) draw();
        const auto child = [](ImGuiWindow* parent, const char* name) -> ImGuiWindow* {
            if (parent) for (auto* window : GImGui->Windows)
                if (window->ParentWindow == parent && window->ChildId == parent->GetID(name)) return window;
            return nullptr;
        };
        auto* body = child(ImGui::FindWindowByName("Project"), "RightPanel");
        Check(body && body->Active && body->ScrollMax.y > 1000, "Actual large Project grid did not open");
        std::vector<double> times;
        for (int frame = 0; frame < 5; ++frame)
        {
            const auto begin = std::chrono::steady_clock::now(); draw();
            times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
            Check(api.GetProjectDirectorySnapshot(directory) == page, "Idle browser pressure re-enumerated its immutable page");
        }
        std::sort(times.begin(),times.end());
        const float margin = VansEditorTheme::Metrics().assetTileHeight * 2;
        std::size_t farVertices = 0;
        for (const auto& vertex : body->DrawList->VtxBuffer)
            if (vertex.pos.y < body->InnerClipRect.Min.y-margin || vertex.pos.y > body->InnerClipRect.Max.y+margin) ++farVertices;
        std::cout << "EDITOR_BROWSER_SCALE_MEASURE files=" << pressureCount << " median_draw_ms=" << times[2]
            << " vertices=" << body->DrawList->VtxBuffer.Size << " far_outside_view_vertices=" << farVertices << '\n';
        Check(farVertices == 0, "Project browser generated geometry for files far outside its viewport");
        const auto files = [](const auto& snapshot) {
            std::vector<std::size_t> result;
            for (std::size_t index=0;index<snapshot.entries.size();++index) if (!snapshot.entries[index].directory) result.push_back(index);
            return result;
        };
        auto fileIndices = files(*page);
        const auto point = [&](std::size_t ordinal) {
            auto* table = ImGui::TableFindByID(body->GetID("ProjectAssets"));
            Check(table && table->ColumnsCount>0, "Project assets lost their real table identity");
            const int column = static_cast<int>(ordinal % table->ColumnsCount);
            const std::size_t row = ordinal / table->ColumnsCount;
            const auto& style = ImGui::GetStyle(); const auto& metrics = VansEditorTheme::Metrics();
            const ImVec2 value(table->Columns[column].WorkMinX + metrics.assetTileWidth*.5f,
                table->OuterRect.Min.y + static_cast<float>(row)*(metrics.assetTileHeight+style.CellPadding.y*2) + style.CellPadding.y + metrics.assetTileHeight*.5f);
            Check(body->InnerClipRect.Contains(value), "Expected Project tile was outside the actual visible grid");
            return value;
        };
        const auto click = [&](std::size_t ordinal) {
            const auto hit = point(ordinal); io.AddMousePosEvent(hit.x,hit.y); draw();
            io.AddMouseButtonEvent(0,true); draw(); io.AddMouseButtonEvent(0,false); draw();
            Check(VansEditorSelectionService::Get().AssetPath()==page->entries[fileIndices[ordinal]].path,
                "Clipped Project grid selected a different file than its real tile");
        };
        const auto wheel = [&](float delta) {
            const auto hit = body->InnerRect.GetCenter(); io.AddMousePosEvent(hit.x,hit.y); draw();
            io.AddMouseWheelEvent(0,delta); for (int frame=0;frame<4;++frame) draw();
        };
        click(0); wheel(-1000000); Check(body->Scroll.y>0,"Project pressure lost wheel input"); click(fileIndices.size()-1);
        wheel(1000000); Check(body->Scroll.y<=1,"Project pressure could not return to the first row");
        const auto sourceOrdinal = std::find_if(fileIndices.begin(),fileIndices.end(),[&](std::size_t index) { return !page->entries[index].assetGuid.empty(); });
        Check(sourceOrdinal!=fileIndices.end(), "Pressure fixture has no real imported drag source");
        const std::size_t dragOrdinal = static_cast<std::size_t>(sourceOrdinal-fileIndices.begin());
        const auto sourcePath = page->entries[*sourceOrdinal].path;
        const auto hit = point(dragOrdinal); io.AddMousePosEvent(hit.x,hit.y); draw();
        io.AddMouseButtonEvent(0,true); draw(); io.AddMousePosEvent(hit.x+30,hit.y+12); draw(); draw();
        const auto expectPayload = [&] {
            const auto* payload = ImGui::GetDragDropPayload(); EditorObjectHandle object;
            Check(payload && payload->IsDataType(VansObjectReferenceDragPayloadType) &&
                TryDeserializeEditorObjectHandle(payload->Data,static_cast<std::size_t>(payload->DataSize),object) &&
                object.domain==EditorObjectDomain::ProjectAsset && fs::path(object.path)==sourcePath,
                "Project drag lost or changed its actual typed asset identity");
        };
        expectPayload(); io.AddMouseWheelEvent(0,-1000000); for (int frame=0;frame<5;++frame) draw();
        Check(body->Scroll.y>0,"Project drag did not exercise source clipping"); expectPayload();
        struct LiveFiles { std::vector<fs::path> paths; ~LiveFiles() { for (const auto& path:paths) {
            std::error_code error; fs::remove(path,error); if(error) std::cerr<<"Browser live fixture cleanup failed: "<<error.message()<<'\n'; } } } live;
        auto* table=ImGui::TableFindByID(body->GetID("ProjectAssets"));
        for (int index=0;index<table->ColumnsCount+1;++index)
        {
            const auto path=directory/("_live_scale_"+VansAssetGuid::New().ToString()+".pressure");
            Check(!fs::exists(path),"Live browser pressure file already exists");
            std::ofstream output(path); Check(output.good(),"Live browser pressure file creation failed"); live.paths.push_back(path);
        }
        const auto previousPage=page;
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(std::chrono::steady_clock::now()<until)
        {
            page=api.GetProjectDirectorySnapshot(directory);
            if(page!=previousPage) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        Check(page!=previousPage && page->entries.size()==previousPage->entries.size()+live.paths.size(),
            "Actual directory publication did not invalidate the large page");
        for(int frame=0;frame<4;++frame)draw(); expectPayload();
        io.AddMouseButtonEvent(0,false); for(int frame=0;frame<3;++frame)draw();
        Check(ImGui::GetDragDropPayload()==nullptr,"Completed Project drag retained its payload");
        fileIndices=files(*page); wheel(-1000000); click(fileIndices.size()-1);
        for(const auto& path:live.paths) { std::error_code failure; Check(fs::remove(path,failure)&&!failure,"Live browser fixture deletion failed"); }
        live.paths.clear();
        project.CloseProject(); for(int frame=0;frame<3;++frame)draw();
        const auto reopened=project.OpenProject(request); Check(reopened.m_Opened,reopened.m_Message.c_str());
        for(int frame=0;frame<4;++frame)draw();
        page=api.GetProjectDirectorySnapshot(directory); fileIndices=files(*page);
        wheel(1000000); click(0);
        std::cout<<"EDITOR_BROWSER_SCALE_PASS files=100000 actual_window_frames="<<frames
            <<" selection=first+last wheel=both drag=offscreen+page_revision page_invalidation=actual root_switch=close+reopen scope=cpu_ui_only\n";
        return true;
    }
    catch(const std::exception& exception)
    { std::cerr<<"EDITOR_BROWSER_SCALE_FAIL "<<exception.what()<<'\n';return false; }
}

bool TestEditorTimelineScaleContract()
{
    try
    {
        using namespace Vans;
        using namespace VansGraphics;
        VANS_INIT_MAIN_THREAD();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        VansTimelineAsset asset;
        asset.durationTicks = 500000;
        asset.playbackRange = asset.workRange = {0, asset.durationTicks};
        VansTimelineBinding binding;
        binding.id = "scale-binding";
        binding.stableId = VansMakeStableId<VansTimelineBindingTag>(binding.id);
        binding.targetGuid = "scale-entity";
        asset.bindings.push_back(binding);
        for (std::size_t trackIndex = 0; trackIndex < 200; ++trackIndex)
        {
            const auto suffix = std::to_string(trackIndex);
            VansTimelineTrack track;
            track.id = "track-" + suffix;
            track.name = u8"压力轨道" + suffix;
            track.type = VansTimelineTrackTypeRef::FromName(std::string(TimelineNames::Transform));
            track.bindingId = binding.id;
            track.extensionData = VansSerializedValue::Object({});
            VansTimelineSection section;
            section.id = "section-" + suffix;
            section.name = "Scale section";
            section.durationTicks = section.sourceOutTick = asset.durationTicks;
            VansTimelineChannel channel;
            channel.id = "channel-" + suffix;
            channel.name = "position";
            channel.type = VansTimelineValueType::Vec3;
            for (std::size_t key = 0; key < 500; ++key)
                channel.keys.push_back({"key-" + suffix + "-" + std::to_string(key),
                    static_cast<VansTimelineTick>(key * 1000), VansTimelineVec3{{static_cast<double>(key), 2, 3}},
                    VansTimelineInterpolation::Linear});
            section.channels.push_back(std::move(channel));
            track.sections.push_back(std::move(section));
            asset.tracks.push_back(std::move(track));
        }
        auto& registry = VansAssetDocumentRegistry::Get();
        struct ClearDocuments { ~ClearDocuments() { VansAssetDocumentRegistry::Get().Clear(); } } clearDocuments;
        const auto path = std::filesystem::temp_directory_path() / ("ForestTimelineScale-" + VansAssetGuid::New().ToString() + ".vtimeline");
        std::string error;
        auto document = registry.CreateInMemory(path, VansTimelineSerialization::EncodeSerialized(asset),
            VansSerializedValue::Object({}), false, error);
        Check(document != nullptr, error.c_str());
        const auto originalRevision = document->sourceDocument.CurrentStateId();
        const auto previous = ImGui::GetCurrentContext();
        const auto release = [previous](ImGuiContext* value) { ImGui::DestroyContext(value); ImGui::SetCurrentContext(previous); };
        std::unique_ptr<ImGuiContext, decltype(release)> context(ImGui::CreateContext(), release);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DeltaTime = 1.0f / 60;
        io.DisplaySize = ImVec2(1600, 1000);
        VansEditorConfiguration configuration;
        Check(VansEditorConfiguration::Load(VansEditorConfiguration::ResolveBuiltInPath(), configuration, error), error.c_str());
        VansEditorTheme::Apply(configuration, 1.5f);
        EditorAPI::EngineAPIImpl api;
        VansTimelineEditorWindow timeline;
        timeline.Open(path.u8string());
        int drawnFrames = 0;
        const auto draw = [&] {
            ImGui::NewFrame();
            ImGui::SetWindowPos("Timeline Properties", ImVec2(1070, 0), ImGuiCond_Always);
            ImGui::SetWindowSize("Timeline Properties", ImVec2(530, 900), ImGuiCond_Always);
            ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(1050, 900), ImGuiCond_Always);
            timeline.ShowWindow(api);
            ImGui::Render();
            ++drawnFrames;
        };
        for (int frame = 0; frame < 4; ++frame) draw();
        auto* shell = ImGui::FindWindowByName("Timeline Editor");
        const auto child = [](ImGuiWindow* parent, const char* name) -> ImGuiWindow* {
            if (parent) for (auto* window : GImGui->Windows)
                if (window->ParentWindow == parent && window->ChildId == parent->GetID(name)) return window;
            return nullptr;
        };
        auto* rows = child(child(shell, "Timeline.Outliner"), "Timeline.Outliner.Rows");
        auto* lanes = child(child(shell, "Timeline.Canvas"), "Timeline.Canvas.Rows");
        Check(timeline.IsOpen() && rows && lanes && rows->ScrollMax.y > 1000,
            "Large Timeline did not open the actual outliner and canvas");
        const auto begin = std::chrono::steady_clock::now();
        int peakVertices = 0;
        for (int frame = 0; frame < 20; ++frame)
        {
            draw();
            peakVertices = std::max(peakVertices, ImGui::GetDrawData()->TotalVtxCount);
        }
        const double drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        const auto wheel = [&](ImGuiWindow* pane, float delta, const char* stage) {
            const auto center = pane->InnerRect.GetCenter();
            io.AddMousePosEvent(center.x, center.y); draw();
            io.AddMouseWheelEvent(0, delta);
            for (int frame = 0; frame < 5; ++frame) draw();
            std::cout << "EDITOR_TIMELINE_SCALE_SCROLL stage=" << stage << " outliner=" << rows->Scroll.y << " canvas=" << lanes->Scroll.y << '\n';
            Check(std::abs(rows->Scroll.y - lanes->Scroll.y) <= 1,
                "Large Timeline lost outliner/canvas scroll synchronization");
            const float stable = rows->Scroll.y;
            for (int frame = 0; frame < 5; ++frame) draw();
            Check(std::abs(rows->Scroll.y - stable) <= 1 && std::abs(lanes->Scroll.y - stable) <= 1,
                "Large Timeline oscillated after wheel input ended");
        };
        wheel(rows, -100000, "outliner-bottom");
        Check(rows->Scroll.y > 0, "Large Timeline lost real outliner wheel input");
        wheel(lanes, 100000, "canvas-top");
        Check(rows->Scroll.y <= 1, "Large Timeline reverse canvas wheel did not return to the beginning");
        wheel(lanes, -42, "canvas-down");
        const float beforeUp = rows->Scroll.y;
        Check(beforeUp > 0, "Large Timeline lost real canvas wheel input");
        wheel(rows, 7, "outliner-up");
        Check(rows->Scroll.y < beforeUp, "Large Timeline reverse outliner wheel did not move upward");
        timeline.Close(); timeline.Open(path.u8string());
        for (int frame = 0; frame < 4; ++frame) draw();
        Check(rows->Scroll.y <= 1 && lanes->Scroll.y <= 1,
            "Large Timeline reopening retained the previous document scroll state");
        Check(document->sourceDocument.CurrentStateId() == originalRevision,
            "Large Timeline drawing or scrolling changed its authoring source");
        std::cout << "EDITOR_TIMELINE_SCALE_PASS tracks=200 keys=100000 real_window_frames=" << drawnFrames << " measured_frames=20 draw_total_ms="
            << drawMs << " peak_vertices=" << peakVertices << " wheel=actual scroll_sync=1 authoring_revision=unchanged scope=cpu_ui_only\n";
        timeline.Close();
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_TIMELINE_SCALE_FAIL " << error.what() << '\n';
        return false;
    }
}

bool TestEditorHierarchyScaleContract()
{
    try
    {
        using namespace Vans;
        using Value = VansSerializedValue;
        using Clock = std::chrono::steady_clock;
        const auto milliseconds = [](Clock::time_point begin) {
            return std::chrono::duration<double, std::milli>(Clock::now() - begin).count(); };
        const auto id = [](std::size_t index) {
            const auto suffix = std::to_string(index);
            return std::string("10000000-0000-0000-0000-") + std::string(12 - suffix.size(), '0') + suffix; };
        constexpr std::size_t count = 100000;
        std::vector<Value> entities;
        entities.reserve(count);
        for (std::size_t index = 0; index < count; ++index)
            entities.push_back(Value::Object({{"id", Value::String(id(index))},
                {"name", Value::String(u8"压力对象" + std::to_string(index))},
                {"parent", Value::Null()}, {"components", Value::Array({})}}));
        const SceneDocumentSnapshot original(std::make_shared<const Value>(
            Value::Object({{"entities", Value::Array(std::move(entities))}})), {}, {}, 1);
        VansHierarchyViewModel model;
        const auto coldBegin = Clock::now();
        Check(model.SetDocument(original) && model.UpdateVisibleRows(), "Large Hierarchy snapshot was not published");
        const double coldMs = milliseconds(coldBegin);
        Check(model.Nodes().size() == count && model.VisibleRows().size() == count &&
            model.FindVisibleRow(id(count - 1)) == count - 1, "Large Hierarchy omitted or reordered authoring entries");
        const auto* nodes = model.Nodes().data();
        const auto* rows = model.VisibleRows().data();
        const auto warmBegin = Clock::now();
        for (int frame = 0; frame < 60; ++frame)
            Check(!model.SetDocument(original) && !model.UpdateVisibleRows() &&
                model.Nodes().data() == nodes && model.VisibleRows().data() == rows,
                "Unchanged large Hierarchy rebuilt its snapshot or visible row cache");
        const double warmMs = milliseconds(warmBegin);
        const auto filterBegin = Clock::now();
        model.SetFilter(u8"压力对象99999");
        Check(model.UpdateVisibleRows() && model.VisibleRows().size() == 1 &&
            model.Nodes()[model.VisibleRows().front().node].key == id(count - 1),
            "Large Hierarchy search did not return the exact final entry");
        const double filterMs = milliseconds(filterBegin);
        auto changed = original.Root();
        SetSerializedObjectField(FindObjectField(changed, "entities")->arrayItems.back(),
            "name", Value::String("ChangedLast"));
        const SceneDocumentSnapshot revised(std::make_shared<const Value>(std::move(changed)), {}, {}, 2);
        Check(model.SetDocument(revised) && model.UpdateVisibleRows() && model.VisibleRows().empty(),
            "Large Hierarchy retained stale search rows after authoring publication");
        model.SetFilter("ChangedLast");
        Check(model.UpdateVisibleRows() && model.VisibleRows().size() == 1 &&
            ReadSerializedStringField(FindObjectField(original.Root(), "entities")->arrayItems.back(), "name") == u8"压力对象99999",
            "Large Hierarchy revision changed the prior immutable snapshot or lost the renamed entry");
        model.SetFilter({});
        Check(model.UpdateVisibleRows() && model.VisibleRows().size() == count &&
            !model.SetDocument(revised) && !model.UpdateVisibleRows(),
            "Large Hierarchy did not restore and retain its full visible row cache");
        std::cout << "EDITOR_HIERARCHY_SCALE_PASS entities=" << count
            << " warm_frames=60 cold_ms=" << coldMs << " warm_total_ms=" << warmMs
            << " filter_ms=" << filterMs << " revision=renamed_snapshot search=exact cache=stable scope=view_model_only\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_HIERARCHY_SCALE_FAIL " << error.what() << '\n';
        return false;
    }
}

bool TestParticleEditorContract()
{
    try
    {
        VANS_INIT_MAIN_THREAD();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Vans::EditorAPI::EngineAPIImpl api;
        TestAssetInspectorContract(api, true);
        TestEditorProjectContract(true);
        using namespace Vans::EditorAPI;
        using Value = Vans::VansSerializedValue;
        auto session = api.CreateParticlePreview();
        auto other = api.CreateParticlePreview();
        auto schema = api.GetParticleAuthoringSchema();
        {
            using namespace Vans;
            using namespace VansGraphics;
            auto preview=api.CreateParticlePreview();
            std::string issue;
            const auto* templates=FindObjectField(schema.defaults,"templates");
            Check(templates && templates->arrayItems.size()>=5,"Missing template library");
            for (const auto& preset:templates->arrayItems)
            {
                if (!preview->Compile(preset,issue)) throw std::runtime_error(issue);
                Check(preview->Tick(ParticlePreviewAction::Advance,.25f,issue) && preview->Snapshot().alive>0 &&
                    !preview->Snapshot().points.empty(),"Template did not produce preview geometry");
            }
            auto swirl=templates->arrayItems[4];
            const auto startPoint=preview->Snapshot().points.front().position;
            *FindSerializedPointer(swirl,"/graph/parameters/2/value/0")=Value::Float(.85f);
            Check(preview->Compile(swirl,issue) && preview->Tick(ParticlePreviewAction::Advance,.25f,issue) &&
                !preview->Snapshot().points.empty() && preview->Snapshot().bindings==3,"Swirl graph specialization failed");
            const auto moved=preview->Snapshot().points.front().position;
            Check(std::abs(std::hypot(startPoint.x-moved.x,startPoint.z-moved.z)-.5f)<.0001f,
                "GPU expression did not receive the blackboard radius");
            std::cout << "EDITOR_PARTICLE_GPU_TEMPLATE_PASS radiusDelta=0.5 bindings=3\n";
            auto root=templates->arrayItems[0];
            const auto expression=Value::Object({{"id",Value::Int(10)},{"op",Value::String("Add")},
                {"inputs",Value::Array({Value::Int(7),Value::Int(7)})}});
            FindSerializedPointer(root,"/graph/expressions")->arrayItems.push_back(expression);
            *FindSerializedPointer(root,"/graph/bindings/0/source")=Value::Int(10);
            const auto extra=Value::Object({{"id",Value::Int(11)},{"name",Value::String("Unused")},
                {"type",Value::String("Float")},{"value",Value::Float(1)}});
            FindSerializedPointer(root,"/graph/parameters")->arrayItems.push_back(extra);
            Check(ParticleGraphEdit::Prepare(root,issue),"Failed to prepare template");
            auto clip=ParticleGraphEdit::CopySubgraph(root,0);
            Check(FindSerializedPointer(clip,"/graph/parameters")->arrayItems.size()==2,
                "Copied unrelated graph inputs");
            Check(ParticleGraphEdit::InsertSubgraph(root,clip,issue) &&
                ParticleGraphEdit::InsertSubgraph(root,templates->arrayItems[2],issue),
                "Insertion failed");
            if (!preview->Compile(root,issue)) throw std::runtime_error(issue);
            Check(FindSerializedPointer(root,"/graph/parameters")->arrayItems.size()==7 &&
                FindSerializedPointer(root,"/graph/expressions")->arrayItems.size()==2 &&
                FindSerializedPointer(root,"/graph/bindings")->arrayItems.size()==6 &&
                FindSerializedPointer(root,"/graph/expressions/1/inputs/0")->intValue!=7 &&
                FindSerializedPointer(root,"/emitters/2/outputs")->arrayItems.size()==2 &&
                preview->Tick(ParticlePreviewAction::Advance,.25f,issue) && preview->Snapshot().alive==50,
                "Pasted graph lost expression links or stable IDs");
            const auto unchanged=root;
            const auto outputId=uint32_t(FindSerializedPointer(root,"/emitters/2/outputs/0/nodeId")->intValue);
            auto isolated=ParticleGraphEdit::OutputPreview(root,outputId);
            Check(!isolated.IsNull() && FindSerializedPointer(isolated,"/emitters")->arrayItems.size()==1 &&
                FindSerializedPointer(isolated,"/emitters/0/outputs")->arrayItems.size()==1 &&
                ParticleGraphEdit::OutputPreview(root,UINT32_MAX).IsNull() && preview->Compile(isolated,issue) &&
                SerializedValuesEqual(root,unchanged),"Isolated material preview lost bindings or edited the source");
            auto group=ParticleGraphEdit::CopyEffect(root);
            auto copy=templates->arrayItems[0];
            Check(ParticleGraphEdit::Prepare(copy,issue) && ParticleGraphEdit::InsertSubgraph(copy,group,issue) &&
                FindSerializedPointer(copy,"/emitters")->arrayItems.size()==4 && preview->Compile(copy,issue),
                "Group template did not preserve graph dependencies");
            const auto emitterId=uint32_t(FindSerializedPointer(copy,"/emitters/1/nodeId")->intValue);
            Check(!ParticleGraphEdit::SetCapacity(copy,emitterId,65537) &&
                ParticleGraphEdit::SetCapacity(copy,emitterId,128) && preview->Compile(copy,issue) &&
                preview->Snapshot().emitters.at(1).capacity==128,"Particle budget was ignored");
            *FindSerializedPointer(clip,"/graph/bindings/0/source")=Value::Int(123456);
            Check(!ParticleGraphEdit::InsertSubgraph(root,clip,issue) && SerializedValuesEqual(root,unchanged),
                "Invalid paste changed the target document");
            std::cout << "EDITOR_PARTICLE_TEMPLATE_PASS programs=" << templates->arrayItems.size() << " copy=1 prune=1 remap=1 rollback=1 isolate=1 group=1 budget=1\n";
        }
        auto source = *Vans::FindObjectField(schema.defaults, "asset");
        auto emitter = *Vans::FindObjectField(schema.defaults, "emitter");
        Vans::SetSerializedObjectField(emitter, "nodeId", Value::Int(1));
        Vans::SetSerializedObjectField(*Vans::FindSerializedPointer(emitter, "/outputs/0"),"nodeId",Value::Int(2));
        Vans::SetSerializedObjectField(source, "emitters", Value::Array({emitter}));
        Vans::SetSerializedObjectField(source, "graph", Value::Object({
            {"parameters",Value::Array({Value::Object({{"id",Value::Int(3)},{"name",Value::String("Rate")},
                {"type",Value::String("Float")},{"value",Value::Float(8)}})})},
            {"expressions",Value::Array({})},
            {"bindings",Value::Array({Value::Object({{"source",Value::Int(3)},{"target",Value::Int(1)},
                {"path",Value::String("/spawn/rate")}})})}}));
        std::string error;
        Check(session && other && session->Compile(source,error) && other->Compile(source,error),
              "Cannot open independent particle previews");
        const auto tick = [&](ParticlePreviewAction a, float dt)
        {
            Check(session->Tick(a,dt,error),"Particle preview tick rejected");
        };
        tick(ParticlePreviewAction::Advance, .5f);
        const auto half = session->Snapshot();
        Check(half.alive==4 && half.points.size()==4 && half.bindings==1 && half.seconds==.5f &&
              other->Snapshot().seconds==0 && other->Snapshot().alive==0, "Preview did not isolate its time or apply graph");
        tick(ParticlePreviewAction::Hold, .5f);
        Check(session->Snapshot().seconds==.5f,"Frozen preview advanced");
        {
            using namespace Vans;
            auto live=api.CreateParticlePreview();
            auto document=source;
            auto second=emitter;
            SetSerializedObjectField(second,"nodeId",Value::Int(12));
            SetSerializedObjectField(second,"name",Value::String("Control"));
            SetSerializedObjectField(*FindSerializedPointer(second,"/outputs/0"),"nodeId",Value::Int(13));
            FindObjectField(document,"emitters")->arrayItems.push_back(second);
            Check(live->Compile(document,error) && live->Tick(ParticlePreviewAction::Advance,.5f,error),
                  "Cannot prepare multi-emitter edit");
            const auto before=live->Snapshot();
            Check(before.emitters.size()==2 && before.emitters[0].outputs && before.emitters[1].capacity &&
                before.emitters[0].alive+before.emitters[1].alive==before.alive &&
                (before.emitters[0].gpu || !before.emitters[0].backendHint.empty()),
                "Particle graph backend diagnostics disagree with live emitters");
            auto* output=FindSerializedPointer(document,"/emitters/0/outputs/0");
            SetSerializedObjectField(*output,"textureGuid",Value::String("65ec1b56-1f3d-45f3-8f44-673f502a9211"));
            Check(live->Compile(document,error) && live->Snapshot().reusedEmitters==1 &&
                  live->Snapshot().continued && live->Snapshot().seconds==before.seconds &&
                  live->Snapshot().alive==before.alive && live->Snapshot().revision==before.revision+1,
                  "Editing one material discarded the running simulation or recompiled its neighbor");
            *FindSerializedPointer(document,"/graph/parameters/0/value")=Value::Float(12);
            Check(live->Compile(document,error) && live->Snapshot().reusedEmitters==1 &&
                  !live->Snapshot().continued && live->Snapshot().seconds==0,
                  "A spawn-rate change kept stale simulation state");
            std::cout<<"EDITOR_PARTICLE_INCREMENTAL_PASS emitters=2 reused=1 retainedSeconds=.5\n";
        }
        Vans::SetSerializedObjectField(*Vans::FindObjectField(source,"graph"),"layout",
            Value::Array({Value::Object({{"id",Value::Int(1)},{"x",Value::Int(-10)},{"y",Value::Int(25)}})}));
        Check(session->Compile(source,error) && session->Snapshot().revision==half.revision &&
            session->Snapshot().alive==half.alive,"Moving a node restarted simulation");
        *Vans::FindSerializedPointer(source,"/graph/parameters/0/value")=Value::Float(-1);
        Check(!session->Compile(source,error) && !error.empty() && session->Snapshot().alive==4,
            "An invalid edit replaced the last working preview");
        tick(ParticlePreviewAction::Seek, 8);
        Check(session->Snapshot().pending && session->Snapshot().alive==4, "A seek bypassed the shared worker budget");
        tick(ParticlePreviewAction::Hold,0);
        Check(!session->Snapshot().pending && std::abs(session->Snapshot().seconds-8)<0.001f,
            "A budgeted preview seek did not resume");
        tick(ParticlePreviewAction::Restart,0);
        tick(ParticlePreviewAction::Advance,1.f/60);
        Check(session->Snapshot().seconds>0 && session->Snapshot().seconds<.02f,"Preview single step failed");
        *Vans::FindSerializedPointer(source,"/graph/parameters/0/value")=Value::Float(8);
        auto& spawn=*Vans::FindSerializedPointer(source,"/emitters/0/spawn");
        Vans::SetSerializedObjectField(spawn,"type",Value::String("Event"));
        Vans::SetSerializedObjectField(spawn,"eventName",Value::String("Flash"));
        Vans::SetSerializedObjectField(spawn,"eventCount",Value::Int(7));
        Check(session->Compile(source,error) && session->Snapshot().events==std::vector<std::string>{"Flash"} &&
              !session->SendEvent("Missing",error) && session->SendEvent("Flash",error) &&
              session->Snapshot().alive==7 && session->Snapshot().seconds==0 && other->Snapshot().alive==0,
              "Preview event did not target only the selected effect");
        tick(ParticlePreviewAction::Restart,0);
        Check(!session->Snapshot().alive,"Restart replayed an external event");
        std::cout << "EDITOR_PARTICLE_EVENT_PASS frozen=1 isolated=1 restart=1\n";
        std::cout << "EDITOR_PARTICLE_PREVIEW_PASS isolated=2 linked=1 invalidRetained=1 layoutStable=1 seekBudget=1 step=1\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_PARTICLE_FAIL " << error.what() << '\n';
        return false;
    }
}

bool TestEditorSceneInteractionContract()
{
    try
    {
        VANS_INIT_MAIN_THREAD();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        TestHierarchyViewModelContract();
        TestPreparedScenePropertyContract();
        TestGafBreakpointPickerContract();
        Vans::EditorAPI::EngineAPIImpl pickingAPI;
        Vans::EditorAPI::EditorScenePickRequest pickingRequest;
        for (const auto state : {Vans::EditorAPI::EnginePlayState::Play, Vans::EditorAPI::EnginePlayState::Pause})
        {
            pickingAPI.SetPlayState(state);
            const auto result = pickingAPI.PickEditorScene(pickingRequest);
            Check(!result.success && result.message == "Scene picking is available only in Edit mode.",
                "Gameplay picking reached the scene geometry provider");
        }
        pickingAPI.SetPlayState(Vans::EditorAPI::EnginePlayState::Edit);
        Check(pickingAPI.PickEditorScene(pickingRequest).message == "Scene is not ready for picking.",
            "Returning to Edit mode did not restore the normal scene picking path");
        {
            const auto previousContext = ImGui::GetCurrentContext();
            const auto releaseContext = [previousContext](ImGuiContext* context)
            {
                ImGui::DestroyContext(context);
                ImGui::SetCurrentContext(previousContext);
            };
            std::unique_ptr<ImGuiContext, decltype(releaseContext)> context(ImGui::CreateContext(), releaseContext);
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1280, 720);
            io.DeltaTime = 1.0f / 60.0f;
            unsigned char* pixels = nullptr; int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            bool* consoleOpen = VansEditorWindow::WindowOpenState(VansEditorWindowId::Console);
            const bool oldConsoleOpen = *consoleOpen;
            struct RestoreConsole
            {
                bool* open; bool previous;
                ~RestoreConsole() { *open = previous; VansConsole::Get().Clear(); }
            } restoreConsole{consoleOpen, oldConsoleOpen};
            *consoleOpen = true;
            auto& console = VansConsole::Get();
            console.Clear();
            for (int index = 0; index < 2053; ++index)
            {
                std::string text = "row " + std::to_string(index);
                if (index % 17 == 0) text += "\nsecond line\nthird line";
                if (index == 2052) text += std::string(700, 'W');
                if (index % 3 == 0) console.LogScript(text); else console.LogEngine(text);
            }
            Check(console.GetEntries().size() == 2048 && console.GetEntries().front().message == "row 5",
                "Console FIFO retention changed");
            VansConsoleWindow consoleWindow;
            const auto findChild = [](const char* parentName)
            {
                ImGuiWindow* parent = ImGui::FindWindowByName(parentName);
                Check(parent && !parent->DC.ChildWindows.empty(), "Console child window was not submitted");
                return parent->DC.ChildWindows.front();
            };
            std::string clipboard;
            ImGui::GetPlatformIO().Platform_ClipboardUserData = &clipboard;
            ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext* context, const char* text) {
                *static_cast<std::string*>(context->PlatformIO.Platform_ClipboardUserData) = text;
            };
            const auto drawConsole = [&](bool collapsed, bool captureText = false)
            {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(600, 260), ImGuiCond_Always);
                ImGui::SetNextWindowCollapsed(collapsed, ImGuiCond_Always);
                if (captureText) ImGui::LogToClipboard();
                consoleWindow.ShowWindow(pickingAPI);
                if (captureText) ImGui::LogFinish();
                ImGui::Render();
            };
            drawConsole(false); drawConsole(false); drawConsole(false);
            const auto virtualSize = findChild("Console")->ContentSize;
            Check(findChild("Console")->Scroll.y > 0 && virtualSize.x > 1000,
                "Console lost auto-scroll or the horizontal extent of a clipped long message");
            // 原逐条布局作为行为参照，验证多行行高和完整滚动范围，不比较实现细节。
            for (int frame = 0; frame < 2; ++frame)
            {
                ImGui::NewFrame();
                ImGui::SetNextWindowSize(ImVec2(600, 260), ImGuiCond_Always);
                ImGui::Begin("ConsoleReference");
                ImGui::BeginChild("ReferenceRows", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
                for (const auto& entry : console.GetEntries())
                {
                    ImGui::TextDisabled("[%s]", entry.timestamp.c_str()); ImGui::SameLine();
                    ImGui::TextUnformatted(entry.type == VansConsoleLogType::Engine ? "[Engine]" : "[Script]");
                    ImGui::SameLine(); ImGui::TextUnformatted(entry.message.c_str());
                }
                ImGui::EndChild(); ImGui::End(); ImGui::Render();
            }
            const auto referenceSize = findChild("ConsoleReference")->ContentSize;
            Check(std::abs(virtualSize.x - referenceSize.x) < 1.0f &&
                std::abs(virtualSize.y - referenceSize.y) < 1.0f,
                "Console virtualization changed multiline layout or scrollbar ranges");
            auto* consoleChild = findChild("Console");
            drawConsole(true);
            Check(consoleChild->LastFrameActive < ImGui::GetFrameCount(),
                "Collapsed Console still built its content");
            console.LogEngine(std::string(1000, 'W'));
            drawConsole(false); drawConsole(false);
            Check(console.GetEntries().size() == 2048 &&
                findChild("Console")->ContentSize.x > virtualSize.x,
                "Console append at its retention limit left a stale row layout");
            const float unscaledWidth = findChild("Console")->ContentSize.x;
            io.FontGlobalScale = 1.25f;
            drawConsole(false); drawConsole(false);
            Check(findChild("Console")->ContentSize.x > unscaledWidth * 1.2f,
                "Console font scaling did not invalidate its virtual layout");
            console.Clear(); drawConsole(false); drawConsole(false);
            Check(findChild("Console")->ContentSize.y < 1.0f,
                "Console clear retained a stale virtual scrollbar range");

            console.LogEngine(VansLogLevel::Error, "[ShaderHotReload] Example: fragment compile error\nline 23");
            console.LogEngine("[ShaderHotReload] Example: applied revision 2");
            console.LogScript("[Script] unrelated diagnostic");
            consoleWindow.OpenWithFilter("shaderhotreload");
            drawConsole(false); drawConsole(false, true);
            Check(clipboard.find("fragment compile error") != std::string::npos &&
                clipboard.find("line 23") != std::string::npos &&
                clipboard.find("applied revision 2") != std::string::npos &&
                clipboard.find("unrelated diagnostic") == std::string::npos,
                "Console text filter lost multiline Shader diagnostics or included unrelated entries");

            const auto* consoleParent = ImGui::FindWindowByName("Console");
            const auto& style = ImGui::GetStyle();
            const float frame = ImGui::GetFrameHeight();
            const float filter = ImGui::CalcTextSize(u8"全部来源").x + 2.0f * style.FramePadding.x + frame;
            const float follow = frame + style.ItemInnerSpacing.x + ImGui::CalcTextSize(u8"跟随").x;
            const auto start = consoleParent->DC.CursorStartPos;
            const ImVec2 copyPoint(start.x + 2.0f * filter + follow + 3.0f * style.ItemSpacing.x +
                0.5f * ImGui::CalcTextSize(u8"复制筛选结果").x, start.y + 0.5f * frame);
            clipboard.clear();
            io.AddMousePosEvent(copyPoint.x, copyPoint.y);
            drawConsole(false);
            io.AddMouseButtonEvent(0, true);
            drawConsole(false);
            io.AddMouseButtonEvent(0, false);
            drawConsole(false);
            Check(clipboard.find("[Engine] [Error] [ShaderHotReload] Example: fragment compile error\nline 23") !=
                std::string::npos && clipboard.find("[Engine] [Info] [ShaderHotReload] Example: applied revision 2") !=
                std::string::npos && clipboard.find("unrelated diagnostic") == std::string::npos,
                "Console copy did not emit full matching rows and severity to the clipboard");
            std::cout << "EDITOR_CONSOLE_FILTER_PASS case_insensitive multiline diagnostics copy_filtered\n";
        }
		std::filesystem::path sourceFile = std::filesystem::path(__FILE__);
		if (sourceFile.is_relative())
			sourceFile = std::filesystem::absolute(sourceFile);
		const std::filesystem::path engineRoot =
			sourceFile.parent_path().parent_path().parent_path();
		static_assert(std::is_base_of_v<IAudioEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IAnimationEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IAnimationPreviewEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IAssetAuthoringEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IAssetEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IGAFEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IGIEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IAIEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IMotionMatchingEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IParticleEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IPcgEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IPlayModeEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IProjectEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IReflectionProbeEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IRenderEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IRuntimeCommandHistoryEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IRuntimeFrameEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IRuntimePhysicsEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IRuntimeSceneEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<ISceneInteractionEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<ISceneSettingsEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IShaderEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IScriptLifecycleEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<ITerrainEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<ITimelineEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IUIEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IVehicleEditorAPI, IEngineEditorAPI>);
		static_assert(std::is_base_of_v<IWaterEditorAPI, IEngineEditorAPI>);
		VansEditorConfiguration editorConfiguration;
		std::string editorConfigurationError;
		const std::filesystem::path editorConfigurationPath =
			engineRoot / "EngineAssets" / "Editor" / "EditorConfiguration.json";
		Check(VansEditorConfiguration::Load(
			editorConfigurationPath, editorConfiguration, editorConfigurationError),
			editorConfigurationError.c_str());
		TestEditorPresentationContract(editorConfiguration);
		TestAnimationClipEventsPresentation(editorConfiguration);
		TestAnimGraphPresentationContract(editorConfiguration);
        TestAnimGraphNodeCatalogPresentation(editorConfiguration);
		TestTimelinePresentationContract(editorConfiguration);
		VansEditorWindowCatalog windowCatalog;
		VansEditorWindowCatalog independentWindowCatalog;
		windowCatalog.ApplyDefaults(editorConfiguration.windowDefaults);
		independentWindowCatalog.ApplyDefaults(editorConfiguration.windowDefaults);
		std::array<bool, static_cast<std::size_t>(VansEditorWindowId::Count)> seenWindowIds{};
		std::size_t generalWindowCount = 0;
		std::size_t animationWindowCount = 0;
		std::size_t renderingWindowCount = 0;
		std::size_t defaultOpenWindowCount = 0;
		for (const VansEditorWindowDescriptor& descriptor : VansEditorWindowCatalog::All())
		{
			const std::size_t index = static_cast<std::size_t>(descriptor.id);
			Check(index < seenWindowIds.size() && !seenWindowIds[index],
				"editor window catalog contains an invalid or duplicate id");
			seenWindowIds[index] = true;
			Check(!descriptor.configurationKey.empty() && !descriptor.menuLabel.empty(),
				"editor window catalog contains an empty configuration key or menu label");
			const bool defaultOpen = editorConfiguration.windowDefaults[index];
			defaultOpenWindowCount += defaultOpen ? 1u : 0u;
			switch (descriptor.menuGroup)
			{
			case VansEditorWindowMenuGroup::General: ++generalWindowCount; break;
			case VansEditorWindowMenuGroup::Animation: ++animationWindowCount; break;
			case VansEditorWindowMenuGroup::Rendering: ++renderingWindowCount; break;
			}
			Check(windowCatalog.IsOpen(descriptor.id) == defaultOpen,
				"editor window catalog did not apply configured default visibility");
		}
		Check(VansEditorWindowCatalog::All().size() == seenWindowIds.size() &&
			generalWindowCount == 9 && animationWindowCount == 2 && renderingWindowCount == 15 &&
			defaultOpenWindowCount == 1,
			"editor window catalog coverage or menu grouping changed unexpectedly");
		for (bool seen : seenWindowIds)
			Check(seen, "editor window catalog does not cover every window id");
		Check(!windowCatalog.IsOpen(VansEditorWindowId::Light) &&
			!windowCatalog.IsOpen(VansEditorWindowId::Scriptor) &&
			windowCatalog.IsOpen(VansEditorWindowId::Console) &&
			!windowCatalog.IsOpen(VansEditorWindowId::UIEditor) &&
			!windowCatalog.IsOpen(VansEditorWindowId::Water) &&
			!windowCatalog.IsOpen(VansEditorWindowId::Weather) &&
			!windowCatalog.IsOpen(VansEditorWindowId::Terrain) &&
			!windowCatalog.IsOpen(VansEditorWindowId::Profiler),
			"FrostEd initial scene workspace opened unrelated tools");
		*windowCatalog.OpenState(VansEditorWindowId::Profiler) = true;
		Check(windowCatalog.IsOpen(VansEditorWindowId::Profiler) &&
			!independentWindowCatalog.IsOpen(VansEditorWindowId::Profiler),
			"editor window visibility leaked between catalog instances");
		Check(editorConfiguration.fonts.sizePixels == 14.0f &&
			editorConfiguration.fonts.primaryCandidates == std::vector<std::string>{ "segoeui.ttf" } &&
			editorConfiguration.fonts.fallbackCandidates ==
				std::vector<std::string>{ "msyh.ttc", "simhei.ttf", "simsun.ttc" } &&
			editorConfiguration.style.windowPadding == std::array<float, 2>{ 5.0f, 5.0f } &&
			editorConfiguration.style.windowRounding == 0.0f &&
			editorConfiguration.toolbar.buttonWidth == 30.0f &&
			editorConfiguration.toolbar.buttonHeight == 26.0f &&
			editorConfiguration.toolbar.buttonSpacing == 3.0f &&
			editorConfiguration.packagePlatform == Vans::VansGamePackagePlatform::Windows,
			"built-in Editor configuration changed approved UI metrics or window/platform policy");
		std::ifstream editorConfigurationInput(editorConfigurationPath, std::ios::binary);
		nlohmann::ordered_json invalidEditorConfiguration =
			nlohmann::ordered_json::parse(editorConfigurationInput);
		invalidEditorConfiguration["windows"].erase("GI");
		VansEditorConfiguration rejectedConfiguration;
		Check(!VansEditorConfiguration::Decode(
			invalidEditorConfiguration.dump(), rejectedConfiguration, editorConfigurationError),
			"Editor configuration accepted a missing window default");
		std::ifstream secondEditorConfigurationInput(editorConfigurationPath, std::ios::binary);
		invalidEditorConfiguration = nlohmann::ordered_json::parse(secondEditorConfigurationInput);
		invalidEditorConfiguration["package"]["platform"] = "Unsupported";
		Check(!VansEditorConfiguration::Decode(
			invalidEditorConfiguration.dump(), rejectedConfiguration, editorConfigurationError),
			"Editor configuration accepted an unsupported package platform");
		std::ifstream layoutConfigurationInput(editorConfigurationPath, std::ios::binary);
		const auto approvedLayoutConfiguration=nlohmann::ordered_json::parse(layoutConfigurationInput);
		for (const auto* profile : {"graphLayout","terrainLayout","animationLayout"})
			for (int invalid=0;invalid<4;++invalid)
			{
				auto candidate=approvedLayoutConfiguration;
				auto& layout=candidate["style"][profile];
				if(invalid==0) layout.erase("leftRatio");
				if(invalid==1) layout["leftRatio"]=-0.1;
				if(invalid==2) {layout["leftRatio"]=.5;layout["rightRatio"]=.5;}
				if(invalid==3) layout["unusedRatio"]=.1;
				auto prior=editorConfiguration;
				Check(!VansEditorConfiguration::Decode(candidate.dump(),prior,editorConfigurationError) &&
					!editorConfigurationError.empty() && prior.style.graphLayout.leftRatio==editorConfiguration.style.graphLayout.leftRatio &&
					prior.style.terrainLayout.leftRatio==editorConfiguration.style.terrainLayout.leftRatio &&
					prior.style.animationLayout.leftRatio==editorConfiguration.style.animationLayout.leftRatio,
					"Invalid workspace layout partially replaced the active Editor configuration");
			}

		VansEditorWindowRegistry windowRegistry;
		auto& registryWindowA = windowRegistry.Add<RegistryWindowA>();
		auto& registryWindowB = windowRegistry.Add<RegistryWindowB>();
		Check(windowRegistry.Size() == 2 &&
			windowRegistry.All()[0].get() == &registryWindowA &&
			windowRegistry.All()[1].get() == &registryWindowB &&
			windowRegistry.Find<RegistryWindowA>() == &registryWindowA &&
			windowRegistry.Find<RegistryWindowB>() == &registryWindowB,
			"editor window registry changed insertion order or typed lookup");
		bool duplicateWindowRejected = false;
		try { windowRegistry.Add<RegistryWindowA>(); }
		catch (const std::logic_error&) { duplicateWindowRejected = true; }
		Check(duplicateWindowRejected && windowRegistry.Size() == 2,
			"editor window registry accepted a duplicate concrete window type");
		windowRegistry.Clear();
		Check(windowRegistry.Empty() && windowRegistry.Find<RegistryWindowA>() == nullptr,
			"editor window registry did not clear ordered and typed ownership together");

		std::array<bool, 21> seenAssetCreationKinds{};
		std::array<std::size_t, 5> assetMenuGroupCounts{};
		for (const VansEditorAssetMenuEntry& entry :
			VansEditorShellMenu::AssetCreationEntries())
		{
			const std::size_t kind = static_cast<std::size_t>(entry.kind);
			const std::size_t group = static_cast<std::size_t>(entry.group);
			Check(!entry.label.empty() && kind < seenAssetCreationKinds.size() &&
				!seenAssetCreationKinds[kind] && group < assetMenuGroupCounts.size(),
				"editor asset menu contains an empty label, duplicate kind, or invalid group");
			seenAssetCreationKinds[kind] = true;
			++assetMenuGroupCounts[group];
		}
		Check(assetMenuGroupCounts == std::array<std::size_t, 5>{ 1, 12, 3, 2, 3 } &&
            seenAssetCreationKinds[size_t(ProjectAssetCreationKind::Particle)],
			"editor asset menu changed its root/gameplay/rendering/animation/audio grouping");

		int packageBuildCalls = 0;
		bool packageBuildSucceeds = true;
		Vans::VansGamePackageRequest capturedPackageRequest;
		VansEditorPackageSession packageSession(
			[&](const Vans::VansGamePackageRequest& request)
			{
				++packageBuildCalls;
				capturedPackageRequest = request;
				Vans::VansGamePackageResult result;
				result.success = packageBuildSucceeds;
				result.message = packageBuildSucceeds ? "package complete" : "package failed";
				result.outputPath = "Builds/Test";
				return result;
			});
		VansEditorPackageContext packageContext;
		packageContext.request.projectRootPath = "D:/Project";
		packageContext.request.engineRootPath = "D:/Engine";
		packageContext.request.scenePath = "Scenes/Test.vscene";
		packageContext.sceneDirty = true;
		packageContext.assetsDirty = true;
		packageContext.projectDocumentsDirty = true;
		Check(packageSession.Execute(packageContext).outcome ==
			VansEditorPackageOutcome::DirtyScene && packageBuildCalls == 0,
			"package session did not reject dirty Scene before other documents");
		packageContext.sceneDirty = false;
		Check(packageSession.Execute(packageContext).outcome ==
			VansEditorPackageOutcome::DirtyAssets && packageBuildCalls == 0,
			"package session did not reject dirty assets before project documents");
		packageContext.assetsDirty = false;
		Check(packageSession.Execute(packageContext).outcome ==
			VansEditorPackageOutcome::DirtyProjectDocuments && packageBuildCalls == 0,
			"package session did not reject dirty project documents");
		packageContext.projectDocumentsDirty = false;
		Check(packageSession.Execute(packageContext).Succeeded() && packageBuildCalls == 1 &&
			capturedPackageRequest.projectRootPath == packageContext.request.projectRootPath &&
			capturedPackageRequest.engineRootPath == packageContext.request.engineRootPath &&
			capturedPackageRequest.scenePath == packageContext.request.scenePath,
			"package session did not forward the clean request to its build operation");
		packageContext.sceneDirty = true;
		const VansEditorPackageStatus& dirtyAfterSuccess = packageSession.Execute(packageContext);
		Check(dirtyAfterSuccess.outcome == VansEditorPackageOutcome::DirtyScene &&
			dirtyAfterSuccess.outputPath.empty() && packageBuildCalls == 1,
			"package session retained stale output or built after a dirty rejection");
		packageContext.sceneDirty = false;
		packageBuildSucceeds = false;
		const VansEditorPackageStatus& failedPackage = packageSession.Execute(packageContext);
		Check(failedPackage.outcome == VansEditorPackageOutcome::BuildFailed &&
			failedPackage.message == "package failed" &&
			failedPackage.outputPath == "Builds/Test" && packageBuildCalls == 2,
			"package session did not retain the builder failure result");

		const VansEditorPlayToolbarState unavailableEdit =
			VansEditorPlayToolbar::Resolve(EnginePlayState::Edit, false);
		const VansEditorPlayToolbarState editingToolbar =
			VansEditorPlayToolbar::Resolve(EnginePlayState::Edit, true);
		const VansEditorPlayToolbarState playingToolbar =
			VansEditorPlayToolbar::Resolve(EnginePlayState::Play, true);
		const VansEditorPlayToolbarState pausedToolbar =
			VansEditorPlayToolbar::Resolve(EnginePlayState::Pause, true);
		Check(!unavailableEdit.playEnabled && !unavailableEdit.pauseResumeEnabled &&
			!unavailableEdit.stopEnabled,
			"play toolbar enabled a command without a ready Scene");
		Check(editingToolbar.playEnabled && !editingToolbar.pauseResumeEnabled &&
			!editingToolbar.stopEnabled && !editingToolbar.showResume &&
			editingToolbar.pauseResumeCommand == VansEditorPlayCommand::Pause,
			"play toolbar changed Edit-state policy");
		Check(!playingToolbar.playEnabled && playingToolbar.pauseResumeEnabled &&
			playingToolbar.stopEnabled && !playingToolbar.showResume &&
			playingToolbar.pauseResumeCommand == VansEditorPlayCommand::Pause,
			"play toolbar changed Playing-state policy");
		Check(!pausedToolbar.playEnabled && pausedToolbar.pauseResumeEnabled &&
			pausedToolbar.stopEnabled && pausedToolbar.showResume &&
			pausedToolbar.pauseResumeCommand == VansEditorPlayCommand::Resume,
			"play toolbar changed Paused-state policy");

		VansEditorProjectSession projectSession;
		VansEditorDebugViewState debugViewState;
		VansEditorDebugViewState independentDebugViewState;
		Check(!debugViewState.wireframeMode && !debugViewState.vehicleDebugGizmos &&
			!debugViewState.hiZCullDebugVisualization && !debugViewState.skeletonDebugGizmos &&
			debugViewState.skeletonDebugSelectedOnly && !debugViewState.skeletonDebugShowNames &&
			debugViewState.skeletonDebugShowRetargetSource,
			"debug-view state changed the legacy defaults");
		debugViewState.skeletonDebugGizmos = true;
		Check(debugViewState.skeletonDebugGizmos && !independentDebugViewState.skeletonDebugGizmos,
			"debug-view state leaked between owners");

		VansEditorShellShortcutState shortcutState;
		shortcutState.editingMode = true;
		shortcutState.controlDown = true;
		shortcutState.shiftDown = true;
		shortcutState.sceneDocumentReady = true;
		shortcutState.canUndo = true;
		shortcutState.canRedo = true;
		shortcutState.savePressed = true;
		shortcutState.undoPressed = true;
		shortcutState.redoPressed = true;
		auto shortcut = VansEditorShellCommandController::ResolveShortcut(shortcutState);
		Check(shortcut.available && shortcut.command.type == VansEditorShellCommandType::SaveAll,
			"Shell shortcut changed Ctrl+Shift+S priority");
		shortcutState.shiftDown = false;
		shortcut = VansEditorShellCommandController::ResolveShortcut(shortcutState);
		Check(shortcut.available && shortcut.command.type == VansEditorShellCommandType::SaveScene,
			"Shell shortcut changed Ctrl+S priority");
		shortcutState.savePressed = false;
		shortcut = VansEditorShellCommandController::ResolveShortcut(shortcutState);
		Check(shortcut.available && shortcut.command.type == VansEditorShellCommandType::Undo,
			"Shell shortcut changed Ctrl+Z priority");
		shortcutState.undoPressed = false;
		shortcut = VansEditorShellCommandController::ResolveShortcut(shortcutState);
		Check(shortcut.available && shortcut.command.type == VansEditorShellCommandType::Redo,
			"Shell shortcut changed Ctrl+Y routing");
		shortcutState.wantTextInput = true;
		Check(!VansEditorShellCommandController::ResolveShortcut(shortcutState).available,
			"Shell shortcut ignored text-input capture");

		std::vector<std::string> shellCommandSteps;
		VansEditorShellCommandOperations shellCommandOperations;
		shellCommandOperations.executeAuthoringCommand = [&](VansEditorAuthoringCommand command)
		{
			shellCommandSteps.push_back("authoring:" + std::to_string(static_cast<int>(command)));
		};
		shellCommandOperations.requestAssetCreation = [&](ProjectAssetCreationKind kind)
		{
			shellCommandSteps.push_back("asset:" + std::to_string(static_cast<int>(kind)));
		};
		shellCommandOperations.undo = [&] { shellCommandSteps.push_back("undo"); };
		shellCommandOperations.redo = [&] { shellCommandSteps.push_back("redo"); };
		shellCommandOperations.setSceneAnimationPreviewOpen = [&](bool open)
		{
			shellCommandSteps.push_back(open ? "preview:open" : "preview:close");
		};
		shellCommandOperations.openSelectedAnimationGraph = [&]
		{
			shellCommandSteps.push_back("animation:open");
		};
		Check(VansEditorShellCommandController::Execute(
			{ VansEditorShellCommandType::SaveAll }, shellCommandOperations) &&
			VansEditorShellCommandController::Execute(
				{ VansEditorShellCommandType::Undo }, shellCommandOperations) &&
			VansEditorShellCommandController::Execute(
				{ VansEditorShellCommandType::Redo }, shellCommandOperations) &&
			VansEditorShellCommandController::Execute(
				{ VansEditorShellCommandType::SetSceneAnimationPreviewOpen,
					ProjectAssetCreationKind::Timeline, true }, shellCommandOperations) &&
			VansEditorShellCommandController::Execute(
				{ VansEditorShellCommandType::OpenSelectedAnimationGraph }, shellCommandOperations),
			"Shell command controller rejected configured operations");
		Check(shellCommandSteps == std::vector<std::string>{
			"authoring:" + std::to_string(static_cast<int>(VansEditorAuthoringCommand::SaveAll)),
			"undo", "redo", "preview:open", "animation:open" },
			"Shell command controller changed semantic dispatch order");
		Check(!VansEditorShellCommandController::Execute(
			{ VansEditorShellCommandType::CreateAsset }, {}),
			"Shell command controller accepted a missing operation");

		Check(!projectSession.IsLoaded() && !projectSession.HasPendingRequest() &&
			projectSession.Selector() == nullptr,
			"project session did not start empty");
		projectSession.Initialize();
		Check(projectSession.Selector() != nullptr && !projectSession.IsLoaded(),
			"project session did not initialize its selector in unloaded state");
		projectSession.QueueOpen("D:/Projects/Existing");
		const VansEditorPendingProjectRequest openRequest = projectSession.TakePendingRequest();
		Check(!openRequest.createNew && openRequest.projectPath == "D:/Projects/Existing" &&
			openRequest.projectName.empty() && !projectSession.HasPendingRequest(),
			"project session changed open-request take semantics");
		projectSession.QueueCreate("D:/Projects/New", "NewProject");
		const VansEditorPendingProjectRequest createRequest = projectSession.TakePendingRequest();
		Check(createRequest.createNew && createRequest.projectPath == "D:/Projects/New" &&
			createRequest.projectName == "NewProject" && !projectSession.HasPendingRequest(),
			"project session changed create-request take semantics");
		projectSession.MarkLoaded(true);
		projectSession.QueueOpen("D:/Projects/Replacement");
		projectSession.Shutdown();
		Check(!projectSession.IsLoaded() && !projectSession.HasPendingRequest() &&
			projectSession.Selector() == nullptr,
			"project session shutdown retained selector, loaded, or pending state");

		VansEditorSceneLoadSession sceneLoadSession;
		Check(sceneLoadSession.CurrentScenePath().empty() &&
			!sceneLoadSession.HasPendingRequest() &&
			sceneLoadSession.PendingMode() == RuntimeSceneLoadMode::Editor,
			"Scene load session did not start in empty Editor mode");
		sceneLoadSession.Request(RuntimeSceneLoadMode::Runtime, "Scenes/Play.vscene");
		Check(sceneLoadSession.HasPendingRequest() &&
			sceneLoadSession.PendingPath() == "Scenes/Play.vscene" &&
			sceneLoadSession.PendingMode() == RuntimeSceneLoadMode::Runtime,
			"Scene load session changed explicit-mode request state");
		sceneLoadSession.ClearPending();
		sceneLoadSession.Request("Scenes/Next.vscene");
		Check(sceneLoadSession.PendingPath() == "Scenes/Next.vscene" &&
			sceneLoadSession.PendingMode() == RuntimeSceneLoadMode::Runtime,
			"Scene path-only request did not preserve the legacy pending mode");
		sceneLoadSession.MarkLoaded(sceneLoadSession.PendingPath());
		sceneLoadSession.ClearPending();
		Check(sceneLoadSession.CurrentScenePath() == "Scenes/Next.vscene" &&
			!sceneLoadSession.HasPendingRequest(),
			"Scene load session did not separate committed and pending paths");
		sceneLoadSession.Reset();
		Check(sceneLoadSession.CurrentScenePath().empty() &&
			!sceneLoadSession.HasPendingRequest() &&
			sceneLoadSession.PendingMode() == RuntimeSceneLoadMode::Editor,
			"Scene load session reset retained path or mode state");

		std::vector<std::string> sceneLoadSteps;
		bool sceneDocumentLoadSucceeds = true;
		bool prefabRefreshSucceeds = true;
		VansEditorRuntimeSceneLoadStatus runtimeSceneLoadStatus{true, 73};
		VansEditorSceneLoadOperations sceneLoadOperations;
		sceneLoadOperations.clearPendingRequest = [&]
		{
			sceneLoadSteps.push_back("request:clear");
		};
		sceneLoadOperations.prepareDocument = [&](const std::string& path)
		{
			sceneLoadSteps.push_back("document:prepare:" + path);
			return sceneDocumentLoadSucceeds;
		};
		sceneLoadOperations.refreshPrefabView = [&]
		{
			sceneLoadSteps.push_back("prefab:refresh");
			return prefabRefreshSucceeds;
		};
		sceneLoadOperations.loadRuntimeScene = [&](RuntimeSceneLoadMode mode)
		{
			sceneLoadSteps.push_back(mode == RuntimeSceneLoadMode::Editor
				? "runtime:load:editor" : "runtime:load:play");
			return runtimeSceneLoadStatus;
		};
		sceneLoadOperations.markLoaded = [&](const std::string& path)
		{
			sceneLoadSteps.push_back("loaded:" + path);
		};
		sceneLoadOperations.commitPreparedDocument = [&]
		{
			sceneLoadSteps.push_back("document:commit");
		};
		sceneLoadOperations.detachEditorViewportCameras = [&]
		{
			sceneLoadSteps.push_back("camera:detach");
		};
        sceneLoadOperations.pauseRuntimePhysics=[&] {sceneLoadSteps.push_back("physics:pause");};
		sceneLoadOperations.setTimePaused = [&](bool paused)
		{
			sceneLoadSteps.push_back(paused ? "time:paused" : "time:running");
		};
		sceneLoadOperations.installRuntimeVehiclePhysicsStepCallback = [&]
		{
			sceneLoadSteps.push_back("vehicle:install");
		};
		sceneLoadOperations.startRuntimePhysicsIfNeeded = [&]
		{
			sceneLoadSteps.push_back("physics:start");
		};
		sceneLoadOperations.setPlayState = [&](EnginePlayState state)
		{
			sceneLoadSteps.push_back("state:" + std::to_string(static_cast<int>(state)));
		};
		sceneLoadOperations.setCurrentProjectScenePath = [&](const std::string& path)
		{
			sceneLoadSteps.push_back("project_scene:" + path);
		};
		sceneLoadOperations.logInfo = [&](const std::string& message)
		{
			sceneLoadSteps.push_back("info:" + message);
		};
		sceneLoadOperations.logWarning = [&](const std::string& message)
		{
			sceneLoadSteps.push_back("warning:" + message);
		};
		sceneLoadOperations.logError = [&](const std::string& message)
		{
			sceneLoadSteps.push_back("error:" + message);
		};

		VansEditorSceneLoadContext sceneLoadContext;
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) == VansEditorSceneLoadOutcome::NoRequest &&
			sceneLoadSteps.empty(),
			"Scene load controller changed the empty-request no-op");
		sceneLoadContext.pendingScenePath = "Scenes/Next.vscene";
		sceneLoadContext.hasPrefabSession = true;
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::RejectedPrefabSession &&
			sceneLoadSteps == std::vector<std::string>{
				"warning:[Prefab] Close Prefab mode before switching scenes or playing",
				"request:clear" },
			"Scene load controller changed the Prefab rejection order");
		sceneLoadSteps.clear();
		sceneLoadContext.hasPrefabSession = false;
		sceneLoadContext.sceneDirty = true;
		sceneLoadContext.currentScenePath = "Scenes/Current.vscene";
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::RejectedDirtyScene &&
			sceneLoadSteps == std::vector<std::string>{
				"warning:[Editor] Scene switch cancelled: save or undo current scene changes first",
				"request:clear" },
			"Scene load controller changed the dirty-Scene rejection order");
		sceneLoadSteps.clear();
		sceneLoadContext.sceneDirty = false;
		sceneLoadContext.currentScenePath.clear();
		sceneDocumentLoadSucceeds = false;
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::DocumentLoadFailed &&
			sceneLoadSteps == std::vector<std::string>{
				"info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Editor]",
				"document:prepare:Scenes/Next.vscene",
				"error:[Editor] Scene document validation failed before runtime scene switch: Scenes/Next.vscene",
				"request:clear" },
			"Scene load controller changed document failure cleanup");
		sceneLoadSteps.clear();
		sceneDocumentLoadSucceeds = true;
		sceneLoadContext.canReuseCurrentDocument = true;
		prefabRefreshSucceeds = false;
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::PrefabRefreshFailed &&
			sceneLoadSteps == std::vector<std::string>{
				"info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Editor]",
				"prefab:refresh", "request:clear" },
			"Scene load controller changed Prefab refresh failure cleanup");
		sceneLoadSteps.clear();
		prefabRefreshSucceeds = true;
		runtimeSceneLoadStatus = {false, 0};
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::RuntimeLoadFailed &&
			sceneLoadSteps == std::vector<std::string>{
				"info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Editor]",
				"prefab:refresh", "runtime:load:editor",
				"error:[Editor] Runtime scene load request failed: Scenes/Next.vscene",
				"request:clear" },
			"Scene load controller published state after Runtime load failure");
        for(const auto mode:{RuntimeSceneLoadMode::Editor,RuntimeSceneLoadMode::Runtime})
        for(const auto state:{RuntimeSceneLoadFinalState::Unchanged,RuntimeSceneLoadFinalState::Ready,RuntimeSceneLoadFinalState::Empty})
        {
            sceneLoadSteps.clear();sceneLoadContext.mode=mode;
            runtimeSceneLoadStatus={false,0u,state};
            const auto outcome=VansEditorSceneLoadController::Execute(sceneLoadContext,sceneLoadOperations);
            const bool runtime=mode==RuntimeSceneLoadMode::Runtime;
            std::vector<std::string> expected{
                std::string("info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=")+(runtime ? "Runtime]" : "Editor]"),
                "prefab:refresh",runtime ? "runtime:load:play" : "runtime:load:editor",
                "error:[Editor] Runtime scene load request failed: Scenes/Next.vscene"};
            if(state==RuntimeSceneLoadFinalState::Empty)
            {
                expected.push_back("physics:pause");expected.push_back("camera:detach");expected.push_back("time:paused");
                expected.push_back("state:"+std::to_string(static_cast<int>(EnginePlayState::Edit)));
            }
            expected.push_back("request:clear");
            Check(outcome==VansEditorSceneLoadOutcome::RuntimeLoadFailed && sceneLoadSteps==expected,
                "Empty runtime did not recover to Edit, or a preserved runtime was changed");
        }
        sceneLoadContext.mode=RuntimeSceneLoadMode::Editor;
        std::cout<<"EDITOR_SCENE_FAILURE_RECOVERY_PASS modes=2 states=3 emptyRecovered=2 preserved=4\n";
		sceneLoadSteps.clear();
		sceneLoadContext.canReuseCurrentDocument = false;
		runtimeSceneLoadStatus = {true, 73};
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::LoadedEditor &&
			sceneLoadSteps == std::vector<std::string>{
				"info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Editor]",
				"document:prepare:Scenes/Next.vscene", "runtime:load:editor",
				"loaded:Scenes/Next.vscene", "document:commit",
				"info:[SceneDocument] Document ready: Scenes/Next.vscene [revision=73]",
				"camera:detach", "time:paused",
				"state:" + std::to_string(static_cast<int>(EnginePlayState::Edit)),
				"project_scene:Scenes/Next.vscene", "request:clear" },
			"Scene load controller changed Editor publish/mode ordering");
		sceneLoadSteps.clear();
		sceneLoadContext.mode = RuntimeSceneLoadMode::Runtime;
		sceneLoadContext.canReuseCurrentDocument = true;
		Check(VansEditorSceneLoadController::Execute(
			sceneLoadContext, sceneLoadOperations) ==
				VansEditorSceneLoadOutcome::LoadedRuntime &&
			sceneLoadSteps == std::vector<std::string>{
				"info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Runtime]",
				"prefab:refresh", "runtime:load:play", "loaded:Scenes/Next.vscene",
				"time:running", "vehicle:install", "physics:start",
				"state:" + std::to_string(static_cast<int>(EnginePlayState::Play)),
				"info:[Editor] Scene started playing (Runtime mode)",
				"project_scene:Scenes/Next.vscene", "request:clear" },
			"Scene load controller changed Runtime publish/mode ordering");

		sceneLoadSteps.clear();
        sceneLoadContext.sceneDirty = true;
        sceneLoadContext.playTransition = true;
        Check(VansEditorSceneLoadController::Execute(sceneLoadContext, sceneLoadOperations) ==
                VansEditorSceneLoadOutcome::InvalidOperations && sceneLoadSteps.empty(),
            "Play transition accepted the edit document");
        sceneLoadContext.canReuseCurrentDocument = false;
        Check(VansEditorSceneLoadController::Execute(sceneLoadContext, sceneLoadOperations) ==
                VansEditorSceneLoadOutcome::LoadedRuntime &&
            sceneLoadSteps == std::vector<std::string>{
                "info:[Editor] Loading deferred scene: Scenes/Next.vscene [mode=Runtime]",
                "document:prepare:Scenes/Next.vscene", "runtime:load:play",
                "time:running", "vehicle:install", "physics:start",
                "state:" + std::to_string(static_cast<int>(EnginePlayState::Play)),
                "info:[Editor] Scene started playing (Runtime mode)", "request:clear" },
            "Play transition changed the open document, path, or runtime startup order");
        std::cout << "PLAY_TRANSITION_PASS editDocument=preserved projectScene=preserved\n";

        std::vector<std::string> authoringCommandSteps;
		bool prefabSaveSucceeds = true;
		bool sceneSaveSucceeds = true;
		bool projectSaveSucceeds = true;
		VansEditorAuthoringSaveStatus selectedAssetSaveStatus{true, true};
		VansEditorAuthoringSaveStatus allAssetSaveStatus{true, true};
		VansEditorAuthoringCommandOperations authoringCommandOperations;
		authoringCommandOperations.savePrefab = [&]
		{
			authoringCommandSteps.push_back("save:prefab");
			return prefabSaveSucceeds;
		};
		authoringCommandOperations.saveSceneAndOwnedAssets = [&]
		{
			authoringCommandSteps.push_back("save:scene");
			return sceneSaveSucceeds;
		};
		authoringCommandOperations.saveSelectedAsset = [&]
		{
			authoringCommandSteps.push_back("save:selected_asset");
			return selectedAssetSaveStatus;
		};
		authoringCommandOperations.saveAllDirtyAssets = [&]
		{
			authoringCommandSteps.push_back("save:all_assets");
			return allAssetSaveStatus;
		};
		authoringCommandOperations.saveProjectDocuments = [&]
		{
			authoringCommandSteps.push_back("save:project");
			return projectSaveSucceeds;
		};
		authoringCommandOperations.reloadCurrentSceneForEditing = [&]
		{
			authoringCommandSteps.push_back("scene:reload");
		};
		authoringCommandOperations.requestExit = [&]
		{
			authoringCommandSteps.push_back("exit:request");
		};
		authoringCommandOperations.logWarning = [&](const std::string& message)
		{
			authoringCommandSteps.push_back("warning:" + message);
		};
		VansEditorAuthoringCommandContext authoringCommandContext;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveScene,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::Executed &&
			authoringCommandSteps == std::vector<std::string>{"save:scene"},
			"authoring command router changed normal Scene save dispatch");
		authoringCommandSteps.clear();
		authoringCommandContext.hasPrefabSession = true;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveScene,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::Executed &&
			authoringCommandSteps == std::vector<std::string>{"save:prefab"},
			"authoring command router bypassed the Prefab save branch");
		authoringCommandSteps.clear();
		authoringCommandContext.hasPrefabSession = false;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveAsset,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::Executed &&
			authoringCommandSteps == std::vector<std::string>{
				"save:selected_asset", "scene:reload" },
			"authoring command router changed selected Asset reload policy");
		authoringCommandSteps.clear();
		authoringCommandContext.assetsDirty = true;
		authoringCommandContext.projectDocumentsDirty = true;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveAll,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::Executed &&
			authoringCommandSteps == std::vector<std::string>{
				"save:scene", "save:all_assets", "scene:reload", "save:project" },
			"authoring command router changed Save All ordering");
		authoringCommandSteps.clear();
		allAssetSaveStatus = {false, false};
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveAll,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::SaveFailed &&
			authoringCommandSteps == std::vector<std::string>{
				"save:scene", "save:all_assets", "save:project" },
			"authoring command router stopped before Project save after Asset failure");
		authoringCommandSteps.clear();
		allAssetSaveStatus = {true, true};
		sceneSaveSucceeds = false;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::SaveAll,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::SaveFailed &&
			authoringCommandSteps == std::vector<std::string>{"save:scene"},
			"authoring command router continued Save All after Scene failure");
		sceneSaveSucceeds = true;
		authoringCommandSteps.clear();
		authoringCommandContext.sceneDirty = true;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::Exit,
			authoringCommandContext,
			authoringCommandOperations) ==
				VansEditorAuthoringCommandOutcome::ExitRejectedDirtyScene &&
			authoringCommandSteps == std::vector<std::string>{
				"warning:[Editor] Exit cancelled: save or undo current scene changes first" },
			"authoring command router changed exit dirty priority");
		authoringCommandSteps.clear();
		authoringCommandContext.sceneDirty = false;
		authoringCommandContext.assetsDirty = false;
		authoringCommandContext.projectDocumentsDirty = false;
		Check(VansEditorAuthoringCommandController::Execute(
			VansEditorAuthoringCommand::Exit,
			authoringCommandContext,
			authoringCommandOperations) == VansEditorAuthoringCommandOutcome::Executed &&
			authoringCommandSteps == std::vector<std::string>{"exit:request"},
			"authoring command router rejected a clean exit");

		std::vector<std::string> projectSwitchSteps;
		Vans::EditorAPI::ProjectOpenRequest capturedProjectOpenRequest;
		bool projectOpenSucceeds = true;
		VansEditorProjectSwitchOperations projectSwitchOperations;
		projectSwitchOperations.clearPendingRequest = [&]
		{
			projectSwitchSteps.push_back("request:clear");
		};
		projectSwitchOperations.setTimePaused = [&](bool paused)
		{
			projectSwitchSteps.push_back(paused ? "time:paused" : "time:running");
		};
		projectSwitchOperations.pauseRuntimePhysics = [&] { projectSwitchSteps.push_back("physics:paused"); };
		projectSwitchOperations.unloadRuntimeScene = [&] { projectSwitchSteps.push_back("runtime:scene_unload"); };
		projectSwitchOperations.unloadRuntimeProjectResources = [&] { projectSwitchSteps.push_back("runtime:project_unload"); };
		projectSwitchOperations.closeProject = [&] { projectSwitchSteps.push_back("project:close"); };
		projectSwitchOperations.clearAssetHistories = [&] { projectSwitchSteps.push_back("assets:histories_clear"); };
		projectSwitchOperations.clearAssetDocuments = [&] { projectSwitchSteps.push_back("assets:documents_clear"); };
		projectSwitchOperations.markProjectLoaded = [&](bool loaded)
		{
			projectSwitchSteps.push_back(loaded ? "loaded:true" : "loaded:false");
		};
		projectSwitchOperations.clearSceneSession = [&] { projectSwitchSteps.push_back("scene:session_clear"); };
        std::string projectOpenError;
		projectSwitchOperations.openProject = [&](const Vans::EditorAPI::ProjectOpenRequest& request)
		{
			capturedProjectOpenRequest = request;
			projectSwitchSteps.push_back("project:open");
			Vans::EditorAPI::ProjectOpenResult result;
			result.success = projectOpenSucceeds;
            result.message=projectOpenError;
			result.projectRootPath = "D:/Opened";
			return result;
		};
		projectSwitchOperations.logInfo = [&](const std::string& message)
		{
			projectSwitchSteps.push_back("info:" + message);
		};
		projectSwitchOperations.logWarning = [&](const std::string& message)
		{
			projectSwitchSteps.push_back("warning:" + message);
		};
		projectSwitchOperations.logError = [&](const std::string& message)
		{
			projectSwitchSteps.push_back("error:" + message);
		};

		VansEditorProjectSwitchContext projectSwitchContext;
		projectSwitchContext.request.projectPath = "D:/Projects/New";
		projectSwitchContext.request.projectName = "NewProject";
		projectSwitchContext.request.createNew = true;
		projectSwitchContext.hasPrefabSession = true;
		projectSwitchContext.sceneDirty = true;
		projectSwitchContext.assetsDirty = true;
		projectSwitchContext.projectDocumentsDirty = true;
		Check(VansEditorProjectSwitchController::Execute(
			projectSwitchContext, projectSwitchOperations).outcome ==
			VansEditorProjectSwitchOutcome::RejectedPrefabSession &&
			projectSwitchSteps == std::vector<std::string>{
				"warning:[Prefab] Close Prefab mode before switching projects",
				"request:clear" },
			"project switch did not reject Prefab before dirty documents");
		projectSwitchSteps.clear();
		projectSwitchContext.hasPrefabSession = false;
		Check(VansEditorProjectSwitchController::Execute(
			projectSwitchContext, projectSwitchOperations).outcome ==
			VansEditorProjectSwitchOutcome::RejectedDirtyScene &&
			projectSwitchSteps == std::vector<std::string>{
				"warning:[Editor] Project switch cancelled: save or undo current scene changes first",
				"request:clear" },
			"project switch changed Scene-dirty rejection order");
		projectSwitchSteps.clear();
		projectSwitchContext.sceneDirty = false;
		Check(VansEditorProjectSwitchController::Execute(
			projectSwitchContext, projectSwitchOperations).outcome ==
			VansEditorProjectSwitchOutcome::RejectedDirtyAssets &&
			projectSwitchSteps == std::vector<std::string>{
				"warning:[Editor] Project switch cancelled: save or revert dirty asset changes first",
				"request:clear" },
			"project switch did not reject dirty assets before project documents");
		projectSwitchSteps.clear();
		projectSwitchContext.assetsDirty = false;
		Check(VansEditorProjectSwitchController::Execute(
			projectSwitchContext, projectSwitchOperations).outcome ==
			VansEditorProjectSwitchOutcome::RejectedDirtyProjectDocuments &&
			projectSwitchSteps == std::vector<std::string>{
				"warning:[Editor] Project switch cancelled: save or revert dirty project documents first",
				"request:clear" },
			"project switch changed project-document dirty rejection");
		projectSwitchSteps.clear();
		projectSwitchContext.projectDocumentsDirty = false;
		const VansEditorProjectSwitchResult openedProject =
			VansEditorProjectSwitchController::Execute(
				projectSwitchContext, projectSwitchOperations);
		Check(openedProject.Opened() && openedProject.projectOpenResult.projectRootPath == "D:/Opened" &&
			capturedProjectOpenRequest.projectPath == "D:/Projects/New" &&
			capturedProjectOpenRequest.projectName == "NewProject" &&
			capturedProjectOpenRequest.createNew &&
			projectSwitchSteps == std::vector<std::string>{
				"request:clear",
				"info:[Editor] Processing pending project load: D:/Projects/New",
				"time:paused", "physics:paused", "runtime:scene_unload",
				"runtime:project_unload", "project:close", "assets:histories_clear",
				"assets:documents_clear", "loaded:false", "scene:session_clear",
				"info:[Editor] Creating project 'NewProject' at D:/Projects/New",
				"project:open", "loaded:true", "info:[Editor] Project load completed" },
			"project switch changed core unload/open/publish order");
		projectSwitchSteps.clear();
		projectOpenSucceeds = false;
		const VansEditorProjectSwitchResult failedProject =
			VansEditorProjectSwitchController::Execute(
				projectSwitchContext, projectSwitchOperations);
		Check(failedProject.outcome == VansEditorProjectSwitchOutcome::OpenFailed &&
			std::find(projectSwitchSteps.begin(), projectSwitchSteps.end(), "loaded:true") ==
				projectSwitchSteps.end() &&
			projectSwitchSteps.back() ==
				"error:[Editor] Pending project load failed: D:/Projects/New",
			"project switch published loaded state after OpenProject failure");
        projectOpenError="render settings: invalid output extent";
        projectSwitchSteps.clear();
        const auto detailedFailure=VansEditorProjectSwitchController::Execute(projectSwitchContext,projectSwitchOperations);
        Check(detailedFailure.outcome==VansEditorProjectSwitchOutcome::OpenFailed &&
            detailedFailure.projectOpenResult.message==projectOpenError &&
            projectSwitchSteps.back()=="error:[Editor] Pending project load failed: D:/Projects/New: "+projectOpenError,
            "Project render-settings failure detail was lost before the Editor");
        std::cout<<"PROJECT_OPEN_DIAGNOSTIC_PROPAGATION_PASS detailPreserved=1\n";

		std::vector<std::string> playCommandSteps;
		VansEditorPlayCommandOperations playOperations;
		playOperations.setTimePaused = [&](bool paused)
		{
			playCommandSteps.push_back(paused ? "time:paused" : "time:running");
		};
		playOperations.pauseRuntimePhysics = [&]
		{
			playCommandSteps.push_back("physics:paused");
		};
		playOperations.resumeRuntimePhysics = [&]
		{
			playCommandSteps.push_back("physics:running");
		};
		playOperations.setPlayState = [&](EnginePlayState state)
		{
			playCommandSteps.push_back("state:" + std::to_string(static_cast<int>(state)));
		};
		playOperations.requestSceneLoad = [&](RuntimeSceneLoadMode mode, const std::string& path)
		{
			playCommandSteps.push_back(std::string("scene:") +
				(mode == RuntimeSceneLoadMode::Runtime ? "runtime:" : "editor:") + path);
		};
		playOperations.logInfo = [&](const std::string& message)
		{
			playCommandSteps.push_back("info:" + message);
		};
		playOperations.logWarning = [&](const std::string& message)
		{
			playCommandSteps.push_back("warning:" + message);
		};

		VansEditorPlayCommandContext playContext;
		playContext.playState = EnginePlayState::Edit;
		playContext.currentScenePath = "Scenes/Test.vscene";
		playContext.hasPrefabSession = true;
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Play, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::RejectedPrefabSession &&
			playCommandSteps == std::vector<std::string>{
				"warning:[Prefab] Close Prefab mode before playing the scene" },
			"play command changed the Prefab-session rejection");
		playCommandSteps.clear();
		playContext.hasPrefabSession = false;
		playContext.currentScenePath.clear();
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Play, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::RejectedMissingScene &&
			playCommandSteps == std::vector<std::string>{
				"warning:[Editor] OnPlay: no scene loaded, cannot start" },
			"play command changed the missing-Scene rejection");
		playCommandSteps.clear();
		playContext.currentScenePath = "Scenes/Test.vscene";
		playContext.sceneDirty = true;
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Play, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::RejectedDirtyScene &&
			playCommandSteps == std::vector<std::string>{
				"warning:[Editor] Save or undo scene changes before entering Play mode" },
			"play command changed the dirty-Scene rejection");
		playCommandSteps.clear();
		playContext.sceneDirty = false;
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Play, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::Executed &&
			playCommandSteps == std::vector<std::string>{
				"info:[Editor] Play: reloading scene in Runtime mode: Scenes/Test.vscene",
				"scene:runtime:Scenes/Test.vscene" },
			"play command changed runtime reload scheduling order");
		playCommandSteps.clear();
		playContext.playState = EnginePlayState::Play;
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Pause, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::Executed &&
			playCommandSteps == std::vector<std::string>{
				"time:paused", "physics:paused",
				"state:" + std::to_string(static_cast<int>(EnginePlayState::Pause)),
				"info:[Editor] Scene paused" },
			"pause command changed Timer/Physics/state ordering");
		playCommandSteps.clear();
		playContext.playState = EnginePlayState::Pause;
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Resume, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::Executed &&
			playCommandSteps == std::vector<std::string>{
				"time:running", "physics:running",
				"state:" + std::to_string(static_cast<int>(EnginePlayState::Play)),
				"info:[Editor] Scene resumed" },
			"resume command changed Timer/Physics/state ordering");
		playCommandSteps.clear();
		Check(VansEditorPlayCommandController::Execute(
			VansEditorPlayCommand::Stop, playContext, playOperations) ==
			VansEditorPlayCommandOutcome::Executed &&
			playCommandSteps == std::vector<std::string>{
				"time:paused", "physics:paused",
				"state:" + std::to_string(static_cast<int>(EnginePlayState::Edit)),
				"info:[Editor] Stop: reloading scene in Editor mode: Scenes/Test.vscene",
				"scene:editor:Scenes/Test.vscene" },
			"stop command changed Timer/Physics/state/reload ordering");

		int runtimeUndos = 0, sceneUndos = 0, assetUndos = 0, terrainUndos = 0;
		VansEditorHistoryService history;
		history.AddSource(VansEditorHistorySource::Runtime, { 11, 41 },
			[&]() { ++runtimeUndos; return true; }, []() { return true; });
		history.AddSource(VansEditorHistorySource::Scene, { 22, 32 },
			[&]() { ++sceneUndos; return true; }, []() { return true; });
		history.AddSource(VansEditorHistorySource::Asset, { 33, 23 },
			[&]() { ++assetUndos; return true; }, []() { return true; });
		history.AddSource(VansEditorHistorySource::Terrain, { 33, 23 },
			[&]() { ++terrainUndos; return true; }, []() { return true; });
		const VansEditorHistoryResult undoResult = history.Undo();
		const VansEditorHistoryResult redoResult = history.Redo();
		Check(undoResult.success && undoResult.source == VansEditorHistorySource::Terrain &&
			terrainUndos == 1 && assetUndos == 0 && sceneUndos == 0 && runtimeUndos == 0,
			"global history did not select the latest undo or specialized tie owner");
		Check(redoResult.success && redoResult.source == VansEditorHistorySource::Terrain,
			"global history did not select the earliest redo or specialized tie owner");

		VansSceneData sceneData;
		sceneData.sceneGuid = VansAssetGuid::New();
		sceneData.settings = VansSceneSchema::MakeDefaultSettings();
		VansSceneEntityData entity;
		entity.id = VansAssetGuid::New();
		entity.name = "Transform transaction";
		entity.components.push_back(VansSceneSchema::MakeTransform());
		sceneData.entities.push_back(entity);
		std::string sceneError;
		auto firstSessionDocument = VansSceneDocument::CreateInMemory(
			DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(sceneData)),
			{},
			sceneError);
		Check(firstSessionDocument != nullptr, sceneError.c_str());
		auto* firstSessionDocumentAddress = firstSessionDocument.get();
		VansEditorSceneDocumentSession sceneDocumentSession;
		VansEditorSceneDocumentState emptySceneState =
			sceneDocumentSession.ReplaceDocument(
				std::move(firstSessionDocument),
				[] { return true; });
		Check(emptySceneState.Empty() &&
			sceneDocumentSession.Document() == firstSessionDocumentAddress &&
			sceneDocumentSession.EditService() != nullptr,
			"Scene document session did not install its first document/edit pair");
		auto* firstSessionEditAddress = sceneDocumentSession.EditService();
		auto secondSessionDocument = VansSceneDocument::CreateInMemory(
			DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(sceneData)),
			{},
			sceneError);
		Check(secondSessionDocument != nullptr, sceneError.c_str());
		auto* secondSessionDocumentAddress = secondSessionDocument.get();
		VansEditorSceneDocumentState previousSceneState =
			sceneDocumentSession.ReplaceDocument(
				std::move(secondSessionDocument),
				[] { return true; });
		Check(previousSceneState.Document() == firstSessionDocumentAddress &&
			previousSceneState.EditService() == firstSessionEditAddress &&
			sceneDocumentSession.Document() == secondSessionDocumentAddress &&
			sceneDocumentSession.EditService() != firstSessionEditAddress,
			"Scene document session split or lost the previous document/edit pair");
		sceneDocumentSession.Restore(std::move(previousSceneState));
		Check(sceneDocumentSession.Document() == firstSessionDocumentAddress &&
			sceneDocumentSession.EditService() == firstSessionEditAddress,
			"Scene document session did not restore the Prefab-stage pair atomically");
		sceneDocumentSession.Reset();
		Check(sceneDocumentSession.Empty(),
			"Scene document session reset retained a document or edit service");

		auto sceneDocument = VansSceneDocument::CreateInMemory(
			DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(sceneData)),
			{},
			sceneError);
		Check(sceneDocument != nullptr, sceneError.c_str());
		VansSceneEditService sceneEdits(*sceneDocument);
		RuntimeTransformSnapshot localTransform;
		localTransform.available = true;
		localTransform.entityGuid = entity.id.ToString();
		localTransform.space = RuntimeTransformSpace::Local;
		localTransform.position = { 3.0f, 4.0f, 5.0f };
        const auto localRotation=glm::quat(glm::radians(glm::vec3(10,20,30)));
        localTransform.rotation={localRotation.x,localRotation.y,localRotation.z,localRotation.w};
		localTransform.scale = { 1.5f, 2.0f, 2.5f };
		Check(sceneEdits.SetEntityTransform(localTransform.entityGuid, localTransform).success,
			"gizmo transform commit was not accepted by the scene document");
		const VansAuthoringHistorySnapshot transformHistory = sceneEdits.HistorySnapshot();
		Check(transformHistory.undoSequence != 0 && transformHistory.redoSequence == 0,
			"one transform commit did not create exactly one scene history head");
		auto projectedTransform = BuildRuntimeEntityPreviewChangeFromSceneRoot(
			sceneDocument->SerializedRootSnapshot(), localTransform.entityGuid);
        Check(projectedTransform.transform.rotation.x==localTransform.rotation.x &&
            projectedTransform.transform.rotation.y==localTransform.rotation.y &&
            projectedTransform.transform.rotation.z==localTransform.rotation.z &&
            projectedTransform.transform.rotation.w==localTransform.rotation.w,
            "scene authoring projection changed the quaternion through Euler conversion");
		Check(projectedTransform.hasTransform &&
			projectedTransform.transform.space == RuntimeTransformSpace::Local &&
			projectedTransform.transform.position.x == 3.0f &&
			projectedTransform.transform.scale.z == 2.5f,
			"scene transform commit did not preserve local-space values");
		Check(sceneEdits.Undo().success,
			"scene transform transaction could not be undone");
		projectedTransform = BuildRuntimeEntityPreviewChangeFromSceneRoot(
			sceneDocument->SerializedRootSnapshot(), localTransform.entityGuid);
		Check(projectedTransform.hasTransform && projectedTransform.transform.position.x == 0.0f,
			"scene transform undo did not restore the document value");
		Check(sceneEdits.Redo().success,
			"scene transform transaction could not be redone");
		const VansSerializedValue previewEntity = DecodeSerializedValueJson(nlohmann::json{
			{"id", "preview-entity"}, {"name", "Preview Entity"}, {"active", false},
			{"components", nlohmann::json::array({
				{{"id", "spot-component"}, {"type", "SpotLight"}, {"enabled", true},
				 {"data", {{"color", {0.25, 0.5, 0.75}}, {"intensity", 4.0},
					{"radius", 12.0}, {"innercutoff", 15.0}, {"outerCutoff", 30.0},
					{"cookie", {{"enabled", true}, {"strength", 0.4}}}}}},
				{{"id", "renderer-component"}, {"type", "ModelRenderer"}, {"enabled", true},
				 {"data", {{"materialOverrides", {{"default", {{"guid", "material-a"}}}}},
					{"submeshMaterialOverrides", {{"body", "material-b"}}}}}}
			})}
		});
		const RuntimeEntityPreviewChange previewChange =
			BuildRuntimeEntityPreviewChange(previewEntity);
		Check(previewChange.nameEdits.size() == 1 &&
			previewChange.activeEdits.size() == 1 && !previewChange.activeEdits[0].active &&
			previewChange.componentEnabled.size() == 2 && previewChange.lights.size() == 1 &&
			previewChange.lights[0].writeCookie && previewChange.lights[0].writeColor &&
			previewChange.lights[0].writeIntensity && previewChange.lights[0].writeRadius &&
			previewChange.lights[0].writeInnerCutoff && previewChange.lights[0].writeOuterCutoff,
			"Scene projection to Editor preview DTO lost entity or light fields");

		auto readSource = [](const std::filesystem::path& path)
		{
			std::ifstream input(path, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(input),
				std::istreambuf_iterator<char>());
		};
		const std::string gizmoSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansGizmos.cpp");
		Check(!gizmoSource.empty() &&
			gizmoSource.find("api.ApplyRuntimeTransform(") == std::string::npos &&
			gizmoSource.find("GetSceneEditService(") == std::string::npos &&
			gizmoSource.find("ApplyRuntimeEntityPreviewChange(preview)") != std::string::npos &&
			gizmoSource.find("sceneEdits.SetEntityTransform(") != std::string::npos,
			"gizmo transform flow bypasses preview/scene transaction ownership");
		const std::string apiSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "EngineAPIImpl.cpp");
		const std::size_t previewBegin = apiSource.find(
			"bool EngineAPIImpl::ApplyRuntimeEntityPreviewChange");
		const std::size_t previewEnd = apiSource.find(
			"bool EngineAPIImpl::SetRuntimeComponentEnabled", previewBegin);
		Check(previewBegin != std::string::npos && previewEnd != std::string::npos,
			"runtime entity preview implementation could not be located");
		const std::string previewSection = apiSource.substr(
			previewBegin, previewEnd - previewBegin);
		Check(previewSection.find("SubmitCommand(") == std::string::npos &&
			previewSection.find("ApplyRuntimeTransform(") == std::string::npos &&
			previewSection.find("ApplyRuntimeTransformById(") != std::string::npos,
			"runtime entity preview still writes the runtime command history");
		auto countText = [](const std::string& text, const std::string& token)
		{
			std::size_t count = 0;
			for (std::size_t position = 0;
				(position = text.find(token, position)) != std::string::npos;
				position += token.size())
			{
				++count;
			}
			return count;
		};
		const std::string apiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "EngineAPIImpl.h");
		const std::string editorApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IEngineEditorAPI.h");
		const std::string audioApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IAudioEditorAPI.h");
		const std::string animationApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IAnimationEditorAPI.h");
		const std::string animationPreviewApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IAnimationPreviewEditorAPI.h");
		const std::string assetAuthoringApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IAssetAuthoringEditorAPI.h");
		const std::string assetApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IAssetEditorAPI.h");
		const std::string gafApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IGAFEditorAPI.h");
		const std::string giApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IGIEditorAPI.h");
		const std::string pcgApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IPcgEditorAPI.h");
		const std::string playModeApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IPlayModeEditorAPI.h");
		const std::string projectApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IProjectEditorAPI.h");
		const std::string reflectionProbeApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IReflectionProbeEditorAPI.h");
		const std::string runtimePhysicsApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IRuntimePhysicsEditorAPI.h");
		const std::string runtimeCommandHistoryApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IRuntimeCommandHistoryEditorAPI.h");
		const std::string runtimeFrameApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IRuntimeFrameEditorAPI.h");
		const std::string sceneInteractionApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "ISceneInteractionEditorAPI.h");
		const std::string sceneSettingsApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "ISceneSettingsEditorAPI.h");
		const std::string scriptLifecycleApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IScriptLifecycleEditorAPI.h");
		const std::string publicDtoHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "EngineDTOs.h");
		const std::string modelPlacementHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "ModelAssetPlacementPreparationService.h");
		const std::string modelPlacementSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "ModelAssetPlacementPreparationService.cpp");
		const std::string animationRigAuthoringSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "AnimationPreviewRigAuthoringService.cpp");
		const std::string animationAttachmentAuthoringSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "AnimationPreviewAttachmentAuthoringService.cpp");
		const std::string pcgCreationSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "EngineAPIImpl.PcgCreation.cpp");
		const std::string enginePcgSplinesSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Private" / "EngineAPIImpl.PcgSplines.cpp");
		const std::string authoringAssetCreationSource = readSource(engineRoot / "Source" / "EngineCore" /
			"AuthoringCore" / "VansAuthoringAssetCreationService.cpp");
		const std::string renderSceneHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "VansScene.h");
		const std::string sceneObjectBuildSource = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "SceneBuild" / "VansSceneObjectBuildExecutor.cpp");
		const std::string sceneVehicleBuilderHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "SceneBuild" / "VansSceneVehicleComponentBuilder.h");
		const std::string sceneVehicleBuilderSource = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "SceneBuild" / "VansSceneVehicleComponentBuilder.cpp");
		const std::string materialBuilderHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "SceneBuild" / "VansSceneMaterialBuilder.h");
		const std::string materialBuilderSource = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "SceneBuild" / "VansSceneMaterialBuilder.cpp");
		const std::string cameraArbiterHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "VansCameraControlArbiter.h");
		const std::string cameraArbiterSource = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "VansCameraControlArbiter.cpp");
		const std::string enginePathsHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"ProjectSystem" / "VansEnginePaths.h");
		const std::string enginePathsSource = readSource(engineRoot / "Source" / "EngineCore" /
			"ProjectSystem" / "VansEnginePaths.cpp");
		const std::string projectManagerHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"ProjectSystem" / "VansProjectManager.h");
		const std::string projectManagerSource = readSource(engineRoot / "Source" / "EngineCore" /
			"ProjectSystem" / "VansProjectManager.cpp");
		const std::string renderBootstrapHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"RenderCore" / "VansRenderBootstrapSettings.h");
		const std::string configurationEditorRuntimeHostSource = readSource(engineRoot / "Source" / "Application" /
			"VansEditorRuntimeHost.cpp");
		const std::string runtimeHostSource = readSource(engineRoot / "Source" / "RuntimeExport" /
			"VansRuntimeHost.cpp");
		const std::string sourceManifest = readSource(engineRoot / "cmake" / "ForestSourceManifest.cmake");
		const std::string shaderApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IShaderEditorAPI.h");
		const std::string terrainApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "ITerrainEditorAPI.h");
		const std::string timelineApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "ITimelineEditorAPI.h");
		const std::string uiApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IUIEditorAPI.h");
		const std::string vehicleApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IVehicleEditorAPI.h");
		const std::string waterApiHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "IWaterEditorAPI.h");
		const std::string projectWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansProjectWindow.cpp");
		const std::string editorWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorWindow.cpp");
		const std::string editorWindowHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorWindow.h");
		const std::string editorShellMenuSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorShellMenu.cpp");
		const std::string editorPackageSessionSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorPackageSession.cpp");
		const std::string editorPlayToolbarSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorPlayToolbar.cpp");
		const std::string editorPlayCommandSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorPlayCommandController.cpp");
		const std::string editorProjectSessionSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorProjectSession.cpp");
		const std::string editorProjectSwitchSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorProjectSwitchController.cpp");
		const std::string editorSceneDocumentSessionSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorSceneDocumentSession.cpp");
		const std::string editorSceneLoadControllerSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorSceneLoadController.cpp");
		const std::string editorAuthoringCommandSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorAuthoringCommandController.cpp");
		const std::string editorShellCommandSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorShellCommandController.cpp");
		const std::string editorHistoryAdapterSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorHistoryAdapter.cpp");
		const std::string editorAssetSaveServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorAssetSaveService.cpp");
		const std::string editorAssetSaveServiceHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorAssetSaveService.h");
		const std::string animationPreviewIKSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneAnimationPreviewIKEditor.cpp");
		const std::string runtimePreviewProjectorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorRuntimePreviewProjector.cpp");
		const std::string sceneRuntimeProjectionHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"SceneCore" / "VansSceneRuntimeProjection.h");
		const std::string sceneRuntimeProjectionSource = readSource(engineRoot / "Source" / "EngineCore" /
			"SceneCore" / "VansSceneRuntimeProjection.cpp");
		const std::string sceneDocumentSource = readSource(engineRoot / "Source" / "EngineCore" /
			"SceneCore" / "VansSceneDocument.cpp");
		const std::string sceneSchemaHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"SceneCore" / "VansSceneSchema.h");
		const std::string sceneSchemaSource = readSource(engineRoot / "Source" / "EngineCore" /
			"SceneCore" / "VansSceneSchema.cpp");
		const std::string sceneAssetPlacementHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansSceneAssetPlacementService.h");
		const std::string sceneEntityCreationHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansSceneEntityCreationService.h");
		const std::string editorMaterialSchemaServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorMaterialSchemaService.cpp");
		const std::string editorPrefabSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorWindow.Prefab.cpp");
		const std::string editorPrefabSessionHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorPrefabSession.h");
		const std::string editorSelectionServiceHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorSelectionService.h");
		const std::string editorSelectionServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorSelectionService.cpp");
		const std::string prefabEditServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansPrefabEditService.cpp");
		const std::string sceneWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneWindow.cpp");
		const std::string sceneWindowHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneWindow.h");
		const std::string sceneWindowSplinesSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneWindow.Splines.cpp");
		const std::string hiZWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansHiZCullWindow.cpp");
		const std::string giWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGIWindow.cpp");
		const std::string skeletonDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSkeletonDebugWindow.cpp");
		const std::string audioDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansAudioDebugWindow.cpp");
		const std::string aiDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansAIDebugWindow.cpp");
		const std::string motionMatchingDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansMotionMatchingDebugWindow.cpp");
		const std::string particleDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansParticleDebugWindow.cpp");
		const std::string gBufferWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGBufferWindow.cpp");
		const std::string renderDebugWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansRenderDebugWindow.cpp");
		const std::string shadowDebuggerWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansShadowDebuggerWindow.cpp");
		const std::string reflectionProbeWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansReflectionProbeWindow.cpp");
		const std::string waterWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansWaterWindow.cpp");
		const std::string lightWindowHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansLightWindow.h");
		const std::string lightWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansLightWindow.cpp");
		const std::string postProcessWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPostProcessWindow.cpp");
		const std::string shaderHotReloadHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "ShaderHotReload" / "VansEditorShaderHotReloadController.h");
		const std::string shaderHotReloadSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "ShaderHotReload" / "VansEditorShaderHotReloadController.cpp");
		const std::string inspectorWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansInspectorWindow.cpp");

		const std::string boneMaskEditorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansBoneMaskEditorWindow.cpp");
		const std::string boneMaskEditorHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansBoneMaskEditorWindow.h");
		const std::string animGraphEditorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansAnimGraphEditorWindow.cpp");
		const std::string animGraphEditorHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansAnimGraphEditorWindow.h");
		const std::string hierarchyWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansHierachyWindow.cpp");
		const std::string sceneViewCommandsSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansSceneViewCommands.cpp");
		const std::string scenePickingServiceHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansScenePickingService.h");
		const std::string scenePickingServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansScenePickingService.cpp");
		const std::string pcgConfigurationSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.Configuration.cpp");
		const std::string pcgWindowHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.h");
		const std::string pcgWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.cpp");
		const std::string pcgMaskSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.Mask.cpp");
		const std::string pcgInstancesSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.Instances.cpp");
		const std::string pcgSplinesSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansPcgWindow.Splines.cpp");
		const std::string sceneAnimationPreviewSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneAnimationPreviewWindow.cpp");
		const std::string sceneAnimationPreviewHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneAnimationPreviewWindow.h");
		const std::string sceneAnimationPreviewIKSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneAnimationPreviewIKEditor.cpp");
		const std::string sceneAnimationPreviewRigSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansSceneAnimationPreviewRigEditor.cpp");
		const std::string gameplayActionEditorHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGameplayActionEditorWindow.h");
		const std::string gameplayActionEditorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGameplayActionEditorWindow.cpp");
		const std::string gafDebuggerHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGAFDebuggerWindow.h");
		const std::string gafDebuggerSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansGAFDebuggerWindow.cpp");
		const std::string projectSettingsWindowHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansProjectSettingsWindow.h");
		const std::string projectSettingsWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansProjectSettingsWindow.cpp");
		const std::string projectSelectorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansProjectSelector.cpp");
		const std::string scriptorWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansScriptorWindow.cpp");
		const std::string uiEditorWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansUIEditorWindow.cpp");
		const std::string terrainWindowSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansTerrainWindow.cpp");
		const std::string timelinePreviewSessionHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Timeline" / "VansTimelinePreviewSession.h");
		const std::string timelinePreviewSessionSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Timeline" / "VansTimelinePreviewSession.cpp");
		const std::string timelineEditorHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansTimelineEditorWindow.h");
		const std::string timelineEditorSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "Windows" / "VansTimelineEditorWindow.cpp");
		const std::string engineDtosHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EngineAPILayer" / "Public" / "EngineDTOs.h");
		const std::string editorObjectReferenceHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"AuthoringCore" / "VansEditorObjectReference.h");
		const std::string assetDocumentEditSource = readSource(engineRoot / "Source" / "EngineCore" /
			"AuthoringCore" / "VansAssetDocumentEditService.cpp");
		const std::string sceneEditServiceSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansSceneEditService.cpp");
		const std::string editorRuntimeHostSource = readSource(engineRoot / "Source" / "Application" /
			"VansEditorRuntimeHost.cpp");
		std::size_t editorShutdownCursor = editorRuntimeHostSource.find(
			"void VansEditorRuntimeHost::ReleaseAcquiredResources(");
		Check(editorShutdownCursor != std::string::npos, "editor shutdown implementation missing");
		for (const char* shutdownStep : {
			"m_EditorAPI->ReleaseRuntimePreviewResources();",
			"m_Scene->UnloadScene(vkDevice);",
			"m_Scene->UnloadProjectResources(vkDevice);",
			"VansRuntime::VansUISystem::Get().Shutdown();",
			"m_GuiBackend->ShutdownBackEnd();",
			"VansEditorWindow::ShutdownEditorShell();",
			"m_Services.ShutdownServices();",
			"m_Device.reset();",
			"m_Window.Destroy();",
			"m_Services.ShutdownJobs();" })
		{
			editorShutdownCursor = editorRuntimeHostSource.find(shutdownStep, editorShutdownCursor);
			Check(editorShutdownCursor != std::string::npos,
				"editor shutdown must release previews before audio and Vulkan before the native window");
			editorShutdownCursor += std::string(shutdownStep).size();
		}
		const std::string editorThemeSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorTheme.cpp");
		const std::string editorConfigurationSource = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorConfiguration.cpp");
		const std::string editorConfigurationAsset = readSource(
			engineRoot / "EngineAssets" / "Editor" / "EditorConfiguration.json");
		const std::string editorWindowCatalogHeader = readSource(engineRoot / "Source" / "EngineCore" /
			"EditorCore" / "VansEditorWindowCatalog.h");
		const std::string packageToolSource = readSource(engineRoot / "Source" / "Application" /
			"ForestPackageToolEntry.cpp");
		const std::string packageBuilderSource = readSource(engineRoot / "Source" / "EngineCore" /
			"PackagingCore" / "VansGamePackageBuilder.cpp");
        const std::string previewRegistrySource=readSource(engineRoot/"Source"/"EngineCore"/"EngineAPILayer"/"Private"/"VansEditorPreviewRegistry.h");
		Check(countText(previewRegistrySource,
			"VansEditorTextureBridge::RegisterTexture(") == 1 &&
			apiSource.find("static std::vector<PreviewTextureCache>") == std::string::npos &&
			apiSource.find("GetAnimationPreviewSessions()") == std::string::npos &&
			apiSource.find("m_EditorPreviewRegistry->RegisterTextureFromMain(") != std::string::npos &&
			apiSource.find("m_AnimationPreviewSessionOwner->sessions") != std::string::npos &&
			apiSource.find("AnimationPreviewRigAuthoringService rigAuthoring") != std::string::npos &&
			apiSource.find("AnimationPreviewAttachmentAuthoringService attachmentAuthoring") != std::string::npos &&
			animationRigAuthoringSource.find("static std::unordered_map<AnimationPreviewSessionId") == std::string::npos &&
			animationAttachmentAuthoringSource.find("static std::unordered_map<AnimationPreviewSessionId") == std::string::npos &&
			apiSource.find("ClearEditorRenderTexturePreviewCaches(*m_EditorPreviewRegistry, oldDevice)") != std::string::npos &&
			apiHeader.find("std::shared_ptr<VansEditorPreviewRegistry> m_EditorPreviewRegistry") != std::string::npos &&
			apiHeader.find("std::unique_ptr<VansAnimationPreviewSessionOwner> m_AnimationPreviewSessionOwner") != std::string::npos,
			"editor preview textures or animation sessions bypass instance ownership");
		Check(projectWindowSource.find("VansEditorWindow::m_PendingScenePath") == std::string::npos &&
			projectWindowSource.find("VansEditorWindow::RequestSceneLoad(") != std::string::npos,
			"project window bypasses the deferred scene-load request boundary");
		Check(editorWindowSource.find("VansEditorTheme::Apply(*m_EditorConfiguration,") != std::string::npos &&
			countText(editorWindowSource, "VansEditorTheme::PushToolbarActionColors(") == 0 &&
			editorWindowSource.find("AddFontFromFileTTF(") == std::string::npos &&
			editorWindowSource.find("ImGui::PushStyleColor(ImGuiCol_Button") == std::string::npos &&
			countText(editorPlayToolbarSource, "VansEditorTheme::PushToolbarActionColors(") == 3 &&
			countText(editorPlayToolbarSource, "VansEditorWidgets::ToolbarButton(") == 3 &&
			countText(editorThemeSource, "AddFontFromMemoryTTF(") == 1 &&
			editorThemeSource.find("AddFontFromFileTTF(") == std::string::npos &&
			countText(editorThemeSource, "c[ImGuiCol_") == 49 &&
			countText(editorThemeSource, "style.") == 22 &&
			editorThemeSource.find("consolab.ttf") == std::string::npos &&
			editorThemeSource.find("msyh.ttc") == std::string::npos,
			"editor font, base style, color, or toolbar theme ownership drifted");
		Check(editorConfigurationSource.find("RequireExactFields(") != std::string::npos &&
			editorConfigurationSource.find("ResolveBuiltInPath()") != std::string::npos &&
			editorConfigurationAsset.find("\"segoeui.ttf\"") != std::string::npos &&
			editorConfigurationAsset.find("\"package\"") != std::string::npos &&
			editorWindowCatalogHeader.find("defaultOpen") == std::string::npos &&
			editorWindowSource.find("m_WindowCatalog.ApplyDefaults(configuration->windowDefaults)") != std::string::npos &&
			editorPlayToolbarSource.find("62.0f") == std::string::npos &&
			editorWindowSource.find("selectedPlatform = m_EditorConfiguration->packagePlatform") != std::string::npos &&
			countText(packageToolSource, "Vans::ParseGamePackagePlatform(") == 1 &&
			packageToolSource.find("bool ParsePlatform(") == std::string::npos &&
			countText(packageBuilderSource, "value == \"Windows\"") == 1,
			"Editor defaults, layout, fonts, or package platform escaped the strict configuration path");
        Check(countText(editorWindowSource,"m_WindowRegistry.Add<")==33 &&
			editorWindowSource.find("m_WindowRegistry.All()") != std::string::npos &&
			editorWindowSource.find("AddEditorWindowComponent") == std::string::npos &&
			editorWindowHeader.find("m_Windows") == std::string::npos &&
			editorWindowHeader.find("m_SceneAnimationPreviewWindow") == std::string::npos &&
			editorWindowHeader.find("m_ParticleDebugWindow") == std::string::npos &&
			gizmoSource.find("VansEditorWindow::m_ParticleDebugWindow") == std::string::npos &&
			sceneWindowSource.find("VansEditorWindow::m_SceneAnimationPreviewWindow") == std::string::npos,
			"editor windows bypass ordered registry ownership or leak raw window pointers");
		Check(countText(editorWindowSource, "ImGui::BeginMenu(") == 1 &&
			countText(editorWindowSource, "VansEditorShellMenu::Draw(") == 1 &&
			countText(editorShellMenuSource, "ImGui::BeginMenu(") == 12 &&
			editorShellMenuSource.find("state.canCreateAssets && state.canCreateAssets()") != std::string::npos,
			"editor Shell menu rendering or lazy asset availability escaped its owner");
		Check(editorWindowSource.find("static std::string lastPackageStatus") == std::string::npos &&
			editorWindowSource.find("VansGamePackageBuilder::Build(") == std::string::npos &&
			countText(editorPackageSessionSource, "Vans::VansGamePackageBuilder::Build(") == 1,
			"editor package status or build execution escaped its explicit session");
		Check(editorWindowHeader.find("static void OnPlay()") == std::string::npos &&
			editorWindowHeader.find("static void OnPause()") == std::string::npos &&
			editorWindowHeader.find("static void OnResume()") == std::string::npos &&
			editorWindowHeader.find("static void OnStop()") == std::string::npos &&
			countText(editorWindowSource, "VansEditorPlayCommandController::Execute(") == 1 &&
			countText(editorWindowSource, "VansTimer::SetTimePaused(") == 3 &&
			countText(editorWindowSource, ".ResumeRuntimePhysics()") == 1 &&
			countText(editorPlayCommandSource, "operations.setTimePaused(") == 3 &&
			countText(editorSceneLoadControllerSource, "operations.setTimePaused(") == 3 &&
			countText(editorPlayCommandSource, "operations.requestSceneLoad(") == 2,
			"play command orchestration escaped its controller or returned to the Shell");
		Check(editorWindowHeader.find("m_ProjectSelector") == std::string::npos &&
			editorWindowHeader.find("m_ProjectLoaded") == std::string::npos &&
			editorWindowHeader.find("m_PendingProjectLoad") == std::string::npos &&
			countText(editorWindowSource, "m_ProjectSession.QueueOpen(") == 2 &&
			countText(editorWindowSource, "m_ProjectSession.QueueCreate(") == 1 &&
			editorProjectSessionSource.find("std::make_unique<Vans::VansProjectSelector>()") != std::string::npos,
			"project selector, loaded state, or pending requests escaped the project session");
		Check(countText(editorWindowSource, "VansEditorProjectSwitchController::Execute(") == 1 &&
			countText(editorProjectSwitchSource, "operations.unloadRuntimeScene()") == 1 &&
			countText(editorProjectSwitchSource, "operations.openProject(request)") == 1 &&
			countText(editorProjectSwitchSource, "operations.markProjectLoaded(") == 2,
			"project switch core orchestration escaped its controller");
		Check(editorWindowHeader.find("m_CurrentLoadedScenePath") == std::string::npos &&
			editorWindowHeader.find("m_PendingScenePath") == std::string::npos &&
			editorWindowHeader.find("m_PendingSceneLoadMode") == std::string::npos &&
			editorWindowSource.find("m_SceneLoadSession.Request(") != std::string::npos &&
			editorWindowSource.find("m_SceneLoadSession.ClearPending()") != std::string::npos,
			"Scene current path, pending request, or mode escaped the Scene load session");
		Check(editorWindowHeader.find("m_SceneDocument;") == std::string::npos &&
			editorWindowHeader.find("m_SceneEditService;") == std::string::npos &&
			editorWindowSource.find("std::make_unique<Vans::VansSceneEditService>") == std::string::npos &&
			editorPrefabSource.find("std::make_unique<Vans::VansSceneEditService>") == std::string::npos &&
			editorPrefabSource.find("std::unique_ptr<Vans::VansSceneDocument>") == std::string::npos &&
			editorPrefabSource.find("std::unique_ptr<Vans::VansSceneEditService>") == std::string::npos &&
			countText(editorSceneDocumentSessionSource,
				"std::make_unique<Vans::VansSceneEditService>") == 1,
			"Scene document/edit ownership or Prefab-stage swap escaped the paired session");
		const auto prefabReturn = editorPrefabSource.find("if (request.kind == PrefabRequest::Kind::Close ||");
		const auto loadReturnScene = editorPrefabSource.find("runtimeSceneAPI.LoadRuntimeScene(", prefabReturn);
		const auto restoreSceneDocument = editorPrefabSource.find("m_SceneDocumentSession.Restore(", prefabReturn);
		const auto endPrefabStage = editorPrefabSource.find("m_PrefabSession.End()", prefabReturn);
		Check(loadReturnScene < restoreSceneDocument && restoreSceneDocument < endPrefabStage &&
			endPrefabStage != std::string::npos,
			"Prefab return must load the scene before restoring its document and closing the stage");
		Check(countText(editorWindowSource,
			"VansEditorSceneLoadController::Execute(") == 1 &&
			countText(editorSceneLoadControllerSource,
				"operations.loadRuntimeScene(context.mode)") == 1 &&
			countText(editorSceneLoadControllerSource,
				"operations.markLoaded(context.pendingScenePath)") == 1 &&
			countText(editorSceneLoadControllerSource,
				"operations.clearPendingRequest()") == 6,
			"Scene load orchestration escaped its controller or duplicated a publish path");
		Check(countText(editorWindowSource,
			"VansEditorAuthoringCommandController::Execute(") == 2 &&
			countText(editorWindowSource, "HasUnsavedAssetEdits(m_WindowRegistry)") == 4 &&
			editorWindowSource.find("closeContext, closeOperations") != std::string::npos &&
			editorWindowSource.find("ImGuiContextHookType_NewFramePost") != std::string::npos &&
			editorWindowSource.find(
				"Exit cancelled: save or undo current scene changes first") == std::string::npos &&
			countText(editorAuthoringCommandSource, "SaveScene(context, operations)") == 2 &&
			countText(editorAuthoringCommandSource,
				"operations.reloadCurrentSceneForEditing()") == 2,
			"save/exit authoring command routing escaped its controller");
        const auto saveAllStart = editorWindowSource.find("authoringCommandOperations.saveAllDirtyAssets =");
        const auto saveAllEnd = editorWindowSource.find("authoringCommandOperations.saveProjectDocuments =", saveAllStart);
        const auto saveAllBody = editorWindowSource.substr(saveAllStart, saveAllEnd - saveAllStart);
        Check(saveAllBody.find("scriptor->SavePendingChanges(scriptLifecycleAPI)") != std::string::npos &&
            saveAllBody.find("static_cast<bool>(result) && scriptSaved, result.wroteFile") != std::string::npos,
            "Global Save All omitted the owned script draft or replaced resource reload semantics");
		Check(editorWindowHeader.find("static bool m_WireframeMode") == std::string::npos &&
			editorWindowHeader.find("static bool m_VehicleDebugGizmos") == std::string::npos &&
			editorWindowHeader.find("static bool m_HiZCullDebugVisualization") == std::string::npos &&
			editorWindowHeader.find("static bool m_SkeletonDebugGizmos") == std::string::npos &&
			gizmoSource.find("VansEditorWindow::m_") == std::string::npos &&
			sceneWindowSource.find("VansEditorWindow::m_") == std::string::npos &&
			hiZWindowSource.find("VansEditorWindow::m_") == std::string::npos &&
			skeletonDebugWindowSource.find("VansEditorWindow::m_") == std::string::npos &&
			editorRuntimeHostSource.find("VansEditorWindow::m_") == std::string::npos &&
			countText(editorWindowSource, "m_WindowRegistry.Add<VansSceneWindow>(m_DebugViewState)") == 1 &&
			countText(editorWindowSource, "m_WindowRegistry.Add<VansHiZCullWindow>(m_DebugViewState)") == 1 &&
			countText(editorWindowSource, "m_WindowRegistry.Add<VansSkeletonDebugWindow>(m_DebugViewState)") == 1 &&
			countText(editorWindowSource, "m_WindowRegistry.Add<VansMotionMatchingDebugWindow>(m_DebugViewState)") == 1 &&
			sceneWindowSource.find("VansMotionMatchingDebugWindow::") == std::string::npos &&
			sceneWindowSource.find("m_DebugViewState.motionMatchingOverlay") != std::string::npos &&
			motionMatchingDebugWindowSource.find("m_DebugViewState.motionMatchingOverlay") != std::string::npos &&
			editorRuntimeHostSource.find("EnableSkeletonDebugForAutomation()") != std::string::npos &&
			editorRuntimeHostSource.find("VkExtent2D{1280, 720}, &m_Window") != std::string::npos,
			"debug-view or native-window state escaped explicit ownership and injection");
		Check(countText(editorWindowSource,
			"VansEditorShellCommandController::ResolveShortcut(") == 1 &&
			countText(editorWindowSource,
				"VansEditorShellCommandController::Execute(") == 2 &&
			editorWindowSource.find("switch (command.type)") == std::string::npos &&
			countText(editorShellCommandSource,
				"case VansEditorShellCommandType::") == 10 &&
			editorShellCommandSource.find("state.shiftDown && state.savePressed") != std::string::npos &&
			editorShellCommandSource.find("state.sceneDocumentReady && state.savePressed") != std::string::npos,
			"Shell shortcut priority or semantic command routing escaped its controller");
		Check(countText(editorWindowSource, "FORESTENGINE_AUTOPLAY_SECONDS") == 1 &&
			countText(editorWindowSource, "FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES") == 1 &&
			countText(editorWindowSource, "FORESTENGINE_AUTOPLAY_CYCLES") == 1 &&
			countText(editorWindowSource,
				"ExecutePlayCommand(VansEditorPlayCommand::Play)") == 1 &&
            countText(editorWindowSource, "ExecutePlayCommand(VansEditorPlayCommand::Stop)") == 1 &&
            editorWindowSource.find("renderSystem.GetFrameOutcome(frame)") != std::string::npos &&
            countText(editorWindowSource, "outcome->status == VansRenderFrameStatus::SubmittedWithoutPresent") == 2 &&
            editorWindowSource.find("completedPreviewFrames >= automationPreviewFramesRequired") != std::string::npos &&
            editorWindowSource.find("Automation Play first completed Editor frame") != std::string::npos &&
            editorWindowSource.find("confirmToObservedCompletionMs=") != std::string::npos &&
            editorWindowSource.find("Automation Play first PresentQueued") == std::string::npos &&
			editorWindowSource.find(
				"Automation triggering Play after Editor scene load") != std::string::npos &&
			editorWindowSource.find("Automation Play confirmed") != std::string::npos,
			"Editor Play automation bypassed the existing Play command or lost readiness evidence");
		const std::size_t drainBeforeGuiShutdown =
			editorRuntimeHostSource.find("DrainDeferredDeletesAfterDeviceIdle()");
		const std::size_t guiShutdown =
			editorRuntimeHostSource.find("m_GuiBackend->ShutdownBackEnd()");
		Check(drainBeforeGuiShutdown != std::string::npos &&
			guiShutdown != std::string::npos && drainBeforeGuiShutdown < guiShutdown,
			"Editor deferred GPU deletes are not drained before GUI backend teardown");
		VansDeferredDeleteQueue deferredDeletes;
		int deferredDeleteCalls = 0;
		deferredDeletes.Enqueue([&deferredDeletes, &deferredDeleteCalls]()
			{
				++deferredDeleteCalls;
				deferredDeletes.Enqueue([&deferredDeleteCalls]() { ++deferredDeleteCalls; });
			});
		deferredDeletes.Flush();
		Check(deferredDeleteCalls == 1 && deferredDeletes.Size() == 1,
			"Deferred delete flush executed or corrupted a re-entrant retirement");
		deferredDeletes.Flush();
		Check(deferredDeleteCalls == 2 && deferredDeletes.Empty(),
			"Deferred delete queue did not preserve the next retirement batch");
		Check(countText(editorWindowSource,
			"VansEditorHistoryAdapter::Compose(") == 1 &&
			countText(editorWindowSource, "editorHistory.AddSource(") == 0 &&
			countText(editorHistoryAdapterSource, "history.AddSource(") == 6 &&
			editorHistoryAdapterSource.find("GetRuntimeCommandHistory()") != std::string::npos &&
			editorHistoryAdapterSource.find("GetTerrainEditorSnapshot()") != std::string::npos &&
			editorHistoryAdapterSource.find("GetPcgSplineStatus()") != std::string::npos &&
			editorHistoryAdapterSource.find("ApplyRuntimeMaterialPreviewChange(") != std::string::npos &&
			editorHistoryAdapterSource.find("ApplyRuntimeEntityPreviewChange(") != std::string::npos &&
			editorHistoryAdapterSource.find("reload();") != std::string::npos,
			"History provider composition or runtime patch ownership escaped its adapter");
		Check(editorApiHeader.find("public IAudioEditorAPI") != std::string::npos &&
			countText(audioApiHeader, "virtual ") == 8 &&
			editorApiHeader.find("GetAudioBusDebugSnapshot()") == std::string::npos &&
			editorApiHeader.find("SetAudioBusGain(") == std::string::npos &&
			editorApiHeader.find("SetAudioBusMuted(") == std::string::npos &&
			editorApiHeader.find("SetAudioBusSoloed(") == std::string::npos &&
			editorApiHeader.find("SetAudioMaxActiveVoices(") == std::string::npos &&
			editorApiHeader.find("SetAudioSourceLimit(") == std::string::npos &&
			audioDebugWindowSource.find("IAudioEditorAPI& audioAPI = editorAPI") != std::string::npos &&
			audioDebugWindowSource.find("editorAPI.GetAudio") == std::string::npos &&
			audioDebugWindowSource.find("editorAPI.SetAudio") == std::string::npos,
			"Audio editor operations escaped their domain API facet");
        Check(audioApiHeader.find("CreateAudioPreviewSession()") != std::string::npos &&
            inspectorWindowSource.find("audioAPI.CreateAudioPreviewSession()") != std::string::npos &&
            inspectorWindowSource.find("VansAudioPreviewPlayer") == std::string::npos &&
            sourceManifest.find("AudioCore/VansAudioPreviewPlayer.cpp") == std::string::npos,
            "Window-owned audio preview escaped the public session boundary");
		Check(editorApiHeader.find("public IAssetEditorAPI") != std::string::npos &&
			countText(assetApiHeader, "virtual ") == 5 &&
			editorApiHeader.find("QueryAssets(") == std::string::npos &&
			editorApiHeader.find("ResolveAssetPath(") == std::string::npos &&
			editorApiHeader.find("ResolveAssetGuid(") == std::string::npos &&
			gameplayActionEditorHeader.find("IAssetEditorAPI&") != std::string::npos &&
			gameplayActionEditorSource.find("IAssetEditorAPI& assetAPI = editorAPI") != std::string::npos &&
			gameplayActionEditorSource.find("editorAPI.QueryAssets(") == std::string::npos &&
			prefabEditServiceSource.find("Apply(EditorAPI::IAssetEditorAPI& assetAPI") != std::string::npos &&
			prefabEditServiceSource.find("api.QueryAssets(") == std::string::npos &&
			boneMaskEditorHeader.find("IAssetEditorAPI* m_AssetAPI") != std::string::npos &&
			boneMaskEditorSource.find("m_AssetAPI->QueryAssets(") != std::string::npos &&
			boneMaskEditorSource.find("m_ActiveAPI") == std::string::npos &&
			inspectorWindowSource.find("m_ActiveAPI->QueryAssets(") == std::string::npos &&
			inspectorWindowSource.find("m_ActiveAPI->ResolveAssetGuid(") == std::string::npos &&
			pcgConfigurationSource.find("Vans::EditorAPI::IAssetEditorAPI& assetAPI") != std::string::npos &&
			pcgConfigurationSource.find("api.QueryAssets(") == std::string::npos &&
			pcgConfigurationSource.find("api.ResolveAssetGuid(") == std::string::npos &&
			pcgSplinesSource.find("IAssetEditorAPI& assetAPI=api") != std::string::npos &&
			pcgSplinesSource.find("api.QueryAssets(") == std::string::npos &&
			sceneAnimationPreviewSource.find("IAssetEditorAPI& assetAPI = editorAPI") != std::string::npos &&
			sceneAnimationPreviewSource.find("editorAPI.QueryAssets(") == std::string::npos &&
			sceneAnimationPreviewSource.find("editorAPI.ResolveAssetGuid(") == std::string::npos &&
			projectWindowSource.find("assetAPI.GetProjectDirectorySnapshot(") != std::string::npos &&
			projectWindowSource.find("std::filesystem::directory_iterator") == std::string::npos,
			"Asset catalog operations escaped their domain API facet");
		Check(editorApiHeader.find("public IAssetAuthoringEditorAPI") != std::string::npos &&
			assetAuthoringApiHeader.find("std::shared_ptr<const Vans::VansPrefabAsset> QueryPrefabAsset(") != std::string::npos &&
			assetAuthoringApiHeader.find("GetSceneProjectIdentity()") != std::string::npos &&
			editorApiHeader.find("BuildModelLods(") == std::string::npos &&
			editorApiHeader.find("GetProjectBrowserRoot(") == std::string::npos &&
			editorApiHeader.find("GetShaderAuthoringSchema(") == std::string::npos &&
			editorApiHeader.find("GetLocalFogFieldPreview(") == std::string::npos &&
			editorApiHeader.find("CreateProjectAsset(") == std::string::npos &&
			editorApiHeader.find("QueryPrefabAsset(") == std::string::npos &&
			editorApiHeader.find("RefreshProjectAssets(") == std::string::npos &&
			editorApiHeader.find("PublishAssetWorkingCopy(") == std::string::npos &&
			editorApiHeader.find("GetAssetMeta(") == std::string::npos &&
			apiHeader.find("GetAssetMeta(") == std::string::npos &&
			engineDtosHeader.find("struct AssetMetaSnapshot") == std::string::npos &&
			projectWindowSource.find("IAssetAuthoringEditorAPI& assetAuthoringAPI = editorAPI") != std::string::npos &&
			projectWindowSource.find("editorAPI.CreateProjectAsset(") == std::string::npos &&
			projectWindowSource.find("editorAPI.RefreshProjectAssets(") == std::string::npos &&
			prefabEditServiceSource.find("Lookup(EditorAPI::IAssetAuthoringEditorAPI& api)") != std::string::npos &&
			prefabEditServiceSource.find("IAssetAuthoringEditorAPI& assetAuthoringAPI = api") != std::string::npos &&
			editorMaterialSchemaServiceSource.find("IAssetAuthoringEditorAPI& api") != std::string::npos &&
			editorAssetSaveServiceSource.find("IAssetAuthoringEditorAPI& assetAuthoringAPI = editorAPI") != std::string::npos &&
			inspectorWindowSource.find("IAssetAuthoringEditorAPI& assetAuthoringAPI = api") != std::string::npos &&
			editorApiHeader.find("ReimportStreamedTexture(") == std::string::npos &&
			inspectorWindowSource.find("assetAuthoring.ReimportStreamedTexture(") != std::string::npos &&
			inspectorWindowSource.find("api.BuildModelLods(") == std::string::npos &&
			inspectorWindowSource.find("api.GetLocalFogFieldPreview(") == std::string::npos &&
			editorWindowSource.find("IAssetAuthoringEditorAPI& assetAuthoringAPI = editorAPI") != std::string::npos &&
			editorWindowSource.find("editorAPI.GetProjectBrowserRoot(") == std::string::npos &&
			editorWindowSource.find("editorAPI.PublishAssetWorkingCopy(") == std::string::npos,
			"Asset authoring operations escaped their domain API facet");
		Check(editorApiHeader.find("public IProjectEditorAPI") != std::string::npos &&
			countText(projectApiHeader, "virtual ") == 15 &&
			editorApiHeader.find("GetProjectScriptSearchPaths(") == std::string::npos &&
			editorApiHeader.find("GetRecentProjects(") == std::string::npos &&
			editorApiHeader.find("OpenProject(") == std::string::npos &&
			editorApiHeader.find("CloseProject(") == std::string::npos &&
			editorApiHeader.find("GetProjectConfigSnapshot(") == std::string::npos &&
			editorApiHeader.find("SetProjectDefaultScene(") == std::string::npos &&
			editorApiHeader.find("SetProjectPathField(") == std::string::npos &&
			editorApiHeader.find("SetProjectScriptSearchPaths(") == std::string::npos &&
			editorApiHeader.find("SetProjectAssetDirectory(") == std::string::npos &&
			editorApiHeader.find("SaveProjectDocuments(") == std::string::npos &&
			editorApiHeader.find("GetProjectPhysicsTiming(") == std::string::npos &&
			editorApiHeader.find("SetProjectPhysicsTiming(") == std::string::npos &&
			editorApiHeader.find("SetCurrentProjectScenePath(") == std::string::npos &&
			editorApiHeader.find("GetProjectRootPath(") == std::string::npos &&
			projectSelectorSource.find("IProjectEditorAPI& projectAPI") != std::string::npos &&
			projectSelectorSource.find("editorAPI.GetRecentProjects(") == std::string::npos &&
			projectSettingsWindowSource.find("IProjectEditorAPI& projectAPI = editorAPI") != std::string::npos &&
			projectSettingsWindowSource.find("editorAPI.GetProject") == std::string::npos &&
			projectSettingsWindowSource.find("editorAPI.SetProject") == std::string::npos &&
			projectSettingsWindowSource.find("editorAPI.SaveProjectDocuments(") == std::string::npos &&
			editorWindowSource.find("IProjectEditorAPI& projectAPI = editorAPI") != std::string::npos &&
			editorWindowSource.find("editorAPI.GetProjectConfigSnapshot(") == std::string::npos &&
			editorWindowSource.find("editorAPI.GetProjectRootPath(") == std::string::npos &&
			editorWindowSource.find("editorAPI.OpenProject(") == std::string::npos &&
			editorWindowSource.find("editorAPI.CloseProject(") == std::string::npos &&
			editorWindowSource.find("editorAPI.SaveProjectDocuments(") == std::string::npos &&
			scriptorWindowSource.find("IProjectEditorAPI& projectAPI = editorAPI") != std::string::npos &&
			scriptorWindowSource.find("editorAPI.GetProjectRootPath(") == std::string::npos,
			"Project lifecycle or configuration operations escaped their domain API facet");
		Check(editorApiHeader.find("public IUIEditorAPI") != std::string::npos &&
			countText(uiApiHeader, "virtual ") == 8 &&
			editorApiHeader.find("OpenUIDocument(") == std::string::npos &&
			editorApiHeader.find("CloseUIDocument(") == std::string::npos &&
			editorApiHeader.find("SetUIDocumentVisible(") == std::string::npos &&
			editorApiHeader.find("GetUIDocumentSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetUIDiagnostics(") == std::string::npos &&
			editorApiHeader.find("RequestUIPreview(") == std::string::npos &&
			editorApiHeader.find("GetUIPreviewTexture(") == std::string::npos &&
			uiEditorWindowSource.find("IUIEditorAPI& uiAPI = api") != std::string::npos &&
			uiEditorWindowSource.find("DrawUIEditorContents(Vans::EditorAPI::IUIEditorAPI& api)") != std::string::npos &&
			uiEditorWindowSource.find("LoadPreview(Vans::EditorAPI::IEngineEditorAPI&") == std::string::npos &&
			uiEditorWindowSource.find("UnloadPreview(Vans::EditorAPI::IEngineEditorAPI&") == std::string::npos &&
			uiEditorWindowSource.find("DrawMetaPanel(Vans::EditorAPI::IEngineEditorAPI&") == std::string::npos &&
			uiEditorWindowSource.find("DrawPreviewViewport(Vans::EditorAPI::IEngineEditorAPI&") == std::string::npos,
			"UI document or preview operations escaped their domain API facet");
		Check(editorApiHeader.find("public IRenderEditorAPI") != std::string::npos &&
			editorApiHeader.find("GetTransparencySettings(") == std::string::npos &&
			editorApiHeader.find("ApplyTransparencySettings(") == std::string::npos &&
			projectSettingsWindowSource.find("renderAPI.GetTransparencySettings(") != std::string::npos &&
			projectSettingsWindowSource.find("renderAPI.ApplyTransparencySettings(") != std::string::npos &&
			editorApiHeader.find("GetProjectRenderResourceSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyProjectRenderPassSettings(") == std::string::npos &&
			projectSettingsWindowSource.find("renderAPI.GetProjectRenderResourceSettings(") != std::string::npos &&
			projectSettingsWindowSource.find("renderAPI.ApplyProjectRenderPassSettings(") != std::string::npos &&
			editorApiHeader.find("ApplyTextureStreamingMode(") == std::string::npos &&
			projectSettingsWindowSource.find("renderAPI.ApplyTextureStreamingMode(") != std::string::npos &&
			editorApiHeader.find("PrepareSceneRenderResourceEdit(") == std::string::npos &&
			inspectorWindowSource.find("render->PrepareSceneRenderResourceEdit(") != std::string::npos &&
			editorWindowSource.find(">(editorAPI).ProcessPendingRenderResourceChanges(") != std::string::npos &&
			editorApiHeader.find("GetViewportPreview(") == std::string::npos &&
			editorApiHeader.find("GetUpscalerSettings(") == std::string::npos &&
			editorApiHeader.find("GetUpscalerCapabilities(") == std::string::npos &&
			editorApiHeader.find("ApplyUpscalerSettings(") == std::string::npos &&
			editorApiHeader.find("GetCommandRecordingSettings(") == std::string::npos &&
			editorApiHeader.find("SetCommandRecordingSettings(") == std::string::npos &&
			editorApiHeader.find("QueryRenderTexturePreviews(") == std::string::npos &&
			editorApiHeader.find("GetAmbientSkyCacheDebugMode(") == std::string::npos &&
			editorApiHeader.find("SetAmbientSkyCacheDebugMode(") == std::string::npos &&
			editorApiHeader.find("RequestPunctualShadowDebugPreview(") == std::string::npos &&
			editorApiHeader.find("GetPunctualShadowDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("ApplyPunctualScreenSpaceShadowSettings(") == std::string::npos &&
			editorApiHeader.find("GetRenderBackendDiagnostics(") == std::string::npos &&
			editorApiHeader.find("GetPipelineRegistryStats(") == std::string::npos &&
			editorApiHeader.find("GetRenderDocStatus(") == std::string::npos &&
			editorApiHeader.find("SetRenderDocAPIValidationEnabled(") == std::string::npos &&
			editorApiHeader.find("SetRenderDocReferenceAllResources(") == std::string::npos &&
			editorApiHeader.find("CaptureNextRenderDocFrame(") == std::string::npos &&
			editorApiHeader.find("OpenRenderDocUI(") == std::string::npos &&
			editorApiHeader.find("GetMainCameraHiZCullDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetViewportTexture(") == std::string::npos &&
			apiHeader.find("GetViewportTexture(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::GetViewportTexture(") == std::string::npos &&
			gBufferWindowSource.find("ShowWindow(static_cast<Vans::EditorAPI::IRenderEditorAPI&>(editorAPI))") != std::string::npos &&
			gBufferWindowSource.find("ShowWindow(Vans::EditorAPI::IRenderEditorAPI& renderAPI)") != std::string::npos &&
			gBufferWindowSource.find("editorAPI.QueryRenderTexturePreviews(") == std::string::npos &&
			renderDebugWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			renderDebugWindowSource.find("DrawRenderBackendDiagnostics(Vans::EditorAPI::IRenderEditorAPI&") != std::string::npos &&
			shadowDebuggerWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			shadowDebuggerWindowSource.find("editorAPI.RequestPunctualShadowDebugPreview(") == std::string::npos &&
			projectSettingsWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			projectSettingsWindowSource.find("editorAPI.GetUpscalerSettings(") == std::string::npos &&
			projectSettingsWindowSource.find("editorAPI.SetCommandRecordingSettings(") == std::string::npos &&
			sceneWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("editorAPI.GetViewportPreview(") == std::string::npos &&
			pcgSplinesSource.find("IRenderEditorAPI& renderAPI=api") != std::string::npos &&
			pcgSplinesSource.find("api.QueryRenderTexturePreviews(") == std::string::npos &&
			reflectionProbeWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			reflectionProbeWindowSource.find("editorAPI.QueryRenderTexturePreviews(") == std::string::npos &&
			waterWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			waterWindowSource.find("Vans::EditorAPI::IRenderEditorAPI& editorAPI,") != std::string::npos &&
			hiZWindowSource.find("IRenderEditorAPI& renderAPI = editorAPI") != std::string::npos &&
			hiZWindowSource.find("editorAPI.GetMainCameraHiZCullDebugSnapshot(") == std::string::npos,
			"Render viewport settings or diagnostics escaped their domain API facet");
		Check(editorApiHeader.find("public IShaderEditorAPI") != std::string::npos &&
			editorApiHeader.find("public IReflectionProbeEditorAPI") != std::string::npos &&
			editorApiHeader.find("public IGIEditorAPI") != std::string::npos &&
			editorApiHeader.find("public IWaterEditorAPI") != std::string::npos &&
			countText(shaderApiHeader, "virtual ") == 4 &&
            shaderApiHeader.find("GetShaderProgramSourceRevision(") != std::string::npos &&
            editorApiHeader.find("GetShaderProgramSourceRevision(") == std::string::npos &&
			countText(reflectionProbeApiHeader, "virtual ") == 10 &&
			countText(giApiHeader, "virtual ") == 10 &&
			countText(waterApiHeader, "virtual ") == 4 &&
			editorApiHeader.find("QueryShaderProgramSources(") == std::string::npos &&
			editorApiHeader.find("ApplyShaderUpdatesAtRenderSafePoint(") == std::string::npos &&
			editorApiHeader.find("AdoptReflectionProbePlacement(") == std::string::npos &&
			editorApiHeader.find("GetReflectionProbeSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyReflectionProbeSettings(") == std::string::npos &&
			editorApiHeader.find("GenerateAutoReflectionProbes(") == std::string::npos &&
			editorApiHeader.find("ClearAutoReflectionProbes(") == std::string::npos &&
			editorApiHeader.find("BakeReflectionPartitions(") == std::string::npos &&
			editorApiHeader.find("BakeSelectedReflectionPartition(") == std::string::npos &&
			editorApiHeader.find("SaveReflectionProbeConfiguration(") == std::string::npos &&
			editorApiHeader.find("PinReflectionProbe(") == std::string::npos &&
			editorApiHeader.find("GetGIFrameCost(") == std::string::npos &&
			giApiHeader.find("GetGIFrameCost(") != std::string::npos &&
			giWindowSource.find("giAPI.GetGIFrameCost(") != std::string::npos &&
			editorApiHeader.find("GetGIFrameWork(") == std::string::npos &&
			giApiHeader.find("GetGIFrameWork(") != std::string::npos &&
			giWindowSource.find("giAPI.GetGIFrameWork(") != std::string::npos &&
			editorApiHeader.find("GetGIMemorySnapshot(") == std::string::npos &&
			giApiHeader.find("GetGIMemorySnapshot(") != std::string::npos &&
			giWindowSource.find("giAPI.GetGIMemorySnapshot(") != std::string::npos &&
			editorApiHeader.find("GetGISettings(") == std::string::npos &&
			editorApiHeader.find("ApplyGISettings(") == std::string::npos &&
			editorApiHeader.find("SaveGIConfiguration(") == std::string::npos &&
			editorApiHeader.find("SetGIProbeVisualization(") == std::string::npos &&
			editorApiHeader.find("GetGIProbeDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("RequestGIRTPreviews(") == std::string::npos &&
			editorApiHeader.find("GetWaterSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyWaterSettings(") == std::string::npos &&
			editorApiHeader.find("GetWaterRuntimeStats(") == std::string::npos &&
			editorApiHeader.find("RebuildReflectionProbeResources(") == std::string::npos &&
			apiHeader.find("RebuildReflectionProbeResources(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::RebuildReflectionProbeResources(") == std::string::npos &&
			shaderHotReloadHeader.find("IShaderEditorAPI& engineAPI") != std::string::npos &&
			shaderHotReloadHeader.find("IEngineEditorAPI") == std::string::npos &&
			shaderHotReloadSource.find("IShaderEditorAPI& engineAPI") != std::string::npos &&
			reflectionProbeWindowSource.find("IReflectionProbeEditorAPI& probeAPI = editorAPI") != std::string::npos &&
			reflectionProbeWindowSource.find("editorAPI.GetReflectionProbeSettings(") == std::string::npos &&
			giWindowSource.find("IGIEditorAPI& giAPI = editorAPI") != std::string::npos &&
			giWindowSource.find("editorAPI.GetGISettings(") == std::string::npos &&
			waterWindowSource.find("IWaterEditorAPI& waterAPI = editorAPI") != std::string::npos &&
			waterWindowSource.find("editorAPI.GetWaterSettings(") == std::string::npos &&
			gizmoSource.find("IGIEditorAPI& giAPI = api") != std::string::npos &&
			gizmoSource.find("IReflectionProbeEditorAPI& probeAPI = api") != std::string::npos &&
			gizmoSource.find("api.GetGISettings(") == std::string::npos &&
			gizmoSource.find("api.GetReflectionProbeSettings(") == std::string::npos,
			"Shader Probe GI or Water operations escaped their domain API facets");
		Check(editorApiHeader.find("public ISceneSettingsEditorAPI") != std::string::npos &&
            sceneSettingsApiHeader.find("GetWindWeatherSettings(")!=std::string::npos &&
            sceneSettingsApiHeader.find("ApplyWindWeatherSettings(")!=std::string::npos &&
            sceneSettingsApiHeader.find("CommitWindWeatherSettings(")!=std::string::npos &&
			editorApiHeader.find("GetLightingSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyLightingSettings(") == std::string::npos &&
			editorApiHeader.find("GetPostProcessSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyPostProcessSettings(") == std::string::npos &&
			editorApiHeader.find("CommitPostProcessSettings(") == std::string::npos &&
			editorApiHeader.find("GetEnvironmentSettings(") == std::string::npos &&
			editorApiHeader.find("ApplyEnvironmentSettings(") == std::string::npos &&
			editorApiHeader.find("CommitEnvironmentSettings(") == std::string::npos &&
			editorApiHeader.find("ConsumeScenePropertyEdits(") == std::string::npos &&
			editorApiHeader.find("CommitLightingChanges(") == std::string::npos &&
			apiHeader.find("CommitLightingChanges(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::CommitLightingChanges(") == std::string::npos &&
			lightWindowHeader.find("RenderCore/") == std::string::npos &&
			lightWindowSource.find("ISceneSettingsEditorAPI& sceneSettingsAPI = editorAPI") != std::string::npos &&
			lightWindowSource.find("sceneSettingsAPI.GetLightingSettings(") != std::string::npos &&
			postProcessWindowSource.find("ISceneSettingsEditorAPI& sceneSettingsAPI = editorAPI") != std::string::npos &&
			postProcessWindowSource.find("sceneSettingsAPI.GetPostProcessSettings(") != std::string::npos &&
			editorWindowSource.find("ISceneSettingsEditorAPI& sceneSettingsAPI = editorAPI") == std::string::npos &&
			editorWindowSource.find("ConsumeScenePropertyEdits(") == std::string::npos &&
			apiHeader.find("m_PendingScenePropertyEdits") == std::string::npos &&
			apiSource.find("m_PendingScenePropertyEdits") == std::string::npos &&
			apiSource.find("m_SceneAuthoringHost->SetSceneValue(") != std::string::npos &&
			pcgCreationSource.find("VansAssetMetaStorage::StageSave(") == std::string::npos &&
			enginePcgSplinesSource.find("VansAssetMetaStorage::StageSave(") == std::string::npos &&
			pcgCreationSource.find("VansAuthoringAssetCreationService::CreateBundle(") != std::string::npos &&
			enginePcgSplinesSource.find("VansAuthoringAssetCreationService::CreateBundle(") != std::string::npos &&
			authoringAssetCreationSource.find("VansAssetMetaStorage::StageSave(") != std::string::npos &&
			authoringAssetCreationSource.find("VansAssetObjectBootstrapper::Publish(") != std::string::npos &&
			renderSceneHeader.find("EditorAnimationPreview") == std::string::npos &&
			renderSceneHeader.find("m_EditorPreviewDrivenAnimationNodes") == std::string::npos &&
			renderSceneHeader.find("BeginExternalAnimationEvaluation(") != std::string::npos &&
			renderSceneHeader.find("EvaluateExternalAnimationStep(") != std::string::npos,
			"Lighting PostProcess Environment or Scene property edits escaped their domain API facet");
		Check(editorApiHeader.find("public IRuntimeSceneEditorAPI") != std::string::npos &&
			editorApiHeader.find("CreateRuntimeSceneEntities(") == std::string::npos &&
			editorApiHeader.find("PrepareModelAssetPlacement(") == std::string::npos &&
			editorApiHeader.find("DestroyRuntimeEntity(") == std::string::npos &&
			editorApiHeader.find("DestroyRuntimeSceneEntities(") == std::string::npos &&
			editorApiHeader.find("ReparentRuntimeEntity(") == std::string::npos &&
			editorApiHeader.find("IsRuntimeSceneReady(") == std::string::npos &&
			editorApiHeader.find("IsRuntimeSceneSwitching(") == std::string::npos &&
			editorApiHeader.find("LoadRuntimeScene(") == std::string::npos &&
			editorApiHeader.find("UnloadRuntimeScene(") == std::string::npos &&
			editorApiHeader.find("UnloadRuntimeProjectResources(") == std::string::npos &&
			apiHeader.find("ProjectMeshLoadResult EnsureProjectMeshLoaded(") != std::string::npos &&
			apiHeader.find("ProjectMeshSnapshot GetProjectMeshInfo(") != std::string::npos &&
			apiHeader.find("std::string GetDefaultMaterialAssetName() const;") != std::string::npos &&
			modelPlacementHeader.find("EngineAPIImpl& editorAPI") != std::string::npos &&
			modelPlacementHeader.find("IEngineEditorAPI") == std::string::npos &&
			modelPlacementSource.find("ProjectMeshLoadResult") != std::string::npos &&
			publicDtoHeader.find("struct MeshLoadRequest") == std::string::npos &&
			publicDtoHeader.find("struct ProjectMeshInfoSnapshot") == std::string::npos &&
			publicDtoHeader.find("struct ProjectMeshAliasRequest") == std::string::npos &&
			editorApiHeader.find("RegisterProjectMeshAlias(") == std::string::npos &&
			apiHeader.find("RegisterProjectMeshAlias(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::RegisterProjectMeshAlias(") == std::string::npos &&
			editorApiHeader.find("MakeUniqueRuntimeEntityName(") == std::string::npos &&
			apiHeader.find("MakeUniqueRuntimeEntityName(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::MakeUniqueRuntimeEntityName(") == std::string::npos &&
			editorApiHeader.find("AreRuntimeProjectResourcesLoaded(") == std::string::npos &&
			apiHeader.find("AreRuntimeProjectResourcesLoaded(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::AreRuntimeProjectResourcesLoaded(") == std::string::npos &&
			sceneAssetPlacementHeader.find("IRuntimeSceneEditorAPI& editorAPI") != std::string::npos &&
			sceneEntityCreationHeader.find("IRuntimeSceneEditorAPI& editorAPI") != std::string::npos &&
			editorWindowSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI") != std::string::npos &&
			editorPrefabSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = *api") != std::string::npos &&
			hierarchyWindowSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI") != std::string::npos &&
			inspectorWindowSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = api") != std::string::npos &&
			sceneWindowSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI") != std::string::npos &&
			sceneAnimationPreviewSource.find("IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI") != std::string::npos,
			"Runtime Scene operations escaped their facet or private placement helpers remained public");
		Check(editorApiHeader.find("public ISceneInteractionEditorAPI") != std::string::npos &&
			countText(sceneInteractionApiHeader, "virtual ") == 11 &&
            sceneInteractionApiHeader.find("TryGetRuntimePunctualLightBinding(") != std::string::npos &&
            editorApiHeader.find("TryGetRuntimePunctualLightBinding(") == std::string::npos &&
			countText(editorApiHeader, "virtual ") == 0 &&
			editorApiHeader.find("CaptureEditorViewportCamera(") == std::string::npos &&
			editorApiHeader.find("RestoreEditorViewportCamera(") == std::string::npos &&
			editorApiHeader.find("ApplyRuntimeEntityPreviewChange(") == std::string::npos &&
			editorApiHeader.find("ApplyRuntimeMaterialPreviewChange(") == std::string::npos &&
			editorApiHeader.find("PickEditorScene(") == std::string::npos &&
			editorApiHeader.find("QueryEditorSceneBounds(") == std::string::npos &&
			editorApiHeader.find("GetRuntimeTransform(") == std::string::npos &&
			editorApiHeader.find("BuildRuntimeMultiMeshExpansionSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetRuntimeCollisionLayerNames(") == std::string::npos &&
			editorApiHeader.find("ApplyRuntimeTransform(") == std::string::npos &&
			apiHeader.find("ApplyRuntimeTransform(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::ApplyRuntimeTransform(") == std::string::npos &&
			publicDtoHeader.find("struct RuntimeTransformEditResult") == std::string::npos &&
			editorPrefabSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = *api") != std::string::npos &&
			editorWindowSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI") != std::string::npos &&
			editorHistoryAdapterSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI,") != std::string::npos &&
			scenePickingServiceHeader.find("ISceneInteractionEditorAPI& editorAPI") != std::string::npos &&
			scenePickingServiceHeader.find("IEngineEditorAPI") == std::string::npos &&
			scenePickingServiceSource.find("ISceneInteractionEditorAPI& editorAPI") != std::string::npos &&
			sceneViewCommandsSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = api") != std::string::npos &&
			gizmoSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = api") != std::string::npos &&
			inspectorWindowSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = api") != std::string::npos &&
			projectSettingsWindowSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI") != std::string::npos,
			"Scene interaction or preview operations escaped their facet or dead transform command survived");
		Check(editorApiHeader.find("public IVehicleEditorAPI") != std::string::npos &&
			countText(vehicleApiHeader, "virtual ") == 2 &&
			editorApiHeader.find("GetVehicleDebugSnapshot(") == std::string::npos &&
			sceneWindowSource.find("IVehicleEditorAPI& vehicleAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("vehicleAPI.GetVehicleDebugSnapshot(") != std::string::npos &&
			sceneWindowSource.find("editorAPI.GetVehicleDebugSnapshot(") == std::string::npos,
			"Vehicle diagnostics escaped their API facet");
		Check(editorApiHeader.find("public IPlayModeEditorAPI") != std::string::npos &&
			countText(playModeApiHeader, "virtual ") == 5 &&
			editorApiHeader.find("UpdateGameCursorViewport(") == std::string::npos &&
			editorApiHeader.find("IsGameCursorHidden(") == std::string::npos &&
			editorApiHeader.find("GetPlayState(") == std::string::npos &&
			editorApiHeader.find("SetPlayState(") == std::string::npos &&
			editorWindowSource.find("IPlayModeEditorAPI& playModeAPI") != std::string::npos &&
			editorPrefabSource.find("IPlayModeEditorAPI& playModeAPI = *api") != std::string::npos &&
			sceneViewCommandsSource.find("IPlayModeEditorAPI& playModeAPI = api") != std::string::npos &&
			gafDebuggerSource.find("IPlayModeEditorAPI& playModeAPI = editorAPI") != std::string::npos &&
			hierarchyWindowSource.find("IPlayModeEditorAPI& playModeAPI = editorAPI") != std::string::npos &&
			postProcessWindowSource.find("IPlayModeEditorAPI& playModeAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("IPlayModeEditorAPI& playModeAPI = editorAPI") != std::string::npos &&
			timelineEditorHeader.find("IPlayModeEditorAPI* m_PlayModeAPI") != std::string::npos &&
			timelineEditorSource.find("m_PlayModeAPI->GetPlayState(") != std::string::npos,
			"Play state or game viewport cursor operations escaped their API facet");
		const std::size_t engineApiPrivateSection = apiHeader.find("\n\tprivate:");
		const std::size_t privateVehicleStep = apiHeader.find("void StepRuntimeVehicle(");
		Check(editorApiHeader.find("public IRuntimePhysicsEditorAPI") != std::string::npos &&
			countText(runtimePhysicsApiHeader, "virtual ") == 7 &&
			editorApiHeader.find("InstallRuntimeVehiclePhysicsStepCallback(") == std::string::npos &&
			editorApiHeader.find("ClearRuntimePhysicsStepCallback(") == std::string::npos &&
			editorApiHeader.find("IsRuntimePhysicsRunning(") == std::string::npos &&
			editorApiHeader.find("StartRuntimePhysicsIfNeeded(") == std::string::npos &&
			editorApiHeader.find("PauseRuntimePhysics(") == std::string::npos &&
			editorApiHeader.find("ResumeRuntimePhysics(") == std::string::npos &&
			editorApiHeader.find("SyncRuntimePhysicsTransforms(") == std::string::npos &&
			editorApiHeader.find("PrepareRuntimeCharacterLocomotion(") == std::string::npos &&
			editorApiHeader.find("FlushRuntimeCharacterControllerTransforms(") == std::string::npos &&
			editorApiHeader.find("StepRuntimeVehicle(") == std::string::npos &&
			editorApiHeader.find("SetRuntimeVehicleInput(") == std::string::npos &&
			apiHeader.find("SetRuntimeVehicleInput(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::SetRuntimeVehicleInput(") == std::string::npos &&
			engineApiPrivateSection != std::string::npos && privateVehicleStep > engineApiPrivateSection &&
			editorWindowSource.find("IRuntimePhysicsEditorAPI& runtimePhysicsAPI") != std::string::npos,
			"Runtime Physics operations escaped their facet or dead Vehicle input bridge survived");
		Check(editorApiHeader.find("public IRuntimeFrameEditorAPI") != std::string::npos &&
			countText(runtimeFrameApiHeader, "virtual ") == 2 &&
			editorApiHeader.find("UpdateRuntimeNonCameraScripts(") == std::string::npos &&
			editorApiHeader.find("AdvanceCameraRuntime(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeActionsEarly(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeAI(") == std::string::npos &&
			editorApiHeader.find("PrepareRuntimeNavigation(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeNavigation(") == std::string::npos &&
			runtimeFrameApiHeader.find("virtual void RunRuntimeGameplayFrame(") != std::string::npos &&
			editorApiHeader.find("RunRuntimeActionLateContinuation(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeTimelinesPostScript(") == std::string::npos &&
			editorApiHeader.find("BeginRuntimeCameraControlFrame(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeCameraScripts(") == std::string::npos &&
			editorApiHeader.find("CaptureRuntimeCameraControlBase(") == std::string::npos &&
			editorApiHeader.find("UpdateRuntimeTimelinesCamera(") == std::string::npos &&
			editorApiHeader.find("UpdateTimelinePreviewsPostScript(") == std::string::npos &&
			editorApiHeader.find("UpdateTimelinePreviewsCamera(") == std::string::npos &&
			editorApiHeader.find("ResolveRuntimeCameraControlFrame(") == std::string::npos &&
			editorWindowSource.find("runtimeFrameAPI.RunRuntimeGameplayFrame(") != std::string::npos &&
			editorWindowSource.find("VansRuntimeFrameScheduler::RunGameplay(") == std::string::npos &&
			apiSource.find("VansSceneRuntimeFramePort runtimePort(") != std::string::npos,
			"Editor runtime phases bypassed the shared Scene frame port");
		Check(editorApiHeader.find("public IScriptLifecycleEditorAPI") != std::string::npos &&
			countText(scriptLifecycleApiHeader, "virtual ") == 4 &&
			editorApiHeader.find("InitializeRuntimeScripts(") == std::string::npos &&
			editorApiHeader.find("SetupRuntimeScriptProjectVenv(") == std::string::npos &&
			editorApiHeader.find("ReloadRuntimeScripts(") == std::string::npos &&
			editorApiHeader.find("ReloadRuntimeScriptModule(") == std::string::npos &&
			apiHeader.find("ReloadRuntimeScriptModule(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::ReloadRuntimeScriptModule(") == std::string::npos &&
			editorWindowSource.find("IScriptLifecycleEditorAPI& scriptLifecycleAPI") != std::string::npos &&
			editorWindowSource.find("editorAPI.SetupRuntimeScriptProjectVenv(") == std::string::npos &&
			editorWindowSource.find("startupEditorAPI.InitializeRuntimeScripts(") == std::string::npos &&
			scriptorWindowSource.find("IScriptLifecycleEditorAPI& scriptLifecycleAPI = editorAPI") != std::string::npos &&
			scriptorWindowSource.find("scriptLifecycleAPI.ReloadRuntimeScripts(") != std::string::npos &&
			scriptorWindowSource.find("editorAPI.ReloadRuntimeScripts(") == std::string::npos,
			"Script lifecycle operations escaped their facet or duplicate reload bridge survived");
		Check(editorApiHeader.find("public IRuntimeCommandHistoryEditorAPI") != std::string::npos &&
			countText(runtimeCommandHistoryApiHeader, "virtual ") == 5 &&
			editorApiHeader.find("BreakCommandMergeGroup(") == std::string::npos &&
			editorApiHeader.find("GetRuntimeCommandHistory(") == std::string::npos &&
			editorApiHeader.find("CanUndo(") == std::string::npos &&
			editorApiHeader.find("CanRedo(") == std::string::npos &&
			editorApiHeader.find("Undo(") == std::string::npos &&
			editorApiHeader.find("Redo(") == std::string::npos &&
			apiHeader.find("bool CanUndo() const override") == std::string::npos &&
			apiHeader.find("bool CanRedo() const override") == std::string::npos &&
			apiSource.find("EngineAPIImpl::CanUndo(") == std::string::npos &&
			apiSource.find("EngineAPIImpl::CanRedo(") == std::string::npos &&
			editorHistoryAdapterSource.find(
				"IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI,") != std::string::npos &&
			editorHistoryAdapterSource.find("IEngineEditorAPI") == std::string::npos &&
			editorHistoryAdapterSource.find("editorAPI.GetRuntimeCommandHistory(") == std::string::npos &&
			editorHistoryAdapterSource.find("[api = &editorAPI]() { api->Undo()") == std::string::npos &&
			editorWindowSource.find(
				"IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI = editorAPI") != std::string::npos &&
			lightWindowSource.find(
				"IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI = editorAPI") != std::string::npos &&
			lightWindowSource.find("editorAPI.BreakCommandMergeGroup(") == std::string::npos &&
			postProcessWindowSource.find(
				"IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI = editorAPI") != std::string::npos &&
			postProcessWindowSource.find("editorAPI.BreakCommandMergeGroup(") == std::string::npos,
			"Runtime command history escaped its facet or dead CanUndo CanRedo helpers survived");
		Check(editorApiHeader.find("public IAnimationEditorAPI") != std::string::npos &&
			countText(animationApiHeader, "virtual ") == 15 &&
			editorApiHeader.find("GetAnimationAssetBinding(") == std::string::npos &&
			editorApiHeader.find("GetSceneSkeletonHierarchy(") == std::string::npos &&
			editorApiHeader.find("GetSceneSkeletonNodePose(") == std::string::npos &&
			editorApiHeader.find("GetSkeletonDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetAssetSkeletonSnapshot(") == std::string::npos &&
			editorApiHeader.find("DecodeAnimatorDocument(") == std::string::npos &&
			editorApiHeader.find("EncodeAnimatorDocument(") == std::string::npos &&
			editorApiHeader.find("DecodeBoneMaskDocument(") == std::string::npos &&
			editorApiHeader.find("EncodeBoneMaskDocument(") == std::string::npos &&
			editorApiHeader.find("DecodeAnimationRigDocument(") == std::string::npos &&
			editorApiHeader.find("EncodeAnimationRigDocument(") == std::string::npos &&
			animationApiHeader.find("CompileAnimationRigDocument(") != std::string::npos &&
			editorApiHeader.find("CompileAnimationRigDocument(") == std::string::npos &&
			animationApiHeader.find("CompileRetargetProfileDocument(") != std::string::npos &&
			editorApiHeader.find("CompileRetargetProfileDocument(") == std::string::npos &&
			editorApiHeader.find("CompileBoneMaskDocument(") == std::string::npos &&
			editorWindowSource.find("IAnimationEditorAPI& animationAPI") != std::string::npos &&
			hierarchyWindowSource.find("IAnimationEditorAPI& animationAPI = editorAPI") != std::string::npos &&
			sceneViewCommandsSource.find("IAnimationEditorAPI& animationAPI = api") != std::string::npos &&
			gizmoSource.find("IAnimationEditorAPI&>(api).GetSkeletonDebugSnapshot") != std::string::npos &&
			skeletonDebugWindowSource.find("IAnimationEditorAPI& animationAPI = editorAPI") != std::string::npos &&
			animGraphEditorHeader.find("IAnimationEditorAPI* m_AnimationAPI") != std::string::npos &&
			animGraphEditorHeader.find("IAssetEditorAPI* m_AssetAPI") != std::string::npos &&
			animGraphEditorHeader.find("IEngineEditorAPI* m_ActiveAPI") == std::string::npos &&
			animGraphEditorSource.find("m_AnimationAPI->EncodeAnimatorDocument(") != std::string::npos &&
			animGraphEditorSource.find("m_AssetAPI->ResolveAssetPath(") != std::string::npos &&
			boneMaskEditorHeader.find("IAnimationEditorAPI* m_AnimationAPI") != std::string::npos &&
			boneMaskEditorHeader.find("IEngineEditorAPI* m_ActiveAPI") == std::string::npos &&
			boneMaskEditorSource.find("m_AnimationAPI->CompileBoneMaskDocument(") != std::string::npos &&
			inspectorWindowSource.find("DrawRigCompilation(Vans::EditorAPI::IAnimationEditorAPI& api)") != std::string::npos &&
			editorAssetSaveServiceSource.find("animation->CompileAnimationRigDocument(") != std::string::npos &&
			editorAssetSaveServiceSource.find("animation->CompileRetargetProfileDocument(") != std::string::npos &&
			sceneAnimationPreviewSource.find("IAnimationEditorAPI& animationAPI = editorAPI") != std::string::npos &&
			sceneAnimationPreviewSource.find("editorAPI.DecodeAnimatorDocument(") == std::string::npos &&
			sceneAnimationPreviewIKSource.find("IAnimationEditorAPI& animationAPI = api") != std::string::npos &&
			sceneAnimationPreviewIKSource.find("api.EncodeAnimatorDocument(") == std::string::npos &&
			sceneAnimationPreviewRigSource.find("IAnimationEditorAPI& animationAPI = api") != std::string::npos &&
			sceneAnimationPreviewRigSource.find("api.DecodeAnimationRigDocument(") == std::string::npos,
			"Animation tooling operations escaped their domain API facet");
		Check(editorApiHeader.find("public IAnimationPreviewEditorAPI") != std::string::npos &&
			countText(animationPreviewApiHeader, "virtual ") == 21 &&
			editorApiHeader.find("CreateAnimationPreview(") == std::string::npos &&
			editorApiHeader.find("UpdateAnimationPreviewDefinition(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewPlayback(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewParameter(") == std::string::npos &&
			editorApiHeader.find("SwitchAnimationPreviewGraphSet(") == std::string::npos &&
			editorApiHeader.find("TriggerAnimationPreviewSlot(") == std::string::npos &&
			editorApiHeader.find("TickAnimationPreview(") == std::string::npos &&
			editorApiHeader.find("GetAnimationPreviewSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetAnimationPreviewRigSnapshot(") == std::string::npos &&
			editorApiHeader.find("QueryAnimationPreviewSceneEntities(") == std::string::npos &&
			editorApiHeader.find("GetAnimationPreviewWorkingRigDocument(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewRigDefinition(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewRigSocketTransform(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewRigAttachmentProfile(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewTargetBindings(") == std::string::npos &&
			editorApiHeader.find("AdoptAnimationPreviewSceneChanges(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewAttachmentTransform(") == std::string::npos &&
			editorApiHeader.find("SetAnimationPreviewAttachmentBinding(") == std::string::npos &&
			editorApiHeader.find("PrepareAnimationPreviewSave(") == std::string::npos &&
			editorApiHeader.find("DestroyAnimationPreview(") == std::string::npos &&
			sceneAnimationPreviewHeader.find(
				"IAnimationPreviewEditorAPI* m_ActivePreviewAPI") != std::string::npos &&
			sceneAnimationPreviewHeader.find("IEngineEditorAPI* m_ActiveAPI") == std::string::npos &&
			sceneAnimationPreviewSource.find(
				"IAnimationPreviewEditorAPI& previewAPI = editorAPI") != std::string::npos &&
			sceneAnimationPreviewSource.find("editorAPI.SetAnimationPreview") == std::string::npos &&
			sceneAnimationPreviewSource.find("editorAPI.GetAnimationPreview") == std::string::npos &&
			sceneAnimationPreviewIKSource.find(
				"IAnimationPreviewEditorAPI& previewAPI = api") != std::string::npos &&
			sceneAnimationPreviewIKSource.find("api.SetAnimationPreview") == std::string::npos &&
			sceneAnimationPreviewIKSource.find("api.GetAnimationPreview") == std::string::npos &&
			sceneAnimationPreviewRigSource.find(
				"IAnimationPreviewEditorAPI& previewAPI = api") != std::string::npos &&
			sceneAnimationPreviewRigSource.find("api.SetAnimationPreview") == std::string::npos &&
			sceneAnimationPreviewRigSource.find("api.GetAnimationPreview") == std::string::npos,
			"Animation Preview session operations escaped their domain API facet");
		Check(editorApiHeader.find("public IAIEditorAPI") != std::string::npos &&
			editorApiHeader.find("public IMotionMatchingEditorAPI") != std::string::npos &&
			editorApiHeader.find("public IParticleEditorAPI") != std::string::npos &&
			editorApiHeader.find("GetParticleAuthoringSchema()") == std::string::npos &&
			editorApiHeader.find("GetParticleDebugSnapshot()") == std::string::npos &&
			editorApiHeader.find("GetAIDiagnosticsSnapshot()") == std::string::npos &&
			editorApiHeader.find("GetMotionMatchingDebugSnapshot()") == std::string::npos &&
			aiDebugWindowSource.find("IAIEditorAPI& aiAPI = editorAPI") != std::string::npos &&
			motionMatchingDebugWindowSource.find(
				"IMotionMatchingEditorAPI& motionMatchingAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find(
				"IMotionMatchingEditorAPI& motionMatchingAPI = editorAPI") != std::string::npos &&
			particleDebugWindowSource.find("IParticleEditorAPI& particleAPI = api") != std::string::npos &&
			inspectorWindowSource.find("IParticleEditorAPI& particleAPI = api") != std::string::npos,
			"AI, Motion Matching, or Particle editor operations escaped their domain API facets");
		const std::array<const char*, 29> pcgFacetMethods = {
			"BuildPcgPlantLods", "UpdatePcgSplineAuthoring", "GetPcgSplineStatus", "GetPcgSplineSnapshot", "CreatePcgSplineAsset",
			"BindPcgSplineAsset", "SelectPcgSpline", "ApplyPcgSplineEdit",
			"ExecutePcgSplineCommand", "AppendPcgSplinePoint", "GetPcgEditorSnapshot",
			"CreatePcgLayer", "RemovePcgLayer", "BindPcgRecipeToScene",
			"GetPcgPlantConfiguration", "GetPcgLayerConfiguration",
			"ApplyPcgPlantConfiguration", "ApplyPcgLayerConfiguration",
			"EditPcgConfiguration", "GetPcgMaskPreview", "GetPcgBrushSnapshot",
			"SelectPcgBrushTarget", "ConfigurePcgBrush", "ApplyPcgBrushInput",
			"EditPcgMaskDocument", "EditPcgMaskData", "CreatePcgExclusionMask",
			"GetPcgInstances", "EditPcgInstance"
		};
		Check(editorApiHeader.find("public IPcgEditorAPI") != std::string::npos &&
			countText(pcgApiHeader, "virtual ") == 30,
			"PCG editor facet inheritance or operation count changed");
		for (const char* method : pcgFacetMethods)
			Check(editorApiHeader.find(std::string(method) + "(") == std::string::npos,
				"PCG editor operation returned to the aggregate API body");
		Check(editorAssetSaveServiceSource.find("IPcgEditorAPI& pcgAPI = editorAPI") != std::string::npos &&
			editorAssetSaveServiceSource.find("editorAPI.BuildPcgPlantLods(") == std::string::npos &&
			editorHistoryAdapterSource.find("IPcgEditorAPI& pcgAPI,") != std::string::npos &&
			editorHistoryAdapterSource.find("editorAPI.GetPcgSplineSnapshot(") == std::string::npos &&
			sceneWindowSource.find("IPcgEditorAPI& pcgAPI = editorAPI") != std::string::npos &&
			sceneWindowHeader.find("FinishSplineGizmo(Vans::EditorAPI::IPcgEditorAPI&") != std::string::npos &&
			sceneWindowSplinesSource.find("IEngineEditorAPI") == std::string::npos &&
			pcgWindowSource.find("IPcgEditorAPI& pcgAPI = api") != std::string::npos &&
			pcgWindowSource.find("api.GetPcg") == std::string::npos &&
			pcgWindowSource.find("api.ApplyPcg") == std::string::npos &&
			pcgWindowHeader.find("ShowMaskCanvas(Vans::EditorAPI::IPcgEditorAPI&") != std::string::npos &&
			pcgWindowHeader.find("ShowInstances(Vans::EditorAPI::IPcgEditorAPI&") != std::string::npos &&
			pcgConfigurationSource.find("IPcgEditorAPI& api") != std::string::npos &&
			pcgMaskSource.find("IPcgEditorAPI& api") != std::string::npos &&
			pcgInstancesSource.find("IPcgEditorAPI& api") != std::string::npos &&
			pcgSplinesSource.find("IPcgEditorAPI& pcgAPI=api") != std::string::npos &&
			pcgSplinesSource.find("api.GetPcg") == std::string::npos &&
			pcgSplinesSource.find("api.ApplyPcg") == std::string::npos,
			"PCG editor consumers escaped their domain API facet");
		Check(editorApiHeader.find("GetParticleDiagnostics(") == std::string::npos &&
			apiHeader.find("GetParticleDiagnostics(") == std::string::npos &&
			apiSource.find("GetParticleDiagnostics(") == std::string::npos &&
			engineDtosHeader.find("ParticleDiagnosticsSnapshot") == std::string::npos &&
			engineDtosHeader.find("ParticleEffectSnapshot") == std::string::npos,
			"unused Particle diagnostics EditorAPI bridge or DTOs returned");
		Check(editorApiHeader.find("public ITerrainEditorAPI") != std::string::npos &&
			countText(terrainApiHeader, "virtual ") == 13 &&
			terrainApiHeader.find("GetTerrainRvtDiagnostics()") != std::string::npos &&
			editorApiHeader.find("GetTerrainRvtDiagnostics()") == std::string::npos &&
			editorApiHeader.find("GetTerrainInteraction()") == std::string::npos &&
			editorApiHeader.find("ApplyTerrainInteraction(") == std::string::npos &&
			editorApiHeader.find("GetTerrainSettings()") == std::string::npos &&
			editorApiHeader.find("ApplyTerrainSettings(") == std::string::npos &&
			editorApiHeader.find("GetTerrainEditorSnapshot()") == std::string::npos &&
			editorApiHeader.find("ConfigureTerrainBrush(") == std::string::npos &&
			editorApiHeader.find("ApplyTerrainBrushInput(") == std::string::npos &&
			editorApiHeader.find("UndoTerrainEdit()") == std::string::npos &&
			editorApiHeader.find("RedoTerrainEdit()") == std::string::npos &&
			editorApiHeader.find("RevertTerrainEdits()") == std::string::npos &&
			editorApiHeader.find("SaveTerrainAsset()") == std::string::npos &&
			terrainWindowSource.find("ITerrainEditorAPI& terrainAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("ITerrainEditorAPI& terrainAPI = editorAPI") != std::string::npos &&
			editorHistoryAdapterSource.find("ITerrainEditorAPI& terrainAPI,") != std::string::npos,
			"Terrain editor operations escaped their domain API facet");
		Check(editorApiHeader.find("public ITimelineEditorAPI") != std::string::npos &&
			countText(timelineApiHeader, "virtual ") == 10 &&
			timelineApiHeader.find("GetTimelinePayloadSchemas(") != std::string::npos &&
			timelineApiHeader.find("ValidateTimelinePayload(") != std::string::npos &&
			editorApiHeader.find("GetTimelinePayloadSchemas(") == std::string::npos &&
			editorApiHeader.find("ValidateTimelinePayload(") == std::string::npos &&
			editorApiHeader.find("StartTimelinePreview(") == std::string::npos &&
			editorApiHeader.find("ConfigureTimelinePreviewPlayback(") == std::string::npos &&
			editorApiHeader.find("PlayTimelinePreview(") == std::string::npos &&
			editorApiHeader.find("PauseTimelinePreview(") == std::string::npos &&
			editorApiHeader.find("SeekTimelinePreview(") == std::string::npos &&
			editorApiHeader.find("StopTimelinePreview(") == std::string::npos &&
			editorApiHeader.find("GetTimelinePreview(") == std::string::npos &&
			timelinePreviewSessionHeader.find("ITimelineEditorAPI* m_EditorAPI") != std::string::npos &&
			timelinePreviewSessionHeader.find("IEngineEditorAPI") == std::string::npos &&
			timelinePreviewSessionSource.find(
				"EditorAPI::ITimelineEditorAPI& editorAPI") != std::string::npos,
			"Timeline preview or payload operations escaped their domain API facet");
		Check(editorApiHeader.find("public IGAFEditorAPI") != std::string::npos &&
			countText(gafApiHeader, "virtual ") == 20 &&
			editorApiHeader.find("OpenGAFAsset(") == std::string::npos &&
			editorApiHeader.find("SetGAFAssetField(") == std::string::npos &&
			editorApiHeader.find("ResetGAFAssetField(") == std::string::npos &&
			editorApiHeader.find("EditGAFAssetArray(") == std::string::npos &&
			editorApiHeader.find("GetGAFGraphNodeCatalog(") == std::string::npos &&
			editorApiHeader.find("EditGAFGraph(") == std::string::npos &&
			editorApiHeader.find("UndoGAFAsset(") == std::string::npos &&
			editorApiHeader.find("RedoGAFAsset(") == std::string::npos &&
			editorApiHeader.find("RevertGAFAsset(") == std::string::npos &&
			editorApiHeader.find("SaveGAFAsset(") == std::string::npos &&
			editorApiHeader.find("DiffGAFAsset(") == std::string::npos &&
			editorApiHeader.find("GetGAFProjectConfiguration(") == std::string::npos &&
			editorApiHeader.find("GetGAFTagCatalog(") == std::string::npos &&
			editorApiHeader.find("ApplyGAFProjectConfiguration(") == std::string::npos &&
			editorApiHeader.find("GetGAFRuntimeDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("GetGAFCombatDebugSnapshot(") == std::string::npos &&
			editorApiHeader.find("ControlGAFDebugger(") == std::string::npos &&
			editorApiHeader.find("ControlGAFTrace(") == std::string::npos &&
			editorApiHeader.find("SimulateGAFAction(") == std::string::npos &&
			countText(gameplayActionEditorHeader, "IEngineEditorAPI&") == 1 &&
			gameplayActionEditorHeader.find("IGAFEditorAPI&") != std::string::npos &&
			gameplayActionEditorSource.find("IGAFEditorAPI& gafAPI = editorAPI") != std::string::npos &&
			countText(gafDebuggerHeader, "IEngineEditorAPI&") == 1 &&
			gafDebuggerHeader.find("IGAFEditorAPI&") != std::string::npos &&
			gafDebuggerSource.find("IGAFEditorAPI& gafAPI = editorAPI") != std::string::npos &&
			countText(gafDebuggerSource, "GetPlayState()") == 1 &&
			gafDebuggerSource.find("DrawRuntimeDebugger(gafAPI, runtimePaused)") != std::string::npos &&
			countText(projectSettingsWindowHeader, "IEngineEditorAPI&") == 1 &&
			projectSettingsWindowHeader.find("IGAFEditorAPI&") != std::string::npos &&
			projectSettingsWindowSource.find("IGAFEditorAPI& gafAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("IGAFEditorAPI& gafAPI = editorAPI") != std::string::npos &&
			sceneWindowSource.find("editorAPI.GetGAFCombatDebugSnapshot(") == std::string::npos,
			"GAF authoring, debugging, configuration, or combat overlay escaped its domain API facet");

        const glm::vec3 cameraPosition(4, 7, 15), target(-2, 1, 0);
        const glm::mat4 view = glm::lookAt(cameraPosition, target, glm::vec3(0, 1, 0));
        const auto projection = glm::perspective(glm::radians(53.f), 1.7f, .1f, 200.f);
        for (const auto uv : {glm::vec2(.5f), glm::vec2(.1f,.8f), glm::vec2(.9f,.2f)})
        {
            glm::vec3 rayOrigin, rayDirection; float length;
            Check(VansSceneViewMath::BuildRay(
                projection * view, uv, rayOrigin, rayDirection, length), "perspective unprojection");
            const auto point = projection * view * glm::vec4(rayOrigin + rayDirection * 5.f, 1);
            Check(glm::length(glm::vec2(point.x/point.w*.5f+.5f, .5f-point.y/point.w*.5f)-uv)<1e-4f, "ray/image reprojection mismatch");
        }
        glm::vec3 originA, directionA, originB, directionB; float length;
        const auto ortho = glm::ortho(-5.f,5.f,-3.f,3.f,.1f,100.f)*view;
        Check(VansSceneViewMath::BuildRay(ortho,{.1f,.3f},originA,directionA,length) &&
            VansSceneViewMath::BuildRay(ortho,{.9f,.7f},originB,directionB,length), "orthographic unprojection");
        Check(glm::length(directionA-directionB)<1e-5f && glm::length(originA-originB)>1, "orthographic ray origins");
        Check(!VansSceneViewMath::BuildRay(projection*view,{-1,.5f},originA,directionA,length), "letterbox click accepted");
        Check(!VansSceneViewMath::BuildRay(glm::mat4(0),{.5f,.5f},originA,directionA,length), "singular camera accepted");
        Check(VansSceneViewMath::IntersectBounds(
            {0,0,0}, {1,0,0}, {2,-1,-1}, {3,1,1}, 10), "view ray missed finite bounds");
        Check(!VansSceneViewMath::IntersectBounds(
            {0,0,0}, {1,0,0}, {2,-1,-1}, {3,1,1}, 1.9f), "view ray ignored distance bound");
        Check(!VansSceneViewMath::IntersectBounds(
            {0,2,0}, {1,0,0}, {2,-1,-1}, {3,1,1}, 10), "parallel view ray crossed bounds");

        EditorSceneBounds bounds{true, {-10,-2,-1}, {10,2,1}};
        for (float aspect : {.3f,1.f,3.f})
        {
            glm::vec3 position; float farClip;
            Check(VansSceneViewMath::CalculateFramePosition(
                bounds.available, Vec(bounds.minimum), Vec(bounds.maximum),
                {0,0,-1},45,aspect,.1f,position,farClip), "frame calculation");
            const auto vp=glm::perspective(glm::radians(45.f),aspect,.1f,farClip)*glm::lookAt(position,glm::vec3(0),glm::vec3(0,1,0));
            for (int i=0;i<8;++i)
            {
                const auto p=vp*glm::vec4(i&1?10.f:-10.f,i&2?2.f:-2.f,i&4?1.f:-1.f,1);
                Check(std::abs(p.x/p.w)<1 && std::abs(p.y/p.w)<1 && p.z/p.w>=0 && p.z/p.w<1, "framed corner clipped");
            }
        }
        CameraDevice device; VansCamera camera(&device); VansEditorCameraController control;
        const auto rotation=camera.CaptureView().pose.rotationDegrees;
        Check(control.Frame(&camera,bounds,camera.GetAspectRatio()), "camera rejected frame");
        VansEditorCameraInputState input; input.editMode=true; input.deltaTime=.05f;
        for(int i=0;i<5;++i) control.Update(&camera,input);
        const auto framed=camera.CaptureView();
        Check(glm::length(rotation-framed.pose.rotationDegrees)<1e-5f, "frame changed view orientation");
        bounds.minimum.x+=100; bounds.maximum.x+=100;
        Check(control.Frame(&camera,bounds,camera.GetAspectRatio()), "second frame");
        input.cancelFraming=true; control.Update(&camera,input);
        Check(glm::length(camera.CaptureView().pose.position-framed.pose.position)<1e-5f, "cancel did not stop focus");
        Check(control.Frame(&camera,bounds,camera.GetAspectRatio()), "third frame");
        input.cancelFraming=false; input.editMode=false; control.Update(&camera,input);
        Check(glm::length(camera.CaptureView().pose.position-framed.pose.position)<1e-5f, "focus leaked into play mode");

        auto& selection=VansEditorSelectionService::Get();
        EditorObjectHandle first,second;
        first.domain=second.domain=EditorObjectDomain::SceneEntity;
        first.guid=first.entityGuid="first"; second.guid=second.entityGuid="second";
        selection.Apply(EditorSelectionOperation::Replace,{first,second},second,"test");
        selection.Apply(EditorSelectionOperation::Toggle,{second},second,"test");
        Check(selection.Contains(first) && !selection.Contains(second) && selection.EntityGuid()=="first", "toggle resurrected active selection");
		selection.SelectScene("test");
		Check(selection.IsSceneSelected() && selection.EntityGuid().empty() && selection.AssetPath().empty(),
			"scene selection was not derived from the active snapshot");
		selection.SelectAsset("Assets/Test.vasset", "test");
		Check(!selection.IsSceneSelected() && selection.EntityGuid().empty() &&
			selection.AssetPath() == std::filesystem::path("Assets/Test.vasset"),
			"asset selection was not derived from the active snapshot");
        selection.Clear("test");
		VansEditorPrefabSession prefabSession;
		prefabSession.Queue({VansPrefabRequest::Kind::Open, {}, "Assets/Test.vprefab"});
		Check(prefabSession.HasPendingRequests(), "Prefab session lost a queued request");
		const auto prefabRequests = prefabSession.TakePendingRequests();
		Check(prefabRequests.size() == 1 &&
			prefabRequests.front().kind == VansPrefabRequest::Kind::Open &&
			prefabRequests.front().path == "Assets/Test.vprefab" &&
			!prefabSession.HasPendingRequests(),
			"Prefab session changed queue take semantics");
		prefabSession.Status() = "test";
		prefabSession.Reset();
		Check(prefabSession.Status().empty() && !prefabSession.HasStage() &&
			!prefabSession.HasPendingRequests(),
			"Prefab session reset did not clear its complete lifecycle state");
		Check(editorSelectionServiceHeader.find("m_ActiveEntityGuid") == std::string::npos &&
			editorSelectionServiceHeader.find("m_ActiveAssetPath") == std::string::npos &&
			editorSelectionServiceHeader.find("m_SceneSelected") == std::string::npos &&
			editorSelectionServiceSource.find("ReplaceFacadeStateFromActive") == std::string::npos &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "EditorCore" / "VansEditorSelection.h"),
			"selection mirror fields or the forwarding facade returned");
		Check(editorPrefabSessionHeader.find("class VansEditorPrefabSession final") != std::string::npos &&
			editorWindowHeader.find("static VansEditorPrefabSession m_PrefabSession") != std::string::npos &&
			editorPrefabSource.find("std::vector<PrefabRequest> requests") == std::string::npos &&
			editorPrefabSource.find("std::unique_ptr<PrefabSession> session") == std::string::npos &&
			editorPrefabSource.find("std::string status") == std::string::npos,
			"Prefab request, stage, or status state escaped its explicit owner");
		Check(editorAssetSaveServiceHeader.find("SaveSceneAndAssets(") != std::string::npos &&
			editorAssetSaveServiceSource.find("std::make_unique<VansStagedFileTransaction>()") != std::string::npos &&
			animationPreviewIKSource.find("VansEditorAssetSaveService::Get().SaveSceneAndAssets") != std::string::npos &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "EditorCore" /
				"Animation" / "VansSceneAnimationSaveService.cpp") &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "SceneCore" /
				"VansSceneSaveService.cpp"),
			"duplicate Scene or animation save transaction returned");
		Check(sceneRuntimeProjectionHeader.find("ProjectAuthoringEntity(") != std::string::npos &&
			sceneRuntimeProjectionHeader.find("ProjectAuthoringEntityFromSceneRoot(") != std::string::npos &&
			runtimePreviewProjectorSource.find("VansSceneRuntimeProjection::ProjectAuthoringEntity(") != std::string::npos &&
			runtimePreviewProjectorSource.find("VansSceneRuntimeProjection::ProjectAuthoringEntityFromSceneRoot(") != std::string::npos &&
			runtimePreviewProjectorSource.find("FindSerializedComponent") == std::string::npos &&
			runtimePreviewProjectorSource.find("BuildRuntimeTransformPreview") == std::string::npos &&
			runtimePreviewProjectorSource.find("AppendRuntimeMaterialOverridePreviews") == std::string::npos,
			"Editor runtime preview restored a parallel Scene component reader");
		Check(engineDtosHeader.find("struct ScenePropertyValue") == std::string::npos &&
			engineDtosHeader.find("std::vector<Vans::VansSerializedValue> sceneEntities") != std::string::npos &&
			editorObjectReferenceHeader.find("ValidateDocumentPropertyPointer(") != std::string::npos &&
			sceneEditServiceSource.find("ValidateDocumentPropertyPointer(") != std::string::npos &&
			assetDocumentEditSource.find("ValidateDocumentPropertyPointer(") != std::string::npos &&
			sceneEditServiceSource.find("ValidatePointer(") == std::string::npos &&
			assetDocumentEditSource.find("ValidatePointer(") == std::string::npos &&
			apiSource.find("ToSerializedValue(") == std::string::npos &&
			apiSource.find("FromSerializedValue(") == std::string::npos &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "EngineAPILayer" /
				"Private" / "ScenePropertyValueBuilders.h") &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "EditorCore" /
				"VansScenePropertyValueAdapter.cpp"),
			"parallel serialized-value conversion or JSON Pointer validation returned");
		Check(countText(sceneDocumentSource, "VansPrefabResolver::ResolveScene(") == 1 &&
			sceneDocumentSource.find("RebuildResolvedViewFromAuthoring(") != std::string::npos &&
			sceneRuntimeProjectionHeader.find("const VansValidatedSceneSnapshot&") != std::string::npos &&
			sceneRuntimeProjectionSource.find("VansSceneSchema::ValidateSceneJson(") == std::string::npos &&
			sceneSchemaHeader.find("ValidateEntityComponents(") != std::string::npos &&
			sceneSchemaSource.find("VansComponentTypeCatalog::IsSceneAuthoringType") != std::string::npos &&
			sceneRuntimeProjectionHeader.find("ValidateEntityComponentTypes") == std::string::npos &&
			sceneRuntimeProjectionSource.find("ValidateEntityComponentTypes") == std::string::npos,
			"parallel Scene resolved-view rebuild or component schema validation returned");
		Check(enginePathsHeader.find("FindEngineRoot(") != std::string::npos &&
			enginePathsHeader.find("DiscoverEngineRoot(") != std::string::npos &&
			enginePathsHeader.find("NormalizeEngineRoot(") != std::string::npos &&
			enginePathsSource.find("GetModuleFileNameW") != std::string::npos &&
			enginePathsSource.find("EngineAssets") != std::string::npos &&
			projectManagerHeader.find("ConfigureEngineRoot(") != std::string::npos &&
			projectManagerSource.find("VansEnginePaths::NormalizeEngineRoot") != std::string::npos &&
			configurationEditorRuntimeHostSource.find("VansEnginePaths::DiscoverEngineRoot") != std::string::npos &&
			configurationEditorRuntimeHostSource.find("ConfigureEngineRoot(engineRoot") != std::string::npos &&
			runtimeHostSource.find("ConfigureEngineRoot(contentRoot") != std::string::npos &&
			renderBootstrapHeader.find("inline constexpr VansRenderBootstrapSettings") != std::string::npos &&
			renderBootstrapHeader.find("punctualShadowAtlasWidth = 4096") != std::string::npos &&
			sourceManifest.find("ProjectSystem/VansEnginePaths.cpp") != std::string::npos &&
			sourceManifest.find("Configration/VansConfigration.cpp") == std::string::npos &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "Configration" /
				"VansConfigration.h") &&
			!std::filesystem::exists(engineRoot / "Source" / "EngineCore" / "Configration" /
				"VansConfigration.cpp"),
			"implicit engine paths or the mutable mixed configuration singleton returned");
		Check(sceneVehicleBuilderHeader.find("struct VansSceneVehicleBuildRequest") != std::string::npos &&
			sceneVehicleBuilderHeader.find("std::string ownerEntityGuid") != std::string::npos &&
			sceneVehicleBuilderHeader.find("AddVehiclePlaceholder") == std::string::npos &&
			sceneVehicleBuilderSource.find("FindObjectByGuid(request.ownerEntityGuid)") != std::string::npos &&
			sceneVehicleBuilderSource.find("objectIndex") == std::string::npos &&
			sceneObjectBuildSource.find("vehicleBuildRequests.push_back") != std::string::npos &&
			sceneObjectBuildSource.find("vehicleBuild.builtVehicles") != std::string::npos &&
			sceneObjectBuildSource.find("vehicleObjectConfigs") == std::string::npos &&
			sceneObjectBuildSource.find("vehicleComponents") == std::string::npos,
			"Vehicle SceneBuild restored positional joins or pre-runtime placeholder components");
		Check(materialBuilderHeader.find("PrepareRendererMaterialBindings(") != std::string::npos &&
			materialBuilderSource.find("class BindlessRendererMaterialCommit") != std::string::npos &&
			materialBuilderSource.find("ApplyRayTracingMaterialOverridesAtIdle(overrides)") != std::string::npos &&
			previewSection.find("MaterialOverride") == std::string::npos,
			"Renderer material changes escaped the render resource commit");
		Check(cameraArbiterHeader.find("IsBaseCameraWriteWindowOpen()") != std::string::npos &&
			cameraArbiterHeader.find("enum class FrameStage") != std::string::npos &&
			cameraArbiterSource.find("FrameStage::AwaitingBaseCapture") != std::string::npos &&
			cameraArbiterSource.find("FrameStage::BaseCaptured") != std::string::npos &&
			apiSource.find("IsBaseCameraWriteWindowOpen()") != std::string::npos,
			"camera base-write and contribution phases became implicit again");
        TestEditorProjectContract();
        TestEnvironmentSettingsContract();
        TestPostProcessSerializationContract();
        TestReflectionProbeWindowDraftContract();
        TestEnvironmentWindowAndPlayBoundaryContract();
		std::cout<<"EDITOR_SCENE_INTERACTION_PASS window_catalog=26+single_state+configured_defaults editor_config=strict+fonts+layout+windows+platform window_registry=33+ordered+typed+owned debug_view_state=owned+injected+automation shell_menu=20_assets+command_sink+lazy_availability shell_commands=shortcut_priority+semantic_dispatch authoring_commands=save_all+reload+exit_gate package_session=dirty_order+request_forward+result_state prefab_session=owned+queued+stage play_toolbar=edit+play+pause+scene_gate play_commands=gate+timer+physics+state+reload_order project_session=selector+loaded+pending_request project_switch=dirty_gate+unload+open+publish_order scene_load_session=current+pending+mode scene_document_session=paired_owner+prefab_swap scene_load_controller=gate+prepare+publish+mode_order scene_load_request=encapsulated theme_owner=fonts+base_style+49_colors+toolbar history=chronological history_adapter=five_sources+runtime_patch selection_snapshot=derived+single_service save_transaction=single+scene_assets entity_preview_projection=scene_reader+dto_translation serialized_value=direct_dto+single_pointer_validator scene_document=rebuild+live_diagnostics+schema_validation authoring_boundary=instance_sessions+scene_host+asset_creation_transaction+runtime_neutral_preview engine_configuration=explicit_paths+project_owner+immutable_render_bootstrap runtime_command_commit=typed_points+game_logic_guard+batched_hierarchy_recompute scene_vehicle=guid_keyed+postbuild_publish material_override_transaction=service_owned camera_base_write=explicit_window+phase_assert api_facets=animation_12+animation_preview_20+asset_authoring_8+asset_catalog_3+audio_6+ai_1+gaf_19+gi_9+motion_matching_1+particle_2+pcg_29+play_mode_4+project_13+reflection_probe_9+render_24+runtime_command_history_4+runtime_frame_15+navigation_2+runtime_physics_9+runtime_scene_9+scene_interaction_10+scene_settings_14+script_lifecycle_3+shader_3+terrain_12+timeline_7+ui_7+vehicle_1+water_3 asset_meta_dead_bridge=removed lighting_commit_dead_bridge=removed particle_dead_bridge=removed project_mesh_alias_dead_bridge=removed reflection_probe_rebuild_dead_bridge=removed runtime_history_can_helpers_dead_bridge=removed runtime_resource_ready_dead_bridge=removed runtime_script_module_dead_bridge=removed runtime_transform_command_dead_bridge=removed runtime_unique_name_dead_bridge=removed runtime_vehicle_input_dead_bridge=removed runtime_vehicle_step=private viewport_texture_dead_bridge=removed transform=preview+single_scene_commit+undo_redo preview_ownership=instance_registry+session_owner+runtime_detach ray_projection=perspective+orthographic bounds=finite+limited+parallel frame=wide+tall cancel=pass play_isolation=pass selection_toggle=pass\n";
        return true;
    }
    catch(const std::exception& e) { std::cerr<<"EDITOR_SCENE_INTERACTION_FAIL "<<e.what()<<'\n'; return false; }
}

// 由已有 Vulkan fixture 调用，验证与编辑器相同的查询实现，而非另写一个测试用算法。
void TestEditorScenePickingGpu(VansGraphics::VansVKDevice& device, VansGraphics::VansMesh& imported)
{
    GeometryExecutor executor(device);
    VansRuntimeWorld world;
    const auto parent=world.CreateEntity({"parent","Parent"});
    const auto nearEntity=world.CreateEntity({"near","Near",parent});
    const auto farEntity=world.CreateEntity({"far","Far"});
    GeometryNode nearNode(device.GetLogicDevice()),farNode(device.GetLogicDevice());
    nearNode.SetMesh(&imported);farNode.SetMesh(&imported);
    nearNode.m_EntityGuid="near"; farNode.m_EntityGuid="far";
    farNode.SetTransformData({0,-4,0},{0,0,0},{1,1,1});
    const auto nearComponent=world.AddComponent(nearEntity,VansRuntimeComponentType_Render,VansRuntimeRenderComponent{&nearNode,{}});
    world.AddComponent(farEntity,VansRuntimeComponentType_Render,VansRuntimeRenderComponent{&farNode,{}});
    VansEditorSceneQuery query;
    EditorScenePickRequest request; request.ray={{-1,-10,-1},{0,-1,0}}; request.maxDistance=20; request.selectableEntities={"near","far"};
    auto result=query.Pick(world,request,&executor);
    Check(result.success && result.entityGuid=="near", "GPU mesh without CPU data was not picked");
    Check(executor.reads==1,"shared mesh was read more than once");
    Check(query.Pick(world,request,&executor).entityGuid=="near" && executor.reads==1,"warm pick performed GPU readback");
    request.ray.origin={1.5f,-10,1.5f};
    Check(query.Pick(world,request,&executor).entityGuid.empty(),"empty part of triangle bounds was picked");
    request.ray.origin={-1,-10,-1};
    world.SetComponentEnabled(nearComponent,false);
    Check(query.Pick(world,request,&executor).entityGuid=="far","disabled component intercepted pick");
    world.SetComponentEnabled(nearComponent,true);
    request.selectableEntities={"parent","far"};
    Check(query.Pick(world,request,&executor).entityGuid=="parent","runtime child did not resolve to document ancestor");
    request.selectableEntities={"far"};
    Check(query.Pick(world,request,&executor).entityGuid=="far","unmapped near node swallowed mapped hit");
    request.selectableEntities={"near","far"};
    nearNode.SetTransformData({8,2,-3},{25,70,35},{-2,.5f,3});
    const auto model=nearNode.GetTransformMatrix();
    const glm::vec3 point(model*glm::vec4(-1,-12,-1,1));
    const glm::vec3 normal=glm::normalize(glm::transpose(glm::inverse(glm::mat3(model)))*glm::vec3(0,1,0));
    request.ray.origin={point.x+normal.x*2,point.y+normal.y*2,point.z+normal.z*2};
    request.ray.direction={-normal.x,-normal.y,-normal.z};
    result=query.Pick(world,request,&executor);
    Check(result.success && result.entityGuid=="near","rotated offset mesh with negative/nonuniform scale missed");
    Check(executor.reads==1,"transform change rebuilt shared geometry");
    const auto bounds=query.Bounds(world,{"parent"},&executor);
    Check(bounds.available && point.x>=bounds.minimum.x && point.x<=bounds.maximum.x &&
        point.y>=bounds.minimum.y && point.y<=bounds.maximum.y && point.z>=bounds.minimum.z && point.z<=bounds.maximum.z,
        "parent focus excluded rotated child");
    const auto emptyEntity=world.CreateEntity({"empty","Empty"});
    const auto transformId=Vans::VansTransformStore::Allocate();
    Vans::VansTransform emptyTransform = Vans::VansTransformStore::Read(transformId);
    emptyTransform.m_Position={500,600,700};
    Vans::VansTransformStore::Write(transformId, emptyTransform);
    world.AddComponent(emptyEntity,VansRuntimeComponentType_Transform,VansRuntimeTransformComponent{transformId});
    const auto mixedBounds=query.Bounds(world,{"parent","empty"},&executor);
    Vans::VansTransformStore::Release(transformId);
    Check(mixedBounds.available && mixedBounds.maximum.x>=500 && mixedBounds.maximum.y>=600 &&
        mixedBounds.maximum.z>=700 && mixedBounds.minimum.x<=point.x,"mixed selection excluded empty object");
    request.ray.direction={0,0,0};
    Check(!query.Pick(world,request,&executor).success,"invalid ray mutated selection as a miss");
    world.DestroyEntity(nearEntity);
    request.ray={{-1,-10,-1},{0,-1,0}};
    Check(query.Pick(world,request,&executor).entityGuid=="far","deleted node survived in pick candidates");
    std::cout<<"EDITOR_SCENE_PICKING_GPU_PASS cpu_data=released triangles=precise shared_cache=1_read transforms=rotated+negative+nonuniform disabled=filtered owner_mapping=pass deletion=pass parent_bounds=pass\n";
}
