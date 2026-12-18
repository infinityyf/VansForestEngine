#pragma once

#include <assimp/matrix4x4.h>
#include <cctype>
#include <cmath>
#include <string>

namespace Vans::AssimpMesh
{
inline std::string ToLowerAscii(std::string value)
{
	for (char& c : value)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return value;
}

enum class NodePolicy { Automatic, Bake, Preserve };

inline NodePolicy ParseNodePolicy(const std::string& value)
{
	const auto policy = ToLowerAscii(value);
	if (policy.empty() || policy == "auto" || policy == "automatic")
		return NodePolicy::Automatic;
	if (policy == "bakeskinned" || policy == "bakeskinnedmeshes" ||
		policy == "bakeall" || policy == "bakenodetransform")
		return NodePolicy::Bake;
	return NodePolicy::Preserve;
}

inline bool IsNearlyIdentity(const aiMatrix4x4& transform, float epsilon = 1.0e-4f)
{
	const float values[16] = {
		transform.a1, transform.a2, transform.a3, transform.a4,
		transform.b1, transform.b2, transform.b3, transform.b4,
		transform.c1, transform.c2, transform.c3, transform.c4,
		transform.d1, transform.d2, transform.d3, transform.d4
	};
	for (int i = 0; i < 16; ++i)
	{
		const float expected = (i == 0 || i == 5 || i == 10 || i == 15) ? 1.0f : 0.0f;
		if (std::abs(values[i] - expected) > epsilon)
			return false;
	}
	return true;
}
}
