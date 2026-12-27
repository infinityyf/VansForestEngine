#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "VansScene.h"
#include "SceneBuild/VansSceneVehicleComponentBuilder.h"
#include "../SceneCore/VansSceneRuntimeProjection.h"
#include <exception>
#include "SceneBuild/VansSceneContentBuildExecutor.h"
#include "SceneBuild/VansSceneMaterialBuilder.h"
#include "SceneBuild/VansSceneProjectResourceBuilder.h"
#include "SceneBuild/VansSceneRenderPreparationExecutor.h"
#include "SceneBuild/VansSceneResourceBatchExecutor.h"
#include "SceneBuild/VansSceneLoadProfile.h"
#include "VansShaderManager.h"
#include "BRDFData/VansLight.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansBuiltInAssetCatalog.h"
#include "../SceneCore/VansPackagedResourcePlan.h"
#include "../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../SceneCore/VansSceneResourceLoadContext.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../PhysicsCore/VansPhysics.h"
#include "../PhysicsCore/VansCollisionLayerManager.h"
#include "../PhysicsCore/VansCharacterControllerNode.h"
#include "../PhysicsCore/VansTerrainPhysicsNode.h"
#include "../PhysicsCore/VansRagdollSystem.h"
#include "VansVideoManager.h"
#include "../AudioCore/VansAudioManager.h"
#include "../AudioCore/VansAudioMixConfig.h"
#include "../AudioCore/VansAudioSystem.h"

#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansTexture.h"
#include "VulkanCore/VansVKDevice.h"
#include "VulkanCore/VansRenderPass.h"
#include "VulkanCore/VansVKDescriptorManager.h"
#include "VulkanCore/VansDescriptorSetLayouts.h"
#include "TerrainCore/VansTerrain.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "WaterCore/VansWaterMaterial.h"
#include "WaterCore/VansWaterSystem.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../AnimationCore/VansAnimationController.h"
#include "../AnimationCore/MotionMatching/VansMotionMatching.h"
#include "../AnimationCore/VansAnimatorIO.h"
#include "../AnimationCore/VansAnimGraph.h"
#include "../AnimationCore/VansAnimationClipLoader.h"
#include "../AnimationCore/VansSkinnedMeshLoader.h"

#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "../RuntimeCore/VansThreadContract.h"
#include <iostream>
#include <algorithm>
#include <array>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <filesystem>
#include <mutex>
#include <cctype>
#include <random>
#include <glm/gtx/quaternion.hpp>

namespace VansGraphics
{
namespace
{
	enum class SceneGpuMaintenanceOperation
	{
		WaitIdle,
		RebuildRenderer,
		PrepareScene
	};

	class SceneGpuMaintenanceTransaction final
		: public IVansRenderThreadTransaction
	{
	public:
		SceneGpuMaintenanceTransaction(
			VansScene& scene,
			VansVKDevice& expectedDevice,
			SceneGpuMaintenanceOperation operation)
			: m_Scene(scene),
			  m_ExpectedDevice(expectedDevice),
			  m_Operation(operation) {}

		bool Execute(VansGraphicsDevice& backend) override
		{
			VANS_ASSERT_RENDER_THREAD();
			auto* device = dynamic_cast<VansVKDevice*>(&backend);
			if (device != &m_ExpectedDevice)
				return false;
			if (m_Operation == SceneGpuMaintenanceOperation::RebuildRenderer)
				device->PrepareRenderingData();
			else if (m_Operation == SceneGpuMaintenanceOperation::PrepareScene)
			{
				try
				{
					return VansSceneRenderPreparationExecutor::PrepareAfterSceneContentLoaded(
						m_Scene, *device);
				}
				catch (const std::exception& error)
				{
					VANS_LOG_ERROR("[SceneRenderPreparation] " << error.what());
					return false;
				}
			}
			return true;
		}

	private:
		VansScene& m_Scene;
		VansVKDevice& m_ExpectedDevice;
		SceneGpuMaintenanceOperation m_Operation;
	};

	bool ExecuteSceneGpuMaintenance(
		VansScene& scene,
		VansVKDevice& device,
		SceneGpuMaintenanceOperation operation)
	{
		return scene.ExecuteRenderThreadTransaction(
			std::make_unique<SceneGpuMaintenanceTransaction>(
				scene, device, operation));
	}

    struct SceneLoadPhaseProfile
    {
        const char* phase;
        SceneLoadTime start = SceneLoadStart();
        ~SceneLoadPhaseProfile() { LogSceneLoadPhase(phase, start); }
    };

	bool BindBuiltInRuntimeAssets(VansScene& scene, const char* context, const VansRenderStartupResources& resources)
	{
		for (const Vans::VansBuiltInAssetEntry& entry : Vans::VansBuiltInAssetCatalog::Entries(resources.features.water, resources.lightingFeatures.skin, resources.features.weather))
		{
			// 配置型内建资产通过内存仓库消费，不参与场景渲染资源别名绑定。
			if (entry.runtimeAlias == nullptr)
				continue;

			switch (entry.type)
			{
			case Vans::VansAssetType::Model:
				if (VansAsset* asset = scene.FindMeshAsset(entry.guid))
				{
					scene.SetProjectMeshAlias(entry.runtimeAlias, asset);
					break;
				}
				VANS_LOG_ERROR("[BuiltInAssetDatabase] " << context << " mesh alias '"
					<< entry.runtimeAlias << "' references missing guid " << entry.guid);
				return false;

			case Vans::VansAssetType::Texture:
				// 内建纹理的 resource request 直接以 runtimeAlias 注册到纹理表。
				if (scene.GetTextureAsset(entry.runtimeAlias) != nullptr)
					break;
				VANS_LOG_ERROR("[BuiltInAssetDatabase] " << context << " texture alias '"
					<< entry.runtimeAlias << "' references missing guid " << entry.guid);
				return false;

			default:
				VANS_LOG_ERROR("[BuiltInAssetDatabase] " << context
					<< " has unsupported runtime asset type for alias '"
					<< entry.runtimeAlias << "'");
				return false;
			}
		}
		return true;
	}

	bool ReadProjectAudioConfig(const Vans::VansProjectManager& project,
		VansEngine::VansAudioMixConfig& config)
	{
		std::string error;
		if (!project.GetAudioMixConfig(config, error))
		{
			VANS_LOG_ERROR("[AudioMix] Cannot decode the in-memory project audio mix: " << error);
			return false;
		}
		return true;
	}

	bool ApplyProjectAudioDeviceConfig(const VansEngine::VansAudioMixConfig& config)
	{
		std::string error;
		if (VansEngine::VansAudioSystem::GetInstance().ApplyDeviceConfig(config.device, error))
			return true;
		if (config.device.m_HrtfMode == VansEngine::VansAudioHrtfMode::Required)
		{
			VANS_LOG_ERROR("[AudioMix] " << error);
			return false;
		}
		VANS_LOG_WARN("[AudioMix] " << error << "; continuing with the available audio state");
		return true;
	}

	void ApplyProjectAudioMixConfig(VansScene& scene, const VansEngine::VansAudioMixConfig& config)
	{
		if (VansEngine::VansAudioManager* audioManager = scene.GetAudioManager())
		{
			audioManager->ApplyMixConfig(config);
			VANS_LOG("[AudioMix] Applied in-memory project audio mix");
		}
	}
}

bool VansGraphics::VansScene::LoadProjectAssets(Vans::VansProjectManager& project,
    const Vans::VansSerializedValue& sceneDocument,
    const std::filesystem::path& sceneSourcePath,
    VansVKDevice* device)
{
	VANS_PROFILE_SCOPE("SceneLoad.LoadProjectAssets", Vans::ProfileCategory::IO);
	const auto totalStart = SceneLoadStart();
    VANS_ASSERT_MAIN_THREAD();
    if (device == nullptr)
    {
        VANS_LOG_ERROR("[VansScene] Cannot load project assets without a Vulkan device");
        return false;
    }
    auto* database = project.GetAssetDatabase();
    if (!database)
        return false;
    VANS_LOG("[VansScene] Loading project assets from AssetDatabase: " << database->AssetsRoot().string());
    m_RuntimeResourceDevice = device;
	m_UsingPackagedProjectAssets = false;
	const auto requested = project.GetProjectSettings().GetRenderRuntimeConfig().startupResources.features;
	const auto& available = device->GetShaderTarget().features;
	m_StartupResources.features.physicalSky = requested.physicalSky && available.physicalSky;
	m_StartupResources.features.clouds = requested.clouds && available.clouds;
	m_ReflectionProbeSystem.SetPackagedContentMount({});
	m_AssetRegistry.ClearProjectMeshAliases();
	try
	{
	auto phaseStart = SceneLoadStart();
	const Vans::VansSceneAssetDependencyBuildResult assetBatch =
		Vans::VansSceneAssetDependencyBuilder::BuildResourcePlan(
			*database,
			sceneDocument,
			sceneSourcePath,
			project.GetConfig().runtimeAssetBindings,
			project.GetAssetObjectRepository(),
			project.GetBuiltInAssetDatabase(),
			project.GetProjectSettings().GetProjectRenderPasses(),
			project.GetProjectSettings().GetTextureStreamingMode());
	LogSceneLoadPhase("projectAssets.dependencyPlan", phaseStart);
	if (!assetBatch.success)
		return false;

	phaseStart = SceneLoadStart();
    ReleaseAudioSourceBindings();
    m_VideoManager.Clear();
    m_AudioManager.Clear();
	LogSceneLoadPhase("projectAssets.clearMediaManagers", phaseStart);
	VansEngine::VansAudioMixConfig audioConfig;
	if (!ReadProjectAudioConfig(project, audioConfig) || !ApplyProjectAudioDeviceConfig(audioConfig))
		return false;
	VANS_LOG("[AssetDatabase] Uploading dependency closure: " << assetBatch.resourcePlan.meshes.size()
		<< " models, " << assetBatch.resourcePlan.textures.size() << " textures");

    // Engine shaders are registered during InitializeGraphicsSystem().
	phaseStart = SceneLoadStart();
	if (!VansSceneResourceBatchExecutor::Execute(*this, assetBatch.resourcePlan, project, sceneDocument))
		return false;
	std::string passError;
	if (!m_ProjectRenderPasses.Configure(assetBatch.resourcePlan, passError))
	{
		VANS_LOG_ERROR("[ProjectRenderPass] " << passError);
		return false;
	}
	LogSceneLoadPhase("projectAssets.resourceBatch", phaseStart);

	phaseStart = SceneLoadStart();
	ApplyProjectAudioMixConfig(*this, audioConfig);
	LogSceneLoadPhase("projectAssets.audioMix", phaseStart);

	phaseStart = SceneLoadStart();
	if (!BindBuiltInRuntimeAssets(*this, "editor runtime", m_StartupResources))
		return false;
	for (const auto& [alias, guid] : project.GetConfig().runtimeAssetBindings)
	{
		if (Vans::VansBuiltInAssetCatalog::IsReservedRuntimeAlias(alias))
			continue;
		if (VansAsset* asset = GetMeshAsset(guid))
			SetProjectMeshAlias(alias, asset);
		else
			VANS_LOG_ERROR("[AssetDatabase] Runtime mesh binding '" << alias << "' references missing guid " << guid);
	}
	LogSceneLoadPhase("projectAssets.runtimeBindings", phaseStart);
    m_ProjectMaterialGuids = std::move(assetBatch.resourcePlan.materialGuids);
    m_ResourcesLoaded = true;
    VANS_LOG("[VansScene] AssetDatabase project resources loaded");
	VANS_LOG("[AssetDatabase] Dependency closure: " << assetBatch.requiredModels.size() << " models, "
		<< assetBatch.requiredMaterials.size() << " materials, " << assetBatch.requiredTextures.size() << " textures");
	LogSceneLoadPhase("projectAssets.total", totalStart);
	return true;
	}
	catch (const std::exception& error)
	{
		m_ResourcesLoaded = false;
		VANS_LOG_ERROR("[AssetDatabase] Project asset loading failed: " << error.what());
		return false;
	}
	catch (...)
	{
		m_ResourcesLoaded = false;
		VANS_LOG_ERROR("[AssetDatabase] Project asset loading failed with an unknown exception");
		return false;
	}
}

bool VansGraphics::VansScene::LoadPackagedProjectAssets(
	const Vans::VansProjectManager& project,
	const Vans::VansPackagedResourcePlan& packagePlan,
	VansVKDevice* device)
{
	VANS_PROFILE_SCOPE("SceneLoad.LoadPackagedProjectAssets", Vans::ProfileCategory::IO);
	const auto totalStart = SceneLoadStart();
	VANS_ASSERT_MAIN_THREAD();
	if (device == nullptr)
	{
		VANS_LOG_ERROR("[VansScene] Cannot load packaged project assets without a Vulkan device");
		return false;
	}

	m_RuntimeResourceDevice = device;
	m_UsingPackagedProjectAssets = true;
	m_ReflectionProbeSystem.SetPackagedContentMount(packagePlan.contentMount);
	m_AssetRegistry.ClearProjectMeshAliases();

	try
	{
		auto phaseStart = SceneLoadStart();
		ReleaseAudioSourceBindings();
		m_VideoManager.Clear();
		m_AudioManager.Clear();
		LogSceneLoadPhase("packagedProjectAssets.clearMediaManagers", phaseStart);
		VansEngine::VansAudioMixConfig audioConfig;
		if (!ReadProjectAudioConfig(project, audioConfig) || !ApplyProjectAudioDeviceConfig(audioConfig))
			return false;

		VANS_LOG("[PackageResourcePlan] Loading packaged dependency closure: "
			<< packagePlan.resourcePlan.meshes.size() << " models, "
			<< packagePlan.resourcePlan.textures.size() << " textures");

		phaseStart = SceneLoadStart();
		const Vans::VansSceneResourceLoadContext loadContext =
			Vans::VansSceneResourceLoadContext::ForPackagedRuntime(
				packagePlan.contentMount,
				project.GetPathResolver().GetEngineRoot(),
				project.EnumerateAssetRecords());
		if (!VansSceneResourceBatchExecutor::Execute(*this, packagePlan.resourcePlan, loadContext))
			return false;
		std::string passError;
		if (!m_ProjectRenderPasses.Configure(packagePlan.resourcePlan, passError))
		{
			VANS_LOG_ERROR("[ProjectRenderPass] " << passError);
			return false;
		}
		LogSceneLoadPhase("packagedProjectAssets.resourceBatch", phaseStart);

		phaseStart = SceneLoadStart();
		ApplyProjectAudioMixConfig(*this, audioConfig);
		LogSceneLoadPhase("packagedProjectAssets.audioMix", phaseStart);

		phaseStart = SceneLoadStart();
		if (!BindBuiltInRuntimeAssets(*this, "packaged runtime", m_StartupResources))
			return false;
		for (const auto& [alias, guid] : packagePlan.runtimeAssetBindings)
		{
			if (Vans::VansBuiltInAssetCatalog::IsReservedRuntimeAlias(alias))
				continue;
			if (VansAsset* asset = GetMeshAsset(guid))
				SetProjectMeshAlias(alias, asset);
			else
			{
				VANS_LOG_ERROR("[PackageResourcePlan] Runtime mesh binding '" << alias
					<< "' references missing guid " << guid);
				return false;
			}
		}
		LogSceneLoadPhase("packagedProjectAssets.runtimeBindings", phaseStart);

		m_ProjectMaterialGuids = packagePlan.resourcePlan.materialGuids;
		m_ResourcesLoaded = true;
		VANS_LOG("[PackageResourcePlan] Packaged project resources loaded");
		LogSceneLoadPhase("packagedProjectAssets.total", totalStart);
		return true;
	}
	catch (const std::exception& error)
	{
		m_ResourcesLoaded = false;
		VANS_LOG_ERROR("[PackageResourcePlan] Project asset loading failed: " << error.what());
		return false;
	}
	catch (...)
	{
		m_ResourcesLoaded = false;
		VANS_LOG_ERROR("[PackageResourcePlan] Project asset loading failed with an unknown exception");
		return false;
	}
}

bool VansGraphics::VansScene::EnsureProjectAssetDependencies(Vans::VansProjectManager& project,
    const Vans::VansSerializedValue& sceneDocument, const std::filesystem::path& sceneSourcePath,
    std::vector<Vans::VansSceneTextureResourceRequest>& textureReadmissions,
    std::vector<VansPreparedProjectShaderReplacement>& shaderReplacements)
{
    VANS_ASSERT_MAIN_THREAD();
    auto* database = project.GetAssetDatabase();
    if (!database)
        return false;
    auto batch = Vans::VansSceneAssetDependencyBuilder::BuildResourcePlan(*database, sceneDocument,
        sceneSourcePath, project.GetConfig().runtimeAssetBindings, project.GetAssetObjectRepository(),
        project.GetBuiltInAssetDatabase(), project.GetProjectSettings().GetProjectRenderPasses(),
        project.GetProjectSettings().GetTextureStreamingMode());
    if (!batch.success) return false;
    auto& plan = batch.resourcePlan;
    const auto removeLoaded = [](auto& entries, const auto& loaded)
    { entries.erase(std::remove_if(entries.begin(), entries.end(), loaded), entries.end()); };
    removeLoaded(plan.meshes, [this](const auto& entry)
    {
        const auto* mesh = dynamic_cast<VansMesh*>(GetMeshAsset(entry.name));
        return mesh && (!entry.uploadGpu || mesh->HasGpuGeometry()) &&
            (!entry.needCpuData || mesh->RetainsCpuGeometry());
    });
    removeLoaded(plan.audios, [this](const auto& entry) { return m_AudioManager.Get(entry.assetGuid) != nullptr; });
    removeLoaded(plan.videos, [this](const auto& entry) { return m_VideoManager.GetByAssetGuid(entry.assetGuid) != nullptr; });
    plan.includeDefaultTextureSet = false;
    plan.loadRegisteredShaders = !plan.shaders.empty();
    // 项目资源按身份复用。导入材质用途在网格就绪后与其余纹理需求合并。
    if (!VansSceneResourceBatchExecutor::Execute(*this, plan, project, sceneDocument,
        &textureReadmissions, &shaderReplacements))
        return false;
    m_ProjectMaterialGuids = std::move(plan.materialGuids);
    return true;
}

void VansGraphics::VansScene::AdmitResidentTextureStreamsAtIdle(
    const Vans::VansProjectManager& project,
    const std::vector<Vans::VansSceneTextureResourceRequest>& requests)
{
    VANS_ASSERT_MAIN_THREAD();
    if (requests.empty())
        return;

    auto loadContext = Vans::VansSceneResourceLoadContext::ForEditor(project.GetProjectRootPath(),
        project.GetPathResolver().GetEngineRoot(), project.EnumerateAssetRecords(),
        project.GetAssetDatabase() ? project.GetAssetDatabase()->ArtifactRoot() : std::filesystem::path{},
        project.GetBuiltInAssetDatabase() ? project.GetBuiltInAssetDatabase()->ArtifactRoot() : std::filesystem::path{});
    VansSceneProjectResourceBuilder::AdmitResidentTextureStreamsAtIdle(*this, requests, loadContext, *m_RuntimeResourceDevice);
}

bool VansGraphics::VansScene::PrepareSceneForRendering(
    const Vans::VansValidatedSceneSnapshot& document,
    const Vans::VansSceneProjectContext& project,
    VansPreparedSceneContent& prepared,
    std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();
    error.clear();
    try
    {
        VansPreparedSceneContent candidate;
        candidate.document = document;
        candidate.projectRoot = project.root;
        auto content = std::make_shared<Vans::VansSceneContentBuildPlan>();
        if (!Vans::VansSceneRuntimeProjection::BuildRuntimeSceneContentPlan(
            document, project, *content, error, m_ProjectMaterialGuids) ||
            !VansSceneVehicleComponentBuilder::ValidateCapacity(content->objects, nullptr, error))
            return false;
        candidate.content = std::move(content);
        prepared = std::move(candidate);
        return true;
    }
    catch (const std::exception& failure)
    {
        error = failure.what();
        return false;
    }
}

VansGraphics::VansSceneLoadResult VansGraphics::VansScene::LoadSceneForRendering(
	const VansPreparedSceneContent& prepared,
	const Vans::VansSceneProjectContext& project,
	VansVKDevice* device,
	VansSceneLoadMode mode,
    std::vector<VansPreparedProjectShaderReplacement>* shaderReplacements,
    bool reuseFixedWorldLayout)
{
    VANS_ASSERT_MAIN_THREAD();
    SceneLoadPhaseProfile totalProfile{"scene.total"};
	const auto failure = [](VansSceneLoadFailure reason, std::string error)
	{
		return VansSceneLoadResult{ false, reason, std::move(error) };
	};

    if (!prepared.content || !prepared.content->valid || !prepared.document)
        return failure(VansSceneLoadFailure::ContentPreparationFailed, "Scene content was not prepared");
    if (prepared.projectRoot != project.root || !prepared.document->IsCurrentFor(project))
        return failure(VansSceneLoadFailure::ContentPreparationFailed, "Prepared scene document or project session is stale");
    const auto& sceneSourcePath = prepared.document->SourcePath();
    if (device == nullptr)
    {
        VANS_LOG_ERROR("[VansScene] LoadSceneForRendering requires a Vulkan device");
		return failure(VansSceneLoadFailure::MissingDevice,
			"Scene rendering requires a Vulkan device");
    }
    if (!m_ResourcesLoaded)
    {
        VANS_LOG_ERROR("[VansScene] LoadSceneForRendering called before project assets were loaded");
		return failure(VansSceneLoadFailure::ProjectResourcesUnavailable,
			"Project resources are not loaded");
    }

    VANS_LOG("[VansScene] LoadSceneForRendering: " << sceneSourcePath.string());
    m_RuntimeResourceDevice = device;
	device->GetRayTracingContext().SetFixedWorldLayoutReuse(reuseFixedWorldLayout);
	device->RequestUpscalerHistoryReset(VansUpscalerResetReason::SceneChange);

    if (m_SceneState == VansSceneState::Ready)
    {
        SceneLoadPhaseProfile unloadProfile{"scene.unload"};
        m_SceneState = VansSceneState::Unloading;
        VANS_LOG("[VansScene] Unloading previous scene...");

        if (!ExecuteSceneGpuMaintenance(
			*this, *device, SceneGpuMaintenanceOperation::WaitIdle))
		{
			VANS_LOG_ERROR("[VansScene] Render thread failed to idle before scene unload");
			m_SceneState = VansSceneState::Ready;
			return failure(VansSceneLoadFailure::PreviousSceneDrainFailed,
				"Render thread failed to idle before unloading the previous scene");
		}
        UnloadScene(device);
        VANS_LOG("[VansScene] Previous scene unloaded");
    }

    if (shaderReplacements && !shaderReplacements->empty())
        VansShaderManager::Get().CommitProjectShaderReplacementsAtIdle(*shaderReplacements);

    std::string worldShadowError;
    if(!PrepareWorldShadowShaders(worldShadowError))
    {
        m_SceneState=VansSceneState::Empty;
        return failure(VansSceneLoadFailure::RenderPreparationFailed,std::move(worldShadowError));
    }

	m_SceneState = VansSceneState::Loading;
	m_LoadMode = mode;
	VANS_LOG("[VansScene] Loading scene: " << sceneSourcePath.string());

    if (!device->SceneRenderResourcesPrepared())
    {
        SceneLoadPhaseProfile rendererProfile{"scene.rendererRebuild"};
        VANS_LOG("[VansScene] Rebuilding renderer data after scene unload");
        if (!ExecuteSceneGpuMaintenance(
			*this, *device, SceneGpuMaintenanceOperation::RebuildRenderer))
		{
			VANS_LOG_ERROR("[VansScene] Render-thread renderer rebuild failed");
			m_SceneState = VansSceneState::Empty;
			return failure(VansSceneLoadFailure::RendererRebuildFailed,
				"Renderer data rebuild failed after unloading the previous scene");
		}
    }

	const auto rollbackPartialScene = [this, device, &failure](
		VansSceneLoadFailure reason,
		std::string error)
	{
		m_SceneState = VansSceneState::Unloading;
		ExecuteSceneGpuMaintenance(
			*this, *device, SceneGpuMaintenanceOperation::WaitIdle);
		UnloadScene(device);
		return failure(reason, std::move(error));
	};

    auto nativeDevice=device->GetLogicDevice();
    const auto contentStart = SceneLoadStart();
	const VansSceneContentBuildResult contentBuild =
		VansSceneContentBuildExecutor::BuildFromPlan(
            *this,nativeDevice,*device,*prepared.content,sceneSourcePath,project);
    LogSceneLoadPhase("scene.contentBuild", contentStart);
    if (!contentBuild.m_Built)
    {
        VANS_LOG_ERROR("[VansScene] Scene content build failed, unloading partially built scene");
		return rollbackPartialScene(
			VansSceneLoadFailure::ContentBuildFailed,
			contentBuild.m_Error.empty()
				? "Scene content build failed"
				: contentBuild.m_Error);
    }

    bool renderPrepared = false;
    {
        SceneLoadPhaseProfile renderProfile{"scene.renderPrepare"};
        renderPrepared = ExecuteSceneGpuMaintenance(
            *this, *device, SceneGpuMaintenanceOperation::PrepareScene);
    }
    if (!renderPrepared)
	{
		VANS_LOG_ERROR("[VansScene] Render-thread scene GPU preparation failed");
		return rollbackPartialScene(
			VansSceneLoadFailure::RenderPreparationFailed,
			"Scene GPU preparation failed");
	}

	m_VideoManager.ResumeAutoplay();

	m_SceneProjectGeneration = project.generation;
	m_SceneProjectRepository = &project.repository;
	m_SceneState = VansSceneState::Ready;
    VANS_LOG("[VansScene] Scene ready for rendering");
	return VansSceneLoadResult{ true, VansSceneLoadFailure::None, {} };
}
// ===========================================================================
// Single render node loading (extracted from LoadRenderNodes loop body)

VansTexture* VansGraphics::VansScene::LoadOrGetTexture(const std::string& absPath, bool isSRGB)
{
    return VansSceneProjectResourceBuilder::LoadOrGetTexture(*this, absPath, isSRGB);
}

VansScriptObject* VansGraphics::VansScene::FindObjectByName(const std::string& name) const
{
    for (auto* obj : m_SceneObjects)
    {
        if (obj && obj->m_ObjectName == name)
            return obj;
    }
    return nullptr;
}

void VansGraphics::VansScene::PublishSceneObject(
	Vans::VansEntityHandle entity, std::unique_ptr<VansScriptObject> object)
{
	if (entity.index >= m_SceneObjectSlots.size())
		m_SceneObjectSlots.resize(static_cast<std::size_t>(entity.index) + 1);
	object->BindComponentMembershipRevision(m_SceneComponentMembershipRevision);
	m_SceneObjects.push_back(object.get());
	m_SceneObjectSlots[entity.index] = {entity, object.release()};
	++m_SceneObjectCollectionGeneration;
}

VansScriptObject* VansGraphics::VansScene::FindObjectByEntity(Vans::VansEntityHandle entity) const
{
	if (entity.index >= m_SceneObjectSlots.size() || !m_RuntimeWorld || !m_RuntimeWorld->IsAlive(entity))
		return nullptr;
	const auto& slot = m_SceneObjectSlots[entity.index];
	return slot.entity == entity ? slot.object : nullptr;
}

VansScriptObject* VansGraphics::VansScene::FindObjectByGuid(const std::string& guid) const
{
	return m_RuntimeWorld && !guid.empty()
		? FindObjectByEntity(m_RuntimeWorld->Entities().FindByGuid(guid)) : nullptr;
}

bool VansGraphics::VansScene::SetEntityParentReferenceByGuid(
    const std::string& childEntityGuid,
    const Vans::VansSceneParentReference* parentReference,
    Vans::VansTransformReparentMode mode)
{
	return SetEntityParentReferenceInternal(
		childEntityGuid, parentReference, mode, nullptr);
}

bool VansGraphics::VansScene::BindEntityToAnimationAttachmentProfileByGuid(
	const std::string& childEntityGuid,
	const Vans::VansSceneParentReference& parent)
{
	if (!parent.IsAnchor() || !m_RuntimeWorld)
		return false;
	VansScriptObject* child = FindObjectByGuid(childEntityGuid);
	VansScriptObject* owner = FindObjectByGuid(parent.entityGuid.ToString());
	if (!child || !owner || child->m_ModelAssetGuid.empty())
	{
		VANS_LOG_WARN("[AttachmentProfile] Object/model missing: child=" << childEntityGuid);
		return false;
	}

	const Vans::VansComponentHandle component = m_RuntimeWorld->FindComponentByGuid(
		parent.animationComponentGuid.ToString(), Vans::VansRuntimeComponentType_Animation);
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(
		Vans::VansRuntimeComponentType_Animation);
	const Vans::VansRuntimeAnimationComponent* animation = storage ? storage->Get(component) : nullptr;
	const Vans::VansComponentHeader* header = m_RuntimeWorld->GetComponentHeader(component);
	const Vans::VansEntityHandle ownerEntity =
		m_RuntimeWorld->Entities().FindByGuid(owner->m_EntityGuid);
	if (!animation || !animation->animationNode || !header || header->owner != ownerEntity)
	{
		VANS_LOG_WARN("[AttachmentProfile] Animation owner mismatch: component=" << parent.animationComponentGuid.ToString());
		return false;
	}
	const VansAnimationController* controller = animation->animationNode->GetController();
	const VansCompiledAnimationRig* rig = controller ? controller->GetAnimationRig() : nullptr;
	const VansRigAttachmentParentKind parentKind =
		parent.kind == Vans::VansSceneParentKind::Bone
			? VansRigAttachmentParentKind::Bone
			: VansRigAttachmentParentKind::Socket;
	const VansCompiledRigAttachmentProfile* profile = rig
		? rig->FindAttachmentProfile(
			child->m_ModelAssetGuid, parentKind, parent.anchorGuid.ToString())
		: nullptr;
	if (!profile)
	{
		VANS_LOG_WARN("[AttachmentProfile] Profile missing: model=" << child->m_ModelAssetGuid
			<< " socket=" << parent.anchorGuid.ToString() << " rig=" << (rig != nullptr)
			<< " profiles=" << (rig ? rig->attachmentProfiles.size() : 0));
		return false;
	}

	Vans::VansLocalTransform localTransform;
	localTransform.position = profile->positionLocal;
	localTransform.rotation = profile->rotationLocal;
	localTransform.scale = profile->scaleLocal;
	const bool attached = SetEntityParentReferenceInternal(
		childEntityGuid, &parent, Vans::VansTransformReparentMode::KeepLocal,
		&localTransform);
	if (!attached) VANS_LOG_WARN("[AttachmentProfile] Transform reparent rejected: child=" << childEntityGuid);
	return attached;
}

bool VansGraphics::VansScene::SetEntityParentReferenceInternal(
	const std::string& childEntityGuid,
	const Vans::VansSceneParentReference* parentReference,
	Vans::VansTransformReparentMode mode,
	const Vans::VansLocalTransform* anchorLocalTransform)
{
	const std::string parentEntityGuid = parentReference
		? parentReference->entityGuid.ToString() : std::string{};
    if (childEntityGuid.empty() || childEntityGuid == parentEntityGuid)
        return false;

    VansScriptObject* child = FindObjectByGuid(childEntityGuid);
    if (!child)
        return false;

    if (!parentEntityGuid.empty())
    {
        VansScriptObject* parent = FindObjectByGuid(parentEntityGuid);
        if (!parent)
            return false;
		const bool transformParentApplied = parentReference->IsAnchor()
			? SetTransformAnchorReference(child->m_TransformID, parent->m_TransformID,
				*parentReference, mode, anchorLocalTransform)
			: m_TransformGraph.SetParent(child->m_TransformID, parent->m_TransformID, mode);
		if (!transformParentApplied)
			return false;
    }
    else if (m_TransformGraph.HasParent(child->m_TransformID))
    {
		if (!m_TransformGraph.ClearParent(child->m_TransformID, mode))
			return false;
    }

    if (m_RuntimeWorld)
    {
        Vans::VansEntityHandle childHandle =
            m_RuntimeWorld->Entities().FindByGuid(childEntityGuid);
        Vans::VansEntityHandle parentHandle;
        if (!parentEntityGuid.empty())
            parentHandle = m_RuntimeWorld->Entities().FindByGuid(parentEntityGuid);
        if (!childHandle.IsValid() || (!parentEntityGuid.empty() && !parentHandle.IsValid()))
            return false;

        m_RuntimeWorld->Commands().SetParent(childHandle, parentHandle);
        m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneAssembly);

        const Vans::VansEntityRecord* childRecord = m_RuntimeWorld->Entities().Get(childHandle);
        const bool runtimeParentMatches =
            childRecord &&
            (parentEntityGuid.empty() ? !childRecord->parent.IsValid() : childRecord->parent == parentHandle);
        if (!runtimeParentMatches)
            return false;

        for (const Vans::VansComponentHandle component :
            m_RuntimeWorld->CollectComponentsInSubtree(childHandle))
        {
            const bool effectiveEnabled =
                m_RuntimeWorld->IsComponentEffectivelyEnabled(component);
            ApplyRuntimeComponentEnabled(component, effectiveEnabled);
        }
    }

	Vans::VansTransformStore::MarkDirty(child->m_TransformID);
	return m_TransformGraph.Resolve();
}

bool VansGraphics::VansScene::TryGetEntityLocalTransformByGuid(
	const std::string& entityGuid,
	Vans::VansLocalTransform& transform) const
{
	const VansScriptObject* object = FindObjectByGuid(entityGuid);
	return object && m_TransformGraph.TryGetLocalTransform(object->m_TransformID, transform);
}

bool VansGraphics::VansScene::TryGetEntityParentReferenceByGuid(
	const std::string& childEntityGuid,
	Vans::VansSceneParentReference& parent,
	bool& hasParent) const
{
	hasParent = false;
	parent = {};
	const VansScriptObject* child = FindObjectByGuid(childEntityGuid);
	if (!child)
		return false;
	const Vans::VansTransformGraphLink* link =
		m_TransformGraph.GetLink(child->m_TransformID);
	if (!link)
		return true;
	const VansScriptObject* parentObject = nullptr;
	for (const VansScriptObject* object : m_SceneObjects)
	{
		if (object && object->m_TransformID == link->parentTransformId)
		{
			parentObject = object;
			break;
		}
	}
	if (!parentObject || !Vans::VansAssetGuid::TryParse(
		parentObject->m_EntityGuid, parent.entityGuid))
		return false;
	parent.kind = Vans::VansSceneParentKind::Entity;
	if (link->usesAnchor)
	{
		if (!m_RuntimeWorld)
			return false;
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(
			Vans::VansRuntimeComponentType_Animation);
		if (!storage)
			return false;
		const auto& components = storage->DenseData();
		const auto& headers = storage->Headers();
		bool componentFound = false;
		for (std::size_t index = 0;
			index < components.size() && index < headers.size(); ++index)
		{
			const auto& animation = components[index];
			const Vans::VansEntityRecord* owner =
				m_RuntimeWorld->Entities().Get(headers[index].owner);
			if (!owner || owner->stableGuid != parentObject->m_EntityGuid
				|| animation.skeletonInstanceId != link->anchor.instanceId
				|| animation.skeletonInstanceGeneration != link->anchor.instanceGeneration)
				continue;
			if (!Vans::VansAssetGuid::TryParse(
				headers[index].stableGuid, parent.animationComponentGuid))
				return false;
			componentFound = true;
			break;
		}
		if (!componentFound || !Vans::VansAssetGuid::TryParse(
			link->anchor.anchorGuid, parent.anchorGuid))
			return false;
		parent.poseCheckpoint = link->anchor.poseCheckpoint;
		parent.kind = link->anchor.kind == Vans::VansTransformAnchorKind::Bone
			? Vans::VansSceneParentKind::Bone : Vans::VansSceneParentKind::Socket;
	}
	hasParent = true;
	return true;
}

bool VansGraphics::VansScene::SetEntityLocalTransformByGuid(
	const std::string& entityGuid,
	const Vans::VansLocalTransform& transform)
{
	VansScriptObject* object = FindObjectByGuid(entityGuid);
	if (!object)
		return false;
	if (m_TransformGraph.HasParent(object->m_TransformID))
	{
		if (!m_TransformGraph.SetLocalTransform(object->m_TransformID, transform))
			return false;
		return m_TransformGraph.Resolve();
	}
	return m_TransformGraph.SetWorldTransform(object->m_TransformID, transform.ToMatrix());
}

bool VansGraphics::VansScene::TryGetEntityWorldTransformByGuid(
	const std::string& entityGuid,
	Vans::VansLocalTransform& transform) const
{
	const VansScriptObject* object = FindObjectByGuid(entityGuid);
	return object && Vans::VansTransformStore::IsAllocated(object->m_TransformID)
		&& Vans::VansLocalTransform::TryFromMatrix(
			Vans::VansTransformStore::Read(object->m_TransformID).GetModelMatrix(), transform);
}

bool VansGraphics::VansScene::SetEntityWorldTransformByGuid(
	const std::string& entityGuid,
	const Vans::VansLocalTransform& transform)
{
	VansScriptObject* object = FindObjectByGuid(entityGuid);
	return object && m_TransformGraph.SetWorldTransform(
		object->m_TransformID, transform.ToMatrix()) && m_TransformGraph.Resolve();
}

bool VansGraphics::VansScene::SetTransformAnchorReference(
	uint32_t childTransformID,
	uint32_t ownerTransformID,
	const Vans::VansSceneParentReference& parent,
	Vans::VansTransformReparentMode mode,
	const Vans::VansLocalTransform* anchorLocalTransform)
{
	if (!parent.IsAnchor() || !m_RuntimeWorld)
		return false;
	const Vans::VansComponentHandle component = m_RuntimeWorld->FindComponentByGuid(
		parent.animationComponentGuid.ToString(), Vans::VansRuntimeComponentType_Animation);
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(
		Vans::VansRuntimeComponentType_Animation);
	const Vans::VansRuntimeAnimationComponent* animation = storage ? storage->Get(component) : nullptr;
	if (!animation || animation->skeletonInstanceId == 0
		|| animation->skeletonInstanceGeneration == 0)
		return false;
	Vans::VansTransformAnchorHandle anchor;
	anchor.instanceId = animation->skeletonInstanceId;
	anchor.instanceGeneration = animation->skeletonInstanceGeneration;
	anchor.kind = parent.kind == Vans::VansSceneParentKind::Bone
		? Vans::VansTransformAnchorKind::Bone : Vans::VansTransformAnchorKind::Socket;
	anchor.anchorGuid = parent.anchorGuid.ToString();
	anchor.poseCheckpoint = parent.poseCheckpoint;
	return anchorLocalTransform
		? m_TransformGraph.SetAnchorWithLocalTransform(
			childTransformID, ownerTransformID, std::move(anchor), *anchorLocalTransform)
		: m_TransformGraph.SetAnchor(
			childTransformID, ownerTransformID, std::move(anchor), mode);
}

bool VansGraphics::VansScene::SetEntityNameByGuid(
    const std::string& entityGuid,
    const std::string& name)
{
    if (entityGuid.empty())
        return false;
    VansScriptObject* object = FindObjectByGuid(entityGuid);
    if (!object)
        return false;

    bool runtimeUpdated = true;
    if (m_RuntimeWorld)
    {
        const Vans::VansEntityHandle entity =
            m_RuntimeWorld->Entities().FindByGuid(entityGuid);
        if (!entity.IsValid())
        {
            runtimeUpdated = false;
        }
        else
        {
            m_RuntimeWorld->Commands().SetEntityName(entity, name);
            m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneAssembly);
            const Vans::VansEntityRecord* record = m_RuntimeWorld->Entities().Get(entity);
            runtimeUpdated = record && record->name == name;
        }
    }
    if (!runtimeUpdated)
        return false;

    object->m_ObjectName = name;
    return true;
}

bool VansGraphics::VansScene::SetEntityActiveByGuid(
    const std::string& entityGuid,
    bool active)
{
    if (entityGuid.empty())
        return false;
    VansScriptObject* object = FindObjectByGuid(entityGuid);
    if (!object)
        return false;

    bool runtimeUpdated = true;
    if (m_RuntimeWorld)
    {
        const Vans::VansEntityHandle entity =
            m_RuntimeWorld->Entities().FindByGuid(entityGuid);
        if (!entity.IsValid())
        {
            runtimeUpdated = false;
        }
        else
        {
            m_RuntimeWorld->Commands().SetEntityActive(entity, active);
            m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneAssembly);
            const Vans::VansEntityRecord* record = m_RuntimeWorld->Entities().Get(entity);
            runtimeUpdated = record && record->selfActive == active;
            if (runtimeUpdated)
            {
                object->SetActive(active, record->hierarchyActive);
                for (const Vans::VansComponentHandle component :
                    m_RuntimeWorld->CollectComponentsInSubtree(entity))
                {
                    const bool effectiveEnabled =
                        m_RuntimeWorld->IsComponentEffectivelyEnabled(component);
                    const bool applied = ApplyRuntimeComponentEnabled(component, effectiveEnabled);
                    if (!applied && component.typeId == Vans::VansRuntimeComponentType_Vehicle)
                        runtimeUpdated = false;
                }
            }
        }
    }
    if (!runtimeUpdated)
        return false;

    if (!m_RuntimeWorld)
        object->SetActive(active, active);
    return true;
}

VansGraphics::VansRenderNode* VansGraphics::VansScene::FindPrimaryRenderNodeByEntityGuid(const std::string& guid) const
{
    VansScriptObject* obj = FindObjectByGuid(guid);
    if (!obj) return nullptr;
    if (auto* render = obj->GetComponent<VansScriptRenderComponent>())
        return render->m_RenderNode;
    return nullptr;
}










}
