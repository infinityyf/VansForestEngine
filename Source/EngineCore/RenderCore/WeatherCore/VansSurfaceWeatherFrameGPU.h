#pragma once

#include <glm/vec4.hpp>

namespace VansGraphics
{
	struct alignas(16) VansSurfaceWeatherFrameGPU final
	{
		glm::vec4 state = glm::vec4(0.0f); // x=enabled, y=intensity, z=film, w=puddle flood
		glm::vec4 motion = glm::vec4(0.0f); // xy=wind direction, z=wind speed, w=fall speed
		glm::vec4 precipitation = glm::vec4(0.0f); // x=max distance, y=splash lifetime, z=splash radius
		glm::vec4 surface = glm::vec4(0.0f); // x=ripple scale, y=ripple strength, z=weather time
		glm::vec4 puddleField0 = glm::vec4(0.0f); // scale, detail, threshold, softness
		glm::vec4 puddleField1 = glm::vec4(0.0f); // strength, seed
		glm::vec4 groundResponse = glm::vec4(0.0f); // wet albedo, wet roughness, puddle roughness, puddle F0
	};
	static_assert(sizeof(VansSurfaceWeatherFrameGPU) == 112,
		"Surface-weather frame UBO must match the GLSL std140 layout");
}
