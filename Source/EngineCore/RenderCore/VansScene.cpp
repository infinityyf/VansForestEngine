#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "VansScene.h"
#include "SceneBuild/VansSceneCrowdRuntime.h"
#include "VulkanCore/VansVKCrowdDraw.h"
#include "VulkanCore/VansRenderPass.h"
#include "VansSceneHairPhysics.h"
#include "VansSceneCloth.h"
#include "WeatherCore/VansSurfaceWeatherFrameGPU.h"
#include "GICore/VansGIWorld.h"
#include "../SceneRuntime/VansPcgPhysicsInstances.h"
#include "../PcgCore/VansPcgRuntimePolicy.h"
#include <new>
#include "GeometryCore/VansSceneSurfaceQuery.h"
#include "Decal/VansImpactDecalSystem.h"
#include "Decal/VansTerrainRvtDecals.h"
#include "TerrainCore/VansTerrainRvtFeedback.h"
#include <initializer_list>

#include "Animation/VansAnimationWorldQueryBatch.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "../RuntimeCore/VansFramePhase.h"
#include "../GameplayActionCore/VansGameplayRuntime.h"
#include "../GameplayActionAdapters/Projectile/VansProjectileActionService.h"
#include "../GameplayActionAdapters/Projectile/VansProjectilePhysics.h"
#include "SceneBuild/VansSceneParticleComponentBuilder.h"
#include "SceneBuild/VansSceneRenderNodeBuilder.h"
#include "../ProjectSystem/VansProjectManager.h"
#include "../AICore/VansAIWorld.h"
#include "../SceneRuntime/VansSceneNavigationRuntime.h"
#include "../SceneRuntime/VansRuntimeNavigationSources.h"
#include "Timeline/VansVirtualCameraParameterStore.h"

#include "../RuntimeCore/VansThreadContract.h"
#include "VansShaderManager.h"
#include "VansCamera.h"
#include "VansCameraControlArbiter.h"
#include "BRDFData/VansLight.h"
#include "../AudioCore/VansAudioReverbEnvironment.h"
#include "../AudioCore/VansAudioSourceBinding.h"
#include "../AudioCore/VansAudioSystem.h"
#include "../AudioCore/VansAudioVirtualization.h"
#include "../PhysicsCore/VansPhysics.h"
#include "../PhysicsCore/VansPhysicsNode.h"
#include "../PhysicsCore/VansPhysicsQuery.h"
#include "../PhysicsCore/VansPhysicsVehicle.h"

#include "VansSceneCloth.h"
#include "../PhysicsCore/VansCharacterControllerNode.h"
#include "../PhysicsCore/VansTerrainPhysicsNode.h"
#include "../PhysicsCore/VansRagdollSystem.h"

#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "VulkanCore/VansVKDescriptorManager.h"
#include "VulkanCore/VansDescriptorSetLayouts.h"
#include "TerrainCore/VansTerrain.h"
#include "WaterCore/VansWaterSystem.h"
#include "WeatherCore/VansRainRenderSystem.h"
#include "AtmosphereCore/VansAtmosphereSystem.h"
#include "AtmosphereCore/VansNearMediaSystem.h"
#include "CloudCore/VansVolumetricCloudSystem.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "VegetationCore/VansVegetationCollection.h"
#include "Particles/VansParticleRenderSystem.h"
#include "../ParticleCore/VansParticleManager.h"
#include "../RuntimeUI/Public/VansUIScreen.h"
#include "../RuntimeUI/Public/VansUISystem.h"
#include "../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../SceneRuntime/VansRuntimeWorld.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../AnimationCore/VansSkinnedMeshLoader.h"
#include "../TimelineRuntime/VansTimelineRuntimeSystem.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../VansTimer.h"

#include "../AssetCore/VansAssetGuid.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include <iostream>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>

#include "PcgCore/VansPcgSplineFieldResources.h"

using namespace physx;
using namespace physx::vehicle2;

#ifdef _DEBUG
#define VANS_UNLOAD_STEP(index, reason) VANS_LOG("[VansScene][UnloadScene Step " << index << "] " << reason)
#else
#define VANS_UNLOAD_STEP(index, reason) do { (void)sizeof(index); } while (0)
#endif

namespace
{
	class SceneEntityDestructionBarrier final
		: public VansGraphics::IVansRenderThreadTransaction
	{
	public:
		bool Execute(VansGraphics::VansGraphicsDevice& backend) override
		{
			VANS_ASSERT_RENDER_THREAD();
			return backend.WaitForIdle();
		}
	};

	struct AudioOcclusionQueryTarget
	{
		Vans::VansComponentHandle component;
		glm::vec3 sourcePosition{ 0.0f };
		float distance = 0.0f;
		uint32_t ignoredTransformID = 0;
	};

	VansGraphics::VansAsset* FindAssetInLookup(
		const std::unordered_map<std::string, VansGraphics::VansAsset*>& lookup,
		const std::string& name)
	{
		const auto it = lookup.find(name);
		return it != lookup.end() ? it->second : nullptr;
	}

	VansGraphics::VansAsset* FindAssetAndBackfillLookup(
		const std::vector<VansGraphics::VansAsset*>& assets,
		std::unordered_map<std::string, VansGraphics::VansAsset*>& lookup,
		const std::string& name)
	{
		for (auto* asset : assets)
		{
			if (asset && asset->m_AssetName == name)
			{
				lookup[name] = asset;
				return asset;
			}
		}
		return nullptr;
	}

	Vans::VansRuntimeScriptState ToRuntimeScriptState(VansLuaScriptState state)
	{
		switch (state)
		{
		case VansLuaScriptState::Loading:
			return Vans::VansRuntimeScriptState::Loading;
		case VansLuaScriptState::Active:
			return Vans::VansRuntimeScriptState::Active;
		case VansLuaScriptState::Disabled:
			return Vans::VansRuntimeScriptState::Disabled;
		case VansLuaScriptState::Faulted:
			return Vans::VansRuntimeScriptState::Faulted;
		case VansLuaScriptState::Destroyed:
			return Vans::VansRuntimeScriptState::Destroyed;
		case VansLuaScriptState::Unloaded:
		default:
			return Vans::VansRuntimeScriptState::Unloaded;
		}
	}

	void RegisterAssetByName(
		std::unordered_map<std::string, VansGraphics::VansAsset*>& lookup,
		VansGraphics::VansAsset* asset)
	{
		if (asset && !asset->m_AssetName.empty())
			lookup[asset->m_AssetName] = asset;
	}

	template <typename T>
	const T* GetRuntimeComponentPayload(
		const Vans::VansRuntimeWorld& runtimeWorld,
		Vans::VansComponentHandle component,
		std::uint16_t expectedType)
	{
		if (component.typeId != expectedType)
			return nullptr;
		const auto* storage = runtimeWorld.FindStorage<T>(expectedType);
		return storage ? storage->Get(component) : nullptr;
	}

	struct RuntimeSceneDestroyReferences
	{
		VansGraphics::VansRenderNode* renderNode = nullptr;
		VansGraphics::VansAnimationNode* animationNode = nullptr;
		VansGraphics::VansSkeletonInstanceHandle skeletonInstance;
		VansEngine::VansPhysicsNode* physicsNode = nullptr;
		VansEngine::VansCharacterControllerNode* characterControllerNode = nullptr;
		VansEngine::VansPhysicsVehicle* vehicle = nullptr;
		int directionalLightIndex = -1;
		int pointLightIndex = -1;
		int spotLightIndex = -1;
		int rectLightIndex = -1;
		bool hasRagdoll = false;
	};

	RuntimeSceneDestroyReferences CollectRuntimeSceneDestroyReferences(
		const Vans::VansRuntimeWorld& runtimeWorld,
		Vans::VansEntityHandle entity)
	{
		RuntimeSceneDestroyReferences references;
		for (Vans::VansComponentHandle component : runtimeWorld.CollectComponentsOwnedBy(entity))
		{
			switch (component.typeId)
			{
			case Vans::VansRuntimeComponentType_Render:
				if (const auto* render = GetRuntimeComponentPayload<Vans::VansRuntimeRenderComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Render))
				{
					references.renderNode = render->renderNode;
					if (!references.renderNode && !render->renderNodes.empty())
						references.renderNode = render->renderNodes.front();
				}
				break;
			case Vans::VansRuntimeComponentType_Physics:
				if (const auto* physics = GetRuntimeComponentPayload<Vans::VansRuntimePhysicsComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Physics))
					references.physicsNode = physics->physicsNode;
				break;
			case Vans::VansRuntimeComponentType_CharacterController:
				if (const auto* cct = GetRuntimeComponentPayload<Vans::VansRuntimeCharacterControllerComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_CharacterController))
					references.characterControllerNode = cct->controllerNode;
				break;
			case Vans::VansRuntimeComponentType_Vehicle:
				if (const auto* vehicle = GetRuntimeComponentPayload<Vans::VansRuntimeVehicleComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Vehicle))
					references.vehicle = vehicle->vehicle;
				break;
			case Vans::VansRuntimeComponentType_Animation:
				if (const auto* animation = GetRuntimeComponentPayload<Vans::VansRuntimeAnimationComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Animation))
				{
					references.animationNode = animation->animationNode;
					references.skeletonInstance = {
						animation->skeletonInstanceId,
						animation->skeletonInstanceGeneration };
				}
				break;
			case Vans::VansRuntimeComponentType_Ragdoll:
				if (const auto* ragdoll = GetRuntimeComponentPayload<Vans::VansRuntimeRagdollComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_Ragdoll))
				{
					references.hasRagdoll = true;
					if (!references.animationNode)
						references.animationNode = ragdoll->animationNode;
				}
				break;
			case Vans::VansRuntimeComponentType_DirectionalLight:
				if (const auto* light = GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_DirectionalLight))
					references.directionalLightIndex = light->lightIndex;
				break;
			case Vans::VansRuntimeComponentType_PointLight:
				if (const auto* light = GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_PointLight))
					references.pointLightIndex = light->lightIndex;
				break;
			case Vans::VansRuntimeComponentType_SpotLight:
				if (const auto* light = GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_SpotLight))
					references.spotLightIndex = light->lightIndex;
				break;
			case Vans::VansRuntimeComponentType_RectLight:
				if (const auto* light = GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
					runtimeWorld,
					component,
					Vans::VansRuntimeComponentType_RectLight))
					references.rectLightIndex = light->lightIndex;
				break;
			default:
				break;
			}
		}
		return references;
	}

}

std::uint32_t VansGraphics::VansScene::ResolveRuntimeEntityTransformId(
	const Vans::VansRuntimeWorld& runtimeWorld,
	Vans::VansEntityHandle entity)
{
	const auto component = runtimeWorld.FindComponentOwnedBy(
		entity, Vans::VansRuntimeComponentType_Transform);
	const auto* transform = GetRuntimeComponentPayload<Vans::VansRuntimeTransformComponent>(
		runtimeWorld, component, Vans::VansRuntimeComponentType_Transform);
	return transform ? transform->transformStoreId : UINT32_MAX;
}

VansGraphics::VansScene::VansScene()
{
	m_TransformGraph.SetAnchorProvider(&m_SkeletonAnchorRegistry);
}

VansGraphics::VansScene::~VansScene()
{
    ResetRenderSourcePublication();
    if (m_SceneState != VansSceneState::Empty || !m_SceneObjects.empty())
    {
        VANS_LOG_WARN("[VansScene] Scene is still loaded during destruction; call UnloadScene() before delete");
    }
}

bool VansGraphics::VansScene::RegisterAnimationRuntime(
	VansAnimationNode* animNode,
	std::unique_ptr<VansAnimationRenderBinding> gpuBinding)
{
	if (!animNode || !animNode->GetController() || !gpuBinding ||
		m_AnimationRenderBindings.find(animNode) != m_AnimationRenderBindings.end())
	{
		return false;
	}
	m_AnimationRenderBindings.emplace(animNode, std::move(gpuBinding));
	m_AnimationNodes.push_back(animNode);
	return true;
}

const std::vector<VansGraphics::VansRenderNode*>& VansGraphics::VansScene::GetAnimationRenderNodes(
	VansAnimationNode* node) const
{
	static const std::vector<VansRenderNode*> empty;
	const auto binding = m_AnimationRenderBindings.find(node);
	return binding == m_AnimationRenderBindings.end() ? empty : binding->second->GetRenderNodes();
}

void VansGraphics::VansScene::SetAudioMaxActiveVoices(std::size_t maxActiveVoices)
{
	const std::size_t sourceLimit =
		VansEngine::VansAudioSystem::GetInstance().GetSourceLimit();
	m_AudioVoiceBudgetSettings.maxActiveVoices =
		std::clamp<std::size_t>(maxActiveVoices, 1, sourceLimit);
}

void VansGraphics::VansScene::SetAudioSourceLimit(std::size_t sourceLimit)
{
	VansEngine::VansAudioSystem& audioSystem = VansEngine::VansAudioSystem::GetInstance();
	audioSystem.SetSourceLimit(sourceLimit);
	m_AudioVoiceBudgetSettings.maxActiveVoices = std::min(
		m_AudioVoiceBudgetSettings.maxActiveVoices,
		audioSystem.GetSourceLimit());
}

bool VansGraphics::VansScene::InitializeEnvironmentRendering(VansVKDevice& device)
{
	ShutdownEnvironmentRendering();
	m_AtmosphereSystem = std::make_unique<VansAtmosphereSystem>();
	if (!m_AtmosphereSystem->Initialize(
		device,
		*this,
		device.GetAtmosphereQualityConfig(),
		device.GetRenderWidth(),
		device.GetRenderHeight()))
	{
		m_AtmosphereSystem.reset();
		return false;
	}
	m_NearMediaSystem = std::make_unique<VansNearMediaSystem>();
	if (!m_NearMediaSystem->Initialize(
		device,
		*this,
		device.GetNearMediaQualityConfig(),
		device.GetRenderWidth(),
		device.GetRenderHeight()))
	{
		m_NearMediaSystem.reset();
		m_AtmosphereSystem->Shutdown();
		m_AtmosphereSystem.reset();
		return false;
	}
	m_VolumetricCloudSystem = std::make_unique<VansVolumetricCloudSystem>();
	if (!m_VolumetricCloudSystem->Initialize(
		device,
		*this,
		device.GetCloudShadowQualityConfig(),
		device.GetRenderWidth(),
		device.GetRenderHeight()))
	{
		m_VolumetricCloudSystem.reset();
		m_NearMediaSystem->Shutdown();
		m_NearMediaSystem.reset();
		m_AtmosphereSystem->Shutdown();
		m_AtmosphereSystem.reset();
		return false;
	}
	for (std::uint32_t slot = 0; slot < m_GlobalDescriptorSets.size(); ++slot)
	{
		const VkDescriptorSet globalSet = m_GlobalDescriptorSets[slot];
		m_AtmosphereSystem->BindGlobalDescriptors(
			globalSet,
			slot,
			m_VolumetricCloudSystem->GetShadowDescriptor(),
			m_VolumetricCloudSystem->GetResultDescriptor(),
			m_NearMediaSystem->GetScatteringDescriptor(),
			m_NearMediaSystem->GetOpticalDepthDescriptor());
		m_NearMediaSystem->BindGlobalDescriptor(globalSet, slot);
		m_VolumetricCloudSystem->BindGlobalDescriptors(globalSet, slot);
	}
	if (!m_AtmosphereSystem->SelectFrameGlobalDescriptorSet(
		m_GlobalDescriptorSet, device.GetFrameResourceSlot()))
	{
		ShutdownEnvironmentRendering();
		return false;
	}
	m_RainRenderSystem = std::make_unique<VansRainRenderSystem>();
	if (!m_RainRenderSystem->Initialize(*this))
	{
		m_RainRenderSystem.reset();
		m_VolumetricCloudSystem->Shutdown();
		m_VolumetricCloudSystem.reset();
		m_NearMediaSystem->Shutdown();
		m_NearMediaSystem.reset();
		m_AtmosphereSystem->Shutdown();
		m_AtmosphereSystem.reset();
		return false;
	}
	return true;
}

void VansGraphics::VansScene::ShutdownEnvironmentRendering()
{
	if (m_RainRenderSystem)
	{
		m_RainRenderSystem->Shutdown();
		m_RainRenderSystem.reset();
	}
	if (m_VolumetricCloudSystem)
	{
		m_VolumetricCloudSystem->Shutdown();
		m_VolumetricCloudSystem.reset();
	}
	if (m_NearMediaSystem)
	{
		m_NearMediaSystem->Shutdown();
		m_NearMediaSystem.reset();
	}
	if (m_AtmosphereSystem)
	{
		m_AtmosphereSystem->Shutdown();
		m_AtmosphereSystem.reset();
	}
}

bool VansGraphics::VansScene::ReinitializeEnvironmentRendering(
	const VansAtmosphereQualityConfig& quality,
	std::uint32_t renderWidth,
	std::uint32_t renderHeight)
{
	const bool hasAtmosphereSystem = m_AtmosphereSystem != nullptr;
	const bool hasNearMediaSystem = m_NearMediaSystem != nullptr;
	const bool hasVolumetricCloudSystem = m_VolumetricCloudSystem != nullptr;
	if (!hasAtmosphereSystem && !hasNearMediaSystem && !hasVolumetricCloudSystem)
		return true;
	if (!hasAtmosphereSystem || !hasNearMediaSystem || !hasVolumetricCloudSystem)
	{
		VANS_LOG_ERROR("[Atmosphere] Environment subsystem ownership is incomplete during reinitialization");
		return false;
	}
	if (!m_VolumetricCloudSystem->Reinitialize(
		m_RuntimeResourceDevice->GetCloudShadowQualityConfig(), renderWidth, renderHeight))
		return false;
	if (!m_NearMediaSystem->Reinitialize(
		m_RuntimeResourceDevice->GetNearMediaQualityConfig(), renderWidth, renderHeight))
		return false;
	if (!m_AtmosphereSystem->ReinitializeViewResources(
		quality, renderWidth, renderHeight))
		return false;
	for (std::uint32_t slot = 0; slot < m_GlobalDescriptorSets.size(); ++slot)
	{
		const VkDescriptorSet globalSet = m_GlobalDescriptorSets[slot];
		m_AtmosphereSystem->BindGlobalDescriptors(
			globalSet,
			slot,
			m_VolumetricCloudSystem->GetShadowDescriptor(),
			m_VolumetricCloudSystem->GetResultDescriptor(),
			m_NearMediaSystem->GetScatteringDescriptor(),
			m_NearMediaSystem->GetOpticalDepthDescriptor());
		m_NearMediaSystem->BindGlobalDescriptor(globalSet, slot);
		m_VolumetricCloudSystem->BindGlobalDescriptors(globalSet, slot);
	}
	if (!m_AtmosphereSystem->SelectFrameGlobalDescriptorSet(
		m_GlobalDescriptorSet, m_RuntimeResourceDevice->GetFrameResourceSlot()))
		return false;
	if (m_RainRenderSystem && !m_RainRenderSystem->RebindSceneTextures())
		return false;
	return true;
}

void VansGraphics::VansScene::InjectCamera(VansCamera* camera)
{
	if (m_Camera != camera)
	{
		if (m_RuntimeResourceDevice != nullptr)
			m_RuntimeResourceDevice->RequestUpscalerHistoryReset(
				VansUpscalerResetReason::CameraCut);
		m_Camera = camera;
		if (m_Camera)
		{
			std::string error;
			if (!m_Camera->SetLensLimits(m_CameraLensLimits, error))
				VANS_LOG_ERROR("[VansScene] Failed to apply camera lens limits: " << error);
		}
	}
}

bool VansGraphics::VansScene::SetCameraLensLimits(
	const Vans::VansCameraLensLimits& limits,
	std::string& error)
{
	if (!Vans::VansValidateCameraLensLimits(limits, error)) return false;
	if (m_Camera && !m_Camera->SetLensLimits(limits, error)) return false;
	if (m_CameraControlArbiter &&
		!m_CameraControlArbiter->Runtime().SetLensLimits(limits, error)) return false;
	m_CameraLensLimits = limits;
	error.clear();
	return true;
}

bool VansGraphics::VansScene::ReplaceAnimationRuntimeController(
	VansAnimationNode* animNode,
	std::unique_ptr<VansAnimationController> controller)
{
	std::unique_ptr<VansAnimationController> previous;
	return ExchangeAnimationRuntimeController(
		animNode, std::move(controller), previous);
}

bool VansGraphics::VansScene::ExchangeAnimationRuntimeController(
	VansAnimationNode* animNode,
	std::unique_ptr<VansAnimationController> controller,
	std::unique_ptr<VansAnimationController>& previousController)
{
	if (!animNode || !controller)
		return false;
	if (std::find(m_AnimationNodes.begin(), m_AnimationNodes.end(), animNode)
		== m_AnimationNodes.end())
		return false;
	if (!animNode->ExchangeController(std::move(controller), previousController))
		return false;
	m_AnimationRenderBindings.at(animNode)->RebuildNodeTransformBindings(*animNode);
	return true;
}

VansAsset* VansGraphics::VansScene::GetMeshAsset(const std::string& name)
{
	return m_AssetRegistry.FindMesh(name);
}

VansAsset* VansGraphics::VansScene::GetTextureAsset(const std::string& name)
{
	return m_AssetRegistry.FindTexture(name);
}

VansAsset* VansGraphics::VansScene::GetMaterialAsset(const std::string& name)
{
	return m_AssetRegistry.FindMaterial(name);
}

VansTexture* VansGraphics::VansScene::ResolveTextureOrDefault(VansTexture* texture, const char* fallbackName)
{
	if (texture)
		return texture;

	if (!fallbackName || fallbackName[0] == '\0')
		return nullptr;

	return static_cast<VansTexture*>(GetTextureAsset(fallbackName));
}

void VansGraphics::VansScene::RegisterMeshAsset(VansAsset* asset)
{
	m_AssetRegistry.RegisterMesh(asset);
}

void VansGraphics::VansScene::RegisterSceneSubMeshAsset(VansAsset* asset)
{
	m_AssetRegistry.RegisterSceneSubMesh(asset);
}

void VansGraphics::VansScene::RegisterTextureAsset(VansAsset* asset)
{
	m_AssetRegistry.RegisterTexture(asset);
}

void VansGraphics::VansScene::RegisterMaterialAsset(VansAsset* asset)
{
	m_AssetRegistry.RegisterMaterial(asset);
}

void VansGraphics::VansScene::AddMeshAsset(VansAsset* asset)
{
	m_AssetRegistry.AddMesh(asset);
}

void VansGraphics::VansScene::AddSceneSubMeshAsset(VansAsset* asset)
{
	m_AssetRegistry.AddSceneSubMesh(asset);
}

void VansGraphics::VansScene::AddTextureAsset(VansAsset* asset, const std::string& guid)
{
	m_AssetRegistry.AddTexture(asset,guid);
}

bool VansGraphics::VansScene::HasProjectTextureStreams() const
{
	return m_RuntimeResourceDevice && m_RuntimeResourceDevice->HasTextureStreams();
}

void VansGraphics::VansScene::CommitResidentTextureAtIdle(VansTexture& texture, VansTexture& candidate)
{
	m_RuntimeResourceDevice->CommitResidentTextureAtIdle(texture, candidate);
	m_MaterialManager.OnTextureViewChanged(texture, false);
}

void VansGraphics::VansScene::AddMaterialAsset(VansAsset* asset)
{
	m_AssetRegistry.AddMaterial(asset);
    if(auto* pbr=dynamic_cast<VansPBRMaterial*>(asset))m_MaterialManager.RegisterGIVoxelMaterial(*pbr);
}

bool VansGraphics::VansScene::AdoptNodeMaterial(VansRenderNode& node,
    std::unique_ptr<VansMaterial>& material, std::string& error)
{
    if (!material)
        return true;
    const auto [owned, added] = m_NodeMaterials.emplace(&node, material.get());
    if (!added)
    {
        error = "Render node already owns a material: " + node.m_NodeName;
        return false;
    }
    auto* pbr = dynamic_cast<VansPBRMaterial*>(material.get());
    try
    {
        if (IsSceneReady() && pbr && !m_MaterialManager.AcquirePbrMaterialSlot(*pbr))
        {
            m_NodeMaterials.erase(owned);
            error = "No available PBR material slot for " + material->m_AssetName;
            return false;
        }
        AddMaterialAsset(material.get());
    }
    catch (...)
    {
        if (pbr)
        {
            m_MaterialManager.UnregisterGIVoxelMaterial(*pbr);
            m_MaterialManager.ReleasePbrMaterialSlot(*pbr);
        }
        m_AssetRegistry.RemoveMaterial(material.get());
        m_NodeMaterials.erase(&node);
        throw;
    }
    material.release();
    return true;
}

void VansGraphics::VansScene::LoadProjectAudioResources(
	const std::vector<Vans::VansSceneAudioResourceRequest>& audios)
{
	m_AudioManager.Load(audios);
}

void VansGraphics::VansScene::LoadProjectVideoResources(
	const std::vector<Vans::VansSceneVideoResourceRequest>& videos)
{
	m_VideoManager.Load(videos, m_RuntimeResourceDevice);
}

bool VansGraphics::VansScene::PrepareWorldShadowShaders(std::string& error)
{
    auto& manager=VansShaderManager::Get();
    const auto resolve=[&](const char* name)
    {
        auto* shader=manager.FindGraphicsShader(name);
        if(!shader || !shader->GetShaderBinaryHash())
        {
            error=std::string("World shadow graphics program is not loaded: ")+name;
            return static_cast<VansGraphicsShader*>(nullptr);
        }
        return shader;
    };
    auto* mesh=resolve("WorldShadow");if(!mesh)return false;
    if(mesh->GetPushConstantSize()!=0)
    {
        error="WorldShadow requires descriptor-backed instance data and zero push constants";
        return false;
    }
    auto* tree=resolve("TreeWorldShadow");if(!tree)return false;
    auto* terrain=resolve("TerrainWorldShadow");if(!terrain)return false;
    m_WorldShadowShader=mesh;m_TreeWorldShadowShader=tree;m_TerrainWorldShadowShader=terrain;
    error.clear();
    return true;
}

void VansGraphics::VansScene::FinalizeProjectResourceBatch()
{
	RebuildAssetLookup();

	VANS_LOG("[VansScene] Resources loaded: "
		<< GetMeshAssets().size() << " meshes, "
		<< GetTextureAssets().size() << " textures, "
		<< m_VideoManager.Count() << " videos, "
		<< m_AudioManager.Count() << " audios");
}

bool VansGraphics::VansScene::HasProjectMeshAlias(const std::string& name) const
{
	return m_AssetRegistry.HasProjectMeshAlias(name);
}

void VansGraphics::VansScene::SetProjectMeshAlias(const std::string& name, VansAsset* asset)
{
	m_AssetRegistry.SetProjectMeshAlias(name, asset);
}

VansAsset* VansGraphics::VansScene::FindMeshAsset(const std::string& name)
{
	return GetMeshAsset(name);
}

VansTexture* VansGraphics::VansScene::FindOrLoadTexture(const std::string& absPath, bool isSRGB)
{
	return LoadOrGetTexture(absPath, isSRGB);
}

void VansGraphics::VansScene::RebuildAssetLookup()
{
	m_AssetRegistry.RebuildLookup();
}

void VansGraphics::VansScene::ClearSceneAssetLookup()
{
	m_AssetRegistry.ClearSceneLookup();
}

void VansGraphics::VansScene::RegistRenderNode(VansRenderNode* renderNode, RenderNodeType type)
{
    // 将 renderNode 记录到对应类型的 vector
    switch (type)
    {
    case DEFERRED_NODE:
        m_DeferredNode = renderNode;
        break;
	case OPAQUE_NODE:
		m_OpaqueRenderNodes.push_back(renderNode);
		m_MainRenderProxySourcesDirty = true;
		break;
	case HAIR_NODE:
		m_HairRenderNodes.push_back(renderNode);
		m_MainRenderProxySourcesDirty = true;
		break;
	case FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE:
		m_ForwardOpaquePreAtmosphereRenderNodes.push_back(renderNode);
		m_MainRenderProxySourcesDirty = true;
		break;
    case TERRAIN_NODE:
        m_TerrainRenderNode = renderNode;
		break;
    case WATER_NODE:
        m_WaterRenderNode = renderNode;
        break;
    case TRANSPARENT_NODE:
		m_TransParentRenderNodes.push_back(renderNode);
		m_MainRenderProxySourcesDirty = true;
		break;
    case POSTPROCESS_NODE:
		m_PostProcessRenderNodes.push_back(renderNode);
		m_MainRenderProxySourcesDirty = true;
		break;
    case VEGETATION_NODE:
        m_VegetationRenderNode = renderNode;
        break;
    case DECAL_NODE:
        m_DecalRenderNodes.push_back(renderNode);
        m_MainRenderProxySourcesDirty = true;
        break;
	default:
		break;
    }
}

void VansGraphics::VansScene::CreateNodeDescriptorSets()
{
    //遍历所有的node生成set
    if (m_DeferredNode != nullptr)
    {
        m_DeferredNode->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    for (auto node : m_OpaqueRenderNodes)
    {
        node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
	}
	for (auto node : m_HairRenderNodes)
	{
		node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
	}
	for (auto node : m_ForwardOpaquePreAtmosphereRenderNodes)
	{
		node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
	}
    if (m_TerrainRenderNode != nullptr)
    {
        m_TerrainRenderNode->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    if (m_WaterRenderNode != nullptr)
    {
        m_WaterRenderNode->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    if (m_VegetationRenderNode != nullptr)
    {
        m_VegetationRenderNode->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    for (auto node : m_TransParentRenderNodes)
    {
        node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    for (auto node : m_PostProcessRenderNodes)
    {
        node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }
    for (auto node : m_DecalRenderNodes)
    {
        node->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
    }


}

// ============================================================
// Global Descriptor Set (Set 0) — shared across all render nodes
// Contains: Camera, Lights, Materials, IBL, Bindless textures
// ============================================================
void VansGraphics::VansScene::CreateGlobalDescriptorSet(VkDevice device)
{
    auto descManager = VansVKDescriptorManager::GetInstance();

    // Create global layout + set via factory
    std::vector<VkDescriptorSet> sets;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_Global(
        m_GlobalDescriptorSetLayout, sets, MAX_BINDLESS_TEXTURES, 2);
    if (sets.size() != 2 || sets[0] == VK_NULL_HANDLE || sets[1] == VK_NULL_HANDLE)
        throw std::runtime_error("Failed to allocate both frame global descriptor sets");
    m_GlobalDescriptorSets = std::move(sets);
    m_GlobalDescriptorSet = m_GlobalDescriptorSets[0];
    if (auto* backend = static_cast<VansVKDevice*>(m_GraphicsDevice))
        backend->ProjectRenderPassRuntime().ResetOutputBindings();

	VansSurfaceWeatherFrameGPU neutralWeather;
	for (VansVKBuffer& buffer : m_SurfaceWeatherFrameBuffers)
	{
		if (!buffer.CreatVulkanBuffer(
			device,
			sizeof(VansSurfaceWeatherFrameGPU),
			VK_FORMAT_R32_SFLOAT,
			VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
			!buffer.SetBufferData(&neutralWeather, 0, sizeof(neutralWeather)))
		{
			for (VansVKBuffer& allocated : m_SurfaceWeatherFrameBuffers)
				if (allocated.GetNativeBuffer() != VK_NULL_HANDLE)
					allocated.DestroyVulkanBuffer(device);
			throw std::runtime_error("Failed to create the surface-weather frame uniform buffers");
		}
	}

    // Create object layout + set (Set 2: scene transforms + draw-instance records)
    VansDescriptorSetLayoutFactory::CreateAndAllocate_Object(
        m_ObjectDescriptorSetLayout, m_ObjectDescriptorSets,
        VansCommandRecordingConfig::MaximumFramesInFlight);
    if (m_ObjectDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
        std::any_of(m_ObjectDescriptorSets.begin(), m_ObjectDescriptorSets.end(),
            [](VkDescriptorSet set) { return set == VK_NULL_HANDLE; }))
        throw std::runtime_error("Failed to allocate per-slot object descriptor sets");
    m_ObjectDescriptorSet = m_ObjectDescriptorSets[0];

    // Write Set 2: binding 0 (Transform SSBO)
    descManager->BeginDescriptorUpdate();
    for (std::uint32_t slot = 0; slot < m_ObjectDescriptorSets.size(); ++slot)
        descManager->WriteBufferDescriptor(
            m_ObjectDescriptorSets[slot],
            OBJECT_BINDING_TRANSFORM_SSBO,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{
                m_InstanceTransformDataBuffers[slot].GetNativeBuffer(),
                0,
                m_InstanceTransformDataBuffers[slot].GetBufferSize()
            }});
    descManager->CommitDescriptorUpdates();

    // Create shared dummy vertex-deformation buffers and Set 3 for static nodes.
    // Skinned geometry allocates per-node Set 3 with real buffers.
    m_DummyBoneIDBuffer.CreatVulkanBuffer(device, 64, VK_FORMAT_R32_SFLOAT,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    m_DummyBoneBuffer.CreatVulkanBuffer(device, 64, VK_FORMAT_R32_SFLOAT,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    m_DummyWeightBuffer.CreatVulkanBuffer(device, 64, VK_FORMAT_R32_SFLOAT,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    std::vector<VkDescriptorSet> animSets;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_VertexDeformation(m_VertexDeformationDescriptorSetLayout, animSets);
    m_VertexDeformationDescriptorSet = animSets[0];

    descManager->BeginDescriptorUpdate();
    // binding 0: Dummy Bone ID SSBO (per-submesh bone IDs)
    descManager->WriteBufferDescriptor(
        m_VertexDeformationDescriptorSet,
        VERTEX_DEFORMATION_BINDING_BONEID_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_DummyBoneIDBuffer.GetNativeBuffer(), 0, 64 }});
    // binding 1: Dummy Bone Matrices SSBO
    descManager->WriteBufferDescriptor(
        m_VertexDeformationDescriptorSet,
        VERTEX_DEFORMATION_BINDING_BONE_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_DummyBoneBuffer.GetNativeBuffer(), 0, 64 }});
    // binding 2: Dummy Bone Weight SSBO (per-submesh bone weights)
    descManager->WriteBufferDescriptor(
        m_VertexDeformationDescriptorSet,
        VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_DummyWeightBuffer.GetNativeBuffer(), 0, 64 }});
    // binding 3: Dummy previous Bone Matrices SSBO
    descManager->WriteBufferDescriptor(
        m_VertexDeformationDescriptorSet,
        VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_DummyBoneBuffer.GetNativeBuffer(), 0, 64 }});
    descManager->WriteBufferDescriptor(m_VertexDeformationDescriptorSet,
        VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{ m_DummyBoneBuffer.GetNativeBuffer(), 0, 64 }});
    descManager->CommitDescriptorUpdates();

    // Create empty pass layout (Set 1) for passes with no per-pass resources
    std::vector<VkDescriptorSet> emptySets;
    VansDescriptorSetLayoutFactory::CreateAndAllocate_Empty(m_EmptyPassLayout, emptySets);
    m_EmptyPassDescriptorSet = emptySets[0];

    // 所有贴花读取同一组 GBuffer，Pass 绑定归场景所有，不按弹孔重复分配。
    VansDescriptorSetLayoutFactory::CreateAndAllocate_DecalPass(
        m_DecalPassLayout, m_DecalPassDescriptorSets,
        VansCommandRecordingConfig::MaximumFramesInFlight);
    m_DecalPassDescriptorsDirty.fill(true);
    m_DecalPassImages = {};

    // Write all global resources into Set 0
    UpdateGlobalDescriptorSet();
}

void VansGraphics::VansScene::UpdateGlobalDescriptorSet()
{
    m_MaterialManager.InvalidateGlobalBindlessReplicas();
    for (std::uint32_t slot = 0; slot < m_GlobalDescriptorSets.size(); ++slot)
        UpdateGlobalDescriptorSetFor(m_GlobalDescriptorSets[slot], slot);
}

void VansGraphics::VansScene::PrepareMaterialResources(VkDevice device, VansVKCommandBuffer& maintenance)
{
    m_MaterialManager.PrepareSceneMaterials(m_AssetRegistry, CollectSSBOManagedRenderNodes().size(),
        device, maintenance);
}

void VansGraphics::VansScene::UpdateGlobalDescriptorSetFor(VkDescriptorSet globalSet, std::uint32_t slot)
{
	auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
	if (vkDevice == nullptr || !vkDevice->GetDrawInstanceArena().IsReady())
	{
		VANS_LOG_ERROR("[VansScene] Cannot update global descriptors before backend draw-instance resources are ready.");
		return;
	}
	const VansVKBuffer& drawInstanceBuffer = vkDevice->GetDrawInstanceArena().GetBuffer();
    auto descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();

    // Binding 0: Camera UBO
    descManager->WriteBufferDescriptor(
        globalSet,
        GLOBAL_BINDING_CAMERA_UBO,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        {{
			vkDevice->GetCameraDataBuffer(slot).GetNativeBuffer(),
            0,
			vkDevice->GetCameraDataBuffer(slot).GetBufferSize()
        }});

    // Binding 1: Lights SSBO
    descManager->WriteBufferDescriptor(
        globalSet,
        GLOBAL_BINDING_LIGHTS_UBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{{
			vkDevice->GetLightDataBuffer(slot).GetNativeBuffer(),
			0,
			vkDevice->GetLightDataBuffer(slot).GetBufferSize()
		}});

    auto* passes = VansRenderPassManager::GetInstance();
    auto& worldShadow = passes->GetWorldShadowImage();
    descManager->WriteImageDescriptor(globalSet, GLOBAL_BINDING_WORLD_SHADOW_DEPTH,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {{worldShadow.GetSampler(), worldShadow.GetImageView(),
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
    descManager->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_WORLD_SHADOW_VIEW,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{passes->GetWorldShadowSampleBuffer(slot).GetNativeBuffer(),
            0, sizeof(VansWorldShadowData)}});

    m_MaterialManager.WriteGlobalDescriptorBindings(*descManager, globalSet, slot);

    descManager->WriteBufferDescriptor(
        m_ObjectDescriptorSets.at(slot),
        OBJECT_BINDING_DRAW_INSTANCE_SSBO,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{
            drawInstanceBuffer.GetNativeBuffer(),
            0,
            drawInstanceBuffer.GetBufferSize()
        }});

    WriteSkyLightingDescriptors(globalSet, slot);

    descManager->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_LIGHT_COOKIE_DATA,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{vkDevice->GetLightCookieDataBuffer(slot).GetNativeBuffer(),
            0, vkDevice->GetLightCookieDataBuffer(slot).GetBufferSize()}});

	descManager->WriteBufferDescriptor(
		globalSet,
		GLOBAL_BINDING_SURFACE_WEATHER_FRAME_UBO,
		VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		{{ m_SurfaceWeatherFrameBuffers.at(slot).GetNativeBuffer(), 0,
			m_SurfaceWeatherFrameBuffers.at(slot).GetBufferSize() }});
	VansTexture* rainRippleSeed = static_cast<VansTexture*>(GetTextureAsset("rainRippleSeed"));
	VansVKImage* surfaceRipple = m_RainRenderSystem
		? m_RainRenderSystem->GetSurfaceRippleImage() : nullptr;
	if (surfaceRipple == nullptr && rainRippleSeed == nullptr)
		throw std::runtime_error("Surface-weather ripple texture is unavailable");
	VansVKImage& rippleImage = surfaceRipple != nullptr
		? *surfaceRipple : rainRippleSeed->GetImage();
	descManager->WriteImageDescriptor(
		globalSet,
		GLOBAL_BINDING_SURFACE_WEATHER_RIPPLE,
		VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		{{ rippleImage.GetSampler(), rippleImage.GetImageView(), surfaceRipple != nullptr
			? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});

    // Binding 11/12: LTC LUTs (area-light BRDF, runtime-uploaded RGBA16F 64x64)
    auto* ltcMatrix = m_RectLightRenderResources.LtcMatrix();
    auto* ltcAmplitude = m_RectLightRenderResources.LtcAmplitude();
    if (ltcMatrix && ltcAmplitude)
    {
        descManager->WriteImageDescriptor(
            globalSet,
            GLOBAL_BINDING_LTC1_LUT,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{
                ltcMatrix->GetImage().GetSampler(),
                ltcMatrix->GetImage().GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            }});
        descManager->WriteImageDescriptor(
            globalSet,
            GLOBAL_BINDING_LTC2_LUT,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{
                ltcAmplitude->GetImage().GetSampler(),
                ltcAmplitude->GetImage().GetImageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            }});
    }

    descManager->CommitDescriptorUpdates();
    if (!m_MaterialManager.ApplyGlobalBindlessBindings(vkDevice->GetLogicDevice(), globalSet, slot))
        throw std::runtime_error("Global bindless texture initialization failed.");
    if (!BindProjectRenderPassOutputs(slot))
        throw std::runtime_error("Project RenderTexture descriptor initialization failed.");
}

bool VansGraphics::VansScene::BindProjectRenderPassOutputs(std::uint32_t slot)
{
    VANS_ASSERT_RENDER_THREAD();
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    auto* texture=static_cast<VansTexture*>(GetTextureAsset("defaultMetal"));
    if (!device || !texture || slot >= m_GlobalDescriptorSets.size()) return false;
    auto& neutral = texture->GetImage();
    const auto result = device->ProjectRenderPassRuntime().BindOutputDescriptors(
        device->GetLogicDevice(), slot, m_GlobalDescriptorSets[slot],
        {neutral.GetSampler(), neutral.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    return result != VansProjectRenderPassRuntime::OutputBindingResult::Invalid;
}

void VansGraphics::VansScene::ApplyScreenSpacePunctualShadowSettingsAtIdle(
	const VansScreenSpacePunctualShadowSettings& settings, VansVKDevice* device)
{
	m_ScreenSpacePunctualShadowSettings = {
		glm::clamp(settings.maxTraceDistance, 0.25f, 50.0f),
		glm::clamp(settings.thickness, 0.005f, 1.0f),
		glm::clamp(settings.normalBias, 0.001f, 0.25f),
		glm::clamp(settings.maxSteps, 8u, 128u),
		glm::clamp(settings.strength, 0.0f, 1.0f)
	};
	if (device)
		device->UploadScreenSpaceShadowSettingsAtIdle(m_ScreenSpacePunctualShadowSettings);
}

void VansGraphics::VansScene::WriteGlobalTileLightDescriptors(std::uint32_t slot,
	const VkDescriptorBufferInfo& header, const VkDescriptorBufferInfo& indices)
{
	auto* descriptors = VansVKDescriptorManager::GetInstance();
	const auto set = m_GlobalDescriptorSets[slot];
	descriptors->BeginDescriptorUpdate();
	descriptors->WriteBufferDescriptor(set, GLOBAL_BINDING_TILE_LIGHT_GRID, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{header});
	descriptors->WriteBufferDescriptor(set, GLOBAL_BINDING_TILE_LIGHT_INDICES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		{indices});
	descriptors->CommitDescriptorUpdates();
}

void VansGraphics::VansScene::WriteSkyLightingDescriptors(VkDescriptorSet globalSet, uint32_t slot)
{
    auto& sky = m_SkyLighting;
    if (!sky.Radiance()) return;
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    const auto writeCube = [&](uint32_t binding, VansTexture& texture)
    {
        auto& image = texture.GetImage();
        descriptors->WriteImageDescriptor(globalSet, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{image.GetSampler(), image.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    };
    writeCube(GLOBAL_BINDING_PRECONV_DIFFUSE, *sky.DiffuseIrradiance());
    writeCube(GLOBAL_BINDING_PRECONV_SPECULAR, *sky.SpecularRadiance());
    descriptors->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_SKY_LIGHTING, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        {{sky.Parameters(slot).GetNativeBuffer(), 0, sky.Parameters(slot).GetBufferSize()}});
    descriptors->WriteBufferDescriptor(globalSet, GLOBAL_BINDING_SH_COEFFICIENTS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        {{sky.SH().GetNativeBuffer(), 0, sky.SH().GetBufferSize()}});
}

VansGraphics::VansAtmosphereLightingFrame VansGraphics::VansScene::BuildAtmosphereLightingFrame(
    const VansPreparedDirectionalLighting& prepared) const
{
    VansAtmosphereLightingFrame frame{};
	const auto& lights = m_LightManager.GetDirectionLights();
	const bool hasPreparedMainLight = prepared.valid && !prepared.sceneLights.empty();
	const VansCelestialLightingState& preparedMainLight =
		prepared.mainCelestial;
	frame.preparedMainLightDirectionAndValidity = glm::vec4(
		glm::normalize(preparedMainLight.direction), hasPreparedMainLight ? 1.0f : 0.0f);
	frame.preparedMainLightColorAndIntensity = glm::vec4(
		glm::max(preparedMainLight.color, glm::vec3(0.0f)),
		(glm::max)(preparedMainLight.intensity, 0.0f));

	for (std::size_t bodyIndex = 0;
		bodyIndex < m_EnvironmentSettings.physicalAtmosphere.celestialBodies.size() &&
		bodyIndex < VansMaxCelestialBodies;
		++bodyIndex)
	{
		const auto& body = m_EnvironmentSettings.physicalAtmosphere.celestialBodies[bodyIndex];
		const VansScriptObject* object = FindObjectByGuid(body.lightEntityId);
		const auto* component = object
			? object->GetComponent<VansScriptDirectionalLightComponent>() : nullptr;
		if (!component || component->m_LightIndex < 0 ||
			static_cast<std::size_t>(component->m_LightIndex) >= lights.size())
		{
			continue;
		}
		const VansDirectionalLight& light = lights[component->m_LightIndex];
		const glm::vec3 direction = glm::normalize(light.m_Direction);
		const glm::vec3 irradiance = glm::max(light.m_Color * light.m_Intensity, glm::vec3(0.0f));
		auto& gpuBody = frame.celestialBodies[bodyIndex];
		gpuBody.directionAndValidity = glm::vec4(direction, 1.0f);
		gpuBody.topOfAtmosphereIrradiance = glm::vec4(irradiance, 0.0f);
		gpuBody.diskParameters = glm::vec4(
			body.disk.enabled ? body.disk.angularRadiusRadians : 0.0f,
			body.disk.featherRadians,
			body.disk.radianceScale,
			body.disk.occlusionStrength);
	}
    return frame;
}

bool VansGraphics::VansScene::PrepareSkyLighting(VansVKDevice& device)
{
    if (!m_AtmosphereSystem || !m_VolumetricCloudSystem) return false;
    auto& command = device.GetImmediateGraphicsCommandBuffer();
    SyncLightTransforms();
    const auto prepared = m_LightManager.PrepareDirectionalLighting();
    if (!prepared.valid) return false;
    const auto lighting = BuildAtmosphereLightingFrame(prepared);
    if (m_EnvironmentSettings.skyLighting.enabled)
    {
        if (!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)) return false;
        const bool wroteLuts = m_AtmosphereSystem->RecordStaticLutUpdates(command, 0, lighting);
        const bool submitted = command.EndCommandBufferRecord() && (!wroteLuts ||
            VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
                {command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence));
        if (!command.ResetCommandBuffer(false) || !submitted)
        {
            m_AtmosphereSystem->DiscardRecordedFrame();
            return false;
        }
        if (wroteLuts) m_AtmosphereSystem->CommitStaticLutUpdate();
    }
    auto& sky = m_SkyLighting;
    if (!sky.Initialize(device, command, *m_AtmosphereSystem, *m_VolumetricCloudSystem,
            m_EnvironmentSettings.skyLighting, lighting)) return false;
    PublishSkyLightingDescriptors();
    return true;
}

void VansGraphics::VansScene::PublishSkyLightingDescriptors()
{
    auto* descriptors = VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    for (uint32_t slot = 0; slot < m_GlobalDescriptorSets.size(); ++slot)
        WriteSkyLightingDescriptors(m_GlobalDescriptorSets[slot], slot);
    descriptors->CommitDescriptorUpdates();
}

bool VansGraphics::VansScene::PrepareReflectionProbeRuntime(VansVKDevice& device)
{
    if (!m_ReflectionProbeSystem.CreateGPUResources(device, device.GetImmediateGraphicsCommandBuffer()))
        return false;
    m_ReflectionProbeSystem.UpdateGlobalDescriptors(m_GlobalDescriptorSets);
    return true;
}

void VansGraphics::VansScene::BindWaterSystemGlobalDescriptors()
{
    if (m_WaterSystem)
    {
        m_WaterSystem->SetGlobalDescriptorSet(
            m_GlobalDescriptorSetLayout,
            m_GlobalDescriptorSet);
    }
}

bool VansGraphics::VansScene::BindFrameDescriptorSetsForSlot(
	std::uint32_t slot, std::uint32_t gbufferTargetSlot)
{
	if (m_GlobalDescriptorSets.empty()) return true;
	if (slot >= m_GlobalDescriptorSets.size() || slot >= m_ObjectDescriptorSets.size()) return false;
	const VkDescriptorSet globalSet = m_GlobalDescriptorSets[slot];
	const VkDescriptorSet objectSet = m_ObjectDescriptorSets[slot];
	if (globalSet == VK_NULL_HANDLE || objectSet == VK_NULL_HANDLE) return false;
	if (!m_MaterialManager.ApplyGlobalBindlessBindings(
		static_cast<VansVKDevice*>(m_GraphicsDevice)->GetLogicDevice(), globalSet, slot)) return false;
	if (!UpdateDecalPassDescriptorSet(slot, gbufferTargetSlot)) return false;
	if (m_AtmosphereSystem && !m_AtmosphereSystem->SelectFrameGlobalDescriptorSet(
		globalSet, slot)) return false;
	if (m_VolumetricCloudSystem && !m_VolumetricCloudSystem->SelectFrameSceneDepth(
		slot, gbufferTargetSlot)) return false;
	if (m_RainRenderSystem && !m_RainRenderSystem->SelectFrameDescriptorSets(
		globalSet, slot, gbufferTargetSlot)) return false;
	if (m_WaterSystem && !m_WaterSystem->SelectFrameDescriptorSets(
		globalSet, slot, gbufferTargetSlot)) return false;
	if (m_GlobalDescriptorSet == globalSet && m_ObjectDescriptorSet == objectSet) return true;
	m_GlobalDescriptorSet = globalSet;
	m_ObjectDescriptorSet = objectSet;
	const auto bindNode = [globalSet, objectSet, slot](VansRenderNode* node)
	{
		if (node) node->BindFrameDescriptorSets(globalSet, objectSet, slot);
	};
	bindNode(m_DeferredNode);
	bindNode(m_TerrainRenderNode);
	bindNode(m_VegetationRenderNode);
	bindNode(m_WaterRenderNode);
	for (VansRenderNode* node : m_OpaqueRenderNodes) bindNode(node);
	for (VansRenderNode* node : m_HairRenderNodes) bindNode(node);
	for (VansRenderNode* node : m_TransParentRenderNodes) bindNode(node);
	for (VansRenderNode* node : m_ForwardOpaquePreAtmosphereRenderNodes) bindNode(node);
	for (VansRenderNode* node : m_PostProcessRenderNodes) bindNode(node);
	for (VansRenderNode* node : m_DecalRenderNodes) bindNode(node);
	if (m_VegetationCollection)
	{
		m_VegetationCollection->ForEach([&](VansVegetationSystem& system)
		{
			system.SetGlobalDescriptorSet(m_GlobalDescriptorSetLayout, globalSet);
		});
	}
	return true;
}

void VansGraphics::VansScene::SetWaterRuntimeConfig(const VansWaterConfig& config, VansWaterMaterial* material)
{
    m_WaterMaterial = material;
    if (m_WaterMaterial)
        m_WaterMaterial->m_Config = config;
    m_HasWater = material != nullptr;
}

const VansGraphics::VansWaterConfig& VansGraphics::VansScene::GetWaterConfig() const
{
    static const VansWaterConfig defaultConfig;
    return m_WaterMaterial ? m_WaterMaterial->m_Config : defaultConfig;
}

VansGraphics::VansWaterConfig& VansGraphics::VansScene::EditWaterConfig()
{
    static VansWaterConfig fallbackConfig;
    return m_WaterMaterial ? m_WaterMaterial->m_Config : fallbackConfig;
}

bool VansGraphics::VansScene::SetTerrainInteraction(const Vans::VansTerrainInteraction& input, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!Vans::ValidateTerrainInteraction(input,error)) return false;
    m_TerrainInteraction=input; return true;
}

void VansGraphics::VansScene::SetTerrainPhysicsNode(VansEngine::VansTerrainPhysicsNode* terrainPhysicsNode)
{
    if (m_TerrainPhysicsNode && m_TerrainPhysicsNode != terrainPhysicsNode)
        delete m_TerrainPhysicsNode;
    m_TerrainPhysicsNode = terrainPhysicsNode;
}

VansGraphics::MultiMeshGroup* VansGraphics::VansScene::FindAnimationMultiMeshGroup(
    const std::string& meshGroupName,
    const std::string& objectName, const std::string& entityGuid)
{
    auto groupIt = m_MultiMeshGroups.find(entityGuid);
    if (groupIt != m_MultiMeshGroups.end())
        return &groupIt->second;

    for (auto& entry : m_MultiMeshGroups)
    {
        MultiMeshGroup& group = entry.second;
        if (group.parentName == objectName ||
            (group.sourceMesh && group.sourceMesh->m_AssetName == meshGroupName))
            return &group;
    }
    return nullptr;
}

VansGraphics::VansRenderNode* VansGraphics::VansScene::FindRenderNodeByName(const std::string& name) const
{
    // Search across all render node lists that store mesh nodes
    for (auto* node : m_OpaqueRenderNodes)
        if (node && node->m_NodeName == name) return node;
	for (auto* node : m_HairRenderNodes)
		if (node && node->m_NodeName == name) return node;
	for (auto* node : m_ForwardOpaquePreAtmosphereRenderNodes)
		if (node && node->m_NodeName == name) return node;
    for (auto* node : m_TransParentRenderNodes)
        if (node && node->m_NodeName == name) return node;
    if (m_TerrainRenderNode && m_TerrainRenderNode->m_NodeName == name) return m_TerrainRenderNode;
    if (m_VegetationRenderNode && m_VegetationRenderNode->m_NodeName == name) return m_VegetationRenderNode;
    return nullptr;
}

void VansGraphics::VansScene::AdvanceCameraRuntime(double deltaSeconds)
{
	if (m_CameraControlArbiter)
		m_CameraControlArbiter->Runtime().Advance(deltaSeconds);
}

void VansGraphics::VansScene::UpdateActionsEarly(double deltaSeconds)
{
	if (!m_GameplayRuntime || !m_RuntimeWorld || !m_GameplayRuntime->IsInitialized())
		return;
	m_GameplayRuntime->SynchronizeHostEnablement(*m_RuntimeWorld);
	m_GameplayRuntime->TickEarly(deltaSeconds);
}

Vans::VansNavigationWorld* VansGraphics::VansScene::GetNavigationWorld()
{
    return m_NavigationRuntime ? &m_NavigationRuntime->World() : nullptr;
}
const Vans::VansNavigationWorld* VansGraphics::VansScene::GetNavigationWorld() const
{
    return m_NavigationRuntime ? &m_NavigationRuntime->World() : nullptr;
}
void VansGraphics::VansScene::PrepareNavigation()
{
    VANS_PROFILE_SCOPE("Navigation::Prepare", Vans::ProfileCategory::Script);
    if (!m_NavigationRuntime) return;
    std::string error;
    if (SynchronizeNavigation(error)) m_NavigationSyncError.clear();
    else if (m_NavigationSyncError != error)
    {
        m_NavigationSyncError = error;
        VANS_LOG_ERROR("[Navigation] Component synchronization failed: " << error);
    }
}
bool VansGraphics::VansScene::CaptureNavigationSources(const Vans::VansNavigationSettings& settings,
    Vans::VansNavigationSourceSnapshot& snapshot, std::uint64_t& observation, std::string& error)
try
{
    m_NavigationSourceObservation.reset();
    if(!m_RuntimeWorld) { error="Navigation scene runtime is not initialized"; return false; }
    if(m_PcgPhysicsInstances) m_PcgPhysicsInstances->SynchronizeLifecycle();
    if(!m_NavigationSources) m_NavigationSources=std::make_unique<Vans::VansRuntimeNavigationSources>();
    std::vector<Vans::VansNavigationSourceRecord> environment;
    const auto* surfaces=m_RuntimeWorld->FindStorage<Vans::VansRuntimeNavigationSurfaceComponent>(Vans::VansRuntimeComponentType_NavigationSurface);
    const bool hasSurface=surfaces && !surfaces->Headers().empty();
    if(hasSurface && m_TerrainPhysicsNode && m_TerrainPhysicsNode->IsEnabled())
    {
        if(!m_NavigationTerrain) m_NavigationTerrain=std::make_unique<VansEngine::VansPhysicsHeightfieldSnapshot>();
        if(!m_TerrainPhysicsNode->CaptureCollisionSurface(static_cast<std::uint64_t>(settings.maximumConcurrentBuildBytes)/2,*m_NavigationTerrain,error))
        { return false; }
        const auto* terrainNode=dynamic_cast<const VansTerrainRenderNode*>(m_TerrainRenderNode);
        const auto* terrain=terrainNode?terrainNode->GetTerrain():nullptr;
        if(!terrain) { error="Navigation Terrain collision has no scene asset identity"; return false; }
        Vans::VansNavigationSourceRecord record;
        record.id="terrain/"+terrain->GetAssetGuid().ToString(); record.ownerId=record.id;
        record.kind=Vans::VansNavigationGeometryKind::Terrain;
        record.heightfield=m_NavigationTerrain->heightfield; record.worldTransform=m_NavigationTerrain->worldTransform;
        record.boundsMinimum=m_NavigationTerrain->boundsMinimum; record.boundsMaximum=m_NavigationTerrain->boundsMaximum;
        record.collisionLayer=m_NavigationTerrain->collisionLayer;
        environment.push_back(std::move(record));
    }
    else m_NavigationTerrain.reset();
    const auto meshes=[&](const std::string& guid,std::shared_ptr<const Vans::VansTriangleMeshData>& geometry,std::string& resolveError)
    {
        const auto* mesh=dynamic_cast<const VansMesh*>(FindMeshAsset(guid));
        if(!mesh) { resolveError="Included NavigationSource CPU Model is not loaded: "+guid; return false; }
        return mesh->CaptureTriangleMeshData(static_cast<std::uint64_t>(settings.maximumConcurrentBuildBytes)/2,geometry,resolveError);
    };
    if(!m_NavigationSources->Capture(*m_RuntimeWorld,settings,meshes,environment,snapshot,observation,error))
    { return false; }
    if(m_PcgPhysicsInstances) for(const auto& excluded:m_PcgPhysicsInstances->NoCollisionPrototype())
        snapshot.exclusions.push_back({excluded.id,Vans::VansNavigationGeometryKind::Pcg,excluded.instanceCount,"No collision prototype"});
    m_NavigationSourceObservation=observation;
    return true;
}
catch(const std::bad_alloc&)
{
    error="Scene navigation source capture allocation failed"; return false;
}
bool VansGraphics::VansScene::SynchronizeNavigation(std::string& error)
try
{
    if(!m_NavigationRuntime || !m_RuntimeWorld) { error="Navigation scene domains are not initialized"; return false; }
    const auto& settings=Vans::VansProjectManager::Get().GetProjectSettings().GetNavigationSettings();
    Vans::VansNavigationSourceSnapshot snapshot; std::uint64_t observation=0;
    if(!m_NavigationRuntime->Reconfigure(settings,error) || !CaptureNavigationSources(settings,snapshot,observation,error))
    { m_NavigationRuntime->WithdrawSources(); return false; }
    return m_NavigationRuntime->Synchronize(std::move(snapshot),observation,error);
}
catch(const std::bad_alloc&)
{
    if(m_NavigationRuntime) m_NavigationRuntime->WithdrawSources();
    m_NavigationSourceObservation.reset();
    error="Scene navigation synchronization allocation failed"; return false;
}
void VansGraphics::VansScene::UpdateNavigation(double deltaSeconds)
{
    if (m_NavigationRuntime) m_NavigationRuntime->World().Update(deltaSeconds);
}

void VansGraphics::VansScene::UpdateAI(double deltaSeconds)
{
	if (m_AIWorld)
		m_AIWorld->Update(deltaSeconds);
}

bool VansGraphics::VansScene::RunActionLateContinuation()
{
	return m_GameplayRuntime && m_GameplayRuntime->IsInitialized() &&
		m_GameplayRuntime->RunLateContinuation();
}

void VansGraphics::VansScene::UnloadScene(VansVKDevice* device)
{
    m_ParticleManager.WaitForUpdateAndSwap();
    VANS_ASSERT_MAIN_THREAD();
	m_SceneState = VansSceneState::Unloading;
    ClearPostProcessOverride();
    ResetRenderSourcePublication();
	m_GIVoxelSourceManager.Clear();
	++m_RenderSceneEpoch;
	m_ProjectRenderPasses.ResetForScene();
	m_TerrainInteraction = {};

	VANS_LOG("[VansScene] UnloadScene started");
	// Scene CPU 对象销毁前只发布稳定句柄 destroy；RT 不得接收即将悬空的 node 指针。
	for (const auto& [node, binding] : m_MainRenderProxyBindings)
	{
		(void)node;
		m_PendingRenderMutations.AddDestroy(binding.handle);
		if (!m_RenderProxyHandleAllocator.Release(binding.handle))
			VANS_LOG_ERROR("[VansScene] Failed to release render proxy handle during scene unload.");
	}
	m_MainRenderProxySources.clear();
	m_MainRenderProxyBindings.clear();
	m_MainRenderProxySourcesDirty = true;
	if (m_AIWorld)
		m_AIWorld->Shutdown();
	if (m_NavigationRuntime)
		m_NavigationRuntime->Shutdown();
	if (m_GameplayRuntime)
		m_GameplayRuntime->Shutdown();
	m_ImpactDecals.reset();
	m_CombatSurfaces.reset();
	if (m_TimelineRuntime)
		m_TimelineRuntime->Clear();
	if (m_VirtualCameraParameters)
		m_VirtualCameraParameters->Clear();
	if (m_RuntimeWorld)
		m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::SceneTeardown);
	ReleaseAudioSourceBindings();
	m_PcgPhysicsInstances.reset(); m_CommittedPcgCollisionPlan.reset();
	if (m_RuntimeWorld)
		m_RuntimeWorld->Clear();
	m_GameplayRuntime.reset();
	m_AIWorld.reset();
	m_NavigationRuntime.reset();
	m_NavigationSources.reset(); m_NavigationTerrain.reset(); m_NavigationSourceObservation.reset();
	m_NavigationSyncError.clear();
	if (m_CameraControlArbiter)
		m_CameraControlArbiter->Clear(m_Camera);

	VkDevice nativeDevice = device ? device->GetLogicDevice() : VK_NULL_HANDLE;
	if (device)
		device->WaitForDevice();
	if (device)
	{
		device->ReleaseSceneRenderResourcesAtIdle();
		m_RectLightRenderResources.ReleaseAtIdle();
	}
	m_CrowdDrawBatch.reset();
	m_CrowdRuntime.reset();
	ShutdownEnvironmentRendering();
	m_AudioEnvironmentReverbWetGain = 1.0f;
	VansEngine::VansAudioSystem::GetInstance().SetDefaultReverbWetGain(m_AudioEnvironmentReverbWetGain);
	if (nativeDevice != VK_NULL_HANDLE)
		m_ReflectionProbeSystem.Clear(nativeDevice);

	// ── 0. 清除编辑器选中状态 ─────────────────────────────────────────────
    VANS_UNLOAD_STEP(0, "Clear editor selection state");
	VANS_LOG("[VansScene] Step 0: editor selection cleared");

	// ── 1. 重置屏幕空间历史和帧资源绑定 ──
	// GTAO、HZB、SSR 和后处理资源已由 Vulkan 设备在 GPU 空闲后释放。
	VANS_UNLOAD_STEP(1, "Reset screen-space history and descriptor bindings");
	// DDGI region 资源重建后，标记渲染 Feature 的 descriptor set 需要重新写入
	if (device)
	{
		device->ResetFeatureDescriptorSets();
	}
	VANS_LOG("[VansScene] Step 1: screen-space history and descriptor bindings reset");

	// ── 2. 清理脚本对象（组件 Destroy 负责自身生命周期收尾）─────────────────
	VANS_UNLOAD_STEP(2, "Clear script objects and script modules");
    m_LodSelectionComponents.Clear();
	for (auto* obj : m_SceneObjects)
	{
		delete obj;
	}
	m_SceneObjects.clear();
	++m_SceneObjectCollectionGeneration;
	VANS_LOG("[VansScene] Step 2a: SceneObjects released");
    m_ParticleManager.Shutdown();
    m_ParticleSources.clear();

	// ScriptContext 中的 tracked modules 也一并清理。
	if (VansScriptContext::GetInstance())
	{
		VansScriptContext::GetInstance()->ClearTrackedModules();
	}
	VANS_LOG("[VansScene] Step 2b: script modules and particles cleared");

	// ── 3-5. 清理物理节点 / 载具 / 布料（需要持有物理线程锁）─────────────
	// 物理模拟在独立线程运行，必须先获得 SimulationMutex 再操作 PxScene。
    VANS_UNLOAD_STEP("3-5", "Clear physics, vehicle, cloth and character controller nodes");
	{
		auto& physicsSystem = VansEngine::VansPhysicsSystem::GetInstance();
		std::lock_guard<std::mutex> simLock(physicsSystem.GetSimulationMutex());

        // ── 2c. 清理布娃娃系统（直接持有 PxD6Joint / PxRigidDynamic）──────
        VansEngine::VansRagdollSystem::GetInstance().ShutdownLocked();
        VANS_LOG("[VansScene] Step 2c: Ragdoll 绯荤粺宸叉竻鐞?(鎸侀攣)");

		// ── 3. 清理物理节点（析构函数会从 PxScene 移除 actor）─────────
		for (auto* physicsNode : m_PhysicsNodes)
		{
			if (physicsNode)
			{
				physicsNode->ShutdownLocked();
				delete physicsNode;
			}
		}
		m_PhysicsNodes.clear();
		VANS_LOG("[VansScene] Step 3: 鐗╃悊鑺傜偣宸叉竻鐞?(鎸侀攣)");

        // ── 3b. 清理地形高度场碰撞 ─────────────────────────────────────
        if (m_TerrainPhysicsNode)
        {
            delete m_TerrainPhysicsNode;
            m_TerrainPhysicsNode = nullptr;
        }
        VANS_LOG("[VansScene] Step 3b: terrain physics nodes cleared under lock");

		// ── 4. 清理载具 ──────────────────────────────────────────────────
		if (m_Vehicle)
		{
			delete m_Vehicle;
			m_Vehicle = nullptr;
		}
            VANS_LOG("[VansScene] Step 4: vehicles cleared");

		// ── 5b. 清理角色控制器节点 ──────────────────────────────────────
		for (auto* cctNode : m_CharControllerNodes)
		{
			if (cctNode)
			{
				cctNode->Release();
				delete cctNode;
			}
		}
		m_CharControllerNodes.clear();
		m_DeferredCharacterAnimations.clear();
		m_CharacterMovementResults.clear();
		VANS_LOG("[VansScene] Step 5b: 瑙掕壊鎺у埗鍣ㄨ妭鐐瑰凡娓呯悊");
	} // 释放 SimulationMutex

    VANS_UNLOAD_STEP("5b", "娓呯悊甯冩枡 staging buffer");
    ClearCloth();

	// ── 6. 清理 transform 父子系统 ───────────────────────────────────────
    VANS_UNLOAD_STEP(6, "娓呯悊 transform 鐖跺瓙绯荤粺");
	m_TransformGraph.Clear();
	m_SkeletonAnchorRegistry.Clear();
        VANS_LOG("[VansScene] Step 6: transform parent system cleared");

	// ── 7. 清理植被系统 ─────────────────────────────────────────────────
    VANS_UNLOAD_STEP(7, "娓呯悊妞嶈绯荤粺");
	m_VegetationCollection.reset();
	m_SplineField.reset();
	m_SplineFieldResources.reset();
	m_PendingSplineField.reset();
	m_SplineAssetGuid = {};
	m_PendingVegetationUpdates.clear();
        VANS_LOG("[VansScene] Step 7: vegetation system cleared");

	// ── 8. 清理所有渲染节点（必须在动画节点之前，因为渲染节点的 descriptor
	//       set 引用了动画节点的 bone buffer，需要在 buffer 销毁前释放 set）
    VANS_UNLOAD_STEP(8, "Clear render nodes");
	auto deleteRenderNode = [](VansRenderNode* node) {
		if (node) delete node;
	};

	for (auto* node : m_OpaqueRenderNodes)
		deleteRenderNode(node);
	m_OpaqueRenderNodes.clear();
	m_SplineSurfaces.clear();

	for (auto* node : m_HairRenderNodes)
		deleteRenderNode(node);
	m_HairRenderNodes.clear();

	for (auto* node : m_ForwardOpaquePreAtmosphereRenderNodes)
		deleteRenderNode(node);
	m_ForwardOpaquePreAtmosphereRenderNodes.clear();

	for (auto* node : m_TransParentRenderNodes)
		deleteRenderNode(node);
	m_TransParentRenderNodes.clear();

	for (auto* node : m_PostProcessRenderNodes)
		deleteRenderNode(node);
	m_PostProcessRenderNodes.clear();


	// 贴花节点清理
	for (auto* node : m_DecalRenderNodes)
		deleteRenderNode(node);
	m_DecalRenderNodes.clear();

	m_ParticleRenderSystem.Shutdown();
	m_ParticleRenderAssets.clear();

	deleteRenderNode(m_DeferredNode);
	m_DeferredNode = nullptr;

	deleteRenderNode(m_TerrainRenderNode);
	m_TerrainRenderNode = nullptr;

	deleteRenderNode(m_WaterRenderNode);
	m_WaterRenderNode = nullptr;
	m_WaterMaterial   = nullptr; // Material ownership is released with the scene material registry.

	// 释放水面系统（VansWaterSystem 管理 Wave/GBuf/Compute/Composite GPU 资源）
	if (m_WaterSystem)
	{
		m_WaterSystem->Shutdown();
		delete m_WaterSystem;
		m_WaterSystem = nullptr;
	}
	m_HasWater = false;

	// VegetationRenderNode 未被列表持有，需单独 delete
	deleteRenderNode(m_VegetationRenderNode);
	m_VegetationRenderNode = nullptr;
        VANS_LOG("[VansScene] Step 8: render nodes cleared");

	// ── 9. RenderCore 先清理 GPU binding，再销毁拥有 Controller 的 CPU Node。─
	VANS_UNLOAD_STEP(9, "Clear animation GPU bindings and nodes");
	m_ExternallyDrivenAnimationNodes.clear();
    m_HairPhysics.clear();
    m_HairPoseNodes.clear();
	m_AnimationRenderBindings.clear();
	for (auto* animNode : m_AnimationNodes)
	{
		delete animNode;
	}
	m_AnimationNodes.clear();
	m_AnimationEvaluationPlan = {};
	m_AnimationDependencyInputs.clear();
	VANS_LOG("[VansScene] Step 9: animation nodes cleared");

	// ── 10. 清理 Multi-mesh 分组 ────────────────────────────────────────
	VANS_UNLOAD_STEP(10, "Clear multi-mesh groups and submesh lookup entries");
	VANS_LOG("[VansScene] Step 10: clearing multi-mesh groups (count=" << m_MultiMeshGroups.size() << ")");
	for (auto& [groupName, group] : m_MultiMeshGroups)
	{
		if (group.ownsSharedTransform)
			Vans::VansTransformStore::Release(group.sharedTransformID);
	}
	m_MultiMeshGroups.clear();

    // 子网格对象本身由父级 multi-mesh 的 m_SubMeshes 拥有，此处仅清除非拥有查找列表，
    // 防止下次 ExpandMultiMeshToRenderNodes 时产生重复。
    m_AssetRegistry.ClearSceneSubMeshes();

        VANS_LOG("[VansScene] Step 10: multi-mesh groups cleared");

	// ── 11. 清理材质（场景级，指针由 Scene 拥有）───────────────────────
    VANS_UNLOAD_STEP(11, "Clear scene materials");
	VANS_LOG("[VansScene] Step 11: clearing materials (count=" << m_AssetRegistry.GetMaterials().size() << ")");
	for (size_t i = 0; i < m_AssetRegistry.GetMaterials().size(); ++i)
	{
		auto* mat = m_AssetRegistry.GetMaterials()[i];
		if (mat)
		{
			auto* realMat = static_cast<VansMaterial*>(mat);
			VANS_LOG("[VansScene] Step 11: 鍒犻櫎鏉愯川 [" << i << "] type=" << realMat->m_MaterialType << " name=" << mat->m_AssetName);
			delete mat;
		}
	}
	m_AssetRegistry.ClearMaterials();
	m_NodeMaterials.clear();
	ClearSceneAssetLookup();
	VANS_LOG("[VansScene] Step 10-11: Multi-mesh 鍜屾潗璐ㄥ凡娓呯悊");

	// ── 12. 清理全局 PBR 数据和 descriptor ──────────────────────────────
    VANS_UNLOAD_STEP(12, "娓呯悊鍏ㄥ眬 PBR 鏁版嵁鍜?descriptor");
	m_SkyLighting.Destroy(nativeDevice);
	m_MaterialManager.ClearScenePBRData(nativeDevice);

	// ── 13. 清理 Main-owned 灯光输入；backend 通过 scene epoch 重置阴影状态 ──
	VANS_UNLOAD_STEP(13, "娓呯悊鐏厜 CPU 鏁版嵁");
	m_LightManager.ClearLights();

	// IES profile GPU 纹理数组（sampler2DArray，binding=16）
	m_IESProfileManager.DestroyGPUResources(nativeDevice);
	m_IESProfileManager.ClearProfiles();
        VANS_LOG("[VansScene] Step 12-13: PBR and light GPU resources cleared");

	// ── 14. 清理 Ray Tracing TLAS 资源 ─────────────────────────────────
    VANS_UNLOAD_STEP(14, "娓呯悊 Ray Tracing TLAS/BLAS 鍦烘櫙璧勬簮");
	if (device)
	{
		device->GetRayTracingContext().CleanupSceneResources(nativeDevice);
	}

    ReleaseRayTracingAS();

	// 释放项目级 mesh 及其拥有的子网格 BLAS。multi-mesh 子网格与普通网格
	// 一样可被 TLAS 实例化，因此生命周期必须在这里统一收口。
	for (const auto& meshAsset : m_AssetRegistry.GetMeshes())
	{
		VansMesh* mesh = static_cast<VansMesh*>(meshAsset);
		if (device && mesh->m_SupportRayTracing)
		{
			mesh->DestroyBLAS(*device);
		}
		for (VansMesh* subMesh : mesh->m_SubMeshes)
		{
			if (device && subMesh && subMesh->m_SupportRayTracing)
				subMesh->DestroyBLAS(*device);
		}
	}
        VANS_LOG("[VansScene] Step 14: RT/TLAS resources cleared");

	// ── 15. 清理 Instance Transform Buffer ──────────────────────────────
	VANS_UNLOAD_STEP(15, "Clear instance-transform buffers and descriptors");
	for (VansVKBuffer& buffer : m_InstanceTransformDataBuffers)
		buffer.DestroyVulkanBuffer(nativeDevice);

	// ── 重置 Transform Slot Allocator（必须在 DestroyVulkanBuffer 之后、下次 Prepare 之前）──
	m_TransformSlotAllocator.Reset();

	// 释放 Transform Data descriptor set 和 layout
	auto descMgr = VansVKDescriptorManager::GetInstance();
	descMgr->DestroyDescriptorSet(m_GlobalTransformDataDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_GlobalTransformDataSetLayout);

	// ── 16. 清理 Global / Object / Animation / Empty Descriptor Sets ─────
	ResetTerrainRvtDecals();
    VANS_UNLOAD_STEP(16, "娓呯悊 Global/Object/Animation/Empty descriptor sets");
	if (!m_GlobalDescriptorSets.empty())
	{
		descMgr->DestroyDescriptorSet(m_GlobalDescriptorSets);
		m_GlobalDescriptorSets.clear();
		m_GlobalDescriptorSet = VK_NULL_HANDLE;
	}
	descMgr->ReleaseDescriptorSetLayout(m_GlobalDescriptorSetLayout);

	if (!m_ObjectDescriptorSets.empty())
	{
		descMgr->DestroyDescriptorSet(m_ObjectDescriptorSets);
		m_ObjectDescriptorSets.clear();
		m_ObjectDescriptorSet = VK_NULL_HANDLE;
	}
	descMgr->ReleaseDescriptorSetLayout(m_ObjectDescriptorSetLayout);

	if (m_VertexDeformationDescriptorSet != VK_NULL_HANDLE)
	{
		std::vector<VkDescriptorSet> tmp = { m_VertexDeformationDescriptorSet };
		descMgr->DestroyDescriptorSet(tmp);
		m_VertexDeformationDescriptorSet = VK_NULL_HANDLE;
	}
	descMgr->ReleaseDescriptorSetLayout(m_VertexDeformationDescriptorSetLayout);

	if (m_EmptyPassDescriptorSet != VK_NULL_HANDLE)
	{
		std::vector<VkDescriptorSet> tmp = { m_EmptyPassDescriptorSet };
		descMgr->DestroyDescriptorSet(tmp);
		m_EmptyPassDescriptorSet = VK_NULL_HANDLE;
	}
	descMgr->ReleaseDescriptorSetLayout(m_EmptyPassLayout);

	descMgr->DestroyDescriptorSet(m_DecalPassDescriptorSets);
	descMgr->ReleaseDescriptorSetLayout(m_DecalPassLayout);
	m_DecalPassDescriptorsDirty.fill(true);
	m_DecalPassImages = {};

	// ── 17. 清理 Dummy Bone Buffer ──────────────────────────────────────
    VANS_UNLOAD_STEP(17, "娓呯悊 Dummy Bone Buffer");
	m_DummyBoneIDBuffer.DestroyVulkanBuffer(nativeDevice);
	m_DummyBoneBuffer.DestroyVulkanBuffer(nativeDevice);
	m_DummyWeightBuffer.DestroyVulkanBuffer(nativeDevice);
	for (VansVKBuffer& buffer : m_SurfaceWeatherFrameBuffers)
		if (buffer.GetNativeBuffer() != VK_NULL_HANDLE)
			buffer.DestroyVulkanBuffer(nativeDevice);
	m_RainRuntime.Configure({});
	m_WindRuntime = Vans::VansWindRuntime{};
    m_TreeWindRuntime = VansTreeWindRuntime{};

	// ── 18. 暂停视频播放（视频为项目级资源，GPU 纹理保留，切换场景 Play 时复用）────────
    VANS_UNLOAD_STEP(18, "Pause project videos");
	m_VideoManager.PauseAll();

	// ── 19. 停止所有音频播放（音频为项目级资源，不释放已解码数据）────────
    VANS_UNLOAD_STEP(19, "Stop project audio");
	m_AudioManager.StopAll();
    m_SceneProjectGeneration = 0;
    m_SceneProjectRepository = nullptr;
    m_SceneState = VansSceneState::Empty;
    m_WorldShadowShader=nullptr;m_TreeWorldShadowShader=nullptr;m_TerrainWorldShadowShader=nullptr;

	VANS_LOG("[VansScene] Scene unloaded");
}

void VansGraphics::VansScene::UnloadProjectResources(VansVKDevice* device)
{
    VANS_ASSERT_MAIN_THREAD();
    // 项目关闭释放 CPU 缓存持有的几何/地形/模板租约，普通场景重载不清理。
    if (device) device->GetRayTracingContext().SetFixedWorldLayoutReuse(false);
    m_ProjectRenderPasses.Clear();
	// GPU/RenderThread barrier 由上层场景切换或关闭编排统一建立。Scene 只负责
	// 项目资源所有权释放，不能绕过 VansRenderSystem 再制造 device-wide stall。
    if (device)
        device->ClearTextureStreamingAtIdle();

    ReleaseAudioSourceBindings();
    m_VideoManager.Clear();
    m_AudioManager.Clear();

    m_WorldShadowShader=nullptr;m_TreeWorldShadowShader=nullptr;m_TerrainWorldShadowShader=nullptr;
    VansShaderManager::Get().ReleaseProjectShaderProgramsAtIdle();

    for (auto* texture : m_AssetRegistry.GetTextures())
    {
        delete texture;
    }
    m_AssetRegistry.ClearTextures();

    // Parent multi-mesh assets own their submeshes. The scene submesh list is a
    // non-owning lookup list and must be cleared before deleting project meshes.
    m_AssetRegistry.ClearSceneSubMeshes();
    for (auto* mesh : m_AssetRegistry.GetMeshes())
    {
        delete mesh;
    }
    m_AssetRegistry.ClearMeshes();

	m_AssetRegistry.ClearProjectMeshAliases();
    RebuildAssetLookup();
    m_ProjectMaterialGuids.clear();
    m_ResourcesLoaded = false;
	m_UsingPackagedProjectAssets = false;
    VANS_LOG("[VansScene] Project resources unloaded");
}

void VansGraphics::VansScene::QueueTerrainRegionUpload(VansRenderTerrainRegionUpload upload)
{
	VANS_ASSERT_MAIN_THREAD();
	if (upload.assetGuid.empty() || upload.width == 0 || upload.height == 0 || upload.bytes.empty())
		return;
	m_PendingTerrainUploads.push_back(std::move(upload));
}

void VansGraphics::VansScene::CollectGIVoxelSources(std::vector<GIVoxelSource>& sources)
{
    // 场景聚合来源；体素构建器只消费通用输入，后续来源在此扩展。
    if (m_VegetationCollection) m_VegetationCollection->CollectGIVoxelSources(*this, sources);
}

void VansGraphics::VansScene::SetVegetationCollection(std::unique_ptr<VansVegetationCollection> collection)
{
	m_VegetationCollection = std::move(collection);
}
void VansGraphics::VansScene::SetCommittedPcgCollisionPlan(Vans::VansPcgCollisionPlan plan)
{
    m_CommittedPcgCollisionPlan=std::make_unique<Vans::VansPcgCollisionPlan>(std::move(plan));
}
bool VansGraphics::VansScene::InitializePcgPhysics(std::string& error)
{
    if(m_PcgPhysicsInstances || !m_CommittedPcgCollisionPlan) { error.clear(); return true; }
    if(!m_RuntimeWorld) { error="Committed PCG Physics requires Scene runtime ownership"; return false; }
    const auto meshes=[&](const Vans::VansAssetGuid& guid,std::shared_ptr<const Vans::VansTriangleMeshData>& data,std::string& detail)
    {
        const auto* mesh=dynamic_cast<const VansMesh*>(FindMeshAsset(guid.ToString()));
        if(!mesh) { detail="Committed PCG collision CPU Model is not loaded: "+guid.ToString(); return false; }
        return mesh->CaptureTriangleMeshData(Vans::MaximumPcgCollisionWorkingBytes/4,data,detail);
    };
    if(!Vans::VansPcgPhysicsInstances::Create(*m_RuntimeWorld,*m_CommittedPcgCollisionPlan,
        meshes,m_PcgPhysicsInstances,error)) return false;
    m_CommittedPcgCollisionPlan.reset(); return true;
}

void VansGraphics::VansScene::QueueVegetationUpdate(std::shared_ptr<const Vans::VansPcgBatchUpdate> update)
{
	VANS_ASSERT_MAIN_THREAD();
	if (update && update->replaceAll) m_PendingVegetationUpdates.clear();
	if (update) m_PendingVegetationUpdates.push_back(std::move(update));
}
void VansGraphics::VansScene::DiscardPendingVegetationUpdates()
{
	VANS_ASSERT_MAIN_THREAD();
	m_PendingVegetationUpdates.clear();
}

// ============================================================
// SyncLightTransforms — 将 ScriptObject 的 Transform 同步到灯光数据
// 每帧在方向光值准备前调用。
// 约定：Transform 旋转 ZYX 顺序。方向光保持原有约定；SpotLight 的 GPU
//        m_Direction 存储“受光点指向灯”的方向，实际光线沿对象本地 -Z 传播。
// ============================================================
std::vector<uint32_t> VansGraphics::VansScene::CollectReflectionBakeLightSlots() const
{
    std::vector<uint32_t> slots;
    if (!m_RuntimeWorld) return slots;
    const auto& world = *m_RuntimeWorld;
    const auto enabled = [&](Vans::VansEntityHandle entity, uint16_t type)
    {
        return world.IsComponentEffectivelyEnabled(world.FindComponentOwnedBy(entity, type));
    };
    for (const auto entity : world.CollectComponentOwners<Vans::VansRuntimeLightComponent>(
        {Vans::VansRuntimeComponentType_PointLight, Vans::VansRuntimeComponentType_SpotLight,
         Vans::VansRuntimeComponentType_RectLight}))
    {
        bool moves = false;
        for (auto ancestor = entity; const auto* record = world.Entities().Get(ancestor); ancestor = record->parent)
        {
            const auto physics = world.FindComponentOwnedBy(ancestor, Vans::VansRuntimeComponentType_Physics);
            const auto* body = world.IsComponentEffectivelyEnabled(physics) ?
                GetRuntimeComponentPayload<Vans::VansRuntimePhysicsComponent>(
                    world, physics, Vans::VansRuntimeComponentType_Physics) : nullptr;
            if ((body && body->physicsNode && body->physicsNode->GetProperties().bodyType != VansEngine::PhysicsBodyType::Static) ||
                enabled(ancestor, Vans::VansRuntimeComponentType_Animation) ||
                enabled(ancestor, Vans::VansRuntimeComponentType_Ragdoll) ||
                enabled(ancestor, Vans::VansRuntimeComponentType_CharacterController) ||
                enabled(ancestor, Vans::VansRuntimeComponentType_Vehicle))
            {
                moves = true;
                break;
            }
        }
        if (moves) continue;
        for (auto component : world.CollectComponentsOwnedBy(entity))
        {
            const bool point = component.typeId == Vans::VansRuntimeComponentType_PointLight;
            const bool rect = component.typeId == Vans::VansRuntimeComponentType_RectLight;
            if ((!point && !rect && component.typeId != Vans::VansRuntimeComponentType_SpotLight) ||
                !world.IsComponentEffectivelyEnabled(component)) continue;
            const auto* light = GetRuntimeComponentPayload<Vans::VansRuntimeLightComponent>(
                world, component, component.typeId);
            if (!light || light->lightManager != &m_LightManager || light->lightIndex < 0 ||
                uint32_t(light->lightIndex) >= (point ? VANS_MAX_POINT_LIGHTS : rect ? VANS_MAX_RECT_LIGHTS : VANS_MAX_SPOT_LIGHTS))
                continue;
            slots.push_back((point ? LIGHT_COOKIE_POINT_OFFSET : rect ? LIGHT_COOKIE_RECT_OFFSET : LIGHT_COOKIE_SPOT_OFFSET) + light->lightIndex);
        }
    }
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    return slots;
}

void VansGraphics::VansScene::SyncLightTransforms()
{
    if (!m_RuntimeWorld)
        return;

    // 灯光 payload 与 owner 已在各 typed storage 中逐项对齐；禁用组件仍按原行为同步。
    for (const auto type : { Vans::VansRuntimeComponentType_DirectionalLight, Vans::VansRuntimeComponentType_PointLight,
        Vans::VansRuntimeComponentType_SpotLight, Vans::VansRuntimeComponentType_RectLight })
    {
        const auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeLightComponent>(type);
        if (!storage)
            continue;
        const auto& headers = storage->Headers();
        const auto& runtimeLights = storage->DenseData();
        for (std::size_t index = 0; index < runtimeLights.size(); ++index)
        {
            const auto entity = headers[index].owner;
            if (!m_RuntimeWorld->IsAlive(entity))
                continue;
            const std::uint32_t transformId = ResolveRuntimeEntityTransformId(*m_RuntimeWorld, entity);
            if (!Vans::VansTransformStore::IsAllocated(transformId))
                continue;
            const auto& t = Vans::VansTransformStore::Read(transformId);
            const auto* runtimeLight = &runtimeLights[index];
            if (!runtimeLight->lightManager || runtimeLight->lightIndex < 0)
                continue;

            glm::mat4 cookieWorld = glm::translate(glm::mat4(1.0f), t.m_Position);
            cookieWorld = glm::rotate(cookieWorld, glm::radians(t.m_Rotation.z), glm::vec3(0,0,1));
            cookieWorld = glm::rotate(cookieWorld, glm::radians(t.m_Rotation.y), glm::vec3(0,1,0));
            cookieWorld = glm::rotate(cookieWorld, glm::radians(t.m_Rotation.x), glm::vec3(1,0,0));
            const unsigned cookieKind = static_cast<unsigned>(runtimeLight->kind);
            if (VansLightCookieOffset(cookieKind) + runtimeLight->lightIndex < VANS_LIGHT_COOKIE_COUNT)
                runtimeLight->lightManager->SetCookieTransform(cookieKind, runtimeLight->lightIndex, cookieWorld);

            if (type == Vans::VansRuntimeComponentType_DirectionalLight)
            {
                auto& lights = runtimeLight->lightManager->GetDirectionLights();
                if (runtimeLight->lightIndex >= (int)lights.size())
                    continue;
                glm::mat4 rotMat = glm::mat4(1.0f);
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.z), glm::vec3(0.0f, 0.0f, 1.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.y), glm::vec3(0.0f, 1.0f, 0.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.x), glm::vec3(1.0f, 0.0f, 0.0f));
                glm::vec3 forward = glm::normalize(glm::vec3(rotMat[2]));
                // m_Direction = 朝向光源方向（与光线传播方向相反）
                lights[runtimeLight->lightIndex].m_Direction = -forward;
                continue;
            }

            if (type == Vans::VansRuntimeComponentType_PointLight)
            {
                auto& lights = runtimeLight->lightManager->GetPointLights();
                if (runtimeLight->lightIndex < (int)lights.size())
                    lights[runtimeLight->lightIndex].m_Position = t.m_Position;
                continue;
            }

            if (type == Vans::VansRuntimeComponentType_SpotLight)
            {
                auto& lights = runtimeLight->lightManager->GetSpotLight();
                if (runtimeLight->lightIndex >= (int)lights.size())
                    continue;
                lights[runtimeLight->lightIndex].m_Position = t.m_Position;

                glm::mat4 rotMat = glm::mat4(1.0f);
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.z), glm::vec3(0.0f, 0.0f, 1.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.y), glm::vec3(0.0f, 1.0f, 0.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.x), glm::vec3(1.0f, 0.0f, 0.0f));
                // 聚光灯 shader 使用“受光点指向灯”的方向做比较。
                // Unity 中的聚光灯沿本地 -Z 发光，因此本地 +Z 是 GPU 侧用于
                // 光照、阴影、体积雾和 IES 的锥体轴方向。
                glm::vec3 towardLight = glm::normalize(glm::vec3(rotMat[2]));
                lights[runtimeLight->lightIndex].m_Direction = towardLight;
                continue;
            }

            if (type == Vans::VansRuntimeComponentType_RectLight)
            {
                auto& lights = runtimeLight->lightManager->GetRectLights();
                if (runtimeLight->lightIndex >= (int)lights.size())
                    continue;
                glm::mat4 rotMat = glm::mat4(1.0f);
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.z), glm::vec3(0.0f, 0.0f, 1.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.y), glm::vec3(0.0f, 1.0f, 0.0f));
                rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.x), glm::vec3(1.0f, 0.0f, 0.0f));
                glm::vec3 right   = glm::normalize(glm::vec3(rotMat[0]));   // local +X
                glm::vec3 up      = glm::normalize(glm::vec3(rotMat[1]));   // local +Y
                glm::vec3 forward = glm::normalize(glm::vec3(rotMat[2]));   // local +Z
                lights[runtimeLight->lightIndex].m_Position = t.m_Position;
                lights[runtimeLight->lightIndex].m_Right    = right;
                lights[runtimeLight->lightIndex].m_Up       = up;
                lights[runtimeLight->lightIndex].m_Normal   = forward;
                lights[runtimeLight->lightIndex].m_WorldScale = glm::abs(glm::vec2(t.m_Scale));
            }
        }
    }
}

// ============================================================
// UpdateAudioComponents — Scene 组合层采集 RuntimeWorld、Transform 与 Physics
// 事实，并把 AudioCore 已拥有的 Voice、Bus、虚拟化、遮挡与方向性策略应用到
// 运行时音频组件。需要在 ResolveParentChildTransforms 之后、TickAll 之前调用。
// ============================================================
void VansGraphics::VansScene::UpdateAudioComponents(float deltaTime)
{
    if (!m_Camera || !m_RuntimeWorld)
        return;

    auto* audioStorage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAudioComponent>(
        Vans::VansRuntimeComponentType_Audio);
    if (!audioStorage)
        return;

    struct RuntimeAudioEntry
    {
        Vans::VansEntityHandle entity;
        Vans::VansComponentHandle component;
        Vans::VansRuntimeAudioComponent* audio = nullptr;
        std::uint32_t transformId = UINT32_MAX;
    };

    std::vector<RuntimeAudioEntry> audioEntries;
    audioEntries.reserve(audioStorage->Size());
    std::vector<Vans::VansComponentHandle> audioComponents;
    for (Vans::VansEntityHandle entity : m_RuntimeWorld->CollectComponentOwners<Vans::VansRuntimeAudioComponent>(
        { Vans::VansRuntimeComponentType_Audio }))
    {
        const std::uint32_t transformId = ResolveRuntimeEntityTransformId(*m_RuntimeWorld, entity);
        audioComponents.clear();
        audioStorage->CollectOwnedBy(entity, audioComponents);
        for (Vans::VansComponentHandle component : audioComponents)
        {
            auto* audio = audioStorage->Get(component);
            if (!audio || !audio->sourceBinding || !audio->sourceBinding->IsBound())
                continue;
            audioEntries.push_back(RuntimeAudioEntry{ entity, component, audio, transformId });
        }
    }

    const glm::vec4 camPos = m_Camera->GetPosition();
    const glm::vec3 listener(camPos.x, camPos.y, camPos.z);
    const bool canComputeVelocity = deltaTime > 0.0001f;
    const glm::vec3 listenerVelocity =
        canComputeVelocity && m_AudioHasLastListenerPosition
        ? (listener - glm::vec3(
            m_AudioLastListenerX,
            m_AudioLastListenerY,
            m_AudioLastListenerZ)) / deltaTime
        : glm::vec3(0.0f);
    m_AudioHasLastListenerPosition = true;
    m_AudioLastListenerX = listener.x;
    m_AudioLastListenerY = listener.y;
    m_AudioLastListenerZ = listener.z;
    bool anyDopplerEnabled = false;
    std::vector<AudioOcclusionQueryTarget> occlusionTargets;
    int queryBudget = 0;
    std::vector<VansEngine::AudioVoiceCandidate> voiceCandidates;

    for (const RuntimeAudioEntry& entry : audioEntries)
    {
        auto* source = entry.audio->sourceBinding->GetVoice();
        if (!source)
            continue;

        glm::vec3 sourcePosition = listener;
        if (entry.transformId != UINT32_MAX)
        {
            const auto& t = Vans::VansTransformStore::Read(entry.transformId);
            sourcePosition = t.m_Position;
        }
        const float dx = sourcePosition.x - listener.x;
        const float dy = sourcePosition.y - listener.y;
        const float dz = sourcePosition.z - listener.z;

        VansEngine::AudioVoiceCandidate candidate;
        candidate.stableIndex = voiceCandidates.size();
        candidate.bound = source->IsBound();
        candidate.objectActive = m_RuntimeWorld->Entities().IsHierarchyActive(entry.entity);
        candidate.componentEnabled = m_RuntimeWorld->IsComponentSelfEnabled(entry.component);
        candidate.playing = source->IsPlaying();
        candidate.spatial = source->GetSpatial();
        candidate.listenerDistance = std::sqrt(dx * dx + dy * dy + dz * dz);
        candidate.maxDistance = source->GetMaxDistance();
        candidate.effectiveGain =
            source->GetVolume() *
            m_AudioManager.GetFrameBusGain(*source);

        voiceCandidates.push_back(candidate);
    }

    const VansEngine::AudioVoiceSelection voiceSelection =
        VansEngine::SelectAudioVoices(voiceCandidates, m_AudioVoiceBudgetSettings);
    for (std::size_t i = 0; i < audioEntries.size(); ++i)
    {
        auto* source = audioEntries[i].audio->sourceBinding->GetVoice();
        if (!source)
            continue;
        const bool activeVoice = i < voiceSelection.active.size() && voiceSelection.active[i];
        const VansEngine::AudioVoiceCandidate& candidate = voiceCandidates[i];
        const bool virtualized = candidate.playing &&
            (!candidate.objectActive || !candidate.componentEnabled || !activeVoice);
        const bool hardwareActiveBefore = source->IsHardwareVoiceActive();
        source->SetVirtualizationGain(virtualized ? 0.0f : 1.0f);
        m_AudioManager.RecordVoiceLeaseTransition(
            hardwareActiveBefore,
            source->IsHardwareVoiceActive());
        if (candidate.playing && candidate.objectActive && candidate.componentEnabled && activeVoice)
            m_AudioManager.SubmitSelectedDuckingVoice(*source);
    }

    for (RuntimeAudioEntry& entry : audioEntries)
    {
        auto* audio = entry.audio;
        auto* source = audio->sourceBinding->GetVoice();
        if (!source || !source->IsBound())
            continue;

        m_AudioManager.ApplyVoiceMix(*source);
        source->Tick();
        if (!source->GetSpatial())
        {
            source->SetVelocity(0.0f, 0.0f, 0.0f);
            audio->hasLastAudioPosition = false;
            continue;
        }
        if (entry.transformId == UINT32_MAX)
            continue;

        const auto& t = Vans::VansTransformStore::Read(entry.transformId);
        source->SetPosition(t.m_Position.x, t.m_Position.y, t.m_Position.z);
        source->UpdateDistanceGain(camPos.x, camPos.y, camPos.z);

        const glm::vec3 sourcePosition = t.m_Position;
        glm::vec3 sourceVelocity(0.0f);
        if (audio->dopplerEnabled && canComputeVelocity && audio->hasLastAudioPosition)
        {
            sourceVelocity = (sourcePosition - glm::vec3(
                audio->lastAudioPositionX,
                audio->lastAudioPositionY,
                audio->lastAudioPositionZ)) / deltaTime;
            anyDopplerEnabled = true;
        }
        audio->hasLastAudioPosition = true;
        audio->lastAudioPositionX = sourcePosition.x;
        audio->lastAudioPositionY = sourcePosition.y;
        audio->lastAudioPositionZ = sourcePosition.z;
        source->SetVelocity(sourceVelocity.x, sourceVelocity.y, sourceVelocity.z);

        audio->coneSettings.Normalize();
        if (audio->coneSettings.enabled)
        {
            glm::mat4 rotMat = glm::mat4(1.0f);
            rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.z), glm::vec3(0.0f, 0.0f, 1.0f));
            rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.y), glm::vec3(0.0f, 1.0f, 0.0f));
            rotMat = glm::rotate(rotMat, glm::radians(t.m_Rotation.x), glm::vec3(1.0f, 0.0f, 0.0f));
            const glm::vec3 forward = glm::normalize(glm::vec3(rotMat[2]));
            source->SetDirection(forward.x, forward.y, forward.z);
        }
        source->SetCone(audio->coneSettings);

        audio->occlusionSettings.Normalize();
        if (!audio->occlusionSettings.enabled)
        {
            audio->occlusionState = VansEngine::AudioOcclusionState{};
            source->SetOcclusion(1.0f, 1.0f);
            continue;
        }

        const float distance = glm::length(sourcePosition - listener);
        if (distance > audio->occlusionSettings.maxQueryDistance || distance <= 0.001f)
        {
            audio->occlusionState.lastBlocked = false;
            audio->occlusionState.queryTimer = 0.0f;
            audio->occlusionState = VansEngine::UpdateAudioOcclusionState(
                audio->occlusionState,
                audio->occlusionSettings,
                false,
                deltaTime);
            source->SetOcclusion(
                audio->occlusionState.gain,
                audio->occlusionState.highFrequencyGain);
            continue;
        }

        audio->occlusionState.queryTimer += std::max(deltaTime, 0.0f);
        queryBudget = std::max(queryBudget, audio->occlusionSettings.maxQueriesPerFrame);
        occlusionTargets.push_back(AudioOcclusionQueryTarget{
            entry.component,
            sourcePosition,
            distance,
            entry.transformId });
    }

    if (!occlusionTargets.empty() && queryBudget > 0)
    {
        const std::size_t targetCount = occlusionTargets.size();
        m_AudioOcclusionQueryCursor %= targetCount;
        std::size_t nextCursor = m_AudioOcclusionQueryCursor;

        if (VansEngine::VansPhysicsQuery::IsAvailable())
        {
            std::vector<std::size_t> queriedTargets;
            std::vector<VansEngine::VansPhysicsShapeCastRequest> requests;
            for (std::size_t visited = 0; visited < targetCount && queryBudget > 0; ++visited)
            {
                const std::size_t index = (m_AudioOcclusionQueryCursor + visited) % targetCount;
                AudioOcclusionQueryTarget& target = occlusionTargets[index];
                auto* audio = audioStorage->Get(target.component);
                if (!audio)
                    continue;

                auto& state = audio->occlusionState;
                const auto& settings = audio->occlusionSettings;
                if (state.queryTimer < settings.queryIntervalSeconds)
                    continue;

                state.queryTimer = 0.0f;
                --queryBudget;
                nextCursor = (index + 1) % targetCount;

                const glm::vec3 directionVector = target.sourcePosition - listener;
                const float directionLength = glm::length(directionVector);
                if (directionLength <= 0.001f)
                {
                    state.lastBlocked = false;
                    continue;
                }

                VansEngine::VansPhysicsShapeCastRequest request;
                request.origin = listener;
                request.direction = directionVector;
                request.distance = std::min(directionLength, settings.maxQueryDistance);
                request.filter.includeTriggers = false;
                if (target.ignoredTransformID != 0)
                    request.filter.ignoredTransformId = target.ignoredTransformID;
                queriedTargets.push_back(index);
                requests.push_back(std::move(request));
            }

            std::vector<VansEngine::VansPhysicsShapeCastResult> queryResults;
            VansEngine::VansPhysicsQuery::CastClosestBatch(requests, queryResults);
            for (std::size_t resultIndex = 0;
                resultIndex < queriedTargets.size() && resultIndex < queryResults.size();
                ++resultIndex)
            {
                if (auto* audio = audioStorage->Get(
                    occlusionTargets[queriedTargets[resultIndex]].component))
                {
                    audio->occlusionState.lastBlocked = queryResults[resultIndex].hit;
                }
            }
        }

        m_AudioOcclusionQueryCursor = nextCursor;

        for (AudioOcclusionQueryTarget& target : occlusionTargets)
        {
            auto* audio = audioStorage->Get(target.component);
            if (!audio || !audio->sourceBinding)
                continue;
            auto& state = audio->occlusionState;
            state = VansEngine::UpdateAudioOcclusionState(
                state,
                audio->occlusionSettings,
                state.lastBlocked,
                deltaTime);
            if (auto* voice = audio->sourceBinding->GetVoice())
                voice->SetOcclusion(state.gain, state.highFrequencyGain);
        }
    }

    if (anyDopplerEnabled)
    {
        m_AudioListenerVelocityX = listenerVelocity.x;
        m_AudioListenerVelocityY = listenerVelocity.y;
        m_AudioListenerVelocityZ = listenerVelocity.z;
    }
    else
    {
        m_AudioListenerVelocityX = 0.0f;
        m_AudioListenerVelocityY = 0.0f;
        m_AudioListenerVelocityZ = 0.0f;
    }
}

void VansGraphics::VansScene::ReleaseAudioSourceBindings()
{
    if (!m_RuntimeWorld)
        return;

    auto* audioStorage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAudioComponent>(
        Vans::VansRuntimeComponentType_Audio);
    if (!audioStorage)
        return;

    for (Vans::VansEntityHandle entity : m_RuntimeWorld->Entities().CollectAliveEntities())
    {
        for (Vans::VansComponentHandle component : m_RuntimeWorld->CollectComponentsOwnedBy(entity))
        {
            if (component.typeId != Vans::VansRuntimeComponentType_Audio)
                continue;
            if (auto* audio = audioStorage->Get(component); audio && audio->sourceBinding)
                audio->sourceBinding->Clear();
        }
    }
}

VansEngine::AudioReverbZoneState VansGraphics::VansScene::MakeAudioReverbZoneState(
    const Vans::VansRuntimeAudioReverbZoneComponent& zone,
    const Vans::VansTransform& transform)
{
    VansEngine::AudioReverbZoneState zoneState;
    zoneState.shape = VansEngine::AudioReverbZoneShapeFromString(zone.shape);
    zoneState.centerX = transform.m_Position.x;
    zoneState.centerY = transform.m_Position.y;
    zoneState.centerZ = transform.m_Position.z;
    glm::mat4 zoneRotation = glm::mat4(1.0f);
    zoneRotation = glm::rotate(zoneRotation, glm::radians(transform.m_Rotation.z), glm::vec3(0.0f, 0.0f, 1.0f));
    zoneRotation = glm::rotate(zoneRotation, glm::radians(transform.m_Rotation.y), glm::vec3(0.0f, 1.0f, 0.0f));
    zoneRotation = glm::rotate(zoneRotation, glm::radians(transform.m_Rotation.x), glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 zoneRight = glm::normalize(glm::vec3(zoneRotation[0]));
    const glm::vec3 zoneUp = glm::normalize(glm::vec3(zoneRotation[1]));
    const glm::vec3 zoneForward = glm::normalize(glm::vec3(zoneRotation[2]));
    zoneState.rightX = zoneRight.x;
    zoneState.rightY = zoneRight.y;
    zoneState.rightZ = zoneRight.z;
    zoneState.upX = zoneUp.x;
    zoneState.upY = zoneUp.y;
    zoneState.upZ = zoneUp.z;
    zoneState.forwardX = zoneForward.x;
    zoneState.forwardY = zoneForward.y;
    zoneState.forwardZ = zoneForward.z;
    zoneState.radius = zone.radius;
    zoneState.halfExtentX = zone.halfExtentX;
    zoneState.halfExtentY = zone.halfExtentY;
    zoneState.halfExtentZ = zone.halfExtentZ;
    zoneState.fadeDistance = zone.fadeDistance;
    zoneState.wetGain = zone.wetGain;
    zoneState.priority = zone.priority;
    zoneState.preset = VansEngine::AudioReverbPresetFromString(zone.preset);
    zoneState.presetParameters = zone.presetParameters;
    zoneState.overridePresetParameters = zone.overridePresetParameters;
    return zoneState;
}

void VansGraphics::VansScene::UpdateAudioReverbEnvironment(float deltaTime)
{
    auto& audioSystem = VansEngine::VansAudioSystem::GetInstance();
    if (!m_Camera || !audioSystem.IsInitialized() || !m_RuntimeWorld)
        return;

    const glm::vec4 listener = m_Camera->GetPosition();
    bool hasZone = false;
    std::vector<VansEngine::AudioReverbZoneEvaluation> evaluations;

    for (Vans::VansEntityHandle entity : m_RuntimeWorld->CollectComponentOwners<Vans::VansRuntimeAudioReverbZoneComponent>(
        { Vans::VansRuntimeComponentType_AudioReverbZone, Vans::VansRuntimeComponentType_AudioVolume }))
    {
        const std::uint32_t transformId = ResolveRuntimeEntityTransformId(*m_RuntimeWorld, entity);
        if (!Vans::VansTransformStore::IsAllocated(transformId))
            continue;

        const auto& transform = Vans::VansTransformStore::Read(transformId);
        const std::vector<Vans::VansComponentHandle> components =
            m_RuntimeWorld->CollectComponentsOwnedBy(entity);
        for (Vans::VansComponentHandle component : components)
        {
            if (component.typeId != Vans::VansRuntimeComponentType_AudioReverbZone &&
                component.typeId != Vans::VansRuntimeComponentType_AudioVolume)
            {
                continue;
            }
            if (!m_RuntimeWorld->IsComponentEffectivelyEnabled(component))
                continue;

            const auto* zone = GetRuntimeComponentPayload<Vans::VansRuntimeAudioReverbZoneComponent>(
                *m_RuntimeWorld,
                component,
                component.typeId);
            if (!zone)
                continue;

            hasZone = true;
            const auto zoneState = MakeAudioReverbZoneState(*zone, transform);
            const VansEngine::AudioReverbZoneEvaluation evaluation =
                VansEngine::EvaluateReverbZone(listener.x, listener.y, listener.z, zoneState);
            evaluations.push_back(evaluation);
        }
    }

    if (!hasZone)
    {
        m_AudioEnvironmentReverbWetGain = 1.0f;
        audioSystem.SetDefaultReverbPreset(VansEngine::AudioReverbPreset::Generic);
        audioSystem.SetDefaultReverbWetGain(m_AudioEnvironmentReverbWetGain);
        return;
    }

    const VansEngine::AudioReverbEnvironmentEvaluation environment =
        VansEngine::EvaluateReverbEnvironment(evaluations);

    audioSystem.SetDefaultReverbPreset(environment.preset);
    audioSystem.SetDefaultReverbParameters(
        environment.presetParameters,
        VansEngine::AudioReverbPresetToString(environment.preset));
    const float targetWetGain = environment.affectsListener ? environment.wetGain : 0.0f;
    m_AudioEnvironmentReverbWetGain = VansEngine::ComputeSmoothedReverbWetGain(
        m_AudioEnvironmentReverbWetGain,
        targetWetGain,
        deltaTime);
    audioSystem.SetDefaultReverbWetGain(m_AudioEnvironmentReverbWetGain);
}

void VansGraphics::VansScene::EvaluateAnimations(float deltaTime)
{
	std::vector<VansAnimationNode*> nodes;
	for (auto* node : m_AnimationNodes)
		if (node && node->IsEnabled() && m_HairPoseNodes.count(node) == 0 && (m_LoadMode != VansSceneLoadMode::Editor ||
			m_ExternallyDrivenAnimationNodes.find(node) == m_ExternallyDrivenAnimationNodes.end()))
			nodes.push_back(node);
	EvaluateAnimationBatch(nodes, deltaTime, m_LoadMode == VansSceneLoadMode::Runtime);
	if (m_LoadMode == VansSceneLoadMode::Runtime)
		if (auto* scripts = VansScriptContext::GetInstance(); scripts && scripts->GetScene() == this)
			scripts->PublishAnimationEvents(nodes);
}

bool VansGraphics::VansScene::BeginExternalAnimationEvaluation(
	VansAnimationNode* animationNode)
{
	if (m_LoadMode != VansSceneLoadMode::Editor || !animationNode ||
		std::find(m_AnimationNodes.begin(), m_AnimationNodes.end(), animationNode) ==
			m_AnimationNodes.end())
	{
		return false;
	}
	return m_ExternallyDrivenAnimationNodes.insert(animationNode).second;
}

void VansGraphics::VansScene::EndExternalAnimationEvaluation(
	VansAnimationNode* animationNode)
{
	if (animationNode)
		m_ExternallyDrivenAnimationNodes.erase(animationNode);
}

bool VansGraphics::VansScene::EvaluateExternalAnimationStep(
	VansAnimationNode* animationNode, float deltaTime)
{
	if (m_LoadMode != VansSceneLoadMode::Editor || !animationNode ||
		std::find(m_AnimationNodes.begin(), m_AnimationNodes.end(), animationNode) ==
			m_AnimationNodes.end() ||
		m_ExternallyDrivenAnimationNodes.find(animationNode) ==
			m_ExternallyDrivenAnimationNodes.end())
	{
		return false;
	}

	std::vector<VansAnimationNode*> nodes{ animationNode };
	for (std::size_t i = 0; i < nodes.size(); ++i)
		for (auto* dependency : GetAnimationTargetDependencies(*nodes[i]))
			if (dependency != nodes[i] && std::find(nodes.begin(), nodes.end(), dependency) == nodes.end())
				nodes.push_back(dependency);
	const bool result = EvaluateAnimationBatch(nodes, (std::max)(deltaTime, 0.0f), false);
	m_TransformGraph.Resolve();
	return result;
}

void VansGraphics::VansScene::UploadAnimationRenderData(
    const VansRenderSceneFrameSnapshot& snapshot, bool resetHistory)
{
	const auto* device = static_cast<const VansVKDevice*>(m_GraphicsDevice);
	const std::uint32_t frameSlot = device->GetFrameResourceSlot();
	for (const VansRenderAnimationFrameData& animation : snapshot.animations)
	{
		if (animation.animationNodeIndex >= m_AnimationNodes.size())
			continue;
		VansAnimationNode* animationNode = m_AnimationNodes[animation.animationNodeIndex];
		const auto binding = m_AnimationRenderBindings.find(animationNode);
		if (binding != m_AnimationRenderBindings.end())
            binding->second->UploadPose(frameSlot, animation.boneMatrices, resetHistory || animation.resetHistory);
	}
}

bool VansGraphics::VansScene::GrowRenderFrameSlotsAtIdle(uint32_t framesInFlight)
{
    return GrowTerrainRvtFrameSlotsAtIdle(framesInFlight) &&
        (!m_CrowdDrawBatch || m_CrowdDrawBatch->GrowFramesAtIdle(framesInFlight));
}

void VansGraphics::VansScene::ShrinkRenderFrameSlotsAtIdle(uint32_t framesInFlight)
{
    ShrinkTerrainRvtFrameSlotsAtIdle(framesInFlight, GetRenderSceneEpoch());
    if (m_CrowdDrawBatch)
        m_CrowdDrawBatch->TrimFramesAtIdle(framesInFlight);
}

void VansGraphics::VansScene::ResolveAnimationRenderFrame(bool accepted)
{
    if (m_CrowdDrawBatch)
        m_CrowdDrawBatch->ResolveFrame(accepted);
    for (auto& binding : m_AnimationRenderBindings)
        binding.second->ResolveRecordedFrame(accepted);
}

void VansGraphics::VansScene::UpdateRenderNodesDataBeforeRecord(
	const VansRenderViewSnapshot& view,
	const VansRenderSceneFrameSnapshot& sceneSnapshot)
{
    VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr)
    {
        return;
    }

    auto updateNode = [&](VansRenderNode* node)
    {
        if (IsRenderNodeEnabledForCurrentFrame(node))
        {
            node->UpdateRenderData(vkDevice, m_MaterialManager, m_LightManager, m_Camera);
        }
    };

    {
    VANS_PROFILE_SCOPE("RenderData::UpdateSpecialNodes",Vans::ProfileCategory::RenderPrepare);
    updateNode(m_DeferredNode);
	if (IsRenderNodeEnabledForCurrentFrame(m_TerrainRenderNode))
	{
		m_TerrainRenderNode->UpdateDescriptorSets(m_MaterialManager);
		auto* terrainNode = static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode);
		if (VansTerrain* terrain = terrainNode->GetTerrain())
		{
			const auto frameSlot = vkDevice->GetFrameResourceSlot();
			terrain->UpdateInteraction(frameSlot, sceneSnapshot.terrainInteraction);
			if (!sceneSnapshot.terrainUploads.empty())
			{
				const std::string terrainGuid=terrain->GetAssetGuid().ToString();
				for (const auto& upload:sceneSnapshot.terrainUploads)
					if (upload.texture==VansRenderTerrainTexture::Height && upload.assetGuid==terrainGuid)
						terrain->IncludeHeightUploadBounds(upload.x,upload.y,upload.width,upload.height,upload.bytes);
			}
			terrain->Update(frameSlot, view.position, view.projection * view.view, {view.viewportWidth,view.viewportHeight});
		}
	}
    updateNode(m_WaterRenderNode);
    updateNode(m_VegetationRenderNode);
    }

    {
    VANS_PROFILE_SCOPE("RenderData::UpdateSkinDescriptors",Vans::ProfileCategory::RenderPrepare);
    // Common nodes only prepare skeletal descriptors here; static and non-skinned
    // Cloth nodes have no descriptor writes in their per-frame updater. The real
    // animation owner already maintains the exact borrowed nodes across resource
    // binding, replacement and teardown, so do not scan every scene draw bucket.
    for(const auto& entry:m_AnimationRenderBindings)
        for(auto* node:entry.second->GetRenderNodes())
        {
            if(!node || node->m_VertexDeformationState.gpuBinding!=entry.second.get() ||
                !node->HasValidSkeletalSkinningResources())continue;
            const auto role=node->GetNodeType();
            if(role==OPAQUE_NODE || role==HAIR_NODE || role==FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE)
                updateNode(node);
        }
    }
    {
    VANS_PROFILE_SCOPE("RenderData::UpdateSurfaceNodes",Vans::ProfileCategory::RenderPrepare);
    for (auto* node : m_TransParentRenderNodes)
        updateNode(node);
    for (auto* node : m_PostProcessRenderNodes)
        updateNode(node);
    }
}

void VansGraphics::VansScene::MarkRenderNodeDescriptorSetsDirty()
{
	m_DecalPassDescriptorsDirty.fill(true);
	auto markNode = [](VansRenderNode* node)
	{
		if (node != nullptr)
			node->MarkDescriptorSetsDirty();
	};

	markNode(m_DeferredNode);
	markNode(m_TerrainRenderNode);
	markNode(m_WaterRenderNode);
	markNode(m_VegetationRenderNode);

	for (auto* node : m_OpaqueRenderNodes)
		markNode(node);
	for (auto* node : m_HairRenderNodes)
		markNode(node);
	for (auto* node : m_ForwardOpaquePreAtmosphereRenderNodes)
		markNode(node);
	for (auto* node : m_TransParentRenderNodes)
		markNode(node);
	for (auto* node : m_PostProcessRenderNodes)
		markNode(node);
	for (auto* node : m_DecalRenderNodes)
		markNode(node);
}
bool VansGraphics::VansScene::StageRenderNodeDeformation(const std::string& entityGuid,
    const VansRenderNode& previous, VansRenderNode& next, std::string& error) const
{
    const auto hair = m_HairPhysics.find(entityGuid);
    if (hair != m_HairPhysics.end() && hair->second->renderNode == &previous && next.GetNodeType() != HAIR_NODE)
    {
        error = "HairPhysics requires a Hair material on its ModelRenderer";
        return false;
    }
    // 候选只借用现有资源。各变形 owner 在事务成功前继续引用原节点。
    next.SetVertexDeformationState(previous.m_VertexDeformationState);
    next.SetSkeletonBoneEnabled(previous.m_HasSkeletonBone);
    next.SetAnimationEnabled(previous.m_AnimationEnabled);
    next.SetClothRenderBinding(previous.m_ClothRenderBinding);
    next.SetClothWorldBounds(previous.m_ClothWorldBounds);
    return true;
}

void VansGraphics::VansScene::PublishRenderNodeDeformation(const std::string& entityGuid,
    VansRenderNode& previous, VansRenderNode& next) noexcept
{
    // Mesh 与 Transform ID 相同，动画轨道、姿态历史及解算器继续由原 owner 持有。
    for (auto& binding : m_AnimationRenderBindings)
        binding.second->ReplaceRenderNode(previous, next);
    const auto cloth = m_ClothRuntimes.find(entityGuid);
    if (cloth != m_ClothRuntimes.end() && cloth->second->renderNode == &previous)
        cloth->second->renderNode = &next;
    const auto hair = m_HairPhysics.find(entityGuid);
    if (hair != m_HairPhysics.end() && hair->second->renderNode == &previous)
        hair->second->renderNode = &next;
}

bool VansGraphics::VansScene::ReplaceRayTracingGeometry(const VansRayTracingGeometryEdits& edits,std::string& error)
{
    class ReplaceGeometry final : public IVansRenderThreadTransaction
    {
    public:
        ReplaceGeometry(VansRayTracingGeometryEdits edits,std::shared_ptr<std::string> error)
            :m_Edits(std::move(edits)),m_Error(std::move(error)) {}
        bool Execute(VansGraphicsDevice& backend) override
        {
            try
            {
                auto& device=static_cast<VansVKDevice&>(backend);
                if(!device.WaitForIdle())throw std::runtime_error("Scene geometry replacement could not retire submitted work");
                device.RebuildRayTracingGeometry(m_Edits);
                return true;
            }
            catch(const std::exception& error){*m_Error=error.what();return false;}
        }
    private:
        VansRayTracingGeometryEdits m_Edits;
        std::shared_ptr<std::string> m_Error;
    };
    auto resourceError=std::make_shared<std::string>();
    const bool applied=ExecuteRenderThreadTransaction(std::make_unique<ReplaceGeometry>(edits,resourceError));
    if(!applied)error=resourceError->empty()?"Scene geometry candidate preparation failed":*resourceError;
    return applied;
}

std::unique_ptr<VansGraphics::VansRayTracingGeometry> VansGraphics::VansScene::PrepareRayTracingGeometry(
    VansVKDevice* vans_device,VansVKCommandBuffer* vans_commandBuffer,const VansRayTracingGeometryEdits& edits)
{
    VkDevice device = vans_device->GetLogicDevice();
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    auto candidate=std::make_unique<VansRayTracingGeometry>(vans_device);
    const auto excludesCloth=[&](VansRenderNode* node)
    {const auto found=edits.clothExclusions.find(node);return found==edits.clothExclusions.end()?node->m_ClothRenderBinding!=nullptr:found->second;};
    const auto materialFor = [&](const VansRenderNode& node)
    {
        const auto found = edits.materialOverrides.find(&node);
        return found == edits.materialOverrides.end() ? node.m_Material : found->second;
    };
    std::unordered_map<VansMesh*,std::uint32_t> staticMeshIndices;
    std::unordered_map<const VansMaterial*, std::uint32_t> materialTextureIndices;

	// BLAS is mesh-scoped, but GI participation is instance/material-scoped.
	// Only build a BLAS when at least one static, opaque, RT-enabled instance
	// can actually enter the TLAS. This keeps glass and other transparent-only
	// meshes out of both acceleration structures and GI hit generation.
	std::unordered_set<VansMesh*> giEligibleMeshSet;
	std::vector<VansMesh*> giEligibleMeshes;
	for (VansRenderNode* node : m_OpaqueRenderNodes)
	{
		if (!node || edits.removedNodes.count(node) || !node->IsEnabled() || !node->m_RayTracingEnabled ||
			node->m_HasSkeletonBone || node->m_AnimationEnabled || !node->m_Mesh ||
			!node->m_Mesh->m_SupportRayTracing || excludesCloth(node))
			continue;
		const auto* material = materialFor(*node);
		if (material && (material->m_MaterialType == VAN_TRANSPARENT ||
			material->m_MaterialType == VAN_PBR_TRANSMISSION))
			continue;
		if (giEligibleMeshSet.insert(node->m_Mesh).second)
			giEligibleMeshes.push_back(node->m_Mesh);
	}

	for (VansMesh* mesh : giEligibleMeshes)
	{
		if(mesh->GetBLAS()==VK_NULL_HANDLE) mesh->BuildBLAS(*vans_device,*vans_commandBuffer);

		int blasIndex = int(candidate->vertexBindings.size());
		staticMeshIndices.emplace(mesh,std::uint32_t(blasIndex));
		const auto buffers = mesh->GetGpuBuffers();
		candidate->vertexBindings.push_back({buffers.vertices.GetNativeBuffer(), 0, buffers.vertices.GetBufferSize()});
		candidate->indexBindings.push_back({buffers.indices.GetNativeBuffer(), 0, buffers.indices.GetBufferSize()});
	}

	VANS_LOG("[BuildRayTracingAS] BLAS build complete, collecting TLAS instances (opaqueNodes="
		<< m_OpaqueRenderNodes.size() << ", eligibleMeshes=" << giEligibleMeshes.size()
		<< ")");

    int nodeIdx = 0;
    uint32_t skippedAnimated = 0;
	uint32_t skippedDisabled = 0;
    uint32_t skippedMissingMesh = 0;
    uint32_t skippedNoRayTracing = 0;
	uint32_t skippedTransparentMaterial = 0;
	uint32_t alphaTestInstances = 0;
	for (auto& node : m_OpaqueRenderNodes)
	{
		if (!node || edits.removedNodes.count(node) || (!node->IsEnabled() || excludesCloth(node)))
		{
			++skippedDisabled;
			++nodeIdx;
			continue;
		}
        // 跳过骨骼动画节点（不参与光线追踪）
		if (node->m_HasSkeletonBone || node->m_AnimationEnabled)
        {
            ++skippedAnimated;
            ++nodeIdx;
            continue;
        }
        // 多网格父容器节点没有自身 Mesh，静默跳过。
		if (!node->m_Mesh)
        {
            ++skippedMissingMesh;
            ++nodeIdx;
            continue;
        }
		if (!node->m_RayTracingEnabled || !node->m_Mesh->m_SupportRayTracing ||
            (staticMeshIndices.find(node->m_Mesh)==staticMeshIndices.end() || node->m_Mesh->GetBLAS()==VK_NULL_HANDLE))
        {
            ++skippedNoRayTracing;
            ++nodeIdx;
            continue;
        }
		const auto* material = materialFor(*node);
		if (material && (material->m_MaterialType == VAN_TRANSPARENT ||
			material->m_MaterialType == VAN_PBR_TRANSMISSION))
		{
			++skippedTransparentMaterial;
			++nodeIdx;
			continue;
		}

        auto transformMatrix = node->GetTransformMatrix();

        // 创建实例缓冲区
        VkAccelerationStructureInstanceKHR instance{};
        instance.transform.matrix[0][0] = transformMatrix[0][0];
        instance.transform.matrix[0][1] = transformMatrix[1][0];
        instance.transform.matrix[0][2] = transformMatrix[2][0];
        instance.transform.matrix[0][3] = transformMatrix[3][0]; // translation.x

        instance.transform.matrix[1][0] = transformMatrix[0][1];
        instance.transform.matrix[1][1] = transformMatrix[1][1];
        instance.transform.matrix[1][2] = transformMatrix[2][1];
        instance.transform.matrix[1][3] = transformMatrix[3][1]; // translation.y

        instance.transform.matrix[2][0] = transformMatrix[0][2];
        instance.transform.matrix[2][1] = transformMatrix[1][2];
        instance.transform.matrix[2][2] = transformMatrix[2][2];
        instance.transform.matrix[2][3] = transformMatrix[3][2]; // translation.z
        //instance.transform = {
        //    1.0f, 0.0f, 0.0f, 0.0f,
        //    0.0f, 1.0f, 0.0f, 0.0f,
        //    0.0f, 0.0f, 1.0f, 0.0f
        //};
        instance.instanceCustomIndex = 0;
        instance.mask = node->IsEnabled() ? 0xFF : 0;
        instance.instanceShaderBindingTableRecordOffset = 0;
        // BLAS 保持 mesh 级不透明标记；实例材质按需覆盖，兼容同网格不同材质。
        const auto* alphaMaterial = material && material->m_MaterialType == VAN_PBR
            ? static_cast<const VansPBRMaterial*>(material) : nullptr;
        GIInstanceMaterialGPU instanceMaterial = GIInstanceMaterialGPU::Resolve(0xffffffffu,
            alphaMaterial && alphaMaterial->m_AlphaTestEnabled,
            alphaMaterial ? alphaMaterial->m_AlphaCutoff : 0.0f);
        const auto* clothMaterial = material && material->m_MaterialType == VAN_CLOTH
            ? static_cast<const VansClothMaterial*>(material) : nullptr;
        if (clothMaterial)
        {
            const auto& parameters = clothMaterial->m_Params;
            std::array<float, 3> reflectedDiffuse{};
            for (size_t channel = 0; channel < reflectedDiffuse.size(); ++channel)
                reflectedDiffuse[channel] = parameters.albedo[channel] *
                    (1.0f - parameters.diffuseTransmittance[channel]);
            instanceMaterial = GIInstanceMaterialGPU::ResolveCloth(0,
                parameters.alphaMode == Vans::VansClothAlphaMode::Mask,
                parameters.alphaCutoff, parameters.doubleSided, reflectedDiffuse, parameters.roughness);
            instanceMaterial.clothMaterialIndex = static_cast<uint32_t>(clothMaterial->GetGlobalMaterialIndex());
        }
        instance.flags = instanceMaterial.InstanceFlags();
        if (instanceMaterial.alphaCutoff > 0.0f) ++alphaTestInstances;

        // 获取BLAS地址
        VkAccelerationStructureDeviceAddressInfoKHR asAddressInfo{};
        asAddressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		asAddressInfo.accelerationStructure = node->m_Mesh->GetBLAS();
        asAddressInfo.pNext = nullptr;
        instance.accelerationStructureReference = vans_device->GetAccelerationAddress(&asAddressInfo);

        instances.push_back(instance);

        const std::uint32_t meshIndex=staticMeshIndices.at(node->m_Mesh);
        candidate->meshIndices.emplace(node,meshIndex);
        candidate->instanceGeometry.push_back(meshIndex);
        candidate->instanceNodes.push_back(node);

		// The texture table is indexed by TLAS instance, not BLAS index.  Keep
		// material class flags in the high bits and the five-texture base index
		// in the low bits; the closest-hit shader decodes the same contract.
		constexpr uint32_t kInvalidGITextureIndex = 0xFFFFFFFFu;
		constexpr uint32_t kGITextureIndexMask = GIInstanceMaterialGPU::TextureIndexMask;
		constexpr uint32_t kGIPureEmissiveFlag = 0x40000000u;
		constexpr uint32_t kGIPBREmissiveFlag = 0x80000000u;
		uint32_t packedTextureIndex = kInvalidGITextureIndex;
		glm::vec4 emissionScale(0.0f);
		if (material)
		{
			const VansMaterialType materialType = material->m_MaterialType;
			const bool isPBR = alphaMaterial != nullptr;
			const bool isPureEmissive = materialType == VAN_EMISSIVE;
			const bool isPBREmissive = materialType == VAN_PBR_EMISSIVE;
			if (isPBR || isPureEmissive || isPBREmissive || clothMaterial)
			{
				const auto [range, inserted] = materialTextureIndices.try_emplace(
					material, static_cast<uint32_t>(candidate->textureBindings.size()));
				const auto textureIndex = range->second;
				if (inserted)
				{
					if (clothMaterial && textureIndex + 5u > MaxClothRayTextureBindings)
						throw std::runtime_error("Cloth GI texture table exceeds its descriptor capacity");
					if (isPBR)
					{
						const auto slots = ResolvePbrRayTextureBindings(*alphaMaterial);
						candidate->textureBindings.insert(candidate->textureBindings.end(), slots.begin(), slots.end());
					}
					else if (clothMaterial)
					{
						candidate->textureBindings.push_back(clothMaterial->m_BaseColorTexture);
						candidate->textureBindings.push_back(clothMaterial->m_NormalTexture);
						candidate->textureBindings.push_back(clothMaterial->m_OpacityTexture
							? clothMaterial->m_OpacityTexture : clothMaterial->m_AoTexture);
						candidate->textureBindings.push_back(clothMaterial->m_RoughnessTexture);
						candidate->textureBindings.push_back(clothMaterial->m_AoTexture);
					}
					else
					{
						auto* emissive = static_cast<const VansEmissiveMaterial*>(material);
						if (isPureEmissive)
						{
							for (uint32_t slot = 0u; slot < 5u; ++slot)
								candidate->textureBindings.push_back(emissive->m_EmissiveTexture);
						}
						else
						{
							candidate->textureBindings.push_back(emissive->m_BaseColorTexture);
							candidate->textureBindings.push_back(emissive->m_NormalTexture);
							candidate->textureBindings.push_back(emissive->m_MetalTexture);
							candidate->textureBindings.push_back(emissive->m_RoughnessTexture);
							candidate->textureBindings.push_back(emissive->m_EmissiveTexture);
						}
					}
				}
				packedTextureIndex = textureIndex & kGITextureIndexMask;
				if (clothMaterial)
					packedTextureIndex |= instanceMaterial.packedTextureIndex & ~kGITextureIndexMask;
				if (isPureEmissive)
				{
					auto* emissive = static_cast<const VansEmissiveMaterial*>(material);
					packedTextureIndex |= kGIPureEmissiveFlag;
					emissionScale = glm::vec4(emissive->m_BasePBRParam.m_albedo *
						std::max(emissive->m_BasePBRParam.m_roughness, 0.0f), 1.0f);
				}
				else if (isPBREmissive)
				{
					auto* emissive = static_cast<const VansEmissiveMaterial*>(material);
					packedTextureIndex |= kGIPBREmissiveFlag;
					emissionScale = glm::vec4(std::max(emissive->m_BasePBRParam.padding, 0.0f));
				}
			}
		}
		instanceMaterial.packedTextureIndex = packedTextureIndex;
		candidate->materials.push_back(instanceMaterial);
		candidate->emission.push_back(emissionScale);
		++nodeIdx;
    }

    uint32_t countInstance = static_cast<uint32_t>(instances.size());

    VANS_LOG("[BuildRayTracingAS] TLAS instance collection complete (instances=" << countInstance
		<< ", skippedDisabled=" << skippedDisabled
		<< ", skippedAnimated=" << skippedAnimated
        << ", skippedMissingMesh=" << skippedMissingMesh
		<< ", skippedNoRayTracing=" << skippedNoRayTracing
		<< ", skippedTransparentMaterial=" << skippedTransparentMaterial
		<< ", alphaTestInstances=" << alphaTestInstances
		<< ", opaqueInstances=" << countInstance - alphaTestInstances << ")");

    // No RT instances to build — skip TLAS entirely
    if (countInstance == 0)
    {
        VANS_LOG_WARN("[BuildRayTracingAS] No ray-tracing instances found, skipping TLAS build.");
        return candidate;
    }

    for(std::uint32_t index=0;index<candidate->slots.size();++index)
    {
        auto& slot=candidate->slots[index];slot.instanceData=instances;
        const VkDeviceSize bytes=sizeof(VkAccelerationStructureInstanceKHR)*countInstance;
        if(!slot.instances.CreatVulkanBuffer(device,bytes,VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            !slot.instances.SetBufferData(slot.instanceData.data(),0,bytes))
            throw std::runtime_error("Scene frame-slot TLAS instance allocation failed");
        candidate->RecordTopLevelBuild(*vans_commandBuffer,index,false);
    }

    VANS_LOG("[BuildRayTracingAS] Frame-slot TLAS builds recorded");
    return candidate;
}

void VansGraphics::VansScene::ReleaseRayTracingAS()
{
    m_RayTracingGeometry=std::make_unique<VansRayTracingGeometry>();
}

void VansGraphics::VansScene::PublishRayTracingGeometry(std::unique_ptr<VansRayTracingGeometry> geometry)
{
    m_RayTracingGeometry=std::move(geometry);
    ++m_RayTracingGeometryRevision;
}

void VansGraphics::VansScene::PublishRayTracingMaterialBindings(VansRayTracingMaterialBindings bindings)
{
    m_RayTracingGeometry->materials = std::move(bindings.instances);
    m_RayTracingGeometry->textureBindings = std::move(bindings.textures);
    if (bindings.coverageChanged)
        ++m_RayTracingGeometryRevision;
}

void VansGraphics::VansScene::ReleaseASTempBuffer(VansVKDevice* vans_device)
{
    const auto release=[&](VansMesh* mesh){if(mesh && mesh->m_SupportRayTracing) mesh->ReleaseASTempData(vans_device->GetLogicDevice());};
    for(const auto& asset:m_AssetRegistry.GetMeshes())
    {
        auto* mesh=static_cast<VansMesh*>(asset);release(mesh);
        for(auto* child:mesh->m_SubMeshes) release(child);
    }
}

VansGraphics::VansScene* m_Scene = nullptr;


// ══════════════════════════════════════════════════════════════════════════════
//  Runtime Dynamic Entity API 实现
// ══════════════════════════════════════════════════════════════════════════════

std::vector<VansRenderNode*> VansGraphics::VansScene::CollectSSBOManagedRenderNodes() const
{
    std::vector<VansRenderNode*> result;
    result.reserve(m_OpaqueRenderNodes.size()
				 + m_HairRenderNodes.size()
				 + m_ForwardOpaquePreAtmosphereRenderNodes.size()
                 + m_TransParentRenderNodes.size()
                 + m_DecalRenderNodes.size());
    result.insert(result.end(), m_OpaqueRenderNodes.begin(),    m_OpaqueRenderNodes.end());
	result.insert(result.end(), m_HairRenderNodes.begin(), m_HairRenderNodes.end());
	result.insert(result.end(), m_ForwardOpaquePreAtmosphereRenderNodes.begin(), m_ForwardOpaquePreAtmosphereRenderNodes.end());
    result.insert(result.end(), m_TransParentRenderNodes.begin(), m_TransParentRenderNodes.end());
    result.insert(result.end(), m_DecalRenderNodes.begin(),     m_DecalRenderNodes.end());
    return result;
}

size_t VansGraphics::VansScene::GetTransformSlotCount() const
{
    return m_TransformSlotAllocator.GetActiveCount();
}

size_t VansGraphics::VansScene::GetTransformSlotCapacity() const
{
    return static_cast<size_t>(m_TransformSlotAllocator.GetMaxCapacity());
}

float VansGraphics::VansScene::GetTransformSlotUsage() const
{
    return m_TransformSlotAllocator.GetUsageRatio();
}

uint32_t VansGraphics::VansScene::AllocateTransformSlot()
{
    return m_TransformSlotAllocator.AllocateSlot();
}

bool VansGraphics::VansScene::CreateInstanceTransformBuffer(
    VkDevice& device,
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags memoryProperties)
{
    for(auto& published:m_UploadedTransformPages)published.clear();
    const auto slots = size / sizeof(ModelDataStruct);
    if (slots == 0 || slots > UINT32_MAX || size % sizeof(ModelDataStruct) != 0)
        return false;
    for (VansVKBuffer& buffer : m_InstanceTransformDataBuffers)
    {
        if (buffer.CreatVulkanBuffer(device, size, VK_FORMAT_R32_SFLOAT, usage, memoryProperties))
            continue;
        for (VansVKBuffer& allocated : m_InstanceTransformDataBuffers)
            if (allocated.GetNativeBuffer() != VK_NULL_HANDLE)
                allocated.DestroyVulkanBuffer(device);
        return false;
    }
    m_TransformSlotAllocator.SetMaxCapacity(static_cast<uint32_t>(slots));
    return true;
}

bool VansGraphics::VansScene::SetInstanceTransformData(const ModelDataStruct& data, uint32_t slot)
{
    if (slot >= m_TransformSlotAllocator.GetMaxCapacity())
    {
        VANS_LOG_ERROR("[Scene] Instance-transform write rejected: invalid slot=" << slot);
        return false;
    }
    const VkDeviceSize offset = static_cast<VkDeviceSize>(slot) * sizeof(ModelDataStruct);
    for (VansVKBuffer& buffer : m_InstanceTransformDataBuffers)
        if (!buffer.SetBufferData(&data, offset, sizeof(ModelDataStruct)))
            return false;
    return true;
}

void VansGraphics::VansScene::UpdateMappedInstanceTransformData(const ModelDataStruct& data, uint32_t slot)
{
    if (slot >= m_TransformSlotAllocator.GetMaxCapacity())
    {
        VANS_LOG_ERROR("[Scene] Mapped instance-transform write rejected: invalid slot=" << slot);
        return;
    }
    const VkDeviceSize offset = static_cast<VkDeviceSize>(slot) * sizeof(ModelDataStruct);
    auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
    m_InstanceTransformDataBuffers.at(vkDevice->GetFrameResourceSlot()).UpdateMapped(
        &data, offset, sizeof(ModelDataStruct));
}

bool VansGraphics::VansScene::PersistentlyMapInstanceTransformBuffer()
{
    for (VansVKBuffer& buffer : m_InstanceTransformDataBuffers)
        if (!buffer.PersistentMap())
            return false;
    return true;
}

void VansGraphics::VansScene::CreateGlobalTransformDescriptorSet(VkDescriptorSetLayoutBinding binding)
{
    if (!VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(
        { binding },
        m_GlobalTransformDataSetLayout,
        m_GlobalTransformDataDescriptorSets,
        VansCommandRecordingConfig::MaximumFramesInFlight) ||
        m_GlobalTransformDataDescriptorSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
        throw std::runtime_error("Failed to allocate per-slot transform descriptor sets");
    UpdateTransformDescriptorSet();
}

void VansGraphics::VansScene::UpdateTransformDescriptorSet()
{
    auto* descManager = VansVKDescriptorManager::GetInstance();
    descManager->BeginDescriptorUpdate();
	for (std::uint32_t slot = 0; slot < m_GlobalTransformDataDescriptorSets.size(); ++slot)
	{
		descManager->WriteBufferDescriptor(
			m_GlobalTransformDataDescriptorSets[slot],
			PassBinding::BUFFER_0,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{
				m_InstanceTransformDataBuffers.at(slot).GetNativeBuffer(),
				0,
				m_InstanceTransformDataBuffers.at(slot).GetBufferSize()
			}});
	}
	for (std::uint32_t slot = 0; slot < m_ObjectDescriptorSets.size(); ++slot)
	{
		descManager->WriteBufferDescriptor(
			m_ObjectDescriptorSets[slot],
			OBJECT_BINDING_TRANSFORM_SSBO,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{
				m_InstanceTransformDataBuffers.at(slot).GetNativeBuffer(),
				0,
				m_InstanceTransformDataBuffers.at(slot).GetBufferSize()
			}});
	}
    descManager->CommitDescriptorUpdates();
}

void VansGraphics::VansScene::UpdateObjectDescriptorSet()
{
	if (m_ObjectDescriptorSets.empty())
		return;
	auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
	if (vkDevice == nullptr || !vkDevice->GetDrawInstanceArena().IsReady())
	{
		VANS_LOG_ERROR("[VansScene] Cannot update object descriptors before backend draw-instance resources are ready.");
		return;
	}
	const VansVKBuffer& drawInstanceBuffer = vkDevice->GetDrawInstanceArena().GetBuffer();
	auto* descManager = VansVKDescriptorManager::GetInstance();
	descManager->BeginDescriptorUpdate();
	for (std::uint32_t slot = 0; slot < m_ObjectDescriptorSets.size(); ++slot)
	{
		descManager->WriteBufferDescriptor(
			m_ObjectDescriptorSets[slot],
			OBJECT_BINDING_TRANSFORM_SSBO,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{m_InstanceTransformDataBuffers.at(slot).GetNativeBuffer(), 0,
				m_InstanceTransformDataBuffers.at(slot).GetBufferSize()}});
		descManager->WriteBufferDescriptor(
			m_ObjectDescriptorSets[slot],
			OBJECT_BINDING_DRAW_INSTANCE_SSBO,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{drawInstanceBuffer.GetNativeBuffer(), 0, drawInstanceBuffer.GetBufferSize()}});
	}
	descManager->CommitDescriptorUpdates();
}

bool VansGraphics::VansScene::GrowTransformBuffer(VkDevice& device, uint32_t newCapacity)
{
    const uint32_t oldCapacity = m_TransformSlotAllocator.GetMaxCapacity();
    if (newCapacity <= oldCapacity)
    {
        VANS_LOG("[Scene] GrowTransformBuffer: new capacity ("
                  << newCapacity << ") <= old (" << oldCapacity << ")");
        return false;
    }

    VANS_LOG("[Scene] GrowTransformBuffer: " << oldCapacity << " -> " << newCapacity);

    const VkDeviceSize newSize = sizeof(ModelDataStruct) * newCapacity;
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> newBuffers;
    const auto releaseNewBuffers = [&]()
    {
        for (VansVKBuffer& buffer : newBuffers)
            if (buffer.GetNativeBuffer() != VK_NULL_HANDLE)
                buffer.DestroyVulkanBuffer(device);
    };
    for (std::uint32_t frameSlot = 0; frameSlot < newBuffers.size(); ++frameSlot)
    {
        VansVKBuffer& newBuffer = newBuffers[frameSlot];
        if (!newBuffer.CreatVulkanBuffer(device, newSize, VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
        {
            releaseNewBuffers();
            return false;
        }
        const uint8_t* oldMapped = static_cast<const uint8_t*>(
            m_InstanceTransformDataBuffers[frameSlot].GetMappedPtr());
        for (uint32_t transformSlot : m_TransformSlotAllocator.GetActiveSlots())
        {
            const VkDeviceSize offset = static_cast<VkDeviceSize>(transformSlot) * sizeof(ModelDataStruct);
            ModelDataStruct data{};
            if (oldMapped)
                std::memcpy(&data, oldMapped + offset, sizeof(ModelDataStruct));
            if (!newBuffer.SetBufferData(&data, offset, sizeof(ModelDataStruct)))
            {
                releaseNewBuffers();
                return false;
            }
        }
        if (!newBuffer.PersistentMap())
        {
            releaseNewBuffers();
            return false;
        }
    }

    // Both old slot buffers remain valid until all GPU readers have retired.
    auto* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    if (vkDevice == nullptr || !vkDevice->WaitForDevice())
    {
        VANS_LOG_ERROR("[Scene] GrowTransformBuffer: failed to wait for device before buffer replacement");
        releaseNewBuffers();
        return false;
    }
    m_InstanceTransformDataBuffers.swap(newBuffers);
    for(auto& published:m_UploadedTransformPages)published.clear();
    releaseNewBuffers();

    m_TransformSlotAllocator.SetMaxCapacity(newCapacity);
    UpdateTransformDescriptorSet();

    VANS_LOG("[Scene] GrowTransformBuffer: done, new capacity=" << newCapacity);

    return true;
}

void VansGraphics::VansScene::RemoveRenderNodeFromVector(VansRenderNode* node)
{
    if (!node) return;
    std::vector<VansRenderNode*>* vec = nullptr;
    switch (node->GetNodeType())
    {
    case OPAQUE_NODE:      vec = &m_OpaqueRenderNodes;      break;
	case HAIR_NODE:        vec = &m_HairRenderNodes;        break;
	case FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE:
		vec = &m_ForwardOpaquePreAtmosphereRenderNodes;
		break;
    case TRANSPARENT_NODE: vec = &m_TransParentRenderNodes; break;
	case POSTPROCESS_NODE:   vec = &m_PostProcessRenderNodes; break;
    case DECAL_NODE:       vec = &m_DecalRenderNodes;       break;
	default: return;
    }
    auto it = std::find(vec->begin(), vec->end(), node);
    if (it != vec->end())
    {
        std::swap(*it, vec->back());
        vec->pop_back();
        m_MainRenderProxySourcesDirty = true;
    }
}

void VansGraphics::VansScene::DestroyRegisteredRenderNode(VansRenderNode* node)
{
    const auto owned = m_NodeMaterials.find(node);
    RemoveRenderNodeFromVector(node);
    delete node;
    if (owned == m_NodeMaterials.end())
        return;

    auto* material = owned->second;
    m_NodeMaterials.erase(owned);
    if (auto* pbr = dynamic_cast<VansPBRMaterial*>(material))
    {
        m_MaterialManager.UnregisterGIVoxelMaterial(*pbr);
        m_MaterialManager.ReleasePbrMaterialSlot(*pbr);
    }
    m_AssetRegistry.RemoveMaterial(material);
    delete material;
}

void VansGraphics::VansScene::DiscardRenderNodeBuild(VansRenderNodeBuildResult& build)
{
	if (build.nodes.empty() && build.registeredSubMeshes.empty())
		return;

	std::vector<std::string> groupKeys;
	for (VansRenderNode* node : build.nodes)
	{
		if (!node || node->m_ParentGroupKey.empty() ||
			std::find(groupKeys.begin(), groupKeys.end(), node->m_ParentGroupKey) != groupKeys.end())
		{
			continue;
		}
		groupKeys.push_back(node->m_ParentGroupKey);
	}
	for (const std::string& groupKey : groupKeys)
	{
		const auto group = m_MultiMeshGroups.find(groupKey);
		if (group == m_MultiMeshGroups.end())
			continue;
		if (group->second.ownsSharedTransform)
			Vans::VansTransformStore::Release(group->second.sharedTransformID);
		m_MultiMeshGroups.erase(group);
	}

	for (VansRenderNode* node : build.nodes)
	{
		if (!node)
			continue;
		ReleaseMainRenderProxyBinding(node, m_PendingRenderMutations);
		if (node->m_TransfromIndex >= 0)
		{
			m_TransformSlotAllocator.FreeSlot(static_cast<uint32_t>(node->m_TransfromIndex));
			node->SetTransformSlot(-1);
		}
		DestroyRegisteredRenderNode(node);
	}
	for (VansMesh* subMesh : build.registeredSubMeshes)
		m_AssetRegistry.RemoveSceneSubMesh(subMesh);
	build.nodes.clear();
	build.registeredSubMeshes.clear();
	build.success = false;
}

void VansGraphics::VansScene::UpdateLightComponentIndex(
    int oldIndex, int newIndex, VansLightType type)
{
    std::optional<VansScriptLightIndexKind> lightKind;
    std::uint16_t runtimeLightType = Vans::VansInvalidComponentTypeId;
    switch (type)
    {
    case VansLightType::DIRECTIONAL:
        lightKind = VansScriptLightIndexKind::Directional;
        runtimeLightType = Vans::VansRuntimeComponentType_DirectionalLight;
        break;
    case VansLightType::POINT:
        lightKind = VansScriptLightIndexKind::Point;
        runtimeLightType = Vans::VansRuntimeComponentType_PointLight;
        break;
    case VansLightType::SPOT:
        lightKind = VansScriptLightIndexKind::Spot;
        runtimeLightType = Vans::VansRuntimeComponentType_SpotLight;
        break;
    case VansLightType::RECT:
        lightKind = VansScriptLightIndexKind::Rect;
        runtimeLightType = Vans::VansRuntimeComponentType_RectLight;
        break;
    default:
        break;
    }
    if (!lightKind)
        return;

    if (m_RuntimeWorld && runtimeLightType != Vans::VansInvalidComponentTypeId)
    {
        auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeLightComponent>(runtimeLightType);
        if (storage)
        {
            for (Vans::VansEntityHandle entity : m_RuntimeWorld->Entities().CollectAliveEntities())
            {
                for (Vans::VansComponentHandle component : m_RuntimeWorld->CollectComponentsOwnedBy(entity))
                {
                    if (component.typeId != runtimeLightType)
                        continue;
                    auto* runtimeLight = storage->Get(component);
                    if (runtimeLight && runtimeLight->lightIndex == oldIndex)
                        runtimeLight->lightIndex = newIndex;
                }
            }
        }
    }

    for (auto* obj : m_SceneObjects)
    {
        if (!obj) continue;
        for (auto* comp : obj->GetComponents())
        {
            if (comp)
                comp->RebindSceneLightIndex(*lightKind, oldIndex, newIndex);
        }
    }
}

bool VansGraphics::VansScene::RemoveLightByIndex(int index, VansLightType type)
{
	if (index < 0)
		return false;

	int lastIndex = -1;
	int releasedTextureSlot = -1;
	bool removed = false;
	switch (type)
	{
	case VansLightType::DIRECTIONAL:
	{
		const auto& lights = m_LightManager.GetDirectionLights();
		if (index >= static_cast<int>(lights.size())) return false;
		lastIndex = static_cast<int>(lights.size()) - 1;
		removed = m_LightManager.RemoveDirectionalLight(static_cast<uint32_t>(index));
		break;
	}
	case VansLightType::POINT:
	{
		const auto& lights = m_LightManager.GetPointLights();
		if (index >= static_cast<int>(lights.size())) return false;
		lastIndex = static_cast<int>(lights.size()) - 1;
		removed = m_LightManager.RemovePointLight(static_cast<uint32_t>(index));
		break;
	}
	case VansLightType::SPOT:
	{
		const auto& lights = m_LightManager.GetSpotLight();
		if (index >= static_cast<int>(lights.size())) return false;
		lastIndex = static_cast<int>(lights.size()) - 1;
		removed = m_LightManager.RemoveSpotLight(static_cast<uint32_t>(index));
		break;
	}
	case VansLightType::RECT:
	{
		const auto& lights = m_LightManager.GetRectLights();
		if (index >= static_cast<int>(lights.size())) return false;
		lastIndex = static_cast<int>(lights.size()) - 1;
		releasedTextureSlot = static_cast<int>(lights[index].m_TextureSlot);
		removed = m_LightManager.RemoveRectLight(static_cast<uint32_t>(index));
		break;
	}
	default:
		return false;
	}

	if (!removed)
		return false;
	if (index != lastIndex)
		UpdateLightComponentIndex(lastIndex, index, type);

	if (releasedTextureSlot >= 0 &&
		releasedTextureSlot < static_cast<int>(LIGHT_MAX_RECT_EMISSION_TEXTURE_COUNT))
	{
		VansTexture* emissiveArray = m_RectLightRenderResources.EmissiveArray();
		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (emissiveArray && vkDevice)
		{
			static const uint8_t kBlackPixel[4] = { 0, 0, 0, 0 };
			emissiveArray->UpdateArrayLayerFromPixels(
				vkDevice->GetCommandBuffer(),
				kBlackPixel,
				1,
				1,
				releasedTextureSlot, Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
		}
	}
	return true;
}

bool VansGraphics::VansScene::ApplyRuntimeComponentEnabled(
	Vans::VansComponentHandle component,
	bool effectiveEnabled)
{
	if (!m_RuntimeWorld || !component.IsValid())
		return false;

	switch (component.typeId)
	{
	case Vans::VansRuntimeComponentType_NavigationSurface:
	case Vans::VansRuntimeComponentType_NavigationSource:
	case Vans::VansRuntimeComponentType_NavigationModifier:
	case Vans::VansRuntimeComponentType_NavigationAgent:
		// 这些纯配置组件的 enabled 权威已由 RuntimeWorld 提交；导航同步消费有效状态。
		return m_RuntimeWorld->GetComponentHeader(component)!=nullptr;
	case Vans::VansRuntimeComponentType_Vehicle:
	{
		const auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeVehicleComponent>(component.typeId);
		const auto* vehicle = storage ? storage->Get(component) : nullptr;
		if (!vehicle || !vehicle->vehicle)
			return false;
		const bool actual = vehicle->vehicle->IsSimulationEnabled();
		if (actual == effectiveEnabled)
			return true;
		const auto* header = m_RuntimeWorld->GetComponentHeader(component);
		const auto* owner = header ? m_RuntimeWorld->Entities().Get(header->owner) : nullptr;
		auto* object = owner ? FindObjectByGuid(owner->stableGuid) : nullptr;
		if (auto* facade = object ? object->GetComponent<VansScriptVehicleComponent>() : nullptr)
			facade->MirrorRuntimeEnabledState(header->selfEnabled, actual);
		return false;
	}
	case Vans::VansRuntimeComponentType_Transform:
	case Vans::VansRuntimeComponentType_AudioReverbZone:
	case Vans::VansRuntimeComponentType_AudioVolume:
	case Vans::VansRuntimeComponentType_Video:
	case Vans::VansRuntimeComponentType_DirectionalLight:
	case Vans::VansRuntimeComponentType_PointLight:
	case Vans::VansRuntimeComponentType_SpotLight:
	case Vans::VansRuntimeComponentType_RectLight:
		return true;
	case Vans::VansRuntimeComponentType_Render:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeRenderComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (!runtimeComponent->renderNodes.empty())
		{
			for (auto* renderNode : runtimeComponent->renderNodes)
				if (renderNode) renderNode->SetEnabled(effectiveEnabled);
		}
		else if (runtimeComponent->renderNode)
		{
			runtimeComponent->renderNode->SetEnabled(effectiveEnabled);
		}
		return true;
	}
	case Vans::VansRuntimeComponentType_Physics:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimePhysicsComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->physicsNode)
			runtimeComponent->physicsNode->SetEnabled(effectiveEnabled);
		return true;
	}
	case Vans::VansRuntimeComponentType_Cloth:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeClothComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		return true;
	}
	case Vans::VansRuntimeComponentType_CharacterController:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeCharacterControllerComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->controllerNode)
			runtimeComponent->controllerNode->SetEnabled(effectiveEnabled);
		return true;
	}
	case Vans::VansRuntimeComponentType_Animation:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->animationNode)
			runtimeComponent->animationNode->SetEnabled(effectiveEnabled);
		return true;
	}
	case Vans::VansRuntimeComponentType_Ragdoll:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeRagdollComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->animationNode)
			runtimeComponent->animationNode->SetEnabled(effectiveEnabled);
		return true;
	}
	case Vans::VansRuntimeComponentType_Camera:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeCameraComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->camera)
			runtimeComponent->camera->SetEnabled(effectiveEnabled);
		return true;
	}
	case Vans::VansRuntimeComponentType_Audio:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAudioComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
		if (runtimeComponent->sourceBinding)
		{
			if (auto* voice = runtimeComponent->sourceBinding->GetVoice())
			{
				if (!effectiveEnabled)
					voice->SetVelocity(0.0f, 0.0f, 0.0f);
				voice->SetPlaybackEnabled(effectiveEnabled);
			}
		}
		else if (runtimeComponent->audioNode)
		{
			runtimeComponent->audioNode->SetEnabled(effectiveEnabled);
		}
		return true;
	}
	case Vans::VansRuntimeComponentType_Particle:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeParticleComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;
        m_ParticleManager.Queue(runtimeComponent->instance,
            VansParticleControl::EffectiveEnabled, effectiveEnabled ? 1.0f : 0.0f);
		return true;
	}
	case Vans::VansRuntimeComponentType_UI:
	{
		auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeUIComponent>(component.typeId);
		auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
		if (!runtimeComponent)
			return false;

		if (!VansRuntime::VansUISystem::Get().IsInitialized())
		{
			if (!effectiveEnabled)
				runtimeComponent->openScreens.clear();
			return true;
		}

		if (effectiveEnabled)
		{
			for (const std::string& assetGuid : runtimeComponent->preloadScreenAssetGuids)
				VansRuntime::VansUISystem::Get().PreloadScreen(assetGuid);
			runtimeComponent->openScreens.clear();
			for (const std::string& assetGuid : runtimeComponent->autoOpenScreenAssetGuids)
			{
				auto screen = VansRuntime::VansUISystem::Get().LoadScreen(assetGuid);
				if (screen)
					runtimeComponent->openScreens.push_back(screen->GetHandleId());
			}
		}
		else
		{
			for (std::uint64_t screenId : runtimeComponent->openScreens)
				VansRuntime::VansUISystem::Get().CloseScreen(screenId);
			runtimeComponent->openScreens.clear();
			for (const std::string& assetGuid : runtimeComponent->preloadScreenAssetGuids)
				VansRuntime::VansUISystem::Get().ReleaseScreen(assetGuid);
		}
		return true;
	}
	case Vans::VansRuntimeComponentType_Script:
		return false;
	default:
		return false;
	}
}

bool VansGraphics::VansScene::CopyRuntimeUIOpenScreens(
	Vans::VansComponentHandle component,
	std::vector<std::uint64_t>& outOpenScreens) const
{
	outOpenScreens.clear();
	if (!m_RuntimeWorld || component.typeId != Vans::VansRuntimeComponentType_UI)
		return false;
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeUIComponent>(component.typeId);
	const auto* runtimeComponent = storage ? storage->Get(component) : nullptr;
	if (!runtimeComponent)
		return false;
	outOpenScreens = runtimeComponent->openScreens;
	return true;
}

bool VansGraphics::VansScene::SyncRuntimeScriptComponentFromFacade(
	const std::string& componentGuid,
	const VansLuaScriptComponent& component)
{
	if (!m_RuntimeWorld || componentGuid.empty())
		return false;
	const Vans::VansComponentHandle runtimeComponentHandle = m_RuntimeWorld->FindComponentByGuid(
		componentGuid,
		Vans::VansRuntimeComponentType_Script);
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeScriptComponent>(
		Vans::VansRuntimeComponentType_Script);
	auto* runtimeComponent = storage ? storage->Get(runtimeComponentHandle) : nullptr;
	if (!runtimeComponent)
		return false;
	runtimeComponent->enableRequested = component.m_EnableRequested;
	runtimeComponent->state = ToRuntimeScriptState(component.m_State);
	runtimeComponent->isValid = component.m_IsValid;
	runtimeComponent->hasStarted = component.m_HasStarted;
	return true;
}

bool VansGraphics::VansScene::SyncRuntimeAudioComponentFromFacade(VansScriptAudioComponent& component)
{
	if (!m_RuntimeWorld || component.m_ComponentGuid.empty())
		return false;

	const Vans::VansComponentHandle runtimeComponentHandle = m_RuntimeWorld->FindComponentByGuid(
		component.m_ComponentGuid,
		Vans::VansRuntimeComponentType_Audio);
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAudioComponent>(
		Vans::VansRuntimeComponentType_Audio);
	auto* runtimeComponent = storage ? storage->Get(runtimeComponentHandle) : nullptr;
	if (!runtimeComponent)
		return false;

	runtimeComponent->audioNode = component.m_Source.GetResourceNode();
	runtimeComponent->sourceBinding = &component.m_Source;
	runtimeComponent->assetGuid = component.m_Source.GetSourceName();
	runtimeComponent->coneSettings = component.m_ConeSettings;
	runtimeComponent->dopplerEnabled = component.m_DopplerEnabled;
	runtimeComponent->hasLastAudioPosition = component.m_HasLastAudioPosition;
	runtimeComponent->lastAudioPositionX = component.m_LastAudioPositionX;
	runtimeComponent->lastAudioPositionY = component.m_LastAudioPositionY;
	runtimeComponent->lastAudioPositionZ = component.m_LastAudioPositionZ;
	runtimeComponent->occlusionSettings = component.m_OcclusionSettings;
	runtimeComponent->occlusionState = component.m_OcclusionState;
	return true;
}

bool VansGraphics::VansScene::SwitchRuntimeVideoSource(const std::string& componentGuid,
	const std::string& oldAssetGuid, const std::string& newAssetGuid)
{
	if (!m_RuntimeWorld || componentGuid.empty())
		return false;
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeVideoComponent>(
		Vans::VansRuntimeComponentType_Video);
	auto* component = storage ? storage->Get(m_RuntimeWorld->FindComponentByGuid(
		componentGuid, Vans::VansRuntimeComponentType_Video)) : nullptr;
	if (!component || component->assetGuid != oldAssetGuid ||
		!m_VideoManager.GetByAssetGuid(newAssetGuid))
		return false;
	if (oldAssetGuid == newAssetGuid)
		return true;

	component->assetGuid = newAssetGuid;
	if (auto* previous = m_VideoManager.GetByAssetGuid(oldAssetGuid))
		previous->Pause();
	return true;
}

bool VansScriptVideoComponent::SwitchSource(const std::string& assetGuid)
{
	std::string source = assetGuid;
	if (!m_Scene.SwitchRuntimeVideoSource(m_ComponentGuid, m_AssetGuid, source))
		return false;
	m_AssetGuid.swap(source);
	return true;
}

void VansScriptVideoComponent::Play()
{
	if (auto* video = m_Scene.GetVideoManager()->GetByAssetGuid(m_AssetGuid))
		video->Play();
}

void VansScriptVideoComponent::Pause()
{
	if (auto* video = m_Scene.GetVideoManager()->GetByAssetGuid(m_AssetGuid))
		video->Pause();
}

void VansScriptVideoComponent::Stop()
{
	if (auto* video = m_Scene.GetVideoManager()->GetByAssetGuid(m_AssetGuid))
		video->Stop();
}

bool VansScriptVideoComponent::IsPlaying() const
{
	const auto* video = m_Scene.GetVideoManager()->GetByAssetGuid(m_AssetGuid);
	return video && video->IsPlaying();
}

bool VansScriptVideoComponent::IsPaused() const
{
	const auto* video = m_Scene.GetVideoManager()->GetByAssetGuid(m_AssetGuid);
	return video && video->IsReady() && !video->IsPlaying();
}

bool VansGraphics::VansScene::SyncRuntimeParticleComponentFromFacade(VansScriptParticleComponent& component)
{
	if (!m_RuntimeWorld || component.m_ComponentGuid.empty())
		return false;

	const Vans::VansComponentHandle runtimeComponentHandle = m_RuntimeWorld->FindComponentByGuid(
		component.m_ComponentGuid,
		Vans::VansRuntimeComponentType_Particle);
	auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeParticleComponent>(
		Vans::VansRuntimeComponentType_Particle);
	auto* runtimeComponent = storage ? storage->Get(runtimeComponentHandle) : nullptr;
	if (!runtimeComponent)
		return false;

	runtimeComponent->assetGuid = component.m_ParticleAssetGuid;
	runtimeComponent->instance = component.m_Instance;
	runtimeComponent->playOnAwake = component.m_PlayOnAwake;
	runtimeComponent->hasWorldPositionOverride = component.m_HasWorldPositionOverride;
	runtimeComponent->worldPositionOverrideX = component.m_WorldPositionOverride.x;
	runtimeComponent->worldPositionOverrideY = component.m_WorldPositionOverride.y;
	runtimeComponent->worldPositionOverrideZ = component.m_WorldPositionOverride.z;
	return true;
}

bool VansGraphics::VansScene::QueueDestroyEntity(VansScriptObject* obj)
{
    if (!obj || obj->m_EntityGuid.empty())
        return false;

    const auto liveIt = std::find(m_SceneObjects.begin(), m_SceneObjects.end(), obj);
    if (liveIt == m_SceneObjects.end())
        return false;

    if (std::find(m_PendingEntityDestructionGuids.begin(),
                  m_PendingEntityDestructionGuids.end(),
                  obj->m_EntityGuid) == m_PendingEntityDestructionGuids.end())
    {
        m_PendingEntityDestructionGuids.push_back(obj->m_EntityGuid);
    }
    return true;
}

Vans::VansProjectileSceneBackend VansGraphics::VansScene::MakeProjectileSceneBackend(
	const Vans::VansAssetObjectRepository& repository)
{
	return {
		[this, &repository](const Vans::VansProjectileSpawnRequest& request, std::string& error)
		{ return SpawnPhysicsInstance(request, repository, error); },
		[this](Vans::VansEntityHandle entity)
		{
			const auto* record = m_RuntimeWorld ? m_RuntimeWorld->Entities().Get(entity) : nullptr;
			return record && QueueDestroyEntity(FindObjectByGuid(record->stableGuid));
		},
		[this](Vans::VansEntityHandle owner, const std::string& object, const std::string& animation,
			const std::string& socket, std::string& error)
		{
			const auto* record = m_RuntimeWorld ? m_RuntimeWorld->Entities().Get(owner) : nullptr;
			Vans::VansSceneParentReference parent;
			parent.kind = Vans::VansSceneParentKind::Socket;
			if (!record || !Vans::VansAssetGuid::TryParse(record->stableGuid, parent.entityGuid)
				|| !Vans::VansAssetGuid::TryParse(animation, parent.animationComponentGuid)
				|| !Vans::VansAssetGuid::TryParse(socket, parent.anchorGuid)
				|| !BindEntityToAnimationAttachmentProfileByGuid(object, parent))
			{ error = "Socket attachment profile could not be applied"; return false; }
			return true;
		}
	};
}

Vans::VansEntityHandle VansGraphics::VansScene::SpawnPhysicsInstance(
	const Vans::VansProjectileSpawnRequest& request,
	const Vans::VansAssetObjectRepository& repository, std::string& error)
{
	VANS_ASSERT_MAIN_THREAD();
	VansScriptObject* sourceObject = FindObjectByGuid(request.source);
	VansRenderNode* source = sourceObject ? FindPrimaryRenderNodeByEntityGuid(request.source) : nullptr;
	if (!m_RuntimeWorld || m_LoadMode != VansSceneLoadMode::Runtime || !source || !source->m_Mesh
		|| !source->m_Material || source->m_AnimationEnabled || source->m_HasSkeletonBone
		|| !Vans::VansTransformStore::IsAllocated(source->m_TransformID)
		|| (source->GetNodeType() != OPAQUE_NODE && source->GetNodeType() != FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE
			&& source->GetNodeType() != TRANSPARENT_NODE))
	{ error = "Physics instance requires a loaded static mesh renderer in a runtime scene"; return {}; }
	// 事件消费在下一次动画求值前进行。先复制上帧最终的世界姿态，归位操作不能改变此快照。
	const Vans::VansTransform pose = Vans::VansTransformStore::Read(source->m_TransformID);
	if (pose.m_Scale.x <= 0 || pose.m_Scale.y <= 0 || pose.m_Scale.z <= 0)
	{ error = "Physics instance requires positive world scale"; return {}; }
	const glm::vec3 boundsMin = source->m_Mesh->GetLocalBoundsMin();
	const glm::vec3 boundsMax = source->m_Mesh->GetLocalBoundsMax();
	if (glm::any(glm::lessThanEqual(boundsMax - boundsMin, glm::vec3(0))))
	{ error = "Physics instance mesh bounds are empty"; return {}; }
	const uint32_t slot = AllocateTransformSlot();
	if (slot == UINT32_MAX) { error = "Scene transform capacity exhausted"; return {}; }
	// 与场景销毁相同的结构变更屏障，避免渲染线程仍遍历上一帧的共享数据。
	if (m_RenderThreadTransactionExecutor && !ExecuteRenderThreadTransaction(std::make_unique<SceneEntityDestructionBarrier>()))
	{ m_TransformSlotAllocator.FreeSlot(slot); error = "Render structural mutation barrier failed"; return {}; }
	std::unique_ptr<VansRenderNode> render;
	if (source->GetNodeType() == TRANSPARENT_NODE)
		render = std::make_unique<VansTransparentRenderNode>(source->m_Device, source->GetNodeType());
	else
	{
		auto common = std::make_unique<VansCommonRenderNode>(source->m_Device, source->GetNodeType());
		if (const auto* original = dynamic_cast<VansCommonRenderNode*>(source))
		{ common->SetSupportShadow(original->m_SupportShadow); common->SetShadowCasterMask(original->m_ShadowCasterMask); }
		render = std::move(common);
	}
	const std::string guid = Vans::VansAssetGuid::New().ToString();
	render->m_EntityGuid = guid;
	render->SetName(sourceObject->m_ObjectName + "_Projectile_" + guid.substr(0, 8));
	render->SetMesh(source->m_Mesh);
	render->m_SourceMesh = source->m_SourceMesh;
	render->m_SubmeshIndex = source->m_SubmeshIndex;
	render->SetMaterial(source->m_Material);
	render->SetRayTracingEnabled(source->m_RayTracingEnabled);
	render->SetTransformSlot(static_cast<int>(slot));
	render->SetTransformData(pose.m_Position, pose.m_Rotation, pose.m_Scale);
	auto body = std::make_unique<VansEngine::VansPhysicsNode>();
	const auto properties = Vans::VansBuildProjectilePhysicsProperties(request, boundsMin, boundsMax, pose.m_Scale);
	body->SetName(render->m_NodeName);
	body->Initialize(properties, render->m_TransformID);
	if (!body->HasActor())
	{ body.reset(); m_TransformSlotAllocator.FreeSlot(slot); error = "Dynamic physics actor creation failed"; return {}; }
	render->CreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
	auto object = std::make_unique<VansScriptObject>();
	object->m_EntityGuid = guid;
	object->m_ObjectName = render->m_NodeName;
	object->m_ModelAssetGuid = sourceObject->m_ModelAssetGuid;
	object->m_TransformID = render->m_TransformID;
	auto* renderComponent = new VansScriptRenderComponent();
	renderComponent->m_ComponentName = "render";
	renderComponent->m_ComponentGuid = Vans::VansAssetGuid::New().ToString();
	renderComponent->m_RenderNode = render.get();
	object->AddComponent(renderComponent);
	auto* physicsComponent = new VansScriptPhysicsComponent();
	physicsComponent->m_ComponentName = "physics";
	physicsComponent->m_ComponentGuid = Vans::VansAssetGuid::New().ToString();
	physicsComponent->m_PhysicsNode = body.get();
	object->AddComponent(physicsComponent);
	VansScriptParticleComponent* particleComponent = nullptr;
	if (request.particle)
	{
		auto config = *request.particle;
		config.playOnAwake = false;
		VansSceneParticleReservation particleReservation =
			VansSceneParticleComponentBuilder::Reserve(*this, config, repository);
		VansSceneParticleBuildResult particleBuild;
		if (particleReservation.IsValid())
		{
			particleBuild = VansSceneParticleComponentBuilder::Build(
				*object, config, particleReservation, []() {});
		}
		if (!particleBuild.success || !particleBuild.component ||
			!particleBuild.component->GetRuntime())
		{
			physicsComponent->m_PhysicsNode = nullptr;
			body.reset();
			m_TransformSlotAllocator.FreeSlot(slot);
			error = particleReservation.Error().empty()
				? particleBuild.error : particleReservation.Error();
			return {};
		}
		particleComponent = particleBuild.component;
		particleComponent->m_ComponentName = "particle";
		particleComponent->m_ComponentGuid = Vans::VansAssetGuid::New().ToString();
		particleComponent->m_PlayOnAwake = request.particle->playOnAwake;
		m_ParticleManager.SetEmitterPositionLocal(particleComponent->m_Instance,
			(boundsMin + boundsMax) * 0.5f);
		m_ParticleManager.SetOwnerWorldTransform(particleComponent->m_Instance,
			render->GetTransformMatrix());
		if (particleComponent->m_PlayOnAwake) particleComponent->Play();
		particleComponent->Control(VansParticleControl::DeferFirstUpdate);
	}
	m_RuntimeWorld->Commands().CreateEntity({guid, object->m_ObjectName, {}, true});
	m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::RuntimeFrame);
	const auto entity = m_RuntimeWorld->Entities().FindByGuid(guid);
	m_RuntimeWorld->Commands().AddTransformComponent(entity, Vans::VansAssetGuid::New().ToString(), object->m_TransformID, true);
	m_RuntimeWorld->Commands().AddRenderComponent(entity, renderComponent->m_ComponentGuid, render.get(), {}, true);
	m_RuntimeWorld->Commands().AddPhysicsComponent(entity, physicsComponent->m_ComponentGuid, body.get(), true);
	if (particleComponent)
		m_RuntimeWorld->Commands().AddParticleComponent(entity, particleComponent->m_ComponentGuid,
			particleComponent->m_ParticleAssetGuid,
			particleComponent->m_Instance, particleComponent->m_PlayOnAwake,
			false, 0, 0, 0, true);
	m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::RuntimeFrame);
	RegistRenderNode(render.get(), render->GetNodeType());
	m_PhysicsNodes.push_back(body.release());
	object->BindComponentMembershipRevision(m_SceneComponentMembershipRevision);
	m_SceneObjects.push_back(object.release());
	++m_SceneObjectCollectionGeneration;
	VANS_LOG("[Projectile] Spawned entity=" << guid << " source=" << request.source
		<< " position=" << pose.m_Position.x << "," << pose.m_Position.y << "," << pose.m_Position.z
		<< " velocity=" << request.velocity.x << "," << request.velocity.y << "," << request.velocity.z
		<< " restitution=" << request.restitution << " combine=" << request.restitutionCombine
		<< " particle=" << (request.particle ? request.particle->assetGuid : "none"));
	render.release();
	return entity;
}

void VansGraphics::VansScene::FlushPendingEntityDestructions()
{
    if (m_PendingEntityDestructionGuids.empty())
        return;

	// Frame N-1 may still reference render nodes and GPU allocations owned by
	// these entities.  Keep the pending list intact unless the ordered render
	// stream and the GPU have both reached a safe structural-mutation point.
	if (m_RenderThreadTransactionExecutor != nullptr &&
		!ExecuteRenderThreadTransaction(
			std::make_unique<SceneEntityDestructionBarrier>()))
	{
		VANS_LOG_ERROR("[VansScene] Could not synchronize deferred entity destruction with RenderThread.");
		return;
	}

    auto pending = std::move(m_PendingEntityDestructionGuids);
    m_PendingEntityDestructionGuids.clear();
    for (const std::string& guid : pending)
    {
        if (VansScriptObject* obj = FindObjectByGuid(guid))
            DestroyEntity(obj);
    }
}

bool VansGraphics::VansScene::DestroyEntity(VansScriptObject* obj)
{
    return DestroyEntities({obj});
}

bool VansGraphics::VansScene::DestroyEntities(const std::vector<VansScriptObject*>& entities)
{
    if (!m_RuntimeWorld || entities.empty())
        return false;
    std::unordered_set<std::string> guids;
    std::vector<Vans::VansEntityHandle> handles;
    handles.reserve(entities.size());
    for (const auto* entity : entities)
    {
        if (!entity || entity->m_EntityGuid.empty() || !guids.insert(entity->m_EntityGuid).second)
            return false;
        const auto handle = m_RuntimeWorld->Entities().FindByGuid(entity->m_EntityGuid);
        if (!handle.IsValid())
            return false;
        handles.push_back(handle);
    }

    // 在释放场景对象前，一次性退役整个批次对应的光追拓扑。
    if (m_SceneState == VansSceneState::Ready && m_RayTracingGeometry)
    {
        VansRayTracingGeometryEdits edits;
        for (auto* node : m_OpaqueRenderNodes)
            if (node && guids.count(node->m_EntityGuid.empty() ? node->m_ParentEntityGuid : node->m_EntityGuid) &&
                m_RayTracingGeometry->meshIndices.count(node))
                edits.removedNodes.insert(node);
        std::string error;
        if (!edits.removedNodes.empty() && !ReplaceRayTracingGeometry(edits, error))
        {
            VANS_LOG_ERROR("[Scene] Entity removal rejected; previous geometry retained: " << error);
            return false;
        }
    }

    for (std::size_t i = 0; i < entities.size(); ++i)
        DestroyEntityAfterGeometryRetired(entities[i], handles[i]);
    return true;
}

void VansGraphics::VansScene::DestroyEntityAfterGeometryRetired(
    VansScriptObject* obj, Vans::VansEntityHandle runtimeEntity)
{
    const std::string name = obj->m_ObjectName;
    const std::string guid = obj->m_EntityGuid;
    RetireCloth(guid);
    RemoveHairPhysics(guid);

    // ══════════════════════════════════════════════════════════════════════════════
    //  0. 清除编辑器选中状态（必须在任意 delete 之前，防止悬垂比较）
    // ══════════════════════════════════════════════════════════════════════════════

    // ══════════════════════════════════════════════════════════════════════════════
    //  1. 解除 Transform Graph 关联
    // ══════════════════════════════════════════════════════════════════════════════
    if (m_TransformGraph.HasParent(obj->m_TransformID))
        m_TransformGraph.ClearParent(obj->m_TransformID);

    // 将以本实体为 parent 的子节点提升为根节点
    {
        std::vector<uint32_t> childrenToReparent;
        for (const auto& link : m_TransformGraph.GetAllLinks())
            if (link.parentTransformId == obj->m_TransformID)
                childrenToReparent.push_back(link.childTransformId);
        for (uint32_t childID : childrenToReparent)
            m_TransformGraph.ClearParent(childID);
    }

    // ══════════════════════════════════════════════════════════════════════════════
    //  2. 从 RuntimeWorld typed component 收集底层 Node 指针与场景级索引。
    //     必须在 delete obj 与 RuntimeWorld destroy 之前完成，避免 wrapper/facade
    //     析构或 typed storage 删除后再访问悬垂指针。
    // ══════════════════════════════════════════════════════════════════════════════
    RuntimeSceneDestroyReferences destroyRefs;
    const uint32_t                           releasedOwnedTransformID = obj->ReleaseOwnedTransform();
    bool                                     ownsTransform = releasedOwnedTransformID != UINT32_MAX;
    uint32_t                                 transformID   = ownsTransform ? releasedOwnedTransformID : obj->m_TransformID;

	destroyRefs = CollectRuntimeSceneDestroyReferences(*m_RuntimeWorld, runtimeEntity);
	if (destroyRefs.skeletonInstance.IsValid())
		m_SkeletonAnchorRegistry.UnregisterInstance(destroyRefs.skeletonInstance);

    VansGraphics::VansRenderNode*            renderNode   = destroyRefs.renderNode;
    VansGraphics::VansAnimationNode*         animNode     = destroyRefs.animationNode;
    VansEngine::VansPhysicsNode*             physicsNode  = destroyRefs.physicsNode;
    VansEngine::VansCharacterControllerNode* cctNode      = destroyRefs.characterControllerNode;
    // The facade can already own the vehicle while typed publication is still pending.
    const auto* vehicleFacade = obj->GetComponent<VansScriptVehicleComponent>();
    const auto* ownedVehicle = vehicleFacade ? vehicleFacade->m_Vehicle : destroyRefs.vehicle;
    auto* vehicleNode = ownedVehicle == m_Vehicle ? m_Vehicle : nullptr;
    if (vehicleNode)
    {
        m_RuntimeWorld->SetPostCommitObserver({});
        vehicleNode->SetSimulationEnabled(false);
    }
    bool                                     hasRagdoll   = destroyRefs.hasRagdoll;
    int dlightIdx = destroyRefs.directionalLightIndex;
    int plightIdx = destroyRefs.pointLightIndex;
    int slightIdx = destroyRefs.spotLightIndex;
    int rlightIdx = destroyRefs.rectLightIndex;

    // ══════════════════════════════════════════════════════════════════════════════
    //  3. 从 m_SceneObjects 移除，delete obj
    //
    //  VansScriptObject 析构函数会逐一 delete m_Components（wrapper 层）。
    //  底层 Node（RenderNode / PhysicsNode 等）不受影响——wrapper 只持非拥有指针。
    // ══════════════════════════════════════════════════════════════════════════════
    auto sit = std::find(m_SceneObjects.begin(), m_SceneObjects.end(), obj);
    if (sit != m_SceneObjects.end())
    {
        m_SceneObjects.erase(sit);
		++m_SceneObjectCollectionGeneration;
	}
    delete obj;     // 析构删除所有 VansScriptComponent wrapper
    obj = nullptr;  // 置空防止后续误用
	m_RuntimeWorld->Commands().DestroyEntity(
		runtimeEntity,
		Vans::VansDestroyChildrenPolicy::ReparentToRoot);
	m_RuntimeWorld->CommitCommands(Vans::VansRuntimeCommandCommitPoint::RuntimeFrame);

    // ══════════════════════════════════════════════════════════════════════════════
    //  4. 持物理锁：清理 Ragdoll / Vehicle / CCT / Cloth / Physics
    // ══════════════════════════════════════════════════════════════════════════════
    {
        auto& physSys = VansEngine::VansPhysicsSystem::GetInstance();
        std::lock_guard<std::mutex> lock(physSys.GetSimulationMutex());

        // 4a. Ragdoll（依赖 animNode，必须在 PhysicsNode 之前）
        if (hasRagdoll && animNode)
            VansEngine::VansRagdollSystem::GetInstance().DestroyRagdollLocked(
				animNode->GetRagdollKey());

        // 4b. Vehicle（场景级单例）
        if (vehicleNode) { delete vehicleNode; m_Vehicle = nullptr; }

        // 4c. CharacterController（先 Release PhysX controller，再 delete node）
        if (cctNode)
        {
            auto ci = std::find(m_CharControllerNodes.begin(),
                                m_CharControllerNodes.end(), cctNode);
            if (ci != m_CharControllerNodes.end())
            {
                cctNode->Release();
                delete cctNode;
                m_CharControllerNodes.erase(ci);
            }
        }

        // 4e. Physics（析构函数自动从 PxScene remove actor）
        if (physicsNode)
        {
            auto pi = std::find(m_PhysicsNodes.begin(), m_PhysicsNodes.end(), physicsNode);
            if (pi != m_PhysicsNodes.end())
            {
                physicsNode->ShutdownLocked();
                delete physicsNode;
                m_PhysicsNodes.erase(pi);
            }
        }
    } // ─── 释放 SimulationMutex ────────────────────────────────────────

    // ══════════════════════════════════════════════════════════════════════════════
    //  4.5. MultiMeshGroup 清理（必须在 delete renderNode 之前）
    //
    //  当前 CreateEntity 仅支持单 Mesh 实体（v0.4.2 范围边界），
    //  但场景加载（ExpandMultiMeshToRenderNodes）会产生 multi-mesh 实体。
    //  若 DestroyEntity 作用于 multi-mesh 实体，必须清理 group 元数据
    //  和非首子节点（VansScriptRenderComponent 仅持有 childNodes[0]）。
    // ══════════════════════════════════════════════════════════════════════════════
    if (renderNode && !renderNode->m_ParentGroupKey.empty())
    {
        auto groupIt = m_MultiMeshGroups.find(renderNode->m_ParentGroupKey);
        if (groupIt != m_MultiMeshGroups.end())
        {
            const auto& group = groupIt->second;

			// 每个 child 注册一次 submesh lookup；必须在删除 child 前读取其 Mesh。
			for (VansRenderNode* childNode : group.childNodes)
				if (childNode && childNode->m_SourceMesh && childNode->m_Mesh)
					m_AssetRegistry.RemoveSceneSubMesh(childNode->m_Mesh);

            // 非首子节点：不在组件扫描范围内，需显式清理
            for (auto* childNode : group.childNodes)
            {
                if (childNode && childNode != renderNode)
                {
					ReleaseMainRenderProxyBinding(childNode, m_PendingRenderMutations);
                    if (childNode->m_TransfromIndex >= 0)
                    {
                        m_TransformSlotAllocator.FreeSlot(
                            static_cast<uint32_t>(childNode->m_TransfromIndex));
                        childNode->SetTransformSlot(-1);
                    }
                    DestroyRegisteredRenderNode(childNode);
                }
            }

            if (group.ownsSharedTransform)
                Vans::VansTransformStore::Release(group.sharedTransformID);

            m_MultiMeshGroups.erase(groupIt);
            RebuildAssetLookup();
        }
    }

    // ══════════════════════════════════════════════════════════════════════════════
    //  5. 清理 RenderNode（必须在 AnimationNode 之前）
    //
    //  核心顺序约束：
    //    VansCommonRenderNode 的 DescriptorSet (Set 3 Animation) 引用
    //    VansAnimationNode 管理的 GPU bone buffer。
    //    必须先 delete renderNode（释放 DescriptorSet / vkFreeDescriptorSets），
    //    再 delete animNode（销毁 GPU bone buffer），否则 Vulkan 验证层报错。
    // ══════════════════════════════════════════════════════════════════════════════
    if (renderNode)
    {
		ReleaseMainRenderProxyBinding(renderNode, m_PendingRenderMutations);
		if (renderNode->m_ParentGroupKey.empty() && renderNode->m_SourceMesh && renderNode->m_Mesh)
			m_AssetRegistry.RemoveSceneSubMesh(renderNode->m_Mesh);
        // 5a. 回收 SSBO 槽位，置 -1 防止下一帧 UpdateModelData 悬垂写入
        if (renderNode->m_TransfromIndex >= 0)
        {
            m_TransformSlotAllocator.FreeSlot(
                static_cast<uint32_t>(renderNode->m_TransfromIndex));
            renderNode->SetTransformSlot(-1);
        }

        DestroyRegisteredRenderNode(renderNode);
        renderNode = nullptr;
    }

    // ══════════════════════════════════════════════════════════════════════════════
    //  6. 清理 AnimationNode + AnimationController（在 RenderNode 之后）
    // ══════════════════════════════════════════════════════════════════════════════
    if (animNode)
    {
		// Hair may belong to a separately authored child which survives removal
		// of its animation owner. Release its borrowed binding before that owner.
		std::vector<std::string> dependentHair;
		for (const auto& hair : m_HairPhysics)
			if (hair.second->sourceDeformation.poseSource == animNode)
				dependentHair.push_back(hair.first);
		for (const auto& hairGuid : dependentHair)
		{
			auto* hairNode = m_HairPhysics.at(hairGuid)->renderNode;
			RemoveHairPhysics(hairGuid);
			if (hairNode)
			{
				hairNode->SetVertexDeformationState({});
				hairNode->SetSkeletonBoneEnabled(false);
				hairNode->SetAnimationEnabled(false);
				hairNode->RecreateDescriptorSets(m_Camera, m_LightManager, m_MaterialManager);
			}
		}
		m_ExternallyDrivenAnimationNodes.erase(animNode);
		// RenderCore 先释放该动画的 GPU binding，再删除拥有 Controller 的 CPU Node。
		m_AnimationRenderBindings.erase(animNode);
		auto ai = std::find(m_AnimationNodes.begin(), m_AnimationNodes.end(), animNode);
        if (ai != m_AnimationNodes.end()) { delete animNode; m_AnimationNodes.erase(ai); }
    }

    // ══════════════════════════════════════════════════════════════════════════════
    //  7. 清理 Light Components；Manager 负责紧凑存储，Scene 只同步外部索引。
    // ══════════════════════════════════════════════════════════════════════════════
    if (dlightIdx >= 0)
		RemoveLightByIndex(dlightIdx, VansLightType::DIRECTIONAL);
    if (plightIdx >= 0)
		RemoveLightByIndex(plightIdx, VansLightType::POINT);
    if (slightIdx >= 0)
		RemoveLightByIndex(slightIdx, VansLightType::SPOT);
    if (rlightIdx >= 0)
		RemoveLightByIndex(rlightIdx, VansLightType::RECT);

    // ══════════════════════════════════════════════════════════════════════════════
    //  8. 回收 Transform Store ID（仅限无 RenderNode 的纯物理/相机实体）
    //
    //  当存在 RenderNode 时（m_OwnsTransform==false on obj），
    //  renderNode->m_OwnsTransform==true，其析构函数（Step 5c）已调用
    //  Vans::VansTransformStore::Release(m_TransformID)。外部不可重复调用。
    //
    //  当实体无 RenderNode（纯物理实体，obj 原本拥有 transform）时，
    //  DestroyEntity 已在 delete obj 前通过 ReleaseOwnedTransform() 接管所有权，
    //  因此此处是唯一释放点。
    // ══════════════════════════════════════════════════════════════════════════════
    if (ownsTransform && renderNode == nullptr)
        Vans::VansTransformStore::Release(transformID);

    VANS_LOG("[Scene] DestroyEntity: '" << name
        << "' active=" << m_TransformSlotAllocator.GetActiveCount());
}

namespace
{
bool SameScopedPostProcess(const VansGraphics::VansPostProcessProfile& a,
    const VansGraphics::VansPostProcessProfile& b)
{
    for (const auto& field : VansGraphics::VansPostProcessFields())
        if (field.Read(a) != field.Read(b)) return false;
    return true;
}
}
bool VansGraphics::VansScene::BeginPostProcessOverride(const std::string& owner,
    std::uint64_t& token, VansPostProcessProfile& base, std::string& error)
{
    error.clear();
    if (owner.empty() || m_PostProcessOverride.active)
    { error = "Post-process owner unavailable or already active"; return false; }
    m_PostProcessOverride.active = true;
    m_PostProcessOverride.owner = owner;
    m_PostProcessOverride.token = ++m_PostProcessOverrideSerial;
    m_PostProcessOverride.base = m_PostProcessProfile;
    m_PostProcessOverride.last = m_PostProcessProfile;
    token = m_PostProcessOverride.token; base = m_PostProcessProfile;
    return true;
}
bool VansGraphics::VansScene::CheckPostProcessOverride(const std::string& owner,
    std::uint64_t token, std::string& error)
{
    if (!m_PostProcessOverride.active || owner != m_PostProcessOverride.owner ||
        token != m_PostProcessOverride.token)
    { error = "Stale or foreign post-process token"; return false; }
    if (!SameScopedPostProcess(m_PostProcessProfile, m_PostProcessOverride.last))
    {
        // Preserve externally changed author fields, remove only our untouched transient fields.
        auto rebased = m_PostProcessProfile;
        for (const auto& field : VansPostProcessFields())
            if (field.Read(m_PostProcessProfile) == field.Read(m_PostProcessOverride.last))
                field.Write(rebased, field.Read(m_PostProcessOverride.base));
        m_PostProcessProfile = rebased;
        m_PostProcessOverride = {};
        error = "Post-process owner invalidated by external profile change";
        return false;
    }
    return true;
}
bool VansGraphics::VansScene::UpdatePostProcessOverride(const std::string& owner,
    std::uint64_t token, const VansPostProcessProfile& value, std::string& error)
{
    if (!CheckPostProcessOverride(owner, token, error) || !VansValidatePostProcessProfile(value, error)) return false;
    auto output = m_PostProcessProfile;
    for (const auto& field : VansPostProcessFields())
        field.Write(output, field.Read(value));
    m_PostProcessProfile = output; m_PostProcessOverride.last = output;
    return true;
}
bool VansGraphics::VansScene::ReleasePostProcessOverride(const std::string& owner,
    std::uint64_t token, std::string& error)
{
    if (!CheckPostProcessOverride(owner, token, error)) return false;
    for (const auto& field : VansPostProcessFields())
        field.Write(m_PostProcessProfile, field.Read(m_PostProcessOverride.base));
    m_PostProcessOverride = {};
    return true;
}
void VansGraphics::VansScene::ClearPostProcessOverride()
{
    if (m_PostProcessOverride.active)
    {
        std::string error;
        ReleasePostProcessOverride(m_PostProcessOverride.owner, m_PostProcessOverride.token, error);
    }
    m_PostProcessOverride = {};
}

