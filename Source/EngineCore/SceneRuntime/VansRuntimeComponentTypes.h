#pragma once
#include "../SceneCore/VansComponentTypeCatalog.h"
#include "../SceneCore/VansSceneHairPhysicsConfig.h"
#include "../SceneCore/VansSceneClothConfig.h"
#include "../SceneCore/VansScenePostProcessComponentConfig.h"
#include "../RuntimeCore/VansStableIdentity.h"

#include "VansRuntimeHandle.h"

#include "../AICore/VansAIRuntimeComponents.h"
#include "../NavigationCore/VansNavigationRuntimeComponents.h"
#include "../AudioCore/VansAudioDirectionality.h"
#include "../AudioCore/VansAudioOcclusion.h"
#include "../AudioCore/VansAudioReverbPreset.h"
#include "../TimelineRuntime/VansTimelineComponent.h"

#include <cstdint>
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>

namespace VansGraphics
{
class VansAnimationNode;
class VansCamera;
class VansLightManager;
class VansParticleRuntime;
class VansRenderNode;
}

namespace VansEngine
{
class VansCharacterControllerNode;
class VansAudioNode;
class VansAudioSourceBinding;
class VansPhysicsNode;
class VansPhysicsVehicle;
}

namespace Vans
{
class VansActionHost;

bool VansRuntimeComponentTypeMatches(
	std::uint16_t typeId,
	const std::type_info& valueType);

struct VansRuntimeTransformComponent
{
	std::uint32_t transformStoreId = UINT32_MAX;
};

struct VansRuntimeRenderComponent
{
	VansGraphics::VansRenderNode* renderNode = nullptr;
	std::vector<VansGraphics::VansRenderNode*> renderNodes;
};

enum class VansRuntimePhysicsSourceKind : std::uint8_t { Scene, Pcg };
struct VansRuntimePhysicsComponent
{
	VansEngine::VansPhysicsNode* physicsNode = nullptr;
	VansRuntimePhysicsSourceKind sourceKind = VansRuntimePhysicsSourceKind::Scene;
};

struct VansRuntimeClothComponent
{
    VansSceneClothConfig config;
    VansGenerationHandle instance;
};

struct VansRuntimeHairPhysicsComponent
{
    VansSceneHairPhysicsConfig config;
};

struct VansRuntimeCharacterControllerComponent
{
	VansEngine::VansCharacterControllerNode* controllerNode = nullptr;
};

struct VansRuntimeVehicleComponent
{
	VansEngine::VansPhysicsVehicle* vehicle = nullptr;
};

struct VansRuntimeAnimationComponent
{
	VansGraphics::VansAnimationNode* animationNode = nullptr;
	std::uint64_t skeletonInstanceId = 0;
	std::uint32_t skeletonInstanceGeneration = 0;
};

struct VansRuntimeRagdollComponent
{
	VansGraphics::VansAnimationNode* animationNode = nullptr;
	std::uint8_t initialDriveMode = 0;
	std::string profileAssetGuid;
	std::string profileName;
	int configuredBodyCount = 0;
	int configuredJointCount = 0;
};

struct VansRuntimeAudioComponent
{
	VansEngine::VansAudioNode* audioNode = nullptr;
	VansEngine::VansAudioSourceBinding* sourceBinding = nullptr;
	std::string assetGuid;
	VansEngine::AudioConeSettings coneSettings;
	bool dopplerEnabled = false;
	bool hasLastAudioPosition = false;
	float lastAudioPositionX = 0.0f;
	float lastAudioPositionY = 0.0f;
	float lastAudioPositionZ = 0.0f;
	VansEngine::AudioOcclusionSettings occlusionSettings;
	VansEngine::AudioOcclusionState occlusionState;
};

struct VansRuntimeAudioReverbZoneComponent
{
	std::string shape;
	std::string preset;
	std::string presetAssetGuid;
	VansEngine::AudioReverbPresetParameters presetParameters;
	bool overridePresetParameters = false;
	float radius = 8.0f;
	float halfExtentX = 4.0f;
	float halfExtentY = 4.0f;
	float halfExtentZ = 4.0f;
	float fadeDistance = 2.0f;
	float wetGain = 0.6f;
	int priority = 0;
};

enum class VansRuntimeAudioEnvironmentKind : std::uint8_t
{
	ReverbZone,
	Volume
};

// 公共组件头保存身份和启停请求。UI 界面和 Lua 实例由对应挂载持有。
struct VansRuntimeUIComponent {};
struct VansRuntimeScriptComponent {};

struct VansRuntimeVideoComponent
{
	std::string assetGuid;
};

struct VansRuntimeParticleComponent
{
	std::string assetGuid;
	VansGenerationHandle instance;
	bool playOnAwake = false;
	bool hasWorldPositionOverride = false;
	float worldPositionOverrideX = 0.0f;
	float worldPositionOverrideY = 0.0f;
	float worldPositionOverrideZ = 0.0f;
};

struct VansRuntimeCameraComponent
{
	VansGraphics::VansCamera* camera = nullptr;
};
struct VansRuntimePostProcessVolumeComponent
{
    VansScenePostProcessVolumeConfig config;
    VansGraphics::VansPostProcessPatch patch;
    std::shared_ptr<const VansGraphics::VansPostProcessProfile> source;
    bool focusTargetMissing=false;
};

struct VansRuntimeActionHostComponent
{
	std::shared_ptr<VansActionHost> host;
};

enum class VansRuntimeLightKind : std::uint8_t
{
	Directional,
	Point,
	Spot,
	Rect
};

struct VansRuntimeLightComponent
{
	VansGraphics::VansLightManager* lightManager = nullptr;
	int lightIndex = -1;
	VansRuntimeLightKind kind = VansRuntimeLightKind::Directional;
};

}
