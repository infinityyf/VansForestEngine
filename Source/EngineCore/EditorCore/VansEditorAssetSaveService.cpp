#include "VansEditorAssetSaveService.h"
#include "VansAssetDocumentTypeRegistry.h"

#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansTextureResidentMip.h"
#include "../AssetCore/Serialization/VansAssetMetaJsonCodec.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AssetCore/Storage/VansStagedFileTransaction.h"
#include "../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../EngineAPILayer/Public/IAssetAuthoringEditorAPI.h"
#include "../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../EngineAPILayer/Public/IPcgEditorAPI.h"

#include "../SceneCore/VansSceneDocument.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansLog.h"
#include <nlohmann/json.hpp>
#include <unordered_set>
#include <utility>

namespace Vans
{
namespace
{
struct StagedAssetDocument
{
    VansAssetDocument* document = nullptr;
    VansAssetDocumentSaveStage stage;
};

void AppendError(VansAssetSaveResult& result, const std::filesystem::path& path, const std::string& error)
{
    result.ok = false;
    result.errors.push_back(path.empty() ? error : path.string() + ": " + error);
    if (result.message.empty())
        result.message = error;
}

VansEditorAssetSaveOperations OperationsFor(EditorAPI::IEngineEditorAPI& editorAPI)
{
    EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = editorAPI;
    EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
    EditorAPI::IPcgEditorAPI& pcgAPI = editorAPI;
    auto* assetAuthoring = &assetAuthoringAPI;
    auto* animation = &animationAPI;
    auto* pcg = &pcgAPI;
    return {
        [pcg](const std::string& guid, std::string& error)
        {
            const auto built = pcg->BuildPcgPlantLods(guid);
            error = built.message;
            return built.success;
        },
        [assetAuthoring](const std::vector<std::filesystem::path>& paths)
        {
            return assetAuthoring->RefreshProjectAssets(paths, false);
        },
        [animation](const VansSerializedValue& root, std::string& error)
        {
            auto compiled = animation->CompileAnimationRigDocument(EncodeSerializedValueJson<nlohmann::json>(root).dump());
            error = std::move(compiled.message);
            return compiled.success;
        },
        [animation](const std::filesystem::path& sourcePath, const VansSerializedValue& root,
            const VansSceneDocument* sceneDraft, std::string& error)
        {
            const auto snapshot = sceneDraft ? sceneDraft->CreateSnapshot() : SceneDocumentSnapshot{};
            auto compiled = animation->CompileRetargetProfileDocument(
                sourcePath.u8string(), EncodeSerializedValueJson<nlohmann::json>(root).dump(),
                snapshot.HasRoot() ? &snapshot.Root() : nullptr, snapshot.sourcePath.u8string());
            error = std::move(compiled.message);
            return compiled.success;
        }
    };
}
}

VansEditorAssetSaveService& VansEditorAssetSaveService::Get()
{
    static VansEditorAssetSaveService service;
    return service;
}

VansAssetSaveResult VansEditorAssetSaveService::SaveAsset(
    EditorAPI::IEngineEditorAPI& editorAPI,
    const std::filesystem::path& sourcePath)
{
    return SaveAsset(editorAPI, VansAssetDocumentRegistry::Get().GetOrOpen(sourcePath));
}

VansAssetSaveResult VansEditorAssetSaveService::SaveAsset(
    EditorAPI::IEngineEditorAPI& editorAPI,
    const std::shared_ptr<VansOpenAssetDocument>& document, const std::function<void()>& commitPreview)
{
    return SaveAsset(OperationsFor(editorAPI), document, commitPreview);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveAsset(const VansEditorAssetSaveOperations& operations,
    const std::shared_ptr<VansOpenAssetDocument>& document, const std::function<void()>& commitPreview)
{
    return SaveDocuments(operations, {document}, nullptr, commitPreview);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveAllDirtyAssets(EditorAPI::IEngineEditorAPI& editorAPI)
{
    return SaveDocuments(OperationsFor(editorAPI), VansAssetDocumentRegistry::Get().DirtyDocuments(), nullptr);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveSceneAndOwnedAssets(
    EditorAPI::IEngineEditorAPI& editorAPI, VansSceneDocument* scene)
{
    return SaveDocuments(OperationsFor(editorAPI), VansAssetDocumentRegistry::Get().SceneOwnedDirtyDocuments(), scene);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveSceneAndAssets(
    EditorAPI::IEngineEditorAPI& editorAPI, VansSceneDocument& scene,
    const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents,
    const std::function<void()>& commitPreview)
{
    return SaveDocuments(OperationsFor(editorAPI), documents, &scene, commitPreview);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveSceneAndAssets(
    const VansEditorAssetSaveOperations& operations, VansSceneDocument& scene,
    const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents)
{
    return SaveDocuments(operations, documents, &scene);
}

VansAssetSaveResult VansEditorAssetSaveService::SaveDocuments(const VansEditorAssetSaveOperations& operations,
    const std::vector<std::shared_ptr<VansOpenAssetDocument>>& documents, VansSceneDocument* scene,
    const std::function<void()>& commitPreview)
{
    VansScopedIOContext io(VansIODomain::Authoring, "EditorDocuments.Save", true);
    VansAssetSaveResult result;
    std::string error;
    if (m_PendingRollback)
    {
        if (!m_PendingRollback->Rollback(error))
        {
            AppendError(result, {}, error);
            return result;
        }
        m_PendingRollback.reset();
    }

    auto publication = std::make_unique<VansStagedFileTransaction>();
    auto& transaction = *publication;
    const auto abortPublication = [&]()
    {
        std::string recoveryError;
        if (!transaction.Rollback(recoveryError))
        {
            result.errors.push_back(recoveryError);
            result.message += '\n' + recoveryError;
            m_PendingRollback = std::move(publication);
        }
    };
    const auto failSave = [&](const std::filesystem::path& path, const std::string& message)
    {
        AppendError(result, path, message);
        abortPublication();
        return std::move(result);
    };
    std::vector<StagedAssetDocument> staged;
    std::vector<std::filesystem::path> changed;
    std::vector<std::pair<std::shared_ptr<IVansAssetDocumentCompanion>, std::filesystem::path>> companions;
    SceneDocumentSaveStage sceneStage;
    if (scene && !scene->StageSave(sceneStage, error))
        return failSave(scene->SourcePath(), error);
    if (!sceneStage.targetPath.empty()) transaction.Add({sceneStage.targetPath, sceneStage.temporaryPath});
    std::unordered_set<const VansOpenAssetDocument*> seen;
    for (const auto& document : documents)
    {
        if (!document) return failSave({}, "No asset document");
        if (!seen.insert(document.get()).second) continue;
        const VansAssetType type = VansAssetDatabase::Classify(document->sourcePath);
        const bool metaOnlyImport = (type == VansAssetType::Texture || type == VansAssetType::Audio) &&
            document->metaDocument.IsLoaded() && document->metaDocument.IsDirty();
        if (!document->sourceDocument.IsLoaded() && !metaOnlyImport)
            return failSave(document->sourcePath, "Asset authoring document is unavailable");
        // 所有显式保存入口（含 Save All）在提交作者文档前准备派生模型。
        if (type == VansAssetType::PlantType)
        {
            const auto meta = document->metaDocument.SerializedRootSnapshot();
            std::string guid;
            for (const auto& field : meta.objectFields)
                if (field.first == "guid") guid = field.second.stringValue;
            if (!operations.buildPcgPlantLods)
                return failSave(document->sourcePath, "Plant LOD build operation is unavailable");
            if (!operations.buildPcgPlantLods(guid, document->lastError))
                return failSave(document->sourcePath, document->lastError);
        }

        document->lastError.clear();
        const bool sourceDirty = document->sourceDocument.IsDirty();
        const bool metaDirty = document->metaDocument.IsDirty();
		if (metaDirty && type == VansAssetType::Texture)
		{
			VansAssetMeta meta;
			std::uint32_t maxResidentDimension = 0;
			if (!VansAssetMetaJsonCodec::Decode(
				document->metaDocument.SerializedRootSnapshot(), document->metaPath,
				meta, document->lastError) ||
				!ReadTextureMaxResidentDimension(meta, maxResidentDimension, document->lastError))
			{
				return failSave(document->metaPath, document->lastError);
			}
		}

        std::vector<VansStagedFile> companionStages;
        const std::shared_ptr<IVansAssetDocumentCompanion> companion =
            document->companion.lock();
        if (companion && companion->IsDirty())
        {
            const bool companionReady = companion->StageSave(companionStages, document->lastError);
            for (auto& file : companionStages)
                transaction.Add(std::move(file));
            if (!companionReady)
                return failSave(document->sourcePath, document->lastError);
        }

        if (companion && companion->IsDirty()) companions.push_back({companion, document->sourcePath});
        if (sourceDirty)
        {
            const auto root = document->sourceDocument.SerializedRootSnapshot();
            for (const VansAssetDocumentDiagnostic& diagnostic :
                VansAssetDocumentTypeRegistry::Get().ValidateBeforeSave(
                    type, document->sourcePath, root))
            {
                if (diagnostic.severity != VansAssetDocumentDiagnosticSeverity::Error)
                    continue;
                document->lastError = diagnostic.propertyPath.empty()
                    ? diagnostic.message
                    : diagnostic.propertyPath + ": " + diagnostic.message;
                return failSave(document->sourcePath, document->lastError);
            }
            if (type == VansAssetType::AnimationRig)
            {
                if (!operations.compileAnimationRig)
                    return failSave(document->sourcePath, "Animation Rig skeleton compiler is unavailable");
                if (!operations.compileAnimationRig(root, document->lastError))
                    return failSave(document->sourcePath, document->lastError);
            }
            if (type == VansAssetType::RetargetProfile)
            {
                if (!operations.compileRetargetProfile)
                    return failSave(document->sourcePath, "Retarget Profile compiler is unavailable");
                if (!operations.compileRetargetProfile(document->sourcePath, root, scene, document->lastError))
                    return failSave(document->sourcePath, document->lastError);
            }
            StagedAssetDocument item;
            item.document = &document->sourceDocument;
            if (!document->sourceDocument.StageSave(item.stage, document->lastError))
                return failSave(document->sourcePath, document->lastError);
            transaction.Add({ item.stage.targetPath, item.stage.temporaryPath, item.stage.requireAbsent });
            staged.push_back(std::move(item));
        }

        if (metaDirty)
        {
            StagedAssetDocument item;
            item.document = &document->metaDocument;
            if (!document->metaDocument.StageSave(item.stage, document->lastError))
                return failSave(document->metaPath, document->lastError);
            transaction.Add({ item.stage.targetPath, item.stage.temporaryPath, item.stage.requireAbsent });
            staged.push_back(std::move(item));
        }

        if (sourceDirty || metaDirty || !companionStages.empty()) changed.push_back(document->sourcePath);
    }
    if (transaction.Empty())
    {
        if (commitPreview) commitPreview();
        return result;
    }
    if (!transaction.PreparePublish(error))
    {
        AppendError(result, {}, error);
        if (transaction.NeedsRecovery())
            m_PendingRollback = std::move(publication);
        return result;
    }
    for (const auto& item : staged)
        if (!item.document->ObservePublishedSave(item.stage, error))
            return failSave(item.stage.targetPath, error);
    for (const auto& item : companions)
        if (!item.first->ObservePublishedSave(error))
            return failSave(item.second, error);
    if (scene && !scene->ObservePublishedSave(sceneStage, error))
        return failSave(scene->SourcePath(), error);
    if (!changed.empty())
    {
        const auto path = changed.size() == 1 ? changed.front() : std::filesystem::path{};
        if (!operations.refreshProjectAssets)
            return failSave(path, "Asset refresh operation is unavailable");
        const auto refreshed = operations.refreshProjectAssets(changed);
        if (!refreshed.success)
            return failSave(path, "Asset refresh failed: " + refreshed.message);
        result.previewError = refreshed.previewError;
    }
    transaction.Commit();
    for (const auto& item : staged) item.document->AdoptObservedSave(item.stage);
    for (const auto& item : companions) item.first->AdoptObservedSave();
    if (scene) scene->AdoptObservedSave(sceneStage);
    if (commitPreview) commitPreview();
    if (!result.previewError.empty())
        VANS_LOG_WARN("[AssetSave] Saved files; animation preview refresh failed: " << result.previewError);
    result.wroteFile = true;
    result.savedDocuments = changed.size() + (sceneStage.targetPath.empty() ? 0 : 1);
    return result;
}
}
