#include "VansSceneRenderPreparationExecutor.h"

#include "../VulkanCore/VansVKDevice.h"
#include "../WaterCore/VansWaterSystem.h"
#include "../../Util/VansLog.h"

namespace VansGraphics
{
bool VansSceneRenderPreparationExecutor::PrepareAfterSceneContentLoaded(VansScene& scene, VansVKDevice& device)
{
	if (!scene.PrepareImpactDecalPools()) return false;
	if (!scene.PrepareCombatSurfaces(device)) return false;
	scene.PrepareMaterialResources(device.GetLogicDevice(), device.GetMaintenanceGraphicsCommandBuffer(), device.GetConfiguredFramesInFlight());

	device.PrepareInstanceTransformData();
	scene.CreateGlobalDescriptorSet(device.GetLogicDevice());
    if (!scene.PrepareClothRenderResources()) return false;
	if (!scene.InitializeEnvironmentRendering(device))
	{
		VANS_LOG_ERROR("[SceneRenderPreparation] Atmosphere system initialization failed");
		return false;
	}
	if (!scene.PrepareSkyLighting(device))
	{
		VANS_LOG_ERROR("[SceneRenderPreparation] Shared sky lighting initialization failed");
		return false;
	}

	if (!scene.PrepareReflectionProbeRuntime(device))
		return false;
	scene.BindWaterSystemGlobalDescriptors();
	device.PublishGlobalTileLightDescriptors(scene);

	device.PrepareIESProfileData();

	scene.CreateSceneNodeDescriptorSets();
	device.PrepareRayTracingData();
	return true;
}

}
