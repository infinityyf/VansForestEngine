#pragma once

#include "../Public/EditorMathDTOs.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"
#include <glm/vec3.hpp>

namespace Vans::EditorAPI::Detail
{
	inline Vec3 ToEditorVec3(const glm::vec3& value)
	{
		return { value.x, value.y, value.z };
	}

	inline glm::vec3 ToRuntimeVec3(const Vec3& value)
	{
		return glm::vec3(value.x, value.y, value.z);
	}

	inline Vans::VansSerializedValue Vec3SerializedValue(const glm::vec3& value)
	{
		return Vans::VansSerializedValue::Array({
			Vans::VansSerializedValue::Float(value.x),
			Vans::VansSerializedValue::Float(value.y),
			Vans::VansSerializedValue::Float(value.z)
		});
	}

}
