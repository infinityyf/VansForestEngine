#pragma once
#include <optional>

#include "VansEditorTheme.h"
#include "VansEditorIconPainter.h"
#include <string>

namespace VansGraphics::VansEditorWidgets
{
struct ViewportImageInteraction
{
    ImGuiID windowId = 0;
    ImGuiID backgroundInteractionId = 0;
    bool hovered = false;
};
// 不增加边框/内边距；图像首击在本帧取得内容焦点，保留 Image 的拖放区域。
ViewportImageInteraction ViewportImage(ImTextureID texture, const ImVec2& size);
bool CanReceiveViewportInput(const ViewportImageInteraction& interaction);
// 编辑命令可由同一原生窗口内的悬浮 Scene 接收，文本/弹窗/其他原生窗仍拥有自己的输入。
bool CanReceiveViewportCommands(const ViewportImageInteraction& interaction);
// 保留原 ImGui ID、折叠状态与最后一个业务 item；不拥有领域状态。
bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags = 0);
bool SectionHeader(const char* label, const char* caption, ImGuiTreeNodeFlags flags = 0);
void GroupHeader(const char* label);
// 固定分区标题和紧凑图文行；只呈现真实内容，不添加装饰性的关闭命令。
void PanelHeader(const char* caption, VansEditorIcon icon);
bool IconSelectable(const char* id, const char* caption, VansEditorIcon icon, bool selected = false);
float IconTreeCaptionOffset();
bool IconTreeNode(const char* id, const char* caption, VansEditorIcon icon, ImGuiTreeNodeFlags flags);
void TaskSpacing();
bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0, 0));
// 工具栏默认无边框；hover/按下才画框，持续选中用底色表示。保留原生输入与 ID。
bool ToolbarButton(const char* id, const ImVec2& size, bool selected = false);
bool IconButton(const char* id, const char* caption, VansEditorIcon icon, bool selected = false);
// 原生 Button 的命中/键盘/disabled 语义；统一的图标+文字工具格，调用方拥有选择与命令。
bool ToolTile(const char* id, const char* caption, VansEditorIcon icon, bool selected = false);
float ToolTileWidth();
// 缩短历史按钮的显示文字，继续由原生 Button 使用原 label/ID 处理输入。
bool HistoryButton(const char* label, const char* caption);
// 菜单仍由原生 ImGui 处理 ID/Popup/快捷键；caption 只参与布局和绘制。
bool BeginMenu(const char* label, const char* caption, bool enabled = true,
	std::optional<VansEditorIcon> icon = std::nullopt);
bool MenuItem(const char* label, const char* caption, const char* shortcut = nullptr,
	bool selected = false, bool enabled = true, std::optional<VansEditorIcon> icon = std::nullopt);
void BeginProperty(const std::string& label, bool compact = false);
// 只移动标签并裁切原控件的重复标签；回调保留原 ID、范围与最后 item。
float BeginPropertyValue(const char* label, bool compact = false);
// 表格列已呈现标签时，仅填满并裁切值区；原生控件继续使用原 label/ID。
float BeginValueField();
void EndPropertyValue(float maximumContentX);
// 属性表中的布尔值只绘制勾选框；原 label 保留输入 ID、键盘与 disabled 语义。
bool BooleanProperty(const char* label, const char* caption, bool* value, bool compact = false);
bool VectorProperty(const char* id, float* values, int count, float speed,
	float minimum = 0.0f, float maximum = 0.0f, const char* format = "%.3f");
template<class Draw> bool PropertyRow(const char* label, Draw draw)
{
	const float maximumContentX = BeginPropertyValue(label);
	const bool changed = draw();
	EndPropertyValue(maximumContentX);
	return changed;
}
// 短标签与标量参数可在更窄的工具面板保持两列；仍按统一 label 度量与裁剪处理。
template<class Draw> bool CompactPropertyRow(const char* label, Draw draw)
{
	const float maximumContentX = BeginPropertyValue(label, true);
	const bool changed = draw();
	EndPropertyValue(maximumContentX);
	return changed;
}
template<class Draw> bool ValueField(Draw draw)
{
	const float maximumContentX = BeginValueField();
	const bool changed = draw();
	EndPropertyValue(maximumContentX);
	return changed;
}
// 先完成原生 Combo popup，再恢复父属性行裁剪；作用域退出也必须配对。
class VansPropertyCombo final
{
public:
	VansPropertyCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0, const char* caption = nullptr, bool compact = false);
	~VansPropertyCombo();
	explicit operator bool() const { return m_Open; }
	VansPropertyCombo(const VansPropertyCombo&) = delete;
	VansPropertyCombo& operator=(const VansPropertyCombo&) = delete;
private:
	float m_MaximumContentX;
	bool m_Open;
};
void ObjectHeading(const char* title, const char* subtitle);
void StatusLabel(const char* text, VansEditorColor color);
bool ModeButton(const char* label, bool selected);
void SameLineIfFits(float nextWidth);
// 文档窗口首次打开使用统一可用尺寸；普通帧保留用户位置及布局。
void PrepareDocumentWindow();
// 有界对话框首次尺寸与居中；度量来自统一配置，普通帧保持用户调整。
void PrepareDialogWindow();
// 少量字段或确认提示使用紧凑宽度；保留原 Popup/Modal 类型及关闭规则。
void PrepareCompactPopup(bool centered = false);
// 新的同工具分区首次随已有锚点停靠；已有 ini/用户浮动位置不覆盖。
void PrepareCompanionWindow(const char* anchor);
// 只请求当前停靠页可见，不抢键盘焦点；新 tab 尚未注册时返回 false，供调用方下一帧重试。
bool RevealCurrentDockTab();
// 将既有内容移到另一可视分区时保留控件身份与折叠状态；仅当帧使用。
class VansPanelIdentityScope;
class VansPanelIdentity final
{
public:
	VansPanelIdentity();
private:
	friend class VansPanelIdentityScope;
	ImGuiID m_Id;
	ImGuiStorage* m_Storage;
};
class VansPanelIdentityScope final
{
public:
	explicit VansPanelIdentityScope(const VansPanelIdentity& identity);
	~VansPanelIdentityScope();
	VansPanelIdentityScope(const VansPanelIdentityScope&) = delete;
	VansPanelIdentityScope& operator=(const VansPanelIdentityScope&) = delete;
private:
	ImGuiStorage* m_PreviousStorage;
};
// 单一属性滚动区；共享原父窗口 ID/storage，固定动作区仍处于原命令上下文。
class VansScrollableBody final
{
public:
	VansScrollableBody(const char* id, float footerHeight, ImGuiWindowFlags flags = 0);
	~VansScrollableBody() { Close(); }
	void Close();
	VansScrollableBody(const VansScrollableBody&) = delete;
	VansScrollableBody& operator=(const VansScrollableBody&) = delete;
private:
	bool m_Open = true;
};
struct VansComponentHeaderResult { bool open; bool enabledChanged; };
VansComponentHeaderResult ComponentHeader(const char* label, bool& enabled);
}
