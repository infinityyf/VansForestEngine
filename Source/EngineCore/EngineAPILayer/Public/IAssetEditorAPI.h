#pragma once

#include "AssetCatalogDTOs.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
	class IAssetEditorAPI
	{
	public:
		virtual ~IAssetEditorAPI() = default;
		virtual std::vector<AssetEntry> QueryAssets(AssetTypeFilter filter) const = 0;
		virtual std::optional<AssetEntry> ResolveAssetPath(const std::filesystem::path& assetPath) const = 0;
		virtual std::shared_ptr<const ProjectDirectorySnapshot> GetProjectDirectorySnapshot(
			const std::filesystem::path& directory) = 0;
		virtual AssetGuidResolution ResolveAssetGuid(const std::string& assetGuid) const = 0;
	};
}
