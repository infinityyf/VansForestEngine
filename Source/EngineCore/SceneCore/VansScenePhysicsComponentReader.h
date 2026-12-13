#pragma once

#include "VansScenePhysicsComponentConfig.h"

namespace Vans
{
struct VansSerializedValue;

class VansScenePhysicsComponentReader
{
public:
	static VansScenePhysicsComponentsConfig ReadAuthoringComponents(const VansSerializedValue& entity);
	static VansScenePhysicsNodeConfig ReadAuthoringPhysicsComponent(const VansSerializedValue& component);

private:
	static VansScenePhysicsNodeConfig ReadPhysicsNode(const VansSerializedValue& physicsNode);
	static VansSceneCharacterControllerConfig ReadCharacterController(
		const VansSerializedValue& characterController);
};
}
