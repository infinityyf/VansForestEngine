#pragma once
#include "../SceneCore/VansSceneHairPhysicsConfig.h"
#include "../AnimationCore/VansAnimationTypes.h"
#include "VansVertexDeformationState.h"
#include "../PhysicsCore/VansSecondaryMotionCollisions.h"

namespace VansGraphics
{
class VansRenderNode;
struct VansHairPhysicsStatus
{
    bool configured = false, preview = false, simulating = false;
    std::uint32_t guides = 0, segments = 0, colliders = 0, unsupportedColliders = 0;
    std::uint32_t attachedVertices = 0, attachedPoints = 0;
    bool colliderBudgetExceeded = false;
    Vans::VansHairSimulationDiagnostics simulation;
    std::string diagnostic;
};
struct VansSceneHairPhysicsRuntime
{
    std::string entityGuid;
    Vans::VansSceneHairPhysicsConfig config;
    Vans::VansHairSimulation simulation;
    VansEngine::VansSecondaryMotionCollisionHistory collisionHistory;
    VansRenderNode* renderNode = nullptr;
    VansAnimationNode* poseNode = nullptr; // Scene animation collection owns it.
    VansVertexDeformationState sourceDeformation;
    std::vector<VertexBoneData> rootSkin;
    std::vector<glm::mat4> attachments;
    std::vector<glm::mat4> modelPose;
    float meshScale = 1.0f;
    bool sourceHasSkeleton = false, sourceAnimationEnabled = false;
    bool bound = false, reset = true, resetSourceHistory = false;
    VansHairPhysicsStatus status;
};
}
