#pragma once

#include "VansEditorWindowCatalog.h"
#include "imgui.h"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace VansGraphics
{
enum class VansEditorWorkspace : unsigned char
{
    Scene, Graph, Terrain, Animation, UI, RenderDiagnostics, Count
};

struct VansEditorWorkspaceRequest
{
    std::optional<VansEditorWorkspace> activate;
    bool restoreDefaults = false;
};

class VansEditorWorkspaces final
{
public:
    void Initialize(const char* sceneLayoutFilename, VansEditorWindowCatalog& windows);
    void Request(VansEditorWorkspaceRequest request);
    void ApplyPending(VansEditorWindowCatalog& windows);
    bool DrawDockSpace(ImGuiID dockspace, const ImVec2& size, ImGuiDockNodeFlags flags);
    void FinishFrame(const VansEditorWindowCatalog& windows);
    void Save(const VansEditorWindowCatalog& windows);

    VansEditorWorkspace Active() const { return m_Active; }
    static constexpr const char* DiagnosticToolsWindow = "Render Diagnostic Tools";
    static constexpr const char* DiagnosticResourcesWindow = "Render Diagnostic Resources";
    static const char* Label(VansEditorWorkspace workspace);
    static const char* DefaultFocus(VansEditorWorkspace workspace);
    static bool BuildDockLayout(ImGuiID dockspace, const ImVec2& size,
        VansEditorWorkspace workspace = VansEditorWorkspace::Scene, bool reset = false);

private:
    struct Layout
    {
        std::string ini;
        bool read = false;
    };

    std::filesystem::path PathFor(VansEditorWorkspace workspace) const;
    void Activate(VansEditorWorkspace workspace, VansEditorWindowCatalog& windows);
    void ApplyDefaultWindows(VansEditorWindowCatalog& windows) const;
    void QueueWorkspaceTabs(bool defaults);
    void ReturnClosedPanels(ImGuiID dockspace);

    std::filesystem::path m_SceneLayoutPath;
    std::array<Layout, static_cast<std::size_t>(VansEditorWorkspace::Count)> m_Layouts;
    VansEditorWindowCatalog::OpenFlags m_DefaultWindows{};
    VansEditorWindowCatalog::OpenFlags m_SavedWindows{};
    VansEditorWorkspace m_Active = VansEditorWorkspace::Scene;
    VansEditorWorkspaceRequest m_Pending;
    bool m_ResetDock = false;
    bool m_HasDockFrame = false;
    ImGuiID m_Dockspace = 0;
    std::unordered_map<ImGuiID, ImGuiID> m_PanelDocks;
    struct DockTabSelection
    {
        ImGuiID dock = 0;
        ImGuiID tab = 0;
    };
    std::vector<DockTabSelection> m_PendingTabSelections;
    unsigned m_TabRestoreFrames = 0;
};
}
