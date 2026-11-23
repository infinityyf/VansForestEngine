#pragma once

#include "AssetAuthoringDTOs.h"
#include "ModelLodDTOs.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Vans { struct VansPrefabAsset; struct VansSceneProjectIdentity; }

namespace Vans::EditorAPI
{
	class IAssetAuthoringEditorAPI
	{
	public:
		virtual ~IAssetAuthoringEditorAPI() = default;
		virtual ModelLodBuildResult BuildModelLods(const ModelLodBuildRequest& request) = 0;
		virtual ProjectBrowserRootSnapshot GetProjectBrowserRoot() const = 0;
		virtual ShaderAuthoringSchemaSnapshot GetShaderAuthoringSchema(
			const std::string& shaderAssetGuid) const = 0;
		virtual LocalFogFieldPreviewSnapshot GetLocalFogFieldPreview(
			const LocalFogFieldPreviewRequest& request) const = 0;
		virtual ProjectAssetCreateResult CreateProjectAsset(const ProjectAssetCreateRequest& request) = 0;
		virtual std::shared_ptr<const Vans::VansPrefabAsset> QueryPrefabAsset(const std::string& guid) const = 0;
		virtual Vans::VansSceneProjectIdentity GetSceneProjectIdentity() const = 0;
		virtual AssetRefreshResult RefreshProjectAssets(
			const std::vector<std::filesystem::path>& assetPaths, bool importIfMissing) = 0;
		virtual AssetRefreshResult ReimportStreamedTexture(const std::string& assetPath) = 0;
		virtual AssetWorkingCopyPublishResult PublishAssetWorkingCopy(
			const AssetWorkingCopyPublishRequest& request) = 0;
	};
}
