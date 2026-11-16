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
    struct Representation
    {
        std::string id;
        float weight = 1.0f;
        VansAssetGuid model, idleClip, walkClip;
        float scale = 1.0f;
        float walkCycleMeters = 0.0f;
        glm::quat modelOrientation{1.0f, 0.0f, 0.0f, 0.0f};
        std::vector<std::vector<VansAssetGuid>> materialSets;
        std::vector<ModelLevel> lods;
    };
    float maxActiveDistanceMeters = std::numeric_limits<float>::infinity();
    std::vector<Representation> representations;
    std::vector<VansCrowdRoute> routes;
    std::uint32_t independentLimit = DefaultCrowdIndependentLimit;
};

bool ReadSceneCrowdConfig(const VansSerializedValue& settings,
    std::optional<VansSceneCrowdConfig>& output, std::string& error);
}
