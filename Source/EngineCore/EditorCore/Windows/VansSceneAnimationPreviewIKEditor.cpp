#include "../VansEditorConfiguration.h"
#include "../VansEditorWidgets.h"
#include "VansSceneAnimationPreviewWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAnimationPreviewEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../VansSceneEditService.h"
#include "../VansSceneEntityCreationService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../VansEditorAssetSaveService.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include <imgui.h>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>
#include <utility>

namespace VansGraphics
{
namespace
{
using namespace Vans::EditorAPI;
bool EditText(const char* label, std::string& value)
{
	char buffer[512]{};
	std::memcpy(buffer, value.data(), std::min(value.size(), sizeof(buffer)-1));
	if (!VansEditorWidgets::PropertyRow(label, [&]
		{ return ImGui::InputText(label, buffer, sizeof(buffer)); })) return false;
	value = buffer;
	return true;
}
AnimationGraphDTO* TargetGraph(AnimatorDocumentDTO* document)
{
	if (document) for (auto& graph : document->graphs)
		if (graph.role == AnimatorGraphRole::TargetPostProcess) return graph.graph.get();
	return nullptr;
}
std::string BindingProperty(const nlohmann::json& root, const std::string& entity, const std::string& component)
{
	const auto& entities = root.at("entities");
	for (std::size_t i=0; i<entities.size(); ++i)
		if (entities[i].value("id", "") == entity)
			for (std::size_t j=0; j<entities[i].at("components").size(); ++j)
				if (entities[i]["components"][j].value("id", "") == component)
					return "/entities/"+std::to_string(i)+"/components/"+std::to_string(j)+"/data/targetBindings";
	return {};
}
bool InsertBefore(AnimationGraphDTO& graph, int successor, std::unique_ptr<AnimationNodeDTO> node)
{
	auto link = std::find_if(graph.links.begin(), graph.links.end(),
		[&](const auto& item){ return item.toNodeId == successor && item.toPinIndex == 0; });
	if (link == graph.links.end()) return false;
	const int previous = link->fromNodeId, pin = link->fromPinIndex, linkId = link->linkId;
	const int id = graph.AddNode(std::move(node));
	graph.RemoveLink(linkId);
	graph.AddLink(previous, pin, id, 0);
	graph.AddLink(id, 0, successor, 0);
	return true;
}
}

void VansSceneAnimationPreviewWindow::AddRotationDistributionNode()
{
	auto* graph = TargetGraph(GetIKAnimatorDocument());
	if (!graph) { m_Message = "Animator has no Target Post Process graph"; return; }
	for (const auto& [id, node] : graph->nodes)
		if (node->GetType() == VansAnimGraphNodeType::RotationDistribution && node->m_RotationProfileId == m_RotationOriginalId)
		{ m_Message = "This rotation profile already has a graph node"; return; }
	auto node = AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::RotationDistribution);
	node->m_RotationProfileId = m_RotationOriginalId;
	if (InsertBefore(*graph, graph->outputNodeId, std::move(node))) m_AnimatorDraftDirty = true;
	else m_Message = "Connect the Target Post Process output before adding a rotation node";
}

bool VansSceneAnimationPreviewWindow::ApplyAnimatorWorkingCopy(IEngineEditorAPI& api, bool recordEdit)
{
	IAnimationEditorAPI& animationAPI = api;
	IAnimationPreviewEditorAPI& previewAPI = api;
	IAssetEditorAPI& assetAPI = api;
	if (!m_AnimatorDocument) return false;
	auto& registry = Vans::VansAssetDocumentRegistry::Get();
	const auto& targetGuid = GetIKAnimatorGuid();
	const bool separateTarget = !targetGuid.empty() && targetGuid != m_SelectedAnimatorGuid;
	auto source = registry.GetOrOpen(assetAPI.ResolveAssetGuid(m_SelectedAnimatorGuid).sourcePath);
	auto target = separateTarget ? registry.GetOrOpen(assetAPI.ResolveAssetGuid(targetGuid).sourcePath)
		: targetGuid.empty() ? nullptr : source;
	auto& editedStateId = separateTarget ? m_TargetAnimatorDocumentStateId : m_AnimatorDocumentStateId;
	if (!source || source->sourceDocument.CurrentStateId() != m_AnimatorDocumentStateId ||
		(separateTarget && (!target || !m_TargetAnimatorDocument ||
			target->sourceDocument.CurrentStateId() != editedStateId)))
	{
		m_Message = "An Animator was edited elsewhere. Reload the working copies before applying.";
		return false;
	}
	if (recordEdit && !target)
	{
		m_Message = "The Scene target has no Animator asset to edit";
		return false;
	}
	auto encoded = animationAPI.EncodeAnimatorDocument(*m_AnimatorDocument);
	if (!encoded.success) { m_Message = encoded.message; return false; }
	AnimationPreviewDefinitionUpdate update;
	update.sessionId = m_SessionId;
	update.revision = previewAPI.GetAnimationPreviewSnapshot(m_SessionId).requestedRevision + 1;
	update.canonicalJson = std::move(encoded.canonicalJson);
	if (m_RigSnapshot.retargetEnabled && target)
	{
		if (separateTarget)
		{
			auto encodedTarget = animationAPI.EncodeAnimatorDocument(*m_TargetAnimatorDocument);
			if (!encodedTarget.success) { m_Message = encodedTarget.message; return false; }
			update.targetAnimatorCanonicalJson = std::move(encodedTarget.canonicalJson);
		}
		else update.targetAnimatorCanonicalJson = update.canonicalJson;
	}
	const auto applied = previewAPI.UpdateAnimationPreviewDefinition(update);
	if (!applied.success) { m_Message = applied.message; return false; }
	std::string previewError;
	if (recordEdit)
	{
		const auto& editedJson = update.targetAnimatorCanonicalJson ? *update.targetAnimatorCanonicalJson : update.canonicalJson;
		const auto edit = Vans::VansAssetDocumentEditService::ReplaceRoot(target->sourceDocument,
			Vans::DecodeSerializedValueJson(nlohmann::json::parse(editedJson)), editedStateId);
		if (!edit && edit.message != "Asset property is unchanged")
		{
			update.revision = previewAPI.GetAnimationPreviewSnapshot(m_SessionId).requestedRevision + 1;
			update.canonicalJson = Vans::EncodeSerializedValueJson<nlohmann::json>(
				source->sourceDocument.SerializedRootSnapshot()).dump();
			if (update.targetAnimatorCanonicalJson)
				update.targetAnimatorCanonicalJson = Vans::EncodeSerializedValueJson<nlohmann::json>(
					target->sourceDocument.SerializedRootSnapshot()).dump();
			const auto restored = previewAPI.UpdateAnimationPreviewDefinition(update);
			m_Message = edit.message;
			if (!restored.success) m_Message += " | Preview restore failed: " + restored.message;
			return false;
		}
		previewError = edit.previewError;
		editedStateId = target->sourceDocument.CurrentStateId();
	}
	m_AnimatorDraftDirty = false;
	m_Message = previewError.empty() ? "Animator working copy applied. Use Save Animation Setup to publish."
		: "Animator working copy applied. " + previewError;
	return true;
}

void VansSceneAnimationPreviewWindow::ChangeAnimatorHistory(IEngineEditorAPI& api, bool redo)
{
	IAssetEditorAPI& assetAPI = api;
	const auto& targetGuid = GetIKAnimatorGuid();
	auto target = Vans::VansAssetDocumentRegistry::Get().Find(assetAPI.ResolveAssetGuid(targetGuid).sourcePath);
	const auto expectedStateId = targetGuid == m_SelectedAnimatorGuid
		? m_AnimatorDocumentStateId : m_TargetAnimatorDocumentStateId;
	if (!target || target->sourceDocument.CurrentStateId() != expectedStateId || m_AnimatorDraftDirty)
	{
		m_Message = "Apply the draft or reload the Animator working copies before changing history";
		return;
	}
	auto& document = target->sourceDocument;
	using Edits = Vans::VansAssetDocumentEditService;
	const auto edited = redo ? Edits::Redo(document) : Edits::Undo(document);
	if (!edited) { m_Message = edited.message; return; }
	if (LoadAnimatorDocument(api) && ApplyAnimatorWorkingCopy(api, false))
	{
		m_Message = edited.message.empty() ? (redo ? "Animator edit redone" : "Animator edit undone") : edited.message;
		return;
	}
	const auto error = m_Message;
	const auto restored = redo ? Edits::Undo(document) : Edits::Redo(document);
	if (restored) LoadAnimatorDocument(api);
	m_Message = restored ? error : error + " | Animator history restore failed: " + restored.message;
}

bool VansSceneAnimationPreviewWindow::ApplyTargetBindingsToDocument(
	IAnimationPreviewEditorAPI& previewAPI)
{
	auto* scene = VansEditorWindow::GetSceneDocument();
	auto* edits = VansEditorWindow::GetSceneEditService();
	if (!scene || !edits) return false;
	const auto root = Vans::EncodeSerializedValueJson<nlohmann::json>(scene->SerializedRootSnapshot());
	const auto pointer = BindingProperty(root, m_SelectedEntityGuid, m_SelectedAnimationComponentGuid);
	if (pointer.empty()) { m_Message = "Scene Animation Component was removed"; return false; }
	const auto before = m_RigSnapshot.targetBindings;
	const auto applied = previewAPI.SetAnimationPreviewTargetBindings({m_SessionId, m_RigSnapshot.bindingRevision, m_TargetBindings});
	if (!applied.success) { m_Message = applied.message; return false; }
	nlohmann::json bindings = nlohmann::json::array();
	for (const auto& binding : m_TargetBindings)
		bindings.push_back({{"id", binding.id}, {"target", {{"domain", "SceneEntity"},
			{"guid", binding.targetEntityGuid}, {"entityGuid", binding.targetEntityGuid}}}});
	const auto property = nlohmann::json::json_pointer(pointer);
	if (root.contains(property) ? root.at(property) == bindings : bindings.empty())
	{
		RefreshRigSnapshot(previewAPI);
		m_Message = "Scene IK bindings are unchanged";
		return true;
	}
	const auto edited = edits->Set({Vans::DocumentPropertySpace::Scene, pointer}, Vans::DecodeSerializedValueJson(bindings));
	if (!edited && edited.message != "Scene property is unchanged")
	{
		previewAPI.SetAnimationPreviewTargetBindings({m_SessionId, applied.acceptedRevision, before});
		m_Message = edited.message;
		RefreshRigSnapshot(previewAPI);
		return false;
	}
	RefreshRigSnapshot(previewAPI);
	m_Message = "IK bindings applied to Scene working copy";
	return true;
}

void VansSceneAnimationPreviewWindow::ReloadSceneTargetEdits(
	IAnimationPreviewEditorAPI& previewAPI)
{
	auto* scene = VansEditorWindow::GetSceneDocument();
	if (!scene) return;
	const auto root = Vans::EncodeSerializedValueJson<nlohmann::json>(scene->SerializedRootSnapshot());
	const auto pointer = BindingProperty(root, m_SelectedEntityGuid, m_SelectedAnimationComponentGuid);
	m_TargetBindings.clear();
	if (!pointer.empty() && root.contains(nlohmann::json::json_pointer(pointer)))
		for (const auto& binding : root.at(nlohmann::json::json_pointer(pointer)))
			m_TargetBindings.push_back({binding.at("id").get<std::string>(), binding.at("target").at("entityGuid").get<std::string>(), {}});
	previewAPI.SetAnimationPreviewTargetBindings({m_SessionId, m_RigSnapshot.bindingRevision, m_TargetBindings});
	RefreshRigSnapshot(previewAPI);
	for (const auto& entity : root.at("entities"))
	{
		const auto guid = entity.value("id", "");
		if (std::find(m_AppliedTargetTransforms.begin(), m_AppliedTargetTransforms.end(), guid) == m_AppliedTargetTransforms.end()) continue;
		for (const auto& component : entity.at("components"))
			if (component.value("type", "") == "Transform")
			{
				const auto& data = component.at("data");
				RuntimeTransformSnapshot transform;
				transform.available = true;
				transform.entityGuid = guid;
				transform.position = {data["position"][0], data["position"][1], data["position"][2]};
				transform.scale = {data["scale"][0], data["scale"][1], data["scale"][2]};
				const glm::quat rotation(data["rotation"][3].get<float>(), data["rotation"][0].get<float>(),
					data["rotation"][1].get<float>(), data["rotation"][2].get<float>());
                transform.rotation={rotation.x,rotation.y,rotation.z,rotation.w};
				previewAPI.SetAnimationPreviewAttachmentTransform({m_SessionId, m_RigSnapshot.attachmentRevision, guid,
					RuntimeTransformSpace::Local, transform});
				RefreshRigSnapshot(previewAPI);
			}
	}
}

bool VansSceneAnimationPreviewWindow::SaveAnimationSetup(IEngineEditorAPI& api)
{
	IAnimationPreviewEditorAPI& previewAPI = api;
	IAssetEditorAPI& assetAPI = api;
	if (m_LimitDraftDirty || m_RotationDraftDirty || m_SplineDraftDirty)
	{ m_Message = "Apply or discard the Limit / Rotation / Spline draft before saving"; return false; }
	if (!ApplyAnimatorWorkingCopy(api, m_AnimatorDraftDirty) || !ApplyTargetBindingsToDocument(previewAPI)) return false;
	auto* scene = VansEditorWindow::GetSceneDocument();
	auto* edits = VansEditorWindow::GetSceneEditService();
	if (!scene || !edits) return false;
	// 仅普通 Transform 节点写回 Scene；临时武器挂接仍由会话恢复。
	for (const auto& attachment : m_RigSnapshot.attachments)
		if (attachment.dirty && !attachment.temporary &&
			(attachment.parent.kind == RuntimeParentKind::Entity || attachment.parent.kind == RuntimeParentKind::None))
		{
			const auto changed = edits->SetEntityTransform(attachment.entityGuid, attachment.localTransform);
			if (!changed && changed.message != "Scene entity transform is unchanged") { m_Message = changed.message; return false; }
			m_AppliedTargetTransforms.push_back(attachment.entityGuid);
		}
	const auto preparation = previewAPI.PrepareAnimationPreviewSave({
		m_SessionId, m_RigSnapshot.rigRevision,
		AnimationPreviewSceneAdoptRequest{m_SessionId, m_RigSnapshot.attachmentRevision, m_AppliedTargetTransforms}});
	const auto rig = StageRigDocument(preparation);
	if (!rig) return false;
	std::vector<std::shared_ptr<Vans::VansOpenAssetDocument>> assets{ rig };
	const auto& animatorGuid = GetIKAnimatorGuid();
	if (!animatorGuid.empty())
	{
		auto animator = Vans::VansAssetDocumentRegistry::Get().Find(assetAPI.ResolveAssetGuid(animatorGuid).sourcePath);
		if (!animator) { m_Message = "Animator working copy is unavailable"; return false; }
		assets.push_back(std::move(animator));
	}
	const auto saved = Vans::VansEditorAssetSaveService::Get().SaveSceneAndAssets(
		api, *scene, assets, preparation.commit);
	if (!saved) { m_Message = saved.message; return false; }
	m_Message = saved.previewError.empty() ? "Animation setup saved" : "Animation setup saved. " + saved.previewError;
	RefreshRigSnapshot(previewAPI);
	return true;
}

void VansSceneAnimationPreviewWindow::DrawGoalFields(IAnimationPreviewEditorAPI& previewAPI,
	int id, AnimationGoalDefinitionDTO& goal)
{

		ImGui::PushID(id+81000);
		VansEditorWidgets::GroupHeader(goal.goalId.c_str());
		m_AnimatorDraftDirty |= EditText("Target Binding",goal.binding);
		m_AnimatorDraftDirty |= ImGui::SliderFloat("Position Weight",&goal.fixedPositionWeight,0,1);
		m_AnimatorDraftDirty |= ImGui::SliderFloat("Rotation Weight",&goal.fixedRotationWeight,0,1);
		if (ImGui::BeginCombo("Weight Parameter",goal.weightParameter.empty()?"Constant":goal.weightParameter.c_str()))
		{
			if (ImGui::Selectable("Constant",goal.weightParameter.empty())) {goal.weightParameter.clear();m_AnimatorDraftDirty=true;}
			for (const auto& parameter : m_PreviewParameters)
				if (parameter.type == AnimatorParamType::Float && ImGui::Selectable(parameter.name.c_str(),goal.weightParameter==parameter.name))
				{goal.weightParameter=parameter.name;m_AnimatorDraftDirty=true;}
			ImGui::EndCombo();
		}
		const auto parameter = m_FloatParameters.find(goal.weightParameter);
		if (parameter != m_FloatParameters.end())
		{
			float value = parameter->second;
			if (VansEditorWidgets::PropertyRow(u8"预览权重", [&]
				{ return ImGui::DragFloat("##Preview Goal Weight", &value, 0.01f, 0.0f, 1.0f); }))
			{
				AnimationPreviewParameterValue update;
				update.sessionId = m_SessionId;
				update.name = goal.weightParameter;
				update.type = AnimationPreviewParameterType::Float;
				update.floatValue = value;
				if (previewAPI.SetAnimationPreviewParameter(update)) parameter->second = value;
				else m_Message = "Animator parameter update was rejected: " + goal.weightParameter;
			}
		}
		ImGui::PopID();
}

void VansSceneAnimationPreviewWindow::DrawTransformIKEditor(IEngineEditorAPI& api)
{
	IAnimationPreviewEditorAPI& previewAPI = api;
	VansEditorWidgets::GroupHeader(u8"IK 目标绑定");
	if (m_RigSnapshot.retargetEnabled && !m_TargetAnimatorLabel.empty())
		ImGui::TextDisabled(u8"目标 Animator  %s", m_TargetAnimatorLabel.c_str());
	auto* scene = VansEditorWindow::GetSceneDocument();
	auto* sceneEdits = VansEditorWindow::GetSceneEditService();
	auto* graph = TargetGraph(GetIKAnimatorDocument());
	bool inlineAnchorVisible = false;
	bool visibleGoal = false;

	if (m_SelectedBinding >= m_TargetBindings.size()) m_SelectedBinding = 0;
	const bool columns = ImGui::GetContentRegionAvail().x >= VansEditorTheme::Metrics().bindingColumnsMinimum &&
		ImGui::BeginTable("IKBindingColumns", 2, ImGuiTableFlags_Resizable | (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize));
	if (columns)
	{
		ImGui::TableSetupColumn("Bindings", ImGuiTableColumnFlags_WidthFixed, VansEditorTheme::Metrics().bindingListWidth);
		ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableNextColumn();
	}
	for (std::size_t i = 0; i < m_TargetBindings.size(); ++i)
	{
		ImGui::PushID(static_cast<int>(i) + 71000);
		if (ImGui::Selectable(m_TargetBindings[i].id.c_str(), m_SelectedBinding == i)) m_SelectedBinding = i;
		ImGui::PopID();
	}
	if (m_TargetBindings.empty())
		ImGui::TextDisabled(u8"尚未添加 IK 绑定");
	if (columns) ImGui::TableNextColumn();
	for (std::size_t i=0; i<m_TargetBindings.size(); ++i)
	{
		if (i != m_SelectedBinding) continue;
		ImGui::PushID(static_cast<int>(i)+72000);
		auto& binding = m_TargetBindings[i];
		EditText("Binding", binding.id);
		DrawSceneEntityCombo(api, "Target Object", binding.targetEntityGuid, m_TargetObjectFilter);
		ImGui::BeginDisabled(binding.targetEntityGuid.empty());
		const bool editPosition = ImGui::SmallButton(u8"编辑位置###Edit Position");
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"编辑旋转").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		const bool editRotation = ImGui::SmallButton(u8"编辑旋转###Edit Rotation");
		ImGui::EndDisabled();
		if (editPosition || editRotation)
		{
			// 选择仅更新预览绑定；Scene 文档仍由显式 Apply/Save 写入。
			const auto applied = previewAPI.SetAnimationPreviewTargetBindings({m_SessionId, m_RigSnapshot.bindingRevision, m_TargetBindings});
			m_Message = applied.message;
			if (applied.success)
			{
				RefreshRigSnapshot(api);
				m_SelectedAttachmentGuid = binding.targetEntityGuid;
				m_TransformTarget = TransformTarget::Attachment;
				m_GizmoOperation = editRotation ? GizmoOperation::Rotate : GizmoOperation::Translate;
			}
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"移除绑定").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::SmallButton(u8"移除绑定###Remove Binding"))
		{ m_TargetBindings.erase(m_TargetBindings.begin()+i); ImGui::PopID(); break; }
		const auto status = std::find_if(m_RigSnapshot.targetBindings.begin(), m_RigSnapshot.targetBindings.end(),
			[&](const auto& item){return item.id == binding.id;});
		if (status != m_RigSnapshot.targetBindings.end() && !status->diagnostic.empty())
			ImGui::TextWrapped("%s", status->diagnostic.c_str());
		if (!inlineAnchorVisible && m_TransformTarget == TransformTarget::Attachment
			&& !binding.targetEntityGuid.empty() && m_SelectedAttachmentGuid == binding.targetEntityGuid)
		{
			VansEditorWidgets::GroupHeader("Anchor Pose");
			inlineAnchorVisible = DrawAttachmentPoseEditor(api);
			if (inlineAnchorVisible && graph)
			{
				for (auto& [id, node] : graph->nodes)
					if (node->GetType() == VansAnimGraphNodeType::Goal && node->m_Goal.binding == binding.id)
					{
						DrawGoalFields(previewAPI, id, node->m_Goal);
						visibleGoal = true;
					}
				if (visibleGoal)
				{
					ImGui::TextWrapped("Rotation Weight: 0 keeps animation orientation; 1 follows the anchor. Weight Parameter controls the overall IK influence.");
					if (ImGui::Button("Apply IK Weights")) ApplyAnimatorWorkingCopy(api, true);
					if (m_AnimatorDraftDirty) ImGui::TextDisabled("IK settings have unapplied edits.");
				}
			}
			if (!inlineAnchorVisible) ImGui::TextWrapped("The target is unavailable for editing. Check the binding diagnostic above.");
		}
		ImGui::PopID();
	}
	if (ImGui::Button(u8"添加绑定###Add Binding")) m_TargetBindings.push_back({"target"+std::to_string(m_TargetBindings.size()+1),m_SelectedSceneEntityGuid,{}});
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"应用绑定").x + ImGui::GetStyle().FramePadding.x * 2.0f);
	if (VansEditorWidgets::PrimaryButton(u8"应用绑定###Apply Bindings")) ApplyTargetBindingsToDocument(api);
	ImGui::BeginDisabled(!scene || !sceneEdits || m_SelectedAttachmentGuid.empty());
	if (ImGui::Button("Create Empty Anchor under Selected Object"))
	{
		Vans::VansSceneParentReference parent;
		parent.kind = Vans::VansSceneParentKind::Entity;
		Vans::VansAssetGuid::TryParse(m_SelectedAttachmentGuid, parent.entityGuid);
		const auto created = VansSceneEntityCreationService::CreateEmptyObject(api, *scene, *sceneEdits, {parent,"IK Anchor"});
		m_Message = created.message;
		if (created)
		{
			m_SelectedAttachmentGuid = created.entityGuid;
			m_SelectedSceneEntityGuid = created.entityGuid;
			m_TransformTarget = TransformTarget::Attachment;
			m_SceneEntities = previewAPI.QueryAnimationPreviewSceneEntities(m_SessionId);
			RefreshRigSnapshot(api);
		}
	}
	ImGui::EndDisabled();
	if (columns) ImGui::EndTable();
	for (const auto& diagnostic : m_RigSnapshot.constraintDiagnostics) ImGui::TextWrapped("%s",diagnostic.c_str());
}

void VansSceneAnimationPreviewWindow::DrawIKGraphEditor(IEngineEditorAPI& api)
{
	IAnimationPreviewEditorAPI& previewAPI = api;
	auto* graph = TargetGraph(GetIKAnimatorDocument());
	if (graph)
	{

		for (auto& [id,node] : graph->nodes)
			if (node->GetType() == VansAnimGraphNodeType::Goal
				)
			{
				DrawGoalFields(previewAPI, id, node->m_Goal);
			}
		auto rig = previewAPI.GetAnimationPreviewWorkingRigDocument(m_SessionId);
		if (rig.success && ImGui::BeginCombo("IK Chain",m_NewChainId.empty()?"Choose chain...":m_NewChainId.c_str()))
		{
			for (const auto& chain : rig.document.chains)
				if (chain.solver != AnimationRigSolverKind::Aim && ImGui::Selectable(chain.id.c_str(),chain.id==m_NewChainId)) m_NewChainId=chain.id;
			ImGui::EndCombo();
		}
		if (VansEditorWidgets::SectionHeader("Define Bone Chain", u8"定义骨链"))
		{
			ImGui::PushID("Define Bone Chain");
			if (ImGui::Button("Load Selected Chain") && rig.success)
				for (const auto& chain : rig.document.chains) if (chain.id==m_NewChainId) m_ChainDraft=chain;
			EditText("Chain ID",m_ChainDraft.id);
			EditText("Goal ID",m_ChainDraft.goal);
			int solver=static_cast<int>(m_ChainDraft.solver);
			if(ImGui::Combo("Solver",&solver,"Limb (3 bones)\0CCD\0FABRIK\0"))m_ChainDraft.solver=static_cast<AnimationRigSolverKind>(solver);
			for(std::size_t i=0;i<m_ChainDraft.bones.size();++i)
			{
				ImGui::PushID(static_cast<int>(i)+93000);
				auto& name=m_ChainDraft.bones[i];
				if(ImGui::BeginCombo("Bone",name.empty()?"Choose bone...":name.c_str()))
				{
					for(const auto& bone:m_Snapshot.bones)if(ImGui::Selectable(bone.name.c_str(),bone.name==name))name=bone.name;
					ImGui::EndCombo();
				}
				ImGui::SameLine();
				if(ImGui::SmallButton("Remove")){m_ChainDraft.bones.erase(m_ChainDraft.bones.begin()+i);ImGui::PopID();break;}
				ImGui::PopID();
			}
			if(ImGui::Button("Add Bone"))m_ChainDraft.bones.push_back("");
			ImGui::DragFloat3("Bend Direction",&m_ChainDraft.poleAxisLocal.x,0.01f);
			auto rigAsset = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(m_RigSnapshot.rigAssetPath);
			const bool rigDocumentCurrent = rigAsset && rigAsset->sourceDocument.CurrentStateId() == m_RigDocumentStateId;
			ImGui::BeginDisabled(!rigDocumentCurrent);
			if(ImGui::Button("Apply Chain to Rig") && rig.success && !m_ChainDraft.bones.empty())
			{
				auto& document=rig.document;
				auto chain=std::find_if(document.chains.begin(),document.chains.end(),[&](const auto& c){return c.id==m_ChainDraft.id;});
				if(chain==document.chains.end())document.chains.push_back(m_ChainDraft);else *chain=m_ChainDraft;
				auto goal=std::find_if(document.goals.begin(),document.goals.end(),[&](const auto& g){return g.id==m_ChainDraft.goal;});
				AnimationRigGoalDTO value{m_ChainDraft.goal,m_ChainDraft.bones.back()};
				if(goal==document.goals.end())document.goals.push_back(value);else *goal=value;
				if (ApplyRigWorkingCopy(api, document)) m_NewChainId = m_ChainDraft.id;
			}
			ImGui::EndDisabled();
			if (!rigDocumentCurrent) ImGui::TextWrapped("Rig was edited elsewhere; restart preview to reload it.");
			ImGui::PopID();
		}
		if (VansEditorWidgets::SectionHeader("IK Rotation Ownership", u8"IK 旋转控制"))
		{
			ImGui::PushID("IK Rotation Ownership");
			for (auto& [id, node] : graph->nodes)
			{
				ImGui::PushID(id + 99000);
				if (node->GetType() == VansAnimGraphNodeType::LimbIK)
				{
					ImGui::Text("%s", node->m_Name.c_str());
					for (const auto& chain : node->m_ChainIds) ImGui::TextDisabled("%s", chain.c_str());
					int mode = static_cast<int>(node->m_LimbSettings.tipRotationMode);
					if (ImGui::Combo("Tip Rotation", &mode, "Preserve Input\0Match Goal\0Follow Chain\0"))
					{ node->m_LimbSettings.tipRotationMode = static_cast<AnimationLimbTipRotationMode>(mode); m_AnimatorDraftDirty = true; }
					if (ImGui::Checkbox("Linear Pose Blend", &node->m_LimbSettings.linearPoseBlend)) m_AnimatorDraftDirty = true;
				}
				if (node->GetType() == VansAnimGraphNodeType::RotationDistribution)
				{
					m_AnimatorDraftDirty |= EditText("Rotation Profile", node->m_RotationProfileId);
					if (ImGui::SmallButton("Remove Rotation Node"))
					{
						int from = -1, fromPin = 0, to = -1, toPin = 0;
						int inputs = 0, outputs = 0;
						for (const auto& link : graph->links)
						{
							if (link.toNodeId == id) { from = link.fromNodeId; fromPin = link.fromPinIndex; ++inputs; }
							if (link.fromNodeId == id) { to = link.toNodeId; toPin = link.toPinIndex; ++outputs; }
						}
						if (inputs == 1 && outputs == 1)
						{ graph->RemoveNode(id); graph->AddLink(from, fromPin, to, toPin); m_AnimatorDraftDirty = true; }
						else m_Message = "Use Animation Graph editor to remove a branched or disconnected node";
						ImGui::PopID(); break;
					}
				}
				ImGui::PopID();
			}
			ImGui::PopID();
		}
		if (VansEditorWidgets::SectionHeader("Pose Checkpoints", u8"姿态检查点"))
		{
			ImGui::PushID("Pose Checkpoints");
			for(auto& [id,node]:graph->nodes) if(node->GetType()==VansAnimGraphNodeType::PoseCheckpoint)
			{
				ImGui::PushID(id+95000);
				m_AnimatorDraftDirty|=EditText("Checkpoint ID",node->m_CheckpointId);
				for(auto& name:node->m_CheckpointBones)ImGui::Text("Captured bone: %s",name.c_str());
				ImGui::PopID();
			}
			EditText("New Checkpoint ID",m_CheckpointDraftId);
			if(ImGui::BeginCombo("Capture Bone",m_CheckpointDraftBone.empty()?"Choose bone...":m_CheckpointDraftBone.c_str()))
			{
				for(const auto& bone:m_Snapshot.bones)if(ImGui::Selectable(bone.name.c_str(),bone.name==m_CheckpointDraftBone))m_CheckpointDraftBone=bone.name;
				ImGui::EndCombo();
			}
			if(ImGui::Button("Add Checkpoint Before Final IK") && !m_CheckpointDraftBone.empty())
			{
				int successor=graph->outputNodeId;
				for(const auto& link:graph->links)if(link.toNodeId==graph->outputNodeId)
				{
					const auto* previous=graph->GetNode(link.fromNodeId);
					if(previous && (previous->GetType()==VansAnimGraphNodeType::LimbIK || previous->GetType()==VansAnimGraphNodeType::ChainIK))successor=previous->GetNodeId();
				}
				auto checkpoint=AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::PoseCheckpoint);
				checkpoint->m_CheckpointId=m_CheckpointDraftId;checkpoint->m_CheckpointBones={m_CheckpointDraftBone};
				if(InsertBefore(*graph,successor,std::move(checkpoint)))m_AnimatorDraftDirty=true;
			}
			ImGui::PopID();
		}
		EditText("New IK Binding",m_NewBindingId);
		if (ImGui::Button("Add IK for Chain") && rig.success)
		{
			const auto chain = std::find_if(rig.document.chains.begin(),rig.document.chains.end(),[&](const auto& c){return c.id==m_NewChainId;});
			bool used = false;
			for (const auto& [id,node] : graph->nodes)
				if (std::find(node->m_ChainIds.begin(),node->m_ChainIds.end(),m_NewChainId)!=node->m_ChainIds.end()) used=true;
			if (chain==rig.document.chains.end() || m_NewBindingId.empty() || used) m_Message="Choose an unused IK chain and a binding ID";
			else
			{
				auto candidate = AnimationGraphDTO::Clone(*graph);
				int first=-1;
				for (const auto& [id,node] : candidate->nodes)
					if (node->GetType()==VansAnimGraphNodeType::TargetPoseInput)
						for (const auto& link:candidate->links) if(link.fromNodeId==id) first=link.toNodeId;
				auto goal=AnimationGraphDTO::CreateNodeByType(VansAnimGraphNodeType::Goal);
				goal->m_Goal.goalId=chain->goal; goal->m_Goal.binding=m_NewBindingId;
				goal->m_Goal.fixedRotationWeight=1;
				auto solver=AnimationGraphDTO::CreateNodeByType(chain->solver==AnimationRigSolverKind::Limb?VansAnimGraphNodeType::LimbIK:VansAnimGraphNodeType::ChainIK);
				solver->m_ChainIds={chain->id};
				if (InsertBefore(*candidate,first,std::move(goal)) && InsertBefore(*candidate,candidate->outputNodeId,std::move(solver)))
				{ *graph=std::move(*candidate);m_AnimatorDraftDirty=true; }
				else m_Message="Target graph must have a connected input and output";
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Apply IK Graph")) ApplyAnimatorWorkingCopy(api,true);
		if (m_AnimatorDraftDirty) ImGui::TextDisabled("IK graph has unapplied edits");
	}
}

void VansSceneAnimationPreviewWindow::DrawPreviewHistory(IEngineEditorAPI& api)
{
	IAssetEditorAPI& assetAPI = api;
	auto* sceneEdits = VansEditorWindow::GetSceneEditService();
	auto asset = Vans::VansAssetDocumentRegistry::Get().Find(m_RigSnapshot.rigAssetPath);
	const auto historyGroup = [](const char* scope)
	{
		ImGui::BeginGroup();
		ImGui::TextDisabled("%s", scope);
	};
	const float groupWidth = ImGui::CalcTextSize(u8"撤销").x + ImGui::CalcTextSize(u8"重做").x +
		ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x;
	historyGroup("Rig");
	if (asset)
	{
		ImGui::BeginDisabled(!Vans::VansAssetDocumentEditService::CanUndo(asset->sourceDocument));
		if (VansEditorWidgets::HistoryButton("Undo Rig Edit", u8"撤销")) ChangeRigHistory(api, false);
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!Vans::VansAssetDocumentEditService::CanRedo(asset->sourceDocument));
		if (VansEditorWidgets::HistoryButton("Redo Rig Edit", u8"重做")) ChangeRigHistory(api, true);
		ImGui::EndDisabled();
	}
	else ImGui::TextDisabled("No Rig working copy");
	ImGui::EndGroup();
	VansEditorWidgets::SameLineIfFits(groupWidth);
	historyGroup(u8"场景");
	if (sceneEdits)
	{
		ImGui::BeginDisabled(!sceneEdits->CanUndo());
		if (VansEditorWidgets::HistoryButton("Undo Scene Edit", u8"撤销")) {m_Message=sceneEdits->Undo().message;ReloadSceneTargetEdits(api);}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!sceneEdits->CanRedo());
		if (VansEditorWidgets::HistoryButton("Redo Scene Edit", u8"重做")) {m_Message=sceneEdits->Redo().message;ReloadSceneTargetEdits(api);}
		ImGui::EndDisabled();
	}
	else ImGui::TextDisabled("No Scene history");
	ImGui::EndGroup();
	VansEditorWidgets::SameLineIfFits(groupWidth);
	historyGroup("Animator");
	const auto& targetGuid = GetIKAnimatorGuid();
	auto document = targetGuid.empty() ? nullptr : Vans::VansAssetDocumentRegistry::Get().Find(
		assetAPI.ResolveAssetGuid(targetGuid).sourcePath);
	if (document)
	{
		ImGui::BeginDisabled(m_AnimatorDraftDirty || !Vans::VansAssetDocumentEditService::CanUndo(document->sourceDocument));
		if (VansEditorWidgets::HistoryButton("Undo Animator Edit", u8"撤销")) ChangeAnimatorHistory(api, false);
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(m_AnimatorDraftDirty || !Vans::VansAssetDocumentEditService::CanRedo(document->sourceDocument));
		if (VansEditorWidgets::HistoryButton("Redo Animator Edit", u8"重做")) ChangeAnimatorHistory(api, true);
		ImGui::EndDisabled();
	}
	else ImGui::TextDisabled("No Animator working copy");
	ImGui::EndGroup();
	VansEditorWidgets::TaskSpacing();
	const bool dirty = m_RigSnapshot.rigDirty || (asset && asset->sourceDocument.IsDirty());
	ImGui::BeginDisabled(!dirty);
	if (ImGui::Button(u8"仅保存 Rig###Save Rig Changes")) SaveRigChanges(api, u8"Rig 已保存");
	ImGui::EndDisabled();
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"保存动画设置").x + ImGui::GetStyle().FramePadding.x * 2.0f);
	if (VansEditorWidgets::PrimaryButton(u8"保存动画设置###Save Animation Setup")) SaveAnimationSetup(api);
	ImGui::SetItemTooltip(u8"保存场景、IK 所属 Animator 和目标 Rig。");
	VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"重载 Animator").x + ImGui::GetStyle().FramePadding.x * 2.0f);
	if (ImGui::Button(u8"重载 Animator###Reload Animator Working Copy") && LoadAnimatorDocument(api)) ApplyAnimatorWorkingCopy(api,false);
	VansEditorWidgets::StatusLabel(dirty ? u8"Rig 有未保存修改" : u8"Rig 无未保存修改",
		dirty ? VansEditorColor::Warning : VansEditorColor::Success);
}

}
