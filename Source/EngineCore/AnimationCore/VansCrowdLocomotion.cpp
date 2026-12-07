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
    clip.frameCount = static_cast<std::uint32_t>(std::ceil(clip.duration * kBakeSamplesPerSecond)) + (clip.loop ? 0u : 1u);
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
        request.loop = clip.loop;
        request.previousTime = request.currentTime = clip.duration * frame / (clip.loop ? clip.frameCount : clip.frameCount - 1u);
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
    const double frame = clip.loop
        ? (phase - std::floor(phase)) * clip.frameCount
        : std::clamp(phase, 0.0, 1.0) * (clip.frameCount - 1u);
    const auto index = (std::min)(static_cast<std::uint32_t>(frame), clip.frameCount - 1u);
    first = clip.firstFrame + index;
    next = clip.firstFrame + (clip.loop ? (index + 1u) % clip.frameCount : (std::min)(index + 1u, clip.frameCount - 1u));
    weight = static_cast<float>(frame - index);
}
}

std::uint32_t VansCrowdLocomotionAsset::FindClip(const std::string& id) const
{
    for (std::uint32_t i = 0; i < clips.size(); ++i)
        if (clips[i].id == id)
            return i;
    return InvalidCrowdAnimation;
}

bool BakeCrowdLocomotion(const Skeleton& skeleton,
    const std::vector<VansCrowdAnimationSource>& sources, VansCrowdLocomotionAsset& output,
    std::string& error)
{
    if (skeleton.bones.empty() || skeleton.bones.size() > MAX_BONES || sources.empty() ||
        sources.size() > MaximumCrowdAnimationCount)
    {
        error = "Crowd animation requires a valid skeleton and a bounded clip bank.";
        return false;
    }
    VansCrowdLocomotionAsset candidate;
    candidate.boneCount = static_cast<std::uint32_t>(skeleton.bones.size());
    std::size_t totalFrames = 0;
    for (const auto& source : sources)
    {
        if (!source.asset || source.id.empty() || candidate.FindClip(source.id) != InvalidCrowdAnimation ||
            !std::isfinite(source.cycleMeters) || source.cycleMeters < 0.0f ||
            (source.cycleMeters > 0.0f && !source.loop) ||
            !std::isfinite(source.asset->clip.duration) || source.asset->clip.duration <= 0.0f ||
            source.asset->clip.duration > kMaximumClipSeconds)
        {
            error = "Crowd animation definition is invalid or duplicated.";
            return false;
        }
        auto& clip = candidate.clips.emplace_back();
        clip.id = source.id;
        clip.loop = source.loop;
        clip.cycleMeters = source.cycleMeters;
        clip.motionBound = source.motionBound || source.cycleMeters > 0.0f;
        totalFrames += static_cast<std::size_t>(std::ceil(source.asset->clip.duration * kBakeSamplesPerSecond)) +
            (source.loop ? 0u : 1u);
    }
    const auto matrixCount = totalFrames * candidate.boneCount;
    if (matrixCount > MaximumCrowdAnimationBankBytes / sizeof(glm::mat4))
    {
        error = "Crowd animation bank exceeds its bounded storage budget.";
        return false;
    }
    candidate.matrices.reserve(matrixCount);
    for (std::size_t i = 0; i < sources.size(); ++i)
        if (!BakeClip(*sources[i].asset, skeleton, candidate.matrices, candidate.clips[i], error))
            return false;
    output = std::move(candidate);
    error.clear();
    return true;
}

VansCrowdLocomotionPlayer::VansCrowdLocomotionPlayer(std::uint32_t agentId)
    : m_InitialPhase(static_cast<float>((agentId * 2246822519u) >> 8u) / 16777216.0f)
{
}

void VansCrowdLocomotionPlayer::Select(std::uint32_t clip, float blendSeconds)
{
    m_Previous = m_Current;
    m_PreviousSeconds = m_CurrentSeconds;
    m_PreviousPlayRate = m_PlayRate;
    m_Current = clip;
    m_CurrentSeconds = 0.0;
    m_BlendSeconds = blendSeconds;
    m_BlendElapsed = m_Previous == InvalidCrowdAnimation ? blendSeconds : 0.0f;
}

void VansCrowdLocomotionPlayer::Play(std::uint32_t clip, std::uint64_t sequence,
    float blendSeconds, float playRate)
{
    Select(clip, blendSeconds);
    m_Sequence = sequence;
    m_PlayRate = playRate;
    m_Override = true;
    m_State = VansCrowdPlaybackState::Playing;
}

void VansCrowdLocomotionPlayer::Stop(std::uint64_t sequence, float blendSeconds)
{
    m_Sequence = sequence;
    m_BlendSeconds = blendSeconds;
    m_Override = false;
    m_State = VansCrowdPlaybackState::Stopped;
}

void VansCrowdLocomotionPlayer::Advance(const VansCrowdLocomotionAsset& asset,
    std::uint32_t idle, std::uint32_t walk, std::uint32_t run, float runThreshold,
    double seconds, double activeMotionSeconds, float speedMetersPerSecond, bool suspended)
{
    const double motionSeconds = (std::max)(0.0, activeMotionSeconds - m_LastMotionSeconds);
    m_LastMotionSeconds = activeMotionSeconds;
    // 独立表现接管时暂停普通播放器；同步运动时钟，恢复后不追赶接管时长。
    if (suspended)
        return;
    if (!m_Override)
    {
        const auto target = speedMetersPerSecond <= 0.05f ? idle
            : (run != InvalidCrowdAnimation && speedMetersPerSecond >= runThreshold ? run : walk);
        if (m_Current != target)
        {
            Select(target, m_BlendSeconds);
            if (asset.clips[target].loop && asset.clips[target].cycleMeters <= 0.0f)
                m_CurrentSeconds = m_InitialPhase * asset.clips[target].duration;
        }
        m_PlayRate = 1.0f;
    }
    if (m_Current == InvalidCrowdAnimation)
        m_Current = idle;
    const auto& clip = asset.clips[m_Current];
    const double elapsed = clip.motionBound ? motionSeconds : seconds;
    if (m_Previous != InvalidCrowdAnimation)
        m_PreviousSeconds += (asset.clips[m_Previous].motionBound ? motionSeconds : seconds) * m_PreviousPlayRate;
    if (m_State != VansCrowdPlaybackState::Completed || !m_Override)
        m_CurrentSeconds += elapsed * m_PlayRate;
    m_BlendElapsed = (std::min)(m_BlendSeconds, m_BlendElapsed + static_cast<float>(seconds));
    if (m_Override && m_State != VansCrowdPlaybackState::Completed)
    {
        if (!clip.loop && m_CurrentSeconds >= clip.duration)
        {
            m_CurrentSeconds = clip.duration;
            m_State = VansCrowdPlaybackState::Completed;
        }
        else
            m_State = clip.motionBound && motionSeconds <= 0.0
                ? VansCrowdPlaybackState::Paused : VansCrowdPlaybackState::Playing;
    }
}

double VansCrowdLocomotionPlayer::Phase(const VansBakedSkinClip& clip, double seconds, double distanceMeters) const
{
    if (clip.cycleMeters > 0.0f)
        return m_InitialPhase + distanceMeters / clip.cycleMeters;
    return seconds / clip.duration;
}

VansCrowdLocomotionPose VansCrowdLocomotionPlayer::Sample(
    const VansCrowdLocomotionAsset& asset, std::uint32_t idle, double distanceMeters) const
{
    VansCrowdLocomotionPose pose;
    const auto current = Clip(idle);
    const bool blended = m_Previous != InvalidCrowdAnimation && m_BlendElapsed < m_BlendSeconds;
    const auto previous = blended ? m_Previous : current;
    const auto& a = asset.clips[previous];
    const auto& b = asset.clips[current];
    const double currentSeconds = m_Current == InvalidCrowdAnimation && b.loop
        ? m_InitialPhase * b.duration : m_CurrentSeconds;
    SampleFrames(a, Phase(a, blended ? m_PreviousSeconds : currentSeconds, distanceMeters), pose.frames.x, pose.frames.y, pose.weights.x);
    SampleFrames(b, Phase(b, currentSeconds, distanceMeters), pose.frames.z, pose.frames.w, pose.weights.y);
    pose.weights.z = blended && m_BlendSeconds > 0.0f ? m_BlendElapsed / m_BlendSeconds : 1.0f;
    return pose;
}

float VansCrowdLocomotionPlayer::NormalizedTime(const VansCrowdLocomotionAsset& asset, std::uint32_t idle, double distanceMeters) const
{
    const auto& clip = asset.clips[Clip(idle)];
    const double elapsed = m_Current == InvalidCrowdAnimation && clip.loop
        ? m_InitialPhase * clip.duration : m_CurrentSeconds;
    const double phase = Phase(clip, elapsed, distanceMeters);
    return static_cast<float>(clip.loop ? phase - std::floor(phase) : std::clamp(phase, 0.0, 1.0));
}
}
