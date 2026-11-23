#include "VansScene.h"
#include "SceneBuild/VansSceneCrowdRuntime.h"
#include "VansSceneHairPhysics.h"
#include "VansSceneCloth.h"
#include "WeatherCore/VansSurfaceWeatherFrameGPU.h"
#include "Animation/VansAnimationRenderBinding.h"
#include "AtmosphereCore/VansNearMediaSystem.h"
#include "Decal/VansImpactDecalSystem.h"
#include "GICore/VansGIWorld.h"
#include "VansMainCameraVisibility.h"
#include "VansShaderManager.h"
#include "VulkanCore/VansShader.h"
#include "Lod/VansLodSelection.h"
#include "PcgCore/VansPcgSplineFieldResources.h"
#include "SceneBuild/VansSceneProjectResourceBuilder.h"
#include "TerrainCore/VansTerrain.h"
#include "TerrainCore/VansTerrainRvtFeedback.h"
#include "VegetationCore/VansVegetationCollection.h"
#include "VegetationCore/VansVegetationSystem.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "WaterCore/VansWaterSystem.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../GameplayActionCore/VansGameplayRuntime.h"
#include "../GameplayActionAdapters/Character/VansAnimationEventActionService.h"
#include "../ParticleCore/VansParticleRuntime.h"
#include "../PhysicsCore/VansPhysics.h"
#include "../PhysicsCore/VansPhysicsNode.h"
#include "../RuntimeCore/VansFramePhase.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../SceneRuntime/VansRuntimeWorld.h"
#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

bool VansGraphics::VansScene::RefreshMainRenderProxySources(const RuntimeRenderStorage* renderStorage)
{
	const auto* entities = m_RuntimeWorld ? &m_RuntimeWorld->Entities() : nullptr;
	const auto entityRevision = entities ? entities->GetLookupRevision() : 0;
	const auto componentRevision = renderStorage ? renderStorage->GetStructureRevision() : 0;
	if (!m_MainRenderProxySourcesDirty && m_MainRenderProxyEntityRevision == entityRevision &&
		m_MainRenderProxyComponentRevision == componentRevision)
		return false;

	for (auto& entry : m_MainRenderProxyBindings)
		entry.second.presentInSources = false;
	m_MainRenderProxySources.clear();
	m_MainRenderProxySources.reserve(m_OpaqueRenderNodes.size() + m_HairRenderNodes.size() +
		m_ForwardOpaquePreAtmosphereRenderNodes.size() + m_TransParentRenderNodes.size() + m_DecalRenderNodes.size());

	// 场景装配先建节点、后发布组件。等结构事务完成后再解析作者 GUID，
	// 并保持五类分桶中的原始顺序及重复节点语义。
	const auto append = [&](const auto& nodes, VansMainCameraCullClass cullClass) {
		for (auto* node : nodes)
		{
			if (!node)
				continue;
			auto& binding = m_MainRenderProxyBindings.try_emplace(node).first->second;
			const bool first = !binding.presentInSources;
			if (first)
			{
				binding.presentInSources = true;
				binding.ownerEntity = entities
					? entities->FindByGuid(node->m_EntityGuid.empty() ? node->m_ParentEntityGuid : node->m_EntityGuid)
					: Vans::VansEntityHandle{};
				binding.renderComponent = {};
				if (renderStorage && binding.ownerEntity.IsValid())
				{
					const auto primary = renderStorage->FindFirstOwnedBy(binding.ownerEntity);
					const auto* render = renderStorage->Get(primary);
					if (render && (render->renderNode == node ||
						std::find(render->renderNodes.begin(), render->renderNodes.end(), node) != render->renderNodes.end()))
						binding.renderComponent = primary;
				}
			}
			// unordered_map 扩容不使现有元素引用失效。
			m_MainRenderProxySources.push_back({node, &binding, cullClass, first});
		}
	};
	append(m_OpaqueRenderNodes, VansMainCameraCullClass::Opaque);
	append(m_HairRenderNodes, VansMainCameraCullClass::Hair);
	append(m_ForwardOpaquePreAtmosphereRenderNodes, VansMainCameraCullClass::ForwardOpaquePreAtmosphere);
	append(m_TransParentRenderNodes, VansMainCameraCullClass::Transparent);
	append(m_DecalRenderNodes, VansMainCameraCullClass::Decal);
	m_MainRenderProxyEntityRevision = entityRevision;
	m_MainRenderProxyComponentRevision = componentRevision;
	m_MainRenderProxySourcesDirty = false;
	return true;
}

void VansGraphics::VansScene::ReleaseStaleMainRenderProxyBindings(VansRenderMutationBatch& mutations)
{
	for (auto it = m_MainRenderProxyBindings.begin(); it != m_MainRenderProxyBindings.end();)
	{
		if (it->second.presentInSources)
		{
			++it;
			continue;
		}
		mutations.AddDestroy(it->second.handle);
		if (!m_RenderProxyHandleAllocator.Release(it->second.handle))
			VANS_LOG_ERROR("[VansScene] Failed to release stale render proxy handle.");
		it = m_MainRenderProxyBindings.erase(it);
	}
}

void VansGraphics::VansScene::CaptureMainRenderProxyBinding(
	const MainRenderProxySource& source,
	const std::vector<std::uint32_t>& drivenEntities,
	const RuntimeRenderStorage* renderStorage,
	VansRenderMutationBatch& mutations)
{
	VANS_ASSERT_MAIN_THREAD();
	auto* node = source.node;
	auto& binding = *source.binding;
	const auto cullClass = source.cullClass;

	// 节点自身开关与 RuntimeWorld 的实体层级/组件开关共同决定本帧代理；
	// 只发布派生值，不向节点回写，避免覆盖作者可见性或另建启用状态 owner。
	bool enabled = node->IsEnabled();
	const auto owner = binding.ownerEntity;
	if (enabled && owner.IsValid())
	{
		enabled = m_RuntimeWorld->Entities().IsHierarchyActive(owner);
		if (enabled && binding.renderComponent.IsValid())
			enabled = renderStorage->GetHeader(binding.renderComponent)->effectiveEnabled;
	}
	const auto transformSlot = node->m_TransfromIndex >= 0
		? static_cast<std::uint32_t>(node->m_TransfromIndex)
		: VANS_INVALID_RENDER_TRANSFORM_SLOT;
	if (enabled)
		node->UpdateWorldBoundsFromTransform();
	std::uint32_t spatialViews = 0;
	const auto isAnimatedMesh = [](const VansMesh* mesh) {
		return mesh && (mesh->m_HasAnimation || mesh->m_HasNodeTransformAnimation);
	};
	const bool driven = owner.index < drivenEntities.size() &&
		drivenEntities[owner.index] == owner.generation;
	if (enabled && binding.renderComponent.IsValid() && node->m_Mesh &&
		cullClass != VansMainCameraCullClass::Hair && cullClass != VansMainCameraCullClass::Decal &&
		!driven && !node->m_HasSkeletonBone && !node->m_AnimationEnabled && !node->BuildVertexFeatureMask() &&
		!isAnimatedMesh(node->m_Mesh) && !isAnimatedMesh(node->m_SourceMesh))
	{
		spatialViews = VansRenderSpatialCamera;
		if (cullClass == VansMainCameraCullClass::Opaque &&
			static_cast<const VansCommonRenderNode*>(node)->m_SupportShadow)
			spatialViews |= VansRenderSpatialCascade;
	}
	const auto boundedViews = spatialViews != 0 && node->HasWorldBounds() ? spatialViews : 0u;
	const auto boundsRevision = boundedViews != 0 ? node->GetTransformBoundsRevision() : 0u;
	if (binding.handle.IsValid() && binding.transformSlot == transformSlot && binding.enabled == enabled &&
		binding.spatialViews == spatialViews && binding.spatialBoundsRevision == boundsRevision &&
		(spatialViews == 0 || binding.spatialDebugName == node->m_NodeName))
		return;

	VansRenderProxyStaticData staticData{transformSlot, enabled};
	staticData.spatial.views = spatialViews;
	staticData.spatial.boundedViews = boundedViews;
	if (boundedViews != 0)
		staticData.spatial.bounds = node->GetWorldBounds();
	if (spatialViews != 0)
		staticData.spatialDebugName = node->m_NodeName;
	binding.spatialDebugName = staticData.spatialDebugName;
	if (!binding.handle.IsValid())
	{
		binding.handle = m_RenderProxyHandleAllocator.Allocate();
		mutations.AddCreate(binding.handle, std::move(staticData));
	}
	else
		mutations.AddUpdate(binding.handle, std::move(staticData));
	binding.transformSlot = transformSlot;
	binding.enabled = enabled;
	binding.spatialViews = spatialViews;
	binding.spatialBoundsRevision = boundsRevision;
}

VansGraphics::VansRenderProxyHandle
VansGraphics::VansScene::FindMainRenderProxyHandle(const VansRenderNode* node) const
{
	const auto bindingIt = m_MainRenderProxyBindings.find(node);
	return bindingIt != m_MainRenderProxyBindings.end()
		? bindingIt->second.handle
		: VansRenderProxyHandle{};
}

void VansGraphics::VansScene::ReleaseMainRenderProxyBinding(
	VansRenderNode* node,
	VansRenderMutationBatch& mutations)
{
	VANS_ASSERT_MAIN_THREAD();
	const auto bindingIt = m_MainRenderProxyBindings.find(node);
	if (bindingIt == m_MainRenderProxyBindings.end())
		return;
	mutations.AddDestroy(bindingIt->second.handle);
	if (!m_RenderProxyHandleAllocator.Release(bindingIt->second.handle))
		VANS_LOG_ERROR("[VansScene] Failed to release render proxy handle.");
	m_MainRenderProxyBindings.erase(bindingIt);
	m_MainRenderProxySourcesDirty = true;
}

std::optional<VansGraphics::VansRenderFrameSourceOutput>
VansGraphics::VansScene::PrepareMainThreadRenderFrame(
    const VansRenderFramePreparationContext& context)
{
    VANS_ASSERT_MAIN_THREAD();
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderPrep);
	VansRenderFrameSourceOutput output;
	output.mutationsBeforeFrame.Append(std::move(m_PendingRenderMutations));
	output.scene.sceneEpoch = m_RenderSceneEpoch;
    if (!IsSceneReady())
		return output;

    VANS_PROFILE_SCOPE("Scene::PrepareMainThreadRenderFrame", Vans::ProfileCategory::RenderPrepare);
    const VansRenderViewSnapshot& view = context.view;
	// Rain is an authored render preview as well as a gameplay effect. Use the
	// existing render clock so precipitation, wetting and puddles advance in
	// Edit, Pause and Play without creating a second Editor-owned timer.
	const float deltaTime = static_cast<float>(context.timing.deltaSeconds);
	const float weatherDeltaTime = static_cast<float>(context.timing.renderDeltaSeconds);
	VansRenderSceneFrameSnapshot& snapshot = output.scene;
	if (m_CrowdRuntime)
		m_CrowdRuntime->Capture(view.position, snapshot.crowd);
	m_RainRuntime.Update(weatherDeltaTime);
	m_WindRuntime.Update(weatherDeltaTime);
	const Vans::VansRainState& rainState = m_RainRuntime.State();
	snapshot.surfaceWeather.enabled = rainState.enabled;
	snapshot.surfaceWeather.normalizedIntensity = rainState.normalizedIntensity;
	snapshot.surfaceWeather.filmWetness = rainState.filmWetness;
	snapshot.surfaceWeather.puddleFill = rainState.puddleFill;
	snapshot.surfaceWeather.visualTimeSeconds = static_cast<float>(
		std::fmod(rainState.visualTimeSeconds, 4096.0));
	const Vans::VansRainSettings& rainSettings = m_RainRuntime.Settings();
	snapshot.wind = GetWindProvider().SampleWind();
    snapshot.treeWind=m_TreeWindRuntime.Update(snapshot.wind,weatherDeltaTime);
	snapshot.surfaceWeather.windDirection = glm::vec2(snapshot.wind.direction[0], snapshot.wind.direction[2]);
	snapshot.surfaceWeather.windSpeedMetersPerSecond = snapshot.wind.speedMetersPerSecond;
	snapshot.surfaceWeather.fallSpeedMetersPerSecond = rainSettings.fallSpeedMetersPerSecond;
	snapshot.surfaceWeather.maximumVisibleDistanceMeters = rainSettings.maximumVisibleDistanceMeters;
	snapshot.surfaceWeather.splashLifetimeSeconds = rainSettings.splashLifetimeSeconds;
	snapshot.surfaceWeather.splashRadiusMeters = rainSettings.splashRadiusMeters;
	snapshot.surfaceWeather.rippleScaleMeters = rainSettings.rippleScaleMeters;
	snapshot.surfaceWeather.rippleStrength = rainSettings.rippleStrength;
	if (m_TerrainRenderNode != nullptr)
	{
		const auto* terrain = static_cast<const VansTerrainRenderNode*>(m_TerrainRenderNode)->GetTerrain();
		if (terrain != nullptr)
		{
			const auto& puddle = terrain->GetPuddleSettings();
			const auto& wet = terrain->GetWetSurfaceSettings();
			snapshot.surfaceWeather.puddleScaleMeters = puddle.scaleMeters;
			snapshot.surfaceWeather.puddleDetailScale = puddle.detailScale;
			snapshot.surfaceWeather.puddleThreshold = puddle.threshold;
			snapshot.surfaceWeather.puddleSoftness = puddle.softness;
			snapshot.surfaceWeather.puddleStrength = puddle.strength;
			snapshot.surfaceWeather.puddleSeed = puddle.seed;
			snapshot.surfaceWeather.wetAlbedoScale = wet.albedoScale;
			snapshot.surfaceWeather.wetRoughness = wet.roughness;
		}
	}
	snapshot.sceneReady = true;
	snapshot.terrainUploads = std::move(m_PendingTerrainUploads);
	m_PendingTerrainUploads.clear();
	snapshot.splineFieldUpdate = std::move(m_PendingSplineField);
	snapshot.vegetationUpdates = std::move(m_PendingVegetationUpdates);
	m_PendingVegetationUpdates.clear();
	const auto reflectionDebugView = m_ReflectionProbeSystem.GetEditorState().debugView;
	snapshot.reflectionProbeIsolatedDebugOutput = IsReflectionProbeIsolatedDebugView(reflectionDebugView);
	snapshot.mainCameraHiZCullSettings = m_MainCameraHiZCullSettings;
	snapshot.gi.settings = m_GISettings;
	snapshot.gi.rebuildProbeResources = m_GIProbeResourcesDirty;
	snapshot.gi.updateParameters = m_GIParametersDirty;
	snapshot.gi.prepared = true;
	m_GIProbeResourcesDirty = false;
	m_GIParametersDirty = false;
	{
		VansPostProcessProfile& profile = m_MaterialManager.m_PostProcessProfile;
		snapshot.postProcess.params = profile.ToGPUParams();
		snapshot.postProcess.params.m_DebugPassthrough =
			snapshot.reflectionProbeIsolatedDebugOutput ? ReflectionProbeDebugDisplayMode(reflectionDebugView) :
			(snapshot.gi.settings.probeOnlyDeferredOutput ? 1.0f : 0.0f);
		snapshot.postProcess.exposure = profile.ToExposureAdaptParams(
			static_cast<float>(context.timing.renderDeltaSeconds));
		snapshot.postProcess.bloom = profile.ToBloomParams();
		snapshot.postProcess.bloomShape = profile.ToBloomShapeParams();
		snapshot.postProcess.depthOfField = profile.ToDepthOfFieldParams(
			view.viewportWidth, view.viewportHeight);
		snapshot.postProcess.enableAutoExposure = profile.m_EnableAutoExposure;
		snapshot.postProcess.enableDepthOfField = profile.m_EnableDOF;
		snapshot.postProcess.enableBloom = profile.m_EnableBloom;
		snapshot.postProcess.blurTransmissionBackground =
			profile.m_DOFBlurTransmissionBackground;
		snapshot.postProcess.staticParametersDirty = profile.m_IsDirty;
		snapshot.postProcess.prepared = true;
		profile.m_IsDirty = false;
	}
	// Extraction owns these bindings for the rest of RenderPrep. unordered_map
	// rehash preserves value references; the stale sweep only erases uncaptured nodes.
	std::unordered_map<const VansRenderNode*,std::uint32_t> drawLods;
	const auto selectedMesh=[&](const VansRenderNode& node)
	{
		const auto it=drawLods.find(&node);
		return node.ResolveDrawLod(it==drawLods.end()?0u:it->second);
	};

    bool clothStarted=false;
    try
    {
        {
            VANS_PROFILE_SCOPE("Animation::UpdateAll", Vans::ProfileCategory::Animation);
            {
                VANS_PROFILE_SCOPE("Animation::EvaluatePoses", Vans::ProfileCategory::Animation);
                EvaluateAnimations(deltaTime);
            }
            {
                VANS_PROFILE_SCOPE("Transform::ResolveAfterAnimation", Vans::ProfileCategory::Animation);
                m_TransformGraph.Resolve();
            }
            SyncAnimatedHurtBodies();
            clothStarted=BeginClothSimulation(context.timing.deltaSeconds,context.timing.renderDeltaSeconds,snapshot.wind);
            UpdateHairPhysics(deltaTime, weatherDeltaTime, snapshot.wind);
            VANS_PROFILE_SCOPE("Animation::CapturePoseSnapshot", Vans::ProfileCategory::Animation);
            snapshot.animations.reserve(m_AnimationNodes.size());
            for (std::uint32_t animationIndex = 0;
                animationIndex < static_cast<std::uint32_t>(m_AnimationNodes.size());
                ++animationIndex)
            {
                VansAnimationNode* animation = m_AnimationNodes[animationIndex];
                const bool editorPreviewDriven = animation &&
                    m_LoadMode == VansSceneLoadMode::Editor &&
                    m_ExternallyDrivenAnimationNodes.find(animation) !=
                        m_ExternallyDrivenAnimationNodes.end();
                if (!animation || (!animation->IsEnabled() && !editorPreviewDriven))
                    continue;
                VansRenderAnimationFrameData frameData;
                frameData.animationNodeIndex = animationIndex;
                frameData.boneMatrices = animation->GetBoneSSBO();
                for (const auto& hair : m_HairPhysics)
                {
                    if (hair.second->poseNode == animation)
                        frameData.resetHistory |= hair.second->status.simulation.reset;
                    if (hair.second->sourceDeformation.poseSource == animation && hair.second->resetSourceHistory)
                    {
                        frameData.resetHistory = true;
                        hair.second->resetSourceHistory = false;
                    }
                }
                snapshot.animations.emplace_back(std::move(frameData));
            }
        }
        {
            VANS_PROFILE_SCOPE("Light::SyncTransforms", Vans::ProfileCategory::RenderPrepare);
            SyncLightTransforms();
        }
        auto directionalLighting = m_LightManager.PrepareDirectionalLighting();
        snapshot.atmosphereLighting = BuildAtmosphereLightingFrame(directionalLighting);
        {
            VANS_PROFILE_SCOPE("Light::ComputeShadowMatrices", Vans::ProfileCategory::RenderPrepare);
            VansCascadeCameraData shadowCamera = {};
            shadowCamera.position = view.position;
            shadowCamera.forward = view.forward;
            shadowCamera.up = view.up;
            shadowCamera.verticalFovRadians = view.fieldOfViewRadians;
            shadowCamera.aspectRatio = view.aspectRatio;
            shadowCamera.nearPlane = view.nearClip;
            shadowCamera.farPlane = view.farClip;
            shadowCamera.viewportWidth = view.viewportWidth;
            shadowCamera.viewportHeight = view.viewportHeight;
            m_LightManager.UpdateLightShadowMatrixData(shadowCamera, directionalLighting);
            snapshot.punctualShadow =
                m_LightManager.BuildPunctualShadowFrameInput(shadowCamera);
        }
        {
            VANS_PROFILE_SCOPE("Light::BuildFrameData", Vans::ProfileCategory::RenderPrepare);
            snapshot.light = m_LightManager.BuildRenderLightFrameData(std::move(directionalLighting));
            snapshot.light.skyLighting = BuildSkyLightingFrame(m_EnvironmentSettings.skyLighting.intensity,
                m_EnvironmentSettings.skyLighting.enabled);
        }
    }
    catch(...)
    {
        if(clothStarted)
        {
            std::string error;
            m_ClothWorld->CompleteAdvance(error);
        }
        throw;
    }
    CompleteClothSimulation(context.frameId,snapshot);
	{
		VANS_PROFILE_SCOPE("LODGroup::SelectDrawMeshes", Vans::ProfileCategory::RenderPrepare);
		const glm::vec2 viewport(static_cast<float>(view.viewportWidth), static_cast<float>(view.viewportHeight));
        for (auto* lod:m_LodSelectionComponents.Refresh(m_SceneObjects,
            m_SceneObjectCollectionGeneration,m_SceneComponentMembershipRevision))
        {
            if (lod->m_RenderNodes.empty() || lod->m_LevelErrors.empty()) continue;
			for (auto* node:lod->m_RenderNodes)
				if (node) drawLods[node]=0;
			if (!lod->IsEffectivelyEnabled())
			{
				lod->m_PreviousLevel=-1;
				continue;
			}
			VansRenderAABB groupAabb;
			bool hasGroupBounds = false;
			float groupScale = 0.0f;
			for (VansRenderNode* node : lod->m_RenderNodes)
			{
				if (!node || !node->m_Mesh || node->m_TransformID==UINT32_MAX) continue;
				const auto model=Vans::VansTransformStore::Read(node->m_TransformID).GetModelMatrix();
				VansRenderAABB nodeAabb;
				if (node->m_HasSkeletonBone)
				{
					// LOD uses the stable source geometry as a size reference. Bind-pose
					// bounds must never be published as animated visibility bounds.
					if (!node->m_Mesh->HasLocalBounds()) continue;
					nodeAabb=MakeRenderBoundsFromLocalAABB(node->m_Mesh->GetLocalBoundsMin(),
						node->m_Mesh->GetLocalBoundsMax(),model).aabb;
				}
				else
				{
					node->UpdateWorldBoundsFromTransform();
					if (!node->HasWorldBounds()) continue;
					nodeAabb=node->GetWorldBounds().aabb;
				}
				groupScale=std::max({groupScale,glm::length(glm::vec3(model[0])),
					glm::length(glm::vec3(model[1])),glm::length(glm::vec3(model[2]))});
				groupAabb.min = hasGroupBounds ? glm::min(groupAabb.min, nodeAabb.min) : nodeAabb.min;
				groupAabb.max = hasGroupBounds ? glm::max(groupAabb.max, nodeAabb.max) : nodeAabb.max;
				hasGroupBounds = true;
			}
			if (!hasGroupBounds) continue;
			VansLodSelectionInput input;
			input.bounds = MakeRenderBoundsFromLocalAABB(
				groupAabb.min, groupAabb.max, glm::mat4(1.0f));
			input.view = view.view;
			input.projection = view.projection;
			input.viewportSize = viewport;
			input.nearPlane = view.nearClip;
			input.pixelErrorBudget = lod->m_PixelErrorBudget;
			input.qualityBias = lod->m_QualityBias;
			input.hysteresis = lod->m_Hysteresis;
			input.previousLevel = lod->m_PreviousLevel;
			input.resetHistory = HasRenderViewHistoryReset(view.historyReset, VansRenderViewHistoryReset::CameraCut) ||
				HasRenderViewHistoryReset(view.historyReset, VansRenderViewHistoryReset::SceneChanged);
			input.mode = lod->m_SelectionMode == "screenRelativeHeight"
				? VansLodSelectionMode::ScreenRelativeHeight : VansLodSelectionMode::AutoScreenError;
			for (std::size_t level = 0; level < lod->m_LevelErrors.size(); ++level)
			{
				VansLodLevelMetric metric;
				metric.available = level == 0 || std::any_of(lod->m_RenderNodes.begin(),lod->m_RenderNodes.end(),
					[level](const VansRenderNode* node) { return node && node->ResolveDrawLod(uint32_t(level))!=node->m_Mesh; });
				metric.value = input.mode == VansLodSelectionMode::ScreenRelativeHeight
					? (level < lod->m_LevelScreenHeights.size() ? lod->m_LevelScreenHeights[level] : 0.0f)
					: (level < lod->m_LevelErrors.size() ? lod->m_LevelErrors[level]*groupScale : 0.0f);
				input.levels.push_back(metric);
			}
			const VansLodSelectionResult result = SelectLod(input);
			if (!result.valid) continue;
			lod->m_PreviousLevel = result.level;
			for (auto* node:lod->m_RenderNodes)
				if (node) drawLods[node]=uint32_t(result.level);
		}
		if (!drawLods.empty())
		{
			constexpr VansProjectSceneBucket buckets[]={VansProjectSceneBucket::Opaque,VansProjectSceneBucket::ForwardOpaque,
				VansProjectSceneBucket::Transparent,VansProjectSceneBucket::Hair,VansProjectSceneBucket::Decal,
				VansProjectSceneBucket::PostProcess};
			for (const auto bucket:buckets)
			{
				const auto& nodes=GetSceneDrawNodes(bucket);
				for (uint32_t i=0;i<nodes.size();++i)
					if (const auto it=drawLods.find(nodes[i]);it!=drawLods.end())
						snapshot.drawLods.push_back({bucket,i,nodes[i]->m_TransformID,it->second});
			}
		}
	}
	if (m_ImpactDecals) m_ImpactDecals->Tick(deltaTime);
	if (m_LoadMode == VansSceneLoadMode::Runtime && m_GameplayRuntime)
	{
		const auto service = std::dynamic_pointer_cast<Vans::VansAnimationEventActionService>(
			m_GameplayRuntime->Services().Resolve(Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.AnimationEvents")));
		if (service) service->PublishEvaluatedEvents();
	}
	{
		VANS_PROFILE_SCOPE("RenderWorld::ExtractProxyAndVisibility", Vans::ProfileCategory::RenderPrepare);
		// Storage and component structure remain stable throughout main-thread extraction.
		const auto* renderStorage = m_RuntimeWorld
			? m_RuntimeWorld->FindStorage<Vans::VansRuntimeRenderComponent>(Vans::VansRuntimeComponentType_Render)
			: nullptr;
		const bool sourcesChanged = RefreshMainRenderProxySources(renderStorage);
		// 使用现有运行时组件归属排除角色、车辆和物理驱动物体及其模型子节点。
		std::vector<std::uint32_t> drivenEntities;
		if (m_RuntimeWorld)
		{
			std::vector<Vans::VansEntityHandle> drivenClosure;
			const auto markDriven = [&](Vans::VansEntityHandle owner) {
				if (!owner.IsValid())
					return;
				if (owner.index >= drivenEntities.size())
					drivenEntities.resize(std::size_t(owner.index) + 1, 0);
				auto& generation = drivenEntities[owner.index];
				if (generation != owner.generation)
				{
					generation = owner.generation;
					drivenClosure.push_back(owner);
				}
			};
			const auto markOwners = [&](const auto* storage) {
				if (storage)
					for (const auto& header : storage->Headers())
						markDriven(header.owner);
			};
			markOwners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(
				Vans::VansRuntimeComponentType_Animation));
			markOwners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeCharacterControllerComponent>(
				Vans::VansRuntimeComponentType_CharacterController));
			markOwners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeVehicleComponent>(
				Vans::VansRuntimeComponentType_Vehicle));
			const auto* physics = m_RuntimeWorld->FindStorage<Vans::VansRuntimePhysicsComponent>(
				Vans::VansRuntimeComponentType_Physics);
			if (physics)
				for (std::size_t i = 0; i < physics->DenseData().size(); ++i)
				{
					const auto* body = physics->DenseData()[i].physicsNode;
					if (body && body->GetProperties().bodyType != VansEngine::PhysicsBodyType::Static)
						markDriven(physics->Headers()[i].owner);
				}
			for (std::size_t i = 0; i < drivenClosure.size(); ++i)
			{
				const auto* entity = m_RuntimeWorld->Entities().Get(drivenClosure[i]);
				if (entity)
					for (const auto child : entity->children)
						markDriven(child);
			}
		}
		snapshot.mainCameraCull.Reserve(m_MainRenderProxySources.size(), m_HairRenderNodes.size() + m_DecalRenderNodes.size());
        snapshot.shadowCasters.reserve(m_OpaqueRenderNodes.size()+m_HairRenderNodes.size());
		std::optional<VansSceneTextureUsageCollector> textureUsage;
		if (HasProjectTextureStreams()) textureUsage.emplace(*this, view, snapshot.textureDemand);
		const VansRenderBounds absentBounds;
		const auto appendCullInput = [&](VansRenderNode* node, const MainRenderProxyBinding& binding, VansMainCameraCullClass cullClass)
		{
			if (!binding.enabled)
				return;
			const auto proxy = binding.handle;
			const auto* textureBounds = binding.spatialBoundsRevision != 0 ? &node->GetWorldBounds() : &absentBounds;
			if ((binding.spatialViews & VansRenderSpatialCamera) == 0)
			{
				VansRenderMainCameraCullDetail detail{node->m_NodeName, {}};
				TryGetStaticNodeWorldBounds(node, detail.bounds);
				if (!snapshot.mainCameraCull.AppendDetailed(proxy, cullClass, std::move(detail)))
					return;
				textureBounds = &snapshot.mainCameraCull.Details().back().bounds;
			}
			else if (!snapshot.mainCameraCull.AppendRetained(proxy, cullClass))
				return;
			// Avoid resolving LOD/material inputs for a collector that would return immediately.
			if (textureUsage) textureUsage->Observe(*node, selectedMesh(*node), cullClass, *textureBounds);
            if (cullClass==VansMainCameraCullClass::Opaque || cullClass==VansMainCameraCullClass::Hair)
            {
                const auto* common=static_cast<const VansCommonRenderNode*>(node);
                if (common->m_SupportShadow)
                {
					auto& caster = snapshot.shadowCasters.emplace_back();
                    caster.proxy=proxy;caster.shadowCasterMask=common->m_ShadowCasterMask;
                    caster.dynamic=node->m_ClothRenderBinding || node->m_AnimationEnabled || node->m_HasSkeletonBone;
                    caster.hasBounds=node->HasWorldBounds();
                    if (caster.hasBounds) caster.bounds=node->GetWorldBounds();
                }
            }
		};
		for (const auto& source : m_MainRenderProxySources)
		{
			if (source.firstForNode)
				CaptureMainRenderProxyBinding(source, drivenEntities, renderStorage, output.mutationsBeforeFrame);
			// 重复节点只更新一次绑定，各分桶仍有自己的可见性输入。
			appendCullInput(source.node, *source.binding, source.cullClass);
		}
		if (sourcesChanged)
			ReleaseStaleMainRenderProxyBindings(output.mutationsBeforeFrame);
	}
	ExtractProjectRenderPassFrame(snapshot, view.position);
	snapshot.terrainInteraction = m_TerrainInteraction;
	std::array<std::int64_t, 2> interactionOrigin;
	if (!Vans::ResolveWorldTextureWindow(m_TerrainInteraction.window, view.position,
		snapshot.terrainInteraction.window.worldRect, interactionOrigin))
		snapshot.terrainInteraction.enabled = false;

    if (!m_VideoManager.IsEmpty())
    {
        VANS_PROFILE_SCOPE("Video::TickAll", Vans::ProfileCategory::Video);
        m_VideoManager.TickAll(context.timing.deltaSeconds);
        if (m_RuntimeWorld)
        {
            const auto* rectLights = m_RuntimeWorld->FindStorage<Vans::VansRuntimeLightComponent>(
                Vans::VansRuntimeComponentType_RectLight);
            const auto* videos = m_RuntimeWorld->FindStorage<Vans::VansRuntimeVideoComponent>(
                Vans::VansRuntimeComponentType_Video);
            if (rectLights && videos)
            {
                const auto& lights = m_LightManager.GetRectLights();
                const auto& videoHeaders = videos->Headers();
                const auto& videoData = videos->DenseData();
                for (std::size_t i = 0; i < videoData.size(); ++i)
                {
                    const auto* light = rectLights->Get(rectLights->FindFirstOwnedBy(videoHeaders[i].owner));
                    if (!light || light->lightIndex < 0 || light->lightIndex >= static_cast<int>(lights.size()))
                        continue;
                    const int layer = static_cast<int>(lights[light->lightIndex].m_TextureSlot);
                    if (layer < 0 || layer >= static_cast<int>(LIGHT_MAX_RECT_EMISSION_TEXTURE_COUNT))
                        continue;
                    const auto videoIndex = m_VideoManager.FindRuntimeIndex(videoData[i].assetGuid);
                    if (videoIndex != VansVideoManager::InvalidRuntimeIndex)
                        snapshot.rectLightVideos.push_back({ videoIndex, layer });
                }
            }
        }
    }
    {
        VANS_PROFILE_SCOPE("Audio::UpdateComponents", Vans::ProfileCategory::Audio);
        if (!m_AudioManager.IsMixFrameActive())
            m_AudioManager.BeginMixFrame();
        UpdateAudioComponents(deltaTime);
    }
    {
        VANS_PROFILE_SCOPE("Audio::ReverbEnvironment", Vans::ProfileCategory::Audio);
        UpdateAudioReverbEnvironment(deltaTime);
    }
    {
        VANS_PROFILE_SCOPE("Audio::TickAll", Vans::ProfileCategory::Audio);
        m_AudioManager.TickAll(
            context.timing.deltaSeconds,
            view.position.x, view.position.y, view.position.z,
            view.forward.x, view.forward.y, view.forward.z,
            view.up.x, view.up.y, view.up.z,
            m_AudioListenerVelocityX,
            m_AudioListenerVelocityY,
            m_AudioListenerVelocityZ);
    }

    m_ParticleManager.SetSimulationFrozen(m_LoadMode == VansSceneLoadMode::Editor);
    const bool hasParticleInstances = m_ParticleManager.ActiveCount() != 0;
    bool particleWorkerScheduled = false;
    if (hasParticleInstances)
    {
        {
            VANS_PROFILE_SCOPE("Particle::PrepareLocalToWorld", Vans::ProfileCategory::Particles);
            if (m_RuntimeWorld)
            {
                auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeParticleComponent>(
                    Vans::VansRuntimeComponentType_Particle);
                if (storage)
                {
                    // 只遍历粒子组件，不因出现一条 VFX 而扫描整张场景的所有实体。
                    const auto& particles = storage->DenseData();
                    const auto& headers = storage->Headers();
                    for (std::size_t index=0; index<particles.size(); ++index)
                    {
                        const auto& particle = particles[index];
                        const auto* runtime = m_ParticleManager.Resolve(particle.instance);
                        if (!runtime) continue;
                        const auto transformId = ResolveRuntimeEntityTransformId(*m_RuntimeWorld,headers[index].owner);
                        if (!Vans::VansTransformStore::IsAllocated(transformId)) continue;
                        if (particle.hasWorldPositionOverride)
                        {
                            glm::mat4 overrideMatrix(1);
                            overrideMatrix[3] = glm::vec4(particle.worldPositionOverrideX,
                                particle.worldPositionOverrideY,particle.worldPositionOverrideZ,1);
                            m_ParticleManager.SetOwnerWorldTransform(particle.instance,overrideMatrix);
                        }
                        else m_ParticleManager.SetOwnerWorldTransform(particle.instance,
                            Vans::VansTransformStore::Read(transformId).GetModelMatrix());
                    }
                }
            }
        }
        {
            VANS_PROFILE_SCOPE("Particle::SignalUpdate", Vans::ProfileCategory::Particles);
            PrepareParticleSources();
            particleWorkerScheduled = m_ParticleManager.TickMainThread(deltaTime);
        }
    }

	{
		VANS_PROFILE_SCOPE("Material::CaptureFrameData", Vans::ProfileCategory::RenderPrepare);
		std::vector<VansMaterial*> activeMaterials;
		activeMaterials.reserve(m_MainRenderProxySources.size());
		for (const auto& source : m_MainRenderProxySources)
		{
			if (source.firstForNode && source.node->m_Material)
				activeMaterials.push_back(source.node->m_Material);
		}
		snapshot.materials =
			m_MaterialManager.CaptureRenderMaterialFrameData(activeMaterials);
	}

	{
		VANS_PROFILE_SCOPE("Transform::CaptureFrameData", Vans::ProfileCategory::RenderPrepare);
		snapshot.transforms.reserve(m_MainRenderProxySources.size());
        std::vector<std::pair<const VansShader*, bool>> shadowPositionContracts;
        const auto usesBuiltinShadowPosition = [&shadowPositionContracts](const VansShader* shader)
        {
            if (!shader || shader->GetPipelineProgramDesc().graphicsState.depthClamp) return false;
            const auto cached = std::find_if(shadowPositionContracts.begin(), shadowPositionContracts.end(),
                [shader](const auto& entry) { return entry.first == shader; });
            if (cached != shadowPositionContracts.end()) return cached->second;
            const bool matches = VansShaderManager::Get().MatchesRegisteredVertexProgram(*shader,
                { "PunctualShadow", "PunctualShadowAlphaTest", "HairPunctualShadow",
                  "Shadow", "ShadowAlphaTest", "HairShadow" });
            shadowPositionContracts.emplace_back(shader, matches);
            return matches;
        };
        // 本阶段快照不变；仅复用相邻子网格的源查询，实际形变包围盒仍逐网格计算。
        const VansAnimationNode* lastAnimationSource=nullptr;
        const BoneMatricesSSBO* lastAnimationPose=nullptr;
        const auto resolveAnimationPose=[&](const VansAnimationNode* source)->const BoneMatricesSSBO*
        {
            if(source!=lastAnimationSource)
            {
                lastAnimationSource=source;lastAnimationPose=nullptr;
                const auto animation=std::find(m_AnimationNodes.begin(),m_AnimationNodes.end(),source);
                if(animation!=m_AnimationNodes.end())
                {
                    const auto index=static_cast<std::uint32_t>(animation-m_AnimationNodes.begin());
                    const auto pose=std::lower_bound(snapshot.animations.begin(),snapshot.animations.end(),index,
                        [](const auto& frame,std::uint32_t value){return frame.animationNodeIndex<value;});
                    if(pose!=snapshot.animations.end() && pose->animationNodeIndex==index)
                        lastAnimationPose=&pose->boneMatrices;
                }
            }
            return lastAnimationPose;
        };
        const auto buildSkinnedShadowBounds = [&](const VansRenderNode& node,
            const glm::mat4& model) -> std::optional<VansRenderBounds>
        {
            const auto& deformation = node.m_VertexDeformationState;
            const auto* mesh = selectedMesh(node);
            if (!mesh || !mesh->HasLocalOBB() || !node.m_Material ||
                node.BuildVertexFeatureMask() != VANS_VERTEX_FEATURE_SKELETAL_SKINNING ||
                !deformation.HasValidSkeletalSkinningResources() ||
                !usesBuiltinShadowPosition(node.m_Material->GetPassShader(VansPass::PUNCTUAL_SHADOW)))
                return std::nullopt;
            const auto* cascadeShader = node.m_Material->GetPassShader(VansPass::SHADOW);
            if ((cascadeShader && !usesBuiltinShadowPosition(cascadeShader)) ||
                model[0][3] != 0.0f || model[1][3] != 0.0f || model[2][3] != 0.0f || model[3][3] != 1.0f)
                return std::nullopt;

            const auto position = std::find_if(mesh->m_VertexInputAttributeDescriptions.begin(),
                mesh->m_VertexInputAttributeDescriptions.end(), [](const auto& input) { return input.location == 0; });
            if (position == mesh->m_VertexInputAttributeDescriptions.end() ||
                (position->format != VK_FORMAT_R32G32B32_SFLOAT && position->format != VK_FORMAT_R16G16B16_SFLOAT))
                return std::nullopt;

            const auto* pose=resolveAnimationPose(deformation.poseSource);
            if(!pose)return std::nullopt;

            const auto skinning = deformation.gpuBinding->BuildRasterSkinningBounds(
                *pose, node.GetDrawSkinStream(mesh), mesh->GetMeshVertexCount());
            if (!skinning) return std::nullopt;
            const auto& local = mesh->GetLocalOBB();
            const glm::vec3 localExtent = glm::abs(local.axes[0]) * local.halfExtent.x +
                glm::abs(local.axes[1]) * local.halfExtent.y + glm::abs(local.axes[2]) * local.halfExtent.z;
            const auto skinned = skinning->Deform({local.center - localExtent, local.center + localExtent, 0},
                position->format == VK_FORMAT_R16G16B16_SFLOAT);
            if (!skinned) return std::nullopt;

            // Deform returns Cartesian bounds for the positive homogeneous pose.
            // Leave room for rounding in the model transform used by the shadow vertex shader.
            const glm::vec3 magnitude = glm::max(glm::abs(skinned->minimum), glm::abs(skinned->maximum));
            const glm::vec3 worldMagnitude = glm::abs(glm::vec3(model[0])) * magnitude.x +
                glm::abs(glm::vec3(model[1])) * magnitude.y + glm::abs(glm::vec3(model[2])) * magnitude.z +
                glm::abs(glm::vec3(model[3]));
            if (!std::isfinite(worldMagnitude.x) || !std::isfinite(worldMagnitude.y) || !std::isfinite(worldMagnitude.z))
                return std::nullopt;
            const glm::vec3 padding = (worldMagnitude + 1.0f) * (128.0f * std::numeric_limits<float>::epsilon());
            const auto world = MakeRenderBoundsFromLocalAABB(skinned->minimum, skinned->maximum, model);
            if (!world.IsValid()) return std::nullopt;
            const auto padded = MakeRenderBoundsFromLocalAABB(
                world.aabb.min - padding, world.aabb.max + padding, glm::mat4(1.0f));
            return padded.IsValid() ? std::optional<VansRenderBounds>(padded) : std::nullopt;
        };
        // Caster 与 firstForNode 变换来自上面同一源序；只在命中首项后推进，缺失项不影响后续查找。
        auto nextShadowCaster=snapshot.shadowCasters.begin();
		for (const auto& source : m_MainRenderProxySources)
		{
			auto* node = source.node;
			const auto& binding = *source.binding;
			if (!source.firstForNode || !binding.enabled || binding.transformSlot == VANS_INVALID_RENDER_TRANSFORM_SLOT)
				continue;

			node->PrepareModelDataForRenderFrame();
			const ModelDataStruct& model = node->GetPreparedModelData();
            if (node->HasValidSkeletalSkinningResources())
            {
                const auto caster = std::find_if(nextShadowCaster,snapshot.shadowCasters.end(),
                    [&](const auto& input){return input.proxy==binding.handle;});
                if (caster != snapshot.shadowCasters.end())
                {
                    nextShadowCaster=caster+1;
                    if (!caster->hasBounds)
                    {
                        if (const auto bounds = buildSkinnedShadowBounds(*node, model.ModelMatrix))
                        {
                            caster->hasBounds = true;
                            caster->bounds = *bounds;
                        }
                    }
                }
            }
			auto& transform = snapshot.transforms.emplace_back();
			transform.proxy = binding.handle;
			transform.modelMatrix = model.ModelMatrix;
			transform.normalMatrix = model.NormalMatrix;
			transform.position = model.Postion;
			transform.scale = model.Scale;
			transform.previousModelMatrix = model.PrevModelMatrix;
		}
	}
	snapshot.features.hasWater = HasWaterNodes();
    snapshot.features.hasHair = std::any_of(m_HairRenderNodes.begin(), m_HairRenderNodes.end(),
        [](const VansRenderNode* node) { return node && node->IsEnabled(); });
	snapshot.features.hasDecal = HasDecalNodes();
	snapshot.features.hasForwardOpaquePreAtmosphere =
		HasForwardOpaquePreAtmosphereNodes();
	snapshot.features.hasRainPrecipitation = rainState.enabled &&
		rainState.normalizedIntensity > 1.0e-4f;
	if (hasParticleInstances)
	{
		// 粒子线程与不读取粒子 Runtime 的材质、Transform 快照构建重叠；
		// 在发布本帧粒子快照前仍完成 wait/swap，保持同帧命令可见语义。
		if (particleWorkerScheduled)
		{
			VANS_PROFILE_WAIT("Particle::WaitForUpdate");
			m_ParticleManager.WaitForUpdateAndSwap();
		}
		m_ParticleManager.ForEachRuntime([&](auto handle, const VansParticleRuntime& runtime) {
			VansRenderParticleFrameData frame;
			frame.instance = handle;
			frame.asset = PrepareParticleRenderAsset(runtime.GetAsset());
			frame.data = runtime.GetFrameData();
			frame.volumetricInjectionEnabled = runtime.HasVolumetricInjectionEnabled();
			snapshot.particles.push_back(std::move(frame));
		});
	}
	Vans::VansTransformStore::ClearDirty();
    return output;
}

void VansGraphics::VansScene::PrepareRenderObjectFrameData(
    const VansRenderSceneFrameSnapshot& sceneSnapshot, const VansRenderWorld& renderWorld)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
    auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
	for (const auto& lod:sceneSnapshot.drawLods)
	{
		const auto& nodes=GetSceneDrawNodes(lod.bucket);
		auto* node=lod.nodeIndex<nodes.size()?nodes[lod.nodeIndex]:nullptr;
		if (!node || node->m_TransformID!=lod.transformId) continue;
		node->SetDrawMesh(node->ResolveDrawLod(lod.level));
	}
    {
        VANS_PROFILE_SCOPE("RenderData::UploadTransformSnapshot", Vans::ProfileCategory::RenderPrepare);
		for (const VansRenderTransformFrameData& transform : sceneSnapshot.transforms)
		{
			const VansRenderProxyStaticData* proxy = renderWorld.Resolve(transform.proxy);
			if (proxy == nullptr || !proxy->enabled)
			{
				VANS_LOG_ERROR("[VansScene] Render transform references a stale or disabled proxy handle.");
				continue;
			}
			ModelDataStruct model;
			model.ModelMatrix = transform.modelMatrix;
			model.NormalMatrix = transform.normalMatrix;
			model.Postion = transform.position;
			model.Scale = transform.scale;
			model.PrevModelMatrix = transform.previousModelMatrix;
			UpdateMappedInstanceTransformData(model, proxy->transformSlot);
		}
    }
    if (!m_MaterialManager.UploadRenderMaterialFrameData(
            sceneSnapshot.materials, vkDevice->GetFrameResourceSlot()))
        VANS_LOG_ERROR("[VansScene] Render-thread material frame upload was rejected.");
    else
    {
        if (!vkDevice->GetRayTracingContext().PrepareClothMaterialUpdates(sceneSnapshot.materials))
            VANS_LOG_ERROR("[VansScene] Cloth GI material snapshot was rejected.");
        if (m_LastClothLightingRevision != sceneSnapshot.materials.clothLightingRevision)
        {
            // 覆盖/朝向属于射线可见度；旧接收者遮挡历史不得继续复用。
            ++m_RayTracingGeometryRevision;
            m_LastClothLightingRevision = sceneSnapshot.materials.clothLightingRevision;
        }
    }
}

void VansGraphics::VansScene::RefreshClothLightingTextures(const VansClothMaterial& material)
{
    VANS_ASSERT_RENDER_THREAD();
    const std::array<VansTexture*, 5> textures{material.m_BaseColorTexture, material.m_NormalTexture,
        material.m_OpacityTexture ? material.m_OpacityTexture : material.m_AoTexture,
        material.m_RoughnessTexture, material.m_AoTexture};
    for (const auto& instance : m_RayTracingGeometry->materials)
    {
        if (instance.clothMaterialIndex != static_cast<uint32_t>(material.GetGlobalMaterialIndex())) continue;
        const size_t base = instance.packedTextureIndex & GIInstanceMaterialGPU::TextureIndexMask;
        if (base + textures.size() > m_RayTracingGeometry->textureBindings.size()) continue;
        for (size_t slot = 0; slot < textures.size(); ++slot)
            m_RayTracingGeometry->textureBindings[base + slot] = textures[slot];
    }
    static_cast<VansVKDevice*>(m_GraphicsDevice)->GetRayTracingContext()
        .InvalidateClothTextureDescriptors(*this, m_RayTracingGeometry->textureBindings);
    ++m_RayTracingGeometryRevision;
}

void VansGraphics::VansScene::PrepareRenderBackendData(
    const VansRenderViewSnapshot& view,
    const VansRenderSceneFrameSnapshot& sceneSnapshot,
	const VansRenderWorld& renderWorld)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
    VANS_PROFILE_SCOPE("Scene::PrepareRenderBackendData", Vans::ProfileCategory::RenderPrepare);
	if (!sceneSnapshot.sceneReady)
		return;
	VansSurfaceWeatherFrameGPU weatherFrame;
	const auto& weather = sceneSnapshot.surfaceWeather;
	weatherFrame.state = glm::vec4(
		weather.enabled ? 1.0f : 0.0f,
		weather.normalizedIntensity,
		weather.filmWetness,
		weather.puddleFill);
	weatherFrame.motion = glm::vec4(
		weather.windDirection,
		weather.windSpeedMetersPerSecond,
		weather.fallSpeedMetersPerSecond);
	weatherFrame.precipitation = glm::vec4(
		weather.maximumVisibleDistanceMeters,
		weather.splashLifetimeSeconds,
		weather.splashRadiusMeters,
		0.0f);
	weatherFrame.surface = glm::vec4(
		weather.rippleScaleMeters,
		weather.rippleStrength,
		weather.visualTimeSeconds,
		0.0f);
	weatherFrame.puddleField0 = glm::vec4(
		weather.puddleScaleMeters, weather.puddleDetailScale,
		weather.puddleThreshold, weather.puddleSoftness);
	weatherFrame.puddleField1 = glm::vec4(
		weather.puddleStrength, weather.puddleSeed, 0.0f, 0.0f);
	weatherFrame.groundResponse = glm::vec4(
		weather.wetAlbedoScale, weather.wetRoughness,
		weather.puddleRoughness, weather.puddleFresnel0);
	VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
	if (vkDevice == nullptr ||
		!m_SurfaceWeatherFrameBuffers.at(vkDevice->GetFrameResourceSlot()).SetBufferData(
			&weatherFrame, 0, sizeof(weatherFrame)))
		throw std::runtime_error("Surface-weather frame UBO upload failed.");

	if (vkDevice)
	{
		if (!m_SplineFieldResources) m_SplineFieldResources=std::make_unique<VansPcgSplineFieldResources>(*vkDevice);
		if (sceneSnapshot.splineFieldUpdate || !m_SplineFieldResources->DescriptorSet())
		{
			std::string error;
			if (!m_SplineFieldResources->Prepare(sceneSnapshot.splineFieldUpdate,error))
				throw std::runtime_error("PCG spline GPU publication failed: "+error);
		}
		if (m_WaterSystem) m_WaterSystem->SetSplineFields(m_SplineFieldResources.get());
	}
	if (vkDevice && sceneSnapshot.gi.settings.world.enabled)
	{
		// 来源捕获先取得本帧不可变材质；这里只准备 CPU 值，上传仍在旧 GI 反馈退役后执行。
		if(auto* world=vkDevice->GetRayTracingContext().GetGIWorld())world->ApplyMaterials(sceneSnapshot.materials.voxelMaterials);
		// 体素来源管理器是 PCG、地形与具体 GI 实现之间的唯一桥接。
		m_GIVoxelSourceManager.Bind([vkDevice](GIVoxelSourceChanges changes)
		{
			auto& gi=vkDevice->GetRayTracingContext();
			if (!gi.GetGIWorld()) return false;
			if (!gi.QueueWorldSourceChanges(std::move(changes)))
			{
				gi.InvalidateWorldSources();
				return false;
			}
			return true;
		});
		m_GIVoxelSourceManager.BindTerrainPatchers(
			[vkDevice](uint32_t x,uint32_t z,uint32_t w,uint32_t h,const std::vector<uint8_t>& bytes,bool retainFixedProbeLayout)
			{ return vkDevice->GetRayTracingContext().ApplyWorldHeightPatch(x,z,w,h,bytes,retainFixedProbeLayout); },
			[vkDevice](uint32_t map,uint32_t x,uint32_t y,uint32_t w,uint32_t h,const std::vector<uint8_t>& bytes)
			{ return vkDevice->GetRayTracingContext().ApplyWorldColorPatch(map,x,y,w,h,bytes); });
	}
	else
	{
		// 开关关闭时不保留提交器；PCG 仍可正常绘制，但不会捕获、分配或重试体素来源。
		m_GIVoxelSourceManager.Clear();
	}
	if (vkDevice && m_VegetationCollection) {
		for (const auto& update : sceneSnapshot.vegetationUpdates)
		{
			std::string error;
			if (update && !m_VegetationCollection->Apply(*this, *vkDevice, *update, error))
				VANS_LOG_ERROR("[PCG] Batch update rejected; previous vegetation retained: " << error);
		}
		std::string error;
		if (!m_VegetationCollection->UpdateResidency(*this,*vkDevice,
            view.position,view.projection*view.view,vkDevice->GetFrameResourceSlot(),error))
			VANS_LOG_ERROR("[PCG] Vegetation residency update failed: " << error);
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
            system.PrepareWindFrame(sceneSnapshot.treeWind);
        });
	}

    {
        VANS_PROFILE_SCOPE("Cloth::WriteResultsToStaging", Vans::ProfileCategory::Physics);
        WriteClothResultsToStagingBuffers(sceneSnapshot);
    }

	std::vector<VansVolumetricParticleInstanceData> volumetricParticles;
	bool volumetricParticleFeatureRequested = false;
	for (const VansRenderParticleFrameData& particle : sceneSnapshot.particles)
	{
		volumetricParticleFeatureRequested |= particle.volumetricInjectionEnabled;
		volumetricParticles.insert(
			volumetricParticles.end(),
			particle.data.medium.begin(),
			particle.data.medium.end());
	}
    if (vkDevice)
    {
        VANS_PROFILE_SCOPE("Particle::PrepareSurfaceDraws", Vans::ProfileCategory::Particles);
        m_ParticleRenderSystem.Prepare(*vkDevice,*this,view,sceneSnapshot);
    }
	if (m_NearMediaSystem)
		m_NearMediaSystem->PrepareVolumetricParticles(
			view, volumetricParticleFeatureRequested, volumetricParticles);

    {
        VANS_PROFILE_SCOPE("Animation::UploadRenderData", Vans::ProfileCategory::Animation);
        UploadAnimationRenderData(sceneSnapshot, view.historyReset != VansRenderViewHistoryReset::None);
    }
	{
        VANS_PROFILE_SCOPE("RenderData::UpdateNodesBeforeRecord", Vans::ProfileCategory::RenderPrepare);
		if (!sceneSnapshot.projectPasses.configuration || sceneSnapshot.projectPasses.configuration->passes.empty())
			PrepareRenderObjectFrameData(sceneSnapshot, renderWorld);
		UpdateRenderNodesDataBeforeRecord(view, sceneSnapshot);
    }
}

void VansGraphics::VansScene::RecordFrameUploads(
	VansVKCommandBuffer& cmd, uint32_t frameSlot,
	const VansRenderSceneFrameSnapshot& sceneSnapshot,
    VansGILightingContentChanges& lightingChanges)
{
    VANS_PROFILE_SCOPE("Frame::Upload.RecordCommands", Vans::ProfileCategory::RenderPrepare);
	if (m_SplineFieldResources && !m_SplineFieldResources->RecordUploads(cmd))
		throw std::runtime_error("PCG spline field upload failed.");
	if (m_TerrainRenderNode && !sceneSnapshot.terrainUploads.empty())
	{
		auto* terrainNode = static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode);
		if (VansTerrain* terrain = terrainNode->GetTerrain())
		{
			const std::string runtimeGuid = terrain->GetAssetGuid().ToString();
			for (const VansRenderTerrainRegionUpload& upload : sceneSnapshot.terrainUploads)
			{
				if (upload.assetGuid != runtimeGuid)
					continue;
				const std::uint32_t textureIndex =
					upload.texture == VansRenderTerrainTexture::Height ? 0u :
					upload.texture == VansRenderTerrainTexture::Splat0 ? 1u : 2u;
				if (!terrain->RecordRegionUpload(cmd, textureIndex, upload.x, upload.y,
					upload.width, upload.height, upload.bytes))
					VANS_LOG_ERROR("[Terrain] Rejected a frame-local texture region upload.");
				else
				{
					const bool applied=textureIndex==0u
					? m_GIVoxelSourceManager.SubmitHeightPatch(upload.x,upload.y,upload.width,upload.height,
						upload.bytes,upload.retainFixedProbeLayout)
						: m_GIVoxelSourceManager.SubmitColorPatch(textureIndex-1u,upload.x,upload.y,upload.width,upload.height,upload.bytes);
					if(!applied)
						if(auto* device=dynamic_cast<VansVKDevice*>(m_GraphicsDevice))
							device->GetRayTracingContext().InvalidateWorldSources();
				}
			}
		}
	}
	auto* node = IsRenderNodeEnabledForCurrentFrame(m_TerrainRenderNode)
		? static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode) : nullptr;
	auto* terrain = node ? node->GetTerrain() : nullptr;
	if (m_TerrainRvtFeedback)
		m_TerrainRvtFeedback->ConsumeRetired(frameSlot, sceneSnapshot.sceneEpoch);
	if (terrain)
		terrain->RecordRvt(cmd, frameSlot, m_TerrainRvtFeedback
			? m_TerrainRvtFeedback->BaseDemand() : VansTerrainRvtDemand{});
	const auto* rvt = terrain ? terrain->PendingRvtDiagnostics() : nullptr;
	if (rvt && rvt->effective)
	{
		if (!RecordTerrainRvtDecals(cmd, frameSlot, rvt->worldSize, rvt->basePagesPerAxis,
			terrain->m_DescriptorSetLayout, terrain->m_DescriptorSets.at(frameSlot)) ||
			!PrepareTerrainRvtFeedback(cmd, frameSlot))
			terrain->DisableRvtForFrame(frameSlot,
				"Terrain RVT resources or pipelines are unavailable. Using direct terrain and decal rendering.");
	}
	else
	{
		RecordTerrainRvtDecals(cmd, frameSlot, 0.0f, 0, VK_NULL_HANDLE, VK_NULL_HANDLE);
	}
	if ((!rvt || !rvt->effective) && m_TerrainRvtFeedback)
		m_TerrainRvtFeedback->ResetDemand();
    m_MaterialManager.RecordPendingSkinProfileLUTUploads(cmd);
    VansTexture* emissiveArray = m_MaterialManager.GetRuntimeRenderTexture(
        VansMaterialManager::RT_RECT_LIGHT_EMISSIVE);
    const auto& uploads = m_VideoManager.RecordPendingUploads(cmd, frameSlot, emissiveArray, sceneSnapshot.rectLightVideos);
    for (const auto& upload : uploads)
    {
        if (upload.result.radianceChange <= 0.0f) continue;
        const VkImageView image = m_VideoManager.GetByRuntimeIndex(upload.videoRuntimeIndex)->GetImageView();
        // 只有 RT 实际绑定的动态材质才影响全局 GI；不扫描探针或读取 GPU 像素。
        if (static_cast<VansVKDevice*>(m_GraphicsDevice)->GetRayTracingContext().SamplesImage(*this, image))
            lightingChanges.AddSurface(upload.result.radianceChange);
        for (uint32_t layer = 0; layer < VANS_MAX_RECT_EMISSION_TEXTURES; ++layer)
            if (upload.result.arrayLayers & (1u << layer))
                lightingChanges.AddRectLayer(layer, upload.result.radianceChange);
    }
}

void VansGraphics::VansScene::FinishTerrainRvtFrame(bool accepted)
{
	if (m_TerrainRvtFeedback)
		m_TerrainRvtFeedback->FinishFrame(
			static_cast<VansVKDevice*>(m_GraphicsDevice)->GetFrameResourceSlot(), accepted);
	FinishTerrainRvtDecals(accepted);
	if (auto* node = static_cast<VansTerrainRenderNode*>(m_TerrainRenderNode))
	{
		if (auto* terrain = node->GetTerrain())
		{
			if (auto* diagnostics = terrain->PendingRvtDiagnostics(); accepted && diagnostics)
			{
				PopulateTerrainRvtDecalDiagnostics(*diagnostics);
				if (m_TerrainRvtFeedback)
					m_TerrainRvtFeedback->AppendDiagnostics(*diagnostics);
			}
			terrain->FinishRvtFrame(accepted);
		}
	}
}

