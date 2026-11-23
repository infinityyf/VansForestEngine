#pragma once

#include "../../AnimationCore/VansAnimationTypes.h"

namespace VansGraphics
{
struct VansMeshLodSkin
{
	uint64_t paletteSignature = 0;
	uint32_t boneCount = 0;
	uint32_t sourceSection = 0;
	std::vector<VertexBoneData> vertices;

	bool IsValid(size_t vertexCount) const;
	bool Matches(const Skeleton& skeleton, uint32_t section, size_t vertexCount) const;
	static uint64_t PaletteSignature(const Skeleton& skeleton);
};

}
