#pragma once

#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansCamera.h"
#include "../EngineCore/RenderCore/VansRenderSystem.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/ReflectionProbeCore/VansReflectionProbeSystem.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimatorIO.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/RuntimeCore/VansRuntimeServices.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include "../EngineCore/AudioCore/VansAudioMixConfig.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/EditorCore/VansPrefabEditService.h"

#include "../EngineCore/Util/VansFileFingerprint.h"
#include <nlohmann/json.hpp>
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace VansTests
{
using namespace VansGraphics;
using namespace Vans::EditorAPI;
inline void Check(bool value, const std::string& error)
{
    if (!value) throw std::runtime_error(error);
}
// 使用真实 Scene 与专属 RenderThread；失败也沿正常 owner 顺序释放资源。
struct ScenePreviewFixture
{
    VansVKDevice& device;
    Vans::VansProjectManager& project = Vans::VansProjectManager::Get();
    Vans::VansRuntimeServices services;
    VansScene scene;
    VansCamera camera;
    VansRenderSystem renderer;
    EngineAPIImpl api;
    VansScriptContext scripts;
    VansScene* previousScene = ::m_Scene;
    VansGraphicsDevice* previousDevice = ::m_GraphicsDevice;

    explicit ScenePreviewFixture(VansVKDevice& backend,IVansRenderFrameSource* source=nullptr)
        : device(backend), camera(&backend), renderer(backend,source?*source:scene,true), api(&scene, &backend)
    {
        ::m_Scene = &scene;
        ::m_GraphicsDevice = &device;
    }

    ~ScenePreviewFixture()
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        if (renderer.GetState() == VansRenderSystemState::Running) renderer.WaitForIdle();
        api.ReleaseRuntimePreviewResources();
        scene.UnloadScene(&device);
        scene.UnloadProjectResources(&device);
        scripts.AttachSceneWithoutRebuild(nullptr);
        scripts.ShutdownLua();
        scene.BindRenderThreadTransactionExecutor(nullptr);
        api.BindRuntime(nullptr, nullptr);
        renderer.ShutdownFrameExecution();
        api.BindRenderSystem(nullptr);
        VansShaderManager::Get().Clear();
        project.CloseProject();
        device.ClearTextureStreamingAtIdle();
        device.SetTextureStreamingIO({});
        scene.GetReflectionProbeSystem()->SetContentIO({});
        services.Shutdown();
        ::m_Scene = previousScene;
        ::m_GraphicsDevice = previousDevice;
    }

    nlohmann::json Load(const std::string& projectRoot, const std::string& scenePath = {}, bool applyProjectRendering = false,
        RuntimeSceneLoadMode mode = RuntimeSceneLoadMode::Editor, const nlohmann::json& giOverride = nullptr,
        bool registerScreenProbeRayQuery = false)
    {
        Vans::VansProjectOpenRequest open;
        open.m_ProjectRootPath = projectRoot;
        open.m_Options.m_UpdateRecentProjects = false;
        const auto result = project.OpenProject(open);
        Check(result.m_Opened, result.m_Message);
        std::string error;
        VansEngine::VansAudioMixConfig audio;
        Check(project.GetAudioMixConfig(audio, error), error);
        Check(services.Start(audio.device, error), error);
        device.SetTextureStreamingIO(services.ContentIO());
        scene.GetReflectionProbeSystem()->SetContentIO(services.ContentIO());
        scripts.VansScriptSetup();
        scripts.SetActiveProjectRoot(project.GetProjectRootPath());
        scripts.AttachSceneWithoutRebuild(&scene);
        scene.InjectCamera(&camera);
        RegisterEngineShaders({device.SupportsRayTracing(), registerScreenProbeRayQuery && device.SupportsRayQuery()});
        auto nativeDevice = device.GetLogicDevice();
        Check(VansSceneProjectResourceBuilder::LoadShadersFromRegistry(
            scene, project.GetPathResolver().GetEngineRoot(), nativeDevice), "Engine shader load failed");
        Check(&scene.GetWorldShadowShader()==VansShaderManager::Get().FindGraphicsShader("WorldShadow") &&
            &scene.GetTreeWorldShadowShader()==VansShaderManager::Get().FindGraphicsShader("TreeWorldShadow") &&
            &scene.GetTerrainWorldShadowShader()==VansShaderManager::Get().FindGraphicsShader("TerrainWorldShadow"),
            "World shadow resources were not published by successful shader preparation");
        Check(renderer.InitializeFrameExecution(), "Real render-thread initialization failed");
        if (applyProjectRendering)
        {
            const auto& settings = project.GetProjectSettings().GetRenderRuntimeConfig();
            const auto applied = ApplyRenderSettings(device, &renderer, settings);
            Check(applied.accepted, applied.error);
            Check(device.SupportsRayTracing() == (settings.startupResources.rayTracing && device.GetShaderTarget().rayTracing),
                "Project RT selection ignored the project setting or the device capability");
        }
        scene.BindRenderThreadTransactionExecutor(&renderer);
        api.BindRenderSystem(&renderer);
        const auto path = std::filesystem::path(projectRoot) /
            (scenePath.empty() ? project.GetSceneManager().GetDefaultScenePath() : scenePath);
        Vans::VansFileFingerprint before,after;
        Check(Vans::ComputeFileFingerprint(path,before,&error),error);
        std::ifstream input(path);
        Check(bool(input), "Default scene cannot be read");
        nlohmann::json root;
        input >> root;
        // 与正式 Editor 一样展开 prefab；把磁盘作者文档直接交给 runtime 会漏掉整个实例集合。
        auto document=Vans::VansSceneDocumentLoader::Load(path,
            Vans::VansPrefabEditService::Lookup(api), api.GetSceneProjectIdentity());
        for(const auto& diagnostic:document.diagnostics)
            std::cerr<<"[ScenePreviewDocument] "<<diagnostic.propertyPointer<<": "<<diagnostic.message<<'\n';
        Check(bool(document),"Scene preview authoring document failed to load");
        auto expanded=Vans::EncodeSerializedValueJson<nlohmann::ordered_json>(document.document->SerializedRootSnapshot());
        // 在同一生产 Scene loader 初始化前选择 GI；不先初始化另一套资源，也不写项目文件。
        if(!giOverride.is_null())
        {
            Check(giOverride.is_object(),"GI scene fixture override must be an object");
            expanded["settings"]["globalIllumination"].merge_patch(nlohmann::ordered_json::parse(giOverride.dump()));
        }
        Check(Vans::ComputeFileFingerprint(path,after,&error),error);
        Check(before.size==after.size && before.writeTime==after.writeTime && before.contentHash==after.contentHash,
            "Scene source changed while the fixture expanded prefabs");
        const auto expandedBytes=expanded.dump();
        std::cout<<"[ScenePreviewFingerprint] sourceBytes="<<after.size<<" sourceFnv1a64="<<after.contentHash
            <<" expandedFnv1a64="<<Vans::ComputeMemoryFnv1a64(expandedBytes.data(),expandedBytes.size())<<'\n';
        const auto instanceCount=root.value("prefabInstances",nlohmann::json::array()).size();
        Check(instanceCount==0 || expanded.at("entities").size()>root.at("entities").size(),
            "Scene preview failed to expand prefab instances");
        std::cout<<"[ScenePreviewDocument] sourceEntities="<<root.at("entities").size()
            <<" prefabInstances="<<instanceCount<<" expandedEntities="<<expanded.at("entities").size()<<'\n';
        RuntimeSceneLoadRequest request;
        request.mode = mode;
        request.document = giOverride.is_null() ? document.document->CreateRuntimeSnapshot() :
            Vans::VansSceneRuntimeSnapshot::FromResolved(Vans::DecodeSerializedValueJson(expanded), path);
        const auto loaded = api.LoadRuntimeScene(request);
        for (const auto& diagnostic : loaded.diagnostics)
            std::cerr << "[ScenePreviewGPU] " << diagnostic.code << ": " << diagnostic.message << '\n';
        Check(loaded.success && scene.IsSceneReady(), "Actual project scene did not reach Ready");
        if (applyProjectRendering && !device.SupportsRayTracing())
        {
            Check(scene.GetRayTracingGeometry().instanceGeometry.empty() &&
                !device.GetRayTracingContext().IsReady() && !device.GetGIReceiverVisibility().enabled &&
                !device.GetPathTracingCapabilities().rendererAvailable,
                "Raster preview without hardware RT retained ray tracing resources");
        }
        return root;
    }
};

// 与正式 Profiler 共用后端读回；测试不再自行维护 Vulkan 图像布局与提交路径。
class CaptureEditorFrame final : public VansGraphics::IVansRenderThreadTransaction
{
public:
    explicit CaptureEditorFrame(std::filesystem::path path, VansGraphics::VansDisplayCapture* result = nullptr)
        : path(std::move(path)), result(result) {}
    bool Execute(VansGraphics::VansGraphicsDevice& backend) override
    {
        VansGraphics::VansDisplayCapture capture;std::string error;
        Check(backend.CaptureFinalDisplay(capture,error),error);
        Check(capture.width && capture.height && capture.rgb.size()==size_t(capture.width)*capture.height*3,
            "Editor display capture has invalid dimensions");
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path,std::ios::binary);
        output<<"P6\n"<<capture.width<<' '<<capture.height<<"\n255\n";
        output.write(reinterpret_cast<const char*>(capture.rgb.data()),std::streamsize(capture.rgb.size()));
        Check(bool(output),"Editor frame capture write failed");
        Check(std::count_if(capture.rgb.begin(),capture.rgb.end(),[](uint8_t value){return value>1;})>128,
            "Editor acceptance capture is black; verify scene output and lighting");
        if (result) *result = std::move(capture);
        return true;
    }
private:
    std::filesystem::path path;
    VansGraphics::VansDisplayCapture* result;
};

}
