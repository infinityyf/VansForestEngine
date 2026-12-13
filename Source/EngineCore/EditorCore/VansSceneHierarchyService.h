#pragma once

#include <cstddef>
#include "VansSceneEditService.h"

#include <optional>
#include <string>

namespace Vans
{
	namespace EditorAPI { class IRuntimeSceneEditorAPI; }
	class VansSceneDocument;
	class VansSceneEditService;
	struct VansSerializedValue;

	struct SceneReparentRequest
	{
		std::string childEntityGuid;
		std::optional<VansSceneParentReference> newParent;
		std::optional<std::size_t> siblingIndex;
		ReparentTransformPolicy transformPolicy = ReparentTransformPolicy::KeepWorld;
		std::optional<EditorAPI::RuntimeTransformSnapshot> resolvedLocalTransform;
	};

	struct SceneHierarchyEditResult
	{
		bool success = false;
		bool changed = false;
		std::string message;

		explicit operator bool() const { return success; }
	};

	class VansSceneHierarchyService
	{
	public:
		static SceneEditResult RemoveSubtree(
			const VansSceneDocument& document,
			VansSceneEditService& editService,
			EditorAPI::IRuntimeSceneEditorAPI& runtime,
			const std::string& entityGuid);
		static SceneHierarchyEditResult ValidateReparent(
			const VansSceneDocument& document,
			const SceneReparentRequest& request);
		static SceneHierarchyEditResult Reparent(
			const VansSceneDocument& document,
			VansSceneEditService& editService,
			const SceneReparentRequest& request);
	};
}
