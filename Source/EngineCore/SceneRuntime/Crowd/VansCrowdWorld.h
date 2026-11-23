#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace Vans
{
class VansNavigationAvoidance;
inline constexpr std::uint32_t DefaultCrowdIndependentLimit = 20;

// Closed walking route. The last point connects to the first point.
struct VansCrowdRoute
{
    std::vector<glm::vec3> points;
    std::uint32_t count = 0;
    float halfWidth = 1.0f;
    // Mark matching world-space waypoints on the routes that meet at a junction.
    std::vector<std::uint32_t> junctionPoints;
    std::uint16_t junctionWeight = 1;
};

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
        std::string& error, std::uint32_t independentLimit = DefaultCrowdIndependentLimit);
    void Advance(double seconds, const VansCrowdActivityRange& range = {});
    const std::vector<VansCrowdAgentMotion>& Motion() const { return m_Motion; }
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
    };

    static glm::vec3 Sample(const Route& route, float progress, glm::vec2& tangent);
    static float ProjectForward(const Route& route, float progress, const glm::vec2& position, float advance);
    static std::size_t NextJunction(const Route& route, float progress);
    void Step(float delta, const VansCrowdActivityRange& range);
    void ChooseExit(std::size_t resident, std::size_t junction);

    VansCrowdMovementSettings m_Settings;
    std::unique_ptr<VansNavigationAvoidance> m_Avoidance;
    std::vector<Route> m_Routes;
    std::vector<std::vector<Exit>> m_Junctions;
    std::vector<Agent> m_Agents;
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
    VansCrowdMotionState m_MotionState;
};
}
