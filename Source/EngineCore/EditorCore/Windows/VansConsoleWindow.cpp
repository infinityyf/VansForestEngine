#include "../VansEditorWidgets.h"
#include "../VansEditorTheme.h"
#include "VansConsoleWindow.h"
#include "../VansEditorWindow.h"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <cctype>
#include <utility>

namespace
{
const char* LogTag(VansConsoleLogType type)
{
    return type == VansConsoleLogType::Engine ? "[Engine]" : "[Script]";
}

const char* SeverityTag(VansConsoleSeverity severity)
{
    switch (severity)
    {
    case VansConsoleSeverity::Warning: return "[Warning]";
    case VansConsoleSeverity::Error: return "[Error]";
    default: return "[Info]";
    }
}

bool MatchesQuery(const std::string& message, const std::string& query)
{
    return query.empty() || std::search(message.begin(), message.end(), query.begin(), query.end(),
        [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); })
        != message.end();
}
}

void VansGraphics::VansConsoleWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI&)
{
    DrawConsoleContents();
}

void VansGraphics::VansConsoleWindow::OpenWithFilter(std::string query)
{
    m_FilterMode = 0;
    m_FilterSeverity = 0;
    m_Query = std::move(query);
    m_FocusRequested = true;
    *VansEditorWindow::WindowOpenState(VansEditorWindowId::Console) = true;
}

void VansGraphics::VansConsoleWindow::DrawConsoleContents()
{
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Console))
        return;

    const bool focusRequested = std::exchange(m_FocusRequested, false);
    if (focusRequested)
    {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin("Console", VansEditorWindow::WindowOpenState(VansEditorWindowId::Console)))
    {
        ImGui::End();
        return;
    }

    VansConsole& console = VansConsole::Get();
    const auto& style = ImGui::GetStyle();
    const float framePadding = style.FramePadding.x * 2.0f;
    const float filterWidth = ImGui::CalcTextSize(u8"全部来源").x + framePadding + ImGui::GetFrameHeight();
    const char* sourceLabels[] = {u8"全部来源", u8"引擎", u8"脚本"};
    const char* severityLabels[] = {u8"全部级别", u8"信息", u8"警告", u8"错误"};
    ImGui::SetNextItemWidth(std::min(filterWidth, ImGui::GetContentRegionAvail().x));
    ImGui::Combo("##ConsoleSource", &m_FilterMode, sourceLabels, IM_ARRAYSIZE(sourceLabels));
    VansEditorWidgets::SameLineIfFits(filterWidth);
    ImGui::SetNextItemWidth(std::min(filterWidth, ImGui::GetContentRegionAvail().x));
    ImGui::Combo("##ConsoleSeverity", &m_FilterSeverity, severityLabels, IM_ARRAYSIZE(severityLabels));
    VansEditorWidgets::SameLineIfFits(ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
        ImGui::CalcTextSize(u8"跟随").x);
    const bool followChanged = ImGui::Checkbox(u8"跟随", &m_AutoScroll);
    const char* copyLabel = u8"复制筛选结果";
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(copyLabel).x + framePadding);
    const bool copyRequested = ImGui::Button(copyLabel);
    const char* clearLabel = u8"清空";
    VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(clearLabel).x + framePadding);
    if (ImGui::Button(clearLabel))
        console.Clear();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ConsoleSearch", u8"搜索日志…", &m_Query, ImGuiInputTextFlags_EscapeClearsAll);

    VansGraphics::VansEditorWidgets::TaskSpacing();

    ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Monospace));
    // ---- Log area ----
    ImGui::BeginChild("ConsoleScrollRegion", ImVec2(0, 0), false,
        ImGuiWindowFlags_HorizontalScrollbar);

    const auto& entries = console.GetEntries();
    const bool filterChanged = m_LayoutFilter != m_FilterMode ||
        m_LayoutSeverity != m_FilterSeverity || m_LayoutQuery != m_Query;
    if (filterChanged || m_LayoutRevision != console.Revision() ||
        m_LayoutFont != ImGui::GetFont() || m_LayoutFontSize != ImGui::GetFontSize() ||
        m_LayoutSpacingX != style.ItemSpacing.x || m_LayoutSpacingY != style.ItemSpacing.y)
    {
        m_LayoutRevision = console.Revision();
        m_LayoutFilter = m_FilterMode;
        m_LayoutSeverity = m_FilterSeverity;
        m_LayoutQuery = m_Query;
        m_LayoutFont = ImGui::GetFont();
        m_LayoutFontSize = ImGui::GetFontSize();
        m_LayoutSpacingX = style.ItemSpacing.x;
        m_LayoutSpacingY = style.ItemSpacing.y;
        m_FilteredEntries.clear();
        m_RowOffsets.assign(1, 0.0f);
        m_ContentWidth = 0;
        for (std::size_t index = 0; index < entries.size(); ++index)
        {
            const auto& entry = entries[index];
            if ((m_FilterMode == 1 && entry.type != VansConsoleLogType::Engine) ||
                (m_FilterMode == 2 && entry.type != VansConsoleLogType::Script) ||
                (m_FilterSeverity != 0 && m_FilterSeverity != static_cast<int>(entry.severity) + 1) ||
                !MatchesQuery(entry.message, m_Query))
                continue;
            const auto messageSize = ImGui::CalcTextSize(entry.message.c_str());
            const std::string timestamp = "[" + entry.timestamp + "]";
            const char* tag = LogTag(entry.type);
            m_FilteredEntries.push_back(index);
            m_RowOffsets.push_back(m_RowOffsets.back() +
                std::max(ImGui::GetFontSize(), messageSize.y) + style.ItemSpacing.y);
            m_ContentWidth = std::max(m_ContentWidth, ImGui::CalcTextSize(timestamp.c_str()).x +
                ImGui::CalcTextSize(tag).x + messageSize.x + 2 * style.ItemSpacing.x);
        }
    }

    if (copyRequested && !m_FilteredEntries.empty())
    {
        std::string copied;
        for (const auto index : m_FilteredEntries)
        {
            const auto& entry = entries[index];
            copied += "[" + entry.timestamp + "] " + LogTag(entry.type) + " " +
                SeverityTag(entry.severity) + " " + entry.message + "\n";
        }
        ImGui::SetClipboardText(copied.c_str());
    }

    // 多行日志使用真实行高的前缀和，保留完整滚动范围及不可见行的水平宽度。
    const float originY = ImGui::GetCursorPosY();
    std::size_t firstRow = 0, lastRow = m_FilteredEntries.size();
    if (!m_FilteredEntries.empty())
    {
        const float visibleTop = std::max(0.0f, ImGui::GetScrollY() - originY);
        const float visibleBottom = visibleTop + ImGui::GetWindowHeight();
        firstRow = static_cast<std::size_t>(std::upper_bound(
            m_RowOffsets.begin(), m_RowOffsets.end(), visibleTop) - m_RowOffsets.begin() - 1);
        lastRow = std::min(lastRow, static_cast<std::size_t>(std::lower_bound(
            m_RowOffsets.begin(), m_RowOffsets.end(), visibleBottom) - m_RowOffsets.begin()) + 1);
        ImGui::Dummy(ImVec2(m_ContentWidth, m_RowOffsets.back() - style.ItemSpacing.y));
        ImGui::SetCursorPosY(originY + m_RowOffsets[firstRow]);
    }

    for (std::size_t row = firstRow; row < lastRow; ++row)
    {
        const auto& entry = entries[m_FilteredEntries[row]];

        // Tag color  (source: Engine / Script)
        ImVec4 tagColor;
        const char* tag = LogTag(entry.type);
        switch (entry.type)
        {
        case VansConsoleLogType::Engine:
            tagColor = VansEditorTheme::Color(VansEditorColor::Success);   // green
            break;
        case VansConsoleLogType::Script:
            tagColor = VansEditorTheme::Color(VansEditorColor::Info);    // blue
            break;
        default:
            tagColor = VansEditorTheme::Color(VansEditorColor::Muted);
            break;
        }

        // Message color based on severity level
        ImVec4 msgColor;
        switch (entry.severity)
        {
        case VansConsoleSeverity::Warning:
            msgColor = VansEditorTheme::Color(VansEditorColor::Warning);   // yellow
            break;
        case VansConsoleSeverity::Error:
            msgColor = VansEditorTheme::Color(VansEditorColor::Error);    // red
            break;
        case VansConsoleSeverity::Info:
        default:
            msgColor = VansEditorTheme::Color(VansEditorColor::Text);  // white/light gray
            break;
        }

        // Timestamp
        ImGui::TextDisabled("[%s]", entry.timestamp.c_str());
        ImGui::SameLine();

        // Tag
        ImGui::TextColored(tagColor, "%s", tag);
        ImGui::SameLine();

        // Message (colored by severity)
        ImGui::TextColored(msgColor, "%s", entry.message.c_str());
    }

    if (!m_FilteredEntries.empty())
    {
        ImGui::SetCursorPosY(originY + m_RowOffsets.back() - style.ItemSpacing.y);
        ImGui::Dummy(ImVec2(0, 0));
    }

    const auto lastMatchingSequence = m_FilteredEntries.empty()
        ? 0 : entries[m_FilteredEntries.back()].sequence;
    if (m_AutoScroll && lastMatchingSequence != 0 &&
        (lastMatchingSequence != m_LastMatchingSequence || filterChanged || followChanged || focusRequested))
        ImGui::SetScrollHereY(1.0f);
    else if (filterChanged)
        ImGui::SetScrollY(0.0f);
    m_LastMatchingSequence = lastMatchingSequence;

    if (m_FilteredEntries.empty() && (!entries.empty() || m_FilterMode != 0 ||
        m_FilterSeverity != 0 || !m_Query.empty()))
    {
        ImGui::TextDisabled(u8"没有匹配的日志");
    }

    ImGui::EndChild();

    ImGui::PopFont();
    ImGui::End();
}
