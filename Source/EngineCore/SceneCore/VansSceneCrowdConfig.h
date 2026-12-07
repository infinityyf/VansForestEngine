#pragma once

#include "../AssetCore/VansAssetGuid.h"
#include "../SceneRuntime/Crowd/VansCrowdWorld.h"

#include <optional>
#include <glm/gtc/quaternion.hpp>

namespace Vans
{
struct VansSerializedValue;

struct VansSceneCrowdConfig
{
    struct ModelLevel
    {
        float minDistanceMeters = 0.0f;
        std::vector<VansAssetGuid> models;
        std::vector<std::uint32_t> materialSlots;
    };
    struct Animation
    {
        std::string id;
        VansAssetGuid clip;
        float cycleMeters = 0.0f;
        bool loop = true;
        bool motionBound = false;
    };
    struct Representation
    {
        std::string id;
        float weight = 1.0f;
        VansAssetGuid model;
        std::vector<Animation> animations;
        std::string idleAnimation, walkAnimation, runAnimation;
        float runThresholdMetersPerSecond = 2.2f;
        float scale = 1.0f;
        glm::quat modelOrientation{1.0f, 0.0f, 0.0f, 0.0f};
        std::vector<std::vector<VansAssetGuid>> materialSets;
        std::vector<ModelLevel> lods;
    };
    float maxActiveDistanceMeters = std::numeric_limits<float>::infinity();
    std::vector<Representation> representations;
    std::vector<VansCrowdRoute> routes;
    std::vector<VansCrowdSpawn> spawns;
    VansCrowdInitialMotion initialMotion = VansCrowdInitialMotion::Roam;
    std::uint32_t independentLimit = DefaultCrowdIndependentLimit;
};

bool ReadSceneCrowdConfig(const VansSerializedValue& settings,
    std::optional<VansSceneCrowdConfig>& output, std::string& error);
}
