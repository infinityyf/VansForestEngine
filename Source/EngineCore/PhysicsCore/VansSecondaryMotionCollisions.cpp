#include "VansSecondaryMotionCollisions.h"
#include "VansPhysicsNativeAccess.h"
#include "VansCollisionFilter.h"
#include "VansPhysicsNode.h"
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_set>

namespace VansEngine
{
VansSecondaryMotionCollisionSnapshot VansSecondaryMotionCollisions::Capture(const glm::vec3& center, float radius)
{
    VansSecondaryMotionCollisionSnapshot result;
    if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(center.x) ||
        !std::isfinite(center.y) || !std::isfinite(center.z)) return result;
    auto& physics = VansPhysicsSystem::GetInstance();
    std::lock_guard<std::mutex> guard(physics.GetSimulationMutex());
    auto* scene = VansPhysicsNativeAccess::Scene(physics);
    if (!scene) return result;
    physx::PxSceneReadLock sceneLock(*scene);
    // Locomotion capsules deliberately enclose the visual body and are not
    // suitable scalp/cloth proxies. Use explicitly authored bone shapes instead.
    std::unordered_set<const physx::PxRigidActor*> controllers;
    if (auto* manager = VansPhysicsNativeAccess::ControllerManager(physics))
        for (physx::PxU32 i = 0; i < manager->getNbControllers(); ++i)
            if (const auto* controller = manager->getController(i)) controllers.insert(controller->getActor());
    std::array<physx::PxOverlapHit, 256> touches;
    physx::PxOverlapBuffer hits(touches.data(), static_cast<physx::PxU32>(touches.size()));
    physx::PxQueryFilterData filter;
    filter.flags = physx::PxQueryFlag::eSTATIC | physx::PxQueryFlag::eDYNAMIC | physx::PxQueryFlag::eNO_BLOCK;
    scene->overlap(physx::PxSphereGeometry(radius), physx::PxTransform(physx::PxVec3(center.x, center.y, center.z)), hits, filter);
    result.truncated = hits.getNbTouches() == touches.size();
    const auto vector = [](const physx::PxVec3& v) { return glm::vec3(v.x, v.y, v.z); };
    for (physx::PxU32 i = 0; i < hits.getNbTouches(); ++i)
    {
        const auto& hit = hits.getTouch(i);
        if (!hit.actor || !hit.shape || controllers.count(hit.actor)) continue;
        if (hit.shape->getFlags().isSet(physx::PxShapeFlag::eTRIGGER_SHAPE) &&
            !(hit.shape->getQueryFilterData().word2 & VansCollisionFilter::SecondaryMotionProxy)) continue;
        auto actorPose = hit.actor->getGlobalPose();
        // 查询使用当前运动目标时，几何快照也必须读取同一姿态。
        // Editor 动画预览不推进 simulate/fetchResults，actor 全局姿态可能仍在绑定姿态。
        if (const auto* dynamic = hit.actor->is<physx::PxRigidDynamic>(); dynamic &&
            dynamic->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eUSE_KINEMATIC_TARGET_FOR_SCENE_QUERIES))
        {
            physx::PxTransform target;
            if (dynamic->getKinematicTarget(target)) actorPose = target;
        }
        const auto pose = actorPose * hit.shape->getLocalPose();
        VansSecondaryMotionCapsule capsule;
        const auto& geometry = hit.shape->getGeometry();
        if (geometry.getType() == physx::PxGeometryType::eSPHERE)
        { capsule.a = capsule.b = vector(pose.p); capsule.radius = static_cast<const physx::PxSphereGeometry&>(geometry).radius; }
        else if (geometry.getType() == physx::PxGeometryType::eCAPSULE)
        {
            const auto& shape = static_cast<const physx::PxCapsuleGeometry&>(geometry);
            capsule.a = vector(pose.transform(physx::PxVec3(-shape.halfHeight, 0, 0)));
            capsule.b = vector(pose.transform(physx::PxVec3(shape.halfHeight, 0, 0)));
            capsule.radius = shape.radius;
        }
        else { ++result.unsupportedShapes; continue; }
        if (const auto* node = static_cast<const VansPhysicsNode*>(hit.actor->userData))
            capsule.colliderIdentity = node->GetCollisionIdentity();
        capsule.previousA = capsule.a;
        capsule.previousB = capsule.b;
        if (const auto* body = hit.actor->is<physx::PxRigidBody>())
        {
            const auto linear = vector(body->getLinearVelocity());
            const auto angular = vector(body->getAngularVelocity());
            const auto massCenter = vector((actorPose * body->getCMassLocalPose()).p);
            capsule.velocityA = linear + glm::cross(angular, capsule.a - massCenter);
            capsule.velocityB = linear + glm::cross(angular, capsule.b - massCenter);
        }
        result.capsules.push_back(capsule);
    }
    return result;
}

void VansSecondaryMotionCollisionHistory::Resolve(VansSecondaryMotionCollisionSnapshot& snapshot,
    float deltaSeconds, bool reset)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0 || (deltaSeconds == 0 && !reset)) return;
    if (reset) m_Previous.clear();
    std::unordered_map<std::uint64_t, Endpoints> next;
    for (auto& c : snapshot.capsules)
    {
        const auto previous = m_Previous.find(c.colliderIdentity);
        if (!reset && c.colliderIdentity && previous != m_Previous.end())
        {
            c.previousA = previous->second.a;
            c.previousB = previous->second.b;
        }
        else if (!reset && !c.colliderIdentity)
        {
            // 无 Scene Transform 的原生动力学体仍使用物理速度；骨骼代理绝不
            // 混用异步 PhysX 速度和当前 kinematic target 来猜上一帧的位置。
            c.previousA = c.a - c.velocityA * deltaSeconds;
            c.previousB = c.b - c.velocityB * deltaSeconds;
        }
        if (c.colliderIdentity) next.emplace(c.colliderIdentity, Endpoints{c.a, c.b});
    }
    m_Previous = std::move(next);
}
}
