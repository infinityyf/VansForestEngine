#include "VansSceneContentBuildExecutor.h"

#include "../../ProjectSystem/VansProjectSettings.h"
#include "../../SceneCore/VansSceneProjectContext.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../Util/VansLog.h"
#include "VansSceneEnvironmentNodeBuilder.h"
#include "VansSceneAssembly.h"
#include "VansSceneLoadProfile.h"
#include "VansSceneMaterialBuilder.h"
#include "VansSceneRenderNodeBuilder.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansMesh.h"
#include "../../PcgCore/Storage/VansPcgSplineFieldStorage.h"
#include "../WaterCore/VansWaterGeometryClipmap.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace VansGraphics
{
namespace
{
template <typename T>
void ApplyOptionalValue(const std::optional<T>& source, T& destination)
{
	if (source.has_value())
	{
		destination = *source;
	}
}
}

VansSceneContentBuildResult VansSceneContentBuildExecutor::BuildFromPlan(
	VansScene& scene,
	VkDevice& nativeDevice,
	VansVKDevice& device,
	const Vans::VansSceneContentBuildPlan& buildPlan,
	const std::filesystem::path& sceneSourcePath,
	const Vans::VansSceneProjectContext& project)
{
	const auto failure = [](VansSceneContentBuildFailure reason, std::string error)
	{
		return VansSceneContentBuildResult{ false, reason, std::move(error) };
	};

	const std::string sceneSourcePathString = sceneSourcePath.u8string();
	const Vans::VansSceneRenderSettingsConfig& renderSettings = buildPlan.renderSettings;
	scene.SetEnvironmentSettings(renderSettings.environment);
	scene.SetRainSettings(renderSettings.rain);
    std::string windError;
    if (!scene.ApplyWindSettings(renderSettings.wind, windError))
        return failure(VansSceneContentBuildFailure::DomainInitializationFailed, windError);
	ApplyPostProcessSettings(scene.GetPostProcessProfile(), renderSettings.postProcess);
	ApplyMainCameraHiZCullSettings(scene, renderSettings.mainCameraHiZCulling);
	if (!project.root.empty())
	{
		const auto& projectSettings = project.settings;
		ApplyProjectMainCameraHiZCullSettings(
			scene,
			projectSettings.GetMainCameraHiZCullSettings());
		std::string cameraSettingsError;
		if (!scene.SetCameraLensLimits(
			projectSettings.GetCameraLensLimits(), cameraSettingsError))
		{
			return failure(
				VansSceneContentBuildFailure::ProjectCameraSettingsFailed,
				"Project camera lens settings failed: " + cameraSettingsError);
		}
	}
	if (device.GetShaderTarget().lightingFeatures.localReflectionProbe)
		scene.GetReflectionProbeSystem()->LoadFromSceneConfig(buildPlan.reflectionProbes, sceneSourcePathString, project.root);
	ApplyGISettings(scene, renderSettings.globalIllumination);

	std::string materialError;
    if (!VansSceneMaterialBuilder::LoadMaterials(scene, buildPlan.materials, project, materialError))
        return failure(VansSceneContentBuildFailure::MaterialBuildFailed, materialError);

	const auto objectStart = SceneLoadStart();
	const VansSceneObjectBuildResult objectBuild =
		VansSceneAssembly::BuildObjects(
			scene, nativeDevice, buildPlan.objects, project);
	LogSceneLoadPhase("scene.objects", objectStart);
	if (!objectBuild.m_Built)
	{
		return failure(
			VansSceneContentBuildFailure::ObjectBuildFailed,
			objectBuild.m_Error.empty()
				? "Scene object build failed"
				: objectBuild.m_Error);
	}

	if (!buildPlan.renderNodes.empty())
	{
		std::string error;
		if (!VansSceneRenderNodeBuilder::BuildRenderNodes(
			scene, nativeDevice, buildPlan.renderNodes, error))
		{
			VANS_LOG_ERROR("[SceneBuild] Configured render-node build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::ConfiguredRenderNodeBuildFailed,
				std::move(error));
		}
	}

	const auto& features = device.GetShaderTarget().features;
	if (features.pcg && features.terrain && buildPlan.splines)
	{
		std::string error;
		auto field = Vans::VansPcgSplineFieldStorage::Load(
			Vans::VansPcgSplineFieldStorage::CachePath(project.root,buildPlan.splineAssetGuid),
			*buildPlan.splines,buildPlan.terrain->asset,error);
		if (field) VANS_LOG("[PCG] Loaded baked spline fields.");
		else field=Vans::VansPcgSplineFieldBuilder::Build(*buildPlan.splines, buildPlan.terrain->asset, {}, error);
		VansWaterGeometryConfig geometry;
		if (features.water && buildPlan.water)
		{
			const auto& source=buildPlan.water->geometry;
			if (source.meshDim) geometry.m_MeshDim=*source.meshDim;
			if (source.lodCount) geometry.m_LodCount=*source.lodCount;
			if (source.basePatchSize) geometry.m_BasePatchSize=*source.basePatchSize;
		}
		if (!field || (features.water && buildPlan.water && !VansWaterGeometryClipmap::ValidateRiverFieldBudget(*field,geometry,error)) ||
			!scene.PublishSplineField(field, error))
		{
			VANS_LOG_ERROR("[PCG] Spline field build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::SplineFieldBuildFailed,
				std::move(error));
		}
		scene.SetSplineAssetGuid(buildPlan.splineAssetGuid);
	}
	std::shared_ptr<const Vans::VansTerrainAsset> effectiveTerrain;
	if (features.terrain && buildPlan.terrain)
	{
		auto terrain = *buildPlan.terrain;
		if (const auto& field = scene.GetSplineFieldSnapshot()) terrain.asset = field->effectiveTerrain;
		effectiveTerrain = terrain.asset;
		std::string error;
		if (!VansSceneEnvironmentNodeBuilder::BuildTerrainNode(scene, device, terrain, error))
		{
			VANS_LOG_ERROR("[SceneBuild] Terrain node build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::TerrainBuildFailed,
				std::move(error));
		}
	}

	// 空集合不分配植被 GPU 批次，允许随后在编辑器中绑定用户新建的配方。
	if (features.vegetation)
	{
		std::string error;
		if (!VansSceneEnvironmentNodeBuilder::BuildVegetationNode(scene, nativeDevice,
			features.pcg && buildPlan.vegetation ? *buildPlan.vegetation : Vans::VansPcgRecipeAsset{}, project.repository, error))
		{
			VANS_LOG_ERROR("[SceneBuild] Vegetation node build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::VegetationBuildFailed,
				std::move(error));
		}
	}

	if (features.water && buildPlan.water)
	{
		std::string error;
		if (!VansSceneEnvironmentNodeBuilder::BuildWaterNode(
			scene, device, *buildPlan.water, effectiveTerrain, error))
		{
			VANS_LOG_ERROR("[SceneBuild] Water node build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::WaterBuildFailed,
				std::move(error));
		}
	}

	const auto domains=VansSceneAssembly::InitializeDomains(scene, project);
	if(!domains.m_Built) return failure(VansSceneContentBuildFailure::DomainInitializationFailed,domains.m_Error);
	if (buildPlan.crowd)
	{
		std::string error;
		if (!scene.ConfigureCrowd(device, *buildPlan.crowd, project.repository, error))
			return failure(VansSceneContentBuildFailure::DomainInitializationFailed, std::move(error));
	}
	{
		std::string error;
		if (!VansSceneRenderNodeBuilder::BuildScreenPassNodes(scene, nativeDevice, error))
		{
			VANS_LOG_ERROR("[SceneBuild] Screen pass build failed: " << error);
			return failure(
				VansSceneContentBuildFailure::ScreenPassBuildFailed,
				std::move(error));
		}
	}

	VANS_LOG("[VansScene] Scene content loaded from: " << sceneSourcePathString);
	return VansSceneContentBuildResult{
		true, VansSceneContentBuildFailure::None, {} };
}

void VansSceneContentBuildExecutor::ApplyPostProcessSettings(
    VansPostProcessProfile& profile,const std::optional<VansPostProcessProfile>& config)
{
    profile=config.value_or(VansPostProcessProfile{});
}

void VansSceneContentBuildExecutor::ApplyGISettings(
	VansScene& scene,
	const std::optional<Vans::VansSceneGISettingsConfig>& config)
{
	VansGISettings giSettings{};
	if (config.has_value())
	{
		if (config->mode) VansParseGIMode(*config->mode, giSettings.mode);
		ApplyOptionalValue(config->fixedWorldMinProbeSpacing, giSettings.fixedWorld.minProbeSpacing);
		ApplyOptionalValue(config->fixedWorldLevelCount, giSettings.fixedWorld.levelCount);
		ApplyOptionalValue(config->fixedWorldResidentPoolMiB, giSettings.fixedWorld.residentPoolMiB);
        if(config->fixedWorldTrace)giSettings.fixedWorld.trace={config->fixedWorldTrace->maxDistance,
            config->fixedWorldTrace->minVoxelSize,config->fixedWorldTrace->scatterMinVoxelSize};
        ApplyOptionalValue(config->fixedWorldNormalBias,giSettings.fixedWorld.normalBias);
        ApplyOptionalValue(config->fixedWorldSkyTraceMaxDistance, giSettings.fixedWorld.skyTraceMaxDistance);
        if(giSettings.mode==VansGIMode::FixedWorldDDGI)giSettings.regions.clear();
		ApplyOptionalValue(config->world.enabled, giSettings.world.enabled);
		ApplyOptionalValue(config->world.voxelSize, giSettings.world.voxelSize);
		ApplyOptionalValue(config->world.coverageDistance, giSettings.world.coverageDistance);
		ApplyOptionalValue(config->world.extinctionScale, giSettings.world.extinctionScale);
		ApplyOptionalValue(config->world.levelCount, giSettings.world.levelCount);
		ApplyOptionalValue(config->world.maxBricks, giSettings.world.maxBricks);
		ApplyOptionalValue(config->world.bricksPerFrame, giSettings.world.bricksPerFrame);
		ApplyOptionalValue(config->world.maxTraceSteps, giSettings.world.maxTraceSteps);
		ApplyOptionalValue(config->placement.minProbeSpacing, giSettings.placement.minProbeSpacing);
		ApplyOptionalValue(config->placement.maxProbeSpacing, giSettings.placement.maxProbeSpacing);
		ApplyOptionalValue(config->placement.parentProbeMaxSize, giSettings.placement.parentProbeMaxSize);
		ApplyOptionalValue(config->placement.residentAtlasMiB, giSettings.placement.residentAtlasMiB);
		ApplyOptionalValue(config->placement.maxProbeUpdatesPerFrame, giSettings.placement.maxProbeUpdatesPerFrame);
		ApplyOptionalValue(config->placement.maxRaysPerFrame, giSettings.placement.maxRaysPerFrame);
		ApplyOptionalValue(config->ambientSkyCache.enabled, giSettings.ambientSkyCache.enabled);
		ApplyOptionalValue(config->ambientSkyCache.gridSpacing, giSettings.ambientSkyCache.gridSpacing);
		ApplyOptionalValue(config->ambientSkyCache.cellUpdatesPerFrame, giSettings.ambientSkyCache.cellUpdatesPerFrame);
		if (config->regions)
		{
			const auto& regions = *config->regions;
			giSettings.regions.clear();
			giSettings.regions.reserve(regions.size());
			for (size_t index = 0; index < regions.size(); ++index)
			{
				const Vans::VansSceneGIRegionSettingsConfig& sourceRegion = regions[index];
				GIProbeRegionDesc region{};
                region.mode = sourceRegion.mode == "adaptive" ? GIProbeRegionMode::Adaptive : GIProbeRegionMode::RegularGrid;
				region.stableId = sourceRegion.stableId.value_or(static_cast<uint32_t>(index + 1u));
				region.name = sourceRegion.name.value_or(index == 0 ? std::string("Default") : ("GI Region " + std::to_string(index + 1u)));
				ApplyOptionalValue(sourceRegion.enabled, region.enabled);
				ApplyOptionalValue(sourceRegion.worldOnly, region.worldOnly);
                ApplyOptionalValue(sourceRegion.followView, region.followView);
				if (sourceRegion.center.has_value())
					region.center = glm::vec3((*sourceRegion.center)[0], (*sourceRegion.center)[1], (*sourceRegion.center)[2]);
				if (sourceRegion.size.has_value())
				{
					region.size = glm::vec3(std::max((*sourceRegion.size)[0], 0.001f), std::max((*sourceRegion.size)[1], 0.001f), std::max((*sourceRegion.size)[2], 0.001f));
					region.overrideGridDimensions = false;
				}
				if (sourceRegion.probeSpacing.has_value())
				{
					region.probeSpacing = std::max(*sourceRegion.probeSpacing, 0.001f);
				}
				else if (sourceRegion.probeSpacingAxes.has_value())
				{
					const auto& spacingAxes = *sourceRegion.probeSpacingAxes;
					region.probeSpacing = std::max(std::max(spacingAxes[0], spacingAxes[1]), spacingAxes[2]);
					region.probeSpacing = std::max(region.probeSpacing, 0.001f);
				}
				if (sourceRegion.gridDimensions.has_value())
				{
					region.gridDimensions = glm::uvec3(std::clamp((*sourceRegion.gridDimensions)[0], 1u, 256u), std::clamp((*sourceRegion.gridDimensions)[1], 1u, 256u), std::clamp((*sourceRegion.gridDimensions)[2], 1u, 256u));
					region.overrideGridDimensions = true;
				}
				ApplyOptionalValue(sourceRegion.raysPerProbe, region.raysPerProbe);
				region.trace = { sourceRegion.trace.maxDistance, sourceRegion.trace.minVoxelSize, sourceRegion.trace.scatterMinVoxelSize };
				ApplyOptionalValue(sourceRegion.normalBias, region.normalBias);
				ApplyOptionalValue(sourceRegion.volumeFadeDistance, region.volumeFadeDistance);
				ApplyOptionalValue(sourceRegion.priority, region.priority);
				giSettings.regions.push_back(region);
			}
		}

		if (config->maxIndirectRadiance.has_value())
			giSettings.maxIndirectRadiance = std::max(*config->maxIndirectRadiance, 0.0f);
		if (config->maxProbeRadiance.has_value())
			giSettings.maxProbeRadiance = std::max(*config->maxProbeRadiance, 0.0f);
		ApplyOptionalValue(config->screenProbeHardwareTraceDistance, giSettings.screenProbeHardwareTraceDistance);
		if (config->distanceSharpness.has_value())
			giSettings.distanceSharpness = *config->distanceSharpness;
		ApplyOptionalValue(config->showProbeGizmos, giSettings.showProbeGizmos);
		ApplyOptionalValue(config->showProbeVolume, giSettings.showProbeVolume);
		if (config->gizmoStride.has_value())
			giSettings.gizmoStride = std::max(*config->gizmoStride, 1u);
	}

	NormalizeGISettings(giSettings);
	scene.SetGISettings(giSettings);

	uint64_t totalProbeCount = 0;
	uint64_t totalRayCacheEntries = 0;
	for (const GIProbeRegionDesc& desc : giSettings.regions)
	{
		const GIResolvedRegion region = ResolveGIRegion(desc);
		totalProbeCount += region.enabled ? region.probeCount : 0u;
		totalRayCacheEntries += region.enabled ? GIProbeRayCapacity(region.probeCount, region.raysPerProbe, giSettings.placement) : 0u;
	}
	VANS_LOG("[GISettings] regions=" << giSettings.regions.size()
		<< " activeProbes=" << totalProbeCount
		<< " activeRayWorkingSet=" << totalRayCacheEntries);
}

void VansSceneContentBuildExecutor::ApplyMainCameraHiZCullSettings(
	VansScene& scene,
	const std::optional<Vans::VansSceneMainCameraHiZCullSettingsConfig>& config)
{
	VansMainCameraHiZCullSettings settings = scene.GetMainCameraHiZCullSettings();
	if (config.has_value())
	{
		ApplyOptionalValue(config->enabled, settings.enabled);
		ApplyOptionalValue(config->enableOpaque, settings.enableOpaque);
		ApplyOptionalValue(config->enableHair, settings.enableHair);
		ApplyOptionalValue(config->enableTransparent, settings.enableTransparent);
		ApplyOptionalValue(config->enableDecal, settings.enableDecal);
		ApplyOptionalValue(config->enableForwardOpaquePreAtmosphere, settings.enableForwardOpaquePreAtmosphere);
		ApplyOptionalValue(config->depthBiasMeters, settings.depthBiasMeters);
		ApplyOptionalValue(config->cameraMotionDisableDistance, settings.cameraMotionDisableDistance);
		ApplyOptionalValue(config->cameraMotionDisableAngleRadians, settings.cameraMotionDisableAngleRadians);
		ApplyOptionalValue(config->forceVisibleFramesAfterChange, settings.forceVisibleFramesAfterChange);
		ApplyOptionalValue(config->refreshCulledEveryNFrames, settings.refreshCulledEveryNFrames);
		ApplyOptionalValue(config->maxScreenCoverageForCull, settings.maxScreenCoverageForCull);
	}

	settings.depthBiasMeters = std::max(settings.depthBiasMeters, 0.0f);
	settings.cameraMotionDisableDistance = std::max(settings.cameraMotionDisableDistance, 0.0f);
	settings.cameraMotionDisableAngleRadians = std::max(settings.cameraMotionDisableAngleRadians, 0.0f);
	settings.forceVisibleFramesAfterChange = std::max(settings.forceVisibleFramesAfterChange, 1u);
	settings.refreshCulledEveryNFrames = std::max(settings.refreshCulledEveryNFrames, 1u);
	settings.maxScreenCoverageForCull = std::clamp(settings.maxScreenCoverageForCull, 0.05f, 1.0f);
	scene.SetMainCameraHiZCullSettings(settings);
}

void VansSceneContentBuildExecutor::ApplyProjectMainCameraHiZCullSettings(
	VansScene& scene,
	const Vans::VansProjectMainCameraHiZCullSettings& projectSettings)
{
	VansMainCameraHiZCullSettings settings = scene.GetMainCameraHiZCullSettings();
	settings.enabled = projectSettings.enabled;
	settings.enableOpaque = projectSettings.enableOpaque;
	settings.enableHair = projectSettings.enableHair;
	settings.enableTransparent = projectSettings.enableTransparent;
	settings.enableDecal = projectSettings.enableDecal;
	settings.enableForwardOpaquePreAtmosphere = projectSettings.enableForwardOpaquePreAtmosphere;
	settings.depthBiasMeters = projectSettings.depthBiasMeters;
	settings.cameraMotionDisableDistance = projectSettings.cameraMotionDisableDistance;
	settings.cameraMotionDisableAngleRadians = projectSettings.cameraMotionDisableAngleRadians;
	settings.forceVisibleFramesAfterChange = projectSettings.forceVisibleFramesAfterChange;
	settings.refreshCulledEveryNFrames = projectSettings.refreshCulledEveryNFrames;
	settings.maxScreenCoverageForCull = projectSettings.maxScreenCoverageForCull;
	scene.SetMainCameraHiZCullSettings(settings);
}

}
