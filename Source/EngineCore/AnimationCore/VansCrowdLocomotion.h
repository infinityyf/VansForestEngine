#pragma once

#include "VansAnimationClip.h"

namespace VansGraphics
{
struct VansBakedSkinClip
{
    std::uint32_t firstFrame = 0;
    std::uint32_t frameCount = 0;
    float duration = 0.0f;
};

struct VansCrowdLocomotionAsset
{
    std::uint32_t boneCount = 0;
    VansBakedSkinClip idle;
    VansBakedSkinClip walk;
    float walkCycleMeters = 0.0f;
    // Skinning matrices are frame-major, in the mesh's canonical bone order.
    std::vector<glm::mat4> matrices;
};

struct VansCrowdLocomotionPose
{
    glm::uvec4 frames{0u}; // idle current/next, walk current/next
    glm::vec3 weights{0.0f}; // idle interpolation, walk interpolation, walk blend
};

bool BakeCrowdLocomotion(const Skeleton& skeleton, const VansAnimationClipAsset& idle,
    const VansAnimationClipAsset& walk, float modelUnitsToMeters, VansCrowdLocomotionAsset& output,
    std::string& error, float authoredWalkCycleMeters = 0.0f);

class VansCrowdLocomotionPlayer
{
public:
    explicit VansCrowdLocomotionPlayer(std::uint32_t agentId);
    VansCrowdLocomotionPose Sample(const VansCrowdLocomotionAsset& asset, double elapsedSeconds,
        double distanceMeters, float speedMetersPerSecond);

private:
    double m_LastSampleSeconds = 0.0;
    float m_InitialPhase = 0.0f;
    float m_WalkWeight = 0.0f;
};
}
