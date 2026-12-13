#pragma once
#include "../PhysicsCore/VansPhysicsHingeSettings.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
struct VansScenePhysicsMaterialConfig
{
	std::optional<float> staticFriction;
	std::optional<float> dynamicFriction;
	std::optional<float> restitution;
};

struct VansScenePhysicsNodeConfig
{
    std::optional<VansEngine::VansPhysicsHingeSettings> hinge;
    std::string validationError;
	std::optional<bool> enabled;
	std::optional<std::string> bodyType;
	std::optional<std::string> colliderType;
	std::optional<float> mass;
	std::optional<bool> useMeshCollider;
	std::optional<bool> useConvexDecomposition;
	std::optional<VansScenePhysicsMaterialConfig> material;
	std::optional<std::array<float, 3>> boxExtents;
	std::optional<std::array<float, 3>> shapeOffset;
	std::optional<std::array<float, 3>> colliderOffset;
	std::optional<float> sphereRadius;
	std::optional<float> capsuleRadius;
	std::optional<float> capsuleHalfHeight;
	std::optional<std::string> layer;
	std::optional<bool> isTrigger;
	std::optional<bool> secondaryMotionProxy;
	std::optional<bool> canCharacterStepUp;
	std::optional<std::string> hitRegion;
	std::optional<std::string> mesh;
	std::optional<std::string> name;
};

struct VansSceneCharacterControllerConfig
{
	std::optional<bool> enabled;
	std::optional<float> radius;
	std::optional<float> height;
	std::optional<float> slopeLimit;
	std::optional<float> stepOffset;
	std::optional<float> perchRadiusThreshold;
	std::optional<float> perchAdditionalHeight;
	std::optional<float> penetrationPullbackDistance;
	std::optional<float> penetrationOverlapInflation;
	std::optional<float> maxDepenetrationWithGeometry;
	std::optional<float> maxDepenetrationWithCharacters;
	std::optional<bool> useImpactBodyVelocity;
	std::optional<bool> maintainHorizontalGroundVelocity;
	std::optional<bool> canWalkOffLedges;
	std::optional<bool> canWalkOffLedgesWhenCrouching;
	std::optional<float> ledgeCheckThreshold;
	std::optional<bool> followMovementBaseRotation;
	std::optional<bool> impartMovementBaseVelocityX;
	std::optional<bool> impartMovementBaseVelocityY;
	std::optional<bool> impartMovementBaseVelocityZ;
	std::optional<bool> impartMovementBaseAngularVelocity;
	std::optional<float> contactOffset;
	std::optional<std::string> layer;
	std::optional<std::string> climbingMode;
	std::optional<std::array<float, 3>> positionOffset;
	std::optional<bool> followRagdoll;
	std::optional<std::string> followRagdollBone;
};

struct VansScenePhysicsComponentsConfig
{
	std::optional<VansScenePhysicsNodeConfig> physics;
	std::optional<VansSceneCharacterControllerConfig> characterController;
};
}
