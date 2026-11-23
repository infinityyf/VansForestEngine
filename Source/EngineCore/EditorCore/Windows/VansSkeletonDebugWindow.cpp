#include "VansSkeletonDebugWindow.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorDebugViewState.h"
#include "../VansEditorSelectionService.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include <algorithm>
#include <vector>

namespace VansGraphics
{
	namespace
	{
		using namespace VansEditorWidgets;
		using Vans::EditorAPI::RuntimeTransformSnapshot;
		using Vans::EditorAPI::SkeletonDebugBoneSnapshot;

		const std::string& InspectionKey(const SkeletonDebugBoneSnapshot& bone)
		{
			return bone.guid.empty() ? bone.canonicalPath : bone.guid;
		}

		bool MatchesBone(const ImGuiTextFilter& filter, const SkeletonDebugBoneSnapshot& bone)
		{
			return filter.PassFilter(bone.name.c_str()) || filter.PassFilter(bone.canonicalPath.c_str());
		}

		void DrawTransform(const char* caption, const RuntimeTransformSnapshot& transform)
		{
			GroupHeader(caption);
			if (!transform.available)
			{
				ImGui::TextDisabled(u8"当前姿态无可分解变换。");
				return;
			}
			const auto& position = transform.position;
			const auto& rotation = transform.rotation;
			const auto& scale = transform.scale;
			ImGui::PushTextWrapPos(0.0f);
			ImGui::Text(u8"位置  %.3f  %.3f  %.3f", position.x, position.y, position.z);
			ImGui::Text(u8"旋转 XYZW  %.3f  %.3f  %.3f  %.3f", rotation.x, rotation.y, rotation.z, rotation.w);
			ImGui::Text(u8"缩放  %.3f  %.3f  %.3f", scale.x, scale.y, scale.z);
			ImGui::PopTextWrapPos();
		}
	}

	void VansSkeletonDebugWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::SkeletonDebug))
			return;

		PrepareCompanionWindow("Inspector");
		if (!ImGui::Begin("Skeleton Debug", VansEditorWindow::WindowOpenState(VansEditorWindowId::SkeletonDebug)))
		{
			ImGui::End();
			return;
		}

		if (SectionHeader("##SkeletonOverlay", u8"视口叠加与范围", ImGuiTreeNodeFlags_DefaultOpen))
		{
			BooleanProperty("Scene View Overlay", u8"启用", &m_DebugViewState.skeletonDebugGizmos, true);
			BooleanProperty("Selected Entity Only", u8"仅选中实体", &m_DebugViewState.skeletonDebugSelectedOnly, true);
			BooleanProperty("Bone Names", u8"骨骼名称", &m_DebugViewState.skeletonDebugShowNames, true);
			BooleanProperty("Retarget Source", u8"重定向源", &m_DebugViewState.skeletonDebugShowRetargetSource, true);
		}

		auto& selection = Vans::VansEditorSelectionService::Get();
		const std::string selectedGuid = m_DebugViewState.skeletonDebugSelectedOnly ? selection.EntityGuid() : std::string();
		Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
		const auto snapshot = animationAPI.GetSkeletonDebugSnapshot(selectedGuid);
		if (!snapshot.available)
		{
			m_InspectedRig = 0;
			m_InspectedBone.clear();
			ImGui::TextDisabled(u8"当前范围没有运行时骨架。");
			ImGui::End();
			return;
		}

		TaskSpacing();
		PanelHeader(u8"骨架", VansEditorIcon::Bone);
		ImGui::SetNextItemWidth(-1.0f);
		const bool filterChanged = ImGui::InputTextWithHint("##SkeletonFilter", u8"按骨骼名称或路径筛选…",
			m_Filter.InputBuf, sizeof(m_Filter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll);
		if (filterChanged) m_Filter.Build();

		bool anyRig = false;
		for (std::size_t rigIndex = 0; rigIndex < snapshot.rigs.size(); ++rigIndex)
		{
			const auto& rig = snapshot.rigs[rigIndex];
			if (rig.retargetSource && !m_DebugViewState.skeletonDebugShowRetargetSource)
				continue;

			std::vector<int> matches;
			if (m_Filter.IsActive())
			{
				for (std::size_t index = 0; index < rig.bones.size(); ++index)
					if (MatchesBone(m_Filter, rig.bones[index])) matches.push_back(static_cast<int>(index));
				if (matches.empty()) continue;
			}

			anyRig = true;
			if (rig.entityGuid.empty())
				ImGui::PushID(static_cast<int>(rigIndex));
			else
				ImGui::PushID(rig.entityGuid.c_str());
			ImGui::PushID(rig.animationComponentGuid.empty() ? rig.nodeName.c_str() : rig.animationComponentGuid.c_str());
			const char* rigRole = rig.retargetSource ? "Source" : "Target";
			const ImGuiID rigId = ImGui::GetID(rigRole);
			if (filterChanged && m_Filter.IsActive())
				ImGui::SetNextItemOpen(true, ImGuiCond_Always);
			const char* caption = rig.nodeName.empty() ? u8"未命名骨架" : rig.nodeName.c_str();
			if (SectionHeader(rigRole, caption, ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::Text(u8"角色 %s  状态 %s", rig.role.c_str(), rig.currentState.empty() ? "—" : rig.currentState.c_str());
				ImGui::Text(u8"当前片段 %s", rig.activeClip.empty() ? "—" : rig.activeClip.c_str());
				ImGui::Text(u8"候选片段 %s", rig.selectedClip.empty() ? "—" : rig.selectedClip.c_str());
				ImGui::Text(u8"%s  时间 %.3f  归一化 %.3f  骨骼 %zu",
					rig.playing ? u8"播放中" : u8"未播放", rig.currentTime, rig.normalizedTime, rig.bones.size());
				ImGui::PopTextWrapPos();

				const bool sceneRig = !rig.retargetSource && !rig.entityGuid.empty() && !rig.animationComponentGuid.empty();
				const auto& active = selection.Snapshot().active;
				std::string inspected;
				if (sceneRig && active.entityGuid == rig.entityGuid && active.componentGuid == rig.animationComponentGuid &&
					active.subObjectKind == Vans::SceneSubObjectKind::Bone)
					inspected = active.subObjectGuid;
				else if (m_InspectedRig == rigId)
					inspected = m_InspectedBone;

				const int count = static_cast<int>(m_Filter.IsActive() ? matches.size() : rig.bones.size());
				const float rowHeight = VansEditorTheme::Metrics().rowHeight + ImGui::GetStyle().ItemSpacing.y;
				const float listHeight = rowHeight * std::min(count, 7) + ImGui::GetStyle().WindowPadding.y * 2.0f;
				if (ImGui::BeginChild("##SkeletonBones", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders))
				{
					ImGuiListClipper clipper;
					clipper.Begin(count, rowHeight);
					while (clipper.Step())
						for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
						{
							const int index = m_Filter.IsActive() ? matches[row] : row;
							const auto& bone = rig.bones[index];
							ImGui::PushID(index);
							if (IconSelectable("##Bone", bone.name.c_str(), VansEditorIcon::Bone, inspected == InspectionKey(bone)))
							{
								inspected = InspectionKey(bone);
								if (sceneRig && !bone.guid.empty())
								{
									selection.SelectSceneSubObject(Vans::MakeSceneAnimationAnchorHandle(
										Vans::SceneSubObjectKind::Bone, rig.entityGuid, rig.animationComponentGuid,
										bone.guid, bone.name), "SkeletonDebug");
									m_InspectedRig = 0;
									m_InspectedBone.clear();
								}
								else
								{
									m_InspectedRig = rigId;
									m_InspectedBone = inspected;
								}
							}
							ImGui::PopID();
						}
				}
				ImGui::EndChild();

				if (!inspected.empty())
				{
					const auto bone = std::find_if(rig.bones.begin(), rig.bones.end(),
						[&](const auto& entry) { return InspectionKey(entry) == inspected; });
					if (bone != rig.bones.end())
					{
						ObjectHeading(bone->name.c_str(), bone->canonicalPath.c_str());
						DrawTransform(u8"局部姿态", bone->localTransform);
						DrawTransform(u8"世界姿态", bone->worldTransform);
					}
				}
			}
			ImGui::PopID();
			ImGui::PopID();
		}

		if (!anyRig)
			ImGui::TextDisabled(u8"没有匹配的骨骼。");
		ImGui::End();
	}
}
