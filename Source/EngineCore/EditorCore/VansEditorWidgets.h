#pragma once

#include "VansEditorTheme.h"
#include <string>

namespace VansGraphics::VansEditorWidgets
{
// 保留原 ImGui ID、折叠状态与最后一个业务 item；不拥有领域状态。
bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags = 0);
void GroupHeader(const char* label);
void TaskSpacing();
bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0, 0));
// 缩短历史按钮的显示文字，继续由原生 Button 使用原 label/ID 处理输入。
bool HistoryButton(const char* label, const char* caption);
void BeginProperty(const std::string& label);
// 只移动标签并裁切原控件的重复标签；回调保留原 ID、范围与最后 item。
float BeginPropertyValue(const char* label);
void EndPropertyValue(float maximumContentX);
bool VectorProperty(const char* id, float* values, int count, float speed,
	float minimum = 0.0f, float maximum = 0.0f, const char* format = "%.3f");
template<class Draw> bool PropertyRow(const char* label, Draw draw)
{
	const float maximumContentX = BeginPropertyValue(label);
	const bool changed = draw();
	EndPropertyValue(maximumContentX);
	return changed;
}
void ObjectHeading(const char* title, const char* subtitle);
void StatusLabel(const char* text, VansEditorColor color);
bool ModeButton(const char* label, bool selected);
void SameLineIfFits(float nextWidth);
// 单一属性滚动区；共享原父窗口 ID/storage，固定动作区仍处于原命令上下文。
class VansScrollableBody final
{
public:
	VansScrollableBody(const char* id, float footerHeight);
	~VansScrollableBody() { Close(); }
	void Close();
	VansScrollableBody(const VansScrollableBody&) = delete;
	VansScrollableBody& operator=(const VansScrollableBody&) = delete;
private:
	bool m_Open = true;
};
struct VansComponentHeaderResult { bool open; bool enabledChanged; };
VansComponentHeaderResult ComponentHeader(const char* label, bool& enabled);
// 只补齐没有有效 Dock 根节点的首次布局，已有 ini 节点保持不动。
void BuildInitialDockLayout(ImGuiID dockspace, const ImVec2& size);
}
