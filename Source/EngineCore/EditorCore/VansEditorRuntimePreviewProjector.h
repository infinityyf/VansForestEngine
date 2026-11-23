#pragma once

#include "../AssetCore/Serialization/VansSerializedValue.h"
#include "../AuthoringCore/VansAssetDocumentEditService.h"
#include "../EngineAPILayer/Public/EngineDTOs.h"
#include "VansSceneEditService.h"

#include <filesystem>
#include <string>

namespace Vans
{
class VansSceneDocument;
class VansSceneEditService;
struct SceneEditResult;
namespace EditorAPI { class IRenderEditorAPI; class ISceneInteractionEditorAPI; class IRuntimeSceneEditorAPI; }

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityHierarchyPreviewChange(const VansSerializedValue& entity);
bool RestoreRuntimeChildHierarchy(EditorAPI::ISceneInteractionEditorAPI& api,
    const SceneDocumentSnapshot& snapshot, const std::string& parentGuid);
VansSceneEditPreparer PrepareRuntimeEntityRebuild(EditorAPI::IRenderEditorAPI& render,
    EditorAPI::IRuntimeSceneEditorAPI& runtime, EditorAPI::ISceneInteractionEditorAPI& interaction,
    const VansSceneDocument& document, std::string entityGuid, std::function<void()> recoverScene);
bool RequiresRuntimeEntityRebuild(const VansSerializedValue& before, const VansSerializedValue& after);
SceneEditResult CommitRuntimeEntityPreview(EditorAPI::ISceneInteractionEditorAPI& api,
    VansSceneEditService& edits,VansSceneDocument& document,const VansSerializedValue& entity);

VansPrepareAssetDocumentEdit PrepareMaterialAssetPreview(EditorAPI::IRenderEditorAPI& api);

EditorAPI::RuntimeMaterialPreviewChange BuildRuntimeMaterialPreviewChange(
    const std::filesystem::path& assetPath,
    const VansSerializedValue& assetRoot,
    const std::string& changedPointer = {});

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityPreviewChange(
    const VansSerializedValue& entity);

EditorAPI::RuntimeEntityPreviewChange BuildRuntimeEntityPreviewChangeFromSceneRoot(
    const VansSerializedValue& sceneRoot,
    const std::string& entityGuid);
}
