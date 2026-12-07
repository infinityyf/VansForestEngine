#pragma once
#include "../../Util/VansCommonUtils.h"
#include <cstddef>

namespace VansGraphics
{
	struct alignas(16)  VansBasePBRParam
	{
		glm::vec3		m_albedo;
		// 填入原有对齐空槽；保持 32 B GPU ABI，0.5 对应常用介质 F0=0.04。
		float           m_specular = 0.5f;
		alignas(16)		float m_roughness;
		float			m_metallic;
		float			m_ao;
		// VAN_PBR 使用该槽传递可选的 alpha cutoff；其他材质类型可保留各自语义。
		float			padding = 0.0f;
	};
	static_assert(sizeof(VansBasePBRParam) == 32 && offsetof(VansBasePBRParam, m_specular) == 12 &&
		offsetof(VansBasePBRParam, m_roughness) == 16, "PBR material GPU ABI changed");

	struct  alignas(16)  VansCoatPBRParam
	{
	};

}
