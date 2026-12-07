#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace Vans
{
struct VansWindSample;
// 细长发束的横向二次阻力，按相对气流积分；系数为合并密度/直径/线密度后的 1/m。
glm::vec3 AdvanceHairAirDrag(const glm::vec3& velocity,const glm::vec3& airVelocity,
    const glm::vec3& unitTangent,float dragPerMeter,float deltaSeconds);
inline constexpr std::size_t VansHairMaximumAttachmentRegions = 128;
// All distances are metres and times seconds. Optical hair width is unrelated.
struct VansHairSimulationSettings
{
    // 头发使用低频次级运动；默认最多四次追赶，单步不超过 1/30 秒。
    float fixedStep = 1.0f / 60.0f;
    std::uint32_t maximumSteps = 4;
    std::uint32_t iterations = 2;
    float stretchCompliance = 0.0000001f;
    float bendCompliance = 0.0001f;
    // Coarse ticks need sufficient style recovery when the body stops abruptly.
    float shapeCompliance = 0.001f;
    // 根部切线段完全固定，其后的归一化长度内平滑释放到零。
    float rootAttachmentFalloff = 0.25f;
    float damping = 3.0f;
    float airDrag = 0.5f; // 横向二次阻力系数，1/m；不使用渲染发片宽度。
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    float particleRadius = 0.002f;
    float friction = 0.3f;
    float teleportDistance = 1.0f;
};

struct VansHairGuide
{
    std::vector<glm::vec3> points;
};

// An attachment belongs to one authored card, selected by a model-space
// vertex/UV landmark. Nearby outer cards are deliberately not included.
struct VansHairAttachmentRegion
{
    glm::vec3 center{0.0f};
    float radius = 0.025f;
    float falloff = 0.015f;
    glm::vec3 cardAnchor{0.0f};
    glm::vec2 cardUV{0.0f};
    std::vector<std::uint32_t> guides;
};
bool ValidateHairAttachments(const std::vector<VansHairAttachmentRegion>& regions, std::string& error);
float HairAttachmentWeight(const glm::vec3& position, const VansHairAttachmentRegion& region);
float HairGuideAttachmentWeight(const glm::vec3& position, const std::vector<VansHairAttachmentRegion>& regions,
    std::uint32_t guide);
float HairRootAttachmentWeight(float longitudinal, std::uint32_t segments, float falloff);
float CombineHairAttachmentWeights(float root, float scalp);

// PhysicsCore/Scene supply values only; no native actor or scene pointers.
struct VansHairCollisionCapsule
{
    glm::vec3 a{0.0f}, b{0.0f};
    glm::vec3 previousA{0.0f}, previousB{0.0f};
    float radius = 0.0f;
};

struct VansHairSimulationDiagnostics
{
    std::uint32_t steps = 0;
    std::uint32_t contacts = 0;
    float droppedSeconds = 0.0f;
    float maximumStretchRatio = 1.0f;
    bool reset = false;
};

// Main-thread CPU solver. Scene owns timing, attachment poses and lifetime.
// Output matrices transform rest-model vertices into world space, one per
// guide segment. Scene converts them to mesh-local skin matrices.
class VansHairSimulation
{
public:
    static bool Validate(const VansHairSimulationSettings& settings, std::string& error);
    bool Initialize(const std::vector<VansHairGuide>& guides,
        const VansHairSimulationSettings& settings, std::string& error,
        const std::vector<VansHairAttachmentRegion>& regions = {});
    // 共享 Weather 快照提供子步时刻和空间气流，不在发丝配置中复制天气状态。
    bool Advance(float deltaSeconds, const std::vector<glm::mat4>& attachments,
        const std::vector<VansHairCollisionCapsule>& colliders,
        const VansWindSample& wind, bool reset,
        std::string& error);
    const std::vector<glm::mat4>& SegmentTransforms() const { return m_SegmentTransforms; }
    const std::vector<glm::vec3>& Positions() const { return m_PresentationPositions; }
    const VansHairSimulationDiagnostics& Diagnostics() const { return m_Diagnostics; }

private:
    struct GuideRange { std::uint32_t first, count, lastPinned; };
    struct DistanceConstraint { std::uint32_t a, b; float length, compliance, lambda; float stepCompliance = 0; };
    struct RestSegment { std::uint32_t point, guide; glm::vec3 direction; float length; glm::mat3 projector; };
    struct StepCapsule { glm::vec3 a, b; };
    void Reset(const std::vector<glm::mat4>& attachments);
    void BuildTransforms(const std::vector<glm::mat4>& attachments);
    VansHairSimulationSettings m_Settings;
    VansHairSimulationDiagnostics m_Diagnostics;
    std::vector<GuideRange> m_Guides;
    std::vector<glm::vec3> m_Rest, m_Positions, m_PreviousStepPositions, m_PresentationPositions, m_Velocities, m_BeforeStep;
    std::vector<glm::vec3> m_Targets, m_PreviousTargets, m_ShapeLambda;
    std::vector<float> m_InvMass;
    std::vector<float> m_ShapeCompliance, m_StepShapeCompliance;
    std::vector<glm::vec3> m_StepTargets;
    std::vector<StepCapsule> m_StepCapsules;
    std::vector<float> m_ContactRadii;
    std::vector<float> m_EdgeContactRadii;
    std::vector<DistanceConstraint> m_Constraints;
    std::vector<RestSegment> m_RestSegments;
    std::vector<glm::mat4> m_SegmentTransforms;
    double m_Accumulator = 0.0;
    bool m_InitializedPose = false;
    bool m_LastStepHadContacts = false;
};
}
