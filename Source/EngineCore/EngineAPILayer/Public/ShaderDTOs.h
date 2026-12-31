#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	struct ShaderStageSourceSnapshot
	{
		std::string stage;
		std::string sourcePath;
		std::string entryPoint = "main";
	};

	struct ShaderProgramSourceSnapshot
	{
		std::string programId;
		std::string sourceFolder;
        std::string definitionPath, publishedLayout;
		std::string artifactRoot;
		bool rayTracing = false;
		std::vector<ShaderStageSourceSnapshot> stages;
	};

	struct ShaderCompiledStagePackage
	{
		std::string stage;
		std::string entryPoint = "main";
		std::vector<std::uint32_t> spirv;
	};

	struct ShaderCandidatePackage
	{
		std::string programId;
		std::vector<ShaderCompiledStagePackage> stages;
	};


}
