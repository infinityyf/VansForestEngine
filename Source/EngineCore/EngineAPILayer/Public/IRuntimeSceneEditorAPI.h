#pragma once

#include "EngineDTOs.h"
#include "../../SceneCore/VansSceneRuntimeSnapshot.h"

namespace Vans::EditorAPI
{
	struct RuntimeSceneLoadRequest
	{
		VansSceneRuntimeSnapshot document;
		RuntimeSceneLoadMode mode = RuntimeSceneLoadMode::Editor;
        bool playTransition = false;
	};

	class IRuntimeSceneEditorAPI
	{
	public:
		virtual ~IRuntimeSceneEditorAPI() = default;
		virtual RuntimeSceneEntitiesCreateResult CreateRuntimeSceneEntities(
			const RuntimeSceneEntitiesCreateRequest& request) = 0;
		virtual ModelAssetPlacementPayload PrepareModelAssetPlacement(
			const ModelAssetPlacementRequest& request) = 0;
		virtual RuntimeEntityDestroyResult DestroyRuntimeEntity(
			const RuntimeEntityDestroyRequest& request) = 0;
		virtual bool DestroyRuntimeSceneEntities(const std::vector<std::string>& entityGuids) = 0;
		virtual RuntimeEntityReparentResult ReparentRuntimeEntity(
			const RuntimeEntityReparentRequest& request) = 0;
		virtual bool IsRuntimeSceneReady() const = 0;
		virtual bool IsRuntimeSceneSwitching() const = 0;
		virtual RuntimeSceneLoadResult LoadRuntimeScene(
			const RuntimeSceneLoadRequest& request) = 0;
		virtual void UnloadRuntimeScene() = 0;
		virtual void UnloadRuntimeProjectResources() = 0;
        virtual std::string PendingPlaySceneName() const = 0;
        virtual void FinishPlaySceneRequest(bool loaded) = 0;
	};
}
