#include "VansEditorWorkspaces.h"

#include "VansEditorConfiguration.h"
#include "VansEditorTheme.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "imgui_internal.h"

#include <algorithm>
#include <string_view>
#include <system_error>

namespace VansGraphics
{
namespace
{
    using Workspace = VansEditorWorkspace;
    using Window = VansEditorWindowId;
    constexpr std::string_view OpenWindowsPrefix = "; ForestEngine workspace windows: ";
    constexpr std::uint64_t MaxLayoutBytes = 8 * 1024 * 1024;

    struct Preset
    {
        const char* label;
        const char* filenameSuffix;
        const char* defaultFocus;
    };

    constexpr Preset Presets[] = {
        {u8"场景编辑", "", "Project"},
        {u8"图编辑", ".graph", "GAF Debugger"},
        {u8"地形与 PCG", ".terrain", "Scene"},
        {u8"动画与时间线", ".animation", "Scene"},
        {u8"UI 资源与预览", ".ui", "UI Editor"},
        {u8"渲染诊断", ".render-diagnostics", "Render Debug"},
    };
    static_assert(IM_ARRAYSIZE(Presets) == static_cast<int>(Workspace::Count));

    std::size_t Index(Workspace workspace)
    {
        return static_cast<std::size_t>(workspace);
    }

    void ScaleSplitReferences(ImGuiDockNode& node, const ImVec2& scale)
    {
        if (node.IsLeafNode())
            return;

        // ImGui 将中心节点旁的分栏保存为绝对像素。窗口缩放时按同一比例更新参考值，保留用户拖动后的分栏比例。
        const int axis = node.SplitAxis;
        const float ratio = axis == ImGuiAxis_X ? scale.x : scale.y;
        for (auto* child : node.ChildNodes)
        {
            if (axis == ImGuiAxis_X)
                child->SizeRef.x *= ratio;
            else
                child->SizeRef.y *= ratio;
            ScaleSplitReferences(*child, scale);
        }
    }

    std::string EncodeWindows(const VansEditorWindowCatalog& windows)
    {
        std::string line(OpenWindowsPrefix);
        for (const auto& descriptor : VansEditorWindowCatalog::All())
        {
            if (windows.IsOpen(descriptor.id))
            {
                line += descriptor.configurationKey;
                line += ' ';
            }
        }
        line += '\n';
        return line;
    }

    void ReadWindows(std::string_view ini, VansEditorWindowCatalog& windows)
    {
        if (ini.substr(0, OpenWindowsPrefix.size()) != OpenWindowsPrefix)
            return;

        auto names = ini.substr(OpenWindowsPrefix.size());
        names = names.substr(0, names.find_first_of("\r\n"));
        VansEditorWindowCatalog::OpenFlags flags{};
        while (!names.empty())
        {
            const std::size_t separator = names.find(' ');
            const auto name = names.substr(0, separator);
            for (const auto& descriptor : VansEditorWindowCatalog::All())
            {
                if (descriptor.configurationKey == name)
                {
                    flags[static_cast<std::size_t>(descriptor.id)] = true;
                    break;
                }
            }
            if (separator == std::string_view::npos)
                break;
            names.remove_prefix(separator + 1);
        }
        windows.ApplyDefaults(flags);
    }
}

const char* VansEditorWorkspaces::Label(Workspace workspace)
{
    return Presets[Index(workspace)].label;
}

const char* VansEditorWorkspaces::DefaultFocus(Workspace workspace)
{
    if (workspace == Workspace::Graph && ImGui::GetCurrentContext())
        for (const char* document : {"###GameplayActionEditor", "###AnimGraphEditor"})
            if (const auto* window = ImGui::FindWindowByName(document);
                window && (window->Active || window->WasActive))
                return document;
    return Presets[Index(workspace)].defaultFocus;
}

void VansEditorWorkspaces::Initialize(const char* sceneLayoutFilename, VansEditorWindowCatalog& windows)
{
    *this = {};
    m_DefaultWindows = windows.OpenWindows();
    if (sceneLayoutFilename && *sceneLayoutFilename)
    {
        std::error_code error;
        m_SceneLayoutPath = std::filesystem::absolute(std::filesystem::u8path(sceneLayoutFilename), error);
        if (error)
            VANS_LOG_WARN("[Editor] Workspace layout path unavailable: " << error.message());
    }
    ImGui::GetIO().IniFilename = nullptr;
    Activate(Workspace::Scene, windows);
}

std::filesystem::path VansEditorWorkspaces::PathFor(Workspace workspace) const
{
    if (m_SceneLayoutPath.empty() || workspace == Workspace::Scene)
        return m_SceneLayoutPath;
    return m_SceneLayoutPath.parent_path() /
        std::filesystem::u8path(m_SceneLayoutPath.stem().u8string() + Presets[Index(workspace)].filenameSuffix +
            m_SceneLayoutPath.extension().u8string());
}

void VansEditorWorkspaces::Request(VansEditorWorkspaceRequest request)
{
    if (request.activate || request.restoreDefaults)
        m_Pending = request;
}

void VansEditorWorkspaces::ApplyDefaultWindows(VansEditorWindowCatalog& windows) const
{
    windows.ApplyDefaults(m_DefaultWindows);
    switch (m_Active)
    {
    case Workspace::Graph:
        *windows.OpenState(Window::GAFDebugger) = true;
        break;
    case Workspace::Terrain:
        *windows.OpenState(Window::Terrain) = true;
        *windows.OpenState(Window::Pcg) = true;
        break;
    case Workspace::Animation:
        *windows.OpenState(Window::SkeletonDebug) = true;
        break;
    case Workspace::UI:
        *windows.OpenState(Window::UIEditor) = true;
        break;
    case Workspace::RenderDiagnostics:
        *windows.OpenState(Window::RenderDebug) = true;
        *windows.OpenState(Window::Console) = true;
#if VANS_PROFILER_ENABLED
        *windows.OpenState(Window::Profiler) = true;
#endif
        break;
    default:
        break;
    }
}

void VansEditorWorkspaces::Activate(Workspace workspace, VansEditorWindowCatalog& windows)
{
    m_Active = workspace;
    if (workspace == Workspace::RenderDiagnostics)
        ImGui::SetWindowFocus(nullptr);
    auto& layout = m_Layouts[Index(workspace)];
    if (!layout.read)
    {
        layout.read = true;
        const auto path = PathFor(workspace);
        std::error_code pathError;
        if (!path.empty() && std::filesystem::exists(path, pathError))
        {
            Vans::VansScopedIOContext preference(Vans::VansIODomain::UserPreference, "Editor.LoadDockLayout");
            std::string error;
            if (!Vans::VansFileStorage::ReadAllBytes(path, layout.ini, error, MaxLayoutBytes))
                VANS_LOG_WARN("[Editor] Could not read workspace layout " << path.u8string() << ": " << error);
        }
        else if (pathError)
            VANS_LOG_WARN("[Editor] Could not access workspace layout " << path.u8string() << ": " << pathError.message());
    }

    // Apply ImGui settings between frames. Open authoring documents and the runtime are independent of layout.
    ImGui::ClearIniSettings();
    ApplyDefaultWindows(windows);
    if (!layout.ini.empty())
    {
        ImGui::LoadIniSettingsFromMemory(layout.ini.data(), layout.ini.size());
        ReadWindows(layout.ini, windows);
    }
    ImGui::GetCurrentContext()->SettingsLoaded = true;
    ImGui::GetIO().WantSaveIniSettings = false;
    m_SavedWindows = windows.OpenWindows();
    m_HasDockFrame = false;
    m_PanelDocks.clear();
    QueueWorkspaceTabs(false);
}

void VansEditorWorkspaces::ApplyPending(VansEditorWindowCatalog& windows)
{
    if (m_Pending.activate && *m_Pending.activate != m_Active)
    {
        Save(windows);
        Activate(*m_Pending.activate, windows);
    }
    if (m_Pending.restoreDefaults)
    {
        ApplyDefaultWindows(windows);
        m_ResetDock = true;
        m_PanelDocks.clear();
    }
    m_Pending = {};
}

bool VansEditorWorkspaces::DrawDockSpace(ImGuiID dockspace, const ImVec2& size, ImGuiDockNodeFlags flags)
{
    const auto* viewport = ImGui::GetWindowViewport();
    const auto& minimum = ImGui::GetStyle().WindowMinSize;
    if ((flags & ImGuiDockNodeFlags_KeepAliveOnly) || size.x < minimum.x || size.y < minimum.y ||
        (viewport && (viewport->Flags & ImGuiViewportFlags_IsMinimized)))
    {
        // 最小化/恢复过渡帧的剩余高度会被夹到 1，平台标志可能已恢复；
        // 不把小于窗口最小尺寸的临时几何写回用户分栏。
        // 保持 dock 节点存活，独立窗口仍照常绘制并可关闭返回主布局。
        if (ImGui::DockBuilderGetNode(dockspace))
        {
            ReturnClosedPanels(dockspace);
            ImGui::DockSpace(dockspace, ImVec2(0, 0), flags | ImGuiDockNodeFlags_KeepAliveOnly);
        }
        return false;
    }
    const bool built = BuildDockLayout(dockspace, size, m_Active, m_ResetDock);
    if (built && !m_ResetDock && !m_HasDockFrame && !m_Layouts[Index(m_Active)].ini.empty())
        VANS_LOG_WARN("[Editor] Workspace layout had no usable dockspace: " << PathFor(m_Active).u8string());
    m_ResetDock = false;
    if (built)
        QueueWorkspaceTabs(true);
    if (!built)
    {
        auto* root = ImGui::DockBuilderGetNode(dockspace);
        // 每个工作区均保留用户分栏比例，避免缩小窗口时绝对宽度挤掉中心视图。
        if (root && root->Size.x > 0.0f && root->Size.y > 0.0f)
        {
            const ImVec2 scale(size.x / root->Size.x, size.y / root->Size.y);
            if (scale.x != 1.0f || scale.y != 1.0f)
                ScaleSplitReferences(*root, scale);
        }
    }
    m_Dockspace = dockspace;
    ReturnClosedPanels(dockspace);
    ImGui::DockSpace(dockspace, size, flags);
    m_HasDockFrame = true;
    return built;
}

void VansEditorWorkspaces::ReturnClosedPanels(ImGuiID dockspace)
{
    // 固定面板没有隐藏/重开入口。系统关闭独立窗时回到主布局，工具和文档仍由各自 p_open 处理。
    for (auto* window : ImGui::GetCurrentContext()->Windows)
    {
        if (!window->WasActive || window->HasCloseButton || window->DockNodeAsHost ||
            (window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoDocking)) ||
            window->Viewport == ImGui::GetMainViewport() || !window->Viewport->PlatformRequestClose)
            continue;
        auto* target = ImGui::DockBuilderGetCentralNode(dockspace);
        const auto previous = m_PanelDocks.find(window->ID);
        if (previous != m_PanelDocks.end())
        {
            auto* node = ImGui::DockBuilderGetNode(previous->second);
            if (node && node->IsLeafNode() && ImGui::DockNodeGetRootNode(node)->ID == dockspace)
                target = node;
        }
        if (target)
            ImGui::DockBuilderDockWindow(window->Name, target->ID);
    }
}

void VansEditorWorkspaces::QueueWorkspaceTabs(bool defaults)
{
    m_PendingTabSelections.clear();
    m_TabRestoreFrames = 0;
    if (m_Active != Workspace::RenderDiagnostics && m_Active != Workspace::Graph &&
        m_Active != Workspace::Terrain && m_Active != Workspace::Animation)
        return;

    const auto enqueue = [&](const char* panel, const char* anchor) {
        const ImGuiID panelId = ImHashStr(panel);
        const auto* settings = ImGui::FindWindowSettingsByID(panelId);
        const auto* dockSettings = settings ? settings : ImGui::FindWindowSettingsByID(ImHashStr(anchor));
        const auto* window = defaults ? ImGui::FindWindowByID(panelId) : nullptr;
        const ImGuiID dock = window && window->DockId ? window->DockId : (dockSettings ? dockSettings->DockId : 0);
        const auto* node = dock ? ImGui::DockBuilderGetNode(dock) : nullptr;
        if (!node)
            return;
        const ImGuiID tab = defaults || !settings ? ImHashStr("#TAB", 0, panelId) : node->SelectedTabId;
        if (tab && std::none_of(m_PendingTabSelections.begin(), m_PendingTabSelections.end(),
            [&](const auto& selection) { return selection.dock == node->ID; }))
            m_PendingTabSelections.push_back({node->ID, tab});
    };
    if (m_Active == Workspace::Graph)
        // 已保存布局以同组 Scene 的 dock 读取真实选中 Tab，保留用户选择的任意工具/文档。
        enqueue(defaults ? DefaultFocus(m_Active) : "Scene", "Scene");
    else if (m_Active == Workspace::Terrain)
    {
        enqueue("Terrain", "Hierarchy");
        enqueue("PCG", "Asset Folders");
        enqueue("PCG Properties", "Inspector");
        enqueue("PCG Workbench", "Project");
    }
    else if (m_Active == Workspace::Animation)
    {
        enqueue("Skeleton Debug", "Hierarchy");
        enqueue("Project", "Asset Folders");
        enqueue("Timeline Editor", "Timeline Editor");
        enqueue("Timeline Properties", "Inspector");
        enqueue("Scene", "Scene");
    }
    else
    {
        enqueue(DiagnosticToolsWindow, "Hierarchy");
        enqueue(DiagnosticResourcesWindow, "Inspector");
        enqueue("Render Debug", "Scene");
    }
    if (!m_PendingTabSelections.empty())
        m_TabRestoreFrames = 4;
}

void VansEditorWorkspaces::FinishFrame(const VansEditorWindowCatalog& windows)
{
    if (m_HasDockFrame)
    {
        for (const auto* window : ImGui::GetCurrentContext()->Windows)
            if (window->Active && window->DockNode && ImGui::DockNodeGetRootNode(window->DockNode)->ID == m_Dockspace)
                m_PanelDocks[window->ID] = window->DockNode->ID;
    }
    if (m_HasDockFrame && m_TabRestoreFrames > 0)
    {
        // 宿主旧焦点可能落到刚加入的新 Tab；等待窗口注册后恢复原来的选中项。
        for (const auto& selection : m_PendingTabSelections)
        {
            const auto* node = ImGui::DockBuilderGetNode(selection.dock);
            auto* tabs = node ? node->TabBar : nullptr;
            if (auto* tab = tabs ? ImGui::TabBarFindTabByID(tabs, selection.tab) : nullptr)
            {
                // 该帧可见仍可能被随后注册的窗口旧焦点覆盖；保留整个短暂恢复窗口。
                ImGui::TabBarQueueFocus(tabs, tab);
                // 图工作区只有一个 Tab 组；导航焦点也须一致，否则关闭切换菜单会恢复到隐藏的调试器。
                if (m_Active == Workspace::Graph && tab->Window)
                    ImGui::FocusWindow(tab->Window);
            }
        }
        --m_TabRestoreFrames;
        if (!m_PendingTabSelections.empty() && m_TabRestoreFrames > 0)
            return;
        m_TabRestoreFrames = 0;
        m_PendingTabSelections.clear();
    }
    if (m_HasDockFrame && (ImGui::GetIO().WantSaveIniSettings || m_SavedWindows != windows.OpenWindows()))
        Save(windows);
}

void VansEditorWorkspaces::Save(const VansEditorWindowCatalog& windows)
{
    if (!m_HasDockFrame)
        return;

    auto& layout = m_Layouts[Index(m_Active)];
    std::size_t size = 0;
    const char* data = ImGui::SaveIniSettingsToMemory(&size);
    layout.ini = EncodeWindows(windows);
    layout.ini.append(data, size);
    m_SavedWindows = windows.OpenWindows();
    ImGui::GetIO().WantSaveIniSettings = false;

    const auto path = PathFor(m_Active);
    if (!path.empty())
    {
        Vans::VansScopedIOContext preference(Vans::VansIODomain::UserPreference, "Editor.SaveDockLayout");
        std::string error;
        if (!Vans::VansFileStorage::WriteAtomicBytes(path, layout.ini, error))
            VANS_LOG_WARN("[Editor] Could not save workspace layout " << path.u8string() << ": " << error);
    }
}

bool VansEditorWorkspaces::BuildDockLayout(ImGuiID dockspace, const ImVec2& size, Workspace workspace, bool reset)
{
    if (size.x <= 0.0f || size.y <= 0.0f)
        return false;
    if (reset)
        ImGui::DockBuilderRemoveNode(dockspace);
    else if (ImGui::DockBuilderGetNode(dockspace))
        return false;

    const auto& metrics = VansEditorTheme::Metrics();
    const bool diagnostics = workspace == Workspace::RenderDiagnostics;
    const bool showProfiler = diagnostics && VANS_PROFILER_ENABLED;
    const bool terrain = workspace == Workspace::Terrain;
    const bool animation = workspace == Workspace::Animation;
    const float leftRatio = diagnostics ? 0.18f : terrain ? metrics.terrainLayout.leftRatio :
        animation ? metrics.animationLayout.leftRatio : metrics.dockLeftRatio;
    const float rightRatio = diagnostics ? 0.23f : terrain ? metrics.terrainLayout.rightRatio :
        animation ? metrics.animationLayout.rightRatio : metrics.dockRightRatio;
    const float bottomRatio = terrain ? metrics.terrainLayout.bottomRatio :
        animation ? metrics.animationLayout.timelineRatio : metrics.dockBottomRatio;
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);

    if (workspace == Workspace::Graph)
    {
        // 图文档自身已拥有导航、节点库、画布、属性和结果区；外壳不再套一层场景分栏。
        // 其它工具保留为同组 Tab，场景工作区的独立布局仍由既有 ini owner 保存。
        for (const char* panel : {"Hierarchy", "Asset Folders", "Inspector", "Scene", "Project",
            "###GameplayActionEditor", "###AnimGraphEditor", "Timeline Editor", "Timeline Properties", "PCG Properties", "PCG Workbench"})
            ImGui::DockBuilderDockWindow(panel, dockspace);
        for (const auto& tool : VansEditorWindowCatalog::All())
            ImGui::DockBuilderDockWindow(tool.windowName.data(), dockspace);
        ImGui::DockBuilderFinish(dockspace);
        return true;
    }

    ImGuiID center = dockspace;
    ImGuiID hierarchy;
    ImGuiID inspector;
    ImGuiID bottom;
    if (showProfiler)
    {
        hierarchy = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, leftRatio, nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, nullptr, &center);
        inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right,
            rightRatio / (1.0f - leftRatio), nullptr, &center);
    }
    else
    {
        inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, rightRatio, nullptr, &center);
        hierarchy = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left,
            leftRatio / (1.0f - rightRatio), nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, bottomRatio, nullptr, &center);
    }
    const ImGuiID folders = ImGui::DockBuilderSplitNode(hierarchy, ImGuiDir_Down,
        diagnostics ? 0.24f : terrain ? metrics.terrainLayout.vegetationRatio :
        animation ? metrics.animationLayout.resourcesRatio : metrics.dockFolderRatio, nullptr, &hierarchy);

    ImGui::DockBuilderDockWindow("Hierarchy", hierarchy);
    ImGui::DockBuilderDockWindow("Asset Folders", diagnostics ? hierarchy : folders);
    ImGui::DockBuilderDockWindow("Inspector", inspector);
    ImGui::DockBuilderDockWindow("Scene", center);
    ImGui::DockBuilderDockWindow("Project", showProfiler ? hierarchy : animation ? folders : bottom);
    ImGui::DockBuilderDockWindow("Console", diagnostics ? folders : bottom);
    ImGui::DockBuilderDockWindow("Profiler", bottom);
    ImGui::DockBuilderDockWindow("PCG Properties", inspector);
    ImGui::DockBuilderDockWindow("PCG Workbench", bottom);
    for (const char* name : {"Terrain", "PCG", "Light Info", "Water", "Weather"})
        ImGui::DockBuilderDockWindow(name, terrain && std::string_view(name) == "PCG" ? folders : hierarchy);
    for (const char* name : {"UI Editor", "Render Debug", "GBuffer Visualization", "Project Settings"})
        ImGui::DockBuilderDockWindow(name, center);

    if (workspace == Workspace::Animation)
    {
        ImGui::DockBuilderDockWindow("Skeleton Debug", hierarchy);
        ImGui::DockBuilderDockWindow("Motion Matching Debug", inspector);
        ImGui::DockBuilderDockWindow("Timeline Editor", bottom);
        ImGui::DockBuilderDockWindow("Timeline Properties", inspector);
        ImGui::DockBuilderDockWindow("###BoneMaskEditor", inspector);
    }
    if (diagnostics)
    {
        ImGui::DockBuilderDockWindow(DiagnosticToolsWindow, hierarchy);
        ImGui::DockBuilderDockWindow(DiagnosticResourcesWindow, inspector);
        ImGui::DockBuilderDockWindow("RenderTexture Preview", inspector);
        for (const char* name : {"Shadow Debugger", "GI Inspector", "HiZ Occlusion Culling"})
            ImGui::DockBuilderDockWindow(name, center);
    }

    ImGui::DockBuilderFinish(dockspace);
    return true;
}
}
