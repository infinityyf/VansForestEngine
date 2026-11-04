#pragma once

#include "../PhysicsCore/Cloth/VansClothSettings.h"
#include "../PhysicsCore/Cloth/VansClothPreparedMesh.h"
#include "../AnimationCore/VansClothBindingResolver.h"
#include "../AssetCore/Serialization/VansSerializedValue.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
struct VansClothPin
{
    std::string id;
    std::uint32_t vertex = 0;
    std::vector<VansGraphics::VansClothBoneInfluence> influences;
};

struct VansClothAnimationSource
{
    std::string entityGuid;
    std::string componentGuid;
};

struct VansClothCollisionSphere
{
    std::string id;
    std::string entityGuid;
    float radius = 0.1f;
};

struct VansClothCollisionCapsule
{
    std::string sphereA;
    std::string sphereB;
};

struct VansSceneClothConfig
{
    VansEngine::VansClothSettings settings;
    std::string geometryFingerprint;
    std::vector<std::vector<std::uint32_t>> weldGroups;
    std::optional<VansEngine::VansClothSimulationMesh> simulationMesh;
    std::vector<VansClothPin> pins;
    std::optional<VansClothAnimationSource> animationSource;
    std::vector<VansClothCollisionSphere> spheres;
    std::vector<VansClothCollisionCapsule> capsules;
};

VansSerializedValue VansWriteClothData(const VansSceneClothConfig& config);
VansSerializedValue VansDefaultClothData();
void VansRemoveClothResponseFields(VansSerializedValue& data);
bool VansClothBindingsEqual(const VansSceneClothConfig& a,const VansSceneClothConfig& b);
bool VansReadClothData(const VansSerializedValue& data, VansSceneClothConfig& config, std::string& error);
}
