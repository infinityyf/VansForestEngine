#include "../VansEditorWidgets.h"
#include "../VansEditorTheme.h"
#include "VansScriptorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IProjectEditorAPI.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../Util/VansInputManager.h"
#include "VansConsole.h"
#include "imgui.h"

#include <algorithm>

std::filesystem::path VansGraphics::VansScriptorWindow::m_SelectedScript = "";

VansGraphics::VansScriptorWindow::VansScriptorWindow()
{
    RefreshFileList();
}

void VansGraphics::VansScriptorWindow::RefreshFileList()
{
    m_LuaFiles.clear();

    if (m_ProjectRootPath.empty())
        return;

    // ?Scripts/ 
    std::string scriptsDir = m_ProjectRootPath + "Scripts";

    if (!std::filesystem::exists(scriptsDir))
        return;

    for (auto& entry : std::filesystem::recursive_directory_iterator(scriptsDir))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".lua")
        {
            m_LuaFiles.push_back(std::filesystem::canonical(entry.path()));
        }
    }

    // Sort alphabetically by filename
    std::sort(m_LuaFiles.begin(), m_LuaFiles.end(),
        [](const std::filesystem::path& a, const std::filesystem::path& b) {
            return a.filename().string() < b.filename().string();
        });

    m_NeedsRefresh = false;
}

void VansGraphics::VansScriptorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IProjectEditorAPI& projectAPI = editorAPI;
	Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI = editorAPI;
    const std::string projectRootPath = projectAPI.GetProjectRootPath();
    if (m_ProjectRootPath != projectRootPath)
    {
        m_ProjectRootPath = projectRootPath;
        m_NeedsRefresh = true;
    }

    DrawScriptorContents(scriptLifecycleAPI);
}

void VansGraphics::VansScriptorWindow::DrawScriptorContents(
	Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI)
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Scriptor))
        return;

    if (!ImGui::Begin("Scripts"))
    {
        ImGui::End();
        return;
    }

    // Toolbar
    if (ImGui::Button("Refresh"))
        m_NeedsRefresh = true;

    ImGui::SameLine();
    if (ImGui::Button("Reload Lua"))
    {
        scriptLifecycleAPI.ReloadRuntimeScripts();
        m_NeedsRefresh = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Force-reload all tracked Lua scripts");

    //  Font scale controls 
    ImGui::SameLine();
    ImGui::Text("|");
    ImGui::SameLine();
    if (ImGui::Button(" - "))
        m_EditorFontScale = std::max(FONT_SCALE_MIN, m_EditorFontScale - FONT_SCALE_STEP);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    ImGui::SliderFloat("##fontscale", &m_EditorFontScale, FONT_SCALE_MIN, FONT_SCALE_MAX, "%.0f%%");
    // Display as percentage: remap the raw 0.5?.0 value to 50?00 for display
    // SliderFloat already shows the raw value; override with a centered label
    m_EditorFontScale = std::clamp(m_EditorFontScale, FONT_SCALE_MIN, FONT_SCALE_MAX);
    ImGui::SameLine();
    if (ImGui::Button(" + "))
        m_EditorFontScale = std::min(FONT_SCALE_MAX, m_EditorFontScale + FONT_SCALE_STEP);
    ImGui::SameLine();
    ImGui::Text("%.0f%%", m_EditorFontScale * 100.0f);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Editor text scale (Ctrl+Scroll to adjust)");

    if (m_NeedsRefresh)
        RefreshFileList();

    VansGraphics::VansEditorWidgets::TaskSpacing();

    // ---- Left: file list  ---- Right: preview ----
    const float listWidth = std::min(220.0f * VansEditorTheme::ContentScale(),
        ImGui::GetContentRegionAvail().x * 0.35f);

    // File list panel
    ImGui::BeginChild("ScriptList", ImVec2(listWidth, 0), false);
    for (size_t i = 0; i < m_LuaFiles.size(); ++i)
    {
        const auto& path = m_LuaFiles[i];
        std::string label = path.filename().string();

        // Mark dirty files with an asterisk
        if (m_Dirty && m_LoadedPath == path)
            label += " *";

        bool isSelected = (m_SelectedScript == path);
        if (ImGui::Selectable(label.c_str(), isSelected))
        {
            if (m_SelectedScript != path)
            {
                m_SelectedScript = path;
                LoadSelectedFile();
            }
        }

        // Tooltip with full path
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", path.string().c_str());
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Editor panel ?editable text view of the selected file
    ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Monospace));
    ImGui::BeginChild("ScriptEditor", ImVec2(0, 0), false);

    // Ctrl+Scroll wheel to adjust font scale while hovering the editor
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
    {
        auto& input = Vans::VansInputManager::Get();
        if (input.IsKeyDown(GLFW_KEY_LEFT_CONTROL) || input.IsKeyDown(GLFW_KEY_RIGHT_CONTROL))
        {
            double scrollX, scrollY;
            input.GetScrollDelta(scrollX, scrollY);
            if (scrollY != 0.0)
            {
                m_EditorFontScale += static_cast<float>(scrollY) * FONT_SCALE_STEP;
                m_EditorFontScale = std::clamp(m_EditorFontScale, FONT_SCALE_MIN, FONT_SCALE_MAX);
            }
        }
    }

    ImGui::SetWindowFontScale(m_EditorFontScale);

    if (!m_SelectedScript.empty() && std::filesystem::exists(m_SelectedScript))
    {
        // Load the file into the buffer if we haven't yet
        if (m_LoadedPath != m_SelectedScript)
            LoadSelectedFile();

        // Filename header (show * if dirty)
        std::string header = m_SelectedScript.filename().string();
        if (m_Dirty) header += " *";
        ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Info), "%s", header.c_str());

        // Ctrl+S shortcut
        if (m_Dirty && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S))
            SaveCurrentFile(scriptLifecycleAPI);

        VansGraphics::VansEditorWidgets::TaskSpacing();

        // Reserve space at the bottom for the Save/Revert bar
        float bottomBarHeight = ImGui::GetFrameHeightWithSpacing() + 4.0f;
        ImVec2 avail = ImGui::GetContentRegionAvail();
        avail.y -= bottomBarHeight;

        // Editable text area
        ImGui::InputTextMultiline("##source", &m_EditBuffer[0], EDIT_BUF_SIZE,
            avail, ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackEdit,
            [](ImGuiInputTextCallbackData* data) -> int {
                auto* self = static_cast<VansScriptorWindow*>(data->UserData);
                self->m_Dirty = true;
                return 0;
            }, this);

        // Bottom bar: Save / Revert
        ImGui::Spacing();
        if (m_Dirty)
        {
            if (ImGui::Button("Save"))
                SaveCurrentFile(scriptLifecycleAPI);
            ImGui::SameLine();
            if (ImGui::Button("Revert"))
                LoadSelectedFile();
        }
        else
        {
            ImGui::TextDisabled("No unsaved changes");
        }
    }
    else
    {
        ImGui::TextDisabled("Select a script to edit.");
    }

    // Reset font scale before ending the child so it doesn't leak
    ImGui::SetWindowFontScale(1.0f);
    ImGui::EndChild();
    ImGui::PopFont();

    ImGui::End();
}

void VansGraphics::VansScriptorWindow::LoadSelectedFile()
{
    m_EditBuffer.clear();
    m_Dirty = false;
    m_LoadedPath = m_SelectedScript;

    std::string contents;
    std::string error;
    if (Vans::VansFileStorage::ReadAllBytes(m_SelectedScript, contents, error))
    {
        m_EditBuffer = std::move(contents);
    }
    else
    {
        VansConsole::Get().LogScript("[Script] Failed to load " + m_SelectedScript.string() + " (" + error + ")");
    }

    // Resize to fit EDIT_BUF_SIZE so ImGui has room for edits
    m_EditBuffer.resize(EDIT_BUF_SIZE, '\0');
}

void VansGraphics::VansScriptorWindow::SaveCurrentFile(
	Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI)
{
    if (m_LoadedPath.empty()) return;

    // Find the actual string length (buffer is zero-padded)
    size_t len = strlen(m_EditBuffer.c_str());

    std::string error;
    const std::string contents(m_EditBuffer.c_str(), len);
    if (Vans::VansFileStorage::WriteAtomicBytes(m_LoadedPath, contents, error))
    {
        m_Dirty = false;
        VansConsole::Get().LogScript("[Script] Saved " + m_LoadedPath.filename().string());

        // Auto-reload the saved script in the Lua runtime
        scriptLifecycleAPI.ReloadRuntimeScripts();
    }
    else
    {
        VansConsole::Get().LogScript("[Script] Failed to save " + m_LoadedPath.string() + " (" + error + ")");
    }
}
