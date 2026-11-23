#include "VansMeshLodSkin.h"

#include <cmath>
#include <type_traits>

bool VansGraphics::VansMeshLodSkin::IsValid(size_t vertexCount) const
{
	static_assert(sizeof(VertexBoneData)==32 && std::is_trivially_copyable_v<VertexBoneData>);
	if (!paletteSignature || !boneCount || boneCount>MAX_BONES || vertexCount==0 || vertices.size()!=vertexCount)
		return false;
	for (const auto& vertex:vertices)
	{
		float total=0.f;
		for (size_t i=0;i<MAX_BONE_INFLUENCE;++i)
		{
			const float weight=vertex.weights[i];
			const int id=vertex.boneIDs[i];
			if (!std::isfinite(weight) || weight<0.f || weight>1.f || id<0 || uint32_t(id)>=boneCount)
				return false;
			total+=weight;
		}
		if (total!=0.f && std::abs(total-1.f)>1.e-4f) return false;
	}
	return true;
}

uint64_t VansGraphics::VansMeshLodSkin::PaletteSignature(const Skeleton& skeleton)
{
	uint64_t hash=skeleton.ComputeSignature();
	for (const auto& bone:skeleton.bones)
	{
		const auto* bytes=reinterpret_cast<const unsigned char*>(&bone.offsetMatrix);
		for (size_t i=0;i<sizeof(bone.offsetMatrix);++i)
		{
			hash^=bytes[i];
			hash*=1099511628211ull;
		}
	}
	return hash;
}

bool VansGraphics::VansMeshLodSkin::Matches(const Skeleton& skeleton,uint32_t section,size_t vertexCount) const
{
	return sourceSection==section && boneCount==skeleton.bones.size() &&
		paletteSignature==PaletteSignature(skeleton) && vertices.size()==vertexCount && !vertices.empty();
}

