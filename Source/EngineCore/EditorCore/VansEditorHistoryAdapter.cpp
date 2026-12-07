#include "VansEditorHistoryAdapter.h"

#include "VansEditorRuntimePreviewProjector.h"
#include "VansSceneEditService.h"
#include "../AuthoringCore/VansAssetDocumentEditService.h"
#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineAPILayer/Public/IPcgEditorAPI.h"
#include "../EngineAPILayer/Public/IRuntimeCommandHistoryEditorAPI.h"
#include "../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../EngineAPILayer/Public/ISceneSettingsEditorAPI.h"
#include "../EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../Util/VansLog.h"

#include <filesystem>
#include <utility>

namespace VansGraphics
{
	Vans::VansEditorHistoryService VansEditorHistoryAdapter::Compose(
		Vans::EditorAPI::IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI,
		Vans::EditorAPI::IPcgEditorAPI& pcgAPI,
		Vans::EditorAPI::IRenderEditorAPI& renderAPI,
		Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI,
        Vans::EditorAPI::ISceneSettingsEditorAPI& sceneSettingsAPI,
		Vans::EditorAPI::ITerrainEditorAPI& terrainAPI,
		Vans::VansSceneDocument* sceneDocument,
		Vans::VansSceneEditService* sceneEdits,
		std::shared_ptr<Vans::VansOpenAssetDocument> selectedAssetDocument,
		std::function<void()> reloadCurrentSceneForEditing)
	{
		const Vans::VansAuthoringHistorySnapshot sceneHistory = sceneEdits
			? sceneEdits->HistorySnapshot()
			: Vans::VansAuthoringHistorySnapshot{};
		const Vans::VansAuthoringHistorySnapshot assetHistory = selectedAssetDocument
			? Vans::VansAssetDocumentEditService::HistorySnapshot(
				selectedAssetDocument->sourceDocument)
			: Vans::VansAuthoringHistorySnapshot{};
		const Vans::VansAuthoringHistorySnapshot assetMetaHistory = selectedAssetDocument
			? Vans::VansAssetDocumentEditService::HistorySnapshot(
				selectedAssetDocument->metaDocument)
			: Vans::VansAuthoringHistorySnapshot{};
		const Vans::EditorAPI::EditorCommandHistorySnapshot runtimeHistory =
			runtimeHistoryAPI.GetRuntimeCommandHistory();
		const Vans::EditorAPI::PcgSplineStatus splineEditor =
			pcgAPI.GetPcgSplineStatus();
		const bool splineEditingActive = splineEditor.editable && splineEditor.toolEnabled;
		const Vans::EditorAPI::TerrainEditorSnapshot terrainEditor =
			terrainAPI.GetTerrainEditorSnapshot();
		const bool terrainEditingActive = terrainEditor.available && terrainEditor.editable &&
			terrainEditor.brushEnabled;
		const bool selectedSceneTerrain = terrainEditor.available && terrainEditor.editable &&
			selectedAssetDocument &&
			selectedAssetDocument->sourcePath == std::filesystem::path(terrainEditor.sourcePath).lexically_normal();

		auto applyAssetHistory = [selectedAssetDocument, render = &renderAPI, api = &sceneInteractionAPI](
			bool redo, bool metadata)
		{
			if (!selectedAssetDocument)
				return false;
			auto& document = metadata ? selectedAssetDocument->metaDocument : selectedAssetDocument->sourceDocument;
			const bool material = !metadata && Vans::VansAssetDatabase::Classify(selectedAssetDocument->sourcePath) ==
				Vans::VansAssetType::Material;
			const auto before = material ? document.SerializedRootSnapshot() : Vans::VansSerializedValue::Null();
			const auto prepare = material ? Vans::PrepareMaterialAssetPreview(*render) : Vans::VansPrepareAssetDocumentEdit{};
			const auto result = redo ? Vans::VansAssetDocumentEditService::Redo(document, prepare) :
				Vans::VansAssetDocumentEditService::Undo(document, prepare);
			if (!result)
			{
				VANS_LOG_ERROR("[AssetEdit] " << result.message);
				return false;
			}
			if (material && !result.preparing)
			{
				const auto after = document.SerializedRootSnapshot();
				auto change = Vans::BuildRuntimeMaterialPreviewChange(selectedAssetDocument->sourcePath, after);
				const auto unchanged = [&](const char* key)
				{
					const auto* from = Vans::FindObjectField(before, key);
					const auto* to = Vans::FindObjectField(after, key);
					return (!from && !to) || (from && to && Vans::SerializedValuesEqual(*from, *to));
				};
				if (unchanged("textures") && unchanged("customTextures"))
					change.textures.clear();
				api->ApplyRuntimeMaterialPreviewChange(change);
			}
			return true;
		};
		auto applySceneRuntimePatchOrReload = [sceneDocument, api = &sceneInteractionAPI, settings = &sceneSettingsAPI,
			reload = std::move(reloadCurrentSceneForEditing)](const Vans::SceneEditResult& result)
		{
			if (!result || result.preparing || result.runtimeChangeApplied)
				return;
            if(result.runtimePostProcessPreviewSupported && settings->RefreshPostProcessPreviewFromDocument())return;
			if (result.runtimeParentPreviewSupported)
			{
				Vans::EditorAPI::RuntimeEntityPreviewChange previewChange = sceneDocument
					? Vans::BuildRuntimeEntityPreviewChangeFromSceneRoot(
						sceneDocument->SerializedRootSnapshot(), result.changedEntityGuid)
					: Vans::EditorAPI::RuntimeEntityPreviewChange{};
				previewChange.parentEdits.push_back({
					result.changedEntityGuid,
					result.changedParent,
					Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepLocal });
				if (api->ApplyRuntimeEntityPreviewChange(previewChange))
					return;
			}
			if (result.runtimePreviewSupported && sceneDocument)
			{
				const Vans::EditorAPI::RuntimeEntityPreviewChange previewChange =
					Vans::BuildRuntimeEntityPreviewChangeFromSceneRoot(
						sceneDocument->SerializedRootSnapshot(), result.changedEntityGuid);
				if (!previewChange.Empty() &&
					api->ApplyRuntimeEntityPreviewChange(previewChange))
				{
					return;
				}
			}
			if (reload)
				reload();
		};

		Vans::VansEditorHistoryService history;
		history.AddSource(Vans::VansEditorHistorySource::Runtime,
			{ runtimeHistory.undoSequence, runtimeHistory.redoSequence },
			[api = &runtimeHistoryAPI]() { api->Undo(); return true; },
			[api = &runtimeHistoryAPI]() { api->Redo(); return true; });
		history.AddSource(Vans::VansEditorHistorySource::Scene, sceneHistory,
			[sceneEdits, applySceneRuntimePatchOrReload]()
			{
				if (!sceneEdits) return false;
				const auto result = sceneEdits->Undo();
				applySceneRuntimePatchOrReload(result);
				return static_cast<bool>(result);
			},
			[sceneEdits, applySceneRuntimePatchOrReload]()
			{
				if (!sceneEdits) return false;
				const auto result = sceneEdits->Redo();
				applySceneRuntimePatchOrReload(result);
				return static_cast<bool>(result);
			});
		if (!selectedSceneTerrain)
			history.AddSource(Vans::VansEditorHistorySource::Asset, assetHistory,
				[applyAssetHistory]() { return applyAssetHistory(false, false); },
				[applyAssetHistory]() { return applyAssetHistory(true, false); });
		history.AddSource(Vans::VansEditorHistorySource::Asset, assetMetaHistory,
			[applyAssetHistory]() { return applyAssetHistory(false, true); },
			[applyAssetHistory]() { return applyAssetHistory(true, true); });
		if (terrainEditingActive || selectedSceneTerrain)
		{
			history.AddSource(Vans::VansEditorHistorySource::Terrain,
				{ terrainEditor.undoSequence, terrainEditor.redoSequence },
				[api = &terrainAPI]()
				{
					const auto result = api->UndoTerrainEdit();
					if (!result.success) VANS_LOG_ERROR("[TerrainEdit] " << result.message);
					return result.success;
				},
				[api = &terrainAPI]()
				{
					const auto result = api->RedoTerrainEdit();
					if (!result.success) VANS_LOG_ERROR("[TerrainEdit] " << result.message);
					return result.success;
				});
		}
		if (splineEditingActive)
		{
			history.AddSource(Vans::VansEditorHistorySource::PcgSpline,
				{ splineEditor.undoSequence, splineEditor.redoSequence },
				[api = &pcgAPI]()
				{
					Vans::EditorAPI::PcgSplineCommandRequest request;
					request.command = Vans::EditorAPI::PcgSplineCommand::Undo;
					return api->ExecutePcgSplineCommand(request).success;
				},
				[api = &pcgAPI]()
				{
					Vans::EditorAPI::PcgSplineCommandRequest request;
					request.command = Vans::EditorAPI::PcgSplineCommand::Redo;
					return api->ExecutePcgSplineCommand(request).success;
				});
		}
		return history;
	}
}
