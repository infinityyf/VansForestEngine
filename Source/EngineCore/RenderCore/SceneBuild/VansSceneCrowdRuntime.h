#pragma once

#include "../../AnimationCore/VansCrowdLocomotion.h"
#include "../../SceneRuntime/Crowd/VansCrowdWorld.h"
#include "../VansCrowdRenderFrame.h"

#include "../../SceneCore/VansSceneCrowdConfig.h"
#include <string_view>

namespace VansGraphics
{
class VansMesh;

// 按需成本值快照；容量是CPU已分配存储，bakedMatrixBytes仅为实际上传矩阵库的理论字节。
struct VansCrowdRuntimeStatistics
{
    std::uint32_t residentCount = 0;
    std::uint32_t independentCount = 0;
    std::uint32_t representationCount = 0;
    std::uint32_t activeRepresentationCount = 0;
    std::uint32_t animationCount = 0;
    std::uint64_t residentStateBytesPerAgent = 0;
    std::uint64_t agentCapacityBytes = 0;
    std::uint64_t requestCapacityBytes = 0;
    std::uint64_t motionCapacityBytes = 0;
    std::uint64_t pathCapacityBytes = 0;
    std::uint64_t playerStateBytesPerAgent = 0;
    std::uint64_t playerCapacityBytes = 0;
    std::uint64_t bakedMatrixBytes = 0;
};

class VansSceneCrowdRuntime
{
public:
    bool Initialize(const Vans::VansSceneCrowdConfig& config, std::string& error);
    bool AddRepresentation(const Vans::VansSceneCrowdConfig::Representation& config, const VansMesh& mesh,
        const std::vector<VansCrowdAnimationSource>& animations, std::string& error);
    void Advance(double seconds, const glm::vec3& cameraPosition);
    void Capture(const glm::vec3& cameraPosition, std::vector<std::vector<VansCrowdRenderInstance>>& output) const;
    bool SubmitPlaybackCommands(const std::vector<VansCrowdPlaybackCommand>& commands, std::string& error);
    bool ReadPlaybackStatuses(const std::vector<std::uint32_t>& ids,
        std::vector<VansCrowdPlaybackStatus>& output, std::string& error) const;
    bool SubmitMotionCommands(const std::vector<Vans::VansCrowdMotionCommand>& commands,
        std::vector<Vans::VansCrowdMotionReceipt>& receipts, std::string& error)
    { return m_World.SubmitMotionCommands(commands, receipts, error); }
    bool ReadMotionStatuses(const std::vector<std::uint32_t>& ids,
        std::vector<Vans::VansCrowdMotionStatus>& output, std::string& error) const
    { return m_World.ReadMotionStatuses(ids, output, error); }
    std::uint32_t FindNearestResident(const glm::vec3& origin, float rangeMeters,
        Vans::VansCrowdProximity* proximity) const
    { return m_World.FindNearestResident(origin, rangeMeters, proximity); }
    Vans::VansCrowdMotionState MotionState() const { return m_World.MotionState(); }
    void FindNearbyResidents(const glm::vec3& origin, float rangeMeters, std::size_t limit,
        std::vector<std::uint32_t>& output) const
    { m_World.FindNearbyResidents(origin, rangeMeters, limit, output); }
    bool BeginInteraction(std::uint32_t id, Vans::VansCrowdControlLease& lease, std::string& error)
    { return m_World.BeginInteraction(id, lease, error); }
    bool EndInteraction(std::uint32_t id, std::uint64_t token, const glm::vec3& position,
        float heading, std::string& error)
    { return m_World.EndInteraction(id, token, position, heading, error); }
    std::uint32_t Count() const { return static_cast<std::uint32_t>(m_World.Motion().size()); }
    VansCrowdRuntimeStatistics CaptureStatistics() const;
    const VansCrowdLocomotionAsset& Locomotion() const { return m_Types.back().locomotion; }
    void ReleaseBakedMatrices() { std::vector<glm::mat4>().swap(m_Types.back().locomotion.matrices); }
    std::uint32_t RepresentationCount(std::size_t index) const { return m_Counts[index]; }
    std::string_view Representation(std::uint32_t id, std::uint32_t& materialSet) const;

private:
    Vans::VansCrowdWorld m_World;
    struct RepresentationData
    {
        VansCrowdLocomotionAsset locomotion;
        std::string id;
        std::uint32_t idle = InvalidCrowdAnimation;
        std::uint32_t walk = InvalidCrowdAnimation;
        std::uint32_t run = InvalidCrowdAnimation;
        float runThreshold = 2.2f;
        glm::mat4 basis{1.0f};
        glm::vec3 boundsCenter{0.0f};
        float radius = 0.f;
    };
    struct Assignment
    {
        std::uint32_t type;
        std::uint32_t materialSet;
    };
    std::vector<RepresentationData> m_Types;
    std::vector<Assignment> m_Assignments;
    std::vector<std::uint32_t> m_Counts;
    std::vector<VansCrowdLocomotionPlayer> m_Players;
    float m_MaxActiveDistanceMeters = std::numeric_limits<float>::infinity();
};
}
