#include "VansAnimationClipEventsPanel.h"
#include "../VansEditorWidgets.h"
#include <algorithm>
#include <cstdio>

using namespace VansGraphics;

VansAnimationClipEventsAction VansGraphics::DrawAnimationClipEventsPanel(
	Vans::EditorAPI::AnimationClipEventDocument& document, bool& dirty,
	const char* displayName, const std::string& error)
{
	VansEditorWidgets::PanelHeader(u8"动画事件 / Clip Events", VansEditorIcon::Timeline);
	ImGui::TextWrapped(u8"%s  |  %.3f 秒%s", displayName, document.duration, dirty ? u8"  |  已修改" : "");
	ImGui::TextWrapped(u8"事件按 Clip 播放时间触发，具体响应由 GAF 订阅决定。");
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	const float errorHeight = error.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing() * 3;
	const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 2 + errorHeight;
	const float tableHeight = std::max(ImGui::GetFrameHeight() * 2,
		ImGui::GetContentRegionAvail().y - footerHeight);
	if (ImGui::BeginTable("##clip-events", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp,
		ImVec2(0, tableHeight)))
	{
		ImGui::TableSetupColumn(u8"时间 (s)", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.5f);
		ImGui::TableSetupColumn(u8"名称 / Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("Payload (JSON)", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn(u8"操作", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableHeadersRow();
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			int removedIndex = -1;
			for (size_t index = 0; index < document.events.size(); ++index)
			{
				auto& event = document.events[index];
				ImGui::PushID(static_cast<int>(index));
				char name[256], payload[1024];
				std::snprintf(name, sizeof(name), "%s", event.name.c_str());
				std::snprintf(payload, sizeof(payload), "%s", event.payloadJson.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				dirty |= VansEditorWidgets::ValueField([&] {
					return ImGui::DragFloat("Time (s)", &event.time, 0.001f, 0, document.duration, "%.3f"); });
				ImGui::TableSetColumnIndex(1);
				if (VansEditorWidgets::ValueField([&] { return ImGui::InputText("Name", name, sizeof(name)); }))
				{ event.name = name; dirty = true; }
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", event.name.c_str());
				ImGui::TableSetColumnIndex(2);
				if (VansEditorWidgets::ValueField([&] { return ImGui::InputText("Payload (JSON)", payload, sizeof(payload)); }))
				{ event.payloadJson = payload; dirty = true; }
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", event.payloadJson.c_str());
				ImGui::TableSetColumnIndex(3);
				if (VansEditorWidgets::HistoryButton("Remove", u8"移除"))
					removedIndex = static_cast<int>(index);
				ImGui::PopID();
			}
			// 本帧结束行提交后再删除，避免键盘激活在重排后的同一 ID 上重复生效。
			if (removedIndex >= 0)
			{ document.events.erase(document.events.begin() + removedIndex); dirty = true; }
			if (document.events.empty())
			{
				ImGui::TableNextRow(); ImGui::TableSetColumnIndex(1);
				ImGui::TextDisabled(u8"暂无事件");
			}
		}
		ImGui::EndTable();
	}
	if (!error.empty())
	{
		ImGui::BeginChild("##clip-event-error", ImVec2(0, errorHeight));
		ImGui::TextWrapped("%s", error.c_str());
		ImGui::EndChild();
	}
	ImGui::Separator();
	if (VansEditorWidgets::HistoryButton("Add Event", u8"添加事件"))
	{ document.events.push_back({0, 0.0f, "NewEvent", "null"}); dirty = true; }
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"保存事件").x + ImGui::GetStyle().FramePadding.x * 2);
	auto action = VansAnimationClipEventsAction::None;
	if (VansEditorWidgets::HistoryButton("Save Clip Events", u8"保存事件")) action = VansAnimationClipEventsAction::Save;
	const char* closeCaption = dirty ? u8"放弃并关闭" : u8"关闭";
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(closeCaption).x + ImGui::GetStyle().FramePadding.x * 2);
	if (VansEditorWidgets::HistoryButton(dirty ? "Discard and Close" : "Close", closeCaption))
		action = VansAnimationClipEventsAction::Close;
	return action;
}
