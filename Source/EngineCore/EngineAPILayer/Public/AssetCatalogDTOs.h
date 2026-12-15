#pragma once

#include "AssetTypes.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	enum class AssetQueryCapability
	{
		Any,
		SkeletalModel
	};

	struct AssetTypeFilter
	{
		AssetType type = AssetType::Unknown;
		bool includeUnknown = false;
		AssetQueryCapability requiredCapability = AssetQueryCapability::Any;
	};

	struct AssetEntry
	{
		std::string guid;
		std::string name;
		std::string relativePath;
		AssetType type = AssetType::Unknown;
	};

	struct ProjectDirectoryEntry
	{
		std::filesystem::path path;
		std::string name;
		std::string stem;
		std::string extension;
		AssetType type = AssetType::Unknown;
		std::string assetGuid;
		bool directory = false;
		bool opensAuthoring = false;
	};

	struct ProjectDirectorySnapshot
	{
		std::vector<ProjectDirectoryEntry> entries;
		std::string error;
	};

	struct AssetGuidResolution
	{
		struct TextureImportSettings
		{
			bool available = false;
			bool linear = false;
			bool compressed = true;
			bool mipmapped = false;
			int channelCount = 0;
			std::string usage;
			std::string precision = "low8";
			std::uint32_t maxResidentDimension = 0;
		};

		bool found = false;
		AssetEntry asset;
		std::string sourcePath;
		TextureImportSettings textureImport;
	};
}
