#pragma once

#include "VansAnimationClip.h"

#include <cstdint>
#include <limits>
#include <vector>

namespace VansGraphics
{
inline constexpr std::uint32_t MaximumCrowdAnimationCount = 32;
inline constexpr std::size_t MaximumCrowdPlaybackBatch = 256;
inline constexpr std::size_t MaximumCrowdAnimationBankBytes = 128u * 1024u * 1024u;
inline constexpr std::uint32_t InvalidCrowdAnimation = std::numeric_limits<std::uint32_t>::max();

struct VansBakedSkinClip
{
    std::string id;
    std::uint32_t firstFrame = 0;
    std::uint32_t frameCount = 0;
    float duration = 0.0f;
    float cycleMeters = 0.0f;
    bool loop = true;
    bool motionBound = false;
};

struct VansCrowdAnimationSource
{
    std::string id;
    const VansAnimationClipAsset* asset = nullptr;
    float cycleMeters = 0.0f;
    bool loop = true;
    bool motionBound = false;
};

struct VansCrowdLocomotionAsset
{
    std::uint32_t boneCount = 0;
    std::vector<VansBakedSkinClip> clips;
    // 只读烘焙库按帧、规范骨序存储，每种配色不再复制。
    std::vector<glm::mat4> matrices;
    std::uint32_t FindClip(const std::string& id) const;
};

struct VansCrowdLocomotionPose
{
    glm::uvec4 frames{0u};
    glm::vec3 weights{0.0f}; // A帧插值、B帧插值、A到B权重。
};

enum class VansCrowdPlaybackState : std::uint8_t
{
    Locomotion, Playing, Completed, Stopped, Paused
};

struct VansCrowdPlaybackCommand
{
    std::uint64_t generation = 0;
    std::uint32_t id = 0;
    std::uint64_t sequence = 0;
    std::string animation;
    bool stop = false;
    float blendSeconds = 0.15f;
    float playRate = 1.0f;
};

struct VansCrowdPlaybackStatus
{
    std::uint64_t generation = 0;
    std::uint32_t id = 0;
    std::uint64_t sequence = 0;
    VansCrowdPlaybackState state = VansCrowdPlaybackState::Locomotion;
    std::string animation;
    float normalizedTime = 0.0f;
    bool loop = true;
};

bool BakeCrowdLocomotion(const Skeleton& skeleton,
    const std::vector<VansCrowdAnimationSource>& sources, VansCrowdLocomotionAsset& output,
    std::string& error);

class VansCrowdLocomotionPlayer
{
public:
    explicit VansCrowdLocomotionPlayer(std::uint32_t agentId);
    void Play(std::uint32_t clip, std::uint64_t sequence, float blendSeconds, float playRate);
    void Stop(std::uint64_t sequence, float blendSeconds);
    void Advance(const VansCrowdLocomotionAsset& asset, std::uint32_t idle, std::uint32_t walk,
        std::uint32_t run, float runThreshold, double seconds, double activeMotionSeconds,
        float speedMetersPerSecond, bool suspended = false);
    VansCrowdLocomotionPose Sample(const VansCrowdLocomotionAsset& asset, std::uint32_t idle, double distanceMeters) const;
    std::uint64_t Sequence() const { return m_Sequence; }
    VansCrowdPlaybackState State(bool suspended = false) const
    {
        return suspended && m_State != VansCrowdPlaybackState::Completed &&
            m_State != VansCrowdPlaybackState::Stopped ? VansCrowdPlaybackState::Paused : m_State;
    }
    std::uint32_t Clip(std::uint32_t idle) const { return m_Current == InvalidCrowdAnimation ? idle : m_Current; }
    float NormalizedTime(const VansCrowdLocomotionAsset& asset, std::uint32_t idle, double distanceMeters) const;

private:
    void Select(std::uint32_t clip, float blendSeconds);
    double Phase(const VansBakedSkinClip& clip, double seconds, double distanceMeters) const;
    std::uint64_t m_Sequence = 0;
    double m_CurrentSeconds = 0.0;
    double m_PreviousSeconds = 0.0;
    double m_LastMotionSeconds = 0.0;
    float m_InitialPhase = 0.0f;
    float m_PlayRate = 1.0f;
    float m_PreviousPlayRate = 1.0f;
    float m_BlendSeconds = 0.15f;
    float m_BlendElapsed = 0.15f;
    std::uint32_t m_Current = InvalidCrowdAnimation;
    std::uint32_t m_Previous = InvalidCrowdAnimation;
    VansCrowdPlaybackState m_State = VansCrowdPlaybackState::Locomotion;
    bool m_Override = false;
};
static_assert(sizeof(VansCrowdLocomotionPlayer) <= 64, "Crowd playback state must remain compact");
}
