#pragma once

#include "../VansScene.h"

#include <functional>
#include <memory>
#include "../../SceneCore/VansScenePhysicsComponentConfig.h"

class VansScriptCharacterControllerComponent;
class VansScriptPhysicsComponent;

namespace VansGraphics
{
	struct VansScenePhysicsBuildResult
	{
		bool success = false;
		VansScriptPhysicsComponent* physics = nullptr;
		VansScriptCharacterControllerComponent* characterController = nullptr;
		std::string error;
	};

	class VansScenePhysicsComponentBuilder
	{
	public:
		static VansScenePhysicsBuildResult BuildPhysicsAndCharacter(
			VansScene& scene,
			VansScriptObject& object,
			const Vans::VansScenePhysicsComponentsConfig& components,
			bool hasObjectTransform,
			const std::function<void()>& ensureObjectTransform);

	private:
		static std::unique_ptr<VansEngine::VansPhysicsNode> CreatePhysicsNode(
			VansScene& scene,
			const Vans::VansScenePhysicsNodeConfig& config,
			VansRenderNode* associatedRenderNode,
			uint32_t standaloneTransformID,
			std::string& error);

		static std::unique_ptr<VansEngine::VansCharacterControllerNode> CreateCharacterControllerNode(
			const Vans::VansSceneCharacterControllerConfig& config,
			VansRenderNode* associatedRenderNode,
			uint32_t standaloneTransformID,
			std::string& error);
	};
}
