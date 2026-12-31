#include "VansScene.h"
#include "Particles/VansParticleLights.h"
#include "Particles/VansParticleScenePreview.h"
#include "VansRenderDiagnostics.h"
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
#include "VulkanCore/VansRenderPass.h"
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
#include "../AssetCore/VansAssetObjectRepository.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"

#include <algorithm>
#include <numeric>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
    // PBR 地表使用 Normal.w 保存积水量，只有非地表标准材质可在该通道登记折射。
    std::int32_t SurfaceEffectCode(const VansGraphics::VansRenderNode& node)
    {
        if (node.m_GroundWeatherEffects || !node.m_Material ||
            !node.m_Material->m_Lit)
            return static_cast<std::int32_t>(node.m_GroundWeatherEffects);
        // 运行时在实例上叠加，关闭后仍继承原材质。共享材质的其他物体不受影响。
        // -4..-258 为角色实例的故障强度，0 强度还原原有表面设置。
        if (const auto strength = node.InstanceGlitchStrength()) return -3 - strength;
        if (node.HasInstanceRefractionGlitch()) return -3; // FEATHERED_GLITCH_TAG
        const auto* pbr = (node.m_Material ? node.m_Material->m_Lit.get() : nullptr);
        if (!pbr || !pbr->m_EdgeRefraction) return 0;
        // 与 Common/RefractionMask.glsl 对应。天气位保持原有非负编码。
        return pbr->m_RefractionGlitch ? -2 : -1;
    }
}

bool VansGraphics::VansScene::RefreshMainRenderProxySources(const RuntimeRenderStorage* renderStorage)
{
	const auto* entities = m_RuntimeWorld ? &m_RuntimeWorld->Entities() : nullptr;
	const auto entityRevision = entities ? entities->GetLookupRevision() : 0;
	const auto componentRevision = renderStorage ? renderStorage->GetStructureRevision() : 0;
	if (!m_MainRenderProxySourcesDirty && m_MainRenderProxyEntityRevision == entityRevision &&
		m_MainRenderProxyComponentRevision == componentRevision)
		return false;

	for (auto& entry : m_MainRenderProxyBindings)
	{
		entry.second.presentInSources = false;
		entry.second.sourceIndices.clear();
		entry.second.preparationDirty = false;
		entry.second.sourceValueDirty = false;
		entry.second.drawInputsDirty = false;
        entry.second.cachedMaterial=nullptr; entry.second.cachedMaterialIdentity=0;
        entry.second.observedTransformId=UINT32_MAX; entry.second.transformGeneration=0;
	}
	m_DirtyRenderSources.clear();
	m_RenderSourcesByTransform.clear();
	m_RenderSourcesByEntity.clear();
	{
		std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
		m_ObservedRenderTransformGenerations.clear();
	}
	BeginRenderMaterialReferenceRebuild();
	m_RenderDrawLocations.clear();
	m_MainRenderProxySources.clear();
	m_MainRenderProxySources.reserve(m_OpaqueRenderNodes.size() + m_HairRenderNodes.size() +
		m_ForwardOpaquePreAtmosphereRenderNodes.size() + m_TransParentRenderNodes.size() + m_DecalRenderNodes.size());

	// 场景装配先建节点、后发布组件。等结构事务完成后再解析作者 GUID，
	// 并保持五类分桶中的原始顺序及重复节点语义。
	const auto append = [&](const auto& nodes, VansMainCameraCullClass cullClass,std::uint64_t baseOrder=0) {
        std::uint64_t index=0;
		for (auto* node : nodes)
		{
            const auto stableOrder=baseOrder+index++;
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
                ProcessRenderResourceChange(node);
				if(binding.ownerEntity.IsValid())
					m_RenderSourcesByEntity[(std::uint64_t(binding.ownerEntity.generation)<<32u)|binding.ownerEntity.index].push_back(node);
				node->SetSourceChangeObserver([this](VansRenderNode& changed, VansRenderNodeChange kind) {
					NotifyRenderNodeChanged(changed, kind);
				});
			}
			// unordered_map 扩容不使现有元素引用失效。
			binding.sourceIndices.push_back(m_MainRenderProxySources.size());
			m_MainRenderProxySources.push_back({node, &binding, cullClass, first, stableOrder});
			VansProjectSceneBucket bucket=VansProjectSceneBucket::Opaque;
			switch(cullClass)
			{
			case VansMainCameraCullClass::Hair: bucket=VansProjectSceneBucket::Hair; break;
			case VansMainCameraCullClass::Transparent: bucket=VansProjectSceneBucket::Transparent; break;
			case VansMainCameraCullClass::ForwardOpaquePreAtmosphere: bucket=VansProjectSceneBucket::ForwardOpaque; break;
			case VansMainCameraCullClass::Decal: bucket=VansProjectSceneBucket::Decal; break;
			default: break;
			}
			m_RenderDrawLocations[node].push_back({bucket,static_cast<std::uint32_t>(stableOrder-baseOrder),node->m_TransformID,0});
		}
	};
	append(m_OpaqueRenderNodes, VansMainCameraCullClass::Opaque);
	append(m_HairRenderNodes, VansMainCameraCullClass::Hair,m_OpaqueRenderNodes.size());
	append(m_ForwardOpaquePreAtmosphereRenderNodes, VansMainCameraCullClass::ForwardOpaquePreAtmosphere);
	append(m_TransParentRenderNodes, VansMainCameraCullClass::Transparent);
	append(m_DecalRenderNodes, VansMainCameraCullClass::Decal);
	for(std::uint32_t index=0;index<m_PostProcessRenderNodes.size();++index)
		if(auto* node=m_PostProcessRenderNodes[index])
			m_RenderDrawLocations[node].push_back({VansProjectSceneBucket::PostProcess,index,node->m_TransformID,0});
	EndRenderMaterialReferenceRebuild();
	m_MainRenderProxyEntityRevision = entityRevision;
	m_MainRenderProxyComponentRevision = componentRevision;
	m_MainRenderProxySourcesDirty = false;
	m_RenderDrivenMembershipDirty = true;
	m_RenderSourceLayoutDirty = true;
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
        ReleaseRenderSourceResources(it->first);
		m_RefractiveSources.erase(it->first);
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
	bool enabled = node->IsEnabled() && node->m_TransfromIndex>=0;
	if(enabled && (!Vans::VansTransformStore::IsAllocated(node->m_TransformID) ||
		binding.transformGeneration==0 || Vans::VansTransformStore::GetGeneration(node->m_TransformID)!=binding.transformGeneration))
		enabled=false;
	const auto owner = binding.ownerEntity;
	if (enabled && owner.IsValid())
	{
		enabled = m_RuntimeWorld->Entities().IsHierarchyActive(owner);
		if (enabled && binding.renderComponent.IsValid())
			enabled = renderStorage->GetHeader(binding.renderComponent)->effectiveEnabled;
	}
	if (enabled && cullClass == VansMainCameraCullClass::Opaque && SurfaceEffectCode(*node) < 0)
        m_RefractiveSources.insert(node);
    else if (!m_RefractiveSources.empty())
        m_RefractiveSources.erase(node);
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
	node->SetSourceChangeObserver({});
    ReleaseRenderSourceResources(node);
	mutations.AddDestroy(bindingIt->second.handle);
	if (!m_RenderProxyHandleAllocator.Release(bindingIt->second.handle))
		VANS_LOG_ERROR("[VansScene] Failed to release render proxy handle.");
	m_RefractiveSources.erase(node);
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
	if (m_StartupResources.features.weather) m_RainRuntime.Update(weatherDeltaTime);
	m_WindRuntime.Update(weatherDeltaTime);
	const Vans::VansRainState& rainState = m_RainRuntime.State();
	snapshot.surfaceWeather.enabled = m_StartupResources.features.weather && rainState.enabled;
	snapshot.surfaceWeather.normalizedIntensity = rainState.normalizedIntensity;
	snapshot.surfaceWeather.filmWetness = rainState.filmWetness;
	snapshot.surfaceWeather.puddleFill = rainState.puddleFill;
	snapshot.surfaceWeather.visualTimeSeconds = static_cast<float>(
		std::fmod(rainState.visualTimeSeconds, 4096.0));
	const Vans::VansRainSettings& rainSettings = m_RainRuntime.Settings();
	snapshot.wind = GetWindProvider().SampleWind();
    if (m_StartupResources.features.vegetation) snapshot.vegetationWind=m_VegetationWindRuntime.Update(snapshot.wind,weatherDeltaTime);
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
	snapshot.reflectionProbeIsolatedDebugOutput = kRenderDiagnostics && IsReflectionProbeIsolatedDebugView(reflectionDebugView);
	snapshot.mainCameraHiZCullSettings = m_MainCameraHiZCullSettings;
	snapshot.gi.settings = m_GISettings;
	if (!kRenderDiagnostics) snapshot.gi.settings.probeOnlyDeferredOutput = false;
	snapshot.gi.rebuildProbeResources = m_GIProbeResourcesDirty;
	snapshot.gi.updateParameters = m_GIParametersDirty;
	snapshot.gi.prepared = true;
	m_GIProbeResourcesDirty = false;
	m_GIParametersDirty = false;
	{
        m_PostProcessLayerScratch.clear();
        if(m_RuntimeWorld)
        {
            auto* volumes=m_RuntimeWorld->FindStorage<Vans::VansRuntimePostProcessVolumeComponent>(
                Vans::VansRuntimeComponentType_PostProcessVolume);
            const auto* transforms=m_RuntimeWorld->FindStorage<Vans::VansRuntimeTransformComponent>(
                Vans::VansRuntimeComponentType_Transform);
            if(volumes && transforms)for(std::size_t i=0;i<volumes->DenseData().size();++i)
            {
                const auto& header=volumes->Headers()[i];
                if(!header.effectiveEnabled)continue;
                auto& volume=volumes->DenseData()[i];
                if(!volume.config.profile)continue;
                if(m_SceneProjectRepository)
                {
                    auto latest=m_SceneProjectRepository->ResolveLatest<VansPostProcessProfile>(*volume.config.profile);
                    if(latest!=volume.source)
                    {
                        volume.source=std::move(latest);
                        if(volume.source)volume.patch.values=*volume.source;
                        else VANS_LOG_ERROR("PostProcessVolume profile snapshot became unavailable");
                    }
                }
                if(!volume.source)continue;
                volume.patch.focusTargetWorld.reset();
                if(!volume.config.focusTargetEntityGuid.empty())
                {
                    const auto target=m_RuntimeWorld->Entities().FindByGuid(volume.config.focusTargetEntityGuid);
                    const auto targetTransform=m_RuntimeWorld->FindComponentOwnedBy(target,Vans::VansRuntimeComponentType_Transform);
                    const auto* targetData=transforms->Get(targetTransform);
                    const bool valid=targetData && Vans::VansTransformStore::IsAllocated(targetData->transformStoreId);
                    if(valid)volume.patch.focusTargetWorld=glm::vec3(Vans::VansTransformStore::Read(targetData->transformStoreId).GetModelMatrix()[3]);
                    else if(!volume.focusTargetMissing)VANS_LOG_WARN("PostProcessVolume focus target unavailable; using its authored focus distance");
                    volume.focusTargetMissing=!valid;
                }
                const auto transformHandle=m_RuntimeWorld->FindComponentOwnedBy(header.owner,Vans::VansRuntimeComponentType_Transform);
                const auto* transform=transforms->Get(transformHandle);
                if(!transform || !Vans::VansTransformStore::IsAllocated(transform->transformStoreId))continue;
                float weight=VansPostProcessVolumeWeight(volume.config.geometry,
                    Vans::VansTransformStore::Read(transform->transformStoreId).GetModelMatrix(),view.position);
                if(volume.config.cameraScope)
                {
                    weight=0.0f;
                    const auto identity=(static_cast<std::uint64_t>(header.owner.generation)<<32u)|header.owner.index;
                    for(const auto& source:view.lookSources)if(source.identity==identity)weight+=source.weight*volume.config.geometry.weight;
                }
                if(weight>0)m_PostProcessLayerScratch.push_back({&volume.patch,weight,
                    volume.config.cameraScope?VansPostProcessLayerStage::Camera:VansPostProcessLayerStage::Spatial,
                    volume.config.priority,header.stableGuid});
            }
        }
        VansPostProcessProfile profile;
        std::string postProcessError;
        if(!m_PostProcessCompositor.Resolve(m_PostProcessProfile,m_PostProcessLayerScratch,view.view,profile,postProcessError))
            throw std::runtime_error("Post-process composition failed: "+postProcessError);
		snapshot.postProcess.params = profile.ToGPUParams();
		snapshot.postProcess.params.m_DebugPassthrough =
			snapshot.reflectionProbeIsolatedDebugOutput ? ReflectionProbeDebugDisplayMode(reflectionDebugView) :
			(snapshot.gi.settings.probeOnlyDeferredOutput ? 1.0f : 0.0f);
		snapshot.postProcess.exposure = profile.ToExposureAdaptParams(
			static_cast<float>(context.timing.renderDeltaSeconds));
		snapshot.postProcess.exposure.m_ResetHistory = view.historyReset != VansRenderViewHistoryReset::None;
        if(view.historyReset != VansRenderViewHistoryReset::None)snapshot.postProcess.params.m_EnableMotionBlur=0;
        snapshot.postProcess.params.m_FilmGrainSeed=static_cast<float>(context.frameId.Value()%4096u);
        snapshot.postProcess.params.m_DepthUnproject[0]=view.projection[3][2];
        snapshot.postProcess.params.m_DepthUnproject[1]=view.projection[3][3];
        snapshot.postProcess.params.m_DepthUnproject[2]=view.projection[2][3];
        snapshot.postProcess.params.m_DepthUnproject[3]=view.projection[2][2];
        snapshot.postProcess.bloom = profile.ToBloomParams();
		snapshot.postProcess.bloomShape = profile.ToBloomShapeParams();
		snapshot.postProcess.depthOfField = profile.ToDepthOfFieldParams(
			view.viewportWidth, view.viewportHeight);
        if(profile.m_DOFUseCameraLens)
            snapshot.postProcess.depthOfField.m_FocalLengthMm=0.5f*profile.m_SensorHeightMm*std::abs(view.projection[1][1]);
		snapshot.postProcess.enableAutoExposure = profile.m_EnablePostProcess && profile.m_EnableAutoExposure;
		snapshot.postProcess.enableDepthOfField = m_StartupResources.depthOfField && profile.m_EnablePostProcess && profile.m_EnableDOF;
		snapshot.postProcess.enableBloom = profile.m_EnablePostProcess &&
            ((profile.m_EnableBloom && profile.m_BloomIntensity > 0.0f) ||
                (profile.m_EnableLensFlare && profile.m_LensFlareIntensity > 0.0f));
		snapshot.postProcess.blurTransmissionBackground =
			profile.m_DOFBlurTransmissionBackground;
		snapshot.postProcess.prepared = true;
	}
	// Extraction owns these bindings for the rest of RenderPrep. unordered_map
	// rehash preserves value references; the stale sweep only erases uncaptured nodes.
	std::unordered_map<const VansRenderNode*,std::uint32_t> drawLods;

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
            auto& poses = snapshot.animations;
            poses = m_PublishedAnimations;
            poses.reserve(m_AnimationNodes.size());
            std::size_t slot = 0;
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
                const auto& matrices = animation->GetBoneSSBO();
                bool resetHistory = false;
                for (const auto& hair : m_HairPhysics)
                {
                    if (hair.second->poseNode == animation)
                        resetHistory |= hair.second->status.simulation.reset;
                    if (hair.second->sourceDeformation.poseSource == animation && hair.second->resetSourceHistory)
                    {
                        resetHistory = true;
                        hair.second->resetSourceHistory = false;
                    }
                }
                if (slot == poses.size())
                    poses.push_back({animationIndex, matrices, resetHistory});
                else if (poses[slot].animationNodeIndex != animationIndex || poses[slot].resetHistory != resetHistory ||
                    std::memcmp(&poses[slot].boneMatrices, &matrices, sizeof(matrices)) != 0)
                    poses.Set(slot, {animationIndex, matrices, resetHistory});
                ++slot;
            }
            while (poses.size() > slot) poses.pop_back();
        }
        {
            VANS_PROFILE_SCOPE("Light::SyncTransforms", Vans::ProfileCategory::RenderPrepare);
            SyncLightTransforms();
        }
        auto directionalLighting = m_LightManager.PrepareDirectionalLighting();
        snapshot.atmosphereLighting = BuildAtmosphereLightingFrame(directionalLighting);
        if (m_NearMediaSystem && static_cast<VansVKDevice*>(m_GraphicsDevice)->NeedsPathTracingScene())
            snapshot.worldFog = m_NearMediaSystem->CaptureWorldFog();
        {
            VANS_PROFILE_SCOPE("Light::ComputeShadowMatrices", Vans::ProfileCategory::RenderPrepare);
            auto& shadowCamera = snapshot.punctualShadow.camera;
            shadowCamera.position = view.position;
            shadowCamera.forward = view.forward;
            shadowCamera.up = view.up;
            shadowCamera.verticalFovRadians = view.fieldOfViewRadians;
            shadowCamera.aspectRatio = view.aspectRatio;
            shadowCamera.nearPlane = view.nearClip;
            shadowCamera.farPlane = view.farClip;
            shadowCamera.viewportWidth = view.viewportWidth;
            shadowCamera.viewportHeight = view.viewportHeight;
            m_LightManager.UpdateLightShadowMatrixData(shadowCamera, directionalLighting, m_StartupResources.cascadeResolution);
        }
        {
            VANS_PROFILE_SCOPE("Light::BuildFrameData", Vans::ProfileCategory::RenderPrepare);
            // Disabled shadows publish an empty light list with the shared cascade camera.
            if (!m_StartupResources.features.punctualShadows) snapshot.punctualShadow.prepared = true;
            snapshot.light = m_LightManager.BuildRenderLightFrameData(std::move(directionalLighting),
			m_StartupResources.features.punctualShadows ? &snapshot.punctualShadow : nullptr,
                m_StartupResources.punctualAtlasResolution);
            const auto sky = GetSkyLightingSettings();
            snapshot.light.skyLighting = BuildSkyLightingFrame(sky.intensity, sky.enabled);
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
				if (!node || !node->m_Mesh || !Vans::VansTransformStore::IsAllocated(node->m_TransformID) ||
					Vans::VansTransformStore::GetGeneration(node->m_TransformID)!=node->GetTransformBindingGeneration()) continue;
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

	}
	if (m_ImpactDecals) m_ImpactDecals->Tick(deltaTime);
	if (m_LoadMode == VansSceneLoadMode::Runtime && m_GameplayRuntime)
	{
		const auto service = std::dynamic_pointer_cast<Vans::VansAnimationEventActionService>(
			m_GameplayRuntime->Services().Resolve(Vans::VansMakeStableId<Vans::VansActionServiceIdTag>("Service.AnimationEvents")));
		if (service) service->PublishEvaluatedEvents();
	}
    const auto* renderStorage = m_RuntimeWorld
        ? m_RuntimeWorld->FindStorage<Vans::VansRuntimeRenderComponent>(Vans::VansRuntimeComponentType_Render) : nullptr;
    bool sourcesChanged=false;
    {
        VANS_PROFILE_SCOPE("RenderSources::PrepareOwnerBindings",Vans::ProfileCategory::RenderPrepare);
        CollectRenderSourceChanges();
        sourcesChanged=RefreshMainRenderProxySources(renderStorage);
    }
    {
        VANS_PROFILE_SCOPE("Material::CaptureFrameData",Vans::ProfileCategory::RenderPrepare);
        snapshot.materials=m_MaterialManager.CaptureUniqueOwnerRenderMaterialFrameData(m_PublishedActiveMaterials);
    }
    {
        VANS_PROFILE_SCOPE("RenderWorld::ExtractProxyAndVisibility", Vans::ProfileCategory::RenderPrepare);
        // Material owners publish changed payloads before this frame's source
        // deltas are consumed, so alpha/cache invalidation stays on the same frame.
        CollectRenderSourceChanges();
		if(m_MainRenderProxySourcesDirty)sourcesChanged=RefreshMainRenderProxySources(renderStorage)||sourcesChanged;

        if (m_RenderDrivenMembershipDirty) RebuildRenderDrivenMembership();
        for (const auto& selected : drawLods)
            if (const auto found = m_RenderDrawLocations.find(selected.first); found != m_RenderDrawLocations.end())
                for (auto location : found->second)
                {
                    location.level=selected.second;
                    snapshot.drawLods.push_back(location);
                }

        // One immutable page per pose. Evaluation alone does not change skinned geometry.
        // Independent deformations and custom shadow positions still need a fresh capture.
        for (std::size_t i = 0; i < snapshot.animations.size(); ++i)
        {
            const auto& pose = snapshot.animations[i];
            const bool changed = i >= m_PublishedAnimations.size() || &pose != &m_PublishedAnimations[i];
            for (const auto* node : GetAnimationRenderNodes(m_AnimationNodes[pose.animationNodeIndex]))
            {
                if (!node) continue;
                const auto* pass = node->m_Material ? node->m_Material->GetPunctualShadowPassBinding() : nullptr;
                if (changed || node->m_ClothRenderBinding || !node->HasValidSkeletalSkinningResources() ||
                    node->BuildVertexFeatureMask() != VANS_VERTEX_FEATURE_SKELETAL_SKINNING || (pass && !pass->builtinShadowPosition))
                    MarkRenderSourceDirty(node);
            }
        }
        m_PublishedAnimations = snapshot.animations;
        for (const auto& lod : drawLods)
            if (const auto found = m_MainRenderProxyBindings.find(lod.first); found != m_MainRenderProxyBindings.end())
                for (const auto index : found->second.sourceIndices)
                    if (m_MainRenderProxySources[index].selectedLod != lod.second)
                    {
                        m_MainRenderProxySources[index].selectedLod = lod.second;
                        MarkRenderSourceDirty(lod.first,true,true);
                    }
        // Only source owners that changed (plus one previous-transform settling
        // frame) reach binding capture. Static nodes are never polled here.
        for (const auto* node : m_DirtyRenderSources)
        {
            const auto found = m_MainRenderProxyBindings.find(node);
            if (found == m_MainRenderProxyBindings.end() || found->second.sourceIndices.empty()) continue;
            auto& binding = found->second;
            const bool wasEnabled = binding.enabled;
            const auto previousSpatialViews=binding.spatialViews;
            CaptureMainRenderProxyBinding(m_MainRenderProxySources[binding.sourceIndices.front()],
                m_RenderDrivenEntities, renderStorage, output.mutationsBeforeFrame);
            if (wasEnabled != binding.enabled || previousSpatialViews != binding.spatialViews)
                m_RenderSourceLayoutDirty = true;
            if (!binding.enabled || m_RenderSourceLayoutDirty) continue;
            for (const auto index : binding.sourceIndices)
            {
                const auto& source = m_MainRenderProxySources[index];
                const bool opaque = source.cullClass == VansMainCameraCullClass::Opaque;
                if (!opaque && source.cullClass != VansMainCameraCullClass::Hair) continue;
                const auto* common = static_cast<const VansCommonRenderNode*>(source.node);
                const auto* material = common->m_Material;
                const bool shadow = common->m_SupportShadow && material &&
                    (material->GetShadowPassBinding() || material->GetPunctualShadowPassBinding());
                const bool hasGBuffer = opaque && common->GetPublishedDrawBinding(common->ResolveDrawLod(source.selectedLod), VansPass::GBUFFER);
                if (common->m_SupportShadow != (source.shadowCasterIndex != UINT32_MAX) ||
                    shadow != (source.shadowDrawIndex != UINT32_MAX) ||
                    hasGBuffer != (source.opaqueDrawIndex != UINT32_MAX))
                {
                    m_RenderSourceLayoutDirty = true;
                    break;
                }
            }
        }
        if (sourcesChanged) ReleaseStaleMainRenderProxyBindings(output.mutationsBeforeFrame);
        const bool hasTextureStreams = HasProjectTextureStreams();
        // Texture entries refer to source indices, independent of the packed draw and shadow lists.
        const bool resetTextures = sourcesChanged || hasTextureStreams != m_RenderPublicationHasTextureStreams;
        if (resetTextures) m_TextureUsageBounds = {};
        m_RenderPublicationHasTextureStreams = hasTextureStreams;
        const auto captureCaster = [](const MainRenderProxySource& source) {
            const auto& binding = *source.binding;
            const auto& node = *static_cast<const VansCommonRenderNode*>(source.node);
            VansRenderShadowCasterInput caster;
            caster.proxy = binding.handle;
            caster.contentRevision = binding.contentRevision;
            caster.updateRevision = binding.updateRevision;
            caster.cascadeSpatialIndexed = (binding.spatialViews & VansRenderSpatialCascade) != 0;
            caster.materialIdentity = node.m_Material ? node.m_Material->GetRenderResourceId() : 0;
            caster.shadowCasterMask = node.m_ShadowCasterMask;
            caster.dynamic = node.m_ClothRenderBinding || node.m_AnimationEnabled || node.m_HasSkeletonBone;
            caster.hasBounds = node.HasWorldBounds();
            if (caster.hasBounds) caster.bounds = node.GetWorldBounds();
            return caster;
        };
        m_RenderPreparationSources.clear();
        if (resetTextures || m_RenderSourceLayoutDirty || !m_RenderSourcePublicationReady)
        {
            ++m_RenderSourcePreparationStats.membershipRebuilds;
            VANS_PROFILE_SCOPE("RenderSources::RebuildPublishedMembership", Vans::ProfileCategory::RenderPrepare);
            m_PublishedMainCameraCull.Clear(); m_PublishedShadowCasters.clear();
            m_PublishedTransforms.clear(); m_PublishedShadowDraws.clear(); m_PublishedOpaqueDraws.clear();
            m_PublishedMainCameraCull.Reserve(m_MainRenderProxySources.size(), m_HairRenderNodes.size() + m_DecalRenderNodes.size());
            for (std::size_t index = 0; index < m_MainRenderProxySources.size(); ++index)
            {
                auto& source = m_MainRenderProxySources[index];
                auto& binding = *source.binding;
                source.shadowCasterIndex = source.shadowDrawIndex = source.opaqueDrawIndex = source.cullDetailIndex = UINT32_MAX;
                auto& entry = source.textureBoundsEntry;
                if (resetTextures) entry = VansRenderBoundsIndex::InvalidIndex;
                if (source.firstForNode)
                {
                    binding.capturedTransformIndex = UINT32_MAX;
                    binding.capturedCasterIndex = UINT32_MAX;
                }
                if (!binding.enabled && entry != VansRenderBoundsIndex::InvalidIndex)
                    m_TextureUsageBounds.Erase(std::exchange(entry, VansRenderBoundsIndex::InvalidIndex));
                if (!binding.enabled) continue;
                m_RenderPreparationSources.push_back(index);
                if (binding.spatialViews & VansRenderSpatialCamera)
                    m_PublishedMainCameraCull.AppendRetained(binding.handle, source.cullClass);
                else
                {
                    VansRenderMainCameraCullDetail detail{source.node->m_NodeName, {}};
                    TryGetStaticNodeWorldBounds(source.node, detail.bounds);
                    source.cullDetailIndex = static_cast<std::uint32_t>(m_PublishedMainCameraCull.Details().size());
                    m_PublishedMainCameraCull.AppendDetailed(binding.handle, source.cullClass, std::move(detail));
                }
                if ((source.cullClass == VansMainCameraCullClass::Opaque || source.cullClass == VansMainCameraCullClass::Hair) &&
                    static_cast<const VansCommonRenderNode*>(source.node)->m_SupportShadow)
                {
                    if (binding.capturedCasterIndex == UINT32_MAX)
                    {
                        binding.capturedCasterIndex = static_cast<std::uint32_t>(m_PublishedShadowCasters.size());
                        m_PublishedShadowCasters.push_back(captureCaster(source));
                    }
                    source.shadowCasterIndex = binding.capturedCasterIndex;
                }
                if (hasTextureStreams && source.cullClass == VansMainCameraCullClass::Opaque &&
                    (entry == VansRenderBoundsIndex::InvalidIndex || binding.sourceValueDirty))
                {
                    VansRenderBounds bounds;
                    TryGetStaticNodeWorldBounds(source.node, bounds);
                    const VansRenderBoundsIndex::Entry value{static_cast<std::uint32_t>(index), bounds, bounds.IsValid()};
                    if (entry == VansRenderBoundsIndex::InvalidIndex) entry = m_TextureUsageBounds.Insert(value);
                    else m_TextureUsageBounds.Replace(entry, value);
                }
            }
        }
        else
        {
            for (const auto* node : m_DirtyRenderSources)
            {
                const auto found = m_MainRenderProxyBindings.find(node);
                if (found == m_MainRenderProxyBindings.end()) continue;
                for (const auto index : found->second.sourceIndices)
                {
                    auto& source = m_MainRenderProxySources[index];
                    if (!source.binding->enabled) continue;
                    m_RenderPreparationSources.push_back(index);
                    // A settling-only visit updates PrevModel below, without
                    // republishing unchanged cull/caster/texture spatial inputs.
                    if (!source.binding->sourceValueDirty) continue;
                    VansRenderBounds bounds;
                    TryGetStaticNodeWorldBounds(source.node, bounds);
                    if (source.cullDetailIndex != UINT32_MAX)
                        m_PublishedMainCameraCull.EditDetail(source.cullDetailIndex, [&](auto& detail) { detail.bounds = bounds; });
                    // Opaque and hair sources are registered first. Duplicate draws share one caster.
                    if (source.firstForNode && source.shadowCasterIndex != UINT32_MAX)
                        m_PublishedShadowCasters.Set(source.shadowCasterIndex, captureCaster(source));
                    if (source.textureBoundsEntry != VansRenderBoundsIndex::InvalidIndex)
                        m_TextureUsageBounds.Replace(source.textureBoundsEntry, {static_cast<std::uint32_t>(index), bounds, bounds.IsValid()});
                }
            }
        }
        if (hasTextureStreams)
        {
            // Camera-dependent demand is a spatial query over retained inputs,
            // not a second scene-wide source extraction.
            VANS_PROFILE_SCOPE("TextureStreaming::QueryPublishedSources", Vans::ProfileCategory::RenderPrepare);
            m_TextureUsageBounds.QueryClipFrustum(view.projection * view.view, 0xffffffffu, m_TextureUsageCandidates);
            VansSceneTextureUsageCollector textureUsage(*this, view, snapshot.textureDemand);
            for (const auto index : m_TextureUsageCandidates)
            {
                const auto& source = m_MainRenderProxySources[index];
                VansRenderBounds bounds;
                TryGetStaticNodeWorldBounds(source.node, bounds);
                textureUsage.Observe(*source.node, source.cullClass, bounds);
            }
        }
        m_RenderSourcePreparationStats.totalSources=m_MainRenderProxySources.size();
        m_RenderSourcePreparationStats.preparedSources=m_RenderPreparationSources.size();
        m_RenderSourcePreparationStats.dirtyNodes=m_DirtyRenderSources.size();
        snapshot.mainCameraCull = m_PublishedMainCameraCull;
    }
	ExtractProjectRenderPassFrame(snapshot, view.position);
    m_FrameDraws.Seal(snapshot.frameDraws, snapshot.projectPasses);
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
		// 联合阶段覆盖原 Transform 捕获与 Shadow 发布，性能应与两个旧 scope 的合计对照。
		VANS_PROFILE_SCOPE("RenderData::CaptureTransformsAndShadowDraws", Vans::ProfileCategory::RenderPrepare);
        snapshot.shadowOpaqueNodeCount=static_cast<std::uint32_t>(m_OpaqueRenderNodes.size());
        snapshot.shadowHairNodeCount=static_cast<std::uint32_t>(m_HairRenderNodes.size());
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
        const auto buildSkinnedShadowBounds = [&](const VansRenderNode& node, const VansMesh* mesh,
            const glm::mat4& model) -> std::optional<VansRenderBounds>
        {
            const auto& deformation = node.m_VertexDeformationState;
            if (!mesh || !mesh->HasLocalOBB() || !node.m_Material ||
                node.BuildVertexFeatureMask() != VANS_VERTEX_FEATURE_SKELETAL_SKINNING ||
                !deformation.HasValidSkeletalSkinningResources() ||
                (!node.m_Material->GetPunctualShadowPassBinding() || !node.m_Material->GetPunctualShadowPassBinding()->builtinShadowPosition))
                return std::nullopt;
            const auto* cascadeBinding = node.m_Material->GetShadowPassBinding();
            if ((cascadeBinding && !cascadeBinding->builtinShadowPosition) ||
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
        for (const auto sourceIndex : m_RenderPreparationSources)
        {
            auto& source = m_MainRenderProxySources[sourceIndex];
            auto* node = source.node;
            auto& proxyBinding = *source.binding;
            if (!proxyBinding.enabled || proxyBinding.transformSlot == VANS_INVALID_RENDER_TRANSFORM_SLOT) continue;
            if (source.firstForNode)
            {
                const bool modelChanged=node->PrepareModelDataForRenderFrame();
                const auto& model = node->GetPreparedModelData();
                VansRenderTransformFrameData transform;
                transform.proxy=proxyBinding.handle; transform.transformSlot=proxyBinding.transformSlot;
                transform.modelMatrix=model.ModelMatrix; transform.normalMatrix=model.NormalMatrix;
                transform.position=model.Postion; transform.scale=model.Scale; transform.previousModelMatrix=model.PrevModelMatrix;
                if (proxyBinding.capturedTransformIndex == UINT32_MAX)
                {
                    proxyBinding.capturedTransformIndex=static_cast<std::uint32_t>(m_PublishedTransforms.size());
                    m_PublishedTransforms.push_back(std::move(transform));
                }
                else if(modelChanged)m_PublishedTransforms.Set(proxyBinding.capturedTransformIndex, std::move(transform));
                if (std::memcmp(&model.ModelMatrix, &model.PrevModelMatrix, sizeof(model.ModelMatrix)) != 0)
                    m_RenderTransformSettle.push_back(node);
            }
            auto* mesh=node->ResolveDrawLod(source.selectedLod);
            const auto* material=node->m_Material;
            VansGeometryKey geometry;
            std::uint64_t geometryRevision=0;
            if (mesh)
            {
                geometry=mesh->GetDrawGeometry();
                geometryRevision=mesh->GetGeometryContentRevision();
            }
            const VansDrawInstanceDataGPU instance{static_cast<std::int32_t>(proxyBinding.transformSlot),
                material ? material->GetGlobalMaterialIndex() : -1,node->BuildVertexFeatureMask(),0};
            if (source.cullClass == VansMainCameraCullClass::Opaque &&
                (source.opaqueDrawIndex==UINT32_MAX || proxyBinding.drawInputsDirty))
            {
                const auto* resource=node->GetPublishedDrawBinding(mesh,VansPass::GBUFFER);
                if (material && material->GetGBufferPassBinding() && !resource)
                    throw std::runtime_error("Opaque resource owner did not publish its GBuffer binding");
                if (resource)
                {
                    VansRenderOpaqueDrawInput draw;
                    draw.proxy=proxyBinding.handle; draw.stableOrder=source.stableOrder;
                    draw.transformIndex=proxyBinding.capturedTransformIndex; draw.mesh=mesh; draw.resourceBinding=resource;
                    draw.geometry=geometry; draw.geometryRevision=geometryRevision; draw.instanceData=instance;
                    draw.instanceData.passUser0 = SurfaceEffectCode(*node);
                    draw.requiresGlobalMaterialIndex=material && material->RequiresGlobalMaterialIndex();
                    if (source.opaqueDrawIndex == UINT32_MAX)
                    {
                        source.opaqueDrawIndex=static_cast<std::uint32_t>(m_PublishedOpaqueDraws.size());
                        m_PublishedOpaqueDraws.push_back(std::move(draw));
                    }
                    else m_PublishedOpaqueDraws.Set(source.opaqueDrawIndex, std::move(draw));
                }
            }
            if (source.shadowCasterIndex == UINT32_MAX) continue;
            if (node->HasValidSkeletalSkinningResources())
            {
                const auto& caster=std::as_const(m_PublishedShadowCasters)[source.shadowCasterIndex];
                if (!caster.hasBounds)
                    if (const auto bounds=buildSkinnedShadowBounds(*node,mesh,node->GetPreparedModelData().ModelMatrix))
                        m_PublishedShadowCasters.Edit(source.shadowCasterIndex,[&](auto& value) {
                            value.hasBounds=true; value.bounds=*bounds;
                        });
            }
            if(source.shadowDrawIndex!=UINT32_MAX && !proxyBinding.drawInputsDirty)continue;
            const auto* binding=material ? material->GetShadowPassBinding() : nullptr;
            const auto* punctualBinding=material ? material->GetPunctualShadowPassBinding() : nullptr;
            if (!material || (!binding && !punctualBinding)) continue;
            VansRenderShadowDrawInput draw;
            draw.proxy=proxyBinding.handle; draw.stableOrder=source.stableOrder; draw.casterIndex=source.shadowCasterIndex;
            draw.mesh=mesh; draw.passBinding=binding; draw.punctualPassBinding=punctualBinding;
            draw.resourceBinding=node->GetPublishedDrawBinding(mesh,VansPass::SHADOW);
            draw.punctualResourceBinding=node->GetPublishedDrawBinding(mesh,VansPass::PUNCTUAL_SHADOW);
            draw.instanceData=instance; draw.requiresGlobalMaterialIndex=material && material->RequiresGlobalMaterialIndex();
            draw.transformIndex=proxyBinding.capturedTransformIndex; draw.geometry=geometry; draw.geometryRevision=geometryRevision;
            const bool rigid=mesh && !mesh->m_HasAnimation && !mesh->m_HasNodeTransformAnimation &&
                !node->m_ClothRenderBinding && instance.vertexFeatureMask==0;
            const auto& caster=std::as_const(m_PublishedShadowCasters)[source.shadowCasterIndex];
            const bool builtin=binding && binding->builtinStaticShadow &&
                (!material || !material->m_Lit || !material->m_Lit->m_AlphaTestEnabled);
            draw.worldStaticEligible=rigid && builtin && !caster.dynamic && caster.hasBounds;
            draw.cascadeStaticEligible=rigid && builtin;
            if (source.shadowDrawIndex == UINT32_MAX)
            {
                source.shadowDrawIndex=static_cast<std::uint32_t>(m_PublishedShadowDraws.size());
                m_PublishedShadowDraws.push_back(std::move(draw));
            }
            else m_PublishedShadowDraws.Set(source.shadowDrawIndex, std::move(draw));
        }
        snapshot.transforms=m_PublishedTransforms; snapshot.shadowCasters=m_PublishedShadowCasters;
        snapshot.shadowDraws=m_PublishedShadowDraws; snapshot.opaqueDraws=m_PublishedOpaqueDraws;
        for (const auto* node : m_DirtyRenderSources)
            if (const auto found=m_MainRenderProxyBindings.find(node);found!=m_MainRenderProxyBindings.end())
            {found->second.preparationDirty=false;found->second.sourceValueDirty=false;found->second.drawInputsDirty=false;}
        m_DirtyRenderSources.clear();
        m_RenderSourceLayoutDirty=false; m_RenderSourcePublicationReady=true;
    }
	// 只投影已登记的折射网格。没有可信包围盒或穿过近裁面时，交给逐像素遮罩判定。
    if (!m_RefractiveSources.empty())
    {
        auto& params = snapshot.postProcess.params;
        params.m_RefractionTime = static_cast<float>(context.timing.elapsedSeconds);
        params.m_RefractionFocalScale = 0.5f * std::abs(view.projection[1][1]);
        const auto vp = view.projection * view.view;
        glm::vec2 lo(1.0f), hi(0.0f);
        for (const auto* node : m_RefractiveSources)
        {
            const auto index = m_MainRenderProxyBindings.at(node).capturedCasterIndex;
            if (index >= snapshot.shadowCasters.size() || !snapshot.shadowCasters[index].hasBounds)
            { lo = glm::vec2(0); hi = glm::vec2(1); break; }
            const auto& box = snapshot.shadowCasters[index].bounds.aabb;
            // 覆盖折射采样半径，屏幕矩形只做粗剔除。
            for (int i = 0; i < 8; ++i)
            {
                const glm::vec3 corner = glm::mix(box.min - 0.25f, box.max + 0.25f,
                    glm::bvec3(i & 1, i & 2, i & 4));
                const auto clip = vp * glm::vec4(corner, 1);
                if (clip.w <= 0.001f) { lo = glm::vec2(0); hi = glm::vec2(1); break; }
                const auto uv = glm::vec2(clip) / clip.w * glm::vec2(0.5f,-0.5f) + 0.5f;
                lo = glm::min(lo, uv);
                hi = glm::max(hi, uv);
            }
        }
        params.m_RefractionLeft = lo.x;
        params.m_RefractionTop = lo.y;
        params.m_RefractionRight = hi.x;
        params.m_RefractionBottom = hi.y;
    }
    snapshot.features.hasWater = HasWaterNodes();
	snapshot.features.physicalSkyEnabled = IsPhysicalSkyEnabled();
    snapshot.features.hasHair = m_StartupResources.features.hair && std::any_of(m_HairRenderNodes.begin(), m_HairRenderNodes.end(),
        [](const VansRenderNode* node) { return node && node->IsEnabled(); });
	snapshot.features.hasDecal = m_StartupResources.features.decals && HasDecalNodes();
	snapshot.features.hasForwardOpaquePreAtmosphere =
		HasForwardOpaquePreAtmosphereNodes();
	snapshot.features.hasRainPrecipitation = m_StartupResources.features.weather && rainState.enabled &&
		rainState.normalizedIntensity > 1.0e-4f;
	for (auto* volume : m_VolumeComponents.Refresh(m_SceneObjects,
		m_SceneObjectCollectionGeneration,m_SceneComponentMembershipRevision))
	{
		const auto& settings=volume->m_Settings;
		const auto id=volume->m_Owner.m_TransformID;
		if (!volume->IsEffectivelyEnabled() || !volume->m_Owner.IsActive() ||
			!Vans::VansTransformStore::IsAllocated(id)) continue;
		const auto source=m_VolumeSources.find(settings.source);
		if (source==m_VolumeSources.end()) continue;
		const auto model=Vans::VansTransformStore::Read(id).GetModelMatrix();
		if (!(std::abs(glm::determinant(model))>1.e-9f)) continue;
		const uint64_t instance=(uint64_t(Vans::VansTransformStore::GetGeneration(id))<<32)|id;
		snapshot.volumes.push_back({source->second,settings,model,
			settings.timeSeconds+volume->m_PlayedSeconds,instance});
		if (settings.playing)
			volume->m_PlayedSeconds+=settings.playbackRate*(m_LoadMode==VansSceneLoadMode::Editor ?
				context.timing.renderDeltaSeconds : context.timing.deltaSeconds);
	}
	if (hasParticleInstances)
	{
		// The worker overlaps transform and shadow capture. Publish only after the same-frame swap.
		if (particleWorkerScheduled)
		{
			VANS_PROFILE_WAIT("Particle::WaitForUpdate");
			m_ParticleManager.WaitForUpdateAndSwap();
		}
		m_ParticleManager.ForEachRuntime([&](auto handle, const VansParticleRuntime& runtime) {
			VansRenderParticleFrameData frame;
			frame.instance = handle;
			frame.asset = PrepareParticleRenderAsset(runtime.GetAsset());
			frame.data = runtime.ShareFrame();
			frame.volumetricInjectionEnabled = runtime.HasVolumetricInjectionEnabled();
			snapshot.particles.push_back(std::move(frame));
		});
	}
    if (m_LoadMode == VansSceneLoadMode::Editor)
    {
        if (auto preview=m_ParticlePreview.lock(); preview && preview->asset && preview->data)
        {
            if (preview->solo) snapshot.particles.clear();
            VansRenderParticleFrameData frame;
            // Outside the range of the bounded runtime pool. Distinguish seek/restart histories.
            frame.instance={UINT32_MAX-1,preview->generation};
            frame.asset=PrepareParticleRenderAsset(preview->asset);
            frame.data=preview->data;
            frame.volumetricInjectionEnabled=preview->volume;
            snapshot.particles.push_back(std::move(frame));
        }
    }
    if (!snapshot.particles.empty()) VansAppendParticleLights(snapshot);
	Vans::VansTransformStore::ClearDirty();
    return output;
}

void VansGraphics::VansScene::PreparePublishedShadowFrame(const VansRenderSceneFrameSnapshot& snapshot,
    const GlobalStateData& state,const GlobalStateData& punctualState,const GlobalStateData& worldState)
{
    VANS_PROFILE_SCOPE("Shadow::PreparePublishedResources",Vans::ProfileCategory::RenderPrepare);
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    const auto frameSlot=device->GetFrameResourceSlot();
    const bool reset=m_PreparedShadowSceneEpoch!=snapshot.sceneEpoch || m_PreparedShadowDrawSource.size()!=snapshot.shadowDraws.size() ||
        !m_PreparedShadowContext.Matches(state) || !m_PreparedPunctualShadowContext.Matches(punctualState) ||
        !m_PreparedWorldShadowContext.Matches(worldState);
    if(reset)
    {
        m_PreparedShadowDrawSource.clear();m_PreparedShadowClothSlots.clear();m_PreparedShadowShaderUsers.clear();
        m_PreparedWorldBindingUsers.clear();
        for(auto& source:m_PreparedWorldShadowSources)source.clear();
        m_PreparedWorldShadowEpochs.fill(0);
        for(auto& previous:m_PreparedShadowStateSources)previous.clear();
        m_PreparedShadowSceneEpoch=snapshot.sceneEpoch;
        m_PreparedShadowContext.Adopt(state);m_PreparedPunctualShadowContext.Adopt(punctualState);m_PreparedWorldShadowContext.Adopt(worldState);
    }
    auto& worldShader=GetWorldShadowShader();
    auto* passes=VansRenderPassManager::GetInstance();
    const std::vector<VkDescriptorSetLayout> worldLayouts{GetGlobalDescriptorSetLayout(),passes->GetWorldShadowCastLayout(),GetObjectDescriptorSetLayout()};
    auto& changed=m_ShadowChangedSources;changed.clear();
    m_PreparedShadowSlotBindings.resize(snapshot.shadowDraws.size());
    snapshot.shadowDraws.ForEachChangedPage(m_PreparedShadowDrawSource,[&](std::size_t first,const auto* draws,std::size_t count) {
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=first+offset;changed.push_back(static_cast<std::uint32_t>(index));
            const auto& draw=draws[offset];
            auto* node=static_cast<VansCommonRenderNode*>(draw.stableOrder<snapshot.shadowOpaqueNodeCount
                ? m_OpaqueRenderNodes[draw.stableOrder] : m_HairRenderNodes[draw.stableOrder-snapshot.shadowOpaqueNodeCount]);
            auto& slot=m_PreparedShadowSlotBindings[index];
            const auto prepare=[&](const VansGraphicsDrawBinding* source,VansGraphicsShader*& previous,
                const VansPreparedGraphicsDrawBinding*& native,const GlobalStateData& context)
            {
                auto* shader=source?source->passBinding->shader:nullptr;
                if(reset || shader!=previous)
                {
                    if(shader)++m_PreparedShadowShaderUsers[shader];
                    if(!reset && previous)
                    {
                        const auto found=m_PreparedShadowShaderUsers.find(previous);
                        if(--found->second==0)m_PreparedShadowShaderUsers.erase(found);
                    }
                    previous=shader;
                }
                native=shader?&shader->PublishNativeDrawBinding(*source,context):nullptr;
            };
            prepare(draw.resourceBinding,slot.shader,slot.native,state);
            prepare(draw.punctualResourceBinding,slot.punctualShader,slot.punctualNative,punctualState);
            const auto* world=draw.worldStaticEligible?&worldShader.PublishDrawBinding(*draw.mesh,worldLayouts):nullptr;
            if(reset || world!=slot.worldResource)
            {
                if(world)++m_PreparedWorldBindingUsers[world];
                if(!reset && slot.worldResource)
                {
                    const auto found=m_PreparedWorldBindingUsers.find(slot.worldResource);
                    if(--found->second==0)m_PreparedWorldBindingUsers.erase(found);
                }
                slot.worldResource=world;
            }
            slot.worldNative=world?&worldShader.PublishNativeDrawBinding(*world,worldState):nullptr;
            slot.sets=&node->m_ShadowDescSets;slot.geometry=draw.geometry;
            const auto location=std::lower_bound(m_PreparedShadowClothSlots.begin(),m_PreparedShadowClothSlots.end(),index);
            const bool found=location!=m_PreparedShadowClothSlots.end() && *location==index;
            if(draw.instanceData.vertexFeatureMask&VANS_VERTEX_FEATURE_CLOTH)
            {
                if(!found)m_PreparedShadowClothSlots.insert(location,static_cast<std::uint32_t>(index));
            }
            else if(found)m_PreparedShadowClothSlots.erase(location);
        }
    });
    // Cloth buffers and set3 rotate with the retired slot even when the source
    // geometry is still. Only this small owner roster needs a per-frame refresh.
    for(const auto index:m_PreparedShadowClothSlots)
    {
        const auto& draw=snapshot.shadowDraws[index];
        auto* node=static_cast<VansCommonRenderNode*>(draw.stableOrder<snapshot.shadowOpaqueNodeCount
            ? m_OpaqueRenderNodes[draw.stableOrder] : m_HairRenderNodes[draw.stableOrder-snapshot.shadowOpaqueNodeCount]);
        auto& slot=m_PreparedShadowSlotBindings[index];
        VansDrawPacket geometry; geometry.geometry=draw.geometry; geometry.descriptorSets=node->m_ShadowDescSets;
        if(!node->m_ClothRenderBinding || !node->m_ClothRenderBinding->ApplyGeometry(geometry))
            throw std::runtime_error("Published cloth shadow slot is unavailable");
        slot.geometry=geometry.geometry; slot.clothSets=std::move(geometry.descriptorSets); slot.sets=&slot.clothSets;
        changed.push_back(index);
    }
    bool nativeChanged=false,worldNativeChanged=false;
    {
        VANS_PROFILE_SCOPE("Shadow::PrepareResourcePipelines",Vans::ProfileCategory::RenderPrepare);
        for(const auto& entry:m_PreparedShadowShaderUsers)
        {
            nativeChanged=entry.first->PrepareDrawBindings(device->GetLogicDevice(),state) || nativeChanged;
            nativeChanged=entry.first->PrepareDrawBindings(device->GetLogicDevice(),punctualState) || nativeChanged;
        }
        for(const auto& [resource,users]:m_PreparedWorldBindingUsers)
        {
            const auto before=worldShader.PublishNativeDrawBinding(*resource,worldState);
            const auto& after=worldShader.PrepareNativeDrawBinding(device->GetLogicDevice(),*resource,worldState);
            worldNativeChanged=before.pipeline!=after.pipeline || before.pipelineLayout!=after.pipelineLayout || before.pipelineHash!=after.pipelineHash || worldNativeChanged;
        }
    }
    if(nativeChanged)for(auto& previous:m_PreparedShadowStateSources)previous.clear();
    snapshot.shadowDraws.ForEachChangedPage(m_PreparedShadowStateSources[frameSlot],[&](std::size_t first,const auto*,std::size_t count){
        for(std::size_t i=0;i<count;++i)changed.push_back(static_cast<std::uint32_t>(first+i));
    });
    m_CascadeShadowStates.BeginPublish(snapshot.shadowDraws.size(),reset);
    m_PunctualShadowStates.BeginPublish(snapshot.shadowDraws.size(),reset);
    if(nativeChanged)
    {
        changed.resize(snapshot.shadowDraws.size());
        std::iota(changed.begin(),changed.end(),0u);
    }
    else
    {
        for(const auto& delta:device->GetShadowCasterStore().Changes())
            if(!(delta.kinds&VansCasterRemoved))
            {
                const auto& draws=device->GetShadowCasterStore().CascadeSources(delta.after.proxy);
                changed.insert(changed.end(),draws.begin(),draws.end());
                const auto& punctual=device->GetShadowCasterStore().PunctualSources(delta.after.proxy);
                changed.insert(changed.end(),punctual.begin(),punctual.end());
            }
        std::sort(changed.begin(),changed.end());changed.erase(std::unique(changed.begin(),changed.end()),changed.end());
    }
    for(const auto index:changed)
    {
        const auto& draw=snapshot.shadowDraws[index];const auto& slot=m_PreparedShadowSlotBindings[index];
        if(slot.native)
        {
            m_CascadeShadowStates.Publish(index,draw,*slot.native,*slot.sets,slot.geometry,slot.shader->GetShaderBinaryHash(),frameSlot);
            const bool isStatic=draw.cascadeStaticEligible && m_DirectionalShadowCasterStability.Observe(draw.proxy,snapshot.transforms[draw.transformIndex].modelMatrix);
            m_CascadeShadowStates.SetStatic(index,isStatic);
        }
        else m_CascadeShadowStates.Remove(index);
        if(slot.punctualNative)m_PunctualShadowStates.Publish(index,draw,*slot.punctualNative,*slot.sets,slot.geometry,slot.punctualShader->GetShaderBinaryHash(),frameSlot);
        else m_PunctualShadowStates.Remove(index);
    }
    m_CascadeShadowStates.EndPublish();m_PunctualShadowStates.EndPublish();
    m_PreparedShadowStateSources[frameSlot]=snapshot.shadowDraws;
    // World 描述符按已退役 slot 固定，每个 slot 只同步变化页；冷缓存绘制不再解析资源。
    if(worldNativeChanged)for(auto& previous:m_PreparedWorldShadowSources)previous.clear();
    auto& worldStore=m_WorldShadowStates[frameSlot];auto& previous=m_PreparedWorldShadowSources[frameSlot];
    const bool resetWorld=m_PreparedWorldShadowEpochs[frameSlot]!=snapshot.sceneEpoch || previous.size()!=snapshot.shadowDraws.size();
    worldStore.BeginPublish(snapshot.shadowDraws.size(),resetWorld);
    const std::vector<VkDescriptorSet> worldSets{GetGlobalDescriptorSet(),passes->GetWorldShadowCastSet(frameSlot),GetObjectDescriptorSet()};
    snapshot.shadowDraws.ForEachChangedPage(previous,[&](std::size_t first,const auto* draws,std::size_t count){
        for(std::size_t offset=0;offset<count;++offset)
        {
            const auto index=static_cast<std::uint32_t>(first+offset);const auto& draw=draws[offset];
            const auto& slot=m_PreparedShadowSlotBindings[index];
            if(slot.worldNative)worldStore.Publish(index,draw,*slot.worldNative,worldSets,draw.geometry,worldShader.GetShaderBinaryHash());
            else worldStore.Remove(index);
        }
    });
    worldStore.EndPublish();previous=snapshot.shadowDraws;m_PreparedWorldShadowEpochs[frameSlot]=snapshot.sceneEpoch;
    m_PreparedShadowDrawSource=snapshot.shadowDraws;
}

void VansGraphics::VansScene::PrepareRenderObjectFrameData(
    const VansRenderSceneFrameSnapshot& sceneSnapshot)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
    auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
    {
        VANS_PROFILE_SCOPE("RenderData::ApplyDrawLods", Vans::ProfileCategory::RenderPrepare);
        for (const auto& lod:sceneSnapshot.drawLods)
        {
            const auto& nodes=GetSceneDrawNodes(lod.bucket);
            auto* node=lod.nodeIndex<nodes.size()?nodes[lod.nodeIndex]:nullptr;
            if (!node || node->m_TransformID!=lod.transformId) continue;
            node->SetDrawMesh(node->ResolveDrawLod(lod.level));
        }
    }
    {
        VANS_PROFILE_SCOPE("RenderData::UploadTransformSnapshot", Vans::ProfileCategory::RenderPrepare);
        const auto slot=vkDevice->GetFrameResourceSlot();
        auto& previous=m_UploadedTransformPages[slot];
        if(m_UploadedTransformEpochs[slot]!=sceneSnapshot.sceneEpoch)
        {
            previous.clear(); m_UploadedTransformEpochs[slot]=sceneSnapshot.sceneEpoch;
        }
        sceneSnapshot.transforms.ForEachChangedPage(previous,[&](std::size_t,const auto* transforms,std::size_t count) {
            for(std::size_t index=0;index<count;++index)
            {
                const auto& transform=transforms[index];
                ModelDataStruct model;
                model.ModelMatrix=transform.modelMatrix; model.NormalMatrix=transform.normalMatrix;
                model.Postion=transform.position; model.Scale=transform.scale; model.PrevModelMatrix=transform.previousModelMatrix;
                UpdateMappedInstanceTransformData(model,transform.transformSlot);
            }
        });
        previous=sceneSnapshot.transforms;
    }
    {
        VANS_PROFILE_SCOPE("RenderData::UploadMaterialSnapshot", Vans::ProfileCategory::RenderPrepare);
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
}

void VansGraphics::VansScene::RefreshClothLightingTextures(const VansClothInputs& material)
{
    VANS_ASSERT_RENDER_THREAD();
    const std::array<VansTexture*, 5> textures{material.m_BaseColorTexture, material.m_NormalTexture,
        material.m_OpacityTexture ? material.m_OpacityTexture : material.m_AoTexture,
        material.m_RoughnessTexture, material.m_AoTexture};
    for (const auto& instance : m_RayTracingGeometry->materials)
    {
        if (instance.clothMaterialIndex != static_cast<uint32_t>(material.owner.GetGlobalMaterialIndex())) continue;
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
    const GlobalStateData& opaqueState,const GlobalStateData& shadowState,const GlobalStateData& punctualState,const GlobalStateData& worldState)
{
    VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
    VANS_PROFILE_SCOPE("Scene::PrepareRenderBackendData", Vans::ProfileCategory::RenderPrepare);
	if (!sceneSnapshot.sceneReady)
		return;
	auto* vkDevice = static_cast<VansVKDevice*>(m_GraphicsDevice);
	if (m_StartupResources.features.weather || m_StartupResources.features.terrain)
	{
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
		if (vkDevice == nullptr ||
			!m_SurfaceWeatherFrameBuffers.at(vkDevice->GetFrameResourceSlot()).SetBufferData(
				&weatherFrame, 0, sizeof(weatherFrame)))
			throw std::runtime_error("Surface-weather frame UBO upload failed.");
	}

	if (vkDevice && m_StartupResources.features.pcg)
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
            view.position,view.projection*view.view,vkDevice->GetFrameResourceSlot(),error,
            vkDevice->NeedsPathTracingScene()))
			VANS_LOG_ERROR("[PCG] Vegetation residency update failed: " << error);
        m_VegetationCollection->ForEach([&](VansVegetationSystem& system) {
            system.PrepareWindFrame(sceneSnapshot.vegetationWind);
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
		if (particle.data && !particle.data->medium.empty())
			volumetricParticles.insert(volumetricParticles.end(),
				particle.data->medium.begin(), particle.data->medium.end());
	}
    if (vkDevice)
    {
        VANS_PROFILE_SCOPE("Particle::PrepareSurfaceDraws", Vans::ProfileCategory::Particles);
        m_ParticleRenderSystem.Prepare(*vkDevice,GetGlobalDescriptorSetLayout(),GetGlobalDescriptorSet(),
            view,sceneSnapshot.particles);
    }
	if (m_NearMediaSystem)
		m_NearMediaSystem->Prepare(
			view, volumetricParticleFeatureRequested, volumetricParticles);

    {
        VANS_PROFILE_SCOPE("Animation::UploadRenderData", Vans::ProfileCategory::Animation);
        UploadAnimationRenderData(sceneSnapshot, view.historyReset != VansRenderViewHistoryReset::None);
    }
	{
        VANS_PROFILE_SCOPE("RenderData::UpdateNodesBeforeRecord", Vans::ProfileCategory::RenderPrepare);
		if (!sceneSnapshot.projectPasses.configuration || sceneSnapshot.projectPasses.configuration->passes.empty())
			PrepareRenderObjectFrameData(sceneSnapshot);
		UpdateRenderNodesDataBeforeRecord(view, sceneSnapshot);
        PreparePublishedShadowFrame(sceneSnapshot,shadowState,punctualState,worldState);
        PreparePublishedOpaqueFrame(sceneSnapshot,opaqueState);
        PrepareFrameDraws(sceneSnapshot,opaqueState,shadowState,punctualState);
    }
}

void VansGraphics::VansScene::RecordFrameUploads(
	VansVKCommandBuffer& cmd, uint32_t frameSlot,
	const VansRenderSceneFrameSnapshot& sceneSnapshot,
    VansGILightingContentChanges& lightingChanges)
{
    VANS_PROFILE_SCOPE("Frame::Upload.RecordCommands", Vans::ProfileCategory::RenderPrepare);
    m_ParticleRenderSystem.RecordGpuBatches(cmd,frameSlot);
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
	if (m_StartupResources.features.terrain)
	{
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
	}
    m_MaterialManager.RecordPendingSkinProfileLUTUploads(cmd);
    VansTexture* emissiveArray = m_RectLightRenderResources.EmissiveArray();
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
	if (!m_StartupResources.features.terrain) return;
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

