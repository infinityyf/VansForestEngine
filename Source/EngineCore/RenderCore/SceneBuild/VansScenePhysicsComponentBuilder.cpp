#include "VansScenePhysicsComponentBuilder.h"

#include "../../ScriptCore/VansScriptContext.h"
#include "../../PhysicsCore/VansCharacterControllerNode.h"
#include "../../PhysicsCore/VansPhysicsNode.h"

namespace VansGraphics
{
VansScenePhysicsBuildResult VansScenePhysicsComponentBuilder::BuildPhysicsAndCharacter(
	VansScene& scene,
	VansScriptObject& object,
	const Vans::VansScenePhysicsComponentsConfig& components,
	bool hasObjectTransform,
	const std::function<void()>& ensureObjectTransform)
{
	VansScenePhysicsBuildResult result;
	auto* renderComponent = object.GetComponent<VansScriptRenderComponent>();
	VansRenderNode* associatedNode = renderComponent ? renderComponent->m_RenderNode : nullptr;
	std::unique_ptr<VansEngine::VansPhysicsNode> physicsNode;
	std::unique_ptr<VansEngine::VansCharacterControllerNode> controllerNode;

	if (components.physics)
	{
		if (!associatedNode && hasObjectTransform)
			ensureObjectTransform();

		const uint32_t standaloneTransformID = object.m_OwnsTransform ? object.m_TransformID : UINT32_MAX;
		physicsNode = CreatePhysicsNode(
			scene,
			*components.physics,
			associatedNode,
			standaloneTransformID,
			result.error);
		if (!physicsNode)
			return result;
	}

	if (components.characterController)
	{
		if (!associatedNode)
			ensureObjectTransform();

		const uint32_t standaloneTransformID = (!associatedNode && object.m_OwnsTransform)
			? object.m_TransformID
			: UINT32_MAX;
		controllerNode = CreateCharacterControllerNode(
			*components.characterController,
			associatedNode,
			standaloneTransformID,
			result.error);
		if (!controllerNode)
			return result;
	}

	if (physicsNode)
	{
		auto* physicsComponent = new VansScriptPhysicsComponent();
		physicsComponent->m_ComponentName = "physics";
		physicsComponent->m_PhysicsNode = physicsNode.get();
		const bool enabled = components.physics->enabled.value_or(true);
		if (!enabled)
			physicsNode->SetEnabled(false);
		physicsComponent->m_Enabled = enabled;
		scene.RegisterPhysicsNode(physicsNode.release());
		object.AddComponent(physicsComponent);
		result.physics = physicsComponent;
	}
	if (controllerNode)
	{
		auto* controllerComponent = new VansScriptCharacterControllerComponent();
		controllerComponent->m_ControllerNode = controllerNode.get();
		const bool enabled = components.characterController->enabled.value_or(true);
		controllerNode->SetEnabled(enabled);
		controllerComponent->m_Enabled = enabled;
		scene.RegisterCharacterControllerNode(controllerNode.release());
		object.AddComponent(controllerComponent);
		result.characterController = controllerComponent;
	}
	result.success = true;
	return result;
}
}
