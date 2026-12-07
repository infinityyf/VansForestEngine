#include "CrowdPlaybackContractTests.h"
#include "../EngineCore/AnimationCore/VansCrowdLocomotion.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneCrowdRuntime.h"

#include <glm/common.hpp>
#include <cmath>
#include <iostream>
#include <type_traits>

namespace
{
using namespace VansGraphics;
bool Check(bool condition, const char* message)
{
    if (!condition)
        std::cerr << "[CrowdPlayback] " << message << '\n';
    return condition;
}
bool SamePose(const VansCrowdLocomotionPose& a, const VansCrowdLocomotionPose& b)
{
    return a.frames == b.frames && glm::all(glm::lessThanEqual(glm::abs(a.weights - b.weights), glm::vec3(1.e-6f)));
}
VansCrowdLocomotionAsset MakeBank()
{
    VansCrowdLocomotionAsset bank;
    bank.boneCount = 1;
    bank.clips = {
        {"Idle", 0, 60, 2.0f, 0.0f, true, false},
        {"Walk", 60, 60, 2.0f, 4.0f, true, true},
        {"Action", 120, 31, 1.0f, 0.0f, false, false},
        {"MotionAction", 151, 31, 1.0f, 0.0f, false, true},
        {"Run", 182, 60, 2.0f, 8.0f, true, true}};
    return bank;
}
}

bool RunCrowdPlaybackContracts()
{
    using namespace VansGraphics;
    static_assert(std::is_trivially_copyable_v<VansCrowdLocomotionPlayer>);
    static_assert(sizeof(VansCrowdLocomotionPlayer) <= 64);
    using Capture = void (VansSceneCrowdRuntime::*)(const glm::vec3&,
        std::vector<std::vector<VansCrowdRenderInstance>>&) const;
    static_assert(std::is_same_v<decltype(&VansSceneCrowdRuntime::Capture), Capture>);
    const auto bank = MakeBank();
    VansCrowdLocomotionPlayer action(17);
    action.Advance(bank, 0, 1, 4, 2.2f, 0.2, 0.2, 0.0f);
    const auto idle = action.Sample(bank, 0, 0.0);
    action.Play(2, 10, 0.5f, 1.0f);
    const auto start = action.Sample(bank, 0, 0.0);
    if (!Check(start.frames.x == idle.frames.z && start.frames.y == idle.frames.w && start.weights.z == 0.0f,
        "Entering a timer-driven action lost the preceding idle phase")) return false;
    action.Advance(bank, 0, 1, 4, 2.2f, 0.6, 0.2, 0.0f);
    const auto beforeRead = action.Sample(bank, 0, 0.0);
    for (int i = 0; i < 10; ++i)
        if (!Check(SamePose(beforeRead, action.Sample(bank, 0, 0.0)),
            "Repeated render sampling mutated playback")) return false;
    if (!Check(action.State() == VansCrowdPlaybackState::Playing && action.Sequence() == 10 &&
        std::abs(action.NormalizedTime(bank, 0, 0.0) - 0.6f) < 1.e-5f,
        "Non-root playback did not advance while motion was frozen")) return false;
    action.Advance(bank, 0, 1, 4, 2.2f, 0.6, 0.2, 0.0f);
    const auto complete = action.Sample(bank, 0, 0.0);
    if (!Check(action.State() == VansCrowdPlaybackState::Completed && complete.frames.z == 150 &&
        complete.frames.w == 150 && action.NormalizedTime(bank, 0, 0.0) == 1.0f,
        "Nonloop playback wrapped instead of holding its actual final frame")) return false;
    action.Advance(bank, 0, 1, 4, 2.2f, 5.0, 0.2, 0.0f);
    if (!Check(action.State() == VansCrowdPlaybackState::Completed && action.Sequence() == 10 &&
        SamePose(complete, action.Sample(bank, 0, 0.0)), "Completed request did not retain a stable terminal state")) return false;
    action.Stop(11, 0.15f);
    action.Advance(bank, 0, 1, 4, 2.2f, 0.2, 0.4, 0.0f);
    if (!Check(action.State() == VansCrowdPlaybackState::Stopped && action.Sequence() == 11 && action.Clip(0) == 0,
        "Explicit Stop did not restore automatic locomotion and retain its request")) return false;

    VansCrowdLocomotionPlayer rate(8);
    rate.Play(0, 1, 0.0f, 2.0f);
    rate.Advance(bank, 0, 1, 4, 2.2f, 0.25, 0.0, 0.0f);
    rate.Play(2, 2, 0.5f, 1.0f);
    rate.Advance(bank, 0, 1, 4, 2.2f, 0.1, 0.0, 0.0f);
    if (!Check(rate.Sample(bank, 0, 0.0).frames.x == 21,
        "Crossfade changed the outgoing clip's play rate")) return false;

    VansCrowdLocomotionPlayer leased(12);
    leased.Play(2, 1, 0.5f, 1.0f);
    leased.Advance(bank, 0, 1, 4, 2.2f, 0.25, 0.25, 0.0f);
    const auto beforeLease = leased.Sample(bank, 0, 0.0);
    leased.Advance(bank, 0, 1, 4, 2.2f, 8.0, 8.25, 0.0f, true);
    if (!Check(leased.State(true) == VansCrowdPlaybackState::Paused && leased.Sequence() == 1 &&
        SamePose(beforeLease, leased.Sample(bank, 0, 0.0)) &&
        std::abs(leased.NormalizedTime(bank, 0, 0.0) - 0.25f) < 1.e-5f,
        "Independent control advanced the background timer or crossfade")) return false;
    leased.Advance(bank, 0, 1, 4, 2.2f, 0.25, 8.5, 0.0f);
    if (!Check(leased.State() == VansCrowdPlaybackState::Playing &&
        std::abs(leased.NormalizedTime(bank, 0, 0.0) - 0.5f) < 1.e-5f,
        "Background timer caught up the independent-control interval")) return false;
    leased.Advance(bank, 0, 1, 4, 2.2f, 0.5, 9.0, 0.0f);
    if (!Check(leased.State(true) == VansCrowdPlaybackState::Completed,
        "Independent control hid an already completed playback request")) return false;
    leased.Stop(2, 0.15f);
    if (!Check(leased.State(true) == VansCrowdPlaybackState::Stopped,
        "Independent control hid an already stopped playback request")) return false;

    VansCrowdLocomotionPlayer leasedBound(13);
    leasedBound.Play(3, 1, 0.0f, 1.0f);
    leasedBound.Advance(bank, 0, 1, 4, 2.2f, 0.25, 0.25, 0.0f);
    leasedBound.Advance(bank, 0, 1, 4, 2.2f, 8.0, 8.25, 0.0f, true);
    leasedBound.Advance(bank, 0, 1, 4, 2.2f, 0.25, 8.5, 0.0f);
    if (!Check(std::abs(leasedBound.NormalizedTime(bank, 0, 0.0) - 0.5f) < 1.e-5f,
        "Motion-bound playback accumulated independent-control time")) return false;

    VansCrowdLocomotionPlayer bound(5);
    bound.Play(3, 1, 0.0f, 1.0f);
    bound.Advance(bank, 0, 1, 4, 2.2f, 0.5, 0.0, 0.0f);
    if (!Check(bound.State() == VansCrowdPlaybackState::Paused && bound.NormalizedTime(bank, 0, 0.0) == 0.0f,
        "Motion-bound playback progressed while movement was suspended")) return false;
    bound.Advance(bank, 0, 1, 4, 2.2f, 0.5, 0.25, 0.0f);
    if (!Check(bound.State() == VansCrowdPlaybackState::Playing &&
        std::abs(bound.NormalizedTime(bank, 0, 0.0) - 0.25f) < 1.e-5f,
        "Motion-bound playback resumed with the wrong elapsed time")) return false;
    bound.Advance(bank, 0, 1, 4, 2.2f, 3.0, 0.25, 0.0f);
    if (!Check(bound.State() == VansCrowdPlaybackState::Paused &&
        std::abs(bound.NormalizedTime(bank, 0, 0.0) - 0.25f) < 1.e-5f,
        "Suspending a motion-bound request accumulated game time")) return false;
    bound.Advance(bank, 0, 1, 4, 2.2f, 1.0, 1.25, 0.0f);
    if (!Check(bound.State() == VansCrowdPlaybackState::Completed, "Resumed motion-bound request failed to complete")) return false;

    VansCrowdLocomotionPlayer walker(3);
    walker.Advance(bank, 0, 1, 4, 2.2f, 1.0, 1.0, 1.4f);
    const auto distancePose = walker.Sample(bank, 0, 1.0);
    walker.Advance(bank, 0, 1, 4, 2.2f, 1.0, 2.0, 1.4f);
    if (!Check(SamePose(distancePose, walker.Sample(bank, 0, 1.0)),
        "Locomotion step phase advanced without actual distance")) return false;
    if (!Check(!SamePose(distancePose, walker.Sample(bank, 0, 2.0)),
        "Locomotion step phase ignored actual distance")) return false;
    walker.Advance(bank, 0, 1, 4, 2.2f, 0.2, 2.2, 3.0f);
    if (!Check(walker.Clip(0) == 4, "Configured run threshold did not select the run clip")) return false;

    Skeleton skeleton;
    BoneInfo root;
    root.id = 0; root.name = "root"; root.canonicalPath = "/root";
    root.guid = "5afe6d48-80a5-4af8-850c-93a091706cb8";
    skeleton.sourceSkeletonGuid = "a7df12be-ea13-4480-889b-153c14d2110f";
    skeleton.bones.push_back(root);
    skeleton.boneNameToIndex.emplace("root", 0);
    skeleton.BuildTopologicalOrder();
    skeleton.signature = skeleton.ComputeSignature();
    VansAnimationClipAsset source;
    source.skeleton = skeleton;
    source.clip.clipName = "endpoint";
    source.clip.duration = 1.0f;
    // 这里验证局部姿态末帧，不声明驱动世界位移的根运动。
    source.clip.rootMotion.enabled = false;
    source.clip.boneKeyframes.resize(1);
    source.clip.boneKeyframes[0] = {
        {0.0f, glm::vec3(0.0f), glm::quat(1,0,0,0), glm::vec3(1.0f)},
        {1.0f, glm::vec3(2.0f,0.0f,0.0f), glm::quat(1,0,0,0), glm::vec3(1.0f)}};
    VansCrowdLocomotionAsset baked;
    std::string error;
    const bool bakedSuccessfully = BakeCrowdLocomotion(skeleton,
        {{"Loop", &source, 0.0f, true, false}, {"Once", &source, 0.0f, false, false}}, baked, error);
    if (!Check(bakedSuccessfully, error.c_str())) return false;
    const auto& once = baked.clips[1];
    if (!Check(once.frameCount == 31 &&
        std::abs(baked.matrices[once.firstFrame + once.frameCount - 1][3].x - 2.0f) < 1.e-5f,
        "Nonloop baking omitted its end pose")) return false;
    std::cout << "[CrowdPlayback] PASS: pure capture, timer/motion clocks, terminal state, bounded A/B and final-frame bake; player="
        << sizeof(VansCrowdLocomotionPlayer) << " bytes\n";
    return true;
}
