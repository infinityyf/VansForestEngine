#pragma once
#include <cstddef>
#include <../../GLM/vec3.hpp>
#include <../../GLM/vec4.hpp>
#include <../../GLM/mat4x4.hpp>
#include <../../GLM/gtc/quaternion.hpp>
#include <../../GLM/ext/quaternion_float.hpp>
#include <../../GLM/ext/matrix_transform.hpp>
#include <../../GLM/ext/matrix_clip_space.hpp>
#include <../../GLM/ext/scalar_constants.hpp>

template <class integral>
constexpr integral AlignUp(integral x, std::size_t a) noexcept
{
	return integral((x + (integral(a) - 1)) & ~integral(a - 1));
}
