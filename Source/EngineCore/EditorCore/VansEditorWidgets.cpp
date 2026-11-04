#include "VansEditorWidgets.h"
#include "VansEditorConfiguration.h"
#include "imgui_internal.h"
#include <algorithm>

namespace VansGraphics::VansEditorWidgets
{
namespace
{
bool DrawFoldout(const char* label, ImGuiTreeNodeFlags flags, bool component)
{
	if (component) TaskSpacing();
	else ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
	const float height = std::max(ImGui::GetFrameHeight(), VansEditorTheme::Metrics().headerHeight);
	ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Emphasis));
	ImGui::PushStyleColor(ImGuiCol_Header, component
		? VansEditorTheme::Color(VansEditorColor::Surface2) : ImVec4(0, 0, 0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x,
		std::max(0.0f, (height - ImGui::GetFontSize()) * 0.5f)));
	const bool open = ImGui::CollapsingHeader(label, flags);
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
	ImGui::PopFont();
	return open;
}
}
bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags)
{
	return DrawFoldout(label, flags, false);
}
void TaskSpacing()
{
	ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 3.0f));
}
void GroupHeader(const char* label)
{
	TaskSpacing();
	VansEditorFontScope font(VansEditorFont::Emphasis);
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
	ImGui::TextUnformatted(label);
	ImGui::PopStyleColor();
}
bool PrimaryButton(const char* label, const ImVec2& size)
{
	ImGui::PushStyleColor(ImGuiCol_Button, VansEditorTheme::Color(VansEditorColor::AccentSoft));
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Accent));
	const bool clicked = ImGui::Button(label, size);
	ImGui::PopStyleColor(2);
	return clicked;
}
bool HistoryButton(const char* label, const char* caption)
{
	const ImGuiStyle& style = ImGui::GetStyle();
	const float width = ImGui::CalcTextSize(caption).x + style.FramePadding.x * 2.0f;
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
	const bool clicked = ImGui::Button(label, ImVec2(width, 0));
	ImGui::PopStyleColor();
	const ImRect rectangle(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
	ImGui::RenderTextClipped(ImVec2(rectangle.Min.x + style.FramePadding.x, rectangle.Min.y + style.FramePadding.y),
		ImVec2(rectangle.Max.x - style.FramePadding.x, rectangle.Max.y - style.FramePadding.y),
		caption, nullptr, nullptr, style.ButtonTextAlign, &rectangle);
	return clicked;
}
void BeginProperty(const std::string& label)
{
	const auto& metrics = VansEditorTheme::Metrics();
	const float width = ImGui::GetContentRegionAvail().x;
	const float start = ImGui::GetCursorPosX();
	ImGui::GetCurrentWindow()->DC.CurrLineSize.y = std::max(
		ImGui::GetCurrentWindow()->DC.CurrLineSize.y, metrics.rowHeight - ImGui::GetStyle().ItemSpacing.y);
	ImGui::AlignTextToFramePadding();
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
	if (width < metrics.stackedPropertyWidth)
	{
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		ImGui::TextUnformatted(label.c_str());
		ImGui::PopTextWrapPos();
	}
	else
	{
		const float column = std::clamp(width * metrics.labelRatio, metrics.labelMinimum, metrics.labelMaximum);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::PushClipRect(origin, ImVec2(origin.x + column - ImGui::GetStyle().ItemInnerSpacing.x,
			origin.y + ImGui::GetFrameHeight()), true);
		ImGui::TextUnformatted(label.c_str());
		ImGui::PopClipRect();
		if (ImGui::IsItemHovered() && ImGui::CalcTextSize(label.c_str()).x > column)
			ImGui::SetTooltip("%s", label.c_str());
		ImGui::SameLine(start + column);
	}
	ImGui::PopStyleColor();
	ImGui::SetNextItemWidth(-1.0f);
}
float BeginPropertyValue(const char* label)
{
	const std::string text(label);
	BeginProperty(text.substr(0, text.find("##")));
	ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Monospace));
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float right = origin.x + ImGui::GetContentRegionAvail().x;
	const float maximumContentX = std::max(right, ImGui::GetCurrentWindow()->DC.CursorMaxPos.x);
	ImGui::PushClipRect(origin, ImVec2(right, origin.y + ImGui::GetFrameHeight()), true);
	return maximumContentX;
}
void EndPropertyValue(float maximumContentX)
{
	ImGui::PopClipRect();
	ImGui::PopFont();
	// 原生控件仍用原始 label 计算 ID，隐藏的重复标签不扩大横向内容范围。
	ImGui::GetCurrentWindow()->DC.CursorMaxPos.x =
		std::min(ImGui::GetCurrentWindow()->DC.CursorMaxPos.x, maximumContentX);
}
bool VectorProperty(const char* id, float* values, int count, float speed,
	float minimum, float maximum, const char* format)
{
	VansEditorFontScope font(VansEditorFont::Monospace);
	if (ImGui::GetContentRegionAvail().x >= VansEditorTheme::Metrics().stackedPropertyWidth)
		return ImGui::DragScalarN(id, ImGuiDataType_Float, values, count, speed, &minimum, &maximum, format);
	// 与原生 DragScalarN 相同的 label/index ID 层级及 Group item 语义。
	ImGui::BeginGroup();
	ImGui::PushID(id);
	bool changed = false;
	for (int index = 0; index < count; ++index)
	{
		ImGui::PushID(index);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(index == 0 ? "X" : index == 1 ? "Y" : index == 2 ? "Z" : "W");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		changed |= ImGui::DragFloat("", values + index, speed, minimum, maximum, format);
		ImGui::PopID();
	}
	ImGui::PopID();
	ImGui::EndGroup();
	return changed;
}
void ObjectHeading(const char* title, const char* subtitle)
{
	ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Heading));
	ImGui::TextWrapped("%s", title);
	ImGui::PopFont();
	if (subtitle && *subtitle)
	{
		ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Caption));
		ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
		ImGui::TextWrapped("%s", subtitle);
		ImGui::PopStyleColor();
		ImGui::PopFont();
	}
}
void StatusLabel(const char* text, VansEditorColor color)
{
	VansEditorFontScope font(VansEditorFont::Caption);
	const ImVec2 position = ImGui::GetCursorScreenPos();
	const float side = ImGui::GetFontSize() * 0.3f;
	const float y = position.y + (ImGui::GetTextLineHeight() - side) * 0.5f;
	ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(position.x, y), ImVec2(position.x + side, y + side),
		ImGui::GetColorU32(VansEditorTheme::Color(color)));
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + side + ImGui::GetStyle().ItemInnerSpacing.x);
	ImGui::TextColored(VansEditorTheme::Color(color), "%s", text);
}
bool ModeButton(const char* label, bool selected)
{
	if (selected) ImGui::PushStyleColor(ImGuiCol_Button, VansEditorTheme::Color(VansEditorColor::AccentSoft));
	const bool clicked = ImGui::Button(label);
	if (selected)
	{
		const ImVec2 minimum = ImGui::GetItemRectMin();
		const ImVec2 maximum = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(minimum.x, maximum.y - 2.0f * VansEditorTheme::ContentScale()),
			maximum, ImGui::GetColorU32(VansEditorTheme::Color(VansEditorColor::Accent)));
		ImGui::PopStyleColor();
	}
	return clicked;
}
void SameLineIfFits(float nextWidth)
{
	const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
	if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + nextWidth <= right)
		ImGui::SameLine();
}
VansScrollableBody::VansScrollableBody(const char* id, float footerHeight)
{
	const ImGuiID seed = ImGui::GetCurrentWindow()->IDStack.back();
	auto* storage = ImGui::GetStateStorage();
	ImGui::BeginChild(id, ImVec2(0.0f, std::max(ImGui::GetFrameHeight(), ImGui::GetContentRegionAvail().y - footerHeight)));
	ImGui::PushOverrideID(seed);
	ImGui::SetStateStorage(storage);
}
void VansScrollableBody::Close()
{
	if (!m_Open) return;
	ImGui::PopID();
	ImGui::EndChild();
	m_Open = false;
}
VansComponentHeaderResult ComponentHeader(const char* label, bool& enabled)
{
	const float width = ImGui::GetContentRegionAvail().x;
	const bool open = DrawFoldout(label, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, true);
	const ImGuiLastItemData header = GImGui->LastItemData;
	const ImVec2 origin = header.Rect.Min;
	const ImVec2 after = ImGui::GetCursorScreenPos();
	const float size = ImGui::GetFrameHeight();
	ImGui::SetCursorScreenPos(ImVec2(origin.x + std::max(0.0f, width - size * 2.4f),
		origin.y + std::max(0.0f, (header.Rect.GetHeight() - size) * 0.5f)));
	const bool changed = ImGui::Checkbox("##enabled", &enabled);
	ImGui::SameLine();
	if (ImGui::SmallButton("...##ComponentActions")) ImGui::OpenPopup("ComponentMenu");
	ImGui::SetCursorScreenPos(after);
	// 调用方的拖放与右键必须继续命中组件头，而不是最后绘制的菜单按钮。
	GImGui->LastItemData = header;
	return {open, changed};
}
void BuildInitialDockLayout(ImGuiID dockspace, const ImVec2& size)
{
	if (size.x <= 0.0f || size.y <= 0.0f || ImGui::DockBuilderGetNode(dockspace)) return;
	const auto& metrics = VansEditorTheme::Metrics();
	ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(dockspace, size);
	ImGuiID center = dockspace;
	ImGuiID inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right,
		std::clamp(metrics.inspectorWidth / size.x, 0.16f, 0.3f), nullptr, &center);
	ImGuiID hierarchy = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left,
		std::clamp(metrics.hierarchyWidth / std::max(1.0f, size.x - metrics.inspectorWidth), 0.12f, 0.25f), nullptr, &center);
	ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down,
		std::clamp(metrics.bottomPanelHeight / size.y, 0.2f, 0.4f), nullptr, &center);
	ImGui::DockBuilderDockWindow("Hierarchy", hierarchy);
	ImGui::DockBuilderDockWindow("Inspector", inspector);
	ImGui::DockBuilderDockWindow("Scene", center);
	for (const char* name : {"Project", "Console", "Profiler"}) ImGui::DockBuilderDockWindow(name, bottom);
	ImGui::DockBuilderFinish(dockspace);
}
}
