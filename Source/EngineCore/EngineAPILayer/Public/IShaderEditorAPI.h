#pragma once

#include "ShaderDTOs.h"

#include <vector>
#include <cstdint>

namespace Vans::EditorAPI
{
	class IShaderEditorAPI
	{
	public:
		virtual ~IShaderEditorAPI() = default;
		virtual std::uint64_t GetShaderProgramSourceRevision() const = 0;
		virtual std::vector<ShaderProgramSourceSnapshot> QueryShaderProgramSources() const = 0;
		virtual bool ApplyShaderUpdatesAtRenderSafePoint(
            std::vector<ShaderCandidatePackage> packages, std::string& error) = 0;
	};
}
