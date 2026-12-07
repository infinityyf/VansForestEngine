#include "VansHairSimulation.h"
#include "../../WeatherCore/VansWind.h"

#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <set>

namespace Vans
{
namespace
{
bool Finite(const glm::vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
bool Rigid(const glm::mat4& m)
{
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    const glm::mat3 basis(m);
    const glm::mat3 gram = glm::transpose(basis) * basis;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            if (std::abs(gram[c][r] - (c == r ? 1.0f : 0.0f)) > 0.002f) return false;
    return glm::determinant(basis) > 0.0f &&
        std::abs(m[0].w) + std::abs(m[1].w) + std::abs(m[2].w) < 0.0001f &&
        std::abs(m[3].w - 1.0f) < 0.0001f;
}
glm::vec3 Point(const glm::mat4& m, const glm::vec3& p)
{
    return glm::vec3(m * glm::vec4(p, 1.0f));
}
glm::vec3 Closest(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, float& t)
{
    const auto axis = b - a;
    const float lengthSquared = glm::dot(axis, axis);
    t = lengthSquared > 1.0e-12f ? glm::clamp(glm::dot(p - a, axis) / lengthSquared, 0.0f, 1.0f) : 0.0f;
    return a + t * axis;
}
void ClosestSegments(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
    float& s, float& t)
{
    const auto u = b - a, v = d - c, w = a - c;
    const float aa = glm::dot(u,u), bb = glm::dot(u,v), cc = glm::dot(v,v);
    const float dd = glm::dot(u,w), ee = glm::dot(v,w);
    if (aa < 1e-12f) { s = 0; t = cc > 1e-12f ? glm::clamp(ee/cc, 0.0f, 1.0f) : 0; return; }
    if (cc < 1e-12f) { t = 0; s = glm::clamp(-dd/aa, 0.0f, 1.0f); return; }
    const float determinant = aa*cc - bb*bb;
    s = determinant > 1e-12f ? glm::clamp((bb*ee - cc*dd)/determinant, 0.0f, 1.0f) : 0;
    t = (bb*s + ee)/cc;
    if (t < 0) { t = 0; s = glm::clamp(-dd/aa, 0.0f, 1.0f); }
    else if (t > 1) { t = 1; s = glm::clamp((bb-dd)/aa, 0.0f, 1.0f); }
}
}

bool ValidateHairAttachments(const std::vector<VansHairAttachmentRegion>& regions, std::string& error)
{
    if (regions.size() > VansHairMaximumAttachmentRegions) { error = "Hair attachments exceed the region authoring budget"; return false; }
    for (const auto& region : regions)
        if (!Finite(region.center) || !Finite(region.cardAnchor) ||
            !std::isfinite(region.cardUV.x) || !std::isfinite(region.cardUV.y) ||
            !std::isfinite(region.radius) || region.radius <= 0 ||
            !std::isfinite(region.falloff) || region.falloff <= 0 || !std::isfinite(region.radius + region.falloff))
        { error = "Hair attachment regions require finite centers, positive radii and positive smooth falloff"; return false; }
    for (const auto& region : regions)
        if (region.guides.size() > 128 || std::set<std::uint32_t>(region.guides.begin(), region.guides.end()).size() != region.guides.size())
        { error = "Hair attachment guide references must be bounded and unique"; return false; }
    return true;
}

float HairAttachmentWeight(const glm::vec3& position, const VansHairAttachmentRegion& region)
{
    const float distance = glm::length(position - region.center);
    if (distance <= region.radius) return 1;
    if (distance >= region.radius + region.falloff) return 0;
    const float t = (distance - region.radius) / region.falloff;
    return 1 - t*t*(3 - 2*t);
}

float HairGuideAttachmentWeight(const glm::vec3& position, const std::vector<VansHairAttachmentRegion>& regions,
    std::uint32_t guide)
{
    float result = 0;
    for (const auto& region : regions)
        if (std::find(region.guides.begin(), region.guides.end(), guide) != region.guides.end())
            result = std::max(result, HairAttachmentWeight(position, region));
    return result;
}

float HairRootAttachmentWeight(float longitudinal, std::uint32_t segments, float falloff)
{
    const float tangentEnd = 1.0f / segments;
    if (longitudinal <= tangentEnd) return 1.0f;
    const float t = glm::clamp((longitudinal - tangentEnd) / ((1 - tangentEnd) * falloff), 0.0f, 1.0f);
    return 1 - t*t*(3 - 2*t);
}

float CombineHairAttachmentWeights(float root, float scalp)
{
    return 1 - (1 - root) * (1 - scalp);
}

bool VansHairSimulation::Validate(const VansHairSimulationSettings& s, std::string& error)
{
    error.clear();
    const float scalars[] = {s.fixedStep, s.stretchCompliance, s.bendCompliance,
        s.shapeCompliance, s.rootAttachmentFalloff, s.damping, s.airDrag, s.particleRadius, s.friction, s.teleportDistance};
    for (float value : scalars)
        if (!std::isfinite(value) || value < 0.0f)
        { error = "Hair physics settings must be finite and nonnegative"; return false; }
    if (s.fixedStep < 1.0f / 1000.0f || s.fixedStep > 1.0f / 30.0f ||
        s.maximumSteps < 1 || s.maximumSteps > 64 || s.iterations < 1 || s.iterations > 32 ||
        s.friction > 1.0f || s.rootAttachmentFalloff <= 0 || s.rootAttachmentFalloff > 1 ||
        s.particleRadius <= 0.0f || s.teleportDistance <= 0.0f ||
        !Finite(s.gravity))
    { error = "Hair physics timestep, budget, root attachment falloff (0,1], radius, friction or force is outside its supported range"; return false; }
    return true;
}

bool VansHairSimulation::Initialize(const std::vector<VansHairGuide>& guides,
    const VansHairSimulationSettings& settings, std::string& error,
    const std::vector<VansHairAttachmentRegion>& regions)
{
    if (!Validate(settings, error) || !ValidateHairAttachments(regions, error)) return false;
    if (guides.empty() || guides.size() > 4096)
    { error = "Hair requires 1..4096 guides"; return false; }
    // Build transactionally so invalid edits preserve the current simulation.
    VansHairSimulation next;
    next.m_Settings = settings;
    for (const auto& region : regions) for (const auto guide : region.guides)
        if (guide >= guides.size()) { error = "Hair attachment refers to an unavailable guide"; return false; }
    for (const auto& guide : guides)
    {
        const auto guideIndex = static_cast<std::uint32_t>(next.m_Guides.size());
        if (guide.points.size() < 3 || guide.points.size() > 64)
        { error = "Each hair guide requires 3..64 points"; return false; }
        const auto first = static_cast<std::uint32_t>(next.m_Rest.size());
        next.m_Guides.push_back({first, static_cast<std::uint32_t>(guide.points.size()), first});
        for (std::uint32_t i = 0; i < guide.points.size(); ++i)
        {
            const auto p = guide.points[i];
            if (!Finite(p) || (i && glm::length(p - guide.points[i - 1]) < 0.00001f))
            { error = "Hair guide contains a nonfinite point or degenerate segment"; return false; }
            next.m_Rest.push_back(p);
            const auto segments = static_cast<std::uint32_t>(guide.points.size() - 1);
            const float root = HairRootAttachmentWeight(float(i) / segments, segments, settings.rootAttachmentFalloff);
            const float attachment = CombineHairAttachmentWeights(root, HairGuideAttachmentWeight(p, regions, guideIndex));
            const float freeWeight = 1 - attachment;
            next.m_ShapeCompliance.push_back(settings.shapeCompliance * freeWeight * freeWeight);
            next.m_InvMass.push_back(attachment == 1.0f ? 0.0f : 1.0f);
            if (attachment == 1.0f) next.m_Guides.back().lastPinned = first + i;
            if (i > 0)
            {
                const auto delta = p - guide.points[i - 1];
                const float length = glm::length(delta);
                const auto direction = glm::normalize(delta);
                next.m_Constraints.push_back({first + i - 1, first + i,
                    length, settings.stretchCompliance, 0.0f});
                next.m_RestSegments.push_back({first + i - 1, guideIndex, direction,
                    length, glm::outerProduct(direction, direction)});
            }
            if (i > 1)
            {
                const float length = glm::length(p - guide.points[i - 2]);
                if (length < 0.00001f)
                { error = "Hair guide folds back onto its second neighbour"; return false; }
                next.m_Constraints.push_back({first + i - 2, first + i, length, settings.bendCompliance, 0.0f});
            }
        }
    }
    const auto count = next.m_Rest.size();
    next.m_Positions.resize(count);
    next.m_PreviousStepPositions.resize(count);
    next.m_PresentationPositions.resize(count);
    next.m_Velocities.resize(count, glm::vec3(0.0f));
    next.m_BeforeStep.resize(count);
    next.m_Targets.resize(count);
    next.m_PreviousTargets.resize(count);
    next.m_ShapeLambda.resize(count);
    next.m_StepTargets.resize(count);
    next.m_StepShapeCompliance.resize(count);
    next.m_SegmentTransforms.resize(next.m_RestSegments.size(), glm::mat4(1.0f));
    *this = std::move(next);
    return true;
}

void VansHairSimulation::Reset(const std::vector<glm::mat4>& attachments)
{
    for (std::size_t g = 0; g < m_Guides.size(); ++g)
        for (std::uint32_t i = 0; i < m_Guides[g].count; ++i)
        {
            const auto p = m_Guides[g].first + i;
            m_Positions[p] = m_PreviousStepPositions[p] = m_Targets[p] = m_PreviousTargets[p] = Point(attachments[g], m_Rest[p]);
            m_Velocities[p] = glm::vec3(0.0f);
        }
    m_Accumulator = 0.0;
    m_LastStepHadContacts = false;
    m_InitializedPose = true;
    m_Diagnostics.reset = true;
    BuildTransforms(attachments);
}

glm::vec3 AdvanceHairAirDrag(const glm::vec3& velocity,const glm::vec3& airVelocity,
    const glm::vec3& unitTangent,float dragPerMeter,float deltaSeconds)
{
    const auto relative=airVelocity-velocity;
    const auto normal=relative-unitTangent*glm::dot(relative,unitTangent);
    // 固定切线/气流的子步内精确解：不会越过空气速度，也不受显式二次阻力步长限制。
    const double coupling=double(dragPerMeter)*glm::length(glm::dvec3(normal))*deltaSeconds;
    return velocity+normal*float(coupling/(1.+coupling));
}

bool VansHairSimulation::Advance(float deltaSeconds, const std::vector<glm::mat4>& attachments,
    const std::vector<VansHairCollisionCapsule>& colliders,
    const VansWindSample& wind, bool reset, std::string& error)
{
    error.clear();
    if (m_Guides.empty() || attachments.size() != m_Guides.size() ||
        !std::isfinite(deltaSeconds) || deltaSeconds < 0.0f || colliders.size() > 256 ||
        !ValidateWindSample(wind,error))
    { error = "Hair frame has invalid time, attachment count, collision budget or air velocity"; return false; }
    for (const auto& attachment : attachments)
        if (!Rigid(attachment))
        { error = "Hair attachment must be a finite rigid transform (bake mesh scale before simulation)"; return false; }
    for (const auto& c : colliders)
        if (!Finite(c.a) || !Finite(c.b) || !Finite(c.previousA) || !Finite(c.previousB) ||
            !std::isfinite(c.radius) || c.radius <= 0.0f)
        { error = "Hair collision capsule has invalid endpoints or radius"; return false; }
    m_Diagnostics = {};
    for (std::size_t g = 0; g < m_Guides.size(); ++g)
        for (std::uint32_t i = 0; i < m_Guides[g].count; ++i)
        {
            const auto p = m_Guides[g].first + i;
            m_Targets[p] = Point(attachments[g], m_Rest[p]);
            if (m_InitializedPose && i == 0 &&
                glm::length(m_Targets[p] - m_PreviousTargets[p]) > m_Settings.teleportDistance) reset = true;
        }
    if (!m_InitializedPose || reset) { Reset(attachments); return true; }
    if (deltaSeconds == 0.0f) { BuildTransforms(attachments); return true; } // No velocity injection while paused.
    const double fixedStep = m_Settings.fixedStep;
    const double previousRemainder = m_Accumulator;
    m_Accumulator += deltaSeconds;
    // 普通慢帧不能清空发丝惯性。预算不足时增大本帧子步，并继续按实际
    // 子步换算 XPBD 顺应度、阻力和碰撞插值；只有超出稳定子步预算才重置。
    const double maximumStep = std::max(fixedStep, 1.0 / 30.0);
    if (m_Accumulator > maximumStep * m_Settings.maximumSteps)
    {
        // A hitch is a discontinuity, not an unbounded catch-up or a large step.
        m_Diagnostics.droppedSeconds = static_cast<float>(m_Accumulator);
        Reset(attachments);
        return true;
    }
    const double requestedSteps = std::floor(m_Accumulator / fixedStep + 1.0e-7);
    const double h = requestedSteps > m_Settings.maximumSteps
        ? m_Accumulator / m_Settings.maximumSteps : fixedStep;
    const auto steps = std::min(m_Settings.maximumSteps,
        static_cast<std::uint32_t>(std::floor(m_Accumulator / h + 1.0e-7)));
    const float step = static_cast<float>(h);
    const float inverseStepSquared = 1.0f / (step * step);
    for (std::size_t p = 0; p < m_Positions.size(); ++p)
        m_StepShapeCompliance[p] = m_ShapeCompliance[p] * inverseStepSquared;
    for (auto& constraint : m_Constraints)
        constraint.stepCompliance = constraint.compliance * inverseStepSquared;
    m_StepCapsules.resize(colliders.size());
    m_ContactRadii.resize(colliders.size() * m_Positions.size());
    m_EdgeContactRadii.resize(colliders.size() * m_Positions.size());
    for (std::uint32_t s = 0; s < steps; ++s)
    {
        m_PreviousStepPositions = m_Positions;
        const auto contactsBeforeStep = m_Diagnostics.contacts;
        const float alpha = glm::clamp(static_cast<float>(((s + 1) * h - previousRemainder) / deltaSeconds), 0.0f, 1.0f);
        for (std::size_t p = 0; p < m_Positions.size(); ++p)
            m_StepTargets[p] = glm::mix(m_PreviousTargets[p], m_Targets[p], alpha);
        for (std::size_t ci = 0; ci < colliders.size(); ++ci)
            m_StepCapsules[ci] = {glm::mix(colliders[ci].previousA, colliders[ci].a, alpha),
                glm::mix(colliders[ci].previousB, colliders[ci].b, alpha)};
        // Scalp attachments may intentionally start inside a body proxy. Keep
        // that authored rest penetration instead of asking an immovable root
        // and its short free edges to satisfy incompatible contact constraints.
        // Ordinary external contacts retain their full collision radius.
        for (std::size_t ci = 0; ci < colliders.size(); ++ci)
        {
            const auto& c = colliders[ci];
            const auto& a = m_StepCapsules[ci].a;
            const auto& b = m_StepCapsules[ci].b;
            const float radius = c.radius + m_Settings.particleRadius;
            for (const auto& guide : m_Guides)
            {
                bool embedded = false;
                for (std::uint32_t i = 0; i < guide.count; ++i)
                {
                    const auto p = guide.first + i;
                    if (m_InvMass[p] != 0.0f) continue;
                    const auto& target = m_StepTargets[p];
                    float t = 0;
                    embedded |= glm::length(target - Closest(target, a, b, t)) < radius;
                }
                for (std::uint32_t i = 0; i < guide.count; ++i)
                {
                    const auto p = guide.first + i;
                    const auto& target = m_StepTargets[p];
                    float t = 0;
                    m_ContactRadii[ci * m_Positions.size() + p] = embedded
                        ? std::min(radius, glm::length(target - Closest(target, a, b, t))) : radius;
                    if (i + 1 < guide.count)
                    {
                        float edgeRadius = radius;
                        if (embedded)
                        {
                            const auto& next = m_StepTargets[p + 1];
                            float u = 0, v = 0;
                            ClosestSegments(target, next, a, b, u, v);
                            edgeRadius = std::min(radius, glm::length(glm::mix(target, next, u) - glm::mix(a, b, v)));
                        }
                        m_EdgeContactRadii[ci * m_Positions.size() + p] = edgeRadius;
                    }
                }
            }
        }
        m_BeforeStep = m_Positions;
        const double windTime=wind.timeSeconds-m_Accumulator+(s+.5)*h;
        for(const auto& guide:m_Guides)
        {
            // 同一短发束共享子步中点气流，避免逐粒子重复六模态湍流求值。
            const auto& samplePosition=m_BeforeStep[guide.first+guide.count/2];
            const auto air=wind.VelocityAt({samplePosition.x,samplePosition.y,samplePosition.z},windTime);
            const glm::vec3 airVelocity{air[0],air[1],air[2]};
            for(std::uint32_t i=0;i<guide.count;++i)
            {
                const auto p=guide.first+i;
                if (m_InvMass[p] == 0.0f) m_Positions[p] = m_StepTargets[p];
                else
                {
                    const auto a=guide.first+(i?i-1:0),b=guide.first+std::min(i+1,guide.count-1);
                    auto tangent=m_BeforeStep[b]-m_BeforeStep[a];
                    if(glm::dot(tangent,tangent)<1.e-12f)tangent=m_Targets[b]-m_Targets[a];
                    tangent=glm::normalize(tangent);
                    m_Velocities[p]=AdvanceHairAirDrag(m_Velocities[p],airVelocity,tangent,m_Settings.airDrag,step);
                    m_Velocities[p] += m_Settings.gravity * step;
                    m_Positions[p] += m_Velocities[p] * step;
                }
                m_ShapeLambda[p] = glm::vec3(0.0f);
            }
        }
        for (auto& c : m_Constraints) c.lambda = 0.0f;
        for (std::uint32_t iteration = 0; iteration < m_Settings.iterations; ++iteration)
        {
            for (std::size_t p = 0; p < m_Positions.size(); ++p)
            {
                if (m_InvMass[p] == 0.0f) continue;
                const float compliance = m_StepShapeCompliance[p];
                const auto delta = (-(m_Positions[p] - m_StepTargets[p]) -
                    compliance * m_ShapeLambda[p]) / (m_InvMass[p] + compliance);
                m_Positions[p] += m_InvMass[p] * delta;
                m_ShapeLambda[p] += delta;
            }
            for (auto& c : m_Constraints)
            {
                const float mass = m_InvMass[c.a] + m_InvMass[c.b];
                if (mass == 0.0f) continue;
                const auto difference = m_Positions[c.a] - m_Positions[c.b];
                const float length = glm::length(difference);
                if (length < 1.0e-9f) continue;
                const float compliance = c.stepCompliance;
                const float delta = (-(length - c.length) - compliance * c.lambda) / (mass + compliance);
                const auto correction = (delta / length) * difference;
                m_Positions[c.a] += m_InvMass[c.a] * correction;
                m_Positions[c.b] -= m_InvMass[c.b] * correction;
                c.lambda += delta;
            }
            if (iteration + 1 == m_Settings.iterations)
            {
                // 低迭代的大步长不能及时把头部运动传到整束末端。只在最后一次
                // 距离求解后前向限制最后固定点之后的自由末梢；夹在固定点之间的
                // 区段仍由双端 XPBD 求解，避免单向修正拉长另一端的固定边。
                // 后续粒子和整边接触仍最后投影，不能为长度限制把发束拉回身体内。
                constexpr float maximumFreeStretch = 1.08f;
                for (const auto& segment : m_RestSegments)
                {
                    const auto a = segment.point, b = a + 1;
                    if (a < m_Guides[segment.guide].lastPinned || m_InvMass[b] == 0.0f) continue;
                    const auto difference = m_Positions[b] - m_Positions[a];
                    const float lengthSquared = glm::dot(difference, difference);
                    const float limit = segment.length * maximumFreeStretch;
                    if (lengthSquared > limit * limit)
                        m_Positions[b] = m_Positions[a] + difference * (limit / std::sqrt(lengthSquared));
                }
            }
            for (std::size_t p = 0; p < m_Positions.size(); ++p)
            {
                if (m_InvMass[p] == 0.0f) continue;
                for (std::size_t ci = 0; ci < colliders.size(); ++ci)
                {
                    const auto& c = colliders[ci];
                    const auto& a = m_StepCapsules[ci].a;
                    const auto& b = m_StepCapsules[ci].b;
                    float t = 0.0f;
                    const auto center = Closest(m_Positions[p], a, b, t);
                    const auto offset = m_Positions[p] - center;
                    const float distance = glm::length(offset);
                    const float radius = m_ContactRadii[ci * m_Positions.size() + p];
                    if (distance >= radius) continue;
                    auto normal = distance > 1.0e-7f ? offset / distance : glm::vec3(1.0f, 0.0f, 0.0f);
                    m_Positions[p] += normal * (radius - distance);
                    if (iteration + 1 == m_Settings.iterations)
                    {
                        const auto bodyDelta = glm::mix(c.a - c.previousA, c.b - c.previousB, t) * (step / deltaSeconds);
                        const auto relative = m_Positions[p] - m_BeforeStep[p] - bodyDelta;
                        const auto tangent = relative - normal * glm::dot(relative, normal);
                        // Modify velocity history, never pull the projected point back into the collider.
                        m_BeforeStep[p] += m_Settings.friction * tangent;
                        ++m_Diagnostics.contacts;
                    }
                }
            }
        }
        // Test complete guide edges as well as particles. A narrow body proxy
        // can otherwise pass between two particles without ever making contact.
        for (std::uint32_t collisionIteration = 0; collisionIteration < 2; ++collisionIteration)
            for (const auto& edge : m_Constraints)
            {
                if (edge.b != edge.a + 1) continue;
                for (std::size_t ci = 0; ci < colliders.size(); ++ci)
                {
                    const auto& c = colliders[ci];
                    const auto& a = m_StepCapsules[ci].a;
                    const auto& b = m_StepCapsules[ci].b;
                    float s = 0, t = 0;
                    const float radius = c.radius + m_Settings.particleRadius;
                    // An attached endpoint inside a proxy cannot be moved by
                    // contact. Projecting its edge amplifies the correction by
                    // 1/s near that endpoint and can launch the free particle.
                    // Particle contacts still handle the movable endpoint.
                    const auto pinnedInside = [&](std::uint32_t p)
                    {
                        if (m_InvMass[p] != 0.0f) return false;
                        float u = 0;
                        return glm::length(m_Positions[p] - Closest(m_Positions[p], a, b, u)) < radius;
                    };
                    if (pinnedInside(edge.a) || pinnedInside(edge.b)) continue;
                    ClosestSegments(m_Positions[edge.a], m_Positions[edge.b], a, b, s, t);
                    // 弯曲静止边的最近点可能比两个端点更深；插值端点距离
                    // 会把合法静止边误判为穿入，必须使用整条静止边的实际间隙。
                    const float contactRadius = m_EdgeContactRadii[ci * m_Positions.size() + edge.a];
                    const float wa = 1.0f - s, wb = s;
                    const float mass = wa*wa*m_InvMass[edge.a] + wb*wb*m_InvMass[edge.b];
                    if (mass < 1e-8f) continue;
                    const auto offset = glm::mix(m_Positions[edge.a], m_Positions[edge.b], s) - glm::mix(a,b,t);
                    const float distance = glm::length(offset);
                    if (distance >= contactRadius) continue;
                    glm::vec3 normal;
                    if (distance > 1e-7f) normal = offset / distance;
                    else
                    {
                        const auto edgeVector = m_Positions[edge.b] - m_Positions[edge.a];
                        const auto axis = glm::length(edgeVector) > 1e-7f ? glm::normalize(edgeVector) : glm::vec3(1,0,0);
                        normal = glm::normalize(glm::cross(axis, std::abs(axis.z) < 0.9f ? glm::vec3(0,0,1) : glm::vec3(0,1,0)));
                    }
                    const auto correction = normal * ((contactRadius - distance) / mass);
                    m_Positions[edge.a] += wa * m_InvMass[edge.a] * correction;
                    m_Positions[edge.b] += wb * m_InvMass[edge.b] * correction;
                    ++m_Diagnostics.contacts;
                }
            }
        // Contact must not undo the coarse solver's length bound. Follow the
        // free suffix once, rotating a shortened segment around its fixed
        // parent onto the capsule tangent instead of applying another radial
        // contact correction that lengthens this segment and its neighbours.
        for (const auto& segment : m_RestSegments)
        {
            const auto a = segment.point, b = a + 1;
            if (a < m_Guides[segment.guide].lastPinned || m_InvMass[b] == 0.0f) continue;
            const float limit = segment.length * 1.08f;
            const auto origin = m_Positions[a];
            auto direction = m_Positions[b] - origin;
            const float lengthSquared = glm::dot(direction, direction);
            if (lengthSquared <= limit * limit) continue;
            direction /= std::sqrt(lengthSquared);
            for (unsigned pass = 0; pass < 4; ++pass)
            {
                bool corrected = false;
                for (std::size_t ci = 0; ci < colliders.size(); ++ci)
                {
                    const auto& capsule = m_StepCapsules[ci];
                    float u = 0, v = 0;
                    ClosestSegments(origin, origin + direction * limit, capsule.a, capsule.b, u, v);
                    const auto center = glm::mix(capsule.a, capsule.b, v);
                    const auto toward = center - origin;
                    const float distanceSquared = glm::dot(toward, toward);
                    const float radius = m_EdgeContactRadii[ci * m_Positions.size() + a];
                    const auto separation = origin + direction * (limit * u) - center;
                    if (glm::dot(separation, separation) >= radius * radius ||
                        distanceSquared <= radius * radius) continue;
                    const float distance = std::sqrt(distanceSquared);
                    const auto axis = toward / distance;
                    auto tangent = direction - axis * glm::dot(direction, axis);
                    float tangentSquared = glm::dot(tangent, tangent);
                    if (tangentSquared < 1.e-12f)
                    {
                        tangent = m_StepTargets[b] - origin;
                        tangent -= axis * glm::dot(tangent, axis);
                        tangentSquared = glm::dot(tangent, tangent);
                        if (tangentSquared < 1.e-12f)
                        {
                            tangent = glm::cross(axis, std::abs(axis.z) < .9f ? glm::vec3(0,0,1) : glm::vec3(0,1,0));
                            tangentSquared = glm::dot(tangent, tangent);
                        }
                    }
                    const float sine = std::min(1.f, radius / distance);
                    direction = axis * std::sqrt(std::max(0.f, 1.f - sine * sine)) +
                        tangent * (sine / std::sqrt(tangentSquared));
                    corrected = true;
                }
                if (!corrected) break;
            }
            m_Positions[b] = origin + direction * limit;
        }
        m_LastStepHadContacts = m_Diagnostics.contacts != contactsBeforeStep;
        const float damping = std::exp(-m_Settings.damping * step);
        for (std::size_t p = 0; p < m_Positions.size(); ++p)
        {
            // 造型阻尼作用于相对附着运动，不能耗散角色的整体平移速度。
            const auto attachmentVelocity=(m_Targets[p]-m_PreviousTargets[p])/deltaSeconds;
            const auto velocity=(m_Positions[p]-m_BeforeStep[p])/step;
            m_Velocities[p]=attachmentVelocity+(velocity-attachmentVelocity)*damping;
            if (!Finite(m_Positions[p]) || !Finite(m_Velocities[p]))
            { Reset(attachments); error = "Hair simulation became nonfinite and was reset"; return false; }
        }
    }
    m_Accumulator = std::max(0.0, m_Accumulator - steps * h);
    m_PreviousTargets = m_Targets;
    m_Diagnostics.steps = steps;
    BuildTransforms(attachments);
    return true;
}

void VansHairSimulation::BuildTransforms(const std::vector<glm::mat4>& attachments)
{
    // 只插值表现，不回写积分状态。接触步保留最新投影，防止插值重新穿入碰撞体。
    const float alpha=m_LastStepHadContacts?1.0f:
        glm::clamp(static_cast<float>(m_Accumulator/m_Settings.fixedStep),0.0f,1.0f);
    for (const auto& guide : m_Guides)
    {
        const auto first = guide.first;
        const auto sampledRoot=glm::mix(m_PreviousStepPositions[first],m_Positions[first],alpha);
        const auto sampled = glm::mix(m_PreviousStepPositions[first+1],m_Positions[first+1],alpha)-sampledRoot;
        const auto current = m_Targets[first + 1] - m_Targets[first];
        const auto rotation = glm::dot(sampled, sampled) > 1e-12f && glm::dot(current, current) > 1e-12f
            ? glm::rotation(glm::normalize(sampled), glm::normalize(current)) : glm::quat(1,0,0,0);
        for (std::uint32_t i = 0; i < guide.count; ++i)
            m_PresentationPositions[first + i] = m_InvMass[first + i] == 0.0f ? m_Targets[first + i]
                : m_Targets[first] + rotation *
                    (glm::mix(m_PreviousStepPositions[first+i],m_Positions[first+i],alpha)-sampledRoot);
    }
    m_Diagnostics.maximumStretchRatio = 1.0f;
    for (std::size_t segment = 0; segment < m_RestSegments.size(); ++segment)
    {
        const auto& rest = m_RestSegments[segment];
        const auto p = rest.point;
        const auto attachedDirection = glm::mat3(attachments[rest.guide]) * rest.direction;
        const auto simulated = m_PresentationPositions[p + 1] - m_PresentationPositions[p];
        const float length = glm::length(simulated);
        const auto rotation = length > 1.0e-9f ? glm::rotation(attachedDirection, simulated / length) : glm::quat(1, 0, 0, 0);
        const glm::mat3 basis = glm::mat3_cast(rotation) * glm::mat3(attachments[rest.guide]);
        // Stretch only along the strand; preserve card width and thickness.
        const float ratio = length / rest.length;
        m_Diagnostics.maximumStretchRatio = std::max(m_Diagnostics.maximumStretchRatio, ratio);
        const glm::mat3 stretch = glm::mat3(1.0f) + (ratio - 1.0f) * rest.projector;
        glm::mat4 matrix(basis * stretch);
        matrix[3] = glm::vec4(m_PresentationPositions[p] - glm::mat3(matrix) * m_Rest[p], 1.0f);
        m_SegmentTransforms[segment] = matrix;
    }
}
}
