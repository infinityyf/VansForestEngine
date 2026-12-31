#include "../VansEditorAssetIconCatalog.h"
#include "../VansEditorIconPainter.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "VansProjectWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../AuthoringCore/VansEditorObjectReference.h"
#include "../../SceneCore/VansSceneDocumentLoader.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../../EngineAPILayer/Public/IAssetAuthoringEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../Util/VansLog.h"
#include "../VansEditorSelectionService.h"
#include "imgui.h"
#include <filesystem>
#include <algorithm>
#include <functional>
#include <string>

void VansGraphics::VansProjectWindow::RequestAssetCreation(
    Vans::EditorAPI::ProjectAssetCreationKind kind)
{
    m_PendingAssetCreation = kind;
    m_HasPendingAssetCreation = true;
}

void VansGraphics::VansProjectWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = editorAPI;
	Vans::EditorAPI::IAssetEditorAPI& assetAPI = editorAPI;
    DrawProjectContents(assetAuthoringAPI, assetAPI);
}

const VansGraphics::VansProjectWindow::DirectoryView& VansGraphics::VansProjectWindow::ReadDirectoryView(
    Vans::EditorAPI::IAssetEditorAPI& assetAPI, const std::filesystem::path& path)
{
    auto snapshot = assetAPI.GetProjectDirectorySnapshot(path);
    auto& view = m_DirectoryViews[path];
    if (view.snapshot != snapshot)
    {
        DirectoryView replacement;
        replacement.snapshot = std::move(snapshot);
        replacement.files.reserve(replacement.snapshot->entries.size());
        for (std::size_t index = 0; index < replacement.snapshot->entries.size(); ++index)
            (replacement.snapshot->entries[index].directory ? replacement.folders : replacement.files).push_back(index);
        view = std::move(replacement);
    }
    view.lastUsedFrame = m_DirectoryViewFrame;
    return view;
}

std::filesystem::path VansGraphics::VansProjectWindow::ResolveAssetCreationDirectory(
    const Vans::EditorAPI::ProjectBrowserRootSnapshot& root) const
{
    if (!root.projectLoaded || root.rootPath.empty())
        return {};

    return m_CurrentDirectory.empty() ? std::filesystem::path(root.rootPath) : m_CurrentDirectory;
}

void VansGraphics::VansProjectWindow::ProcessAssetCreation(
    Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
    const Vans::EditorAPI::ProjectBrowserRootSnapshot& root)
{
    if (!m_HasPendingAssetCreation)
        return;
    const Vans::EditorAPI::ProjectAssetCreationKind request = m_PendingAssetCreation;
    m_HasPendingAssetCreation = false;

    const std::filesystem::path targetDirectory = ResolveAssetCreationDirectory(root);
    if (targetDirectory.empty())
    {
        VANS_LOG_ERROR("[Asset] Open a project and select a valid asset folder before creating an asset");
        return;
    }

    if (request == Vans::EditorAPI::ProjectAssetCreationKind::Timeline ||
        request == Vans::EditorAPI::ProjectAssetCreationKind::AnimatorController)
    {
        m_DialogAssetKind = request;
        m_CreationDirectory = targetDirectory;
        m_CreationStatus.clear();
        m_OpenCreationPopup = true;
        return;
    }

    Vans::EditorAPI::ProjectAssetCreateRequest createRequest;
    createRequest.directoryPath = targetDirectory.string();
    createRequest.kind = request;
    const Vans::EditorAPI::ProjectAssetCreateResult creation =
        assetAuthoringAPI.CreateProjectAsset(createRequest);
    if (!creation.success)
    {
        VANS_LOG_ERROR("[Asset] " << (creation.message.empty()
            ? "Project asset creation failed" : creation.message));
        return;
    }

    const std::filesystem::path createdPath(creation.assetPath);
    Vans::VansEditorSelectionService::Get().SelectAsset(createdPath, "ProjectWindow");
    if (request == Vans::EditorAPI::ProjectAssetCreationKind::Particle)
        VansEditorWindow::OpenAssetForAuthoring(createdPath.string());
    else if (request == Vans::EditorAPI::ProjectAssetCreationKind::BoneMask)
        VansEditorWindow::OpenAnimationAsset(createdPath.string());
	else if (Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(
		Vans::VansAssetDatabase::Classify(createdPath)))
		VansEditorWindow::OpenAssetForAuthoring(createdPath.string());
    VANS_LOG("[Asset] Created " << createdPath.string());
}

void VansGraphics::VansProjectWindow::DrawCreationPopup(
    Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
    Vans::EditorAPI::IAssetEditorAPI& assetAPI)
{
    using namespace Vans::EditorAPI;
    const bool animator = m_DialogAssetKind == ProjectAssetCreationKind::AnimatorController;
    const char* title = animator ? "Create Animator" : "Create Timeline";
    if (m_OpenCreationPopup)
    {
        ImGui::OpenPopup(title);
        m_OpenCreationPopup = false;
        m_AnimationRigs.clear();
        m_SelectedRigGuid.clear();
        if (animator)
        {
            m_AnimationRigs = assetAPI.QueryAssets({AssetType::AnimationRig});
            if (m_AnimationRigs.size() == 1)
                m_SelectedRigGuid = m_AnimationRigs.front().guid;
        }
    }

    VansEditorWidgets::PrepareCompactPopup(true);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    VansEditorWidgets::PanelHeader(animator ? u8"创建动画控制器" : u8"创建 Timeline",
        animator ? VansEditorIcon::Node : VansEditorIcon::Timeline);
    if (animator)
    {
        const auto selected = std::find_if(m_AnimationRigs.begin(), m_AnimationRigs.end(),
            [&](const auto& rig) { return rig.guid == m_SelectedRigGuid; });
        const char* label = selected == m_AnimationRigs.end() ? "Select a rig" : selected->name.c_str();
        if (VansEditorWidgets::VansPropertyCombo combo("Animation Rig", label, 0, u8"动画骨架"); combo)
        {
            for (const auto& rig : m_AnimationRigs)
            {
                ImGui::PushID(rig.guid.c_str());
                if (ImGui::Selectable(rig.relativePath.c_str(), rig.guid == m_SelectedRigGuid))
                {
                    m_SelectedRigGuid = rig.guid;
                    m_CreationStatus.clear();
                }
                ImGui::PopID();
            }
        }
        if (m_AnimationRigs.empty())
            ImGui::TextWrapped(u8"项目中没有可用的动画骨架。");
    }
    else
    {
        if (VansEditorWidgets::PropertyRow(u8"名称", [&] {
            return ImGui::InputText("Name", m_TimelineName, sizeof(m_TimelineName)); }))
            m_CreationStatus.clear();
    }

    if (!m_CreationStatus.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
        ImGui::TextWrapped("%s", m_CreationStatus.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::BeginDisabled(animator && m_SelectedRigGuid.empty());
    if (VansEditorWidgets::HistoryButton("Create", u8"创建"))
    {
        ProjectAssetCreateRequest request;
        request.directoryPath = m_CreationDirectory.string();
        request.kind = m_DialogAssetKind;
        if (animator)
            request.animationRigGuid = m_SelectedRigGuid;
        else
            request.name = m_TimelineName;

        const auto creation = assetAuthoringAPI.CreateProjectAsset(request);
        if (!creation.success)
            m_CreationStatus = creation.message;
        else
        {
            Vans::VansEditorSelectionService::Get().SelectAsset(creation.assetPath, "ProjectWindow");
            VansEditorWindow::OpenAssetForAuthoring(creation.assetPath);
            VANS_LOG("[Asset] Created " << creation.assetPath);
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndDisabled();
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
    if (VansEditorWidgets::HistoryButton("Cancel", u8"取消"))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void VansGraphics::VansProjectWindow::DrawProjectContents(
	Vans::EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI,
	Vans::EditorAPI::IAssetEditorAPI& assetAPI)
{
    // -------------------------------------------------------------------------
    // Project 窗口 (资源浏览器)
    // -------------------------------------------------------------------------
    {

        // Determine the browsing root: project directory when loaded,
        // otherwise fall back to the engine's EngineAssets directory.
        const Vans::EditorAPI::ProjectBrowserRootSnapshot root = assetAuthoringAPI.GetProjectBrowserRoot();
        const std::string& rootPath = root.rootPath;
        const std::string& rootLabel = root.rootLabel;

        // 项目切换后立即丢弃旧目录，避免全局 Asset 菜单在旧项目中创建资产。
        if (m_CachedRootPath != rootPath)
        {
            m_CachedRootPath = rootPath;
            m_CurrentDirectory = root.projectLoaded ? root.assetsRootPath : rootPath;
            m_DirectoryViews.clear();
            m_AssetDrag.reset();
        }
        ++m_DirectoryViewFrame;
        // 只保留最近实际访问的目录视图；失效判断仍由原 API 的不可变快照负责。
        for (auto entry = m_DirectoryViews.begin(); entry != m_DirectoryViews.end();)
            if (entry->second.lastUsedFrame + 1 < m_DirectoryViewFrame) entry = m_DirectoryViews.erase(entry);
            else ++entry;

        auto acceptPrefabCreation = [&](const std::filesystem::path& directory)
        {
            if (!root.projectLoaded || !ImGui::BeginDragDropTarget()) return;
            if (const auto* payload = ImGui::AcceptDragDropPayload(Vans::VansObjectReferenceDragPayloadType))
            {
                Vans::EditorObjectHandle object;
                if (Vans::TryDeserializeEditorObjectHandle(payload->Data, static_cast<std::size_t>(payload->DataSize), object) &&
                    object.domain == Vans::EditorObjectDomain::SceneEntity)
                    VansEditorWindow::QueuePrefabCreation(object.entityGuid, directory.string(), object.path);
            }
            ImGui::EndDragDropTarget();
        };

        const bool foldersVisible = ImGui::Begin("Asset Folders");
        if (foldersVisible)
        {
        ImGui::BeginChild("LeftPanel", ImVec2(0, 0), false);

        std::function<void(const std::filesystem::path&)> renderTree = [&](const std::filesystem::path& path) {
            const auto& view = ReadDirectoryView(assetAPI, path);
            const auto& page = view.snapshot;
            if (!page->error.empty()) {
                ImGui::TextDisabled("%s", page->error.c_str());
                return;
            }
            for (const auto index : view.folders) {
                const auto& entry = page->entries[index];
                ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
                if (entry.path == m_CurrentDirectory) flags |= ImGuiTreeNodeFlags_Selected;
                if (entry.path == std::filesystem::path(root.assetsRootPath)) flags |= ImGuiTreeNodeFlags_DefaultOpen;
                const bool selected = (flags & ImGuiTreeNodeFlags_Selected) != 0;
                if (selected) ImGui::PushStyleColor(ImGuiCol_HeaderHovered,VansEditorTheme::Color(VansEditorColor::AccentSoft));
                const bool open = ImGui::TreeNodeEx(entry.name.c_str(), flags, "      %s", entry.name.c_str());
                if (selected) ImGui::PopStyleColor();
                const auto folderOrigin=ImGui::GetItemRectMin();
                DrawEditorIcon(VansEditorIcon::Folder,
                    ImVec2(folderOrigin.x+ImGui::GetTreeNodeToLabelSpacing(),folderOrigin.y),ImGui::GetTextLineHeight());
                acceptPrefabCreation(entry.path);
                if (ImGui::IsItemClicked())
                    m_CurrentDirectory = entry.path;
                if (open) {
                    renderTree(entry.path);
                    ImGui::TreePop();
                }
            }
        };

        if (!rootPath.empty()) {
            const bool open = ImGui::TreeNodeEx(rootLabel.c_str(),
                ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                "      %s", rootLabel.c_str());
            const auto folderOrigin=ImGui::GetItemRectMin();
            DrawEditorIcon(VansEditorIcon::Folder,
                ImVec2(folderOrigin.x+ImGui::GetTreeNodeToLabelSpacing(),folderOrigin.y),ImGui::GetTextLineHeight());
            if (ImGui::IsItemClicked())
                m_CurrentDirectory = rootPath;
            if (open) {
                renderTree(rootPath);
                ImGui::TreePop();
            }
        }
        ImGui::EndChild();
        }
        ImGui::End();

        const bool contentVisible = ImGui::Begin("Project");
        if (!contentVisible)
        {
            // 保持创建对话框原有 RightPanel ID 上下文，隐藏时仍消费菜单命令。
            ImGui::BeginChild("RightPanel", ImVec2(0, 0), false);
            ProcessAssetCreation(assetAuthoringAPI, root);
            DrawCreationPopup(assetAuthoringAPI, assetAPI);
            ImGui::EndChild();
            ImGui::End();
            return;
        }

        ImGui::TextDisabled("%s", m_CurrentDirectory.string().c_str());

        // Right Panel: File List
        ImGui::BeginChild("RightPanel", ImVec2(0, 0), false);

        ProcessAssetCreation(assetAuthoringAPI, root);
        DrawCreationPopup(assetAuthoringAPI, assetAPI);

        const float cellSize = VansEditorTheme::Metrics().assetTileWidth + ImGui::GetStyle().ItemSpacing.x;
        const float panelWidth = ImGui::GetContentRegionAvail().x;
        const int columnCount = std::max(1, static_cast<int>(panelWidth / cellSize));

        const auto& view = ReadDirectoryView(assetAPI, m_CurrentDirectory);
        const auto& page = view.snapshot;
        if (!page->error.empty())
            ImGui::TextWrapped("%s", page->error.c_str());

        if (ImGui::BeginTable("ProjectAssets", columnCount))
        {
            ImGuiListClipper clipper;
            const int rowCount = static_cast<int>((view.files.size() + columnCount - 1) / columnCount);
            clipper.Begin(rowCount, VansEditorTheme::Metrics().assetTileHeight + ImGui::GetStyle().CellPadding.y * 2);
            if (m_AssetDrag)
            {
                const auto* payload = ImGui::GetDragDropPayload();
                if (!payload || payload->SourceId != m_AssetDrag->itemId) m_AssetDrag.reset();
                else
                {
                    if (m_AssetDrag->page.lock() != page)
                    {
                        const auto found = std::find_if(view.files.begin(), view.files.end(), [&](std::size_t index) {
                            return page->entries[index].path == m_AssetDrag->path;
                        });
                        if (found == view.files.end()) m_AssetDrag.reset();
                        else { m_AssetDrag->index = static_cast<std::size_t>(found - view.files.begin()); m_AssetDrag->page = page; }
                    }
                    // 拖拽源离开可见区仍需保活原 item；目录发布后按同一路径重新定位。
                    if (m_AssetDrag) clipper.IncludeItemByIndex(static_cast<int>(m_AssetDrag->index / columnCount));
                }
            }
            while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                ImGui::TableNextRow();
                for (int column = 0; column < columnCount; ++column)
                {
                const std::size_t index = static_cast<std::size_t>(row) * columnCount + column;
                if (index >= view.files.size()) break;
                const auto& entry = page->entries[view.files[index]];

                ImGui::TableSetColumnIndex(column);
                ImGui::PushID(entry.name.c_str());
                if (VansEditorAssetIconCatalog::Tile(entry.name.c_str(), entry.stem.c_str(),
                    entry.extension.c_str(), entry.type,
                    Vans::VansEditorSelectionService::Get().AssetPath() == entry.path))
                {
                    Vans::VansEditorSelectionService::Get().SelectAsset(entry.path, "ProjectWindow");
                }

                const auto itemId = ImGui::GetItemID();
                if (root.projectLoaded && !entry.assetGuid.empty() && ImGui::BeginDragDropSource())
                {
                    m_AssetDrag = AssetDrag{page, entry.path, index, itemId};
                    Vans::EditorObjectHandle handle;
                    handle.domain = Vans::EditorObjectDomain::ProjectAsset;
                    handle.guid = entry.assetGuid;
                    handle.path = entry.path.string();
                    handle.displayName = entry.name;
                    handle.assetType = entry.type;
                    const std::string payload = Vans::SerializeEditorObjectHandle(handle);
                    ImGui::SetDragDropPayload(Vans::VansObjectReferenceDragPayloadType,
                        payload.c_str(), payload.size() + 1);
                    ImGui::TextUnformatted(entry.name.c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::IsItemHovered())
                {
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        if (entry.type == Vans::EditorAPI::AssetType::UIScreen ||
                            entry.type == Vans::EditorAPI::AssetType::UIComponent ||
                            entry.type == Vans::EditorAPI::AssetType::UIXaml)
                            VansEditorWindow::OpenUIAssetPreview(entry.path);
                        else if (entry.opensAuthoring)
                            VansEditorWindow::OpenAssetForAuthoring(entry.path.string());
                        else if (Vans::VansSceneDocumentLoader::IsSceneDocumentFile(entry.path))
                            VansEditorWindow::RequestSceneLoad(entry.path.string());
                    }
                    ImGui::SetTooltip("%s", entry.name.c_str());
                }
                if (root.projectLoaded && entry.assetGuid.empty() && entry.type != Vans::EditorAPI::AssetType::Unknown &&
                    ImGui::BeginPopupContextItem("AssetActions"))
                {
                    if (ImGui::MenuItem("Import"))
                    {
                        const auto result = assetAuthoringAPI.RefreshProjectAssets({entry.path}, true);
                        if (!result.success)
                            VANS_LOG_ERROR("[Project] " << result.message);
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        acceptPrefabCreation(m_CurrentDirectory);

        ImGui::End();
    }
}
