#include "VansEditorWidgets.h"
#include "VansEditorConfiguration.h"
#include "imgui_internal.h"
#include <algorithm>

namespace VansGraphics::VansEditorWidgets
{
ViewportImageInteraction ViewportImage(ImTextureID texture, const ImVec2& size)
{
    ImGui::Image(texture, size);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
        ImGui::SetWindowFocus();
    const auto* window = ImGui::GetCurrentWindow();
    return {window->ID, window->MoveId, hovered};
}

namespace
{
bool ResolveViewportInput(const ViewportImageInteraction& interaction, bool commands)
{
    if (!interaction.windowId) return false;
    const auto& context = *ImGui::GetCurrentContext();
    const auto* window = ImGui::FindWindowByID(interaction.windowId);
    if (!window) return false;
    const bool focused = context.NavWindow && window &&
        (context.NavWindow == window || context.NavWindow->RootWindow == window);
    const bool hoveredInFocusedViewport = interaction.hovered && context.NavWindow &&
        context.NavWindow->Viewport == window->Viewport;
    const bool ownsInput = commands ? focused || hoveredInFocusedViewport : focused && interaction.hovered;
    // Image 背景按住会占用 MoveId，即使窗口没有移动；这是内容交互，不是文本/工具控件。
    return ownsInput && !context.IO.AppFocusLost && !context.MovingWindow &&
        (!context.ActiveId || context.ActiveId == interaction.backgroundInteractionId) &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::GetDragDropPayload() == nullptr;
}
}

bool CanReceiveViewportInput(const ViewportImageInteraction& interaction)
{
    return ResolveViewportInput(interaction, false);
}

bool CanReceiveViewportCommands(const ViewportImageInteraction& interaction)
{
    return ResolveViewportInput(interaction, true);
}

namespace
{
bool DrawFoldout(const char* label, ImGuiTreeNodeFlags flags, bool component, const char* caption = nullptr)
{
	if (component) TaskSpacing();
	const float height = std::max(ImGui::GetFrameHeight(), VansEditorTheme::Metrics().headerHeight);
	ImGui::PushFont(VansEditorTheme::Font(VansEditorFont::Emphasis));
	ImGui::PushStyleColor(ImGuiCol_Header, VansEditorTheme::Color(VansEditorColor::Surface2));
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x,
		std::max(0.0f, (height - ImGui::GetFontSize()) * 0.5f)));
	const bool open = caption
		? ImGui::TreeNodeEx(label, flags | ImGuiTreeNodeFlags_CollapsingHeader, "%s", caption)
		: ImGui::CollapsingHeader(label, flags);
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
bool SectionHeader(const char* label, const char* caption, ImGuiTreeNodeFlags flags)
{
	return DrawFoldout(label, flags, false, caption);
}
VansPanelIdentity::VansPanelIdentity()
	: m_Id(ImGui::GetID("")), m_Storage(ImGui::GetStateStorage()) {}
VansPanelIdentityScope::VansPanelIdentityScope(const VansPanelIdentity& identity)
	: m_PreviousStorage(ImGui::GetStateStorage())
{
	ImGui::SetStateStorage(identity.m_Storage);
	ImGui::PushOverrideID(identity.m_Id);
}
VansPanelIdentityScope::~VansPanelIdentityScope()
{
	ImGui::PopID();
	ImGui::SetStateStorage(m_PreviousStorage);
}
void TaskSpacing()
{
	// Dummy 自身已经计入 ItemSpacing；避免把组间留白重复加一遍。
	ImGui::Dummy(ImVec2(0, 0));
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
	ImGui::PushStyleColor(ImGuiCol_Button, VansEditorTheme::Color(VansEditorColor::Surface2));
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Text));
	const bool clicked = ImGui::Button(label, size);
	ImGui::PopStyleColor(2);
	return clicked;
}
void PanelHeader(const char* caption, VansEditorIcon icon)
{
	const auto& metrics = VansEditorTheme::Metrics();
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 end(origin.x + ImGui::GetContentRegionAvail().x, origin.y + metrics.headerHeight);
	auto* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(origin, end, VansEditorTheme::ColorU32(VansEditorColor::Surface2));
	draw->AddRect(origin, end, VansEditorTheme::ColorU32(VansEditorColor::Line));
	const float inset = ImGui::GetStyle().FramePadding.x;
	const float iconSize = ImGui::GetFontSize();
	DrawEditorIcon(icon, ImVec2(origin.x + inset, origin.y + (metrics.headerHeight - iconSize) * .5f), iconSize);
	const ImVec2 textStart(origin.x + inset * 2 + iconSize, origin.y);
	ImGui::RenderTextClipped(textStart, end, caption, nullptr, nullptr, ImVec2(0, .5f));
	ImGui::Dummy(ImVec2(end.x - origin.x, metrics.headerHeight));
}
bool IconSelectable(const char* id, const char* caption, VansEditorIcon icon, bool selected)
{
	const float height = VansEditorTheme::Metrics().rowHeight;
	if (selected) ImGui::PushStyleColor(ImGuiCol_HeaderHovered, VansEditorTheme::Color(VansEditorColor::AccentSoft));
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
	const bool pressed = ImGui::Selectable(id, selected, 0, ImVec2(0, height));
	ImGui::PopStyleColor();
	if (selected) ImGui::PopStyleColor();
	const ImRect rect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
	const float inset = ImGui::GetStyle().FramePadding.x;
	const float iconSize = ImGui::GetFontSize();
	DrawEditorIcon(icon, ImVec2(rect.Min.x + inset, rect.Min.y + (height - iconSize) * .5f), iconSize);
	const ImVec2 textStart(rect.Min.x + inset * 2 + iconSize, rect.Min.y);
	ImGui::RenderTextClipped(textStart, rect.Max, caption, nullptr, nullptr, ImVec2(0, .5f), &rect);
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
		ImGui::CalcTextSize(caption).x > rect.Max.x - textStart.x)
		ImGui::SetTooltip("%s", caption);
	return pressed;
}
float IconTreeCaptionOffset()
{
	return ImGui::GetTreeNodeToLabelSpacing() + ImGui::GetTextLineHeight() +
		ImGui::GetStyle().ItemInnerSpacing.x;
}

bool IconTreeNode(const char* id, const char* caption, VansEditorIcon icon, ImGuiTreeNodeFlags flags)
{
	const bool open = ImGui::TreeNodeEx(id, flags, "%s", "");
	if (ImGui::IsItemVisible())
	{
		const ImVec2 origin = ImGui::GetItemRectMin();
		const float size = ImGui::GetTextLineHeight();
		const float y = origin.y + (ImGui::GetItemRectSize().y - size) * .5f;
		DrawEditorIcon(icon, ImVec2(origin.x + ImGui::GetTreeNodeToLabelSpacing(), y), size);
		ImGui::RenderText(ImVec2(origin.x + IconTreeCaptionOffset(), y), caption, nullptr, false);
	}
	return open;
}

bool ToolbarButton(const char* id, const ImVec2& size, bool selected)
{
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0.0f);
	ImGui::PushStyleColor(ImGuiCol_Button,selected?VansEditorTheme::Color(VansEditorColor::AccentSoft):ImVec4(0,0,0,0));
	const bool pressed=ImGui::Button(id,size);
	ImGui::PopStyleColor();ImGui::PopStyleVar();
	if(ImGui::IsItemHovered() || ImGui::IsItemActive())
		ImGui::RenderFrameBorder(ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),0);
	return pressed;
}
bool IconButton(const char* id, const char* caption, VansEditorIcon icon, bool selected)
{
	const float height=VansEditorTheme::Metrics().toolbarHeight-4.0f*VansEditorTheme::ContentScale();
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0,0,0,0));
	const bool pressed=ToolbarButton(id,ImVec2(height,height),selected);
	ImGui::PopStyleColor();
	const auto minimum=ImGui::GetItemRectMin();
	const float inset=4.0f*VansEditorTheme::ContentScale();
	DrawEditorIcon(icon,ImVec2(minimum.x+inset,minimum.y+inset),height-inset*2);
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",caption);
	return pressed;
}
float ToolTileWidth()
{
	return VansEditorTheme::Metrics().toolbarHeight * 1.5f;
}
bool ToolTile(const char* id, const char* caption, VansEditorIcon icon, bool selected)
{
	const float width = ToolTileWidth();
	const float inset = ImGui::GetStyle().FramePadding.x;
	const float iconSize = VansEditorTheme::Metrics().toolbarHeight;
	const float height = iconSize + ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 3;
	if (selected) {
		ImGui::PushStyleColor(ImGuiCol_Button, VansEditorTheme::Color(VansEditorColor::AccentSoft));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, VansEditorTheme::Color(VansEditorColor::AccentSoft));
	}
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
	const bool pressed = ImGui::Button(id, ImVec2(width, height));
	ImGui::PopStyleColor();
	if (selected) ImGui::PopStyleColor(2);
	if (ImGui::IsItemVisible()) {
		const ImRect rect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
		DrawEditorIcon(icon, ImVec2(rect.Min.x + (width-iconSize)*.5f,
			rect.Min.y + ImGui::GetStyle().FramePadding.y), iconSize);
		ImGui::RenderTextClipped(ImVec2(rect.Min.x+inset, rect.Max.y-ImGui::GetFontSize()-ImGui::GetStyle().FramePadding.y),
			ImVec2(rect.Max.x-inset, rect.Max.y), caption, nullptr, nullptr, ImVec2(.5f, 0), &rect);
		if (selected) ImGui::GetWindowDrawList()->AddRect(rect.Min, rect.Max,
			VansEditorTheme::ColorU32(VansEditorColor::Accent), 0, 0, VansEditorTheme::ContentScale());
	}
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s\n%s", caption, id);
	return pressed;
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
bool BeginMenu(const char* label, const char* caption, bool enabled, std::optional<VansEditorIcon> icon)
{
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	auto* window = ImGui::GetCurrentWindow();
	const bool open = ImGui::BeginMenuEx(label, icon ? u8"\u3000" : nullptr, enabled, caption);
	if (icon && window->DC.LayoutType != ImGuiLayoutType_Horizontal)
	{
		// BeginMenu 已可能切入子弹窗；图标仍提交到原菜单的绘制列表及裁剪区。
		ImGui::BeginDisabled(!enabled);
		DrawEditorIcon(*icon, ImVec2(origin.x + window->DC.MenuColumns.OffsetIcon, origin.y),
			ImGui::GetFontSize(), window->DrawList);
		ImGui::EndDisabled();
	}
	return open;
}
bool MenuItem(const char* label, const char* caption, const char* shortcut,
	bool selected, bool enabled, std::optional<VansEditorIcon> icon)
{
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	auto* window = ImGui::GetCurrentWindow();
	const bool pressed = ImGui::MenuItemEx(label, icon ? u8"\u3000" : nullptr, shortcut, selected, enabled, caption);
	if (icon && ImGui::IsItemVisible() && window->DC.LayoutType != ImGuiLayoutType_Horizontal)
	{
		ImGui::BeginDisabled(!enabled);
		DrawEditorIcon(*icon, ImVec2(origin.x + window->DC.MenuColumns.OffsetIcon, origin.y), ImGui::GetFontSize());
		ImGui::EndDisabled();
	}
	return pressed;
}
void BeginProperty(const std::string& label, bool compact)
{
	const auto& metrics = VansEditorTheme::Metrics();
	const float width = ImGui::GetContentRegionAvail().x;
	ImGui::GetCurrentWindow()->DC.CurrLineSize.y = std::max(
		ImGui::GetCurrentWindow()->DC.CurrLineSize.y, metrics.rowHeight - ImGui::GetStyle().ItemSpacing.y);
	ImGui::AlignTextToFramePadding();
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
	if (width < (compact ? metrics.labelMinimum * 2.5f : metrics.stackedPropertyWidth))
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
		// Table 已带当前列偏移；SameLine 的局部 offset 会重复叠加列起点。
		ImGui::SameLine();
		ImGui::SetCursorScreenPos(ImVec2(origin.x + column, origin.y));
	}
	ImGui::PopStyleColor();
	ImGui::SetNextItemWidth(-1.0f);
}
float BeginPropertyValue(const char* label, bool compact)
{
	const std::string text(label);
	BeginProperty(text.substr(0, text.find("##")), compact);
	return BeginValueField();
}
float BeginValueField()
{
	ImGui::SetNextItemWidth(-1.0f);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float right = origin.x + ImGui::GetContentRegionAvail().x;
	const float maximumContentX = std::max(right, ImGui::GetCurrentWindow()->DC.CursorMaxPos.x);
	// 只隐藏重复的右侧标签；多行/集合字段使用真实高度，不裁成单行。
	ImGui::PushClipRect(origin, ImVec2(right, ImGui::GetCurrentWindow()->ClipRect.Max.y), true);
	return maximumContentX;
}
void EndPropertyValue(float maximumContentX)
{
	ImGui::PopClipRect();
	// 原生控件仍用原始 label 计算 ID，隐藏的重复标签不扩大横向内容范围。
	ImGui::GetCurrentWindow()->DC.CursorMaxPos.x =
		std::min(ImGui::GetCurrentWindow()->DC.CursorMaxPos.x, maximumContentX);
}
bool BooleanProperty(const char* label, const char* caption, bool* value, bool compact)
{
	const float maximumContentX = BeginPropertyValue(caption, compact);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImGui::PushClipRect(origin, ImVec2(origin.x + ImGui::GetFrameHeight(),
		ImGui::GetCurrentWindow()->ClipRect.Max.y), true);
	const bool changed = ImGui::Checkbox(label, value);
	ImGui::PopClipRect();
	EndPropertyValue(maximumContentX);
	return changed;
}
VansPropertyCombo::VansPropertyCombo(const char* label, const char* preview, ImGuiComboFlags flags, const char* caption, bool compact)
	: m_MaximumContentX(BeginPropertyValue(caption ? caption : label, compact)), m_Open(ImGui::BeginCombo(label, preview, flags))
{
	if (!m_Open) EndPropertyValue(m_MaximumContentX);
}
VansPropertyCombo::~VansPropertyCombo()
{
	if (!m_Open) return;
	ImGui::EndCombo();
	EndPropertyValue(m_MaximumContentX);
}
bool VectorProperty(const char* id, float* values, int count, float speed,
	float minimum, float maximum, const char* format)
{
	// 与 DragScalarN 相同的 label/index ID 和 Group 语义；轴标仅绘制，不建业务状态。
	const float width = ImGui::GetContentRegionAvail().x;
	const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
	const float axisWidth = ImGui::GetFrameHeight() * 0.85f;
	const float valueWidth = ImGui::CalcTextSize("-000.000").x + ImGui::GetStyle().FramePadding.x * 2.0f;
	// 此处宽度已经是属性值列，不能再次套用整行 label/value 的堆叠阈值。
	const bool horizontal = width >= count * (axisWidth + valueWidth) + spacing * (count - 1);
	const float fieldWidth = horizontal ? (width - spacing * (count - 1)) / count : width;
	const unsigned axisColors[] = {0x874747, 0x4D733E, 0x3D558A, 0x696969};
	ImGui::BeginGroup();
	ImGui::PushID(id);
	bool changed = false;
	for (int index = 0; index < count; ++index)
	{
		if (index != 0 && horizontal) ImGui::SameLine(0.0f, spacing);
		ImGui::PushID(index);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const char* axis = index == 0 ? "X" : index == 1 ? "Y" : index == 2 ? "Z" : "W";
		auto* draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(origin, ImVec2(origin.x + axisWidth, origin.y + ImGui::GetFrameHeight()),
			ImGui::GetColorU32(VansEditorTheme::FromSRGB(axisColors[std::min(index, 3)])));
		draw->AddText(ImVec2(origin.x + (axisWidth - ImGui::CalcTextSize(axis).x) * 0.5f,
			origin.y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), axis);
		ImGui::Dummy(ImVec2(axisWidth, ImGui::GetFrameHeight()));
		ImGui::SameLine(0.0f, 0.0f);
		ImGui::SetNextItemWidth(std::max(1.0f, fieldWidth - axisWidth));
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
		ImGui::GetWindowDrawList()->AddRect(minimum, maximum,
			ImGui::GetColorU32(VansEditorTheme::Color(VansEditorColor::Accent)), 0.0f, 0,
			VansEditorTheme::ContentScale());
		ImGui::PopStyleColor();
	}
	return clicked;
}
void SameLineIfFits(float nextWidth)
{
	const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
	if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + nextWidth <= right)
		ImGui::SameLine();
}
VansScrollableBody::VansScrollableBody(const char* id, float footerHeight, ImGuiWindowFlags flags)
{
	const ImGuiID seed = ImGui::GetCurrentWindow()->IDStack.back();
	auto* storage = ImGui::GetStateStorage();
	ImGui::BeginChild(id, ImVec2(0.0f, std::max(ImGui::GetFrameHeight(), ImGui::GetContentRegionAvail().y - footerHeight)),
		ImGuiChildFlags_None, flags);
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
void PrepareDialogWindow()
{
	const auto* viewport = ImGui::GetWindowViewport();
	const auto& metrics = VansEditorTheme::Metrics();
	const ImVec2 available(std::max(1.0f, viewport->WorkSize.x - metrics.toolbarHeight * 2),
		std::max(1.0f, viewport->WorkSize.y - metrics.toolbarHeight * 2));
	if (!(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasSize))
		ImGui::SetNextWindowSize(ImVec2(std::min(metrics.dialogWindowSize[0], available.x),
			std::min(metrics.dialogWindowSize[1], available.y)), ImGuiCond_FirstUseEver);
	if (!(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasPos))
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
			viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(metrics.dialogMinimumSize[0], available.x),
		std::min(metrics.dialogMinimumSize[1], available.y)), available);
}
void PrepareCompactPopup(bool centered)
{
	const auto* viewport = ImGui::GetWindowViewport();
	const auto& metrics = VansEditorTheme::Metrics();
	const float width = std::min(metrics.dialogMinimumSize[0],
		std::max(1.0f, viewport->WorkSize.x - metrics.toolbarHeight * 2));
	ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0),
		ImVec2(width, std::max(1.0f, viewport->WorkSize.y - metrics.toolbarHeight * 2)));
	if (centered && !(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasPos))
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * .5f,
			viewport->WorkPos.y + viewport->WorkSize.y * .5f), ImGuiCond_Appearing, ImVec2(.5f, .5f));
}
void PrepareDocumentWindow()
{
	const auto* viewport = ImGui::GetMainViewport();
	const auto& metrics = VansEditorTheme::Metrics();
	const ImVec2 available(std::max(1.0f, viewport->WorkSize.x - metrics.toolbarHeight * 2),
		std::max(1.0f, viewport->WorkSize.y - metrics.toolbarHeight * 2));
	// 调用方显式提供的几何优先；不覆盖 dock 或测试宿主的布局。
	if (!(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasSize))
		ImGui::SetNextWindowSize(ImVec2(std::min(metrics.documentWindowSize[0], available.x),
			std::min(metrics.documentWindowSize[1], available.y)), ImGuiCond_FirstUseEver);
	if (!(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasPos))
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
			viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(metrics.documentMinimumSize[0], available.x),
		std::min(metrics.documentMinimumSize[1], available.y)), ImVec2(FLT_MAX, FLT_MAX));
}
void PrepareCompanionWindow(const char* anchor)
{
	const auto& metrics = VansEditorTheme::Metrics();
	const auto* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowSize(ImVec2(std::min(metrics.dialogMinimumSize[0], viewport->WorkSize.x*.8f),
		std::min(metrics.dialogWindowSize[1], viewport->WorkSize.y*.7f)), ImGuiCond_FirstUseEver);
	if (const auto* window = ImGui::FindWindowByName(anchor); window && window->DockId)
		ImGui::SetNextWindowDockID(window->DockId, ImGuiCond_FirstUseEver);
}
bool RevealCurrentDockTab()
{
	const auto* window=ImGui::GetCurrentWindow();
	if(!window->DockNode || window->DockTabIsVisible) return true;
	auto* tabs=window->DockNode->TabBar;
	if(!tabs) return false;
	auto* tab=ImGui::TabBarFindTabByID(tabs,window->TabId);
	if(!tab) return false;
	ImGui::TabBarQueueFocus(tabs,tab);
	return true;
}
}
