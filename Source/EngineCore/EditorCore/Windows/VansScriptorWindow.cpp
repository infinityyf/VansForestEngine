#include "../VansEditorWidgets.h"
#include "../VansEditorTheme.h"
#include "VansScriptorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IProjectEditorAPI.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../IOCore/VansReadFile.h"
#include "VansConsole.h"
#include "imgui.h"

#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

void VansGraphics::VansScriptorWindow::RefreshFileList()
{
    namespace fs = std::filesystem;
    m_LuaFiles.clear();
    m_NeedsRefresh = false;
    Vans::VansDirectoryMount project;
    if (m_ProjectRootPath.empty() || Vans::VansMountDirectory(fs::u8path(m_ProjectRootPath), project))
        return;

    const auto projectRoot = project.Root();
    std::unordered_set<fs::path> seen;
    for (const auto& root : m_ScriptRoots)
    {
        fs::path directory;
        if (project.ResolvePath(fs::u8path(root), directory))
            continue;
        std::vector<fs::path> files;
        std::error_code error;
        for (fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, error), end;
            !error && it != end; it.increment(error))
        {
            std::error_code entryError;
            if (!it->is_regular_file(entryError))
                continue;
            const auto& source = it->path();
            auto extension = source.extension().u8string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            fs::path path;
            if (extension == ".lua" && !project.ResolvePath(source.lexically_relative(projectRoot), path) &&
                seen.insert(path).second)
                files.push_back(std::move(path));
        }
        std::sort(files.begin(), files.end());
        m_LuaFiles.insert(m_LuaFiles.end(), files.begin(), files.end());
    }
    if (!m_Dirty && !seen.count(m_LoadedPath))
    {
        m_LoadedPath.clear();
        m_EditBuffer.clear();
    }
}

void VansGraphics::VansScriptorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Scriptor))
        return;

    Vans::EditorAPI::IProjectEditorAPI& projectAPI = editorAPI;
    Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI = editorAPI;
    const std::string projectRootPath = projectAPI.GetProjectRootPath();
    if (m_ProjectRootPath != projectRootPath)
    {
        m_ProjectRootPath = projectRootPath;
        m_LoadedPath.clear();
        m_EditBuffer.clear();
        m_Dirty = false;
        m_PendingScript.clear();
        m_StatusMessage.clear();
        m_NeedsRefresh = true;
    }
    const auto& scriptRoots = projectAPI.GetProjectScriptSearchPaths();
    if (m_ScriptRoots != scriptRoots)
    {
        m_ScriptRoots = scriptRoots;
        m_NeedsRefresh = true;
    }

    DrawScriptorContents(scriptLifecycleAPI);
}

void VansGraphics::VansScriptorWindow::DrawScriptorContents(
    Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI)
{
    using namespace VansEditorWidgets;
    PrepareDocumentWindow();
    if (!ImGui::Begin("Scripts", VansEditorWindow::WindowOpenState(VansEditorWindowId::Scriptor)))
    {
        ImGui::End();
        return;
    }

    if (IconButton("Refresh", u8"刷新脚本列表", VansEditorIcon::Refresh)) m_NeedsRefresh = true;
    ImGui::SameLine();
    if (IconButton("Reload Lua", u8"重载运行时 Lua 脚本", VansEditorIcon::Script))
    {
        scriptLifecycleAPI.ReloadRuntimeScripts();
        m_NeedsRefresh = true;
    }
    SameLineIfFits(ImGui::GetFontSize() * 12.0f);
    ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(u8"代码字号"); ImGui::SameLine();
    const float buttonSide = ImGui::GetFrameHeight();
    if (ToolbarButton(" - ", ImVec2(buttonSide, buttonSide)))
        m_EditorFontScale = std::max(FONT_SCALE_MIN, m_EditorFontScale - FONT_SCALE_STEP);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    float percent = m_EditorFontScale * 100.0f;
    if (ImGui::SliderFloat("##fontscale", &percent, FONT_SCALE_MIN * 100.0f, FONT_SCALE_MAX * 100.0f, "%.0f%%"))
        m_EditorFontScale = std::clamp(percent / 100.0f, FONT_SCALE_MIN, FONT_SCALE_MAX);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"代码字号；Ctrl+滚轮也可调整。");
    ImGui::SameLine();
    if (ToolbarButton(" + ", ImVec2(buttonSide, buttonSide)))
        m_EditorFontScale = std::min(FONT_SCALE_MAX, m_EditorFontScale + FONT_SCALE_STEP);

    if (m_NeedsRefresh) RefreshFileList();
    TaskSpacing();
    const auto available = ImGui::GetContentRegionAvail();
    const float scale = VansEditorTheme::ContentScale();
    const bool stacked = available.x < 420.0f * scale;
    const float listWidth = std::min(220.0f * scale, available.x * 0.35f);
    const float listHeight = stacked ? std::min(160.0f * scale, std::max(72.0f * scale, available.y * .25f)) : 0.0f;
    bool requestSwitch = false;
    ImGui::BeginChild("ScriptList", ImVec2(stacked ? 0.0f : listWidth, listHeight), true);
    PanelHeader(u8"脚本文件 / Lua", VansEditorIcon::Script);
    ImGui::TextDisabled(u8"%zu 个文件", m_LuaFiles.size());
    if (m_LuaFiles.empty()) ImGui::TextWrapped(m_ProjectRootPath.empty() ? u8"尚未打开项目。" : u8"配置的脚本目录中没有 Lua 文件。");
    for (size_t i = 0; i < m_LuaFiles.size(); ++i)
    {
        const auto& path = m_LuaFiles[i];
        const bool selected = m_LoadedPath == path;
        std::string id = path.filename().u8string();
        std::string caption = path.lexically_relative(std::filesystem::u8path(m_ProjectRootPath)).generic_u8string();
        if (m_Dirty && selected) { id += " *"; caption += " *"; }
        ImGui::PushID(static_cast<int>(i));
        if (IconSelectable(id.c_str(), caption.c_str(), VansEditorIcon::Script, selected) && !selected)
        {
            if (m_Dirty) { m_PendingScript = path; requestSwitch = true; }
            else LoadFile(path);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.u8string().c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (!stacked) ImGui::SameLine();

    ImGui::BeginChild("ScriptEditor", ImVec2(0, 0), true);
    std::string header = m_LoadedPath.empty() ? u8"代码 / Lua" : m_LoadedPath.filename().u8string();
    if (m_Dirty) header += " *";
    PanelHeader(header.c_str(), VansEditorIcon::Script);
    if (!m_LoadedPath.empty())
    {
        const auto relative = m_LoadedPath.lexically_relative(std::filesystem::u8path(m_ProjectRootPath)).generic_u8string();
        ImGui::TextWrapped("%s", relative.c_str());
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S) && m_Dirty) SaveCurrentFile(scriptLifecycleAPI);

        const auto& io = ImGui::GetIO();
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.KeyCtrl && io.MouseWheel != 0.0f)
            m_EditorFontScale = std::clamp(m_EditorFontScale + io.MouseWheel * FONT_SCALE_STEP, FONT_SCALE_MIN, FONT_SCALE_MAX);
        const float statusHeight = m_StatusMessage.empty() ? 0.0f :
            ImGui::CalcTextSize(m_StatusMessage.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x).y + ImGui::GetStyle().ItemSpacing.y;
        ImVec2 editorSize = ImGui::GetContentRegionAvail();
        editorSize.y = std::max(ImGui::GetFrameHeight() * 2.0f,
            editorSize.y - ImGui::GetFrameHeightWithSpacing() - statusHeight - ImGui::GetStyle().ItemSpacing.y);
        // 只缩放代码字体；标题、按钮及状态行继续使用统一的 UI 尺度。
        ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Monospace));
        ImGui::SetWindowFontScale(m_EditorFontScale);
        if (ImGui::InputTextMultiline("##source", &m_EditBuffer, editorSize, ImGuiInputTextFlags_AllowTabInput))
        {
            m_Dirty = true;
            m_StatusMessage.clear();
        }
        ImGui::SetWindowFontScale(1.0f);
        ImGui::PopFont();
        ImGui::BeginDisabled(!m_Dirty);
        if (HistoryButton("Save", u8"保存")) SaveCurrentFile(scriptLifecycleAPI);
        ImGui::SameLine();
        if (HistoryButton("Revert", u8"还原")) LoadFile(m_LoadedPath);
        ImGui::EndDisabled();
        SameLineIfFits(ImGui::CalcTextSize(u8"有未保存修改").x);
        ImGui::TextColored(VansEditorTheme::Color(m_Dirty ? VansEditorColor::Warning : VansEditorColor::Secondary),
            "%s", m_Dirty ? u8"有未保存修改" : u8"已保存");
    }
    else ImGui::TextWrapped(u8"选择脚本后在这里编辑。运行时 Lua 诊断可在控制台的 Script 分类查看。");
    if (!m_StatusMessage.empty())
    {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(VansEditorTheme::Color(m_StatusIsError ? VansEditorColor::Error : VansEditorColor::Secondary),
            "%s", m_StatusMessage.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();

    if (requestSwitch) ImGui::OpenPopup(u8"保存脚本修改###Unsaved Script");
    PrepareCompactPopup(true);
    if (ImGui::BeginPopupModal(u8"保存脚本修改###Unsaved Script", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        PanelHeader(u8"保存脚本修改", VansEditorIcon::Save);
        ImGui::TextWrapped(u8"%s 有未保存的修改。", m_LoadedPath.filename().u8string().c_str());
        if (HistoryButton("Save and Open", u8"保存并打开"))
        {
            if (SaveCurrentFile(scriptLifecycleAPI))
            { LoadFile(m_PendingScript); m_PendingScript.clear(); ImGui::CloseCurrentPopup(); }
        }
        SameLineIfFits(ImGui::CalcTextSize(u8"不保存").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (HistoryButton("Discard and Open", u8"不保存"))
        { LoadFile(m_PendingScript); m_PendingScript.clear(); ImGui::CloseCurrentPopup(); }
        SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (HistoryButton("Cancel", u8"取消")) { m_PendingScript.clear(); ImGui::CloseCurrentPopup(); }
        if (m_StatusIsError && !m_StatusMessage.empty()) ImGui::TextWrapped("%s", m_StatusMessage.c_str());
        ImGui::EndPopup();
    }
    ImGui::End();
}

bool VansGraphics::VansScriptorWindow::LoadFile(const std::filesystem::path& path)
{
    std::string contents, error;
    const bool read = Vans::VansFileStorage::ReadAllBytes(path, contents, error);
    if (!read || contents.find('\0') != std::string::npos)
    {
        m_StatusMessage = u8"读取失败：" + (read ? std::string(u8"脚本包含 NUL 字节，不能作为文本编辑。") : error);
        m_StatusIsError = true;
        VansConsole::Get().OnLog(VansLogChannel::Script, VansLogLevel::Error,
            "[Script] Failed to load " + path.u8string() + " (" + m_StatusMessage + ")");
        return false;
    }
    m_LoadedPath = path;
    m_EditBuffer = std::move(contents);
    m_Dirty = false;
    m_StatusMessage.clear();
    m_StatusIsError = false;
    return true;
}

bool VansGraphics::VansScriptorWindow::SavePendingChanges(Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI)
{
    return !m_Dirty || SaveCurrentFile(scriptLifecycleAPI);
}

bool VansGraphics::VansScriptorWindow::SaveCurrentFile(Vans::EditorAPI::IScriptLifecycleEditorAPI& scriptLifecycleAPI)
{
    if (m_LoadedPath.empty()) return false;
    std::string error;
    if (!Vans::VansFileStorage::WriteAtomicBytes(m_LoadedPath, m_EditBuffer, error))
    {
        m_StatusMessage = u8"保存失败：" + error;
        m_StatusIsError = true;
        VansConsole::Get().OnLog(VansLogChannel::Script, VansLogLevel::Error,
            "[Script] Failed to save " + m_LoadedPath.u8string() + " (" + error + ")");
        return false;
    }
    m_Dirty = false;
    m_StatusMessage = u8"文件已保存；已请求重载 Lua。";
    m_StatusIsError = false;
    VansConsole::Get().LogScript("[Script] Saved " + m_LoadedPath.filename().u8string());
    scriptLifecycleAPI.ReloadRuntimeScripts();
    return true;
}
