#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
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
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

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
        Vans::VansEditorSelectionService::Get().SelectEntity(childGuid, "HierarchyReparent");
    }
}
}


struct VansHierachuWindow::View
{
    Vans::VansHierarchyViewModel model;
    std::string documentToken, revealTarget, dragSource, focusTarget, search;
    float contentWidth = 0, measuredFontSize = 0, measuredIndent = 0, measuredCaptionOffset = 0;
    ImFont* measuredFont = nullptr;
    ImVec2 scroll{};
    bool widthDirty = true, restoreScroll = true, prefabStage = false;
};
VansHierachuWindow::VansHierachuWindow() : m_View(std::make_unique<View>()) {}
VansHierachuWindow::~VansHierachuWindow() = default;

void VansHierachuWindow::Update(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
    VANS_PROFILE_SCOPE("Editor::HierarchyUpdate", Vans::ProfileCategory::Editor);
    const auto token=VansEditorWindow::ActiveDocumentToken();
    const bool prefabStage = VansEditorWindow::HasPrefabSession();
    bool restoredSceneView = false;
    if (m_View->documentToken != token || m_View->prefabStage != prefabStage)
    {
        restoredSceneView = !prefabStage && m_SuspendedSceneView &&
            m_SuspendedSceneView->documentToken == token;
        if (restoredSceneView)
        {
            m_View = std::move(m_SuspendedSceneView);
            m_View->restoreScroll = true;
        }
        else
        {
            if (prefabStage && !m_View->prefabStage && !m_View->documentToken.empty())
            {
                m_View->focusTarget.clear();
                m_View->revealTarget.clear();
                m_View->dragSource.clear();
                m_SuspendedSceneView = std::move(m_View);
            }
            else if (!prefabStage)
                m_SuspendedSceneView.reset();
            m_View = std::make_unique<View>();
            m_View->documentToken = token;
            m_View->prefabStage = prefabStage;
        }
        m_SelectionRevision = 0;
    }
    const auto* document=VansEditorWindow::GetSceneDocument();
    const bool documentChanged = m_View->model.SetDocument(
        document ? document->CreateSnapshot() : Vans::SceneDocumentSnapshot{});
    auto& selectionService = Vans::VansEditorSelectionService::Get();
    if (documentChanged && document)
    {
        // 使用已发布的作者快照；等待中的结构编辑可能失败。
        const auto& selection = selectionService.Snapshot();
        std::vector<Vans::EditorObjectHandle> missing;
        for (const auto& object : selection.objects)
        {
            if (object.domain != Vans::EditorObjectDomain::SceneEntity &&
                object.domain != Vans::EditorObjectDomain::SceneSubObject)
                continue;
            const auto& owner = object.entityGuid.empty() ? object.guid : object.entityGuid;
            if (!m_View->model.ContainsEntity(owner))
                missing.push_back(object);
        }
        if (!missing.empty())
        {
            const auto active = selection.active;
            selectionService.Apply(Vans::EditorSelectionOperation::Remove, missing, active, "SceneObjectRemoved");
        }
    }
    const auto& selection = selectionService.Snapshot();
    if(selection.revision!=m_SelectionRevision)
    {
        m_SelectionRevision=selection.revision;
        // 点击的行已经可见。创建或改挂后，由 Reveal 展开新位置的父链。
        m_View->revealTarget=(restoredSceneView || selection.source=="Hierarchy")?std::string{}:
            Vans::VansHierarchyViewModel::ObjectKey(selection.active);
    }
    Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
    Vans::EditorAPI::SceneSkeletonHierarchySnapshot skeletons;
    const bool filtering = m_View->model.IsFiltering();
    if (filtering && !m_View->model.AnimationEntities().empty())
    {
        // One traversal covers collapsed anchors and entities attached to them.
        skeletons = animationAPI.GetSceneSkeletonHierarchy({});
    }
    else
    {
        for (const auto& owner : m_View->model.AnimationEntities())
            if (m_View->model.IsExpanded(owner) || !m_View->revealTarget.empty())
            {
                auto value = animationAPI.GetSceneSkeletonHierarchy(owner);
                for (auto& rig : value.rigs)
                    skeletons.rigs.push_back(std::move(rig));
            }
    }
    m_View->model.SetSkeletons(std::move(skeletons));
    if (!filtering && !m_View->revealTarget.empty())
        m_View->model.Reveal(m_View->revealTarget);
    if (m_View->model.UpdateVisibleRows()) m_View->widthDirty = true;
}

void VansHierachuWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IPlayModeEditorAPI& playModeAPI = editorAPI;
	Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI;
    Vans::EditorAPI::ISceneInteractionEditorAPI& sceneInteractionAPI = editorAPI;
    VANS_PROFILE_SCOPE("Editor::HierarchyWindow", Vans::ProfileCategory::Editor);
    if (!ImGui::Begin("Hierarchy"))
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
        ImGui::TextDisabled(u8"未加载场景");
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
        Vans::VansEditorSelectionService::Get().SelectEntity(result.entityGuid, "HierarchyCreate");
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

    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##HierarchyFilter", u8"搜索场景对象…", &m_View->search,
        ImGuiInputTextFlags_EscapeClearsAll))
    {
        m_View->model.SetFilter(m_View->search);
        m_View->focusTarget.clear();
        if (m_View->model.UpdateVisibleRows())
            m_View->widthDirty = true;
    }

    if (ImGui::Button(u8"+ 创建"))
        ImGui::OpenPopup("HierarchyCreateMenu");
    static constexpr const char* reparentPolicyLabels[] = {
        u8"保持世界变换", u8"保持局部变换", u8"对齐父对象"
    };
    static constexpr Vans::ReparentTransformPolicy reparentPolicies[] = {
        Vans::ReparentTransformPolicy::KeepWorld,
        Vans::ReparentTransformPolicy::KeepLocal,
        Vans::ReparentTransformPolicy::Snap
    };
    static int reparentPolicyIndex = 0;
    const float policyWidth = 116.0f * VansEditorTheme::ContentScale();
    VansEditorWidgets::SameLineIfFits(policyWidth);
    ImGui::SetNextItemWidth(std::min(policyWidth, ImGui::GetContentRegionAvail().x));
    ImGui::Combo("##HierarchyReparentPolicy", &reparentPolicyIndex,
        reparentPolicyLabels, IM_ARRAYSIZE(reparentPolicyLabels));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(u8"拖放对象到新父节点时的变换处理");
    const auto reparentPolicy = reparentPolicies[reparentPolicyIndex];
    if (ImGui::BeginPopup("HierarchyCreateMenu"))
    {
        if (VansEditorWidgets::MenuItem("Empty Object", u8"空对象"))
            createEmptyObject(std::nullopt);
		if (VansEditorWidgets::BeginMenu("Visual Effects", u8"视觉效果"))
		{
			if (VansEditorWidgets::MenuItem("Local Volumetric Fog", u8"局部体积雾"))
				createLocalVolumetricFog();
			ImGui::EndMenu();
		}

		const std::optional<Vans::VansSceneParentReference> selectedParent =
			ParentReferenceFromHandle(
				Vans::VansEditorSelectionService::Get().Snapshot().active);
        ImGui::BeginDisabled(!selectedParent);
        if (VansEditorWidgets::MenuItem("Empty Child", u8"空子对象"))
            createEmptyObject(selectedParent);
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    const ImVec2 header = ImGui::GetCursorScreenPos();
    const ImVec2 headerSize(ImGui::GetContentRegionAvail().x, VansEditorTheme::Metrics().rowHeight);
    auto* drawList = ImGui::GetWindowDrawList();
    const auto headerEnd = ImVec2(header.x + headerSize.x, header.y + headerSize.y);
    drawList->AddRectFilled(header, headerEnd, VansEditorTheme::ColorU32(VansEditorColor::Surface2));
    drawList->AddRect(header, headerEnd, VansEditorTheme::ColorU32(VansEditorColor::ControlBorder));
    drawList->AddText(ImVec2(header.x + ImGui::GetStyle().FramePadding.x,
        header.y + (headerSize.y - ImGui::GetFontSize()) * 0.5f),
        VansEditorTheme::ColorU32(VansEditorColor::Text), u8"名称");
    ImGui::Dummy(headerSize);
    if (m_View->restoreScroll)
        ImGui::SetNextWindowScroll(m_View->scroll);
    VansEditorWidgets::VansScrollableBody tree("##HierarchyRows", 0.0f, ImGuiWindowFlags_HorizontalScrollbar);

    if (VansEditorWidgets::IconSelectable("Scene Settings", u8"场景设置", VansEditorIcon::Scene,
        Vans::VansEditorSelectionService::Get().IsSceneSelected()))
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
    const auto selectRow = [&](const Vans::EditorObjectHandle& handle, bool mouseSelected)
    {
        auto& service = Vans::VansEditorSelectionService::Get();
        service.Apply(ImGui::GetIO().KeyCtrl ? Vans::EditorSelectionOperation::Toggle :
            ImGui::GetIO().KeyShift ? Vans::EditorSelectionOperation::Add : Vans::EditorSelectionOperation::Replace,
            {handle}, handle, "Hierarchy");
        if (mouseSelected && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            Vans::VansSceneViewCommands::RequestFrameSelection();
    };

    using Model=Vans::VansHierarchyViewModel;
    const auto& rows = m_View->model.VisibleRows();
    const bool filtering = m_View->model.IsFiltering();
    const bool canNavigate = ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsAnyItemActive() && !ImGui::GetDragDropPayload();
    const auto focusTarget = std::exchange(m_View->focusTarget, {});
    const auto labelPrefix = [](Model::Kind kind) {
        return kind == Model::Kind::Socket ? "[Socket] " : "";
    };
    const auto treeRow=[&](const Model::Node& node)
    {
        const auto rowIndex = m_View->model.FindVisibleRow(node.key);
        const bool hasChildren = filtering
            ? rowIndex && rows[*rowIndex].hasFilteredChildren
            : node.HasChildren();
        const bool expanded = filtering ? hasChildren : m_View->model.IsExpanded(node.key);
        ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_SpanAvailWidth|ImGuiTreeNodeFlags_OpenOnArrow|
            ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
        const bool selected=IsSelectedHandle(node.handle);
        if(selected)flags|=ImGuiTreeNodeFlags_Selected;
        ImGui::SetNextItemOpen(expanded, ImGuiCond_Always);
        if(selected) ImGui::PushStyleColor(ImGuiCol_HeaderHovered,VansEditorTheme::Color(VansEditorColor::AccentSoft));
        const std::string socketCaption = node.kind == Model::Kind::Socket
            ? labelPrefix(node.kind) + node.name : std::string{};
        const char* caption = socketCaption.empty() ? node.name.c_str() : socketCaption.c_str();
        const bool open = VansEditorWidgets::IconTreeNode(node.key.c_str(), caption, node.icon, flags);
        if(selected) ImGui::PopStyleColor();
        const auto itemId = ImGui::GetItemID();
        const auto* context = ImGui::GetCurrentContext();
        const bool mouseSelected = ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen();
        // A mouse-focused row can activate before ImGui starts drawing its navigation highlight.
        const bool keyboardSelected = canNavigate && ImGui::IsItemFocused() &&
            (context->NavActivatePressedId == itemId || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false));
        const bool focusRequested = canNavigate && node.key == focusTarget;
        if (mouseSelected || focusRequested)
            ImGui::SetFocusID(itemId, ImGui::GetCurrentWindow());
        if (focusRequested)
        {
            ImGui::NavRestoreHighlightAfterMove();
            ImGui::SetScrollHereY(0.5f);
        }
        if (keyboardSelected)
            ImGui::NavRestoreHighlightAfterMove();
        // The clipped rows have no ImGui TreePush relationship. Use the visible
        // order for vertical movement and the model's links for parent/child movement.
        bool arrowHandled = false;
        if (canNavigate && !focusRequested && rowIndex && ImGui::IsItemFocused())
        {
            const auto index = *rowIndex;
            const auto focusRow = [&](std::size_t target) {
                m_View->focusTarget = m_View->model.Nodes()[rows[target].node].key;
            };
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))
            {
                arrowHandled = true;
                if (hasChildren && expanded && !filtering)
                    m_View->model.SetExpanded(node.key, false);
                else if (m_View->model.FindVisibleRow(node.parent))
                    m_View->focusTarget = node.parent;
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false))
            {
                arrowHandled = true;
                if (hasChildren && !expanded)
                    m_View->model.SetExpanded(node.key, true);
                else if (index + 1 < rows.size() && rows[index + 1].depth == rows[index].depth + 1)
                    focusRow(index + 1);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
            {
                arrowHandled = true;
                if (index > 0) focusRow(index - 1);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
            {
                arrowHandled = true;
                if (index + 1 < rows.size()) focusRow(index + 1);
            }
        }
        if (arrowHandled)
            ImGui::NavMoveRequestCancel();
        else if (!filtering && hasChildren && open != expanded)
            m_View->model.SetExpanded(node.key, open);
        revealRow(node.key);
        if (mouseSelected || keyboardSelected)
            selectRow(node.handle, mouseSelected);
    };
    const auto drawAnchor=[&](const Model::Node& node)
    {
        treeRow(node);
        if(ImGui::BeginPopupContextItem((node.key+"/context").c_str()))
        {
            if (VansEditorWidgets::MenuItem("Create Empty Child", u8"创建空子对象"))
                createEmptyObject(ParentReferenceFromHandle(node.handle));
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
                    if (Vans::VansPrefabEditService::InspectInstance(*doc, id).isInstanceRoot)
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

                        if (Vans::RestoreRuntimeChildHierarchy(sceneInteractionAPI, document.CreateSnapshot(), entityGuid))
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
                if (VansEditorWidgets::MenuItem("Create Empty Child", u8"创建空子对象"))
                {
					Vans::VansSceneParentReference parent;
					parent.kind = Vans::VansSceneParentKind::Entity;
					if (Vans::VansAssetGuid::TryParse(id, parent.entityGuid))
						createEmptyObject(parent);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::Separator();
                if (VansEditorWidgets::MenuItem("Duplicate", u8"复制对象"))
                {
                    duplicateEntity();
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                    return false;
                }
                if (VansEditorWidgets::MenuItem("Delete", u8"删除"))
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
    if (filtering && rows.empty())
        ImGui::TextDisabled(u8"没有匹配的场景对象");
    const auto& style = ImGui::GetStyle();
    const float labelStart = VansEditorWidgets::IconTreeCaptionOffset();
    if (m_View->widthDirty || m_View->measuredFont != ImGui::GetFont() ||
        m_View->measuredFontSize != ImGui::GetFontSize() || m_View->measuredIndent != style.IndentSpacing ||
        m_View->measuredCaptionOffset != labelStart)
    {
        m_View->contentWidth = 0;
        const float socketPrefix = ImGui::CalcTextSize(labelPrefix(Model::Kind::Socket)).x;
        for (const auto& row : rows)
        {
            const auto& node = m_View->model.Nodes()[row.node];
            const float prefix = node.kind == Model::Kind::Socket ? socketPrefix : 0.0f;
            m_View->contentWidth = std::max(m_View->contentWidth, row.depth * style.IndentSpacing +
                labelStart + prefix + ImGui::CalcTextSize(node.name.c_str()).x);
        }
        m_View->measuredFont = ImGui::GetFont();
        m_View->measuredFontSize = ImGui::GetFontSize();
        m_View->measuredIndent = style.IndentSpacing;
        m_View->measuredCaptionOffset = labelStart;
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
    includeKey(focusTarget);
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
    if (m_View->restoreScroll)
    {
        // 子窗口第一次 Begin 仍依据上个文档的内容尺寸裁切滚动范围。
        ImGui::SetScrollX(m_View->scroll.x);
        ImGui::SetScrollY(m_View->scroll.y);
        m_View->restoreScroll = false;
    }
    else
        m_View->scroll = ImVec2(ImGui::GetScrollX(), ImGui::GetScrollY());
    tree.Close();
    ImGui::End();
}
}
