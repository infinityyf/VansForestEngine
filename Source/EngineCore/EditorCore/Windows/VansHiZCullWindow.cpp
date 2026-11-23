#include "../VansEditorWidgets.h"
#include "VansHiZCullWindow.h"

#include "../VansEditorWindow.h"
#include "../VansEditorDebugViewState.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace VansGraphics
{
namespace
{
	void DrawCount(const char* label, std::uint32_t value, const char* description)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(label);
		if (description != nullptr && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", description);
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%u", value);
	}
}

void VansHiZCullWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	ShowWindow(renderAPI);
}

void VansHiZCullWindow::ShowWindow(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::HiZCull))
	{
		m_CulledNodes.clear();
		return;
	}

	if (!ImGui::Begin("HiZ Occlusion Culling", VansEditorWindow::WindowOpenState(VansEditorWindowId::HiZCull)))
	{
		ImGui::End();
		return;
	}

	auto snapshot =
		renderAPI.GetMainCameraHiZCullDebugSnapshot();
	if (!snapshot.available)
	{
		m_CulledNodes.clear();
		ImGui::TextDisabled("No runtime scene");
		ImGui::End();
		return;
	}

	if (!snapshot.enabled || !snapshot.historyValid || snapshot.candidateCount == 0)
		m_CulledNodes.clear();
	else if (!snapshot.periodicRefreshResult)
		m_CulledNodes = std::move(snapshot.culledNodes);

	VansEditorWidgets::PanelHeader(u8"主相机遮挡剔除", VansEditorIcon::Screen);
	ImGui::Checkbox("Visualize Culled Bounds", &m_DebugViewState.hiZCullDebugVisualization);
	VansGraphics::VansEditorWidgets::TaskSpacing();

	ImGui::Text("Enabled: %s", snapshot.enabled ? "Yes" : "No");
	const char* history = snapshot.historyValid ? "Valid" : "Invalid";
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("History: Invalid").x);
	ImGui::Text("History: %s", history);
	ImGui::TextDisabled("DC scope: main-camera draw calls evaluated by HiZ only");
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip(
			"Excludes draw calls that do not pass through main-camera HiZ, such as shadows, terrain, vegetation, particles, and post-process passes.");
	}

	if (ImGui::BeginTable("HiZCullStats", 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg))
	{
		ImGui::TableSetupColumn("Metric");
		ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 96.0f);
		ImGui::TableHeadersRow();
		DrawCount("Candidate Nodes", snapshot.candidateCount,
			"Nodes with usable static bounds that passed CPU frustum culling and belong to a HiZ-enabled render class.");
		DrawCount("Frustum Visible Nodes", snapshot.frustumVisibleCount,
			"Bounded nodes inside the main-camera frustum, including render classes for which HiZ may be disabled.");
		DrawCount("HiZ Culled Nodes", snapshot.hizCulledCount,
			"Candidate nodes reported occluded by the latest completed HiZ GPU readback.");
		DrawCount("Forced Visible Nodes", snapshot.forcedVisibleCount,
			"Nodes kept visible because bounds are unavailable or their bounds changed recently.");
		DrawCount("DC Before HiZ", snapshot.preCullDrawCallCount,
			"Draw calls that reached the main-camera HiZ visibility gate this frame.");
		DrawCount("DC Culled by HiZ", snapshot.culledDrawCallCount,
			"Draw calls rejected by the main-camera HiZ visibility result.");
		DrawCount("DC Actually Drawn", snapshot.drawnDrawCallCount,
			"HiZ-processed draw calls allowed through to render-node command recording.");
		ImGui::EndTable();
	}

	ImGui::Spacing();
	VansEditorWidgets::PanelHeader(u8"已剔除节点", VansEditorIcon::Document);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", u8"显示最近一次常规剔除结果。周期性强制可见帧仍计入上方实时统计。");
	const float minimumTableHeight = 2.0f * ImGui::GetFrameHeightWithSpacing();
	const ImVec2 tableSize(0.0f, std::max(minimumTableHeight, ImGui::GetContentRegionAvail().y));
	if (ImGui::BeginTable("HiZCulledNodes", 3,
		(ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY,
		tableSize))
	{
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 48.0f);
		ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthFixed, 130.0f);
		ImGui::TableSetupColumn("Node");
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableHeadersRow();

		const int count = static_cast<int>(m_CulledNodes.size());
		ImGuiListClipper clipper;
		clipper.Begin(count);
		while (clipper.Step())
		{
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
			{
				const auto& node = m_CulledNodes[i];
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%d", i);
				ImGui::TableSetColumnIndex(1);
				ImGui::TextUnformatted(node.cullClass.c_str());
				ImGui::TableSetColumnIndex(2);
				ImGui::TextUnformatted(node.name.c_str());
			}
		}

		ImGui::EndTable();
	}

	ImGui::End();
}
}
