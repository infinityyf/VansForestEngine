#include "VansSceneEditService.h"
#include "../AuthoringCore/VansAssetDocumentRegistry.h"

#include "VansSceneObjectReferenceResolver.h"
#include "VansEditorRuntimePreviewProjector.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../SceneCore/VansSceneParentReference.h"
#include "../SceneCore/VansSceneObjectGraph.h"

#include <cstddef>
#include <algorithm>
#include <exception>
#include <stdexcept>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>

namespace Vans
{
class VansSceneEditCommand
{
    friend class VansSceneEditService;

public:
    virtual ~VansSceneEditCommand() = default;

private:
    std::shared_ptr<const VansSerializedValue> authoringBefore, authoringAfter;
    SceneEditResult propertyPreview;
    SceneStateId authoringBeforeState = 0, authoringAfterState = 0;
    bool usesPrefabHistory = false;
    VansSceneEditPreparer prepare;
    void CapturePrefabHistory(const SceneDocumentSnapshot& before, const SceneDocumentSnapshot& after,
        const SceneEditResult& result);
protected:
    bool managesPrefabHistory = false;
    bool StagesRuntimeStructure() const { return static_cast<bool>(prepare); }
private:
    virtual SceneEditResult Execute(VansSceneDocument& document) = 0;
    virtual SceneEditResult Undo(VansSceneDocument& document) = 0;
    virtual SceneEditResult Redo(VansSceneDocument& document) = 0;
    virtual const SceneEditLifecycleHooks* RuntimeStructureHooks() const { return nullptr; }
};

void VansSceneEditCommand::CapturePrefabHistory(const SceneDocumentSnapshot& before,
    const SceneDocumentSnapshot& after, const SceneEditResult& result)
{
    if (managesPrefabHistory)
        return;
    const auto* beforeInstances = FindObjectField(*before.authoringRoot, "prefabInstances");
    const auto* afterInstances = FindObjectField(*after.authoringRoot, "prefabInstances");
    if ((!beforeInstances && !afterInstances) ||
        (beforeInstances && afterInstances && SerializedValuesEqual(*beforeInstances, *afterInstances)))
        return;
    usesPrefabHistory = true;
    if (result.runtimePreviewSupported && !result.runtimeParentPreviewSupported)
        propertyPreview = result;
    authoringBefore = before.authoringRoot;
    authoringAfter = after.authoringRoot;
    authoringBeforeState = before.stateId;
    authoringAfterState = after.stateId;
}

class VansApplyPrefabCommand final : public VansSceneEditCommand
{
public:
    VansApplyPrefabCommand(std::shared_ptr<VansOpenAssetDocument> asset, VansSerializedValue source,
        VansSerializedValue authoring, std::function<bool()> refresh)
        : m_Asset(std::move(asset)), m_SourceAfter(std::move(source)), m_SceneAfter(std::move(authoring)), m_Refresh(std::move(refresh))
    { managesPrefabHistory = true; }
private:
    SceneEditResult Switch(VansSceneDocument& document, bool forward)
    {
        auto& source = m_Asset->sourceDocument;
        const auto expected = forward ? m_SourceBeforeState : m_SourceAfterState;
        if (source.CurrentStateId() != expected) return {false, "Prefab has newer edits; undo those edits before this Apply"};
        const auto oldSource = source.SerializedRootSnapshot();
        const auto oldScene = document.AuthoringRootSnapshot();
        const auto oldSceneState = document.CurrentStateId();
        try
        {
            source.RestoreEditedSerializedRoot(forward ? m_SourceAfter : m_SourceBefore,
                forward ? m_SourceAfterState : m_SourceBeforeState);
            if (const auto error = VansAssetDocumentRegistry::Get().PublishWorkingCopy(source); !error.empty())
                throw std::runtime_error(error);
            document.RestoreAuthoringRoot(forward ? m_SceneAfter : m_SceneBefore,
                forward ? m_SceneAfterState : m_SceneBeforeState);
            if (m_Refresh && !m_Refresh()) throw std::runtime_error("Prefab preview failed");
            SceneEditResult result{true, {}}; result.runtimeChangeApplied = static_cast<bool>(m_Refresh); return result;
        }
        catch (const std::exception& e)
        {
            source.RestoreEditedSerializedRoot(oldSource, expected);
            VansAssetDocumentRegistry::Get().PublishWorkingCopy(source);
            document.RestoreAuthoringRoot(oldScene, oldSceneState);
            if (m_Refresh) m_Refresh();
            return {false, e.what()};
        }
    }
    SceneEditResult Execute(VansSceneDocument& document) override
    {
        m_SourceBefore = m_Asset->sourceDocument.SerializedRootSnapshot();
        m_SourceBeforeState = m_Asset->sourceDocument.CurrentStateId();
        m_SourceAfterState = m_Asset->sourceDocument.AllocateStateId();
        m_SceneBefore = document.AuthoringRootSnapshot(); m_SceneBeforeState = document.CurrentStateId();
        m_SceneAfterState = document.AllocateStateId();
        return Switch(document, true);
    }
    SceneEditResult Undo(VansSceneDocument& document) override { return Switch(document, false); }
    SceneEditResult Redo(VansSceneDocument& document) override { return Switch(document, true); }
    std::shared_ptr<VansOpenAssetDocument> m_Asset;
    VansSerializedValue m_SourceBefore, m_SourceAfter, m_SceneBefore, m_SceneAfter;
    SceneStateId m_SceneBeforeState = 0, m_SceneAfterState = 0;
    VansAssetDocumentStateId m_SourceBeforeState = 0, m_SourceAfterState = 0;
    std::function<bool()> m_Refresh;
};

SceneEditResult VansSceneEditService::ApplyPrefab(std::shared_ptr<VansOpenAssetDocument> asset,
    VansSerializedValue source, VansSerializedValue authoring)
{
    return Execute(std::make_unique<VansApplyPrefabCommand>(std::move(asset), std::move(source), std::move(authoring), m_PrefabPreviewRefresh));
}

class VansReplaceSceneRootCommand final : public VansSceneEditCommand
{
public:
    VansReplaceSceneRootCommand(VansSerializedValue root, SceneEditLifecycleHooks hooks)
        : m_After(std::move(root)), m_Hooks(std::move(hooks)) {managesPrefabHistory=true;}
private:
    SceneEditResult Execute(VansSceneDocument& d) override
    {
        m_Before = d.AuthoringRootSnapshot(); m_BeforeState = d.CurrentStateId();
        m_AfterState = d.ApplyEditedSerializedRoot(m_After);
        m_After=d.AuthoringRootSnapshot();
        if (!StagesRuntimeStructure() && m_Hooks.afterExecute && !m_Hooks.afterExecute(d))
        { d.RestoreAuthoringRoot(m_Before, m_BeforeState); if (m_Hooks.afterUndo) m_Hooks.afterUndo(d); return {false, "Scene preview failed"}; }
        SceneEditResult result{true, {}}; result.runtimeChangeApplied = !StagesRuntimeStructure() && static_cast<bool>(m_Hooks.afterExecute); return result;
    }
    SceneEditResult Undo(VansSceneDocument& d) override
    {
        d.RestoreAuthoringRoot(m_Before, m_BeforeState);
        if (!StagesRuntimeStructure() && m_Hooks.afterUndo && !m_Hooks.afterUndo(d))
        { d.RestoreAuthoringRoot(m_After, m_AfterState); if (m_Hooks.afterRedo) m_Hooks.afterRedo(d); return {false, "Scene undo preview failed"}; }
        SceneEditResult result{true, {}}; result.runtimeChangeApplied = !StagesRuntimeStructure() && static_cast<bool>(m_Hooks.afterUndo); return result;
    }
    SceneEditResult Redo(VansSceneDocument& d) override
    {
        d.RestoreAuthoringRoot(m_After, m_AfterState);
        if (!StagesRuntimeStructure() && m_Hooks.afterRedo && !m_Hooks.afterRedo(d))
        { d.RestoreAuthoringRoot(m_Before, m_BeforeState); if (m_Hooks.afterUndo) m_Hooks.afterUndo(d); return {false, "Scene redo preview failed"}; }
        SceneEditResult result{true, {}}; result.runtimeChangeApplied = !StagesRuntimeStructure() && static_cast<bool>(m_Hooks.afterRedo); return result;
    }
    const SceneEditLifecycleHooks* RuntimeStructureHooks() const override { return &m_Hooks; }
    VansSerializedValue m_Before, m_After;
    SceneStateId m_BeforeState = 0, m_AfterState = 0;
    SceneEditLifecycleHooks m_Hooks;
};

SceneEditResult VansSceneEditService::ReplaceRoot(VansSerializedValue root, SceneEditLifecycleHooks hooks)
{
    return Execute(std::make_unique<VansReplaceSceneRootCommand>(std::move(root), std::move(hooks)));
}

class VansSetScenePropertyCommand final : public VansSceneEditCommand
{
public:
    VansSetScenePropertyCommand(std::string propertyPointer, VansSerializedValue value);

private:
    SceneEditResult Execute(VansSceneDocument& document) override;
    SceneEditResult Undo(VansSceneDocument& document) override;
    SceneEditResult Redo(VansSceneDocument& document) override;

    std::string m_PropertyPointer;
    VansSerializedValue m_NewValue;
    VansSerializedValue m_OldValue;
    bool m_HadOldValue = false;
    SceneStateId m_BeforeState = 0;
    SceneStateId m_AfterState = 0;
};

class VansRemoveScenePropertyCommand final : public VansSceneEditCommand
{
public:
    explicit VansRemoveScenePropertyCommand(std::string propertyPointer,
        SceneEditLifecycleHooks hooks = {});

private:
    SceneEditResult Execute(VansSceneDocument& document) override;
    SceneEditResult Undo(VansSceneDocument& document) override;
    SceneEditResult Redo(VansSceneDocument& document) override;

    std::string m_PropertyPointer;
    VansSerializedValue m_OldValue;
    bool m_ArrayElement = false;
    std::string m_ChangedEntityGuid;
    SceneEditLifecycleHooks m_Hooks;
    SceneStateId m_BeforeState = 0;
    SceneStateId m_AfterState = 0;
};

class VansAppendSceneEntitiesCommand final : public VansSceneEditCommand
{
public:
    explicit VansAppendSceneEntitiesCommand(std::vector<VansSerializedValue> entities,
        SceneEditLifecycleHooks hooks = {});

private:
    SceneEditResult Execute(VansSceneDocument& document) override;
    SceneEditResult Undo(VansSceneDocument& document) override;
    SceneEditResult Redo(VansSceneDocument& document) override;

    const SceneEditLifecycleHooks* RuntimeStructureHooks() const override { return &m_Hooks; }
    std::vector<VansSerializedValue> m_Entities;
    SceneEditLifecycleHooks m_Hooks;
    std::size_t m_InsertIndex = 0;
    SceneStateId m_BeforeState = 0;
    SceneStateId m_AfterState = 0;
};

class VansReparentSceneEntityCommand final : public VansSceneEditCommand
{
public:
    VansReparentSceneEntityCommand(
        std::string childEntityGuid,
        std::optional<VansSceneParentReference> newParent,
        ReparentTransformPolicy transformPolicy,
        std::optional<EditorAPI::RuntimeTransformSnapshot> resolvedLocalTransform);

private:
    SceneEditResult Execute(VansSceneDocument& document) override;
    SceneEditResult Undo(VansSceneDocument& document) override;
    SceneEditResult Redo(VansSceneDocument& document) override;

    std::string m_ChildEntityGuid;
    std::optional<VansSceneParentReference> m_NewParent;
    std::optional<VansSceneParentReference> m_OldParent;
    ReparentTransformPolicy m_TransformPolicy = ReparentTransformPolicy::KeepWorld;
    std::optional<EditorAPI::RuntimeTransformSnapshot> m_ResolvedLocalTransform;
    VansSerializedValue m_BeforeRoot;
    VansSerializedValue m_AfterRoot;
    SceneStateId m_BeforeState = 0;
    SceneStateId m_AfterState = 0;
};

class VansSetSceneEntityTransformCommand final : public VansSceneEditCommand
{
public:
    VansSetSceneEntityTransformCommand(
        std::string entityGuid,
        EditorAPI::RuntimeTransformSnapshot transform);

private:
    SceneEditResult Execute(VansSceneDocument& document) override;
    SceneEditResult Undo(VansSceneDocument& document) override;
    SceneEditResult Redo(VansSceneDocument& document) override;

    std::string m_EntityGuid;
    EditorAPI::RuntimeTransformSnapshot m_Transform;
    VansSerializedValue m_BeforeRoot;
    VansSerializedValue m_AfterRoot;
    SceneStateId m_BeforeState = 0;
    SceneStateId m_AfterState = 0;
};

namespace
{
struct EntityHierarchyRecord
{
    std::size_t index = 0;
    std::string parent;
    std::optional<VansSceneParentReference> parentReference;
};

bool TryRead(
    const VansSerializedValue& root,
    const std::string& pointer,
    VansSerializedValue& value)
{
    const VansSerializedValue* found = FindSerializedPointer(root, pointer);
    if (!found)
        return false;
    value = *found;
    return true;
}

std::string TryReadEntityGuidForPointer(
    const VansSerializedValue& root,
    const std::string& pointer)
{
    const std::vector<std::string> tokens = SplitSerializedPointer(pointer);
    if (tokens.size() < 2 || tokens[0] != "entities")
        return {};
    std::size_t entityIndex = 0;
    try
    {
        entityIndex = static_cast<std::size_t>(std::stoull(tokens[1]));
    }
    catch (...)
    {
        return {};
    }

    const VansSerializedValue* entities = FindObjectField(root, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array ||
        entityIndex >= entities->arrayItems.size())
    {
        return {};
    }
    return ReadSerializedStringField(entities->arrayItems[entityIndex], "id");
}

SceneEditResult RuntimePreviewEditResult(
    std::string entityGuid,
    std::string message = {})
{
    SceneEditResult result{ true, std::move(message) };
    result.changedEntityGuid = std::move(entityGuid);
    result.runtimePreviewSupported = !result.changedEntityGuid.empty();
    return result;
}

SceneEditResult RuntimePropertyPreviewResult(const VansSceneDocument& document,
    const VansSerializedValue& candidate, const std::string& entityGuid, const std::string& propertyPointer)
{
    auto result = RuntimePreviewEditResult(entityGuid);
    if(propertyPointer=="/settings/postProcess" || propertyPointer.rfind("/settings/postProcess/",0)==0)
    {result.runtimePostProcessPreviewSupported=true;return result;}
    const auto snapshot = document.CreateSnapshot();
    const auto find = [&](const VansSerializedValue& root) -> const VansSerializedValue*
    {
        const auto* entities = FindObjectField(root, "entities");
        if (entities) for (const auto& entity : entities->arrayItems)
            if (ReadSerializedStringField(entity, "id") == entityGuid) return &entity;
        return nullptr;
    };
    const auto* before = find(snapshot.Root());
    const auto* after = find(candidate);
    result.runtimePreviewSupported = before && after && !RequiresRuntimeEntityRebuild(*before, *after);
    return result;
}

SceneEditResult RuntimeParentPreviewEditResult(
    std::string entityGuid,
    const std::optional<VansSceneParentReference>& parent,
    std::string message = {})
{
    SceneEditResult result{ true, std::move(message) };
    result.changedEntityGuid = std::move(entityGuid);
    if (parent)
    {
        result.changedParent.entityGuid = parent->entityGuid.ToString();
        if (parent->IsEntity())
            result.changedParent.kind = EditorAPI::RuntimeParentKind::Entity;
        else
        {
            result.changedParent.kind = parent->kind == VansSceneParentKind::Bone
                ? EditorAPI::RuntimeParentKind::Bone : EditorAPI::RuntimeParentKind::Socket;
            result.changedParent.animationComponentGuid = parent->animationComponentGuid.ToString();
            result.changedParent.anchorGuid = parent->anchorGuid.ToString();
            result.changedParent.poseCheckpoint = parent->poseCheckpoint;
        }
    }
    result.runtimeParentPreviewSupported = !result.changedEntityGuid.empty();
    result.runtimePreviewSupported = result.runtimeParentPreviewSupported;
    return result;
}

SceneEditResult RemoveAt(VansSerializedValue& root, const std::string& pointer)
{
    std::string error;
    if (EraseSerializedPointer(root, pointer, &error))
        return { true, {} };
    return { false, error.empty() ? "Scene property does not exist" : error };
}

SceneEditResult WriteAt(
    VansSerializedValue& root,
    const std::string& pointer,
    VansSerializedValue value)
{
    std::string error;
    if (SetSerializedPointer(root, pointer, std::move(value), &error))
        return { true, {} };
    return { false, error };
}

bool TryBuildEntityHierarchy(
    const VansSerializedValue& root,
    std::unordered_map<std::string, EntityHierarchyRecord>& outEntities,
    std::string& error)
{
    const VansSerializedValue* entities = FindObjectField(root, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
    {
        error = "Scene document has no entities array";
        return false;
    }

    for (std::size_t index = 0; index < entities->arrayItems.size(); ++index)
    {
        const VansSerializedValue& entity = entities->arrayItems[index];
        if (entity.kind != VansSerializedValue::Kind::Object)
        {
            error = "Scene entity is not an object";
            return false;
        }

        const std::string entityId = ReadSerializedStringField(entity, "id");
        if (entityId.empty())
        {
            error = "Scene entity is missing an id";
            return false;
        }

        const VansSerializedValue* parentField = FindObjectField(entity, "parent");
        EntityHierarchyRecord record;
        record.index = index;
		if (parentField && !parentField->IsNull())
		{
			VansSceneParentReference parent;
			std::string parentError;
			if (!TryReadSceneParentReference(*parentField, parent, parentError))
			{
				error = parentError;
				return false;
			}
			record.parent = parent.entityGuid.ToString();
			record.parentReference = std::move(parent);
		}
        outEntities[entityId] = std::move(record);
    }

    return true;
}

VansSerializedValue TransformVec3(float x, float y, float z)
{
    return VansSerializedValue::Array({
        VansSerializedValue::Float(x),
        VansSerializedValue::Float(y),
        VansSerializedValue::Float(z)
    });
}

VansSerializedValue TransformQuat(const glm::quat& value)
{
    return VansSerializedValue::Array({
        VansSerializedValue::Float(value.x),
        VansSerializedValue::Float(value.y),
        VansSerializedValue::Float(value.z),
        VansSerializedValue::Float(value.w)
    });
}

SceneEditResult ApplyEntityTransform(
    VansSerializedValue& root,
    const std::string& entityGuid,
    const EditorAPI::RuntimeTransformSnapshot& transform);

SceneEditResult ApplyEntityParent(
    VansSerializedValue& root,
    const std::string& childEntityGuid,
    const std::optional<VansSceneParentReference>& newParent,
    const std::optional<EditorAPI::RuntimeTransformSnapshot>& resolvedLocalTransform)
{
	const std::string newParentEntityGuid = newParent
		? newParent->entityGuid.ToString() : std::string{};
    if (childEntityGuid.empty())
        return { false, "Child entity id must not be empty" };
    if (childEntityGuid == newParentEntityGuid)
        return { false, "An entity cannot be parented to itself" };

    std::unordered_map<std::string, EntityHierarchyRecord> entitiesById;
    std::string error;
    if (!TryBuildEntityHierarchy(root, entitiesById, error))
        return { false, error };

    const auto child = entitiesById.find(childEntityGuid);
    if (child == entitiesById.end())
        return { false, "Child entity does not exist" };
    if (!newParentEntityGuid.empty() && entitiesById.find(newParentEntityGuid) == entitiesById.end())
        return { false, "Parent entity does not exist" };
    const auto* graph = FindObjectField(root, "entities");
    if (!ValidateSceneObjectReparent(*graph, childEntityGuid, newParentEntityGuid, error))
        return {false, error};
    VansSerializedValue* entities = FindObjectField(root, "entities");
    VansSerializedValue& childEntity = entities->arrayItems[child->second.index];
	const VansSerializedValue* currentParent = FindObjectField(childEntity, "parent");
	const VansSerializedValue nextParent = newParent
		? WriteSceneParentReference(*newParent) : VansSerializedValue::Null();
	if (currentParent && SerializedValuesEqual(*currentParent, nextParent)
		&& !resolvedLocalTransform)
		return { false, "Scene entity parent is unchanged" };
    SetSerializedObjectField(
        childEntity,
        "parent",
		nextParent);
	if (resolvedLocalTransform)
	{
		EditorAPI::RuntimeTransformSnapshot local = *resolvedLocalTransform;
		local.space = EditorAPI::RuntimeTransformSpace::Local;
		if (SceneEditResult transformResult = ApplyEntityTransform(root, childEntityGuid, local);
			!transformResult)
			return transformResult;
	}
    return { true, {} };
}

SceneEditResult ApplyEntityTransform(
    VansSerializedValue& root,
    const std::string& entityGuid,
    const EditorAPI::RuntimeTransformSnapshot& transform)
{
    if (entityGuid.empty())
        return { false, "Scene entity id must not be empty" };

    if(!EditorAPI::IsUnitQuaternion(transform.rotation))
        return {false,"Scene Transform requires a finite unit quaternion"};

    VansSerializedValue* entities = FindObjectField(root, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
        return { false, "Scene document has no entities array" };

    for (VansSerializedValue& entity : entities->arrayItems)
    {
        if (ReadSerializedStringField(entity, "id") != entityGuid)
            continue;

        VansSerializedValue* components = FindObjectField(entity, "components");
        if (!components || components->kind != VansSerializedValue::Kind::Array)
            return { false, "Scene entity has no components array" };

        for (VansSerializedValue& component : components->arrayItems)
        {
            if (ReadSerializedStringField(component, "type") != "Transform")
                continue;

            VansSerializedValue* data = FindObjectField(component, "data");
            if (!data || data->kind != VansSerializedValue::Kind::Object)
            {
                SetSerializedObjectField(component, "data", VansSerializedValue::Object({}));
                data = FindObjectField(component, "data");
            }
            if (!data)
                return { false, "Could not create Transform component data" };

            SetSerializedObjectField(*data, "position",
                TransformVec3(transform.position.x, transform.position.y, transform.position.z));
            const glm::quat rotation(transform.rotation.w,transform.rotation.x,transform.rotation.y,transform.rotation.z);
            SetSerializedObjectField(*data, "rotation", TransformQuat(rotation));
            SetSerializedObjectField(*data, "scale",
                TransformVec3(transform.scale.x, transform.scale.y, transform.scale.z));
            return { true, {} };
        }
        return { false, "Scene entity has no Transform component" };
    }

    return { false, "Scene entity does not exist" };
}

}

VansSceneEditService::VansSceneEditService(VansSceneDocument& document)
    : m_Document(document)
{
}

VansSceneEditService::~VansSceneEditService() = default;

VansSetScenePropertyCommand::VansSetScenePropertyCommand(std::string propertyPointer, VansSerializedValue value)
    : m_PropertyPointer(std::move(propertyPointer)), m_NewValue(std::move(value))
{
}

SceneEditResult VansSetScenePropertyCommand::Execute(VansSceneDocument& document)
{
    std::string pointerError;
    if (!ValidateDocumentPropertyPointer(
            m_PropertyPointer, false, &pointerError, "Scene property address"))
    {
        return { false, std::move(pointerError) };
    }
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    VansSerializedValue oldValue;
    m_HadOldValue = TryRead(candidate, m_PropertyPointer, oldValue);
    m_BeforeState = document.m_CurrentStateId;
    if (m_HadOldValue && SerializedValuesEqual(oldValue, m_NewValue))
        return { false, "Scene property is unchanged" };
    if (m_HadOldValue)
        m_OldValue = std::move(oldValue);
    if (auto result = WriteAt(candidate, m_PropertyPointer, m_NewValue); !result)
        return result;
    const std::string changedEntityGuid = TryReadEntityGuidForPointer(candidate, m_PropertyPointer);
    auto preview = RuntimePropertyPreviewResult(document, candidate, changedEntityGuid, m_PropertyPointer);
    m_AfterState = document.ApplyEditedSerializedRoot(std::move(candidate));
    return preview;
}

SceneEditResult VansSetScenePropertyCommand::Undo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    SceneEditResult result = m_HadOldValue
        ? WriteAt(candidate, m_PropertyPointer, m_OldValue)
        : RemoveAt(candidate, m_PropertyPointer);
    if (result)
    {
        const std::string changedEntityGuid = TryReadEntityGuidForPointer(candidate, m_PropertyPointer);
        auto preview = RuntimePropertyPreviewResult(document, candidate, changedEntityGuid, m_PropertyPointer);
        document.RestoreEditedSerializedRoot(std::move(candidate), m_BeforeState);
        return preview;
    }
    return result;
}

SceneEditResult VansSetScenePropertyCommand::Redo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    SceneEditResult result = WriteAt(candidate, m_PropertyPointer, m_NewValue);
    if (result)
    {
        const std::string changedEntityGuid = TryReadEntityGuidForPointer(candidate, m_PropertyPointer);
        auto preview = RuntimePropertyPreviewResult(document, candidate, changedEntityGuid, m_PropertyPointer);
        document.RestoreEditedSerializedRoot(std::move(candidate), m_AfterState);
        return preview;
    }
    return result;
}

VansRemoveScenePropertyCommand::VansRemoveScenePropertyCommand(
    std::string propertyPointer,
    SceneEditLifecycleHooks hooks)
    : m_PropertyPointer(std::move(propertyPointer))
    , m_Hooks(std::move(hooks))
{
}

SceneEditResult VansRemoveScenePropertyCommand::Execute(VansSceneDocument& document)
{
    std::string pointerError;
    if (!ValidateDocumentPropertyPointer(
            m_PropertyPointer, false, &pointerError, "Scene property address"))
    {
        return { false, std::move(pointerError) };
    }
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    VansSerializedValue oldValue;
    if (!TryRead(candidate, m_PropertyPointer, oldValue))
        return { false, "Scene property does not exist" };
    m_OldValue = std::move(oldValue);
    const auto parentPointer = m_PropertyPointer.substr(0, m_PropertyPointer.rfind('/'));
    const auto* parent = FindSerializedPointer(candidate, parentPointer);
    m_ArrayElement = parent && parent->kind == VansSerializedValue::Kind::Array;
    m_ChangedEntityGuid = TryReadEntityGuidForPointer(candidate, m_PropertyPointer);
    const auto tokens = SplitSerializedPointer(m_PropertyPointer);
    if (tokens.size() == 2 && tokens[0] == "entities")
        for (const auto& entity : parent->arrayItems)
            if (const auto* link = FindObjectField(entity, "parent");
                link && ReadSceneParentEntityGuid(*link) == m_ChangedEntityGuid)
                return {false, "Removing a parent requires an entity removal transaction with child world transforms"};
    m_BeforeState = document.m_CurrentStateId;
    if (auto result = RemoveAt(candidate, m_PropertyPointer); !result)
        return result;
    auto preview = RuntimePropertyPreviewResult(document, candidate, m_ChangedEntityGuid, m_PropertyPointer);
    const auto before = document.CreateSnapshot();
    m_AfterState = document.ApplyEditedSerializedRoot(std::move(candidate));
    if (m_Hooks.afterExecute)
    {
        preview.runtimeChangeApplied = m_Hooks.afterExecute(document);
        if (!preview.runtimeChangeApplied)
        {
            document.RestoreAuthoringRoot(*before.authoringRoot, m_BeforeState);
            if (m_Hooks.afterUndo) m_Hooks.afterUndo(document);
            return {false, "Runtime scene removal failed"};
        }
    }
    return preview;
}

SceneEditResult VansRemoveScenePropertyCommand::Undo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    SceneEditResult result{true, {}};
    if (m_ArrayElement)
    {
        const auto slash = m_PropertyPointer.rfind('/');
        auto* parent = FindSerializedPointer(candidate, m_PropertyPointer.substr(0, slash));
        std::size_t index = 0;
        if (!parent || parent->kind != VansSerializedValue::Kind::Array ||
            !TryParseSerializedArrayIndex(m_PropertyPointer.substr(slash + 1), index) ||
            index > parent->arrayItems.size())
            return {false, "Removed array position is no longer valid"};
        parent->arrayItems.insert(parent->arrayItems.begin() + index, m_OldValue);
    }
    else
        result = WriteAt(candidate, m_PropertyPointer, m_OldValue);
    if (result)
    {
        auto preview = RuntimePropertyPreviewResult(document, candidate, m_ChangedEntityGuid, m_PropertyPointer);
        const auto before = document.CreateSnapshot();
        document.RestoreEditedSerializedRoot(std::move(candidate), m_BeforeState);
        if (m_Hooks.afterUndo)
        {
            preview.runtimeChangeApplied = m_Hooks.afterUndo(document);
            if (!preview.runtimeChangeApplied)
            {
                document.RestoreAuthoringRoot(*before.authoringRoot, m_AfterState);
                if (m_Hooks.afterRedo) m_Hooks.afterRedo(document);
                return {false, "Runtime scene removal undo failed"};
            }
        }
        return preview;
    }
    return result;
}

SceneEditResult VansRemoveScenePropertyCommand::Redo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    SceneEditResult result = RemoveAt(candidate, m_PropertyPointer);
    if (result)
    {
        auto preview = RuntimePropertyPreviewResult(document, candidate, m_ChangedEntityGuid, m_PropertyPointer);
        const auto before = document.CreateSnapshot();
        document.RestoreEditedSerializedRoot(std::move(candidate), m_AfterState);
        if (m_Hooks.afterRedo)
        {
            preview.runtimeChangeApplied = m_Hooks.afterRedo(document);
            if (!preview.runtimeChangeApplied)
            {
                document.RestoreAuthoringRoot(*before.authoringRoot, m_BeforeState);
                if (m_Hooks.afterUndo) m_Hooks.afterUndo(document);
                return {false, "Runtime scene removal redo failed"};
            }
        }
        return preview;
    }
    return result;
}

VansAppendSceneEntitiesCommand::VansAppendSceneEntitiesCommand(
    std::vector<VansSerializedValue> entities,
    SceneEditLifecycleHooks hooks)
    : m_Entities(std::move(entities))
    , m_Hooks(std::move(hooks))
{
}

SceneEditResult VansAppendSceneEntitiesCommand::Execute(VansSceneDocument& document)
{
    if (m_Entities.empty())
        return { false, "No scene entities to append" };
    VansSerializedValue candidate = document.SerializedRootSnapshot();
	VansSerializedValue beforeRoot = candidate;
    VansSerializedValue* entities = FindObjectField(candidate, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
        return { false, "Scene document has no entities array" };

    m_InsertIndex = entities->arrayItems.size();
    m_BeforeState = document.m_CurrentStateId;
    for (const VansSerializedValue& entity : m_Entities)
        entities->arrayItems.push_back(entity);

    m_AfterState = document.ApplyEditedSerializedRoot(std::move(candidate));
    if (!StagesRuntimeStructure() && m_Hooks.afterExecute)
    {
        SceneEditResult result{ true, {} };
        result.runtimeChangeApplied = m_Hooks.afterExecute(document);
		if (!result.runtimeChangeApplied)
		{
			document.RestoreEditedSerializedRoot(std::move(beforeRoot), m_BeforeState);
			return { false, "Runtime scene entity append failed" };
		}
        return result;
    }
    return { true, {} };
}

SceneEditResult VansAppendSceneEntitiesCommand::Undo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    VansSerializedValue* entities = FindObjectField(candidate, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
        return { false, "Scene document has no entities array" };

    if (m_InsertIndex > entities->arrayItems.size() ||
        entities->arrayItems.size() - m_InsertIndex < m_Entities.size())
    {
        return { false, "Scene entity append range is no longer valid" };
    }

    entities->arrayItems.erase(
        entities->arrayItems.begin() + static_cast<std::ptrdiff_t>(m_InsertIndex),
        entities->arrayItems.begin() + static_cast<std::ptrdiff_t>(m_InsertIndex + m_Entities.size()));

    document.RestoreEditedSerializedRoot(std::move(candidate), m_BeforeState);
    if (!StagesRuntimeStructure() && m_Hooks.afterUndo)
    {
        SceneEditResult result{ true, {} };
        result.runtimeChangeApplied = m_Hooks.afterUndo(document);
        return result;
    }
    return { true, {} };
}

SceneEditResult VansAppendSceneEntitiesCommand::Redo(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    VansSerializedValue* entities = FindObjectField(candidate, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
        return { false, "Scene document has no entities array" };

    if (m_InsertIndex > entities->arrayItems.size())
        return { false, "Scene entity append index is no longer valid" };

    auto insertIt = entities->arrayItems.begin() + static_cast<std::ptrdiff_t>(m_InsertIndex);
    for (const VansSerializedValue& entity : m_Entities)
    {
        insertIt = entities->arrayItems.insert(insertIt, entity);
        ++insertIt;
    }

    document.RestoreEditedSerializedRoot(std::move(candidate), m_AfterState);
    if (!StagesRuntimeStructure() && m_Hooks.afterRedo)
    {
        SceneEditResult result{ true, {} };
        result.runtimeChangeApplied = m_Hooks.afterRedo(document);
        return result;
    }
    return { true, {} };
}

VansReparentSceneEntityCommand::VansReparentSceneEntityCommand(
    std::string childEntityGuid,
    std::optional<VansSceneParentReference> newParent,
    ReparentTransformPolicy transformPolicy,
    std::optional<EditorAPI::RuntimeTransformSnapshot> resolvedLocalTransform)
    : m_ChildEntityGuid(std::move(childEntityGuid))
    , m_NewParent(std::move(newParent))
    , m_TransformPolicy(transformPolicy)
    , m_ResolvedLocalTransform(std::move(resolvedLocalTransform))
{
}

SceneEditResult VansReparentSceneEntityCommand::Execute(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    m_BeforeRoot = candidate;
    m_BeforeState = document.m_CurrentStateId;
    std::unordered_map<std::string, EntityHierarchyRecord> entitiesById;
    std::string hierarchyError;
    if (!TryBuildEntityHierarchy(m_BeforeRoot, entitiesById, hierarchyError))
        return { false, hierarchyError };
    const auto childIt = entitiesById.find(m_ChildEntityGuid);
    if (childIt == entitiesById.end())
        return { false, "Child entity does not exist" };
	m_OldParent = childIt->second.parentReference;
	if (m_TransformPolicy == ReparentTransformPolicy::KeepWorld && !m_ResolvedLocalTransform)
		return { false, "KeepWorld reparent requires the resolved runtime-local transform" };
	std::optional<EditorAPI::RuntimeTransformSnapshot> serializedLocalTransform =
		m_ResolvedLocalTransform;
	if (m_TransformPolicy == ReparentTransformPolicy::Snap)
	{
		EditorAPI::RuntimeTransformSnapshot identity;
		identity.available = true;
		identity.entityGuid = m_ChildEntityGuid;
		identity.space = EditorAPI::RuntimeTransformSpace::Local;
		identity.scale = { 1.0f, 1.0f, 1.0f };
		serializedLocalTransform = std::move(identity);
	}

    if (SceneEditResult result = ApplyEntityParent(
        candidate,
        m_ChildEntityGuid,
		m_NewParent,
		serializedLocalTransform); !result)
    {
        return result;
    }

    m_AfterRoot = candidate;
    m_AfterState = document.ApplyEditedSerializedRoot(std::move(candidate));
    return RuntimeParentPreviewEditResult(m_ChildEntityGuid, m_NewParent);
}

SceneEditResult VansReparentSceneEntityCommand::Undo(VansSceneDocument& document)
{
    document.RestoreEditedSerializedRoot(m_BeforeRoot, m_BeforeState);
    return RuntimeParentPreviewEditResult(m_ChildEntityGuid, m_OldParent);
}

SceneEditResult VansReparentSceneEntityCommand::Redo(VansSceneDocument& document)
{
    document.RestoreEditedSerializedRoot(m_AfterRoot, m_AfterState);
    return RuntimeParentPreviewEditResult(m_ChildEntityGuid, m_NewParent);
}

VansSetSceneEntityTransformCommand::VansSetSceneEntityTransformCommand(
    std::string entityGuid,
    EditorAPI::RuntimeTransformSnapshot transform)
    : m_EntityGuid(std::move(entityGuid))
    , m_Transform(std::move(transform))
{
}

SceneEditResult VansSetSceneEntityTransformCommand::Execute(VansSceneDocument& document)
{
    VansSerializedValue candidate = document.SerializedRootSnapshot();
    m_BeforeRoot = candidate;
    m_BeforeState = document.m_CurrentStateId;

    if (SceneEditResult result = ApplyEntityTransform(candidate, m_EntityGuid, m_Transform); !result)
        return result;
    if (SerializedValuesEqual(candidate, m_BeforeRoot))
        return { false, "Scene entity transform is unchanged" };

    m_AfterRoot = candidate;
    m_AfterState = document.ApplyEditedSerializedRoot(std::move(candidate));
    return RuntimePreviewEditResult(m_EntityGuid);
}

SceneEditResult VansSetSceneEntityTransformCommand::Undo(VansSceneDocument& document)
{
    document.RestoreEditedSerializedRoot(m_BeforeRoot, m_BeforeState);
    return RuntimePreviewEditResult(m_EntityGuid);
}

SceneEditResult VansSetSceneEntityTransformCommand::Redo(VansSceneDocument& document)
{
    document.RestoreEditedSerializedRoot(m_AfterRoot, m_AfterState);
    return RuntimePreviewEditResult(m_EntityGuid);
}

SceneEditResult VansSceneEditService::Execute(std::unique_ptr<VansSceneEditCommand> command,
    const VansSceneAuthoringCommit& commit)
{
    if (!command) return {false,"Scene edit command is null"};
    const auto before = m_Document.CreateSnapshot();
    try
    {
        auto result=command->Execute(m_Document);
        if(!result) return result;
        command->CapturePrefabHistory(before, m_Document.CreateSnapshot(), result);
        // 所有可分配的历史数据在外部提交前准备，成功后仅登记已完成的作者命令。
        if(m_Undo.size()==m_Undo.capacity()) m_Undo.reserve(m_Undo.size()+std::max<std::size_t>(m_Undo.size(),1));
        std::string error;
        if(commit && !commit(error))
        {
            m_Document.RestoreAuthoringRoot(*before.authoringRoot, before.stateId);
            return {false,error.empty()?"Scene authoring commit failed":std::move(error)};
        }
        m_Undo.push_back({std::move(command),VansAuthoringHistory::IssueEditSequence()});
        m_Redo.clear(); m_RedoRevision=0;
        return result;
    }
    catch(const std::exception& error)
    {
        if (m_Document.CurrentStateId() != before.stateId)
            m_Document.RestoreAuthoringRoot(*before.authoringRoot, before.stateId);
        return {false,error.what()};
    }
}

struct VansSceneEditService::PreparedEdit
{
    EditDirection direction = EditDirection::Execute;
    SceneDocumentSnapshot before;
    VansHistorySequence revision = 0;
    std::unique_ptr<VansSceneDocument> candidate;
    std::unique_ptr<VansSceneEditCommand> newCommand;
};

SceneEditResult VansSceneEditService::PrepareEdit(EditDirection direction, std::unique_ptr<VansSceneEditCommand> command)
try
{
    if (m_PreparedEdit)
        return {false, "Another scene edit is preparing render resources"};
    m_PreparedEditError.clear();
    auto edit = std::make_shared<PreparedEdit>();
    edit->direction = direction;
    edit->before = m_Document.CreateSnapshot();
    edit->revision = VansAuthoringHistory::CurrentRevision();
    edit->candidate = m_Document.ForkForEdit();
    edit->newCommand = std::move(command);
    auto& candidate = *edit->candidate;
    const bool undo = direction == EditDirection::Undo;
    auto& operation = direction == EditDirection::Execute ? *edit->newCommand :
        *(undo ? m_Undo.back().command : m_Redo.back().command);
    SceneEditResult result;
    if (direction == EditDirection::Execute)
    {
        result = operation.Execute(candidate);
        if (result)
            operation.CapturePrefabHistory(edit->before, candidate.CreateSnapshot(), result);
    }
    else if (operation.usesPrefabHistory)
    {
        candidate.RestoreAuthoringRoot(undo ? *operation.authoringBefore : *operation.authoringAfter,
            undo ? operation.authoringBeforeState : operation.authoringAfterState);
        result.success = true;
    }
    else
        result = undo ? operation.Undo(candidate) : operation.Redo(candidate);
    if (!result)
        return result;
    if (!candidate.IsHealthy())
        return {false, "The prepared scene edit is invalid"};

    auto& destination = undo ? m_Redo : m_Undo;
    if (destination.size() == destination.capacity())
        destination.reserve(destination.size() + std::max<std::size_t>(destination.size(), 1));

    m_PreparedEdit = edit;
    std::weak_ptr<PreparedEdit> pending = edit;
    std::function<bool(std::string&)> applyRuntime;
    if (const auto* hooks = operation.RuntimeStructureHooks())
    {
        const auto& apply = undo ? hooks->afterUndo :
            direction == EditDirection::Redo ? hooks->afterRedo : hooks->afterExecute;
        if (apply)
            applyRuntime = [pending, apply](std::string& error)
            {
                const auto edit = pending.lock();
                if (edit && apply(*edit->candidate))
                    return true;
                error = "The runtime scene rejected the structural edit";
                return false;
            };
    }
    const auto accepted = operation.prepare(candidate.CreateSnapshot(), {
        [this, pending]
        {
            const auto edit = pending.lock();
            if (!edit || m_PreparedEdit != edit)
                return false;
            const auto current = m_Document.CreateSnapshot();
            return &current.Root() == &edit->before.Root() && current.stateId == edit->before.stateId &&
                VansAuthoringHistory::CurrentRevision() == edit->revision;
        },
        [this, pending]
        {
            if (const auto edit = pending.lock())
                PublishPreparedEdit(*edit);
        },
        [this, pending](std::string error)
        {
            if (const auto edit = pending.lock(); edit && m_PreparedEdit == edit)
            {
                m_PreparedEditError = std::move(error);
                m_PreparedEdit.reset();
            }
        },
        std::move(applyRuntime)
    });
    if (!accepted)
    {
        m_PreparedEdit.reset();
        m_PreparedEditError = accepted.message;
        SceneEditResult rejected{false, accepted.message};
        rejected.requiresStructuralProjection = accepted.requiresStructuralProjection;
        return rejected;
    }
    result.preparing = true;
    return result;
}
catch (const std::exception& error)
{
    m_PreparedEdit.reset();
    m_PreparedEditError = error.what();
    return {false, m_PreparedEditError};
}

void VansSceneEditService::PublishPreparedEdit(PreparedEdit& edit)
{
    m_Document.AdoptEditedState(*edit.candidate);
    switch (edit.direction)
    {
    case EditDirection::Execute:
        m_Undo.push_back({std::move(edit.newCommand), VansAuthoringHistory::IssueEditSequence()});
        m_Redo.clear();
        m_RedoRevision = 0;
        break;
    case EditDirection::Undo:
        if (m_Redo.empty())
            m_RedoRevision = edit.revision;
        m_Redo.push_back(std::move(m_Undo.back()));
        m_Undo.pop_back();
        break;
    case EditDirection::Redo:
        m_Undo.push_back(std::move(m_Redo.back()));
        m_Redo.pop_back();
        if (m_Redo.empty())
            m_RedoRevision = 0;
        break;
    }
    m_PreparedEdit.reset();
}

SceneEditResult VansSceneEditService::CommitValues(std::vector<VansSceneAuthoringValue> values,
    std::uint64_t expectedState,const VansSceneAuthoringCommit& commit)
{
    if(m_Document.CurrentStateId()!=expectedState) return {false,"Scene changed before authoring publication"};
    auto candidate=m_Document.SerializedRootSnapshot();
    std::vector<std::string> pointers;
    for(auto& edit:values)
    {
        std::string error;
        if(edit.path.space!=DocumentPropertySpace::Scene || !ValidateDocumentPropertyPath(edit.path,&error))
            return {false,error.empty()?"Batch edit must address a Scene property":std::move(error)};
        const auto pointer=ToDocumentPropertyPointer(edit.path);
        if(!ValidateDocumentPropertyPointer(pointer,false,&error,"Scene property address")) return {false,std::move(error)};
        for(const auto& previous:pointers)
            if(pointer==previous || pointer.rfind(previous+"/",0)==0 || previous.rfind(pointer+"/",0)==0)
                return {false,"Batch edit contains overlapping property addresses"};
        pointers.push_back(pointer);
        if(const auto result=WriteAt(candidate,pointer,std::move(edit.value)); !result) return result;
    }
    if(SerializedValuesEqual(candidate,m_Document.SerializedRootSnapshot()))
    {
        std::string error;
        const bool success=!commit || commit(error);
        return {success,std::move(error)};
    }
    return Execute(std::make_unique<VansReplaceSceneRootCommand>(std::move(candidate),SceneEditLifecycleHooks{}),commit);
}

SceneEditResult VansSceneEditService::Set(const std::string& propertyPointer, VansSerializedValue value)
{
    return Execute(std::make_unique<VansSetScenePropertyCommand>(propertyPointer, std::move(value)));
}

namespace
{
bool HasModelRenderer(const VansSerializedValue& entity)
{
    const auto* components = FindObjectField(entity, "components");
    return components && components->kind == VansSerializedValue::Kind::Array &&
        std::any_of(components->arrayItems.begin(), components->arrayItems.end(), [](const auto& component)
        {
            return ReadSerializedStringField(component, "type") == "ModelRenderer";
        });
}
}

SceneEditResult VansSceneEditService::ExecuteStructure(std::unique_ptr<VansSceneEditCommand> command,
    bool affectsRenderResources)
{
    const auto* hooks = command->RuntimeStructureHooks();
    if (!m_RenderStructurePreparer || !affectsRenderResources || !hooks || !hooks->afterExecute ||
        !hooks->afterUndo || !hooks->afterRedo)
        return Execute(std::move(command));
    command->prepare = m_RenderStructurePreparer;
    return PrepareEdit(EditDirection::Execute, std::move(command));
}

SceneEditResult VansSceneEditService::RemoveEntity(const std::string& entityGuid,
    const std::vector<EditorAPI::RuntimeTransformSnapshot>& promotedChildren, SceneEditLifecycleHooks hooks)
{
    auto candidate = m_Document.SerializedRootSnapshot();
    auto* entities = FindObjectField(candidate, "entities");
    if (!entities || entities->kind != VansSerializedValue::Kind::Array)
        return {false, "Scene document has no entities array"};
    const auto removed = std::find_if(entities->arrayItems.begin(), entities->arrayItems.end(),
        [&](const auto& entity) { return ReadSerializedStringField(entity, "id") == entityGuid; });
    if (removed == entities->arrayItems.end()) return {false, "Scene entity does not exist"};
    for (auto& entity : entities->arrayItems)
    {
        const auto* parent = FindObjectField(entity, "parent");
        if (!parent || ReadSceneParentEntityGuid(*parent) != entityGuid) continue;
        const auto childGuid = ReadSerializedStringField(entity, "id");
        const auto world = std::find_if(promotedChildren.begin(), promotedChildren.end(),
            [&](const auto& transform) { return transform.entityGuid == childGuid; });
        if (world == promotedChildren.end() || !world->available || world->space != EditorAPI::RuntimeTransformSpace::World)
            return {false, "Child world transform is unavailable; parent was not removed"};
        auto local = *world;
        local.space = EditorAPI::RuntimeTransformSpace::Local;
        if (auto result = ApplyEntityTransform(candidate, childGuid, local); !result) return result;
        SetSerializedObjectField(entity, "parent", VansSerializedValue::Null());
    }
    const bool affectsRenderResources = HasModelRenderer(*removed);
    entities->arrayItems.erase(removed);
    return ExecuteStructure(std::make_unique<VansReplaceSceneRootCommand>(
        std::move(candidate), std::move(hooks)), affectsRenderResources);
}

SceneEditResult VansSceneEditService::Set(const DocumentPropertyPath& path, VansSerializedValue value,
    VansSceneEditPreparer prepare)
{
    if (path.space != DocumentPropertySpace::Scene)
        return { false, "Scene edit target is not a scene document path" };
    std::string pathError;
    if (!ValidateDocumentPropertyPath(path, &pathError))
        return { false, pathError };
    auto command = std::make_unique<VansSetScenePropertyCommand>(ToDocumentPropertyPointer(path), std::move(value));
    if (!prepare)
        return Execute(std::move(command));
    command->prepare = std::move(prepare);
    return PrepareEdit(EditDirection::Execute, std::move(command));
}

SceneEditResult VansSceneEditService::SetAndAssignObjectReference(
    const DocumentPropertyPath& path,
    VansSerializedValue value,
    const ObjectReferenceAssignment& assignment,
    VansSceneEditPreparer prepare)
{
    if (path.space != DocumentPropertySpace::Scene ||
        assignment.targetPath.space != DocumentPropertySpace::Scene)
    {
        return { false, "Scene object reference transaction targets must be scene document paths" };
    }
    std::string pathError;
    if (!ValidateDocumentPropertyPath(path, &pathError) ||
        !ValidateDocumentPropertyPath(assignment.targetPath, &pathError))
    {
        return { false, pathError };
    }
    VansSerializedValue referenceValue;
    std::string assignmentError;
    if (!TryEncodeSceneDocumentObjectReferenceAssignment(
        m_Document,
        assignment,
        referenceValue,
        &assignmentError))
    {
        return { false, assignmentError };
    }

    std::string relativePointer;
    if (!TryMakeRelativeDocumentPropertyPointer(path, assignment.targetPath, relativePointer, &pathError))
        return { false, pathError };

    if (relativePointer.empty())
    {
        value = std::move(referenceValue);
    }
    else if (!SetSerializedPointer(value, relativePointer, std::move(referenceValue), &pathError))
    {
        return { false, pathError };
    }

    return Set(path, std::move(value), std::move(prepare));
}

SceneEditResult VansSceneEditService::AssignObjectReference(const ObjectReferenceAssignment& assignment)
{
    if (assignment.targetPath.space != DocumentPropertySpace::Scene)
        return { false, "Object reference assignment target is not a scene document path" };
    std::string pathError;
    if (!ValidateDocumentPropertyPath(assignment.targetPath, &pathError))
        return { false, pathError };
    const std::string propertyPointer = ToDocumentPropertyPointer(assignment.targetPath);
    if (!ValidateDocumentPropertyPointer(
            propertyPointer, false, &pathError, "Scene property address"))
    {
        return { false, std::move(pathError) };
    }

    VansSerializedValue referenceValue;
    std::string assignmentError;
    if (!TryEncodeSceneDocumentObjectReferenceAssignment(
        m_Document,
        assignment,
        referenceValue,
        &assignmentError))
    {
        return { false, assignmentError };
    }

    return Set(propertyPointer, std::move(referenceValue));
}

SceneEditResult VansSceneEditService::ReparentEntity(
    const std::string& childEntityGuid,
    std::optional<VansSceneParentReference> newParent,
    ReparentTransformPolicy transformPolicy,
    std::optional<EditorAPI::RuntimeTransformSnapshot> resolvedLocalTransform)
{
    return Execute(std::make_unique<VansReparentSceneEntityCommand>(
        childEntityGuid,
		std::move(newParent),
		transformPolicy,
		std::move(resolvedLocalTransform)));
}

SceneEditResult VansSceneEditService::SetEntityTransform(
    const std::string& entityGuid,
    const EditorAPI::RuntimeTransformSnapshot& transform)
{
    return Execute(std::make_unique<VansSetSceneEntityTransformCommand>(
        entityGuid,
        transform));
}

SceneEditResult VansSceneEditService::AppendEntities(std::vector<VansSerializedValue> entities,
    SceneEditLifecycleHooks hooks)
{
    for (const VansSerializedValue& entity : entities)
    {
        if (entity.kind != VansSerializedValue::Kind::Object)
            return { false, "Scene entity append payload must contain objects" };
    }
    const bool affectsRenderResources = std::any_of(entities.begin(), entities.end(), HasModelRenderer);
    return ExecuteStructure(std::make_unique<VansAppendSceneEntitiesCommand>(
        std::move(entities), std::move(hooks)), affectsRenderResources);
}

SceneEditResult VansSceneEditService::Remove(const std::string& propertyPointer,
    SceneEditLifecycleHooks hooks)
{
    return Execute(std::make_unique<VansRemoveScenePropertyCommand>(
        propertyPointer,
        std::move(hooks)));
}

SceneEditResult VansSceneEditService::Remove(const DocumentPropertyPath& path,
    SceneEditLifecycleHooks hooks)
{
    if (path.space != DocumentPropertySpace::Scene)
        return { false, "Scene remove target is not a scene document path" };
    std::string pathError;
    if (!ValidateDocumentPropertyPath(path, &pathError))
        return { false, pathError };
    return Remove(ToDocumentPropertyPointer(path), std::move(hooks));
}

SceneEditResult VansSceneEditService::Undo()
{
    if (m_Undo.empty())
        return { false, "No scene edit to undo" };
	DiscardStaleRedo();
    if (m_Undo.back().command->prepare)
        return PrepareEdit(EditDirection::Undo);
	HistoryEntry entry = std::move(m_Undo.back());
    m_Undo.pop_back();
    SceneEditResult result;
    try
    {
        if (entry.command->usesPrefabHistory)
        {
			m_Document.RestoreAuthoringRoot(*entry.command->authoringBefore, entry.command->authoringBeforeState);
            if (entry.command->propertyPreview.runtimePreviewSupported)
            {
                result = entry.command->propertyPreview;
                result.runtimeChangeApplied = false;
            }
            else if (m_PrefabPreviewRefresh && !m_PrefabPreviewRefresh())
			{ m_Document.RestoreAuthoringRoot(*entry.command->authoringAfter, entry.command->authoringAfterState); m_PrefabPreviewRefresh(); result = {false, "Prefab undo preview failed"}; }
            else { result.success = true; result.runtimeChangeApplied = static_cast<bool>(m_PrefabPreviewRefresh); }
        }
		else result = entry.command->Undo(m_Document);
    }
    catch (const std::exception& error) { result = { false, error.what() }; }
    if (result)
	{
		if (m_Redo.empty())
			m_RedoRevision = VansAuthoringHistory::CurrentRevision();
		m_Redo.push_back(std::move(entry));
	}
    else
		m_Undo.push_back(std::move(entry));
    return result;
}

SceneEditResult VansSceneEditService::Redo()
{
	DiscardStaleRedo();
    if (m_Redo.empty())
        return { false, "No scene edit to redo" };
    if (m_Redo.back().command->prepare)
        return PrepareEdit(EditDirection::Redo);
	HistoryEntry entry = std::move(m_Redo.back());
    m_Redo.pop_back();
    SceneEditResult result;
    try
    {
        if (entry.command->usesPrefabHistory)
        {
			m_Document.RestoreAuthoringRoot(*entry.command->authoringAfter, entry.command->authoringAfterState);
            if (entry.command->propertyPreview.runtimePreviewSupported)
            {
                result = entry.command->propertyPreview;
                result.runtimeChangeApplied = false;
            }
            else if (m_PrefabPreviewRefresh && !m_PrefabPreviewRefresh())
			{ m_Document.RestoreAuthoringRoot(*entry.command->authoringBefore, entry.command->authoringBeforeState); m_PrefabPreviewRefresh(); result = {false, "Prefab redo preview failed"}; }
            else { result.success = true; result.runtimeChangeApplied = static_cast<bool>(m_PrefabPreviewRefresh); }
        }
		else result = entry.command->Redo(m_Document);
    }
    catch (const std::exception& error) { result = { false, error.what() }; }
    if (result)
	{
		m_Undo.push_back(std::move(entry));
		if (m_Redo.empty())
			m_RedoRevision = 0;
	}
    else
		m_Redo.push_back(std::move(entry));
    return result;
}

void VansSceneEditService::ClearHistory()
{
    m_PreparedEdit.reset();
    m_PreparedEditError.clear();
    m_Undo.clear();
    m_Redo.clear();
	m_RedoRevision = 0;
}

void VansSceneEditService::DiscardStaleRedo() const
{
	if (!m_Redo.empty() && m_RedoRevision != VansAuthoringHistory::CurrentRevision())
	{
		m_Redo.clear();
		m_RedoRevision = 0;
	}
}

VansAuthoringHistorySnapshot VansSceneEditService::HistorySnapshot() const
{
	DiscardStaleRedo();
	return {
		m_Undo.empty() ? 0 : m_Undo.back().sequence,
		m_Redo.empty() ? 0 : m_Redo.back().sequence
	};
}

bool VansSceneEditService::CanUndo() const
{
	return HistorySnapshot().CanUndo();
}

bool VansSceneEditService::CanRedo() const
{
	return HistorySnapshot().CanRedo();
}
}
