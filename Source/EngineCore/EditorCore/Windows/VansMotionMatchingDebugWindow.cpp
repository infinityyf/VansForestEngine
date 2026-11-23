#include "../VansEditorWidgets.h"
#include "VansMotionMatchingDebugWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../VansEditorWindow.h"
#include "../VansEditorDebugViewState.h"
#include "../../EngineAPILayer/Public/IMotionMatchingEditorAPI.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace VansGraphics
{
	namespace
	{
		using namespace VansEditorWidgets;

		void DrawOverlaySettings(VansMotionMatchingOverlaySettings& overlay)
		{
			if (!SectionHeader("##MMOverlay", u8"视口叠加"))
				return;
			BooleanProperty("Enabled##MMOverlay", u8"启用", &overlay.enabled, true);
			ImGui::BeginDisabled(!overlay.enabled);
			BooleanProperty("Motion History", u8"历史轨迹", &overlay.history, true);
			BooleanProperty("Predicted Trajectory", u8"预测轨迹", &overlay.futureTrajectory, true);
			BooleanProperty("Predicted Velocities", u8"预测速度", &overlay.futureVelocities, true);
			const auto velocityToggle = [](const char* id, const char* caption, bool& enabled, ImU32 color)
			{
				ImGui::PushStyleColor(ImGuiCol_CheckMark, color);
				BooleanProperty(id, caption, &enabled, true);
				ImGui::PopStyleColor();
			};
			velocityToggle("Actual Velocity", u8"实际速度", overlay.actualVelocity, IM_COL32(0, 220, 255, 245));
			velocityToggle("Planned Velocity", u8"计划速度", overlay.plannedVelocity, IM_COL32(120, 180, 255, 220));
			velocityToggle("Desired Velocity", u8"期望速度", overlay.desiredVelocity, IM_COL32(80, 255, 100, 245));
			velocityToggle("Active Clip Velocity", u8"当前片段速度", overlay.activeClipVelocity, IM_COL32(255, 80, 220, 245));
			velocityToggle("Selected Candidate Velocity", u8"候选速度", overlay.selectedCandidateVelocity, IM_COL32(255, 184, 52, 235));
			velocityToggle("Applied Root Motion Velocity", u8"已应用根运动速度", overlay.appliedRootMotionVelocity, IM_COL32(196, 110, 255, 245));
			BooleanProperty("Pivot Marker", u8"转向标记", &overlay.pivot, true);
			BooleanProperty("Labels", u8"标签", &overlay.labels, true);
			ImGui::EndDisabled();
		}

		void DrawCandidates(const Vans::EditorAPI::MotionMatchingDebugVisual& visual, const ImGuiTextFilter& filter)
		{
			if (!SectionHeader("Top Candidates", u8"搜索候选", ImGuiTreeNodeFlags_DefaultOpen))
				return;
			ImGui::PushTextWrapPos(0.0f);
			ImGui::Text(u8"总代价 %.3f  轨迹 %.3f  姿态 %.3f  接触 %.3f",
				visual.currentCost, visual.trajectoryCost, visual.poseCost, visual.contactCost);
			ImGui::PopTextWrapPos();
			if (visual.topCandidates.empty())
			{
				ImGui::TextDisabled(u8"当前帧没有候选。");
				return;
			}
			const auto count = std::count_if(visual.topCandidates.begin(), visual.topCandidates.end(),
				[&](const auto& candidate) { return filter.PassFilter(candidate.clipName.c_str()); });
			if (count == 0)
			{
				ImGui::TextDisabled(u8"没有匹配的候选。");
				return;
			}
			constexpr auto flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV |
				ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
			const float rowHeight = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
			const float tableHeight = rowHeight * (std::min<float>(static_cast<float>(count), 8.0f) + 1.0f)
				+ ImGui::GetStyle().ScrollbarSize;
			const float clipWidth = std::min(ImGui::GetFontSize() * 13.0f, ImGui::GetContentRegionAvail().x * 0.45f);
			if (!ImGui::BeginTable("MMCandidates", 8, flags, ImVec2(0.0f, tableHeight)))
				return;
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableSetupColumn(u8"片段", ImGuiTableColumnFlags_WidthFixed, clipWidth);
			ImGui::TableSetupColumn(u8"时间");
			ImGui::TableSetupColumn(u8"总计");
			ImGui::TableSetupColumn(u8"轨迹");
			ImGui::TableSetupColumn(u8"姿态");
			ImGui::TableSetupColumn(u8"接触");
			ImGui::TableSetupColumn(u8"偏置");
			ImGui::TableSetupColumn(u8"转向终点");
			ImGui::TableHeadersRow();
			for (const auto& candidate : visual.topCandidates)
			{
				if (!filter.PassFilter(candidate.clipName.c_str()))
					continue;
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(candidate.clipName.c_str());
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
					ImGui::SetTooltip("%s", candidate.clipName.c_str());
				const float values[] = {candidate.time, candidate.totalCost, candidate.trajectoryCost,
					candidate.poseCost, candidate.contactCost, candidate.biasCost, candidate.turnEndpointCost};
				for (float value : values)
				{
					ImGui::TableNextColumn();
					ImGui::Text("%.3f", value);
				}
			}
			ImGui::EndTable();
		}
	}

	void VansMotionMatchingDebugWindow::ShowWindow(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IMotionMatchingEditorAPI& motionMatchingAPI = editorAPI;
		if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::MotionMatchingDebug))
			return;

		VansEditorWidgets::PrepareCompanionWindow("Inspector");
		if (!ImGui::Begin("Motion Matching Debug", VansEditorWindow::WindowOpenState(VansEditorWindowId::MotionMatchingDebug)))
		{
			ImGui::End();
			return;
		}

		DrawOverlaySettings(m_DebugViewState.motionMatchingOverlay);
		VansEditorWidgets::TaskSpacing();
		const auto snapshot = motionMatchingAPI.GetMotionMatchingDebugSnapshot();
		if (!snapshot.available)
		{
			ImGui::TextDisabled(u8"当前没有活动的 Motion Matching 运行实例。");
			ImGui::End();
			return;
		}

		VansEditorWidgets::PanelHeader(u8"运行实例", VansEditorIcon::Node);
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint("##MMCandidateFilter", u8"按候选片段名称筛选…",
			m_CandidateFilter.InputBuf, sizeof(m_CandidateFilter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll))
			m_CandidateFilter.Build();
		for (std::size_t visualIndex = 0; visualIndex < snapshot.visuals.size(); ++visualIndex)
		{
			const auto& visual = snapshot.visuals[visualIndex];
			const std::string displayName = visual.runtimeNodeName.empty()
				? "Motion Matching"
				: visual.runtimeNodeName;
			if (visual.entityGuid.empty())
				ImGui::PushID(static_cast<int>(visualIndex));
			else
				ImGui::PushID(visual.entityGuid.c_str());
			ImGui::PushID(visual.retargetSource ? "Source" : "Target");
			const std::string title = displayName + (visual.retargetSource ? u8" / 重定向源" : "");
			if (!VansEditorWidgets::SectionHeader(visual.runtimeNodeName.c_str(), title.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::PopID();
				ImGui::PopID();
				continue;
			}

			ImGui::PushTextWrapPos(0.0f);
			ImGui::Text("Runtime: %s%s", displayName.c_str(),
				visual.retargetSource ? " (Retarget Source)" : "");
			if (!visual.entityGuid.empty())
				ImGui::Text("Entity: %s", visual.entityGuid.c_str());
			ImGui::Text("Active: %s", visual.activeClip.c_str());
			ImGui::Text("Selected: %s", visual.selectedClip.c_str());
			std::string databaseLabel;
			for (const std::string& database : visual.activeDatabases)
			{
				if (!databaseLabel.empty())
					databaseLabel += ", ";
				databaseLabel += database;
			}
			ImGui::Text("Databases: %s", databaseLabel.empty() ? "none" : databaseLabel.c_str());
			ImGui::Text("Playback: %.3f  Switches: %d", visual.playbackRate, visual.switches);
			ImGui::PopTextWrapPos();
			DrawCandidates(visual, m_CandidateFilter);
			if (VansEditorWidgets::SectionHeader("##MMFacing", u8"移动与转向"))
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::Text("Input speed: %.3f  direction: %.1f deg",
					visual.querySpeed, visual.queryDirectionDegrees);
				ImGui::Text("Local input: (%.2f, %.2f)  input change: %.1f deg",
					visual.moveInputLocal.x, visual.moveInputLocal.z,
					visual.inputDirectionChangeDegrees);
				ImGui::Text("Motion change: %.1f deg  Facing error: %.1f deg",
					visual.directionChangeDegrees, visual.facingDeltaDegrees);
				ImGui::Text("Facing current: %.1f  desired: %.1f  view rate: %.1f deg/s",
					visual.currentFacingYawDegrees,
					visual.desiredFacingYawDegrees,
					visual.desiredFacingYawRateDegreesPerSecond);
				ImGui::Text("Reference yaw: %.1f  rate: %.1f deg/s  planned facing: %.1f",
					visual.movementReferenceYaw,
					visual.movementReferenceYawRate,
					visual.plannedFacingYaw);
				ImGui::Text("Pivot: %s  data: %s  urgent: %s  ETA: %.3f s",
					visual.pivotRequested ? "yes" : "no",
					visual.pivotDatabaseAvailable ? "authored" : "loop fallback",
					visual.urgentDirectionChange ? "yes" : "no",
					visual.hasPredictedPivot ? visual.predictedPivotTime : -1.0f);
				ImGui::Text("Root motion consumed: %.2f%s",
					visual.motionConsumptionRatio,
					visual.movementBlocked ? "  (blocked)" : "");
				ImGui::Text("Move state: requested %d  effective %d%s",
					visual.requestedMoveState,
					visual.effectiveMoveState,
					visual.directionalStateFallback ? "  (directional fallback)" : "");
				ImGui::Text("Facing turn: %s  state: %s  gate: %s",
					visual.facingTurnRequested ? "yes" : "no",
					visual.facingTurnState.empty() ? "unknown" : visual.facingTurnState.c_str(),
					visual.facingTurnGateReason.empty() ? "unknown" : visual.facingTurnGateReason.c_str());
				ImGui::Text("Steering: %s%s  target %.1f  authored %.1f",
					visual.steeringActive ? "active" : "idle",
					visual.steeringLimited ? " (limited)" : "",
					visual.steeringTargetFacingDeltaDegrees,
					visual.steeringAuthoredFacingDeltaDegrees);
				ImGui::Text("Steering correction: requested %.1f  frame %.2f  rate %.1f deg/s",
					visual.steeringRequestedCorrectionDegrees,
					visual.steeringAppliedCorrectionDegrees,
					visual.steeringAppliedYawRateDegreesPerSecond);
				ImGui::Text("Turn warp: %s%s  gate: %s  replan: %s",
					visual.turnWarpActive ? "active" : "idle",
					visual.turnWarpLimited ? " (limited)" : "",
					visual.turnWarpDisableReason.empty()
						? "unknown" : visual.turnWarpDisableReason.c_str(),
					visual.turnWarpNeedsReplan
						? visual.turnWarpReplanReason.c_str() : "no");
				ImGui::Text("Turn endpoint: target %.1f  authored %.1f  scale %.3f  residual %.1f",
					visual.turnWarpTargetDeltaDegrees,
					visual.turnWarpAuthoredRemainingYawDegrees,
					visual.turnWarpScaleRatio,
					visual.turnWarpResidualDegrees);
				ImGui::Text("Turn correction: frame %.2f  additive total %.2f  cost %.3f  profile %d  motion end %.3f",
					visual.turnWarpAppliedFrameCorrectionDegrees,
					visual.turnWarpAccumulatedAdditiveDegrees,
					visual.turnWarpEndpointCost,
					visual.turnWarpProfileIndex,
					visual.turnWarpMotionEndTimeSeconds);
				ImGui::Text("Root transition: %s  target %.1f  reconciled %.1f deg/s",
					visual.rootMotionReconciliationActive ? "active" : "idle",
					visual.rootMotionTargetYawRateDegreesPerSecond,
					visual.rootMotionReconciledYawRateDegreesPerSecond);
				ImGui::Text("Root yaw frame: authored %.2f  applied %.2f deg",
					visual.authoredRootYawDeltaDegrees,
					visual.appliedRootYawDeltaDegrees);
				ImGui::PopTextWrapPos();
			}

			if (VansEditorWidgets::SectionHeader("##MMVelocities", u8"速度"))
			{
				ImGui::PushTextWrapPos(0.0f);
				auto vectorRow = [](const char* label, const Vans::EditorAPI::Vec3& value)
				{
					ImGui::Text("%s  (%.3f, %.3f, %.3f)  speed %.3f",
						label, value.x, value.y, value.z,
						std::sqrt(value.x * value.x + value.z * value.z));
				};
				vectorRow("Actual ", visual.actualVelocity);
				vectorRow("Planned", visual.plannedVelocity);
				vectorRow("Desired", visual.desiredVelocity);
				vectorRow("Active clip", visual.activeClipVelocity);
				vectorRow("Candidate  ", visual.selectedCandidateVelocity);
				vectorRow("Applied RM ", visual.appliedRootMotionVelocity);
				vectorRow("RM target  ", visual.rootMotionTargetVelocity);
				vectorRow("RM blended ", visual.rootMotionReconciledVelocity);
				ImGui::PopTextWrapPos();
			}
			ImGui::PopID();
			ImGui::PopID();
		}

		ImGui::End();
	}
}
