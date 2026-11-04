#pragma once

#include "AssetTypes.h"
#include "EngineIds.h"
#include <cstdint>
#include <string>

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
		AssetId id = InvalidAssetId;
		std::string guid;
		std::string name;
		std::string relativePath;
		AssetType type = AssetType::Unknown;
	};

	struct AssetDragPayload
	{
		bool available = false;
		std::string guid;
		std::string sourcePath;
		std::string displayName;
		AssetType assetType = AssetType::Unknown;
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
			std::string precision = "low8";
			std::uint32_t maxResidentDimension = 0;
		};

		bool found = false;
		AssetEntry asset;
		std::string sourcePath;
		TextureImportSettings textureImport;
	};
}
