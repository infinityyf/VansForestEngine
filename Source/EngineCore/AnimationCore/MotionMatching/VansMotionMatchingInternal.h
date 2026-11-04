#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

#include <cctype>
#include <cmath>
#include <string>

// 仅供 MotionMatching 实现分部共享，不持有运行时状态。
namespace VansGraphics::MotionMatchingDetail
{
	inline constexpr float kEpsilon = 0.0001f;

	inline std::string ToLower(std::string value)
	{
		for (char& c : value)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return value;
	}

	inline float SignedPlanarAngleFromForward(const glm::vec3& direction,
	                                  const glm::vec3& configuredForward)
	{
		glm::vec3 forward(configuredForward.x, configuredForward.y, 0.0f);
		glm::vec3 planar(direction.x, direction.y, 0.0f);
		if (glm::length(glm::vec2(forward.x, forward.y)) <= kEpsilon ||
		    glm::length(glm::vec2(planar.x, planar.y)) <= kEpsilon)
			return 0.0f;
		forward = glm::normalize(forward);
		planar = glm::normalize(planar);
		const glm::vec3 left(-forward.y, forward.x, 0.0f);
		return std::atan2(glm::dot(planar, left), glm::dot(planar, forward));
	}

	inline glm::vec3 ExtractTranslation(const glm::mat4& m)
	{
		glm::vec3 scale, pos, skew;
		glm::quat rot;
		glm::vec4 perspective;
		glm::decompose(m, scale, rot, pos, skew, perspective);
		return pos;
	}
}
