#include "VansSceneAssetPlacementService.h"

#include "VansSceneEditService.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

#include <utility>
#include <vector>

namespace VansGraphics
{
VansSceneAssetPlacementService::Result VansSceneAssetPlacementService::PlaceModelAsset(
    Vans::EditorAPI::IRuntimeSceneEditorAPI& editorAPI,
    Vans::VansSceneEditService& editService,
    const std::string& assetGuid,
    const Vans::EditorAPI::Vec3& worldPosition)
{
    Vans::EditorAPI::ModelAssetPlacementRequest request;
    request.assetGuid = assetGuid;
    request.worldPosition = worldPosition;

    const Vans::EditorAPI::ModelAssetPlacementPayload payload =
        editorAPI.PrepareModelAssetPlacement(request);
    if (!payload.prepared)
        return { false, payload.message, {} };

    std::vector<Vans::VansSerializedValue> entities;
    entities.reserve(payload.sceneEntities.size());
    for (const Vans::VansSerializedValue& entityValue : payload.sceneEntities)
    {
        Vans::VansSerializedValue entity = entityValue;
        if (entity.kind != Vans::VansSerializedValue::Kind::Object)
            return { false, "Prepared model placement payload contains invalid scene entity", {} };
        entities.push_back(std::move(entity));
    }

    const bool expectsRuntimeAppend =
        !payload.runtimeEntityGuid.empty() && !payload.sceneEntities.empty();
    Vans::SceneEditLifecycleHooks hooks;
    if (expectsRuntimeAppend)
    {
        std::vector<Vans::VansSerializedValue> runtimeSceneEntities =
            payload.sceneEntities;
        std::vector<std::string> entityGuids;
        entityGuids.reserve(runtimeSceneEntities.size());
        for (auto it = runtimeSceneEntities.rbegin(); it != runtimeSceneEntities.rend(); ++it)
            entityGuids.push_back(Vans::ReadSerializedStringField(*it, "id"));
        auto createRuntimeEntities =
            [&editorAPI, runtimeSceneEntities](const Vans::VansSceneDocument&)
            {
                Vans::EditorAPI::RuntimeSceneEntitiesCreateRequest createRequest;
                createRequest.sceneEntities = runtimeSceneEntities;
                return editorAPI.CreateRuntimeSceneEntities(createRequest).created;
            };
        hooks.afterExecute = createRuntimeEntities;
        hooks.afterUndo = [&editorAPI, entityGuids = std::move(entityGuids)](const Vans::VansSceneDocument&)
        {
            return editorAPI.DestroyRuntimeSceneEntities(entityGuids);
        };
        hooks.afterRedo = createRuntimeEntities;
    }

    const Vans::SceneEditResult result =
        editService.AppendEntities(std::move(entities), std::move(hooks));
    if (!result)
        return { false, result.message, {} };
    if (expectsRuntimeAppend && !result.preparing && !result.runtimeChangeApplied)
        return { false, "Runtime model entity creation failed", {} };
    return { true, {}, payload.runtimeEntityGuid };
}
}
