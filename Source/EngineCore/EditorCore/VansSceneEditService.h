#pragma once

#include "../AssetCore/Serialization/VansSerializedValue.h"
#include "../AuthoringCore/VansAuthoringHistory.h"
#include "../EngineAPILayer/Public/EngineDTOs.h"
#include "../SceneCore/VansSceneParentReference.h"
#include "../AuthoringCore/VansEditorObjectReference.h"
#include "../AuthoringCore/IVansSceneAuthoringHost.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
class VansSceneDocument;
class VansSceneEditCommand;
struct VansOpenAssetDocument;
using SceneStateId = std::uint64_t;

enum class ReparentTransformPolicy : std::uint8_t
{
    KeepWorld,
    KeepLocal,
    Snap
};

struct SceneEditResult
{
    bool success = false;
    std::string message;
    std::string changedEntityGuid;
    EditorAPI::RuntimeParentReference changedParent;
    bool runtimePreviewSupported = false;
    bool runtimeParentPreviewSupported = false;
    bool runtimeChangeApplied = false;
    bool preparing = false;
    bool requiresStructuralProjection = false;
    bool runtimePostProcessPreviewSupported = false;

    explicit operator bool() const { return success; }
};

struct SceneEditLifecycleHooks
{
    std::function<bool(const VansSceneDocument&)> afterExecute;
    std::function<bool(const VansSceneDocument&)> afterUndo;
    std::function<bool(const VansSceneDocument&)> afterRedo;
};

using VansSceneEditPreparer = std::function<VansSceneAuthoringResult(
    const SceneDocumentSnapshot&, VansAuthoringPublication)>;

class VansSceneEditService
{
public:
    explicit VansSceneEditService(VansSceneDocument& document);
    ~VansSceneEditService();

    SceneEditResult ApplyPrefab(std::shared_ptr<VansOpenAssetDocument> asset, VansSerializedValue source, VansSerializedValue authoring);
    SceneEditResult ReplaceRoot(VansSerializedValue root, SceneEditLifecycleHooks hooks = {});
    SceneEditResult Set(const DocumentPropertyPath& path, VansSerializedValue value,
        VansSceneEditPreparer prepare = {});
    bool IsPreparingEdit() const { return static_cast<bool>(m_PreparedEdit); }
    const std::string& PreparedEditError() const { return m_PreparedEditError; }
    SceneEditResult CommitValues(std::vector<VansSceneAuthoringValue> values,
        std::uint64_t expectedState,const VansSceneAuthoringCommit& commit);
    SceneEditResult SetAndAssignObjectReference(
        const DocumentPropertyPath& path,
        VansSerializedValue value,
        const ObjectReferenceAssignment& assignment,
        VansSceneEditPreparer prepare = {});
    SceneEditResult AssignObjectReference(const ObjectReferenceAssignment& assignment);
    SceneEditResult ReparentEntity(
        const std::string& childEntityGuid,
        std::optional<VansSceneParentReference> newParent,
        ReparentTransformPolicy transformPolicy,
        std::optional<EditorAPI::RuntimeTransformSnapshot> resolvedLocalTransform = std::nullopt);
    SceneEditResult SetEntityTransform(
        const std::string& entityGuid,
        const EditorAPI::RuntimeTransformSnapshot& transform);
    SceneEditResult AppendEntities(std::vector<VansSerializedValue> entities,
        SceneEditLifecycleHooks hooks = {});
    SceneEditResult Remove(const DocumentPropertyPath& path, SceneEditLifecycleHooks hooks = {});
    SceneEditResult RemoveEntity(const std::string& entityGuid,
        const std::vector<EditorAPI::RuntimeTransformSnapshot>& promotedChildren,
        SceneEditLifecycleHooks hooks = {});
    SceneEditResult Undo();
    SceneEditResult Redo();
    void ClearHistory();
    void SetPrefabPreviewRefresh(std::function<bool()> callback) { m_PrefabPreviewRefresh = std::move(callback); }
    void SetRenderStructurePreparer(VansSceneEditPreparer prepare) { m_RenderStructurePreparer = std::move(prepare); }
    bool CanUndo() const;
    bool CanRedo() const;
	VansAuthoringHistorySnapshot HistorySnapshot() const;

private:
    enum class EditDirection { Execute, Undo, Redo };
    struct PreparedEdit;
    SceneEditResult ExecuteStructure(std::unique_ptr<VansSceneEditCommand> command, bool affectsRenderResources);
    SceneEditResult PrepareEdit(EditDirection direction, std::unique_ptr<VansSceneEditCommand> command = {});
    void PublishPreparedEdit(PreparedEdit& edit);

	struct HistoryEntry
	{
		std::unique_ptr<VansSceneEditCommand> command;
		VansHistorySequence sequence = 0;
	};
	void DiscardStaleRedo() const;
    SceneEditResult Execute(std::unique_ptr<VansSceneEditCommand> command,
        const VansSceneAuthoringCommit& commit={});
    SceneEditResult Set(const std::string& propertyPointer, VansSerializedValue value);
    SceneEditResult Remove(const std::string& propertyPointer, SceneEditLifecycleHooks hooks = {});

    VansSceneDocument& m_Document;
    std::shared_ptr<PreparedEdit> m_PreparedEdit;
    std::string m_PreparedEditError;
    std::function<bool()> m_PrefabPreviewRefresh;
    VansSceneEditPreparer m_RenderStructurePreparer;
    std::vector<HistoryEntry> m_Undo;
    mutable std::vector<HistoryEntry> m_Redo;
	mutable VansHistorySequence m_RedoRevision = 0;
};
}
