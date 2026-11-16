#pragma once

#include "../AssetCore/VansAssetGuid.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Vans
{
enum class VansReflectionProbeShape : uint8_t { Sphere, Box };
enum class VansReflectionProbeResidencyClass : uint8_t { Coverage, Detail };
inline constexpr float DefaultReflectionProbeCaptureFar = 32.0f;

inline uint32_t ReflectionProbeMipCount(uint32_t resolution)
{
    if (resolution < 32 || resolution > 512 || (resolution & (resolution - 1))) return 0;
    uint32_t mips = 0;
    for (; resolution; resolution >>= 1) ++mips;
    return mips;
}

struct VansSceneReflectionProbeLightingConfig
{
    uint32_t maxBlendCount = 4;
    float ssrRoughnessFadeStart = 0.35f;
    float ssrRoughnessFadeEnd = 0.75f;
};

struct VansSceneReflectionProbeStreamingConfig
{
    uint32_t gpuBudgetMiB = 64;
    float nearDistanceMeters = 35.0f;
    float releaseDistanceMeters = 90.0f;
    float idleReleaseSeconds = 6.0f;
    float prefetchSeconds = 1.5f;
};

struct VansSceneReflectionProbePlacementConfig
{
    float cellSize = 4.0f;
    float minCaptureClearance = 0.25f;
    float indoorSpacing = 8.0f;
    float corridorSpacing = 8.0f;
    float outdoorSpacing = 28.0f;
    float solidThreshold = 0.25f;
    float refinementThreshold = 0.05f;
    uint32_t maxProbeCount = 256;
    uint32_t defaultResolution = 64;
    uint32_t defaultMipCount = 7;
    float uniformSpacing = 7.0f;
};

struct VansSceneReflectionProbeDescConfig
{
    VansAssetGuid id;
    std::string name = "Reflection Probe";
    bool enabled = true;
    bool pinned = false;
    VansReflectionProbeResidencyClass residencyClass = VansReflectionProbeResidencyClass::Coverage;
    VansReflectionProbeShape shape = VansReflectionProbeShape::Box;
    std::array<float, 3> position{};
    std::array<float, 3> capturePosition{};
    std::array<float, 3> boxMin{-5.0f, -5.0f, -5.0f};
    std::array<float, 3> boxMax{5.0f, 5.0f, 5.0f};
    float radius = 10.0f;
    float blendDistance = 1.0f;
    float priority = 1.0f;
    float intensity = 1.0f;
    float specularIntensity = 1.0f;
    float nearPlane = 0.1f;
    float farPlane = DefaultReflectionProbeCaptureFar;
    uint32_t resolution = 128;
    uint32_t mipCount = 8;
    uint32_t cullingMask = 0xffffffffu;
    bool boxProjection = false;
};

struct VansSceneReflectionProbePartitionSettings
{
    VansAssetGuid id;
    std::string name = "Partition";
    bool enabled = true;
    std::array<float, 3> boundsMin{-20.0f, -14.0f, -20.0f};
    std::array<float, 3> boundsMax{20.0f, 26.0f, 20.0f};
    VansSceneReflectionProbePlacementConfig placement;
};

struct VansSceneReflectionProbePartitionConfig : VansSceneReflectionProbePartitionSettings
{
    std::vector<VansSceneReflectionProbeDescConfig> probes;
};

struct VansSceneReflectionProbeConfig
{
    VansAssetGuid sceneGuid;
    VansSceneReflectionProbeLightingConfig lighting;
    VansSceneReflectionProbeStreamingConfig streaming;
    std::vector<VansSceneReflectionProbePartitionConfig> partitions;
};
}
