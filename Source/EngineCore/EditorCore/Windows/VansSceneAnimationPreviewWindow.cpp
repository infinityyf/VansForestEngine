#include "../VansEditorTheme.h"
#include "../VansEditorConfiguration.h"
#include "../VansEditorWidgets.h"
#include "VansSceneAnimationPreviewWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../VansEditorAssetSaveService.h"
#include "../VansEditorWindow.h"
#include "../VansSceneEditService.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAnimationPreviewEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../../RenderCore/VansCamera.h"

#include <imgui.h>
#include <ImGuizmo.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

namespace VansGraphics
{
	namespace
	{
		glm::mat4 BuildTransformMatrix(
			const Vans::EditorAPI::RuntimeTransformSnapshot& transform)
		{
			glm::mat4 matrix(1.0f);
			matrix = glm::translate(matrix, glm::vec3(
				transform.position.x, transform.position.y, transform.position.z));
            const auto& q=transform.rotation;
            matrix*=glm::mat4_cast(glm::quat(q.w,q.x,q.y,q.z));
			return glm::scale(matrix, glm::vec3(
				transform.scale.x, transform.scale.y, transform.scale.z));
		}

		bool IsUsableTransform(
			const Vans::EditorAPI::RuntimeTransformSnapshot& transform)
		{
			const auto finite = [](const Vans::EditorAPI::Vec3& value)
			{
				return std::isfinite(value.x) && std::isfinite(value.y)
					&& std::isfinite(value.z);
			};
			return transform.available && finite(transform.position)
                && Vans::EditorAPI::IsUnitQuaternion(transform.rotation) && finite(transform.scale);
		}

		bool EditTransform(
			const char* id,
			Vans::EditorAPI::RuntimeTransformSnapshot& transform)
		{
			ImGui::PushID(id);
			float position[3] = {
				transform.position.x, transform.position.y, transform.position.z };
            const auto& q=transform.rotation;
            const auto degrees=glm::degrees(glm::eulerAngles(glm::quat(q.w,q.x,q.y,q.z)));
            float rotation[3]={degrees.x,degrees.y,degrees.z};
			float scale[3] = { transform.scale.x, transform.scale.y, transform.scale.z };
			const bool positionChanged = VansEditorWidgets::PropertyRow(u8"位置", [&]
			{
				return VansEditorWidgets::VectorProperty("Position", position, 3, 0.005f, 0.0f, 0.0f, "%.4f");
			});
			const bool rotationChanged = VansEditorWidgets::PropertyRow(u8"旋转", [&]
			{
				return VansEditorWidgets::VectorProperty("Rotation", rotation, 3, 0.25f, 0.0f, 0.0f, "%.2f deg");
			});
			const bool scaleChanged = VansEditorWidgets::PropertyRow(u8"缩放", [&]
			{
				return VansEditorWidgets::VectorProperty("Scale", scale, 3, 0.005f, 0.001f, 1000.0f, "%.4f");
			});
			const bool changed = positionChanged || rotationChanged || scaleChanged;
			if (changed)
			{
				transform.position = { position[0], position[1], position[2] };
                if(rotationChanged)
                {
                    const auto value=glm::quat(glm::radians(glm::vec3(rotation[0],rotation[1],rotation[2])));
                    transform.rotation={value.x,value.y,value.z,value.w};
                }
				transform.scale = { scale[0], scale[1], scale[2] };
			}
			ImGui::PopID();
			return changed;
		}
	}

	VansSceneAnimationPreviewWindow::~VansSceneAnimationPreviewWindow()
	{
		StopPreview();
	}

	bool VansSceneAnimationPreviewWindow::NamePrefixFilter::Draw()
	{
		const float clearWidth = ImGui::CalcTextSize(u8"清除").x + ImGui::GetStyle().FramePadding.x * 2.0f;
		const float fieldWidth = ImGui::GetContentRegionAvail().x - clearWidth - ImGui::GetStyle().ItemSpacing.x;
		const bool inlineClear = fieldWidth >= ImGui::GetFrameHeight();
		ImGui::SetNextItemWidth(inlineClear ? fieldWidth : -1.0f);
		bool changed = ImGui::InputTextWithHint("##NamePrefix", u8"按名称开头筛选…", text.data(), text.size());
		if (inlineClear)
			ImGui::SameLine();
		if (ImGui::Button(u8"清除###Clear"))
		{
			text.fill(0);
			changed = true;
		}
		return changed;
	}

	bool VansSceneAnimationPreviewWindow::NamePrefixFilter::Matches(std::string_view name) const
	{
		std::string_view prefix(text.data());
		const auto first = prefix.find_first_not_of(" \t\r\n");
		if (first == std::string_view::npos) return true;
		prefix = prefix.substr(first, prefix.find_last_not_of(" \t\r\n") - first + 1);
		if (prefix.size() > name.size()) return false;
		const auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
		for (std::size_t i = 0; i < prefix.size(); ++i)
			if (fold(static_cast<unsigned char>(prefix[i])) != fold(static_cast<unsigned char>(name[i])))
				return false;
		return true;
	}

	bool VansSceneAnimationPreviewWindow::DrawSceneEntityCombo(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI, const char* label,
		std::string& selectedGuid, NamePrefixFilter& filter)
	{
		const auto selected = std::find_if(m_SceneEntities.begin(), m_SceneEntities.end(),
			[&](const auto& entity) { return entity.entityGuid == selectedGuid; });
		const char* preview = selected == m_SceneEntities.end()
			? (selectedGuid.empty() ? "Choose Scene Object..." : selectedGuid.c_str()) : selected->name.c_str();
		const VansEditorWidgets::VansPropertyCombo combo(label, preview, ImGuiComboFlags_HeightLarge);
		if (!combo) return false;
		const bool opened = ImGui::IsWindowAppearing();
		if (opened)
		{
			m_SceneEntities = previewAPI.QueryAnimationPreviewSceneEntities(m_SessionId);
			ImGui::SetKeyboardFocusHere();
		}
		const bool filterChanged = filter.Draw();
		std::vector<const Vans::EditorAPI::AnimationPreviewSceneEntitySnapshot*> matches;
		for (const auto& entity : m_SceneEntities)
			if (filter.Matches(entity.name)) matches.push_back(&entity);
		ImGui::TextDisabled("%zu / %zu objects", matches.size(), m_SceneEntities.size());
		bool changed = false;
		ImGui::BeginChild("Matches", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 8));
		if (opened || filterChanged) ImGui::SetScrollY(0);
		if (matches.empty()) ImGui::TextDisabled("No matching objects");
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(matches.size()));
		while (clipper.Step())
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
			{
				const auto& entity = *matches[static_cast<std::size_t>(i)];
				const std::string itemLabel = entity.name + (entity.active ? "" : " (inactive)") + "##" + entity.entityGuid;
				if (ImGui::Selectable(itemLabel.c_str(), entity.entityGuid == selectedGuid))
				{
					selectedGuid = entity.entityGuid;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
			}
		ImGui::EndChild();
		return changed;
	}

	void VansSceneAnimationPreviewWindow::SetOpen(bool open)
	{
		m_IsOpen = open;
		if (!m_IsOpen)
			StopPreview();
	}

	void VansSceneAnimationPreviewWindow::StopPreview()
	{
		if (m_SessionId != 0 && m_ActivePreviewAPI)
		{
			ReloadSceneTargetEdits(*m_ActivePreviewAPI);
			m_ActivePreviewAPI->AdoptAnimationPreviewSceneChanges({
				m_SessionId, m_RigSnapshot.attachmentRevision,
				m_AppliedTargetTransforms });
			m_ActivePreviewAPI->DestroyAnimationPreview(m_SessionId);
		}
		m_SessionId = 0;
		m_FooterHeight = 0.0f;
		m_SplineDraft = {}; m_SplineOriginalId.clear(); m_SplineDraftDirty = false;
		m_LimitDraft = {}; m_RotationDraft = {};
		m_LimitOriginalBone.clear(); m_RotationOriginalId.clear();
		m_LimitDraftDirty = m_RotationDraftDirty = false;
		m_AnimatorDraftDirty = false;
		m_AnimatorDocument.reset();
		m_TargetAnimatorDocument.reset();
		m_TargetAnimatorGuid.clear();
		m_TargetAnimatorLabel.clear();
		m_Snapshot = {};
		m_RigSnapshot = {};
		m_SceneEntities.clear();
		m_SelectedSocketGuid.clear();
		m_SelectedBindAnchorGuid.clear();
		m_SelectedBindAnchorLabel = "Choose Bone or Socket...";
		m_SelectedBindParentKind = Vans::EditorAPI::RuntimeParentKind::None;
		m_SelectedAttachmentGuid.clear();
		m_TransformTarget = TransformTarget::None;
	}

	const std::string& VansSceneAnimationPreviewWindow::GetIKAnimatorGuid() const
	{
		return m_RigSnapshot.retargetEnabled ? m_TargetAnimatorGuid : m_SelectedAnimatorGuid;
	}

	Vans::EditorAPI::AnimatorDocumentDTO* VansSceneAnimationPreviewWindow::GetIKAnimatorDocument()
	{
		const auto& guid = GetIKAnimatorGuid();
		if (guid.empty()) return nullptr;
		return guid == m_SelectedAnimatorGuid ? m_AnimatorDocument.get() : m_TargetAnimatorDocument.get();
	}

	bool VansSceneAnimationPreviewWindow::LoadAnimatorDocument(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
		Vans::EditorAPI::IAssetEditorAPI& assetAPI = editorAPI;
		const auto load = [&](const std::string& guid, std::uint64_t& stateId, std::string* label)
			-> std::unique_ptr<Vans::EditorAPI::AnimatorDocumentDTO>
		{
			const auto resolved = assetAPI.ResolveAssetGuid(guid);
			auto document = resolved.found
				? Vans::VansAssetDocumentRegistry::Get().GetOrOpen(resolved.sourcePath) : nullptr;
			if (!document || !document->sourceDocument.IsLoaded())
			{
				m_Message = document ? document->lastError : "Animator document could not be opened";
				return {};
			}
			const auto root = Vans::EncodeSerializedValueJson<nlohmann::json>(document->sourceDocument.SerializedRootSnapshot());
			auto decoded = animationAPI.DecodeAnimatorDocument(root.dump());
			if (!decoded.success || !decoded.document)
			{
				m_Message = decoded.message;
				return {};
			}
			stateId = document->sourceDocument.CurrentStateId();
			if (label)
				*label = std::filesystem::u8path(resolved.sourcePath).filename().u8string();
			return std::move(decoded.document);
		};
		std::uint64_t sourceStateId = 0, targetStateId = 0;
		auto source = load(m_SelectedAnimatorGuid, sourceStateId, nullptr);
		if (!source) return false;
		const auto& targetGuid = GetIKAnimatorGuid();
		std::unique_ptr<Vans::EditorAPI::AnimatorDocumentDTO> target;
		std::string targetLabel = m_SelectedAnimatorLabel;
		if (!targetGuid.empty() && targetGuid != m_SelectedAnimatorGuid)
		{
			target = load(targetGuid, targetStateId, &targetLabel);
			if (!target) return false;
		}
		m_AnimatorDocumentStateId = sourceStateId;
		m_TargetAnimatorDocumentStateId = targetStateId;
		m_TargetAnimatorLabel = targetGuid.empty() ? std::string{} : std::move(targetLabel);
		const bool keepValues = m_AnimatorDocument != nullptr;
		m_AnimatorDocument = std::move(source);
		m_TargetAnimatorDocument = std::move(target);
		RefreshParameterControls(keepValues);
		if (!keepValues)
		{
			m_SelectedSlotId.clear();
			m_SelectedClipName.clear();
		}
		return true;
	}

	void VansSceneAnimationPreviewWindow::RefreshParameterControls(bool keepValues)
	{
		if (!keepValues)
		{
			m_FloatParameters.clear();
			m_BoolParameters.clear();
			m_IntParameters.clear();
			m_VectorParameters.clear();
			m_QuaternionParameters.clear();
		}
		m_PreviewParameters = m_AnimatorDocument->parameters;
		if (m_TargetAnimatorDocument)
		{
			for (const auto& target : m_TargetAnimatorDocument->parameters)
			{
				const auto found = std::find_if(m_PreviewParameters.begin(), m_PreviewParameters.end(),
					[&](const auto& parameter) { return parameter.name == target.name; });
				if (found == m_PreviewParameters.end()) m_PreviewParameters.push_back(target);
				else *found = target;
			}
		}
		for (const auto& parameter : m_PreviewParameters)
		{
			switch (parameter.type)
			{
			case Vans::EditorAPI::AnimatorParamType::Float:
				m_FloatParameters.try_emplace(parameter.name, parameter.floatVal); break;
			case Vans::EditorAPI::AnimatorParamType::Bool:
			case Vans::EditorAPI::AnimatorParamType::Trigger:
				m_BoolParameters.try_emplace(parameter.name, parameter.boolVal); break;
			case Vans::EditorAPI::AnimatorParamType::Int:
				m_IntParameters.try_emplace(parameter.name, parameter.intVal); break;
			case Vans::EditorAPI::AnimatorParamType::Vector3:
				m_VectorParameters.try_emplace(parameter.name, parameter.vec3Val); break;
			case Vans::EditorAPI::AnimatorParamType::Quaternion:
				m_QuaternionParameters.try_emplace(parameter.name, parameter.quatVal); break;
			}
		}
	}

	void VansSceneAnimationPreviewWindow::StartPreview(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI = editorAPI;
		StopPreview();
		m_ActivePreviewAPI = &previewAPI;
		if (m_SelectedAnimatorGuid.empty() || m_SelectedEntityGuid.empty()
			|| m_SelectedAnimationComponentGuid.empty())
		{
			m_Message = "Choose both an Animator and a Scene Skeleton";
			return;
		}
		Vans::EditorAPI::AnimationPreviewCreateRequest request;
		request.targetKind =
			Vans::EditorAPI::AnimationPreviewTargetKind::SceneAnimationComponent;
		request.animatorAssetGuid = m_SelectedAnimatorGuid;
		request.entityGuid = m_SelectedEntityGuid;
		request.animationComponentGuid = m_SelectedAnimationComponentGuid;
		const auto created = previewAPI.CreateAnimationPreview(request);
		if (!created.success)
		{
			m_Message = created.message;
			return;
		}
		m_SessionId = created.sessionId;
		m_TargetAnimatorGuid = created.retargetTargetAnimatorGuid;
		RefreshRigSnapshot(previewAPI);
		if (!LoadAnimatorDocument(editorAPI)) { StopPreview(); return; }
		m_TargetBindings = m_RigSnapshot.targetBindings;
		m_AppliedTargetTransforms.clear();
		// 预览始终从共享文档读取 Rig，保存后重开也能使用新增骨链。
		m_RigDocumentStateId = 0;
		if (!m_RigSnapshot.rigAssetPath.empty())
		{
			auto rig = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(m_RigSnapshot.rigAssetPath);
			if (!rig) { m_Message = "Target Rig document is unavailable"; StopPreview(); return; }
			m_RigDocumentStateId = rig->sourceDocument.CurrentStateId();
			const auto rigDefinition = animationAPI.DecodeAnimationRigDocument(
				Vans::EncodeSerializedValueJson<nlohmann::json>(rig->sourceDocument.SerializedRootSnapshot()).dump());
			if (!rigDefinition.success) { m_Message = rigDefinition.message; StopPreview(); return; }
			const auto rigApplied = previewAPI.SetAnimationPreviewRigDefinition(
				{m_SessionId, m_RigSnapshot.rigRevision, rigDefinition.document});
			if (!rigApplied.success) { m_Message = rigApplied.message; StopPreview(); return; }
		}
		if (!ApplyAnimatorWorkingCopy(editorAPI, false)) { StopPreview(); return; }
		m_Playing = true;
		m_Speed = 1.0f;
		m_Message = created.message;
		RefreshRigSnapshot(previewAPI);
		m_SceneEntities = previewAPI.QueryAnimationPreviewSceneEntities(m_SessionId);
		m_TargetBindings = m_RigSnapshot.targetBindings;
	}

	void VansSceneAnimationPreviewWindow::RefreshRigSnapshot(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		if (m_SessionId != 0)
			m_RigSnapshot = previewAPI.GetAnimationPreviewRigSnapshot(m_SessionId);
	}

	void VansSceneAnimationPreviewWindow::DrawSessionControls(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		if (VansEditorWidgets::ModeButton(
			m_Playing ? u8"暂停###PreviewPlayback" : u8"播放###PreviewPlayback", m_Playing))
		{
			m_Playing = !m_Playing;
			previewAPI.SetAnimationPreviewPlayback(
				{ m_SessionId, m_Playing, m_Speed, false, 0.0f });
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"单步").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button(u8"单步###Step"))
		{
			previewAPI.SetAnimationPreviewPlayback(
				{ m_SessionId, true, m_Speed, false, 0.0f });
			previewAPI.TickAnimationPreview(m_SessionId, 1.0f / 60.0f);
			m_Playing = false;
			previewAPI.SetAnimationPreviewPlayback(
				{ m_SessionId, false, m_Speed, false, 0.0f });
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"停止预览").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button(u8"停止预览###Stop Preview"))
		{
			StopPreview();
			return;
		}
		if (VansEditorWidgets::PropertyRow(u8"速度", [&]
			{ return ImGui::SliderFloat("Speed", &m_Speed, 0.0f, 3.0f, "%.2f"); }))
			previewAPI.SetAnimationPreviewPlayback(
				{ m_SessionId, m_Playing, m_Speed, false, 0.0f });

		if (m_Snapshot.duration > 0.0f)
		{
			float time = m_Snapshot.currentTime;
			ImGui::BeginDisabled(!m_Snapshot.seekSupported);
			if (VansEditorWidgets::PropertyRow(u8"时间", [&]
				{ return ImGui::SliderFloat("Timeline", &time, 0.0f, m_Snapshot.duration, "%.3f s"); }))
			{
				m_Playing = false;
				Vans::EditorAPI::AnimationPreviewPlaybackRequest request;
				request.sessionId = m_SessionId;
				request.playing = false;
				request.speed = m_Speed;
				request.seek = true;
				request.seekSeconds = time;
				previewAPI.SetAnimationPreviewPlayback(request);
			}
			ImGui::EndDisabled();
			if (!m_Snapshot.seekSupported)
				ImGui::TextWrapped("%s", m_Snapshot.seekUnavailableReason.c_str());
		}
	}

	void VansSceneAnimationPreviewWindow::DrawParameters(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		if (!m_AnimatorDocument || !VansEditorWidgets::SectionHeader("Parameters", u8"参数",
			ImGuiTreeNodeFlags_DefaultOpen))
			return;
		for (const auto& parameter : m_PreviewParameters)
		{
			ImGui::PushID(parameter.name.c_str());
			Vans::EditorAPI::AnimationPreviewParameterValue value;
			value.sessionId = m_SessionId;
			value.name = parameter.name;
			bool changed = false;
			switch (parameter.type)
			{
			case Vans::EditorAPI::AnimatorParamType::Float:
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Float;
				changed = VansEditorWidgets::PropertyRow(parameter.name.c_str(), [&]
				{ return ImGui::DragFloat(parameter.name.c_str(), &m_FloatParameters[parameter.name], 0.01f); });
				value.floatValue = m_FloatParameters[parameter.name];
				break;
			case Vans::EditorAPI::AnimatorParamType::Bool:
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Bool;
				changed = VansEditorWidgets::BooleanProperty(parameter.name.c_str(), parameter.name.c_str(),
					&m_BoolParameters[parameter.name]);
				value.boolValue = m_BoolParameters[parameter.name];
				break;
			case Vans::EditorAPI::AnimatorParamType::Int:
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Int;
				changed = VansEditorWidgets::PropertyRow(parameter.name.c_str(), [&]
				{ return ImGui::DragInt(parameter.name.c_str(), &m_IntParameters[parameter.name], 1.0f); });
				value.intValue = m_IntParameters[parameter.name];
				break;
			case Vans::EditorAPI::AnimatorParamType::Trigger:
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Trigger;
				changed = ImGui::Button(parameter.name.c_str());
				break;
			case Vans::EditorAPI::AnimatorParamType::Vector3:
			{
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Vector3;
				auto& source = m_VectorParameters[parameter.name];
				float data[3] = { source.x, source.y, source.z };
				changed = VansEditorWidgets::PropertyRow(parameter.name.c_str(), [&]
				{ return VansEditorWidgets::VectorProperty(parameter.name.c_str(), data, 3, 0.01f); });
				source = { data[0], data[1], data[2] };
				value.vectorValue = { source.x, source.y, source.z };
				break;
			}
			case Vans::EditorAPI::AnimatorParamType::Quaternion:
			{
				value.type = Vans::EditorAPI::AnimationPreviewParameterType::Quaternion;
				auto& source = m_QuaternionParameters[parameter.name];
				float data[4] = { source.x, source.y, source.z, source.w };
				changed = VansEditorWidgets::PropertyRow(parameter.name.c_str(), [&]
				{ return VansEditorWidgets::VectorProperty(parameter.name.c_str(), data, 4, 0.01f); });
				source = { data[0], data[1], data[2], data[3] };
				value.quaternionValue = { source.x, source.y, source.z, source.w };
				break;
			}
			}
			if (changed && !previewAPI.SetAnimationPreviewParameter(value))
				m_Message = "Animator parameter update was rejected: " + parameter.name;
			ImGui::PopID();
		}
	}

	void VansSceneAnimationPreviewWindow::DrawGraphSetsAndSlots(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		if (!m_AnimatorDocument)
			return;
		if (VansEditorWidgets::SectionHeader("Graph Sets & Slots", u8"图集与插槽", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const auto graphSetName = [&](const std::string& id)
			{
				const auto found = std::find_if(
					m_AnimatorDocument->graphSets.begin(), m_AnimatorDocument->graphSets.end(),
					[&](const auto& item) { return item.id == id; });
				return found == m_AnimatorDocument->graphSets.end() ? id.c_str() : found->name.c_str();
			};
			const auto& active = m_Snapshot.activeGraphSetId;
			if (const VansEditorWidgets::VansPropertyCombo combo{
				"Graph Set", active.empty() ? u8"选择图集…" : graphSetName(active), 0, u8"图集"}; combo)
			{
				for (const auto& item : m_AnimatorDocument->graphSets)
				{
					ImGui::PushID(item.id.c_str());
					if (ImGui::Selectable(item.name.c_str(), item.id == active) &&
						!previewAPI.SwitchAnimationPreviewGraphSet({ m_SessionId, item.id }))
						m_Message = u8"图集切换被拒绝";
					ImGui::PopID();
				}
			}
			if (!m_Snapshot.incomingGraphSetId.empty())
				ImGui::TextWrapped(u8"正在切换至 %s  %.0f%%", graphSetName(m_Snapshot.incomingGraphSetId),
					m_Snapshot.graphSetTransitionProgress * 100.0f);

			const auto slot = std::find_if(
				m_AnimatorDocument->slots.begin(), m_AnimatorDocument->slots.end(),
				[&](const auto& item) { return item.id == m_SelectedSlotId; });
			const char* slotLabel = slot == m_AnimatorDocument->slots.end()
				? u8"选择插槽…" : slot->name.c_str();
			if (const VansEditorWidgets::VansPropertyCombo combo{"Slot", slotLabel, 0, u8"插槽"}; combo)
			{
				for (const auto& item : m_AnimatorDocument->slots)
				{
					ImGui::PushID(item.id.c_str());
					if (ImGui::Selectable(item.name.c_str(), item.id == m_SelectedSlotId))
						m_SelectedSlotId = item.id;
					ImGui::PopID();
				}
			}
			const auto clip = std::find_if(
				m_AnimatorDocument->clipRefs.begin(), m_AnimatorDocument->clipRefs.end(),
				[&](const auto& item) { return item.name == m_SelectedClipName; });
			const char* clipLabel = clip == m_AnimatorDocument->clipRefs.end()
				? u8"选择片段…" : clip->name.c_str();
			if (const VansEditorWidgets::VansPropertyCombo combo{"Slot Clip", clipLabel, 0, u8"插槽片段"}; combo)
			{
				for (const auto& item : m_AnimatorDocument->clipRefs)
					if (ImGui::Selectable(item.name.c_str(), item.name == m_SelectedClipName))
						m_SelectedClipName = item.name;
			}
			const bool canTrigger = slot != m_AnimatorDocument->slots.end() && clip != m_AnimatorDocument->clipRefs.end();
			ImGui::BeginDisabled(!canTrigger);
			if (ImGui::Button(u8"播放片段###Trigger Slot") && !previewAPI.TriggerAnimationPreviewSlot(
				{ m_SessionId, m_SelectedSlotId, m_SelectedClipName, 1.0f, 1, 0 }))
				m_Message = u8"插槽播放请求被拒绝";
			ImGui::EndDisabled();
			const auto playback = std::find_if(m_Snapshot.slots.rbegin(), m_Snapshot.slots.rend(),
				[&](const auto& item) { return item.slotId == m_SelectedSlotId; });
			if (playback != m_Snapshot.slots.rend())
				ImGui::TextWrapped("%s  %s  %.2f s", playback->clipName.c_str(),
					playback->state.c_str(), playback->playbackTime);
		}
	}

	void VansSceneAnimationPreviewWindow::DrawSocketTransform(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		const auto found = std::find_if(m_RigSnapshot.sockets.begin(),
			m_RigSnapshot.sockets.end(),
			[&](const auto& socket) { return socket.guid == m_SelectedSocketGuid; });
		if (found == m_RigSnapshot.sockets.end())
			return;
		VansEditorWidgets::GroupHeader("Socket Transform");
		ImGui::Text("%s", found->name.c_str());
		int space = m_SocketEditSpace == Vans::EditorAPI::RuntimeTransformSpace::World ? 1 : 0;
		if (ImGui::Combo("Edit Space##Socket", &space, "Local (Bone)\0World\0"))
			m_SocketEditSpace = space == 0
				? Vans::EditorAPI::RuntimeTransformSpace::Local
				: Vans::EditorAPI::RuntimeTransformSpace::World;
		auto transform = m_SocketEditSpace == Vans::EditorAPI::RuntimeTransformSpace::World
			? found->worldTransform : found->localTransform;
		if (EditTransform("SocketTransform", transform))
		{
			Vans::EditorAPI::AnimationPreviewRigSocketTransformRequest request;
			request.sessionId = m_SessionId;
			request.expectedRigRevision = m_RigSnapshot.rigRevision;
			request.socketGuid = found->guid;
			request.space = m_SocketEditSpace;
			request.transform = transform;
			const auto edited = previewAPI.SetAnimationPreviewRigSocketTransform(request);
			m_Message = edited.message;
			RefreshRigSnapshot(previewAPI);
		}
		ImGui::TextDisabled("The Scene viewport handle edits the same selected Socket.");
	}

	bool VansSceneAnimationPreviewWindow::DrawAttachmentPoseEditor(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI)
	{
		const auto found = std::find_if(m_RigSnapshot.attachments.begin(),
			m_RigSnapshot.attachments.end(),
			[&](const auto& item) { return item.entityGuid == m_SelectedAttachmentGuid; });
		if (found == m_RigSnapshot.attachments.end())
			return false;
		auto attachment = *found;
		ImGui::Text("%s", attachment.name.c_str());
		ImGui::BeginDisabled(!attachment.editable);
		int space = m_AttachmentEditSpace == Vans::EditorAPI::RuntimeTransformSpace::World ? 1 : 0;
		if (ImGui::Combo("Edit Space##Attachment", &space, "Local (Parent)\0World\0"))
			m_AttachmentEditSpace = space == 0
				? Vans::EditorAPI::RuntimeTransformSpace::Local
				: Vans::EditorAPI::RuntimeTransformSpace::World;
		auto transform = m_AttachmentEditSpace == Vans::EditorAPI::RuntimeTransformSpace::World
			? attachment.worldTransform : attachment.localTransform;
		if (EditTransform("AttachmentTransform", transform))
		{
			Vans::EditorAPI::AnimationPreviewAttachmentTransformRequest request;
			request.sessionId = m_SessionId;
			request.expectedAttachmentRevision = m_RigSnapshot.attachmentRevision;
			request.entityGuid = attachment.entityGuid;
			request.space = m_AttachmentEditSpace;
			request.transform = transform;
			const auto edited = previewAPI.SetAnimationPreviewAttachmentTransform(request);
			m_Message = edited.message;
			if (edited.success)
				attachment.localTransform = edited.localTransform;
			RefreshRigSnapshot(previewAPI);
		}
		DrawSceneHandleControls();
		ImGui::TextWrapped("Position and rotation update the preview immediately, including while paused. Ctrl+click a value to enter it directly.");
		if (!attachment.temporary && (attachment.parent.kind == Vans::EditorAPI::RuntimeParentKind::Entity
			|| attachment.parent.kind == Vans::EditorAPI::RuntimeParentKind::None))
		{
			if (ImGui::Button("Apply Anchor Transform to Scene"))
			{
				auto* edits = VansEditorWindow::GetSceneEditService();
				if (edits)
				{
					const auto applied = edits->SetEntityTransform(attachment.entityGuid, attachment.localTransform);
					m_Message = applied.message;
					if (applied) m_AppliedTargetTransforms.push_back(attachment.entityGuid);
				}
			}
			ImGui::TextWrapped("Apply supports Scene Undo. Save Animation Setup saves the anchor position and rotation with the animation setup.");
		}
		ImGui::EndDisabled();
		return true;
	}

	void VansSceneAnimationPreviewWindow::DrawSceneHandleControls()
	{
		ImGui::PushID("PreviewSceneHandle");
		if (VansEditorWidgets::ModeButton("Move (T)", m_GizmoOperation == GizmoOperation::Translate))
			m_GizmoOperation = GizmoOperation::Translate;
		ImGui::SameLine();
		if (VansEditorWidgets::ModeButton("Rotate (R)", m_GizmoOperation == GizmoOperation::Rotate))
			m_GizmoOperation = GizmoOperation::Rotate;
		ImGui::SameLine();
		if (VansEditorWidgets::ModeButton("Scale (S)", m_GizmoOperation == GizmoOperation::Scale))
			m_GizmoOperation = GizmoOperation::Scale;
		ImGui::Checkbox("World Handle Axes", &m_GizmoWorldSpace);
		ImGui::PopID();
	}

	void VansSceneAnimationPreviewWindow::DrawAttachmentTransform(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI, bool showPose)
	{
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI = editorAPI;
		if (showPose)
		{
			VansEditorWidgets::GroupHeader("Preview Object Transform");
			if (!DrawAttachmentPoseEditor(previewAPI)) return;
		}
		const auto found = std::find_if(m_RigSnapshot.attachments.begin(), m_RigSnapshot.attachments.end(),
			[&](const auto& item) { return item.entityGuid == m_SelectedAttachmentGuid; });
		if (found == m_RigSnapshot.attachments.end()) return;
		const auto attachment = *found;
		const auto savedProfile = std::find_if(m_RigSnapshot.attachmentProfiles.begin(),
			m_RigSnapshot.attachmentProfiles.end(),
			[&](const auto& profile)
			{
				return profile.modelGuid == attachment.modelGuid
					&& profile.parentKind == attachment.parent.kind
					&& profile.anchorGuid == attachment.parent.anchorGuid;
			});
		const bool hasSavedProfile =
			savedProfile != m_RigSnapshot.attachmentProfiles.end();
		const bool canSaveProfile = !attachment.modelGuid.empty()
			&& (attachment.parent.kind == Vans::EditorAPI::RuntimeParentKind::Bone
				|| attachment.parent.kind == Vans::EditorAPI::RuntimeParentKind::Socket)
			&& attachment.localTransform.available;
		ImGui::BeginDisabled(!canSaveProfile);
		if (ImGui::Button("Save Attachment Offset to Rig"))
		{
			Vans::EditorAPI::AnimationPreviewRigAttachmentProfileRequest request;
			request.sessionId = m_SessionId;
			request.expectedRigRevision = m_RigSnapshot.rigRevision;
			request.modelGuid = attachment.modelGuid;
			request.parentKind = attachment.parent.kind;
			request.anchorGuid = attachment.parent.anchorGuid;
			request.localTransform = attachment.localTransform;
			const auto edited = previewAPI.SetAnimationPreviewRigAttachmentProfile(request);
			m_Message = edited.message;
			if (edited.success)
			{
				RefreshRigSnapshot(previewAPI);
				SaveRigChanges(editorAPI, "Attachment offset saved to Animation Rig");
			}
		}
		ImGui::EndDisabled();
		if (!canSaveProfile)
			ImGui::TextDisabled("The selected Scene Object needs one Model asset and a Bone/Socket parent.");
		else if (hasSavedProfile)
		{
			ImGui::SameLine();
			if (ImGui::Button("Remove Saved Offset"))
			{
				Vans::EditorAPI::AnimationPreviewRigAttachmentProfileRequest request;
				request.sessionId = m_SessionId;
				request.expectedRigRevision = m_RigSnapshot.rigRevision;
				request.modelGuid = attachment.modelGuid;
				request.parentKind = attachment.parent.kind;
				request.anchorGuid = attachment.parent.anchorGuid;
				request.remove = true;
				const auto edited = previewAPI.SetAnimationPreviewRigAttachmentProfile(request);
				m_Message = edited.message;
				if (edited.success)
				{
					RefreshRigSnapshot(previewAPI);
					SaveRigChanges(editorAPI, "Attachment offset removed from Animation Rig");
				}
			}
		}
		if (ImGui::Button("Remove Preview Binding"))
		{
			Vans::EditorAPI::AnimationPreviewAttachmentBindingRequest request;
			request.sessionId = m_SessionId;
			request.expectedAttachmentRevision = m_RigSnapshot.attachmentRevision;
			request.entityGuid = attachment.entityGuid;
			request.transformPolicy =
				Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepWorld;
			m_Message = previewAPI.SetAnimationPreviewAttachmentBinding(request).message;
			m_SelectedAttachmentGuid.clear();
			m_TransformTarget = TransformTarget::None;
			RefreshRigSnapshot(editorAPI);
		}
	}

	std::shared_ptr<Vans::VansOpenAssetDocument> VansSceneAnimationPreviewWindow::StageRigDocument(
		const Vans::EditorAPI::AnimationPreviewSavePreparation& preparation)
	{
		if (!preparation.commit)
		{
			m_Message = preparation.message;
			return {};
		}
		auto document = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(preparation.rigAssetPath);
		if (!document || !document->sourceDocument.IsLoaded())
		{
			m_Message = document ? document->lastError : "Animation Rig document could not be opened";
			return {};
		}
		if (preparation.rigAssetPath != m_RigSnapshot.rigAssetPath ||
			document->sourceDocument.CurrentStateId() != m_RigDocumentStateId)
		{
			m_Message = "Rig was edited elsewhere; restart preview before saving";
			return {};
		}
		if (!preparation.rigDirty && !document->sourceDocument.IsDirty())
			return document;
		const auto edit = Vans::VansAssetDocumentEditService::ReplaceRoot(
			document->sourceDocument,
			Vans::DecodeSerializedValueJson(nlohmann::json::parse(preparation.canonicalRigJson)), m_RigDocumentStateId);
		if (!edit && edit.message != "Asset property is unchanged")
		{
			m_Message = edit.message;
			return {};
		}
		m_RigDocumentStateId = document->sourceDocument.CurrentStateId();
		return document;
	}

	bool VansSceneAnimationPreviewWindow::SaveRigChanges(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI,
		const char* successMessage)
	{
		if (m_SplineDraftDirty)
		{ m_Message = "Apply or discard the Spline draft before saving"; return false; }
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI = editorAPI;
		const auto preparation = previewAPI.PrepareAnimationPreviewSave(
			{m_SessionId, m_RigSnapshot.rigRevision, {}});
		const auto document = StageRigDocument(preparation);
		if (!document) return false;
		const auto saved = Vans::VansEditorAssetSaveService::Get().SaveAsset(
			editorAPI, document, preparation.commit);
		if (!saved)
		{
			m_Message = saved.message;
			return false;
		}
		m_Message = saved.previewError.empty() ? successMessage : "Rig saved. " + saved.previewError;
		RefreshRigSnapshot(previewAPI);
		return true;
	}

	void VansSceneAnimationPreviewWindow::DrawSocketAndAttachmentEditor(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI = editorAPI;
		if (!m_RigSnapshot.available)
		{
			ImGui::TextDisabled("%s", m_RigSnapshot.diagnostic.c_str());
			return;
		}
		ImGui::TextWrapped("Rig  %s", m_RigSnapshot.rigAssetPath.c_str());
		if (m_RigSnapshot.retargetEnabled)
		{
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Info),
				"Auto Retarget: Source Animator -> Scene Target Skeleton");
			ImGui::TextWrapped(u8"重定向配置  %s", m_RigSnapshot.retargetProfilePath.c_str());
		}
		const bool columns = ImGui::GetContentRegionAvail().x >= VansEditorTheme::Metrics().bindingColumnsMinimum &&
			ImGui::BeginTable("PreviewSocketLists", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV);
		const float listHeight = ImGui::GetTextLineHeightWithSpacing() * (columns ? 8.0f : 4.0f);
		if (columns)
		{
			ImGui::TableSetupColumn("Sockets");
			ImGui::TableSetupColumn("Temporary Bindings");
			ImGui::TableNextColumn();
		}
		{
			VansEditorWidgets::GroupHeader(u8"Socket 列表");
			ImGui::PushID("SocketList");
			const bool socketFilterChanged = m_SocketFilter.Draw();
			ImGui::BeginChild("Items", ImVec2(0, listHeight));
			if (socketFilterChanged) ImGui::SetScrollY(0);
			int visibleSockets = 0;
			for (const auto& socket : m_RigSnapshot.sockets)
			{
				if (!m_SocketFilter.Matches(socket.name)) continue;
				++visibleSockets;
				const std::string label = socket.name + " [" +
					std::to_string(socket.attachmentCount) + "]##" + socket.guid;
				if (ImGui::Selectable(label.c_str(), m_SelectedSocketGuid == socket.guid))
				{
					m_SelectedSocketGuid = socket.guid;
					m_SelectedBindAnchorGuid = socket.guid;
					m_SelectedBindAnchorLabel = "Socket: " + socket.name;
					m_SelectedBindParentKind =
						Vans::EditorAPI::RuntimeParentKind::Socket;
					m_TransformTarget = TransformTarget::Socket;
				}
			}
			if (visibleSockets == 0) ImGui::TextDisabled(u8"没有匹配的 Socket");
			ImGui::EndChild();
			ImGui::PopID();
		}
		if (columns)
			ImGui::TableNextColumn();
		{
			VansEditorWidgets::GroupHeader(u8"预览挂件");
			ImGui::PushID("AttachmentList");
			const bool attachmentFilterChanged = m_AttachmentFilter.Draw();
			ImGui::BeginChild("Items", ImVec2(0, listHeight));
			if (attachmentFilterChanged) ImGui::SetScrollY(0);
			int visibleAttachments = 0;
			for (const auto& attachment : m_RigSnapshot.attachments)
			{
				// A removed preview binding remains dirty until the session ends so
				// the restore service can put its original Scene state back. It is no
				// longer an attachment of this target and should not be presented as
				// one in the editor.
				if (attachment.parent.kind == Vans::EditorAPI::RuntimeParentKind::None)
					continue;
				if (!m_AttachmentFilter.Matches(attachment.name)) continue;
				++visibleAttachments;
				if (ImGui::Selectable((attachment.name + "##" +
					attachment.entityGuid).c_str(),
					m_SelectedAttachmentGuid == attachment.entityGuid))
				{
					m_SelectedAttachmentGuid = attachment.entityGuid;
					m_TransformTarget = TransformTarget::Attachment;
				}
			}
			if (visibleAttachments == 0) ImGui::TextDisabled(u8"没有匹配的对象");
			ImGui::EndChild();
			ImGui::PopID();
		}
		if (columns)
			ImGui::EndTable();

		DrawSceneEntityCombo(previewAPI, "Scene Object", m_SelectedSceneEntityGuid, m_SceneObjectFilter);
		if (const VansEditorWidgets::VansPropertyCombo combo{"Attach To", m_SelectedBindAnchorLabel.c_str(), 0, u8"挂接锚点"}; combo)
		{
			if (ImGui::BeginMenu("Sockets"))
			{
				for (const auto& socket : m_RigSnapshot.sockets)
				{
					const std::string label = socket.name + "##" + socket.guid;
					const bool selected = m_SelectedBindParentKind ==
						Vans::EditorAPI::RuntimeParentKind::Socket
						&& m_SelectedBindAnchorGuid == socket.guid;
					if (ImGui::MenuItem(label.c_str(), nullptr, selected))
					{
						m_SelectedSocketGuid = socket.guid;
						m_SelectedBindAnchorGuid = socket.guid;
						m_SelectedBindAnchorLabel = "Socket: " + socket.name;
						m_SelectedBindParentKind =
							Vans::EditorAPI::RuntimeParentKind::Socket;
						m_TransformTarget = TransformTarget::Socket;
					}
				}
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Bones"))
			{
				for (const auto& bone : m_Snapshot.bones)
				{
					if (bone.guid.empty())
						continue;
					const std::string label = bone.name + "##" + bone.guid;
					const bool selected = m_SelectedBindParentKind ==
						Vans::EditorAPI::RuntimeParentKind::Bone
						&& m_SelectedBindAnchorGuid == bone.guid;
					if (ImGui::MenuItem(label.c_str(), nullptr, selected))
					{
						m_SelectedSocketGuid.clear();
						m_SelectedBindAnchorGuid = bone.guid;
						m_SelectedBindAnchorLabel = "Bone: " + bone.name;
						m_SelectedBindParentKind =
							Vans::EditorAPI::RuntimeParentKind::Bone;
						m_TransformTarget = TransformTarget::None;
					}
				}
				ImGui::EndMenu();
			}
		}
		int policy = static_cast<int>(m_BindPolicy);
		if (VansEditorWidgets::PropertyRow(u8"变换策略", [&]
			{ return ImGui::Combo("Bind Policy", &policy, u8"保持世界变换\0保持局部变换\0对齐到锚点\0"); }))
			m_BindPolicy = policy == 0
				? Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepWorld
				: policy == 1
					? Vans::EditorAPI::RuntimeReparentTransformPolicy::KeepLocal
					: Vans::EditorAPI::RuntimeReparentTransformPolicy::Snap;
		if (const VansEditorWidgets::VansPropertyCombo combo{"Attachment Pose",
			m_BindPoseCheckpoint.empty() ? u8"最终姿态" : m_BindPoseCheckpoint.c_str(), 0, u8"挂件姿态"}; combo)
		{
			if (ImGui::Selectable(u8"最终姿态###Final Pose", m_BindPoseCheckpoint.empty())) m_BindPoseCheckpoint.clear();
			const auto showCheckpoints = [&](const auto& graph)
			{
				if (graph.graph) for (const auto& [id, node] : graph.graph->nodes)
					if (node->GetType() == VansAnimGraphNodeType::PoseCheckpoint &&
						ImGui::Selectable(node->m_CheckpointId.c_str(), m_BindPoseCheckpoint == node->m_CheckpointId))
						m_BindPoseCheckpoint = node->m_CheckpointId;
			};
			if (m_AnimatorDocument) for (const auto& graph : m_AnimatorDocument->graphs)
				if (!m_RigSnapshot.retargetEnabled || GetIKAnimatorDocument() == m_AnimatorDocument.get() ||
					graph.role != Vans::EditorAPI::AnimatorGraphRole::TargetPostProcess)
					showCheckpoints(graph);
			if (m_TargetAnimatorDocument) for (const auto& graph : m_TargetAnimatorDocument->graphs)
				if (graph.role == Vans::EditorAPI::AnimatorGraphRole::TargetPostProcess)
					showCheckpoints(graph);
		}
		const bool canBind = !m_SelectedSceneEntityGuid.empty()
			&& !m_SelectedBindAnchorGuid.empty()
			&& (m_SelectedBindParentKind == Vans::EditorAPI::RuntimeParentKind::Bone
				|| m_SelectedBindParentKind ==
					Vans::EditorAPI::RuntimeParentKind::Socket);
		ImGui::BeginDisabled(!canBind);
		if (ImGui::Button("Bind Scene Object to Bone/Socket (Preview Only)"))
		{
			Vans::EditorAPI::AnimationPreviewAttachmentBindingRequest request;
			request.sessionId = m_SessionId;
			request.expectedAttachmentRevision = m_RigSnapshot.attachmentRevision;
			request.entityGuid = m_SelectedSceneEntityGuid;
			request.parent.kind = m_SelectedBindParentKind;
			request.parent.entityGuid = m_RigSnapshot.entityGuid;
			request.parent.animationComponentGuid =
				m_RigSnapshot.animationComponentGuid;
			request.parent.anchorGuid = m_SelectedBindAnchorGuid;
			request.parent.poseCheckpoint = m_BindPoseCheckpoint;
			request.transformPolicy = m_BindPolicy;
			const auto bound = previewAPI.SetAnimationPreviewAttachmentBinding(request);
			m_Message = bound.message;
			if (bound.success)
			{
				m_SelectedAttachmentGuid = m_SelectedSceneEntityGuid;
				m_TransformTarget = TransformTarget::Attachment;
				RefreshRigSnapshot(previewAPI);
				const auto attachment = std::find_if(m_RigSnapshot.attachments.begin(),
					m_RigSnapshot.attachments.end(),
					[&](const auto& item)
					{ return item.entityGuid == m_SelectedAttachmentGuid; });
				if (attachment != m_RigSnapshot.attachments.end())
				{
					const auto profile = std::find_if(
						m_RigSnapshot.attachmentProfiles.begin(),
						m_RigSnapshot.attachmentProfiles.end(),
						[&](const auto& item)
						{
							return item.modelGuid == attachment->modelGuid
								&& item.parentKind == attachment->parent.kind
								&& item.anchorGuid == attachment->parent.anchorGuid;
						});
					if (profile != m_RigSnapshot.attachmentProfiles.end())
					{
						Vans::EditorAPI::AnimationPreviewAttachmentTransformRequest transformRequest;
						transformRequest.sessionId = m_SessionId;
						transformRequest.expectedAttachmentRevision =
							m_RigSnapshot.attachmentRevision;
						transformRequest.entityGuid = attachment->entityGuid;
						transformRequest.space =
							Vans::EditorAPI::RuntimeTransformSpace::Local;
						transformRequest.transform = profile->localTransform;
						const auto applied = previewAPI.SetAnimationPreviewAttachmentTransform(
							transformRequest);
						m_Message = applied.success
							? "Preview binding applied the saved Animation Rig attachment offset"
							: applied.message;
						RefreshRigSnapshot(previewAPI);
					}
				}
			}
		}
		ImGui::EndDisabled();
		ImGui::TextDisabled(
			"Scene state is restored when preview stops; saved offsets live in the Animation Rig.");

		if (m_TransformTarget == TransformTarget::Socket)
		{
			DrawSocketTransform(previewAPI);
			DrawSceneHandleControls();
		}
		else if (m_TransformTarget == TransformTarget::Attachment)
			DrawAttachmentTransform(editorAPI, true);


	}

	void VansSceneAnimationPreviewWindow::ShowWindow(
		Vans::EditorAPI::IEngineEditorAPI& editorAPI)
	{
		Vans::EditorAPI::IAnimationEditorAPI& animationAPI = editorAPI;
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI = editorAPI;
		m_ActivePreviewAPI = &previewAPI;
		Vans::EditorAPI::IAssetEditorAPI& assetAPI = editorAPI;
		Vans::EditorAPI::IRuntimeSceneEditorAPI& runtimeSceneAPI = editorAPI;
		if (!m_IsOpen)
		{
			StopPreview();
			return;
		}
		const auto& metrics = VansEditorTheme::Metrics();
		ImGui::SetNextWindowSize(ImVec2(metrics.animationPreviewSize[0], metrics.animationPreviewSize[1]), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Scene Animation Preview", &m_IsOpen))
		{
			ImGui::End();
			return;
		}
		if (!m_IsOpen)
		{
			StopPreview();
			ImGui::End();
			return;
		}
		if (!runtimeSceneAPI.IsRuntimeSceneReady())
		{
			StopPreview();
			ImGui::TextDisabled("Load a Scene in Editor mode first.");
			ImGui::End();
			return;
		}

		if (const VansEditorWidgets::VansPropertyCombo combo{"Animator", m_SelectedAnimatorLabel.c_str()}; combo)
		{
			const auto animators = assetAPI.QueryAssets({
				Vans::EditorAPI::AssetType::AnimatorController, false,
				Vans::EditorAPI::AssetQueryCapability::Any });
			for (const auto& asset : animators)
			{
				const std::string label = asset.name + "###" + asset.guid;
				if (ImGui::Selectable(label.c_str(),
					asset.guid == m_SelectedAnimatorGuid))
				{
					if (m_SelectedAnimatorGuid != asset.guid) StopPreview();
					m_SelectedAnimatorGuid = asset.guid;
					m_SelectedAnimatorLabel = asset.name;
				}
				ImGui::SetItemTooltip("%s", asset.relativePath.c_str());
			}
		}
		if (const VansEditorWidgets::VansPropertyCombo combo{"Scene Skeleton", m_SelectedRigLabel.c_str(), 0, u8"场景骨架"}; combo)
		{
			const auto sceneRigs = animationAPI.GetSceneSkeletonHierarchy("");
			for (const auto& rig : sceneRigs.rigs)
			{
				if (rig.entityGuid.empty() || rig.animationComponentGuid.empty())
					continue;
				const std::string label = rig.nodeName + "##" + rig.entityGuid
					+ rig.animationComponentGuid;
				const bool selected = rig.entityGuid == m_SelectedEntityGuid
					&& rig.animationComponentGuid == m_SelectedAnimationComponentGuid;
				if (ImGui::Selectable(label.c_str(), selected))
				{
					if (!selected) StopPreview();
					m_SelectedEntityGuid = rig.entityGuid;
					m_SelectedAnimationComponentGuid = rig.animationComponentGuid;
					m_SelectedRigLabel = rig.nodeName;
				}
			}
		}
		float footerStart = -1.0f;
		const auto drawMessages = [&]
		{
			if (!m_Message.empty())
				ImGui::TextWrapped("%s", m_Message.c_str());
			if (m_SessionId != 0 && !m_Snapshot.diagnostic.empty())
			{
				ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
				ImGui::TextWrapped("%s", m_Snapshot.diagnostic.c_str());
				ImGui::PopStyleColor();
			}
		};
		if (m_SessionId == 0)
		{
			const bool canStart = !m_SelectedAnimatorGuid.empty()
				&& !m_SelectedEntityGuid.empty();
			ImGui::BeginDisabled(!canStart);
			if (VansEditorWidgets::PrimaryButton(u8"开始场景预览###Start Scene Preview"))
				StartPreview(editorAPI);
			ImGui::EndDisabled();
			ImGui::TextWrapped(u8"Animator 会自动按目标的原生骨架或重定向源骨架编译。");
		}
		else
		{
			previewAPI.TickAnimationPreview(m_SessionId, ImGui::GetIO().DeltaTime);
			m_Snapshot = previewAPI.GetAnimationPreviewSnapshot(m_SessionId);
			if (!m_Snapshot.available)
			{
				// Scene load/unload owns the engine-side teardown. Do not leave this
				// window pointing at the retired session id.
				m_Message = "Scene preview ended because its target Scene changed";
				m_SessionId = 0;
				m_RigSnapshot = {};
				m_SceneEntities.clear();
				m_SelectedSocketGuid.clear();
				m_SelectedBindAnchorGuid.clear();
				m_SelectedBindAnchorLabel = "Choose Bone or Socket...";
				m_SelectedBindParentKind =
					Vans::EditorAPI::RuntimeParentKind::None;
				m_SelectedAttachmentGuid.clear();
				m_TransformTarget = TransformTarget::None;
			}
			if (m_SessionId == 0)
			{
				ImGui::TextDisabled("Start a new preview for the current Scene.");
			}
			else
			{
				RefreshRigSnapshot(previewAPI);
				DrawSessionControls(previewAPI);
				if (m_SessionId != 0)
				{
					// 预留上帧历史和诊断的实际高度；按钮组或错误换行后随下一帧更新。
					const float rowHeight = ImGui::GetFrameHeightWithSpacing();
					const float footer = m_FooterHeight > 0.0f ? m_FooterHeight : rowHeight * 6.0f;
					ImGui::BeginChild("PreviewTaskContent", ImVec2(0,
						std::max(rowHeight * 2.0f, ImGui::GetContentRegionAvail().y - footer)));
					if (ImGui::BeginTabBar("PreviewTasks", ImGuiTabBarFlags_FittingPolicyScroll))
					{
						if (ImGui::BeginTabItem(u8"播放与参数###Playback & Parameters"))
						{ DrawParameters(previewAPI); DrawGraphSetsAndSlots(previewAPI); ImGui::EndTabItem(); }
						if (ImGui::BeginTabItem(u8"IK 绑定###IK Bindings"))
						{ DrawTransformIKEditor(editorAPI); ImGui::EndTabItem(); }
						if (ImGui::BeginTabItem(u8"Rig 约束###Rig Constraints"))
						{ DrawRigConstraintEditor(editorAPI); DrawIKGraphEditor(editorAPI); ImGui::EndTabItem(); }
						if (ImGui::BeginTabItem(u8"Socket 与挂件###Sockets & Attachments"))
						{ DrawSocketAndAttachmentEditor(editorAPI); ImGui::EndTabItem(); }
						ImGui::EndTabBar();
					}
					ImGui::EndChild();
					footerStart = ImGui::GetCursorPosY();
					// 诊断增减只改变详情区高度，底部历史与保存按钮保持原位置。
					drawMessages();
					DrawPreviewHistory(editorAPI);
				}
			}
		}
		if (footerStart >= 0.0f)
			m_FooterHeight = ImGui::GetCursorPosY() - footerStart + ImGui::GetStyle().ItemSpacing.y;
		else
			drawMessages();
		ImGui::End();
	}

	bool VansSceneAnimationPreviewWindow::DrawSceneViewportHandle(
		Vans::EditorAPI::IAnimationPreviewEditorAPI& previewAPI,
		VansCamera* camera,
		const ImVec2& viewportOrigin,
		const ImVec2& viewportSize)
	{
		if (!m_IsOpen || m_SessionId == 0 || !camera
			|| viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return false;
		const Vans::EditorAPI::RuntimeTransformSnapshot* worldTransform = nullptr;
		std::string targetGuid;
		if (m_TransformTarget == TransformTarget::Socket)
		{
			const auto found = std::find_if(m_RigSnapshot.sockets.begin(),
				m_RigSnapshot.sockets.end(),
				[&](const auto& item) { return item.guid == m_SelectedSocketGuid; });
			if (found != m_RigSnapshot.sockets.end())
			{
				worldTransform = &found->worldTransform;
				targetGuid = found->guid;
			}
		}
		else if (m_TransformTarget == TransformTarget::Attachment)
		{
			const auto found = std::find_if(m_RigSnapshot.attachments.begin(),
				m_RigSnapshot.attachments.end(),
				[&](const auto& item) { return item.entityGuid == m_SelectedAttachmentGuid; });
			if (found != m_RigSnapshot.attachments.end() && found->editable)
			{
				worldTransform = &found->worldTransform;
				targetGuid = found->entityGuid;
			}
		}
		if (!worldTransform || !IsUsableTransform(*worldTransform))
			return false;

		const auto& io = ImGui::GetIO();
		const ImVec2 viewportEnd(viewportOrigin.x + viewportSize.x, viewportOrigin.y + viewportSize.y);
		if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(viewportOrigin, viewportEnd)
			&& !ImGui::IsAnyItemActive() && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper
			&& !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGuizmo::IsUsing())
		{
			if (ImGui::IsKeyPressed(ImGuiKey_T, false)) m_GizmoOperation = GizmoOperation::Translate;
			if (ImGui::IsKeyPressed(ImGuiKey_R, false)) m_GizmoOperation = GizmoOperation::Rotate;
			if (ImGui::IsKeyPressed(ImGuiKey_S, false)) m_GizmoOperation = GizmoOperation::Scale;
		}

		glm::mat4 matrix = BuildTransformMatrix(*worldTransform);
		const glm::mat4 view = camera->GetViewMatrix();
		const glm::mat4 projection = camera->GetProjectiveMatrix();
		ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
		ImGuizmo::SetRect(viewportOrigin.x, viewportOrigin.y,
			viewportSize.x, viewportSize.y);
		ImGuizmo::SetOrthographic(false);
		ImGuizmo::SetID(static_cast<int>(ImGui::GetID(
			("SceneAnimationPreviewHandle##" + targetGuid).c_str())));
		const ImGuizmo::OPERATION operation = m_GizmoOperation == GizmoOperation::Translate
			? ImGuizmo::TRANSLATE : m_GizmoOperation == GizmoOperation::Rotate
				? ImGuizmo::ROTATE : ImGuizmo::SCALE;
		if (!ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(projection),
			operation, m_GizmoWorldSpace ? ImGuizmo::WORLD : ImGuizmo::LOCAL,
			glm::value_ptr(matrix)))
		{
			return true;
		}

		float position[3], rotation[3], scale[3];
		ImGuizmo::DecomposeMatrixToComponents(
			glm::value_ptr(matrix), position, rotation, scale);
		auto edited = *worldTransform;
		edited.space = Vans::EditorAPI::RuntimeTransformSpace::World;
        if(m_GizmoOperation==GizmoOperation::Translate)edited.position={position[0],position[1],position[2]};
        if(m_GizmoOperation==GizmoOperation::Rotate)
        {
            const auto q=glm::quat(glm::radians(glm::vec3(rotation[0],rotation[1],rotation[2])));
            edited.rotation={q.x,q.y,q.z,q.w};
        }
        if(m_GizmoOperation==GizmoOperation::Scale)edited.scale={scale[0],scale[1],scale[2]};
		if (m_TransformTarget == TransformTarget::Socket)
		{
			Vans::EditorAPI::AnimationPreviewRigSocketTransformRequest request;
			request.sessionId = m_SessionId;
			request.expectedRigRevision = m_RigSnapshot.rigRevision;
			request.socketGuid = targetGuid;
			request.space = Vans::EditorAPI::RuntimeTransformSpace::World;
			request.transform = edited;
			m_Message = previewAPI.SetAnimationPreviewRigSocketTransform(request).message;
		}
		else
		{
			Vans::EditorAPI::AnimationPreviewAttachmentTransformRequest request;
			request.sessionId = m_SessionId;
			request.expectedAttachmentRevision = m_RigSnapshot.attachmentRevision;
			request.entityGuid = targetGuid;
			request.space = Vans::EditorAPI::RuntimeTransformSpace::World;
			request.transform = edited;
			m_Message = previewAPI.SetAnimationPreviewAttachmentTransform(request).message;
		}
		RefreshRigSnapshot(previewAPI);
		return true;
	}
}
