#pragma once

#include "VansSceneAnimationComponentConfig.h"
#include "VansSceneAIComponentConfig.h"
#include "VansSceneNavigationComponentConfig.h"
#include "VansSceneCameraMediaComponentConfig.h"
#include "VansSceneLightComponentConfig.h"
#include "VansSceneLocalVolumetricFogComponentConfig.h"
#include "VansSceneSparseVolumeConfig.h"
#include "VansScenePostProcessComponentConfig.h"
#include "VansSceneParticleComponentConfig.h"
#include "VansSceneParentReference.h"
#include "VansScenePhysicsComponentConfig.h"
#include "VansSceneHairPhysicsConfig.h"
#include "VansSceneClothConfig.h"
#include "VansSceneRenderNodeConfig.h"
#include "VansSceneLodGroupComponentConfig.h"
#include "VansSceneTimelineComponentConfig.h"
#include "VansSceneVehicleComponentConfig.h"
#include "../GameplayActionCore/VansGameplayRuntime.h"
#include "../ScriptCore/VansScriptTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Vans
{
struct VansSceneMultiMeshRootConfig
{
	std::string modelGuid;
	std::uint32_t submeshCount = 0;
};

struct VansSceneObjectBuildConfig
{
	std::string entityGuid;
	std::string name;
	std::optional<VansSceneParentReference> parent;
	bool active = true;
	std::optional<VansSceneTransformConfig> transform;
	std::optional<VansSceneRenderNodeConfig> render;
	std::optional<VansSceneLodGroupComponentConfig> lodGroup;
	bool renderEnabled = true;
	std::optional<VansSceneMultiMeshRootConfig> multiMeshRoot;
	VansScenePhysicsComponentsConfig physicsComponents;
    std::optional<VansSceneHairPhysicsConfig> hairPhysics;
    std::optional<VansSceneClothConfig> cloth;
    bool clothEnabled = true;
	std::optional<VansSceneVehicleComponentConfig> vehicle;
	VansSceneLightComponentConfig lightComponents;
	VansSceneCameraMediaComponentConfig cameraMediaComponents;
	std::optional<VansSceneAudioReverbZoneConfig> audioReverbZone;
	std::optional<VansSceneLocalVolumetricFogComponentConfig> localVolumetricFog;
	std::optional<VansSceneSparseVolumeConfig> sparseVolume;
    std::optional<VansScenePostProcessVolumeConfig> postProcessVolume;
	std::optional<VansSceneAnimationComponentConfig> animation;
	std::optional<VansSceneParticleComponentConfig> particle;
	std::optional<VansSceneTimelineComponentConfig> timeline;
	std::optional<VansGameplayActionHostSetup> actionHost;
	std::optional<VansSceneNavigationAgentConfig> navigationAgent;
	std::optional<VansSceneNavigationSurfaceConfig> navigationSurface;
	std::optional<VansSceneNavigationSourceConfig> navigationSource;
	std::optional<VansSceneNavigationModifierConfig> navigationModifier;
    std::optional<VansSceneNavigationObstacleConfig> navigationObstacle;
    std::optional<VansSceneNavigationLinkConfig> navigationLink;
	std::optional<VansSceneAIAgentConfig> aiAgent;
	VansScriptComponentDescriptors scriptComponents;
	VansScriptUIComponentDescriptors uiComponents;
	std::unordered_map<std::string, std::string> componentGuids;

	std::string ResolveModelAssetGuid() const
	{
		if (multiMeshRoot && !multiMeshRoot->modelGuid.empty())
			return multiMeshRoot->modelGuid;
		return render ? render->mesh : std::string{};
	}
};

struct VansSceneObjectBuildPlan
{
	std::vector<VansSceneObjectBuildConfig> objects;
};

struct VansSceneEntityBatchResult
{
	bool success = false;
	std::vector<std::string> entityGuids;
	std::string error;
};
}
