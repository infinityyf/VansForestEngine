#pragma once

#include "VansScenePhysicsComponentConfig.h"

namespace Vans
{
struct VansSerializedValue;

class VansScenePhysicsComponentReader
{
public:
	static VansScenePhysicsComponentsConfig ReadAuthoringComponents(const VansSerializedValue& entity);

private:
	static VansScenePhysicsNodeConfig ReadPhysicsNode(const VansSerializedValue& physicsNode);
	static VansScenePhysicsNodeConfig ReadAuthoringPhysicsComponent(const VansSerializedValue& component);
	static VansSceneCharacterControllerConfig ReadCharacterController(
		const VansSerializedValue& characterController);
};
}
