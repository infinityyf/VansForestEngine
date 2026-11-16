#include "VansCrowdLocomotion.h"
#include "VansAnimationSampler.h"
#include "VansPoseMath.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace VansGraphics
{
namespace
{
constexpr float kBakeSamplesPerSecond = 30.0f;
constexpr float kMaximumClipSeconds = 60.0f;

bool BakeClip(const VansAnimationClipAsset& source, const Skeleton& skeleton,
    std::vector<glm::mat4>& matrices, VansBakedSkinClip& clip, std::string& error)
{
    if (!skeleton.MatchesAnimationLayout(source.skeleton, &error))
        return false;
    if (!std::isfinite(source.clip.duration) || source.clip.duration <= 0.0f ||
        source.clip.duration > kMaximumClipSeconds)
    {
        error = "Crowd locomotion clip duration is outside the supported bake range.";
        return false;
    }

    clip.duration = source.clip.duration;
    clip.frameCount = static_cast<std::uint32_t>(std::ceil(clip.duration * kBakeSamplesPerSecond));
    clip.firstFrame = static_cast<std::uint32_t>(matrices.size() / skeleton.bones.size());
    matrices.reserve(matrices.size() + skeleton.bones.size() * clip.frameCount);

    VansAnimationSampleRequest request;
    request.extractRootMotion = false;
    const int rootIndex = source.clip.rootMotion.enabled
        ? skeleton.FindBoneIndex(source.clip.rootMotion.boneName) : -1;
    if (source.clip.rootMotion.enabled && rootIndex < 0)
    {
        error = "Crowd locomotion clip has no matching root-motion bone.";
        return false;
    }

    VansBoneTransform firstRoot;
    VansPosePayload pose;
    VansAnimationFrameVector<glm::mat4> model;
    for (std::uint32_t frame = 0; frame < clip.frameCount; ++frame)
    {
        request.previousTime = request.currentTime = clip.duration * frame / clip.frameCount;
        if (!VansAnimationSampler::Sample(source.clip, skeleton, request, pose))
        {
            error = "Crowd locomotion clip could not be sampled.";
            return false;
        }
        if (rootIndex >= 0)
        {
            auto& root = pose.localPose[static_cast<std::size_t>(rootIndex)];
            if (frame == 0)
                firstRoot = root;
            if (source.clip.rootMotion.extractTranslation)
                root.translation = firstRoot.translation;
            if (source.clip.rootMotion.extractRotation)
                root.rotation = firstRoot.rotation;
        }
        if (!VansPoseMath::BuildModelTransforms(pose.localPose, skeleton, model, &error))
            return false;
        for (std::size_t bone = 0; bone < model.size(); ++bone)
        {
            const glm::mat4 skin = model[bone] * skeleton.bones[bone].offsetMatrix;
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(skin[column][row]))
                    {
                        error = "Crowd locomotion produced a nonfinite skin matrix.";
                        return false;
                    }
            matrices.push_back(skin);
        }
    }
    return true;
}

void SampleFrames(const VansBakedSkinClip& clip, double phase, std::uint32_t& first,
    std::uint32_t& next, float& weight)
{
    const double frame = (phase - std::floor(phase)) * clip.frameCount;
    const auto index = (std::min)(static_cast<std::uint32_t>(frame), clip.frameCount - 1);
    first = clip.firstFrame + index;
    next = clip.firstFrame + (index + 1) % clip.frameCount;
    weight = static_cast<float>(frame - index);
}
}

bool BakeCrowdLocomotion(const Skeleton& skeleton, const VansAnimationClipAsset& idle,
    const VansAnimationClipAsset& walk, float modelUnitsToMeters, VansCrowdLocomotionAsset& output,
    std::string& error, float authoredWalkCycleMeters)
{
    if (skeleton.bones.empty() || skeleton.bones.size() > MAX_BONES ||
        !std::isfinite(modelUnitsToMeters) || modelUnitsToMeters <= 0.0f)
    {
        error = "Crowd locomotion requires a valid mesh skeleton and positive model scale.";
        return false;
    }
    VansCrowdLocomotionAsset candidate;
    candidate.boneCount = static_cast<std::uint32_t>(skeleton.bones.size());
    if (!BakeClip(idle, skeleton, candidate.matrices, candidate.idle, error) ||
        !BakeClip(walk, skeleton, candidate.matrices, candidate.walk, error))
        return false;

    VansAnimationSampleRequest request;
    request.currentTime = walk.clip.duration;
    request.loop = false;
    const auto rootMotion = VansAnimationSampler::ExtractRootMotion(walk.clip, skeleton, request);
    candidate.walkCycleMeters = authoredWalkCycleMeters > 0.f ? authoredWalkCycleMeters
        : (rootMotion.valid ? glm::length(rootMotion.translation) * modelUnitsToMeters : 0.f);
    if (!std::isfinite(candidate.walkCycleMeters) || candidate.walkCycleMeters <= 0.0f)
    {
        error = "Distance-driven crowd walking requires a clip with a positive root-motion cycle distance.";
        return false;
    }
    output = std::move(candidate);
    error.clear();
    return true;
}

VansCrowdLocomotionPlayer::VansCrowdLocomotionPlayer(std::uint32_t agentId)
    : m_InitialPhase(static_cast<float>((agentId * 2246822519u) >> 8u) / 16777216.0f)
{
}

VansCrowdLocomotionPose VansCrowdLocomotionPlayer::Sample(const VansCrowdLocomotionAsset& asset,
    double elapsedSeconds, double distanceMeters, float speedMetersPerSecond)
{
    VansCrowdLocomotionPose pose;
    const float delta = static_cast<float>((std::max)(0.0, elapsedSeconds - m_LastSampleSeconds));
    m_LastSampleSeconds = elapsedSeconds;
    const float target = speedMetersPerSecond > 0.05f ? 1.0f : 0.0f;
    const float maxChange = delta / 0.15f;
    m_WalkWeight += std::clamp(target - m_WalkWeight, -maxChange, maxChange);

    SampleFrames(asset.idle, m_InitialPhase + elapsedSeconds / asset.idle.duration,
        pose.frames.x, pose.frames.y, pose.weights.x);
    SampleFrames(asset.walk, m_InitialPhase + distanceMeters / asset.walkCycleMeters,
        pose.frames.z, pose.frames.w, pose.weights.y);
    pose.weights.z = m_WalkWeight;
    return pose;
}
}
