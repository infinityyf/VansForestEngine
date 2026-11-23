#pragma once

#include "../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../AssetCore/Storage/VansStagedFileTransaction.h"
#include "../EngineAPILayer/Public/AssetAuthoringDTOs.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
class IEngineEditorAPI;
}

namespace Vans
{
class VansSceneDocument;
struct VansAssetSaveResult
{
    bool ok = true;
    bool wroteFile = false;
    std::size_t savedDocuments = 0;
    std::vector<std::string> errors;
    std::string message;
    std::string previewError;

    explicit operator bool() const { return ok; }
};

struct VansEditorAssetSaveOperations
{
    std::function<bool(const std::string& plantGuid, std::string& error)> buildPcgPlantLods;
    std::function<EditorAPI::AssetRefreshResult(const std::vector<std::filesystem::path>& sourcePaths)> refreshProjectAssets;
    std::function<bool(const VansSerializedValue& root, std::string& error)> compileAnimationRig;
    std::function<bool(const std::filesystem::path& sourcePath, const VansSerializedValue& root,
        const VansSceneDocument* sceneDraft, std::string& error)> compileRetargetProfile;
};

class VansEditorAssetSaveService
{
public:
	static VansEditorAssetSaveService& Get();

    VansAssetSaveResult SaveAsset(EditorAPI::IEngineEditorAPI& editorAPI, const std::filesystem::path& sourcePath);
    VansAssetSaveResult SaveAsset(EditorAPI::IEngineEditorAPI& editorAPI,
        const std::shared_ptr<VansOpenAssetDocument>& document, const std::function<void()>& commitPreview = {});
    VansAssetSaveResult SaveAsset(const VansEditorAssetSaveOperations& operations,
        const std::shared_ptr<VansOpenAssetDocument>& document, const std::function<void()>& commitPreview = {});
    VansAssetSaveResult SaveAllDirtyAssets(EditorAPI::IEngineEditorAPI& editorAPI);
    VansAssetSaveResult SaveSceneAndOwnedAssets(EditorAPI::IEngineEditorAPI& editorAPI, VansSceneDocument* scene);
    VansAssetSaveResult SaveSceneAndAssets(EditorAPI::IEngineEditorAPI& editorAPI, VansSceneDocument& scene,
        const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents,
        const std::function<void()>& commitPreview = {});
    VansAssetSaveResult SaveSceneAndAssets(const VansEditorAssetSaveOperations& operations, VansSceneDocument& scene,
        const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents);
private:
    std::unique_ptr<VansStagedFileTransaction> m_PendingRollback;
    VansAssetSaveResult SaveDocuments(const VansEditorAssetSaveOperations& operations,
        const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents, VansSceneDocument* scene,
        const std::function<void()>& commitPreview = {});
};
}
