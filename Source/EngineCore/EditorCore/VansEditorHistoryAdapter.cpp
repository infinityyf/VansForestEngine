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
#include "../EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../Util/VansLog.h"

#include <utility>

namespace VansGraphics
{
	Vans::VansEditorHistoryService VansEditorHistoryAdapter::Compose(
		Vans::EditorAPI::IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI,
		Vans::EditorAPI::IPcgEditorAPI& pcgAPI,
		Vans::EditorAPI::IRenderEditorAPI& renderAPI,
		Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI,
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
		const Vans::EditorAPI::EditorCommandHistorySnapshot runtimeHistory =
			runtimeHistoryAPI.GetRuntimeCommandHistory();
		const Vans::EditorAPI::PcgSplineStatus splineEditor =
			pcgAPI.GetPcgSplineStatus();
		const bool splineEditingActive = splineEditor.editable && splineEditor.toolEnabled;
		const Vans::EditorAPI::TerrainEditorSnapshot terrainEditor =
			terrainAPI.GetTerrainEditorSnapshot();
		const bool terrainEditingActive = terrainEditor.available && terrainEditor.editable &&
			terrainEditor.brushEnabled;

		auto applyAssetHistory = [selectedAssetDocument, render = &renderAPI, api = &sceneInteractionAPI](bool redo)
		{
			if (!selectedAssetDocument)
				return false;
			auto& source = selectedAssetDocument->sourceDocument;
			const bool material = Vans::VansAssetDatabase::Classify(selectedAssetDocument->sourcePath) ==
				Vans::VansAssetType::Material;
			const auto before = material ? source.SerializedRootSnapshot() : Vans::VansSerializedValue::Null();
			const auto prepare = material ? Vans::PrepareMaterialAssetPreview(*render) : Vans::VansPrepareAssetDocumentEdit{};
			const auto result = redo ? Vans::VansAssetDocumentEditService::Redo(source, prepare) :
				Vans::VansAssetDocumentEditService::Undo(source, prepare);
			if (!result)
			{
				VANS_LOG_ERROR("[AssetEdit] " << result.message);
				return false;
			}
			if (material && !result.preparing)
			{
				const auto after = source.SerializedRootSnapshot();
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
		auto applySceneRuntimePatchOrReload = [sceneDocument, api = &sceneInteractionAPI,
			reload = std::move(reloadCurrentSceneForEditing)](const Vans::SceneEditResult& result)
		{
			if (!result || result.preparing || result.runtimeChangeApplied)
				return;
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
		history.AddSource(Vans::VansEditorHistorySource::Asset, assetHistory,
			[applyAssetHistory]() { return applyAssetHistory(false); },
			[applyAssetHistory]() { return applyAssetHistory(true); });
		if (terrainEditingActive)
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
