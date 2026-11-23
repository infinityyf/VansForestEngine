#include "../VansEditorWidgets.h"
#include "VansAIDebugWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IAIEditorAPI.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace VansGraphics
{
void VansAIDebugWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IAIEditorAPI& aiAPI = editorAPI;
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::AIDebug)) return;
	VansEditorWidgets::PrepareCompanionWindow("Inspector");
	if (!ImGui::Begin("AI Debug", VansEditorWindow::WindowOpenState(VansEditorWindowId::AIDebug)))
	{
		ImGui::End();
		return;
	}

	const Vans::EditorAPI::VansAIDiagnosticsSnapshot snapshot =
		aiAPI.GetAIDiagnosticsSnapshot();
	if (!snapshot.available)
	{
		ImGui::TextDisabled(u8"当前没有可诊断的 AI 场景。");
		ImGui::End();
		return;
	}

	static ImGuiTextFilter filter;
	ImGui::SetNextItemWidth(-1.0f);
	if (ImGui::InputTextWithHint("##AgentSearch", u8"搜索对象、行为、状态或目标…",
		filter.InputBuf, sizeof(filter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll))
		filter.Build();

	ImGui::Text(u8"智能体 %zu%s", snapshot.totalAgents, snapshot.truncated ? u8"（显示已截断）" : "");
	if (snapshot.agents.empty())
		ImGui::TextDisabled(u8"当前没有活动的 AI 智能体。");

	bool hasMatch = false;

	for (const Vans::EditorAPI::VansAIAgentDebugState& agent : snapshot.agents)
	{
		if (filter.IsActive() && !filter.PassFilter((agent.entityName + " " + agent.entityGuid + " " +
			agent.behaviorName + " " + agent.currentState + " " + agent.targetName + " " + agent.targetGuid).c_str()))
			continue;
		hasMatch = true;
		const char* label = agent.entityName.empty() ? u8"未命名智能体" : agent.entityName.c_str();
		if (!ImGui::TreeNode(agent.entityGuid.c_str(), "%s", label))
			continue;
		ImGui::PushTextWrapPos(0.0f);
		ImGui::Text(u8"对象 GUID  %s", agent.entityGuid.empty() ? "-" : agent.entityGuid.c_str());
		ImGui::Text(u8"行为  %s", agent.behaviorName.empty() ? "(none)" : agent.behaviorName.c_str());
		ImGui::Text(u8"状态  %s    初始化  %s", agent.currentState.c_str(),
			agent.initialized ? "true" : "false");
		ImGui::Text(u8"目标  %s", agent.targetName.empty() ? "(none)" : agent.targetName.c_str());
		if (!agent.targetGuid.empty()) ImGui::TextDisabled("%s", agent.targetGuid.c_str());
		ImGui::Text(u8"目标可见  本次 %s    保持 %s",
			agent.rawTargetVisible ? "true" : "false",
			agent.targetVisible ? "true" : "false");
		ImGui::Text(u8"移动  %s    请求速度 %.3f",
			agent.movementBlocked ? "blocked" : "enabled", agent.commandedSpeed);
		ImGui::Text(u8"路径  %s / %s    请求原因 %s",
			agent.pathStatus.c_str(), agent.pathFailure.c_str(),
			agent.lastPathRequestReason.c_str());
		ImGui::Text(u8"路径点  %d    当前 %d",
			static_cast<int>(agent.waypointCount), static_cast<int>(agent.waypointIndex));
		if (agent.hasPatrolDestination)
		{
			ImGui::Text(u8"巡逻目标  %.2f, %.2f, %.2f",
				agent.patrolDestination.x, agent.patrolDestination.y,
				agent.patrolDestination.z);
		}
		if (!agent.pathDiagnostic.empty())
			ImGui::TextWrapped(u8"路径详情  %s", agent.pathDiagnostic.c_str());
		if (agent.lineOfSightTested)
		{
			ImGui::Text(u8"视线  %s", agent.lineOfSightBlocked ? "blocked" : "clear");
			ImGui::Text(u8"射线  (%.2f, %.2f, %.2f) → (%.2f, %.2f, %.2f)",
				agent.lineOfSightOrigin.x, agent.lineOfSightOrigin.y, agent.lineOfSightOrigin.z,
				agent.lineOfSightTarget.x, agent.lineOfSightTarget.y, agent.lineOfSightTarget.z);
			if (!agent.lineOfSightHit.empty())
				ImGui::Text(u8"命中  %s", agent.lineOfSightHit.c_str());
		}
		else
		{
			ImGui::TextDisabled(u8"当前没有视线检测。");
		}
		if (!agent.diagnostic.empty())
			ImGui::TextWrapped(u8"诊断  %s", agent.diagnostic.c_str());

		ImGui::PopTextWrapPos();
		VansEditorWidgets::GroupHeader(u8"黑板");
		ImGui::Text(u8"条目 %zu%s", agent.totalBlackboardEntries,
			agent.blackboardTruncated ? u8"（显示已截断）" : "");
		const float font = ImGui::GetFontSize();
		const float rowHeight = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
		const float keyWidth = std::min(font * 10.0f, ImGui::GetContentRegionAvail().x * 0.38f);
		const float height = rowHeight * static_cast<float>(std::min<std::size_t>(agent.blackboard.size(), 8) + 1)
			+ ImGui::GetStyle().ScrollbarSize;
		constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
			ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
		if (!agent.blackboard.empty() && ImGui::BeginTable("AIBlackboard", 4, flags, ImVec2(0, height)))
		{
			ImGui::TableSetupColumn(u8"名称", ImGuiTableColumnFlags_WidthFixed, keyWidth);
			ImGui::TableSetupColumn(u8"类型", ImGuiTableColumnFlags_WidthFixed, font * 6.0f);
			ImGui::TableSetupColumn(u8"值", ImGuiTableColumnFlags_WidthFixed, font * 10.0f);
			ImGui::TableSetupColumn(u8"最近写入者", ImGuiTableColumnFlags_WidthFixed, font * 8.0f);
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableHeadersRow();
			for (const Vans::EditorAPI::VansAIBlackboardDebugEntry& entry : agent.blackboard)
			{
				ImGui::TableNextRow();
				const char* fields[] = {entry.name.c_str(), entry.type.c_str(), entry.value.c_str(), entry.lastWriter.c_str()};
				for (const char* field : fields)
				{
					if (!ImGui::TableNextColumn())
						continue;
					ImGui::TextUnformatted(field);
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
						ImGui::SetTooltip("%s", field);
				}
			}
			ImGui::EndTable();
		}
		ImGui::TreePop();
	}
	if (!hasMatch && !snapshot.agents.empty())
		ImGui::TextDisabled(u8"没有匹配的智能体。");

	ImGui::End();
}
}
