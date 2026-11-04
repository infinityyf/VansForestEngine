#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
#include <unordered_map>

namespace VansEngine
{
struct VansSecondaryMotionCapsule
{
    glm::vec3 a{0}, b{0};
    glm::vec3 velocityA{0}, velocityB{0};
    glm::vec3 previousA{0}, previousB{0};
    std::uint64_t colliderIdentity = 0;
    float radius = 0;
};
struct VansSecondaryMotionCollisionSnapshot
{
    std::vector<VansSecondaryMotionCapsule> capsules;
    std::uint32_t unsupportedShapes = 0;
    bool truncated = false;
};
class VansSecondaryMotionCollisions
{
public:
    // A bounded, read-only PhysX query. Copies shapes/velocities while holding
    // the simulation mutex; no native pointer survives the call.
    static VansSecondaryMotionCollisionSnapshot Capture(const glm::vec3& center, float radius);
};
// 每个次级运动实例独占采样历史，以 PhysicsCore 分配的原生 actor 生命周期身份匹配。
// 仅保存值，查询排序变化、代理离场或重建都不会串接上一帧几何。
class VansSecondaryMotionCollisionHistory
{
public:
    void Resolve(VansSecondaryMotionCollisionSnapshot& snapshot, float deltaSeconds, bool reset);
private:
    struct Endpoints { glm::vec3 a, b; };
    std::unordered_map<std::uint64_t, Endpoints> m_Previous;
};
}
