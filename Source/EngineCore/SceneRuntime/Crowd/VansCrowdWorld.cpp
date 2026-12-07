#include "VansCrowdWorld.h"
#include "../../NavigationCore/VansNavigationAvoidance.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <utility>

namespace Vans
{
namespace
{
constexpr double kStepSeconds = 1.0 / 30.0;
constexpr std::size_t kMaximumPathNodes = 4096;
constexpr std::size_t kMaximumPathLegs = 128;
constexpr float kMaximumCommandSpeed = 10.0f;
constexpr float kBlockedSeconds = 2.0f;
std::atomic<std::uint64_t> s_NextControlToken{1};
std::atomic<std::uint64_t> s_NextPopulationGeneration{1};

glm::vec2 Horizontal(const glm::vec3& value)
{
    return {value.x, value.z};
}

bool Finite(const glm::vec3& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

float DistanceSquared(const glm::vec2& value)
{
    return glm::dot(value, value);
}

// Test the closest approach of two linear displacements during the same step.
bool OverlapsDuringStep(const glm::vec3& a, const glm::vec3& aMove, const glm::vec3& b,
    const glm::vec3& bMove, const VansCrowdMovementSettings& settings)
{
    const float aMin = (std::min)(a.y, a.y + aMove.y);
    const float bMin = (std::min)(b.y, b.y + bMove.y);
    const float aMax = (std::max)(a.y, a.y + aMove.y) + settings.height;
    const float bMax = (std::max)(b.y, b.y + bMove.y) + settings.height;
    if (aMin >= bMax || bMin >= aMax)
        return false;

    const auto separation = Horizontal(a - b);
    const auto relativeMove = Horizontal(aMove - bMove);
    const float diameter = 2.0f * settings.radius;
    if (std::abs(separation.x) >= diameter + std::abs(relativeMove.x) ||
        std::abs(separation.y) >= diameter + std::abs(relativeMove.y))
        return false;

    const float moveLengthSquared = DistanceSquared(relativeMove);
    const float closest = moveLengthSquared > 0.0f
        ? std::clamp(-glm::dot(separation, relativeMove) / moveLengthSquared, 0.0f, 1.0f)
        : 0.0f;
    return DistanceSquared(separation + relativeMove * closest) < diameter * diameter;
}
}

VansCrowdWorld::VansCrowdWorld() = default;
VansCrowdWorld::~VansCrowdWorld() = default;

float VansCrowdWorld::NormalizeProgress(const Route& route, float progress)
{
    const float length = route.distances.back();
    if (!route.closed) return std::clamp(progress, 0.f, length);
    progress = std::fmod(progress, length);
    return progress < 0.f ? progress + length : progress;
}

float VansCrowdWorld::TravelDistance(const Route& route, float from, float to, int direction)
{
    float distance = (to - from) * direction;
    if (distance < -1.e-4f)
    {
        if (!route.closed) return std::numeric_limits<float>::infinity();
        distance += route.distances.back();
    }
    return (std::max)(0.f, distance);
}

glm::vec3 VansCrowdWorld::Sample(const Route& route, float progress, glm::vec2& tangent)
{
    progress = NormalizeProgress(route, progress);
    const auto end = std::upper_bound(route.distances.begin(), route.distances.end(), progress);
    const auto index = (std::min)(static_cast<std::size_t>(end - route.distances.begin() - 1),
        route.distances.size() - 2);
    const glm::vec3 start = route.points[index];
    const glm::vec3 offset = route.points[(index + 1) % route.points.size()] - start;
    const float length = route.distances[index + 1] - route.distances[index];
    tangent = Horizontal(offset) / length;
    return start + offset * ((progress - route.distances[index]) / length);
}

float VansCrowdWorld::ProjectProgress(const Route& route, float progress,
    const glm::vec2& position, float advance, int direction)
{
    const float length = route.distances.back();
    const float last = route.closed ? progress + direction * (std::min)(advance, length)
        : std::clamp(progress + direction * advance, 0.f, length);
    const auto end = std::upper_bound(route.distances.begin(), route.distances.end(), progress);
    const auto segments = route.distances.size() - 1;
    std::size_t segment = (std::min)(static_cast<std::size_t>(end - route.distances.begin() - 1), segments - 1);
    float lap = 0.f, best = progress;
    float bestDistance = (std::numeric_limits<float>::max)();
    for (std::size_t visited = 0; visited <= segments; ++visited)
    {
        const float start = route.distances[segment] + lap;
        const float finish = route.distances[segment + 1] + lap;
        const float lo = (std::max)(start, (std::min)(progress, last));
        const float hi = (std::min)(finish, (std::max)(progress, last));
        if (lo <= hi)
        {
            const auto a = Horizontal(route.points[segment]);
            const auto b = Horizontal(route.points[(segment + 1) % route.points.size()]);
            const auto tangent = (b - a) / (finish - start);
            const float projected = std::clamp(start + glm::dot(position - a, tangent), lo, hi);
            const float distance = DistanceSquared(position - (a + tangent * (projected - start)));
            if (distance < bestDistance) { bestDistance = distance; best = projected; }
        }
        if (direction > 0)
        {
            if (finish >= last) break;
            if (++segment == segments)
            {
                if (!route.closed) break;
                segment = 0; lap += length;
            }
        }
        else
        {
            if (start <= last) break;
            if (segment == 0)
            {
                if (!route.closed) break;
                segment = segments; lap -= length;
            }
            --segment;
        }
    }
    return best;
}

std::size_t VansCrowdWorld::NextJunction(const Route& route, float progress, int direction)
{
    if (direction > 0)
    {
        const auto next = std::upper_bound(route.junctions.begin(), route.junctions.end(), progress + 1.e-4f,
            [](float p, const JunctionVisit& visit) { return p < visit.progress; });
        return next == route.junctions.end() && route.closed ? 0 : static_cast<std::size_t>(next - route.junctions.begin());
    }
    const auto next = std::lower_bound(route.junctions.begin(), route.junctions.end(), progress - 1.e-4f,
        [](const JunctionVisit& visit, float p) { return visit.progress < p; });
    if (next == route.junctions.begin()) return route.closed && !route.junctions.empty()
        ? route.junctions.size() - 1 : route.junctions.size();
    return static_cast<std::size_t>(next - route.junctions.begin() - 1);
}

bool VansCrowdWorld::Initialize(const std::vector<VansCrowdRoute>& routes,
    const VansCrowdMovementSettings& settings, std::string& error, std::uint32_t independentLimit,
    const std::vector<VansCrowdSpawn>& spawns, VansCrowdInitialMotion initialMotion)
{
    if (!std::isfinite(settings.radius) || settings.radius <= 0.0f ||
        !std::isfinite(settings.height) || settings.height <= 0.0f ||
        !std::isfinite(settings.walkSpeed) || settings.walkSpeed <= 0.0f ||
        !std::isfinite(settings.walkSeconds) || settings.walkSeconds <= 0.0f ||
        !std::isfinite(settings.idleSeconds) || settings.idleSeconds < 0.0f ||
        !std::isfinite(settings.walkSeconds + settings.idleSeconds))
    {
        error = "Crowd movement settings require finite positive dimensions, speed and walk time, and nonnegative idle time.";
        return false;
    }

    if (initialMotion != VansCrowdInitialMotion::Roam && initialMotion != VansCrowdInitialMotion::Hold)
    {
        error = "Invalid crowd initial motion mode.";
        return false;
    }
    if (spawns.size() > MaximumCrowdResidents || (!spawns.empty() &&
        std::any_of(routes.begin(), routes.end(), [](const auto& route) { return route.count != 0; })))
    {
        error = "Crowd explicit and uniform spawns are mutually exclusive and bounded.";
        return false;
    }
    std::vector<VansCrowdSpawn> uniformSpawns;
    std::vector<Route> compiled;
    std::map<std::array<float, 3>, std::size_t> junctionIds;
    std::vector<std::vector<Exit>> junctions;
    std::vector<Agent> agents;
    std::vector<VansCrowdAgentMotion> motion;
    compiled.reserve(routes.size());
    double maximumSlope = 0.0;
    for (const auto& source : routes)
    {
        if (source.points.size() < (source.closed ? 3u : 2u) ||
            !std::all_of(source.points.begin(), source.points.end(), [](const auto& point) { return Finite(point); }) ||
            source.count > MaximumCrowdResidents - uniformSpawns.size() ||
            !std::isfinite(source.halfWidth) || source.halfWidth < settings.radius || source.junctionWeight == 0)
        {
            error = "Invalid crowd route geometry, spawn count, junction weight or clearance.";
            return false;
        }
        Route route;
        route.points = source.points;
        route.halfWidth = source.halfWidth;
        route.closed = source.closed;
        route.bidirectional = source.bidirectional;
        route.boundsMin = route.boundsMax = source.points.front();
        route.distances.reserve(route.points.size() + 1);
        route.distances.push_back(0.0f);
        for (std::size_t i = 0; i < route.points.size() - (source.closed ? 0u : 1u); ++i)
        {
            const float length = glm::length(Horizontal(
                route.points[(i + 1) % route.points.size()] - route.points[i]));
            const float next = route.distances.back() + length;
            if (!Finite(route.points[i]) || !std::isfinite(next) || next <= route.distances.back())
            {
                error = "Crowd route contains an invalid or zero-length segment.";
                return false;
            }
            const double segmentLength = static_cast<double>(next) - route.distances.back();
            route.distances.push_back(next);
            const glm::dvec3 point = route.points[i];
            const glm::dvec3 end = route.points[(i + 1) % route.points.size()];
            route.boundsMin = glm::min(route.boundsMin, point);
            route.boundsMax = glm::max(route.boundsMax, point);
            route.boundsMin = glm::min(route.boundsMin, end);
            route.boundsMax = glm::max(route.boundsMax, end);
            maximumSlope = (std::max)(maximumSlope, std::abs(end.y - point.y) / segmentLength);
        }

        for (const auto point : source.junctionPoints)
        {
            if (point >= route.points.size())
            {
                error = "Crowd junction point is outside its route.";
                return false;
            }
            const auto xyz = route.points[point];
            auto entry = junctionIds.emplace(std::array<float, 3>{xyz.x, xyz.y, xyz.z}, junctions.size());
            if (entry.second) junctions.emplace_back();
            const auto junction = entry.first->second;
            auto& exits = junctions[junction];
            const auto weight = (exits.empty() ? 0 : exits.back().cumulativeWeight) + source.junctionWeight;
            exits.push_back({compiled.size(), route.distances[point], weight});
            route.junctions.push_back({route.distances[point], point, junction});
        }
        std::sort(route.junctions.begin(), route.junctions.end(),
            [](const auto& a, const auto& b) { return a.point < b.point; });
        for (std::size_t j = 1; j < route.junctions.size(); ++j)
            if (route.junctions[j].point == route.junctions[j - 1].point)
            {
                error = "Duplicate crowd junction point on a route.";
                return false;
            }
        for (std::uint32_t i = 0; i < source.count; ++i)
        {
            const float progress = route.distances.back() * (static_cast<float>(i) + 0.5f) / source.count;
            glm::vec2 tangent;
            Sample(route, progress, tangent);
            uniformSpawns.push_back({static_cast<std::uint32_t>(compiled.size()), progress,
                std::atan2(tangent.x, tangent.y)});
        }
        // Full route width encloses both simulated positions and valid return poses.
        const auto rounding = glm::max(glm::abs(route.boundsMin), glm::abs(route.boundsMax)) *
            (8.0 * std::numeric_limits<float>::epsilon());
        const auto padding = glm::dvec3(route.halfWidth, 0.0, route.halfWidth) + rounding;
        route.boundsMin -= padding;
        route.boundsMax += padding;
        compiled.push_back(std::move(route));
    }

    if (std::any_of(junctions.begin(), junctions.end(), [](const auto& exits) { return exits.size() < 2; }))
    {
        error = "A crowd junction needs two or more marked exits at the same position.";
        return false;
    }
    const auto& population = spawns.empty() ? uniformSpawns : spawns;
    if (population.empty())
    {
        error = "Crowd population is empty.";
        return false;
    }
    for (const auto& spawn : population)
    {
        if (spawn.route >= compiled.size() || !std::isfinite(spawn.progressMeters) ||
            !std::isfinite(spawn.headingRadians))
        {
            error = "Invalid crowd spawn route or pose.";
            return false;
        }
        auto& route = compiled[spawn.route];
        if (spawn.progressMeters < 0.f || spawn.progressMeters > route.distances.back() ||
            (route.closed && spawn.progressMeters == route.distances.back()))
        {
            error = "Crowd spawn progress is outside its route.";
            return false;
        }
        glm::vec2 tangent;
        const auto position = Sample(route, spawn.progressMeters, tangent);
        for (const auto& existing : motion)
            if (OverlapsDuringStep(position, {}, existing.position, {}, settings))
            {
                error = "Crowd spawns overlap.";
                return false;
            }
        const auto id = static_cast<std::uint32_t>(motion.size() + 1);
        const float phase = static_cast<float>((id * 2654435761u) >> 8u) / 16777216.0f;
        agents.push_back({spawn.route, spawn.progressMeters,
            phase * (settings.walkSeconds + settings.idleSeconds), {}});
        auto& agent = agents.back();
        agent.routeSlot = route.residents.size();
        agent.choiceState = id * 2654435761u;
        agent.nextJunction = NextJunction(route, spawn.progressMeters);
        route.residents.push_back(motion.size());
        motion.push_back({id, position, spawn.headingRadians, 0.f, 0.});
    }

    auto avoidance = std::make_unique<VansNavigationAvoidance>();
    VansNavigationAvoidanceSettings avoidanceSettings;
    const int samples = (avoidanceSettings.adaptiveDivisions * avoidanceSettings.adaptiveRings + 1) *
        avoidanceSettings.adaptiveDepth;
    avoidanceSettings.maximumSamplesPerFrame = samples * static_cast<int>(motion.size());
    if (!avoidance->Initialize(static_cast<int>(motion.size()), avoidanceSettings, error))
        return false;
    std::vector<std::uint64_t> contactCandidates;
    contactCandidates.reserve(motion.size());

    m_Settings = settings;
    m_Avoidance = std::move(avoidance);
    m_Routes = std::move(compiled);
    m_Junctions = std::move(junctions);
    m_Agents = std::move(agents);
    m_Motion = std::move(motion);
    m_Requests.clear();
    m_Requests.resize(m_Motion.size());
    for (auto& request : m_Requests)
    {
        request.speed = settings.walkSpeed;
        if (initialMotion == VansCrowdInitialMotion::Hold) request.state = VansCrowdMotionRequestState::Holding;
    }
    m_PathGraph.clear();
    m_PathGraph.resize(m_Junctions.size());
    for (std::size_t j = 0; j < m_Junctions.size(); ++j)
        for (const auto& exit : m_Junctions[j])
        {
            const auto& route = m_Routes[exit.route];
            for (int direction : {1, -1})
            {
                if (direction < 0 && !route.bidirectional) continue;
                const auto index = NextJunction(route, exit.progress, direction);
                if (index >= route.junctions.size()) continue;
                const auto& next = route.junctions[index];
                if (next.junction == j) continue;
                const float distance = TravelDistance(route, exit.progress, next.progress, direction);
                if (std::isfinite(distance)) m_PathGraph[j].push_back({next.junction, exit.route,
                    next.progress, distance, static_cast<std::int8_t>(direction)});
            }
        }
    m_SearchVisits.resize(m_PathGraph.size());
    m_SearchHeap.clear();
    m_PathScratch.clear();
    m_AvoidanceIndices.resize(m_Motion.size());
    m_StepActive.resize(m_Motion.size());
    m_ContactCandidates = std::move(contactCandidates);
    m_StepStarts.resize(m_Motion.size());
    m_StepMoves.resize(m_Motion.size());
    m_IndependentLimit = independentLimit;
    m_IndependentCount = 0;
    m_FirstAgent = 0;
    m_Accumulator = 0.0;
    // Route progress advances at most by the horizontal step length. The
    // avoidance sampler allows a 1e-4 m/s tolerance on horizontal speed.
    m_SpeedSlopeFactor = std::hypot(1.0, maximumSlope);
    m_MaximumRequestedSpeed = settings.walkSpeed;
    m_MaximumSpeed = (static_cast<double>(settings.walkSpeed) + 1.e-4) * m_SpeedSlopeFactor;
    m_MotionState.simulationSeconds = 0.0;
    m_MotionState.generation = s_NextPopulationGeneration.fetch_add(1, std::memory_order_relaxed);
    ++m_MotionState.controlRevision;
    error.clear();
    return true;
}

bool VansCrowdWorld::ProjectToRoute(const glm::vec3& position, std::size_t routeIndex,
    glm::vec3& point, float& progress, float& squaredDistance) const
{
    const auto& route = m_Routes[routeIndex];
    squaredDistance = (std::numeric_limits<float>::max)();
    for (std::size_t i = 0; i + 1 < route.distances.size(); ++i)
    {
        const auto start = route.points[i];
        const auto offset = route.points[(i + 1) % route.points.size()] - start;
        const auto horizontal = Horizontal(offset);
        const float fraction = std::clamp(glm::dot(Horizontal(position - start), horizontal) /
            DistanceSquared(horizontal), 0.f, 1.f);
        const auto sample = start + offset * fraction;
        const auto delta = position - sample;
        const float distance = glm::dot(delta, delta);
        if (distance < squaredDistance)
        {
            squaredDistance = distance;
            point = sample;
            progress = route.distances[i] + (route.distances[i + 1] - route.distances[i]) * fraction;
        }
    }
    const float clearance = route.halfWidth - m_Settings.radius;
    return squaredDistance != (std::numeric_limits<float>::max)() &&
        DistanceSquared(Horizontal(position - point)) <= clearance * clearance &&
        std::abs(position.y - point.y) < m_Settings.height;
}

bool VansCrowdWorld::BuildPath(std::size_t resident, std::size_t targetRoute, float targetProgress,
    std::vector<PathLeg>& output)
{
    output.clear();
    if (m_PathGraph.size() > kMaximumPathNodes) return false;
    constexpr auto none = (std::numeric_limits<std::size_t>::max)();
    const auto& agent = m_Agents[resident];
    const auto& startRoute = m_Routes[agent.route];
    float best = std::numeric_limits<float>::infinity();
    std::int8_t finalDirection = 1;
    if (agent.route == targetRoute)
        for (int direction : {1, -1})
        {
            if (direction < 0 && !startRoute.bidirectional) continue;
            const float distance = TravelDistance(startRoute, agent.progress, targetProgress, direction);
            if (distance < best) { best = distance; finalDirection = static_cast<std::int8_t>(direction); }
        }
    auto& visits = m_SearchVisits;
    std::fill(visits.begin(), visits.end(), SearchVisit{});
    auto& pending = m_SearchHeap;
    pending.clear();
    const std::greater<std::pair<float, std::size_t>> compare;
    const auto enqueue = [&](float distance, std::size_t node)
    {
        pending.push_back({distance, node});
        std::push_heap(pending.begin(), pending.end(), compare);
    };
    for (const auto& junction : startRoute.junctions)
        for (int direction : {1, -1})
        {
            if (direction < 0 && !startRoute.bidirectional) continue;
            const float distance = TravelDistance(startRoute, agent.progress, junction.progress, direction);
            if (distance < visits[junction.junction].distance)
            {
                visits[junction.junction] = {distance, none, agent.route, junction.progress,
                    static_cast<std::int8_t>(direction)};
                enqueue(distance, junction.junction);
            }
        }
    std::size_t lastJunction = none, expansions = 0;
    while (!pending.empty() && expansions < kMaximumPathNodes)
    {
        std::pop_heap(pending.begin(), pending.end(), compare);
        const auto [distance, junction] = pending.back();
        pending.pop_back();
        if (distance != visits[junction].distance) continue;
        if (distance >= best) break;
        ++expansions;
        for (const auto& exit : m_Junctions[junction])
            if (exit.route == targetRoute)
                for (int direction : {1, -1})
                {
                    const auto& route = m_Routes[targetRoute];
                    if (direction < 0 && !route.bidirectional) continue;
                    const float candidate = distance + TravelDistance(route, exit.progress, targetProgress, direction);
                    if (candidate < best)
                    {
                        best = candidate;
                        lastJunction = junction;
                        finalDirection = static_cast<std::int8_t>(direction);
                    }
                }
        for (const auto& edge : m_PathGraph[junction])
        {
            const float candidate = distance + edge.distance;
            auto& next = visits[edge.destination];
            if (candidate < next.distance)
            {
                next = {candidate, junction, edge.route, edge.endProgress, edge.direction};
                enqueue(candidate, edge.destination);
            }
        }
    }
    if (!std::isfinite(best)) return false;
    for (std::size_t node = lastJunction; node != none; node = visits[node].previous)
    {
        if (output.size() == kMaximumPathLegs) return false;
        const auto& visit = visits[node];
        output.push_back({visit.route, visit.progress, node, visit.direction});
    }
    std::reverse(output.begin(), output.end());
    if (output.size() == kMaximumPathLegs) return false;
    output.push_back({targetRoute, targetProgress, none, finalDirection});
    return true;
}

bool VansCrowdWorld::SubmitMotionCommands(const std::vector<VansCrowdMotionCommand>& commands,
    std::vector<VansCrowdMotionReceipt>& receipts, std::string& error)
{
    receipts.clear();
    if (commands.size() > MaximumCrowdMotionBatch)
    {
        error = "Crowd motion command batch exceeds its fixed capacity.";
        return false;
    }
    receipts.reserve(commands.size());
    for (const auto& command : commands)
    {
        VansCrowdMotionCommandResult result = VansCrowdMotionCommandResult::Accepted;
        if (!command.generation || command.generation != PopulationGeneration())
            result = VansCrowdMotionCommandResult::InvalidPopulation;
        else if (!command.id || command.id > m_Agents.size())
            result = VansCrowdMotionCommandResult::InvalidResident;
        else if (!command.sequence || command.sequence <= m_Requests[command.id - 1].sequence)
            result = VansCrowdMotionCommandResult::StaleSequence;
        else if (m_Agents[command.id - 1].controlToken)
            result = VansCrowdMotionCommandResult::IndependentlyControlled;
        else if ((command.kind != VansCrowdMotionCommandKind::MoveTo &&
            command.kind != VansCrowdMotionCommandKind::Hold && command.kind != VansCrowdMotionCommandKind::Roam &&
            command.kind != VansCrowdMotionCommandKind::Cancel) ||
            (!std::isnan(command.heading) && !std::isfinite(command.heading)) ||
            !std::isfinite(command.speed) || command.speed < 0.f || command.speed > kMaximumCommandSpeed ||
            ((command.kind == VansCrowdMotionCommandKind::MoveTo || command.kind == VansCrowdMotionCommandKind::Roam) &&
                command.speed == 0.f) ||
            (command.kind == VansCrowdMotionCommandKind::MoveTo && !Finite(command.target)))
            result = VansCrowdMotionCommandResult::InvalidCommand;
        if (result != VansCrowdMotionCommandResult::Accepted)
        {
            receipts.push_back({command.id, command.sequence, result});
            continue;
        }
        const auto index = static_cast<std::size_t>(command.id - 1);
        MotionRequest candidate;
        candidate.path.swap(m_PathScratch);
        candidate.path.clear();
        candidate.sequence = command.sequence;
        candidate.speed = command.speed;
        candidate.heading = command.heading;
        candidate.target = m_Motion[index].position;
        if (command.kind == VansCrowdMotionCommandKind::MoveTo)
        {
            float closest = (std::numeric_limits<float>::max)();
            for (std::size_t r = 0; r < m_Routes.size(); ++r)
            {
                glm::vec3 point;
                float progress = 0.f, distance = 0.f;
                if (ProjectToRoute(command.target, r, point, progress, distance) && distance < closest)
                {
                    closest = distance;
                    candidate.targetRoute = r;
                    candidate.targetProgress = NormalizeProgress(m_Routes[r], progress);
                    candidate.target = {command.target.x, point.y, command.target.z};
                }
            }
            if (closest == (std::numeric_limits<float>::max)() ||
                !BuildPath(index, candidate.targetRoute, candidate.targetProgress, candidate.path))
                result = VansCrowdMotionCommandResult::Unreachable;
            candidate.state = VansCrowdMotionRequestState::Moving;
        }
        else if (command.kind == VansCrowdMotionCommandKind::Hold)
            candidate.state = VansCrowdMotionRequestState::Holding;
        else if (command.kind == VansCrowdMotionCommandKind::Cancel)
            candidate.state = VansCrowdMotionRequestState::Cancelled;
        if (result == VansCrowdMotionCommandResult::Accepted)
        {
            // 候选与当前路径各自复用容量；拒绝时不改动原请求。
            auto path = std::move(candidate.path);
            candidate.path = std::move(m_Requests[index].path);
            candidate.path.assign(path.begin(), path.end());
            m_Requests[index] = std::move(candidate);
            m_PathScratch = std::move(path);
            m_Agents[index].velocity = {};
            m_Motion[index].speed = 0.f;
            m_MaximumRequestedSpeed = (std::max)(m_MaximumRequestedSpeed, command.speed);
            m_MaximumSpeed = (static_cast<double>(m_MaximumRequestedSpeed) + 1.e-4) * m_SpeedSlopeFactor;
            ++m_MotionState.controlRevision;
        }
        else
            candidate.path.swap(m_PathScratch);
        receipts.push_back({command.id, command.sequence, result});
    }
    error.clear();
    return true;
}

bool VansCrowdWorld::ReadMotionStatuses(const std::vector<std::uint32_t>& ids,
    std::vector<VansCrowdMotionStatus>& output, std::string& error) const
{
    output.clear();
    if (ids.size() > MaximumCrowdMotionBatch ||
        std::any_of(ids.begin(), ids.end(), [&](auto id) { return !id || id > m_Agents.size(); }))
    {
        error = "Crowd motion status batch has an invalid size or resident.";
        return false;
    }
    output.reserve(ids.size());
    for (const auto id : ids)
    {
        const auto& request = m_Requests[id - 1];
        output.push_back({PopulationGeneration(), request.sequence, id, request.state, request.target,
            m_Agents[id - 1].controlToken != 0, m_StepActive[id - 1] != 0, m_Motion[id - 1]});
    }
    error.clear();
    return true;
}

bool VansCrowdWorld::IsCrowdControlled(std::uint32_t id) const
{
    return id>0 && id<=m_Agents.size() && m_Agents[id-1].controlToken==0;
}

std::uint32_t VansCrowdWorld::FindNearestResident(const glm::vec3& origin, float rangeMeters,
    VansCrowdProximity* proximity) const
{
    if (proximity) *proximity = {};
    if (!Finite(origin) || !std::isfinite(rangeMeters) || rangeMeters <= 0.f)
        return 0;

    const glm::dvec3 center(origin);
    std::uint32_t nearest = 0;
    double nearestSquared = static_cast<double>(rangeMeters) * rangeMeters;
    double routeSquared = std::numeric_limits<double>::infinity();
    for (const auto& route : m_Routes)
    {
        const auto toBounds = center - glm::clamp(center, route.boundsMin, route.boundsMax);
        const double boundsSquared = glm::dot(toBounds, toBounds);
        routeSquared = (std::min)(routeSquared, boundsSquared);
        if (boundsSquared > nearestSquared)
            continue;
        for (const auto i : route.residents)
        {
            if (m_Agents[i].controlToken)
                continue;
            const auto offset = glm::dvec3(m_Motion[i].position) - center;
            const double distanceSquared = glm::dot(offset, offset);
            if (distanceSquared < nearestSquared || (distanceSquared == nearestSquared &&
                (!nearest || m_Motion[i].id < nearest)))
            {
                nearest = m_Motion[i].id;
                nearestSquared = distanceSquared;
            }
        }
    }
    if (proximity)
    {
        if (nearest) proximity->residentDistance = std::sqrt(nearestSquared);
        proximity->routeDistance = std::sqrt(routeSquared);
        proximity->maximumSpeed = m_MaximumSpeed;
    }
    return nearest;
}

void VansCrowdWorld::FindNearbyResidents(const glm::vec3& origin, float rangeMeters, std::size_t limit,
    std::vector<std::uint32_t>& output) const
{
    if (!Finite(origin) || !std::isfinite(rangeMeters) || rangeMeters <= 0.f || limit == 0)
        return;
    const glm::dvec3 center(origin);
    const double rangeSquared = static_cast<double>(rangeMeters) * rangeMeters;
    std::vector<std::pair<double, std::uint32_t>> nearest;
    nearest.reserve((std::min)(limit, m_Motion.size()));
    for (const auto& route : m_Routes)
    {
        const auto toBounds = center - glm::clamp(center, route.boundsMin, route.boundsMax);
        if (glm::dot(toBounds, toBounds) > rangeSquared)
            continue;
        for (const auto i : route.residents)
        {
            if (m_Agents[i].controlToken)
                continue;
            const auto offset = glm::dvec3(m_Motion[i].position) - center;
            const double squared = glm::dot(offset, offset);
            if (squared > rangeSquared)
                continue;
            const auto candidate = std::make_pair(squared, m_Motion[i].id);
            if (nearest.size() == limit)
            {
                if (candidate >= nearest.front())
                    continue;
                std::pop_heap(nearest.begin(), nearest.end());
                nearest.back() = candidate;
            }
            else
                nearest.push_back(candidate);
            std::push_heap(nearest.begin(), nearest.end());
        }
    }
    std::sort_heap(nearest.begin(), nearest.end());
    for (const auto& candidate : nearest)
        output.push_back(candidate.second);
}

bool VansCrowdWorld::BeginInteraction(std::uint32_t id, VansCrowdControlLease& lease, std::string& error)
{
    lease = {};
    if (!IsCrowdControlled(id))
    {
        error = "Resident is unavailable for independent control.";
        return false;
    }
    if (m_IndependentCount>=m_IndependentLimit)
    {
        error = "Crowd independent control capacity is full.";
        return false;
    }
    auto& agent = m_Agents[id-1];
    auto& motion = m_Motion[id-1];
    agent.controlToken = s_NextControlToken.fetch_add(1, std::memory_order_relaxed);
    lease = {agent.controlToken, motion};
    ++m_IndependentCount;
    ++m_MotionState.controlRevision;
    agent.velocity = {};
    motion.speed = 0.f;
    error.clear();
    return true;
}

bool VansCrowdWorld::EndInteraction(std::uint32_t id, std::uint64_t token, const glm::vec3& position,
    float heading, std::string& error)
{
    if (id==0 || id>m_Agents.size() || token==0 || m_Agents[id-1].controlToken!=token)
    {
        error = "Crowd control lease is stale or invalid.";
        return false;
    }
    if (!Finite(position) || !std::isfinite(heading))
    {
        error = "Crowd return pose is invalid.";
        return false;
    }
    auto& agent = m_Agents[id-1];
    glm::vec3 routePoint{};
    float progress = 0.f;
    std::size_t returnRoute = agent.route;
    float closest = (std::numeric_limits<float>::max)();
    for (std::size_t r = 0; r < m_Routes.size(); ++r)
    {
        glm::vec3 point;
        float projected = 0.f, squared = 0.f;
        if (ProjectToRoute(position, r, point, projected, squared) && squared < closest)
        {
            closest = squared;
            returnRoute = r;
            routePoint = point;
            progress = projected;
        }
    }
    if (closest == (std::numeric_limits<float>::max)())
    {
        error = "Return position is outside the walking route network.";
        return false;
    }
    const glm::vec3 anchor{position.x, routePoint.y, position.z};
    for (const auto& other : m_Motion)
        if (IsCrowdControlled(other.id) &&
            OverlapsDuringStep(anchor, glm::vec3(0.f), other.position, glm::vec3(0.f), m_Settings))
        {
            error = "Crowd return position is occupied.";
            return false;
        }
    auto& motion = m_Motion[id-1];
    motion.position = anchor;
    motion.heading = heading;
    ChangeRoute(id - 1, returnRoute, progress, agent.direction);
    auto& request = m_Requests[id - 1];
    if (request.state == VansCrowdMotionRequestState::Moving || request.state == VansCrowdMotionRequestState::Blocked)
    {
        request.leg = 0;
        request.stationarySeconds = 0.f;
        if (BuildPath(id - 1, request.targetRoute, request.targetProgress, request.path))
            request.state = VansCrowdMotionRequestState::Moving;
        else
        {
            request.path.clear();
            request.state = VansCrowdMotionRequestState::Blocked;
        }
    }
    agent.controlToken = 0;
    --m_IndependentCount;
    ++m_MotionState.controlRevision;
    error.clear();
    return true;
}

void VansCrowdWorld::Advance(double seconds, const VansCrowdActivityRange& range)
{
    if (!m_Avoidance || !std::isfinite(seconds) || seconds <= 0.0)
        return;

    m_Accumulator += (std::min)(seconds, 0.25);
    while (m_Accumulator >= kStepSeconds)
    {
        Step(static_cast<float>(kStepSeconds), range);
        m_Accumulator -= kStepSeconds;
        m_MotionState.simulationSeconds += kStepSeconds;
    }
}

void VansCrowdWorld::ChooseExit(std::size_t resident, std::size_t junction)
{
    auto& agent = m_Agents[resident];
    auto& state = agent.choiceState;
    state ^= state << 13; state ^= state >> 17; state ^= state << 5;
    const auto& exits = m_Junctions[junction];
    std::uint64_t total = 0, previous = 0;
    for (const auto& exit : exits)
    {
        const auto& route = m_Routes[exit.route];
        const auto weight = exit.cumulativeWeight - previous;
        previous = exit.cumulativeWeight;
        if (route.closed || exit.progress < route.distances.back()) total += weight;
        if (route.bidirectional && (route.closed || exit.progress > 0.f)) total += weight;
    }
    if (!total) { m_Requests[resident].state = VansCrowdMotionRequestState::Holding; return; }
    auto draw = static_cast<std::uint64_t>((static_cast<double>(state) / 4294967296.0) * total);
    previous = 0;
    for (const auto& exit : exits)
    {
        const auto& route = m_Routes[exit.route];
        const auto weight = exit.cumulativeWeight - previous;
        previous = exit.cumulativeWeight;
        for (int direction : {1, -1})
        {
            if ((direction > 0 && !route.closed && exit.progress >= route.distances.back()) ||
                (direction < 0 && (!route.bidirectional || (!route.closed && exit.progress <= 0.f)))) continue;
            if (draw < weight) { ChangeRoute(resident, exit.route, exit.progress, direction); return; }
            draw -= weight;
        }
    }
}

void VansCrowdWorld::ChangeRoute(std::size_t resident, std::size_t route, float progress, int direction)
{
    auto& agent = m_Agents[resident];
    if (agent.route != route)
    {
        auto& previous = m_Routes[agent.route].residents;
        previous[agent.routeSlot] = previous.back();
        m_Agents[previous.back()].routeSlot = agent.routeSlot;
        previous.pop_back();
        auto& next = m_Routes[route].residents;
        agent.routeSlot = next.size();
        next.push_back(resident);
        agent.route = route;
    }
    agent.progress = NormalizeProgress(m_Routes[route], progress);
    agent.direction = static_cast<std::int8_t>(direction);
    agent.nextJunction = NextJunction(m_Routes[route], agent.progress, direction);
}

void VansCrowdWorld::FinishPathLeg(std::size_t resident)
{
    auto& request = m_Requests[resident];
    const auto junction = request.path[request.leg].junction;
    if (++request.leg == request.path.size())
    {
        request.state = VansCrowdMotionRequestState::Arrived;
        request.stationarySeconds = 0.f;
        return;
    }
    const auto route = request.path[request.leg].route;
    const auto& exits = m_Junctions[junction];
    const auto exit = std::find_if(exits.begin(), exits.end(),
        [&](const auto& candidate) { return candidate.route == route; });
    if (exit == exits.end())
    {
        request.state = VansCrowdMotionRequestState::Blocked;
        request.path.clear();
        return;
    }
    ChangeRoute(resident, route, exit->progress, request.path[request.leg].direction);
}

void VansCrowdWorld::Step(float delta, const VansCrowdActivityRange& range)
{
    const float cycle = m_Settings.walkSeconds + m_Settings.idleSeconds;
    m_Avoidance->BeginFrame();
    std::fill(m_StepMoves.begin(), m_StepMoves.end(), glm::vec3(0.0f));
    bool allAgentsIndexed = true;
    const VansCrowdActivityRange contactRange{range.origin,
        range.radiusMeters + 2.0f * m_Settings.radius + m_MaximumRequestedSpeed * delta};
    for (std::size_t i = 0; i < m_Motion.size(); ++i)
    {
        auto& agent = m_Agents[i];
        auto& motion = m_Motion[i];
        const auto& request = m_Requests[i];
        const bool active = !agent.controlToken && range.Contains(motion.position);
        m_StepActive[i] = active;
        m_AvoidanceIndices[i] = -1;
        if (!active)
        {
            agent.velocity = {};
            motion.speed = 0.f;
        }
        if (agent.controlToken || (!active && !contactRange.Contains(motion.position))) continue;
        if (active)
        {
            agent.schedule = std::fmod(agent.schedule + delta, cycle);
            motion.activeSeconds += kStepSeconds;
        }
        m_StepStarts[i] = motion.position;
        VansNavigationAvoidanceAgent body;
        body.identity = motion.id;
        body.position = motion.position;
        body.velocity = active ? agent.velocity : glm::vec3(0.0f);
        body.radiusMeters = m_Settings.radius;
        body.heightMeters = m_Settings.height;
        const bool moving = request.state == VansCrowdMotionRequestState::Moving ||
            request.state == VansCrowdMotionRequestState::Blocked;
        body.reciprocal = active && (moving ||
            (request.state == VansCrowdMotionRequestState::Roaming && agent.schedule < m_Settings.walkSeconds));
        m_AvoidanceIndices[i] = m_Avoidance->AddAgent(body);
        allAgentsIndexed &= m_AvoidanceIndices[i] >= 0;
    }

    float largestCommittedAxisMove = 0.f;
    for (std::size_t order = 0; order < m_Motion.size(); ++order)
    {
        const std::size_t i = (m_FirstAgent + order) % m_Motion.size();
        if (!m_StepActive[i]) continue;
        auto& agent = m_Agents[i];
        auto& motion = m_Motion[i];
        auto& request = m_Requests[i];
        const double beforeDistance = motion.distance;
        agent.velocity = {};
        motion.speed = 0.f;
        const auto advance = [&]()
        {
            const bool directed = request.state == VansCrowdMotionRequestState::Moving ||
                request.state == VansCrowdMotionRequestState::Blocked;
            if (!directed && request.state != VansCrowdMotionRequestState::Roaming)
            {
                if (std::isfinite(request.heading))
                {
                    constexpr float fullTurn = 6.28318530718f;
                    const float turn = std::remainder(request.heading - motion.heading, fullTurn);
                    motion.heading = std::remainder(motion.heading +
                        std::clamp(turn, -5.23598775598f * delta, 5.23598775598f * delta), fullTurn);
                }
                return;
            }
            if (m_AvoidanceIndices[i] < 0 ||
                (!directed && agent.schedule >= m_Settings.walkSeconds) ||
                (directed && request.leg >= request.path.size())) return;

            const auto& route = m_Routes[agent.route];
            const float speed = request.speed;
            const float maximumStep = speed * delta;
            glm::vec2 tangent;
            const JunctionVisit* junction = nullptr;
            float remaining = std::numeric_limits<float>::infinity();
            const int direction = directed ? request.path[request.leg].direction : agent.direction;
            if (directed)
                remaining = TravelDistance(route, agent.progress, request.path[request.leg].endProgress, direction);
            else if (agent.nextJunction < route.junctions.size())
            {
                junction = &route.junctions[agent.nextJunction];
                remaining = TravelDistance(route, agent.progress, junction->progress, direction);
                // Roam revisits a closed route's sole junction after a full lap.
                // Directed MoveTo at the same progress still has zero distance.
                if (route.closed && remaining == 0.f) remaining = route.distances.back();
            }
            else if (!route.closed)
                remaining = direction > 0 ? route.distances.back() - agent.progress : agent.progress;
            const bool approaching = remaining <= (std::max)(maximumStep, m_Settings.radius);
            glm::vec3 guide;
            if (approaching && directed)
            {
                const auto& leg = request.path[request.leg];
                guide = leg.junction == (std::numeric_limits<std::size_t>::max)()
                    ? request.target : Sample(route, leg.endProgress, tangent);
            }
            else
                guide = approaching ? (junction ? route.points[junction->point] :
                    Sample(route, direction > 0 ? route.distances.back() : 0.f, tangent)) :
                    Sample(route, agent.progress + direction * m_Settings.radius, tangent);
            const glm::vec2 toward = Horizontal(guide - motion.position);
            const float towardLength = glm::length(toward);
            if (towardLength <= 1.0e-5f)
            {
                if (approaching)
                {
                    if (directed) FinishPathLeg(i);
                    else if (junction) ChooseExit(i, junction->junction);
                    else request.state = VansCrowdMotionRequestState::Holding;
                }
                return;
            }

            const glm::vec2 preferred = toward * (speed / towardLength);
            const auto decision = m_Avoidance->SelectVelocity(m_AvoidanceIndices[i],
                {preferred.x, 0.0f, preferred.y}, speed, {});
            const float clearance = route.halfWidth - m_Settings.radius;
            const auto tryMove = [&](const glm::vec2& move, bool arrive = false)
            {
                const float distance = glm::length(move);
                if (distance <= 1.0e-5f) return false;
                const glm::vec2 horizontalNext = Horizontal(motion.position) + move;
                float progress = ProjectProgress(route, agent.progress, horizontalNext, distance, direction);
                if (approaching && !arrive)
                    progress = direction > 0
                        ? (std::min)(progress, std::nextafter(agent.progress + remaining, agent.progress))
                        : (std::max)(progress, std::nextafter(agent.progress - remaining, agent.progress));
                const auto center = arrive ? guide : Sample(route, progress, tangent);
                if (DistanceSquared(horizontalNext - Horizontal(center)) > clearance * clearance) return false;
                const glm::vec3 next{horizontalNext.x, center.y, horizontalNext.y};
                const glm::vec3 displacement = next - motion.position;
                const auto blocksMove = [&](std::size_t other)
                {
                    return other != i && OverlapsDuringStep(m_StepStarts[i], displacement,
                        m_StepStarts[other], m_StepMoves[other], m_Settings);
                };
                const float axisMove = (std::max)(std::abs(displacement.x), std::abs(displacement.z));
                const float maximumRelativeMove = axisMove + largestCommittedAxisMove;
                const float neighborRange = 2.f * m_Settings.radius + maximumRelativeMove;
                if (allAgentsIndexed &&
                    m_Avoidance->CollectAgentCandidates(m_AvoidanceIndices[i], neighborRange, m_ContactCandidates))
                {
                    for (const auto id : m_ContactCandidates)
                        if (blocksMove(static_cast<std::size_t>(id - 1))) return false;
                }
                else
                {
                    for (std::size_t other = 0; other < m_Motion.size(); ++other)
                        if (other != i && !m_Agents[other].controlToken &&
                            OverlapsDuringStep(m_StepStarts[i], displacement,
                                m_StepActive[other] ? m_StepStarts[other] : m_Motion[other].position,
                                m_StepMoves[other], m_Settings)) return false;
                }
                m_StepMoves[i] = displacement;
                largestCommittedAxisMove = (std::max)(largestCommittedAxisMove, axisMove);
                motion.position = next;
                const float travelled = glm::length(Horizontal(displacement));
                motion.distance += travelled;
                motion.speed = travelled / delta;
                agent.velocity = displacement / delta;
                const float committed = arrive && directed ? request.path[request.leg].endProgress : progress;
                agent.progress = NormalizeProgress(route, committed);
                if (arrive)
                {
                    if (directed) FinishPathLeg(i);
                    else if (junction) ChooseExit(i, junction->junction);
                    else request.state = VansCrowdMotionRequestState::Holding;
                }
                if (travelled > 1.0e-5f)
                {
                    constexpr float fullTurn = 6.28318530718f;
                    const float desired = std::atan2(displacement.x, displacement.z);
                    const float yawError = std::remainder(desired - motion.heading, fullTurn);
                    motion.heading = std::remainder(motion.heading +
                        std::clamp(yawError, -5.23598775598f * delta, 5.23598775598f * delta), fullTurn);
                }
                return true;
            };
            if (approaching && towardLength <= maximumStep)
            {
                tryMove(toward, true);
                return;
            }
            const glm::vec2 avoided = Horizontal(decision.velocity);
            if (glm::dot(avoided, preferred) > speed * speed * 0.4f && tryMove(avoided * delta)) return;
            const auto next = approaching ? guide : Sample(route, agent.progress + direction * maximumStep, tangent);
            const auto correction = Horizontal(next - motion.position);
            const float length = glm::length(correction);
            if (length > 1.0e-5f)
                tryMove(correction * ((std::min)(length, maximumStep) / length));
        };
        advance();
        if (request.state == VansCrowdMotionRequestState::Moving || request.state == VansCrowdMotionRequestState::Blocked)
        {
            if (motion.distance - beforeDistance > 1.e-5)
            {
                request.stationarySeconds = 0.f;
                request.state = VansCrowdMotionRequestState::Moving;
            }
            else
            {
                request.stationarySeconds += delta;
                if (request.stationarySeconds >= kBlockedSeconds) request.state = VansCrowdMotionRequestState::Blocked;
            }
        }
    }
    m_FirstAgent = (m_FirstAgent + 1) % m_Motion.size();
}
}
