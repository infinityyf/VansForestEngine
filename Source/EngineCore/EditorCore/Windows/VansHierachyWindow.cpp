#include "../VansEditorWidgets.h"
#include "VansHierachyWindow.h"
#include "../Hierarchy/VansHierarchyViewModel.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorRuntimePreviewProjector.h"
#include "../VansPrefabEditService.h"

#include "../VansEditorSelectionService.h"
#include "../VansSceneViewCommands.h"
#include "../VansEditorWindow.h"
#include "../../AuthoringCore/VansEditorObjectReference.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IPlayModeEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneInteractionEditorAPI.h"
#include "../VansSceneHierarchyService.h"
#include "../VansSceneEditService.h"
#include "../VansSceneEntityCreationService.h"
#include "../VansSceneObjectReferenceRemapper.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../SceneCore/VansSceneParentReference.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include "imgui.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace VansGraphics
{
namespace
{
bool AcceptSceneEntityDrop(std::string& entityGuid)
{
    const ImGuiPayload* payload =
        ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType);
    if (!payload || payload->DataSize <= 0 || !payload->Data)
        return false;

    Vans::EditorObjectHandle handle;
    if (!Vans::TryDeserializeEditorObjectHandle(
        payload->Data,
        static_cast<std::size_t>(payload->DataSize),
        handle))
    {
        return false;
    }

    if (handle.domain != Vans::EditorObjectDomain::SceneEntity)
        return false;

    entityGuid = handle.entityGuid.empty() ? handle.guid : handle.entityGuid;
    return !entityGuid.empty();
}

bool IsSelectedHandle(const Vans::EditorObjectHandle& handle)
{
	for (const auto& selected : Vans::VansEditorSelectionService::Get().Snapshot().objects)
		if (selected.domain == handle.domain && selected.entityGuid == handle.entityGuid &&
			selected.componentGuid == handle.componentGuid && selected.subObjectKind == handle.subObjectKind &&
			selected.subObjectGuid == handle.subObjectGuid) return true;
	return false;
}

std::optional<Vans::VansSceneParentReference> ParentReferenceFromHandle(
	const Vans::EditorObjectHandle& handle)
{
	Vans::VansSceneParentReference parent;
	if (handle.domain == Vans::EditorObjectDomain::SceneEntity)
	{
		parent.kind = Vans::VansSceneParentKind::Entity;
		const std::string& entityGuid = handle.entityGuid.empty() ? handle.guid : handle.entityGuid;
		if (Vans::VansAssetGuid::TryParse(entityGuid, parent.entityGuid))
			return parent;
		return std::nullopt;
	}
	if (handle.domain != Vans::EditorObjectDomain::SceneSubObject
		|| (handle.subObjectKind != Vans::SceneSubObjectKind::Bone
			&& handle.subObjectKind != Vans::SceneSubObjectKind::Socket))
	{
		return std::nullopt;
	}
	parent.kind = handle.subObjectKind == Vans::SceneSubObjectKind::Bone
		? Vans::VansSceneParentKind::Bone
		: Vans::VansSceneParentKind::Socket;
	if (!Vans::VansAssetGuid::TryParse(handle.entityGuid, parent.entityGuid)
		|| !Vans::VansAssetGuid::TryParse(handle.componentGuid, parent.animationComponentGuid)
		|| !Vans::VansAssetGuid::TryParse(handle.subObjectGuid, parent.anchorGuid))
	{
		return std::nullopt;
	}
	return parent;
}

void ReparentDroppedEntity(
    Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI,
    Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI,
    const std::string& childGuid,
    std::optional<Vans::VansSceneParentReference> parent,
    Vans::ReparentTransformPolicy policy = Vans::ReparentTransformPolicy::KeepWorld)
{
    Vans::VansSceneDocument* document = VansEditorWindow::GetSceneDocument();
    Vans::VansSceneEditService* editService = VansEditorWindow::GetSceneEditService();
    if (!document || !editService)
        return;

    Vans::SceneReparentRequest request;
    request.childEntityGuid = childGuid;
    request.newParent = parent;
    request.transformPolicy = policy;
    const auto validation = Vans::VansSceneHierarchyService::ValidateReparent(*document, request);
    if (!validation)
    {
        VANS_LOG_WARN("[Hierarchy] Reparent rejected: " << validation.message);
        return;
    }
    const auto before = document->CreateSnapshot();
    Vans::EditorAPI::RuntimeEntityPreviewChange rollback;
    if (const auto* entities = Vans::FindObjectField(before.Root(), "entities"))
        for (const auto& entity : entities->arrayItems)
            if (Vans::ReadSerializedStringField(entity, "id") == childGuid)
                rollback = Vans::BuildRuntimeEntityHierarchyPreviewChange(entity);

	Vans::EditorAPI::RuntimeEntityReparentRequest runtimeRequest;
	runtimeRequest.childEntityGuid = childGuid;
	switch (policy)
	{
	case Vans::ReparentTransformPolicy::KeepLocal:
		runtimeRequest.transformPolicy =
			Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepLocal;
		break;
	case Vans::ReparentTransformPolicy::Snap:
		runtimeRequest.transformPolicy =
			Vans::EditorAPI::RuntimeReparentTransformPolicy::Snap;
		break;
	case Vans::ReparentTransformPolicy::KeepWorld:
	default:
		runtimeRequest.transformPolicy =
			Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepWorld;
		break;
	}
	if (parent)
	{
		runtimeRequest.newParent.entityGuid = parent->entityGuid.ToString();
		if (parent->IsEntity())
			runtimeRequest.newParent.kind = Vans::EditorAPI::RuntimeParentKind::Entity;
		else
		{
			runtimeRequest.newParent.kind = parent->kind == Vans::VansSceneParentKind::Bone
				? Vans::EditorAPI::RuntimeParentKind::Bone
				: Vans::EditorAPI::RuntimeParentKind::Socket;
			runtimeRequest.newParent.animationComponentGuid = parent->animationComponentGuid.ToString();
			runtimeRequest.newParent.anchorGuid = parent->anchorGuid.ToString();
		runtimeRequest.newParent.poseCheckpoint = parent->poseCheckpoint;
		}
	}
	const Vans::EditorAPI::RuntimeEntityReparentResult runtimeResult =
		runtimeSceneAPI.ReparentRuntimeEntity(runtimeRequest);
	if (!runtimeResult.applied)
	{
		VANS_LOG_WARN("[Hierarchy] Runtime reparent failed: " << runtimeResult.message);
		return;
	}

	if (policy == Vans::ReparentTransformPolicy::KeepWorld)
		request.resolvedLocalTransform = runtimeResult.localTransform;
    const Vans::SceneHierarchyEditResult result =
        Vans::VansSceneHierarchyService::Reparent(*document, *editService, request);
    if (!result)
    {
        VANS_LOG_WARN("[Hierarchy] Reparent failed: " << result.message);
        if (rollback.Empty() || !sceneInteractionAPI.ApplyRuntimeEntityPreviewChange(rollback))
		    VansEditorWindow::ReloadCurrentSceneForEditing();
		return;
    }
    if (result.changed)
    {
        Vans::VansEditorSelectionService::Get().SelectEntity(childGuid, "Hierarchy");
    }
}
}


struct VansHierachuWindow::View
{
    Vans::VansHierarchyViewModel model;
    std::string documentToken, revealTarget, dragSource, focusTarget;
    float contentWidth = 0, measuredFontSize = 0, measuredIndent = 0, measuredPadding = 0;
    ImFont* measuredFont = nullptr;
    bool widthDirty = true;
};
VansHierachuWindow::VansHierachuWindow() : m_View(std::make_unique<View>()) {}
VansHierachuWindow::~VansHierachuWindow() = default;

void VansHierachuWindow::Update(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
    VANS_PROFILE_SCOPE("Editor::HierarchyUpdate", Vans::ProfileCategory::Editor);
    const auto token=VansEditorWindow::ActiveDocumentToken();
    if(m_View->documentToken!=token)
    {
        *m_View=View{};m_View->documentToken=token;m_SelectionRevision=0;
    }
    const auto* document=VansEditorWindow::GetSceneDocument();
    m_View->model.SetDocument(document?document->CreateSnapshot():Vans::SceneDocumentSnapshot{});
    const auto selection=Vans::VansEditorSelectionService::Get().Snapshot();
    if(selection.revision!=m_SelectionRevision)
    {
        m_SelectionRevision=selection.revision;
        m_View->revealTarget=selection.source=="Hierarchy"?std::string{}:
            Vans::VansHierarchyViewModel::ObjectKey(selection.active);
    }
    Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
    Vans::EditorAPI::SceneSkeletonHierarchySnapshot skeletons;
    for(const auto& owner:m_View->model.AnimationEntities())
        if(m_View->model.IsExpanded(owner) || !m_View->revealTarget.empty())
        {
            auto value=animationAPI.GetSceneSkeletonHierarchy(owner);
            for(auto& rig:value.rigs)skeletons.rigs.push_back(std::move(rig));
        }
    m_View->model.SetSkeletons(std::move(skeletons));
    if(!m_View->revealTarget.empty())m_View->model.Reveal(m_View->revealTarget);
    if (m_View->model.UpdateVisibleRows()) m_View->widthDirty = true;
}

void VansHierachuWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IPlayModeEditorAPI& playModeAPI = editorAPI;
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI;
    Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI;
    VANS_PROFILE_SCOPE("Editor::HierarchyWindow", Vans::ProfileCategory::Editor);
    if (!ImGui::Begin("Hierarchy", nullptr, ImGuiWindowFlags_HorizontalScrollbar))
    {
        ImGui::End();
        return;
    }
    VansEditorWindow::DrawPrefabToolbar();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right) && ImGui::IsKeyPressed(ImGuiKey_F, false) &&
        playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit)
        Vans::VansSceneViewCommands::RequestFrameSelection();

    const Vans::VansSceneDocument* document = VansEditorWindow::GetSceneDocument();
    const auto& snapshot = m_View->model.Document();
    const Vans::VansSerializedValue& sceneRoot = snapshot.Root();
    const Vans::VansSerializedValue* entities = Vans::FindObjectField(sceneRoot, "entities");
    if (!entities || entities->kind != Vans::VansSerializedValue::Kind::Array)
    {
        ImGui::TextDisabled("No Scene document loaded");
        ImGui::End();
        return;
    }

    auto createEmptyObject = [&editorAPI, document](
		std::optional<Vans::VansSceneParentReference> parent)
    {
        Vans::VansSceneEditService* editService = VansEditorWindow::GetSceneEditService();
        if (!document || !editService)
            return;

        VansSceneEntityCreationService::EmptyObjectRequest request;
        request.parent = std::move(parent);
        const VansSceneEntityCreationService::Result result =
            VansSceneEntityCreationService::CreateEmptyObject(
                editorAPI,
                *document,
                *editService,
                request);
        if (!result)
        {
            VANS_LOG_ERROR("[Hierarchy] Create empty object failed: " << result.message);
            return;
        }
        if (!result.runtimeChangeApplied)
        {
            if (!result.message.empty())
                VANS_LOG_WARN("[Hierarchy] " << result.message);
            VansEditorWindow::ReloadCurrentSceneForEditing();
        }
        Vans::VansEditorSelectionService::Get().SelectEntity(result.entityGuid, "Hierarchy");
    };

    auto createLocalVolumetricFog = [&editorAPI, document]()
    {
        Vans::VansSceneEditService* editService =
            VansEditorWindow::GetSceneEditService();
        if (!document || !editService)
            return;

        VansSceneEntityCreationService::LocalVolumetricFogRequest request;
        request.dimensions = { 20.0f, 2.0f, 20.0f };
        request.settings.visibilityDistanceMeters = 150.0f;
        request.settings.singleScatteringAlbedo = { 0.96f, 0.98f, 1.0f };
        request.settings.anisotropy = 0.25f;
        request.settings.edgeFadeDistanceMeters = 0.5f;
        request.settings.distanceFadeEndMeters = 1000.0f;
        request.settings.directLightingScale = 1.0f;
        request.settings.skyLightingScale = 0.75f;
        request.settings.receiveCloudShadows = true;
        const VansSceneEntityCreationService::Result result =
            VansSceneEntityCreationService::CreateLocalVolumetricFog(
                editorAPI, *document, *editService, request);
        if (!result)
        {
            VANS_LOG_ERROR("[Hierarchy] Create local volumetric fog failed: "
                << result.message);
            return;
        }
        if (!result.runtimeChangeApplied)
        {
            if (!result.message.empty())
                VANS_LOG_WARN("[Hierarchy] " << result.message);
            VansEditorWindow::ReloadCurrentSceneForEditing();
        }
        Vans::VansEditorSelectionService::Get().SelectEntity(result.entityGuid, "Hierarchy");
    };

    if (ImGui::Button("+ Create"))
        ImGui::OpenPopup("HierarchyCreateMenu");
	static int reparentPolicyIndex = 0;
	static constexpr const char* reparentPolicyLabels[] = {
		"Keep World", "Keep Local", "Snap"
	};
	ImGui::SameLine();
	ImGui::SetNextItemWidth(116.0f);
	ImGui::Combo("##HierarchyReparentPolicy", &reparentPolicyIndex,
		reparentPolicyLabels, IM_ARRAYSIZE(reparentPolicyLabels));
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Transform policy used when dropping an entity onto a parent");
	const Vans::ReparentTransformPolicy reparentPolicy = reparentPolicyIndex == 1
		? Vans::ReparentTransformPolicy::KeepLocal
		: (reparentPolicyIndex == 2 ? Vans::ReparentTransformPolicy::Snap
			: Vans::ReparentTransformPolicy::KeepWorld);
    if (ImGui::BeginPopup("HierarchyCreateMenu"))
    {
        if (ImGui::MenuItem("Empty Object"))
            createEmptyObject(std::nullopt);
		if (ImGui::BeginMenu("Visual Effects"))
		{
			if (ImGui::MenuItem("Local Volumetric Fog"))
				createLocalVolumetricFog();
			ImGui::EndMenu();
		}

		const std::optional<Vans::VansSceneParentReference> selectedParent =
			ParentReferenceFromHandle(
				Vans::VansEditorSelectionService::Get().Snapshot().active);
        ImGui::BeginDisabled(!selectedParent);
        if (ImGui::MenuItem("Empty Child"))
            createEmptyObject(selectedParent);
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    VansEditorWidgets::TaskSpacing();

    if (ImGui::Selectable("Scene Settings", Vans::VansEditorSelectionService::Get().IsSceneSelected()))
        Vans::VansEditorSelectionService::Get().SelectScene("Hierarchy");
    if (ImGui::BeginDragDropTarget())
    {
        std::string droppedEntityGuid;
        if (AcceptSceneEntityDrop(droppedEntityGuid))
			ReparentDroppedEntity(runtimeSceneAPI, sceneInteractionAPI, droppedEntityGuid, std::nullopt, reparentPolicy);
        ImGui::EndDragDropTarget();
    }
    VansEditorWidgets::TaskSpacing();


    const auto revealRow = [&](const std::string& key)
    {
        if (key==m_View->revealTarget)
        {
            ImGui::SetScrollHereY(.5f);
            m_View->revealTarget.clear();
        }
    };
    const auto selectRow = [&](const Vans::EditorObjectHandle& handle)
    {
        if (!ImGui::IsItemClicked() || ImGui::IsItemToggledOpen()) return;
        auto& service = Vans::VansEditorSelectionService::Get();
        service.Apply(ImGui::GetIO().KeyCtrl ? Vans::EditorSelectionOperation::Toggle :
            ImGui::GetIO().KeyShift ? Vans::EditorSelectionOperation::Add : Vans::EditorSelectionOperation::Replace,
            {handle}, handle, "Hierarchy");
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) Vans::VansSceneViewCommands::RequestFrameSelection();
    };

    using Model=Vans::VansHierarchyViewModel;
    const auto treeRow=[&](const Model::Node& node)
    {
        ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_SpanAvailWidth|ImGuiTreeNodeFlags_OpenOnArrow|
            ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if(!node.HasChildren())flags|=ImGuiTreeNodeFlags_Leaf;
        if(IsSelectedHandle(node.handle))flags|=ImGuiTreeNodeFlags_Selected;
        const bool focusRequested=node.key==m_View->focusTarget;
        if(focusRequested)ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemOpen(m_View->model.IsExpanded(node.key),ImGuiCond_Always);
        const bool open=ImGui::TreeNodeEx(node.key.c_str(),flags,
            node.kind==Model::Kind::Socket?"[Socket] %s":"%s",node.name.c_str());
        if(node.HasChildren() && open!=m_View->model.IsExpanded(node.key))m_View->model.SetExpanded(node.key,open);
        if(focusRequested) {ImGui::SetScrollHereY(.5f);m_View->focusTarget.clear();}
        // 扁平绘制不使用 ImGui TreePush；父子键盘导航仍按模型中的稳定关系进行。
        if(ImGui::IsItemFocused() && !ImGui::IsItemToggledOpen())
        {
            if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow,false) && (!node.HasChildren() || !open))
                m_View->focusTarget=node.parent;
            else if(ImGui::IsKeyPressed(ImGuiKey_RightArrow,false) && open && !node.children.empty())
                m_View->focusTarget=m_View->model.Nodes()[node.children.front()].key;
        }
        revealRow(node.key);selectRow(node.handle);
    };
    const auto drawAnchor=[&](const Model::Node& node)
    {
        treeRow(node);
        if(ImGui::BeginPopupContextItem((node.key+"/context").c_str()))
        {
            if(ImGui::MenuItem("Create Empty Child"))createEmptyObject(ParentReferenceFromHandle(node.handle));
            ImGui::EndPopup();
        }
        if(ImGui::BeginDragDropTarget())
        {
            std::string child;
            if(AcceptSceneEntityDrop(child))
                if(auto parent=ParentReferenceFromHandle(node.handle))
                    ReparentDroppedEntity(runtimeSceneAPI,sceneInteractionAPI,child,std::move(parent),reparentPolicy);
            ImGui::EndDragDropTarget();
        }
    };
    const auto drawEntity=[&](const Model::Node& node)->bool
    {
        const auto& id=node.key;
        const auto& name=node.name;
        const auto& rowHandle=node.handle;
        treeRow(node);
            if (!id.empty() && ImGui::BeginDragDropSource())
            {
                m_View->dragSource=id;
                Vans::EditorObjectHandle handle;
                handle.domain = Vans::EditorObjectDomain::SceneEntity;
                handle.guid = id;
                handle.entityGuid = id;
                handle.displayName = name;
                handle.path = VansEditorWindow::ActiveDocumentToken();
                const std::string payload = Vans::SerializeEditorObjectHandle(handle);
                ImGui::SetDragDropPayload(Vans::VansObjectReferenceDragPayloadType,
                    payload.c_str(),
                    payload.size() + 1);
                ImGui::TextUnformatted(name.c_str());
                ImGui::EndDragDropSource();
            }
            if (!id.empty() && ImGui::BeginDragDropTarget())
            {
                if (const auto* payload = ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
                {
                    Vans::EditorObjectHandle asset;
                    if (Vans::TryDeserializeEditorObjectHandle(payload->Data, static_cast<std::size_t>(payload->DataSize), asset) &&
                        asset.domain == Vans::EditorObjectDomain::ProjectAsset && asset.assetType == Vans::EditorAPI::AssetType::Prefab)
                        VansEditorWindow::QueuePrefabPlacement(asset.guid, id, 0, 0, 0);
                }
                std::string droppedEntityGuid;
                if (AcceptSceneEntityDrop(droppedEntityGuid))
				{
					Vans::VansSceneParentReference parent;
					parent.kind = Vans::VansSceneParentKind::Entity;
					if (Vans::VansAssetGuid::TryParse(id, parent.entityGuid))
						ReparentDroppedEntity(runtimeSceneAPI, sceneInteractionAPI, droppedEntityGuid, std::move(parent), reparentPolicy);
				}
                ImGui::EndDragDropTarget();
            }

            auto deleteEntity = [&runtimeSceneAPI, &sceneInteractionAPI, entities, &id]()
            {
                if (id.empty())
                    return;

                if (const auto* doc = VansEditorWindow::GetSceneDocument())
                    if (!Vans::VansPrefabEditService::SourceAsset(*doc, id).empty())
                    { VansEditorWindow::QueuePrefabDelete(id); return; }
                for (std::size_t i = 0; i < entities->arrayItems.size(); ++i)
                {
                    const Vans::VansSerializedValue& entity = entities->arrayItems[i];
                    if (Vans::ReadSerializedStringField(entity, "id") != id)
                        continue;

                    Vans::VansSerializedValue removedEntity = entity;
                    std::vector<Vans::VansSerializedValue> runtimeEntities;
                    runtimeEntities.push_back(removedEntity);

                    std::vector<Vans::EditorAPI::RuntimeTransformSnapshot> promotedChildren;
                    for (const auto& child : entities->arrayItems)
                    {
                        const auto* parent = Vans::FindObjectField(child, "parent");
                        if (parent && Vans::ReadSceneParentEntityGuid(*parent) == id)
                            promotedChildren.push_back(sceneInteractionAPI.GetRuntimeTransform(
                                Vans::ReadSerializedStringField(child, "id"), Vans::EditorAPI::RuntimeTransformSpace::World));
                    }

                    auto destroyRuntimeEntity = [&runtimeSceneAPI, entityGuid = id](const Vans::VansSceneDocument&)
                    {
                        Vans::EditorAPI::RuntimeEntityDestroyRequest request;
                        request.entityGuid = entityGuid;
                        return runtimeSceneAPI.DestroyRuntimeEntity(request).destroyed;
                    };
                    auto createRuntimeEntity = [&runtimeSceneAPI, &sceneInteractionAPI, runtimeEntities, entityGuid = id](const Vans::VansSceneDocument& document)
                    {
                        Vans::EditorAPI::RuntimeSceneEntitiesCreateRequest request;
                        request.sceneEntities = runtimeEntities;
                        const Vans::EditorAPI::RuntimeSceneEntitiesCreateResult createResult =
                            runtimeSceneAPI.CreateRuntimeSceneEntities(request);
                        if (!createResult.created)
                        {
                            if (!createResult.message.empty())
                                VANS_LOG_WARN("[Hierarchy] Runtime delete undo create failed: "
                                    << createResult.message);
                            return false;
                        }

                        if (Vans::RestoreRuntimeChildHierarchy(sceneInteractionAPI, document, entityGuid))
                            return true;
                        runtimeSceneAPI.DestroyRuntimeEntity({entityGuid});
                        return false;
                    };

                    Vans::SceneEditLifecycleHooks hooks;
                    hooks.afterExecute = destroyRuntimeEntity;
                    hooks.afterUndo = createRuntimeEntity;
                    hooks.afterRedo = destroyRuntimeEntity;

                    if (auto* editService = VansEditorWindow::GetSceneEditService())
                    {
                        Vans::SceneEditResult result = editService->RemoveEntity(
                            id, promotedChildren, std::move(hooks));
                        if (!result)
                            VANS_LOG_ERROR("[Hierarchy] Delete failed: " << result.message);
                        else if (!result.preparing && !result.runtimeChangeApplied)
                            VansEditorWindow::ReloadCurrentSceneForEditing();
                    }
                    return;
                }
            };

            auto duplicateEntity = [&runtimeSceneAPI, &document, &id]()
            {
                if (id.empty())
                    return;
                auto* editService = VansEditorWindow::GetSceneEditService();
                if (!editService)
                    return;

                if (Vans::FindObjectField(document->AuthoringRootSnapshot(), "prefabInstances"))
                { VansEditorWindow::QueuePrefabDuplicate(id); return; }
                Vans::SceneEntityDuplicateResult duplicate =
                    Vans::DuplicateSceneEntitySubtree(*document, id);
                if (!duplicate)
                {
                    VANS_LOG_ERROR("[Hierarchy] Duplicate failed: " << duplicate.message);
                    return;
                }

                const std::string duplicatedRootGuid = duplicate.duplicatedRootGuid;
                std::vector<std::string> duplicatedEntityGuids;
                std::vector<Vans::VansSerializedValue> runtimeEntities;
                duplicatedEntityGuids.reserve(duplicate.entities.size());
                runtimeEntities.reserve(duplicate.entities.size());
                for (const Vans::VansSerializedValue& entity : duplicate.entities)
                {
                    duplicatedEntityGuids.push_back(Vans::ReadSerializedStringField(entity, "id"));
                    runtimeEntities.push_back(entity);
                }

                auto createRuntimeEntities = [&runtimeSceneAPI, runtimeEntities](const Vans::VansSceneDocument&)
                {
                    Vans::EditorAPI::RuntimeSceneEntitiesCreateRequest request;
                    request.sceneEntities = runtimeEntities;
                    const Vans::EditorAPI::RuntimeSceneEntitiesCreateResult result =
                        runtimeSceneAPI.CreateRuntimeSceneEntities(request);
                    if (!result.created && !result.message.empty())
                        VANS_LOG_WARN("[Hierarchy] Runtime duplicate create failed: " << result.message);
                    return result.created;
                };

                Vans::SceneEditLifecycleHooks hooks;
                hooks.afterExecute = [createRuntimeEntities, duplicatedRootGuid](const Vans::VansSceneDocument& candidate)
                {
                    if (!createRuntimeEntities(candidate))
                        return false;
                    Vans::VansEditorSelectionService::Get().SelectEntity(duplicatedRootGuid, "Hierarchy");
                    return true;
                };
                std::reverse(duplicatedEntityGuids.begin(), duplicatedEntityGuids.end());
                hooks.afterUndo = [&runtimeSceneAPI, entityGuids = std::move(duplicatedEntityGuids)](const Vans::VansSceneDocument&)
                {
                    return runtimeSceneAPI.DestroyRuntimeSceneEntities(entityGuids);
                };
                hooks.afterRedo = createRuntimeEntities;

                Vans::SceneEditResult editResult =
                    editService->AppendEntities(std::move(duplicate.entities), std::move(hooks));
                if (!editResult)
                {
                    VANS_LOG_ERROR("[Hierarchy] Duplicate failed: " << editResult.message);
                    return;
                }
                if (!editResult.preparing && !editResult.runtimeChangeApplied)
                    VansEditorWindow::ReloadCurrentSceneForEditing();
            };

            const bool isSelected = (Vans::VansEditorSelectionService::Get().EntityGuid() == id);
            if (ImGui::BeginPopupContextItem(id.c_str()))
            {
                if (ImGui::MenuItem("Create Empty Child"))
                {
					Vans::VansSceneParentReference parent;
					parent.kind = Vans::VansSceneParentKind::Entity;
					if (Vans::VansAssetGuid::TryParse(id, parent.entityGuid))
						createEmptyObject(parent);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Duplicate"))
                {
                    duplicateEntity();
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                    return false;
                }
                if (ImGui::MenuItem("Delete"))
                {
                    deleteEntity();
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                    return false;
                }
                ImGui::EndPopup();
            }

            if (isSelected && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
                ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                deleteEntity();
                return false;
            }

        return true;
    };
    const auto& rows=m_View->model.VisibleRows();
    const auto& style = ImGui::GetStyle();
    if (m_View->widthDirty || m_View->measuredFont != ImGui::GetFont() ||
        m_View->measuredFontSize != ImGui::GetFontSize() || m_View->measuredIndent != style.IndentSpacing ||
        m_View->measuredPadding != style.FramePadding.x)
    {
        m_View->contentWidth = 0;
        for (const auto& row : rows)
        {
            const auto& node = m_View->model.Nodes()[row.node];
            const float prefix = node.kind == Model::Kind::Socket ? ImGui::CalcTextSize("[Socket] ").x : 0;
            m_View->contentWidth = std::max(m_View->contentWidth, row.depth * style.IndentSpacing +
                ImGui::GetFontSize() + style.FramePadding.x * 2 + prefix + ImGui::CalcTextSize(node.name.c_str()).x);
        }
        m_View->measuredFont = ImGui::GetFont();
        m_View->measuredFontSize = ImGui::GetFontSize();
        m_View->measuredIndent = style.IndentSpacing;
        m_View->measuredPadding = style.FramePadding.x;
        m_View->widthDirty = false;
    }
    // 与 Console 的范围保留方式一致，长名称离开视窗后横向滚动范围仍然稳定。
    const auto rowsOrigin = ImGui::GetCursorPos();
    ImGui::Dummy(ImVec2(m_View->contentWidth, 0));
    ImGui::SetCursorPos(rowsOrigin);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()),ImGui::GetTextLineHeightWithSpacing());
    const auto includeKey=[&](const std::string& key)
    {
        if(auto row=m_View->model.FindVisibleRow(key))clipper.IncludeItemByIndex(static_cast<int>(*row));
    };
    includeKey(m_View->revealTarget);
    includeKey(m_View->focusTarget);
    for(const auto& object:Vans::VansEditorSelectionService::Get().Snapshot().objects)
        includeKey(Model::ObjectKey(object));
    if(ImGui::GetDragDropPayload())includeKey(m_View->dragSource);
    else m_View->dragSource.clear();
    bool continueDrawing=true;
    while(continueDrawing && clipper.Step())
        for(int index=clipper.DisplayStart;index<clipper.DisplayEnd;++index)
        {
            const auto& row=rows[static_cast<std::size_t>(index)];
            const auto& node=m_View->model.Nodes()[row.node];
            const float indent=row.depth*ImGui::GetStyle().IndentSpacing;
            if(indent>0)ImGui::Indent(indent);
            if(node.kind==Model::Kind::Entity)continueDrawing=drawEntity(node);
            else drawAnchor(node);
            if(indent>0)ImGui::Unindent(indent);
            if(!continueDrawing)break;
        }
    clipper.End();
    ImGui::InvisibleButton("HierarchyEmptyDrop", ImVec2(-1, std::max(32.0f, ImGui::GetContentRegionAvail().y)));
    if (ImGui::BeginDragDropTarget())
    {
        if (const auto* payload = ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
        {
            Vans::EditorObjectHandle asset;
            if (Vans::TryDeserializeEditorObjectHandle(payload->Data, static_cast<std::size_t>(payload->DataSize), asset) &&
                asset.domain == Vans::EditorObjectDomain::ProjectAsset && asset.assetType == Vans::EditorAPI::AssetType::Prefab)
                VansEditorWindow::QueuePrefabPlacement(asset.guid, {}, 0, 0, 0);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::End();
}
}
