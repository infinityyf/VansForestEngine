#include "VansScenePhysicsComponentReader.h"

#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <cstddef>

namespace Vans
{
namespace
{
const VansSerializedValue* ReadObjectField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	return field && field->kind == VansSerializedValue::Kind::Object ? field : nullptr;
}

const VansSerializedValue* ReadArrayField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* field = FindObjectField(object, key);
	return field && field->kind == VansSerializedValue::Kind::Array ? field : nullptr;
}

std::optional<std::string> ReadOptionalStringField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	return found && found->kind == VansSerializedValue::Kind::String
		? std::optional<std::string>(found->stringValue)
		: std::nullopt;
}

std::optional<float> ReadOptionalFloatField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found)
		return std::nullopt;
	if (found->kind == VansSerializedValue::Kind::Float || found->kind == VansSerializedValue::Kind::Int)
		return static_cast<float>(ReadSerializedNumber(*found));
	return std::nullopt;
}

std::optional<bool> ReadOptionalBoolField(const VansSerializedValue& object, const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	return found && found->kind == VansSerializedValue::Kind::Bool
		? std::optional<bool>(found->boolValue)
		: std::nullopt;
}

std::optional<std::array<float, 3>> ReadOptionalFloat3Field(
	const VansSerializedValue& object,
	const char* key)
{
	const VansSerializedValue* found = FindObjectField(object, key);
	if (!found || found->kind != VansSerializedValue::Kind::Array || found->arrayItems.size() < 3)
		return std::nullopt;

	for (std::size_t index = 0; index < 3; ++index)
	{
		const VansSerializedValue& item = found->arrayItems[index];
		if (item.kind != VansSerializedValue::Kind::Float && item.kind != VansSerializedValue::Kind::Int)
			return std::nullopt;
	}

	return std::array<float, 3>{
		static_cast<float>(ReadSerializedNumber(found->arrayItems[0])),
		static_cast<float>(ReadSerializedNumber(found->arrayItems[1])),
		static_cast<float>(ReadSerializedNumber(found->arrayItems[2]))
	};
}

std::optional<VansScenePhysicsMaterialConfig> ReadMaterial(const VansSerializedValue& physicsNode)
{
	const VansSerializedValue* material = ReadObjectField(physicsNode, "material");
	if (!material)
		return std::nullopt;

	VansScenePhysicsMaterialConfig config;
	config.staticFriction = ReadOptionalFloatField(*material, "staticFriction");
	config.dynamicFriction = ReadOptionalFloatField(*material, "dynamicFriction");
	config.restitution = ReadOptionalFloatField(*material, "restitution");
	return config;
}

const VansSerializedValue* FindAuthoringComponent(const VansSerializedValue& entity, const char* type)
{
	const VansSerializedValue* components = ReadArrayField(entity, "components");
	if (!components)
		return nullptr;

	for (const VansSerializedValue& component : components->arrayItems)
	{
		if (ReadSerializedStringField(component, "type") == type)
			return &component;
	}
	return nullptr;
}
}

VansScenePhysicsComponentsConfig VansScenePhysicsComponentReader::ReadAuthoringComponents(
	const VansSerializedValue& entity)
{
	VansScenePhysicsComponentsConfig config;
	if (const VansSerializedValue* physics = FindAuthoringComponent(entity, "Physics"))
		config.physics = ReadAuthoringPhysicsComponent(*physics);
	if (const VansSerializedValue* controller = FindAuthoringComponent(entity, "CharacterController"))
	{
		if (const VansSerializedValue* data = ReadObjectField(*controller, "data"))
		{
			config.characterController = ReadCharacterController(*data);
			config.characterController->enabled = ReadSerializedBoolField(*controller, "enabled", true);
		}
	}
	return config;
}

VansScenePhysicsNodeConfig VansScenePhysicsComponentReader::ReadAuthoringPhysicsComponent(
	const VansSerializedValue& component)
{
	VansScenePhysicsNodeConfig config;
	if (const VansSerializedValue* data = ReadObjectField(component, "data"))
		config = ReadPhysicsNode(*data);

	config.enabled = ReadSerializedBoolField(component, "enabled", true);
	return config;
}

VansScenePhysicsNodeConfig VansScenePhysicsComponentReader::ReadPhysicsNode(
	const VansSerializedValue& physicsNode)
{
	VansScenePhysicsNodeConfig config;
	if (physicsNode.kind != VansSerializedValue::Kind::Object)
		return config;

	config.enabled = ReadOptionalBoolField(physicsNode, "enabled");
	config.bodyType = ReadOptionalStringField(physicsNode, "bodyType");
	config.colliderType = ReadOptionalStringField(physicsNode, "colliderType");
	config.mass = ReadOptionalFloatField(physicsNode, "mass");
	config.useMeshCollider = ReadOptionalBoolField(physicsNode, "useMeshCollider");
	config.useConvexDecomposition = ReadOptionalBoolField(physicsNode, "useConvexDecomposition");
	config.material = ReadMaterial(physicsNode);
	config.boxExtents = ReadOptionalFloat3Field(physicsNode, "boxExtents");
	config.shapeOffset = ReadOptionalFloat3Field(physicsNode, "shapeOffset");
	config.colliderOffset = ReadOptionalFloat3Field(physicsNode, "colliderOffset");
	config.sphereRadius = ReadOptionalFloatField(physicsNode, "sphereRadius");
	config.capsuleRadius = ReadOptionalFloatField(physicsNode, "capsuleRadius");
	config.capsuleHalfHeight = ReadOptionalFloatField(physicsNode, "capsuleHalfHeight");
	config.layer = ReadOptionalStringField(physicsNode, "layer");
	config.isTrigger = ReadOptionalBoolField(physicsNode, "isTrigger");
	config.secondaryMotionProxy = ReadOptionalBoolField(physicsNode, "secondaryMotionProxy");
	config.canCharacterStepUp = ReadOptionalBoolField(physicsNode, "canCharacterStepUp");
	config.hitRegion = ReadOptionalStringField(physicsNode, "hitRegion");
	config.mesh = ReadOptionalStringField(physicsNode, "mesh");
	config.name = ReadOptionalStringField(physicsNode, "name");
    if (const auto* field=FindObjectField(physicsNode,"hinge"))
    {
        if (field->kind!=VansSerializedValue::Kind::Object)
            config.validationError="Physics.hinge must be an object";
        else
        {
            VansEngine::VansPhysicsHingeSettings hinge;
            const auto vector=[&](const char* key,glm::vec3& value)
            {
                const auto* raw=FindObjectField(*field,key);
                if (!raw) return;
                auto v=ReadOptionalFloat3Field(*field,key);
                if (!v || raw->arrayItems.size()!=3) config.validationError=std::string("Physics.hinge.")+key+" requires three numbers";
                else value={(*v)[0],(*v)[1],(*v)[2]};
            };
            const auto scalar=[&](const char* key,float& value)
            {
                if (!FindObjectField(*field,key)) return;
                const auto v=ReadOptionalFloatField(*field,key);
                if (!v) config.validationError=std::string("Physics.hinge.")+key+" requires a number";
                else value=*v;
            };
            vector("localAnchor",hinge.localAnchor); vector("localAxis",hinge.localAxis);
            scalar("lowerAngleDegrees",hinge.lowerAngleDegrees); scalar("upperAngleDegrees",hinge.upperAngleDegrees);
            scalar("angularDamping",hinge.angularDamping); scalar("maximumAngularSpeed",hinge.maximumAngularSpeed);
            scalar("characterPushForce",hinge.characterPushForce);
            if (config.validationError.empty()) hinge.Validate(config.validationError);
            if (config.validationError.empty() && (config.bodyType.value_or("static")!="dynamic" ||
                config.isTrigger.value_or(false) || !std::isfinite(config.mass.value_or(1)) || config.mass.value_or(1)<=0))
                config.validationError="Physics.hinge requires a non-trigger dynamic body with positive mass";
            config.hinge=hinge;
        }
    }
	return config;
}

VansSceneCharacterControllerConfig VansScenePhysicsComponentReader::ReadCharacterController(
	const VansSerializedValue& characterController)
{
	VansSceneCharacterControllerConfig config;
	if (characterController.kind != VansSerializedValue::Kind::Object)
		return config;

	config.enabled = ReadOptionalBoolField(characterController, "enabled");
	config.radius = ReadOptionalFloatField(characterController, "radius");
	config.height = ReadOptionalFloatField(characterController, "height");
	config.slopeLimit = ReadOptionalFloatField(characterController, "slopeLimit");
	config.stepOffset = ReadOptionalFloatField(characterController, "stepOffset");
	config.perchRadiusThreshold = ReadOptionalFloatField(characterController, "perchRadiusThreshold");
	config.perchAdditionalHeight = ReadOptionalFloatField(characterController, "perchAdditionalHeight");
	config.penetrationPullbackDistance = ReadOptionalFloatField(characterController, "penetrationPullbackDistance");
	config.penetrationOverlapInflation = ReadOptionalFloatField(characterController, "penetrationOverlapInflation");
	config.maxDepenetrationWithGeometry = ReadOptionalFloatField(characterController, "maxDepenetrationWithGeometry");
	config.maxDepenetrationWithCharacters = ReadOptionalFloatField(characterController, "maxDepenetrationWithCharacters");
	config.useImpactBodyVelocity = ReadOptionalBoolField(characterController, "useImpactBodyVelocity");
	config.maintainHorizontalGroundVelocity = ReadOptionalBoolField(characterController, "maintainHorizontalGroundVelocity");
	config.canWalkOffLedges = ReadOptionalBoolField(characterController, "canWalkOffLedges");
	config.canWalkOffLedgesWhenCrouching = ReadOptionalBoolField(characterController, "canWalkOffLedgesWhenCrouching");
	config.ledgeCheckThreshold = ReadOptionalFloatField(characterController, "ledgeCheckThreshold");
	config.followMovementBaseRotation = ReadOptionalBoolField(characterController, "followMovementBaseRotation");
	config.impartMovementBaseVelocityX = ReadOptionalBoolField(characterController, "impartMovementBaseVelocityX");
	config.impartMovementBaseVelocityY = ReadOptionalBoolField(characterController, "impartMovementBaseVelocityY");
	config.impartMovementBaseVelocityZ = ReadOptionalBoolField(characterController, "impartMovementBaseVelocityZ");
	config.impartMovementBaseAngularVelocity = ReadOptionalBoolField(characterController, "impartMovementBaseAngularVelocity");
	config.contactOffset = ReadOptionalFloatField(characterController, "contactOffset");
	config.layer = ReadOptionalStringField(characterController, "layer");
	config.climbingMode = ReadOptionalStringField(characterController, "climbingMode");
	config.positionOffset = ReadOptionalFloat3Field(characterController, "positionOffset");
	config.followRagdoll = ReadOptionalBoolField(characterController, "followRagdoll");
	config.followRagdollBone = ReadOptionalStringField(characterController, "followRagdollBone");
	return config;
}
}
