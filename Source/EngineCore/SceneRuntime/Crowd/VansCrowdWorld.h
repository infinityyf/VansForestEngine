#pragma once

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Vans
{
class VansNavigationAvoidance;
inline constexpr std::uint32_t DefaultCrowdIndependentLimit = 20;
inline constexpr std::size_t MaximumCrowdMotionBatch = 256;
inline constexpr std::size_t MaximumCrowdResidents = 4096;

// 共享通道几何；开放端与行进方向独立于居民的业务目的。
struct VansCrowdRoute
{
    std::vector<glm::vec3> points;
    std::uint32_t count = 0;
    float halfWidth = 1.0f;
    // Mark matching world-space waypoints on the routes that meet at a junction.
    std::vector<std::uint32_t> junctionPoints;
    std::uint16_t junctionWeight = 1;
    bool closed = true;
    bool bidirectional = false;
};

struct VansCrowdSpawn
{
    std::uint32_t route = 0;
    float progressMeters = 0.0f;
    float headingRadians = 0.0f;
};

enum class VansCrowdInitialMotion : std::uint8_t { Roam, Hold };

struct VansCrowdMovementSettings
{
    float radius = 0.32f;
    float height = 1.8f;
    float walkSpeed = 1.4f;
    float walkSeconds = 8.0f;
    float idleSeconds = 1.2f;
};

struct VansCrowdActivityRange
{
    glm::vec3 origin{0.0f};
    float radiusMeters = std::numeric_limits<float>::infinity();

    bool Contains(const glm::vec3& position) const
    {
        const auto offset = position - origin;
        return glm::dot(offset, offset) <= radiusMeters * radiusMeters;
    }
};

struct VansCrowdAgentMotion
{
    std::uint32_t id = 0;
    glm::vec3 position{0.0f};
    float heading = 0.0f;
    float speed = 0.0f;
    double distance = 0.0;
    double activeSeconds = 0.0;
};

struct VansCrowdProximity
{
    double residentDistance = std::numeric_limits<double>::infinity();
    double routeDistance = std::numeric_limits<double>::infinity();
    double maximumSpeed = 0.0;
};

struct VansCrowdMotionState
{
    double simulationSeconds = 0.0;
    std::uint64_t controlRevision = 0;
    std::uint64_t generation = 0;
};

enum class VansCrowdMotionCommandKind : std::uint8_t { MoveTo, Hold, Roam, Cancel };
enum class VansCrowdMotionRequestState : std::uint8_t { Roaming, Moving, Arrived, Holding, Blocked, Cancelled };
enum class VansCrowdMotionCommandResult : std::uint8_t
{
    Accepted, InvalidPopulation, InvalidResident, StaleSequence, InvalidCommand, IndependentlyControlled, Unreachable
};

struct VansCrowdMotionCommand
{
    std::uint64_t generation = 0;
    std::uint64_t sequence = 0;
    std::uint32_t id = 0;
    VansCrowdMotionCommandKind kind = VansCrowdMotionCommandKind::MoveTo;
    glm::vec3 target{0.0f};
    float speed = 1.4f;
    // NaN means preserve movement-facing; a finite value is the terminal yaw in radians.
    float heading = std::numeric_limits<float>::quiet_NaN();
};

struct VansCrowdMotionReceipt
{
    std::uint32_t id = 0;
    std::uint64_t sequence = 0;
    VansCrowdMotionCommandResult result = VansCrowdMotionCommandResult::InvalidCommand;
};

struct VansCrowdMotionStatus
{
    std::uint64_t generation = 0;
    std::uint64_t sequence = 0;
    std::uint32_t id = 0;
    VansCrowdMotionRequestState state = VansCrowdMotionRequestState::Roaming;
    glm::vec3 target{0.0f};
    bool independentlyControlled = false;
    bool active = false;
    VansCrowdAgentMotion motion;
};

struct VansCrowdControlLease
{
    std::uint64_t token = 0;
    VansCrowdAgentMotion motion;
};

// Owns fixed-step movement. Consumers read motion after the step commits.
class VansCrowdWorld
{
public:
    VansCrowdWorld();
    ~VansCrowdWorld();

    bool Initialize(const std::vector<VansCrowdRoute>& routes, const VansCrowdMovementSettings& settings,
        std::string& error, std::uint32_t independentLimit = DefaultCrowdIndependentLimit,
        const std::vector<VansCrowdSpawn>& spawns = {},
        VansCrowdInitialMotion initialMotion = VansCrowdInitialMotion::Roam);
    void Advance(double seconds, const VansCrowdActivityRange& range = {});
    const std::vector<VansCrowdAgentMotion>& Motion() const { return m_Motion; }
    std::uint32_t Count() const { return static_cast<std::uint32_t>(m_Motion.size()); }
    std::uint64_t PopulationGeneration() const { return m_MotionState.generation; }
    std::uint32_t IndependentCount() const { return m_IndependentCount; }
    // 按需查询真实布局和容量；这些值不含避障器、路线及临时工作区。
    std::size_t ResidentStateBytesPerAgent() const
    { return sizeof(Agent) + sizeof(MotionRequest) + sizeof(VansCrowdAgentMotion); }
    std::size_t AgentCapacityBytes() const { return m_Agents.capacity() * sizeof(Agent); }
    std::size_t RequestCapacityBytes() const { return m_Requests.capacity() * sizeof(MotionRequest); }
    std::size_t MotionCapacityBytes() const { return m_Motion.capacity() * sizeof(VansCrowdAgentMotion); }
    std::size_t PathCapacityBytes() const
    {
        std::size_t bytes = 0;
        for (const auto& request : m_Requests)
            bytes += request.path.capacity() * sizeof(PathLeg);
        return bytes;
    }
    // On-demand capacity accounting; excludes the separately owned avoidance world.
    std::size_t TopologyCapacityBytes() const
    {
        std::size_t bytes = m_Routes.capacity() * sizeof(Route) + m_Junctions.capacity() * sizeof(std::vector<Exit>) +
            m_PathGraph.capacity() * sizeof(std::vector<GraphEdge>);
        for (const auto& route : m_Routes)
            bytes += route.points.capacity() * sizeof(glm::vec3) + route.distances.capacity() * sizeof(float) +
                route.residents.capacity() * sizeof(std::size_t) + route.junctions.capacity() * sizeof(JunctionVisit);
        for (const auto& junction : m_Junctions) bytes += junction.capacity() * sizeof(Exit);
        for (const auto& edges : m_PathGraph) bytes += edges.capacity() * sizeof(GraphEdge);
        return bytes;
    }
    std::size_t SearchScratchCapacityBytes() const
    {
        return m_SearchVisits.capacity() * sizeof(SearchVisit) + m_SearchHeap.capacity() * sizeof(std::pair<float, std::size_t>) +
            m_PathScratch.capacity() * sizeof(PathLeg);
    }
    // Commands are consumed in input order. Individual rejections have no side effects.
    bool SubmitMotionCommands(const std::vector<VansCrowdMotionCommand>& commands,
        std::vector<VansCrowdMotionReceipt>& receipts, std::string& error);
    // Last-request states persist until another accepted command; no unbounded event queue.
    bool ReadMotionStatuses(const std::vector<std::uint32_t>& ids,
        std::vector<VansCrowdMotionStatus>& output, std::string& error) const;
    bool IsCrowdControlled(std::uint32_t id) const;
    // routeDistance is a conservative lower bound over the authored routes.
    std::uint32_t FindNearestResident(const glm::vec3& origin, float rangeMeters,
        VansCrowdProximity* proximity = nullptr) const;
    VansCrowdMotionState MotionState() const { return m_MotionState; }
    // Appends at most limit resident IDs, ordered by distance and stable ID.
    void FindNearbyResidents(const glm::vec3& origin, float rangeMeters, std::size_t limit,
        std::vector<std::uint32_t>& output) const;
    bool BeginInteraction(std::uint32_t id, VansCrowdControlLease& lease, std::string& error);
    bool EndInteraction(std::uint32_t id, std::uint64_t token, const glm::vec3& position,
        float heading, std::string& error);

private:
    struct Exit
    {
        std::size_t route;
        float progress;
        std::uint64_t cumulativeWeight;
    };

    struct JunctionVisit
    {
        float progress;
        std::size_t point;
        std::size_t junction;
    };

    struct Route
    {
        std::vector<glm::vec3> points;
        std::vector<float> distances;
        float halfWidth = 0.0f;
        glm::dvec3 boundsMin{0.0};
        glm::dvec3 boundsMax{0.0};
        std::vector<std::size_t> residents;
        std::vector<JunctionVisit> junctions;
        bool closed = true;
        bool bidirectional = false;
    };

    struct Agent
    {
        std::size_t route = 0;
        float progress = 0.0f;
        float schedule = 0.0f;
        glm::vec3 velocity{0.0f};
        std::uint64_t controlToken = 0;
        std::size_t routeSlot = 0;
        std::uint32_t choiceState = 0;
        std::size_t nextJunction = 0;
        std::int8_t direction = 1;
    };

    struct PathLeg
    {
        std::size_t route = 0;
        float endProgress = 0.0f;
        std::size_t junction = std::numeric_limits<std::size_t>::max();
        std::int8_t direction = 1;
    };

    struct MotionRequest
    {
        std::uint64_t sequence = 0;
        VansCrowdMotionRequestState state = VansCrowdMotionRequestState::Roaming;
        float speed = 0.0f;
        glm::vec3 target{0.0f};
        float heading = std::numeric_limits<float>::quiet_NaN();
        float stationarySeconds = 0.0f;
        std::size_t targetRoute = 0;
        float targetProgress = 0.0f;
        std::size_t leg = 0;
        std::vector<PathLeg> path;
    };

    struct GraphEdge
    {
        std::size_t destination = 0;
        std::size_t route = 0;
        float endProgress = 0.0f;
        float distance = 0.0f;
        std::int8_t direction = 1;
    };

    struct SearchVisit
    {
        float distance = std::numeric_limits<float>::infinity();
        std::size_t previous = std::numeric_limits<std::size_t>::max();
        std::size_t route = 0;
        float progress = 0.0f;
        std::int8_t direction = 1;
    };

    static float NormalizeProgress(const Route& route, float progress);
    static float TravelDistance(const Route& route, float from, float to, int direction);
    static glm::vec3 Sample(const Route& route, float progress, glm::vec2& tangent);
    static float ProjectProgress(const Route& route, float progress, const glm::vec2& position,
        float advance, int direction);
    static std::size_t NextJunction(const Route& route, float progress, int direction = 1);
    void Step(float delta, const VansCrowdActivityRange& range);
    void ChooseExit(std::size_t resident, std::size_t junction);
    void ChangeRoute(std::size_t resident, std::size_t route, float progress, int direction = 1);
    bool ProjectToRoute(const glm::vec3& position, std::size_t route, glm::vec3& point,
        float& progress, float& squaredDistance) const;
    bool BuildPath(std::size_t resident, std::size_t targetRoute, float targetProgress,
        std::vector<PathLeg>& output);
    void FinishPathLeg(std::size_t resident);

    VansCrowdMovementSettings m_Settings;
    std::unique_ptr<VansNavigationAvoidance> m_Avoidance;
    std::vector<Route> m_Routes;
    std::vector<std::vector<Exit>> m_Junctions;
    std::vector<Agent> m_Agents;
    std::vector<MotionRequest> m_Requests;
    std::vector<std::vector<GraphEdge>> m_PathGraph;
    std::vector<SearchVisit> m_SearchVisits;
    std::vector<std::pair<float, std::size_t>> m_SearchHeap;
    std::vector<PathLeg> m_PathScratch;
    std::vector<VansCrowdAgentMotion> m_Motion;
    std::vector<int> m_AvoidanceIndices;
    std::vector<std::uint8_t> m_StepActive;
    std::vector<std::uint64_t> m_ContactCandidates;
    std::vector<glm::vec3> m_StepStarts;
    std::vector<glm::vec3> m_StepMoves;
    std::uint32_t m_IndependentLimit = 0;
    std::uint32_t m_IndependentCount = 0;
    std::size_t m_FirstAgent = 0;
    double m_Accumulator = 0.0;
    double m_MaximumSpeed = 0.0;
    double m_SpeedSlopeFactor = 1.0;
    float m_MaximumRequestedSpeed = 0.0f;
    VansCrowdMotionState m_MotionState;
};
}
