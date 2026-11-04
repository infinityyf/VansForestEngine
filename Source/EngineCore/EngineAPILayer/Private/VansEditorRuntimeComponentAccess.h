#pragma once

#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../SceneRuntime/VansRuntimeWorld.h"

#include <cstdint>

namespace Vans::EditorAPI::Detail
{
	template <typename T>
	const T* GetRuntimeComponentPayload(
		const Vans::VansRuntimeWorld& runtimeWorld,
		Vans::VansComponentHandle component,
		std::uint16_t expectedType)
	{
		if (component.typeId != expectedType)
			return nullptr;
		const auto* storage = runtimeWorld.FindStorage<T>(expectedType);
		return storage ? storage->Get(component) : nullptr;
	}

	inline std::uint32_t ResolveRuntimeEntityTransformId(
		const Vans::VansRuntimeWorld& runtimeWorld,
		Vans::VansEntityHandle entity)
	{
		for (Vans::VansComponentHandle component : runtimeWorld.CollectComponentsOwnedBy(entity))
		{
			if (const auto* transform = GetRuntimeComponentPayload<Vans::VansRuntimeTransformComponent>(
				runtimeWorld,
				component,
				Vans::VansRuntimeComponentType_Transform))
			{
				return transform->transformStoreId;
			}
		}
		return UINT32_MAX;
	}
}
