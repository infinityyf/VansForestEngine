#include "VansSceneHierarchyService.h"

#include "../AuthoringCore/VansEditorObjectReference.h"
#include "VansSceneEditService.h"
#include "../AssetCore/Serialization/VansSerializedValue.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../SceneCore/VansSceneParentReference.h"
#include "../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"

#include <string>
#include "../SceneCore/VansSceneObjectGraph.h"
#include <utility>

namespace Vans
{
SceneEditResult VansSceneHierarchyService::RemoveSubtree(
	const VansSceneDocument& document, VansSceneEditService& editService,
	EditorAPI::IRuntimeSceneEditorAPI& runtime, const std::string& entityGuid)
{
	const auto snapshot = document.CreateSnapshot();
	const auto* entities = FindObjectField(snapshot.Root(), "entities");
	VansSerializedValue subtree;
	std::string error;
	if (!entities || !ExtractSceneObjectSubtree(*entities, entityGuid, subtree, error))
		return {false, entities ? std::move(error) : "Scene document has no entities array"};
	std::vector<std::string> guids;
	guids.reserve(subtree.arrayItems.size());
	// 子节点先退役，保持骨骼锚点、Transform 与组件的原生命周期顺序。
	for (auto it = subtree.arrayItems.rbegin(); it != subtree.arrayItems.rend(); ++it)
		guids.push_back(ReadSerializedStringField(*it, "id"));
	auto destroy = [&runtime, guids](const VansSceneDocument&)
	{
		return runtime.DestroyRuntimeSceneEntities(guids);
	};
	auto create = [&runtime, entities = std::move(subtree.arrayItems)](const VansSceneDocument&)
	{
		EditorAPI::RuntimeSceneEntitiesCreateRequest request;
		request.sceneEntities = entities;
		return runtime.CreateRuntimeSceneEntities(request).created;
	};
	SceneEditLifecycleHooks hooks;
	hooks.afterExecute = destroy;
	hooks.afterUndo = std::move(create);
	hooks.afterRedo = std::move(destroy);
	return editService.RemoveEntity(entityGuid, std::move(hooks));
}

SceneHierarchyEditResult VansSceneHierarchyService::ValidateReparent(
	const VansSceneDocument& document,
	const SceneReparentRequest& request)
{
	if (request.childEntityGuid.empty())
		return { false, false, "Child entity id must not be empty" };
	const std::string newParentEntityGuid = request.newParent
		? request.newParent->entityGuid.ToString() : std::string{};
	if (request.newParent && !request.newParent->IsValid())
		return { false, false, "Parent reference is invalid" };
	if (request.childEntityGuid == newParentEntityGuid)
		return { false, false, "An entity cannot be parented to itself" };

	const auto snapshot = document.CreateSnapshot();
	const auto* entities = FindObjectField(snapshot.Root(), "entities");
	std::string error;
	if (!entities || !ValidateSceneObjectReparent(*entities, request.childEntityGuid, newParentEntityGuid, error))
		return {false, false, entities ? error : "Scene document has no entities array"};
	return {true, false, {}};
}

SceneHierarchyEditResult VansSceneHierarchyService::Reparent(
	const VansSceneDocument& document,
	VansSceneEditService& editService,
	const SceneReparentRequest& request)
{
	const auto validation = ValidateReparent(document, request);
	if (!validation) return validation;

	const SceneEditResult editResult = editService.ReparentEntity(
		request.childEntityGuid,
		request.newParent,
		request.transformPolicy,
		request.resolvedLocalTransform);
	if (!editResult)
		return { false, false, editResult.message };

	return { true, true, "Entity reparented" };
}
}
