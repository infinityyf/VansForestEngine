#include "VansCrowdWorld.h"
#include "../../NavigationCore/VansNavigationAvoidance.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace Vans
{
namespace
{
constexpr double kStepSeconds = 1.0 / 30.0;
constexpr std::size_t kMaximumAgents = 4096;
std::atomic<std::uint64_t> s_NextControlToken{1};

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

glm::vec3 VansCrowdWorld::Sample(const Route& route, float progress, glm::vec2& tangent)
{
    progress = std::fmod(progress, route.distances.back());
    const auto end = std::upper_bound(route.distances.begin(), route.distances.end(), progress);
    const std::size_t index = static_cast<std::size_t>(end - route.distances.begin() - 1);
    const glm::vec3 start = route.points[index];
    const glm::vec3 offset = route.points[(index + 1) % route.points.size()] - start;
    const float length = route.distances[index + 1] - route.distances[index];
    tangent = Horizontal(offset) / length;
    return start + offset * ((progress - route.distances[index]) / length);
}

float VansCrowdWorld::ProjectForward(const Route& route, float progress, const glm::vec2& position, float advance)
{
    const float length = route.distances.back();
    const float last = progress + (std::min)(advance, length);
    const auto end = std::upper_bound(route.distances.begin(), route.distances.end(), progress);
    std::size_t segment = static_cast<std::size_t>(end - route.distances.begin() - 1);
    float lap = 0.0f;
    float best = progress;
    float bestDistance = (std::numeric_limits<float>::max)();
    for (std::size_t visited = 0; visited <= route.points.size(); ++visited)
    {
        const float start = route.distances[segment] + lap;
        const float finish = route.distances[segment + 1] + lap;
        if (start > last)
            break;
        const auto a = Horizontal(route.points[segment]);
        const auto b = Horizontal(route.points[(segment + 1) % route.points.size()]);
        const auto direction = (b - a) / (finish - start);
        const float projected = std::clamp(start + glm::dot(position - a, direction),
            (std::max)(progress, start), (std::min)(last, finish));
        const float distance = DistanceSquared(position - (a + direction * (projected - start)));
        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = projected;
        }
        if (finish >= last)
            break;
        if (++segment == route.points.size())
        {
            segment = 0;
            lap += length;
        }
    }
    return best;
}

std::size_t VansCrowdWorld::NextJunction(const Route& route, float progress)
{
    const auto next = std::upper_bound(route.junctions.begin(), route.junctions.end(), progress,
        [](float p, const JunctionVisit& visit) { return p < visit.progress; });
    return next == route.junctions.end() ? 0 : static_cast<std::size_t>(next - route.junctions.begin());
}

bool VansCrowdWorld::Initialize(const std::vector<VansCrowdRoute>& routes,
    const VansCrowdMovementSettings& settings, std::string& error, std::uint32_t independentLimit)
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

    std::vector<Route> compiled;
    std::map<std::array<float, 3>, std::size_t> junctionIds;
    std::vector<std::vector<Exit>> junctions;
    std::vector<Agent> agents;
    std::vector<VansCrowdAgentMotion> motion;
    compiled.reserve(routes.size());
    double maximumSlope = 0.0;
    for (const auto& source : routes)
    {
        if (source.points.size() < 3 || source.count > kMaximumAgents - motion.size() ||
            !std::isfinite(source.halfWidth) || source.halfWidth < settings.radius || source.junctionWeight == 0)
        {
            error = "Invalid crowd route geometry, spawn count, junction weight or clearance.";
            return false;
        }
        Route route;
        route.points = source.points;
        route.halfWidth = source.halfWidth;
        route.boundsMin = route.boundsMax = source.points.front();
        route.distances.reserve(route.points.size() + 1);
        route.distances.push_back(0.0f);
        for (std::size_t i = 0; i < route.points.size(); ++i)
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
            const glm::vec3 position = Sample(route, progress, tangent);
            for (const auto& existing : motion)
                if (OverlapsDuringStep(position, glm::vec3(0.0f), existing.position, glm::vec3(0.0f), settings))
                {
                    error = "Crowd routes spawn overlapping agents. Increase route spacing or reduce the count.";
                    return false;
                }

            const auto id = static_cast<std::uint32_t>(motion.size() + 1);
            const float cycle = settings.walkSeconds + settings.idleSeconds;
            const float phase = static_cast<float>((id * 2654435761u) >> 8u) / 16777216.0f;
            agents.push_back({compiled.size(), progress, phase * cycle, glm::vec3(0.0f)});
            agents.back().routeSlot = route.residents.size();
            agents.back().choiceState = id * 2654435761u;
            agents.back().nextJunction = NextJunction(route, progress);
            route.residents.push_back(motion.size());
            motion.push_back({id, position, std::atan2(tangent.x, tangent.y), 0.0f, 0.0});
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
    if (motion.empty())
    {
        error = "Crowd population is empty.";
        return false;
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
    m_MaximumSpeed = (static_cast<double>(settings.walkSpeed) + 1.e-4) * std::hypot(1.0, maximumSlope);
    m_MotionState.simulationSeconds = 0.0;
    ++m_MotionState.controlRevision;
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
    const auto& route = m_Routes[agent.route];
    glm::vec3 routePoint{};
    float progress = 0.f;
    float closest = (std::numeric_limits<float>::max)();
    for (std::size_t i = 0; i < route.points.size(); ++i)
    {
        const auto start = route.points[i];
        const auto offset = route.points[(i+1)%route.points.size()]-start;
        const auto horizontal = Horizontal(offset);
        const float fraction = std::clamp(glm::dot(Horizontal(position-start), horizontal) /
            DistanceSquared(horizontal), 0.f, 1.f);
        const auto sample = start+offset*fraction;
        const auto delta = position-sample;
        const float distanceSquared = glm::dot(delta, delta);
        if (distanceSquared<closest)
        {
            closest = distanceSquared;
            routePoint = sample;
            progress = route.distances[i]+(route.distances[i+1]-route.distances[i])*fraction;
        }
    }
    const float clearance = route.halfWidth-m_Settings.radius;
    if (closest==(std::numeric_limits<float>::max)() ||
        DistanceSquared(Horizontal(position-routePoint))>clearance*clearance ||
        std::abs(position.y-routePoint.y)>=m_Settings.height)
    {
        error = "Return position is outside the resident's walking route.";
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
    agent.progress = std::fmod(progress, route.distances.back());
    agent.nextJunction = NextJunction(route, agent.progress);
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
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    const auto& exits = m_Junctions[junction];
    const auto draw = (static_cast<double>(state) / 4294967296.0) * exits.back().cumulativeWeight;
    const auto& exit = *std::upper_bound(exits.begin(), exits.end(), draw,
        [](double value, const Exit& candidate) { return value < candidate.cumulativeWeight; });
    if (agent.route != exit.route)
    {
        auto& previous = m_Routes[agent.route].residents;
        previous[agent.routeSlot] = previous.back();
        m_Agents[previous.back()].routeSlot = agent.routeSlot;
        previous.pop_back();
        auto& next = m_Routes[exit.route].residents;
        agent.routeSlot = next.size();
        next.push_back(resident);
        agent.route = exit.route;
    }
    agent.progress = exit.progress;
    agent.nextJunction = NextJunction(m_Routes[agent.route], agent.progress);
}

void VansCrowdWorld::Step(float delta, const VansCrowdActivityRange& range)
{
    const float cycle = m_Settings.walkSeconds + m_Settings.idleSeconds;
    m_Avoidance->BeginFrame();
    std::fill(m_StepMoves.begin(), m_StepMoves.end(), glm::vec3(0.0f));
    bool allAgentsIndexed = true;
    // 切换边界外的冻结居民仍占据原位置，供边界内居民做连续接触检测。
    const VansCrowdActivityRange contactRange{range.origin,
        range.radiusMeters + 2.0f * m_Settings.radius + m_Settings.walkSpeed * delta};
    for (std::size_t i = 0; i < m_Motion.size(); ++i)
    {
        auto& agent = m_Agents[i];
        auto& motion = m_Motion[i];
        const bool active = !agent.controlToken && range.Contains(motion.position);
        m_StepActive[i] = active;
        m_AvoidanceIndices[i] = -1;
        if (agent.controlToken || (!active && !contactRange.Contains(motion.position)))
            continue;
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
        body.reciprocal = active && agent.schedule < m_Settings.walkSeconds;
        m_AvoidanceIndices[i] = m_Avoidance->AddAgent(body);
        allAgentsIndexed &= m_AvoidanceIndices[i] >= 0;
    }

    // Rotate priority. Each accepted displacement is checked against the swept
    // moves already accepted and the starting positions still awaiting a turn.
    float largestCommittedAxisMove = 0.f;
    for (std::size_t order = 0; order < m_Motion.size(); ++order)
    {
        const std::size_t i = (m_FirstAgent + order) % m_Motion.size();
        if (!m_StepActive[i])
            continue;
        auto& agent = m_Agents[i];
        auto& motion = m_Motion[i];
        agent.velocity = glm::vec3(0.0f);
        motion.speed = 0.0f;
        if (agent.schedule >= m_Settings.walkSeconds || m_AvoidanceIndices[i] < 0)
            continue;

        const auto& route = m_Routes[agent.route];
        glm::vec2 tangent;
        const JunctionVisit* junction = nullptr;
        float remaining = std::numeric_limits<float>::infinity();
        if (!route.junctions.empty())
        {
            junction = &route.junctions[agent.nextJunction];
            remaining = junction->progress - agent.progress;
            if (remaining <= 0.f) remaining += route.distances.back();
        }
        const float maximumStep = m_Settings.walkSpeed * delta;
        const bool approaching = remaining <= (std::max)(maximumStep, m_Settings.radius);
        const glm::vec3 guide = approaching ? route.points[junction->point] :
            Sample(route, agent.progress + m_Settings.radius, tangent);
        const glm::vec2 toward = Horizontal(guide - motion.position);
        const float towardLength = glm::length(toward);
        if (towardLength <= 1.0e-5f)
        {
            if (approaching) ChooseExit(i, junction->junction);
            continue;
        }

        const glm::vec2 preferred = toward * (m_Settings.walkSpeed / towardLength);
        const auto decision = m_Avoidance->SelectVelocity(m_AvoidanceIndices[i],
            {preferred.x, 0.0f, preferred.y}, m_Settings.walkSpeed, {});
        const float clearance = route.halfWidth - m_Settings.radius;
        const auto tryMove = [&](const glm::vec2& move, bool arrive = false)
        {
            const float distance = glm::length(move);
            if (distance <= 1.0e-5f)
                return false;
            const glm::vec2 horizontalNext = Horizontal(motion.position) + move;
            float progress = ProjectForward(route, agent.progress, horizontalNext, distance);
            if (approaching && !arrive)
                progress = (std::min)(progress, std::nextafter(agent.progress + remaining, agent.progress));
            const auto center = arrive ? guide : Sample(route, progress, tangent);
            if (DistanceSquared(horizontalNext - Horizontal(center)) > clearance * clearance)
                return false;
            const glm::vec3 next{horizontalNext.x, center.y, horizontalNext.y};
            const glm::vec3 displacement = next - motion.position;
            const auto blocksMove = [&](std::size_t other)
            {
                return other != i && OverlapsDuringStep(m_StepStarts[i], displacement,
                    m_StepStarts[other], m_StepMoves[other], m_Settings);
            };
            // Both motions can close the distance from the frozen grid positions.
            const float axisMove = (std::max)(std::abs(displacement.x), std::abs(displacement.z));
            const float maximumRelativeMove = axisMove + largestCommittedAxisMove;
            const float contactRange = 2.f * m_Settings.radius + maximumRelativeMove;
            if (allAgentsIndexed &&
                m_Avoidance->CollectAgentCandidates(m_AvoidanceIndices[i], contactRange, m_ContactCandidates))
            {
                // Crowd IDs are assigned in motion storage order starting at one.
                for (const auto id : m_ContactCandidates)
                    if (blocksMove(static_cast<std::size_t>(id - 1)))
                        return false;
            }
            else
            {
                for (std::size_t other = 0; other < m_Motion.size(); ++other)
                    if (other != i && !m_Agents[other].controlToken &&
                        OverlapsDuringStep(m_StepStarts[i], displacement,
                            m_StepActive[other] ? m_StepStarts[other] : m_Motion[other].position,
                            m_StepMoves[other], m_Settings))
                        return false;
            }
            m_StepMoves[i] = displacement;
            largestCommittedAxisMove = (std::max)(largestCommittedAxisMove, axisMove);
            motion.position = next;
            const float travelled = glm::length(Horizontal(displacement));
            motion.distance += travelled;
            motion.speed = travelled / delta;
            agent.velocity = displacement / delta;
            agent.progress = std::fmod(progress, route.distances.back());
            if (arrive) ChooseExit(i, junction->junction);
            if (travelled > 1.0e-5f)
            {
                // Turn presentation toward the actual displacement without changing avoidance or route progress.
                constexpr float fullTurn = 6.28318530718f;
                constexpr float turnSpeed = 5.23598775598f; // 300 degrees per second
                const float desired = std::atan2(displacement.x, displacement.z);
                const float yawError = std::remainder(desired - motion.heading, fullTurn);
                motion.heading = std::remainder(motion.heading +
                    std::clamp(yawError, -turnSpeed * delta, turnSpeed * delta), fullTurn);
            }
            return true;
        };
        if (approaching && towardLength <= maximumStep)
        {
            tryMove(toward, true);
            continue;
        }
        const glm::vec2 avoided = Horizontal(decision.velocity);
        if (glm::dot(avoided, preferred) > m_Settings.walkSpeed * m_Settings.walkSpeed * 0.4f &&
            tryMove(avoided * delta))
            continue;
        // A detour sample can point outside a narrow route or stall at its corner.
        // Move back toward the route and let the same continuous contact check decide.
        const auto next = approaching ? guide : Sample(route, agent.progress + maximumStep, tangent);
        const auto correction = Horizontal(next - motion.position);
        const float length = glm::length(correction);
        if (length > 1.0e-5f)
            tryMove(correction * ((std::min)(length, maximumStep) / length));
    }
    m_FirstAgent = (m_FirstAgent + 1) % m_Motion.size();
}
}
