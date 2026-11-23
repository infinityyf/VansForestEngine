#pragma once

#include <glm/glm.hpp>

namespace Vans::Geometry
{
	inline glm::vec3 NormalizeOrFallback(const glm::vec3& value, const glm::vec3& fallback)
	{
		const float len = glm::length(value);
		return len > 1.0e-6f ? value / len : fallback;
	}

	inline glm::vec3 PickLeastParallelAxis(const glm::vec3& axis)
	{
		const glm::vec3 absAxis = glm::abs(axis);
		if (absAxis.x <= absAxis.y && absAxis.x <= absAxis.z)
			return glm::vec3(1.0f, 0.0f, 0.0f);
		if (absAxis.y <= absAxis.z)
			return glm::vec3(0.0f, 1.0f, 0.0f);
		return glm::vec3(0.0f, 0.0f, 1.0f);
	}

	inline glm::vec3 OrthogonalFallback(const glm::vec3& axis)
	{
		const glm::vec3 ref = PickLeastParallelAxis(axis);
		return NormalizeOrFallback(glm::cross(axis, ref), glm::vec3(0.0f, 1.0f, 0.0f));
	}
}
