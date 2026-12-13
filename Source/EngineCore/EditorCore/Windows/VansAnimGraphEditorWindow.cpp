#include "../VansEditorShellCommandController.h"
#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "../VansEditorConfiguration.h"
#include "VansAnimGraphEditorWindow.h"
#include "VansAnimationClipEventsPanel.h"
#include "../../EngineAPILayer/Public/IAnimationEditorAPI.h"
#include "../../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../../AuthoringCore/VansAssetDocumentEditService.h"
#include "../../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../VansEditorAssetSaveService.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../Util/VansLog.h"
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_set>

namespace VansGraphics
{
	using AnimatorAssetData = Vans::EditorAPI::AnimatorDocumentDTO;
	using AnimatorGraphAsset = Vans::EditorAPI::AnimatorGraphDTO;
	using AnimatorParameter = Vans::EditorAPI::AnimatorParameterDTO;
	using AnimatorClipRef = Vans::EditorAPI::AnimatorClipRefDTO;
	using AnimatorState = Vans::EditorAPI::AnimatorStateDTO;
	using AnimatorTransition = Vans::EditorAPI::AnimatorTransitionDTO;
	using TransitionCondition = Vans::EditorAPI::TransitionConditionDTO;
	using AnimatorParamType = Vans::EditorAPI::AnimatorParamType;
	using VansAnimGraph = Vans::EditorAPI::AnimationGraphDTO;
	using VansAnimGraphNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphClipNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphBlendNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphBlend1DNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphBlendSpace2DNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphIfConditionNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphSwitchNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphAdditiveBlendNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphSpeedScaleNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphStateMachineNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphMotionMatchingNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphSlotNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphGoalNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphAimConstraintNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphGroundingNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphLimbIKNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphChainIKNode = Vans::EditorAPI::AnimationNodeDTO;
	using AnimGraphPin = Vans::EditorAPI::AnimGraphPinDTO;
	using AnimGraphPinKind = Vans::EditorAPI::AnimGraphPinKind;
	using CompareOp = Vans::EditorAPI::CompareOp;
	using AnimatorConditionSource = Vans::EditorAPI::AnimatorConditionSource;
	using VansAnimationLayerDefinition = Vans::EditorAPI::AnimationLayerDTO;
	using VansAnimationGraphSetDefinition = Vans::EditorAPI::AnimationGraphSetDTO;
	using VansAnimationGraphBindingDefinition = Vans::EditorAPI::AnimationGraphBindingDTO;
	using VansAnimationSlotDefinition = Vans::EditorAPI::AnimationSlotDTO;
	using VansAnimationLayerKind = Vans::EditorAPI::VansAnimationLayerKind;
	using VansLayerBlendMode = Vans::EditorAPI::VansLayerBlendMode;
	using VansRotationBlendSpace = Vans::EditorAPI::VansRotationBlendSpace;
	using VansAdditiveReferenceMode = Vans::EditorAPI::VansAdditiveReferenceMode;
	using VansLayerRootMotionMode = Vans::EditorAPI::VansLayerRootMotionMode;
	using VansLayerCurveMode = Vans::EditorAPI::VansLayerCurveMode;
	using VansLayerEventMode = Vans::EditorAPI::VansLayerEventMode;
	using VansLayerNodeTrackMode = Vans::EditorAPI::VansLayerNodeTrackMode;
	using VansLayerSyncMode = Vans::EditorAPI::VansLayerSyncMode;
	using VansLayerActivationCurve = Vans::EditorAPI::VansLayerActivationCurve;
	using VansSlotConcurrency = Vans::EditorAPI::VansSlotConcurrency;
	using AnimationGoalSource = Vans::EditorAPI::AnimationGoalSource;
	using AnimationGoalDefinition = Vans::EditorAPI::AnimationGoalDefinitionDTO;
	using AnimationPlantPivot = Vans::EditorAPI::AnimationPlantPivot;
	using AnimationLimbTipRotationMode = Vans::EditorAPI::AnimationLimbTipRotationMode;
}

using namespace VansGraphics;
namespace ne = ax::NodeEditor;
namespace
{
	class ScopedNodeEditorContext final
	{
	public:
		explicit ScopedNodeEditorContext(ne::EditorContext* context) : m_Previous(ne::GetCurrentEditor())
		{ ne::SetCurrentEditor(context); }
		~ScopedNodeEditorContext() { ne::SetCurrentEditor(m_Previous); }
	private:
		ne::EditorContext* m_Previous;
	};

	struct DecodedAnimGraphPin
	{
		int nodeId = -1;
		int pinIndex = -1;
		bool output = false;
	};

	bool DecodeAnimGraphPin(ne::PinId id, DecodedAnimGraphPin& decoded)
	{
		const int raw = static_cast<int>(id.Get());
		if (raw <= 0)
			return false;
		decoded.nodeId = raw / 1000;
		const int local = raw % 1000;
		if (decoded.nodeId <= 0 || local <= 0)
			return false;
		decoded.output = local > 500;
		decoded.pinIndex = decoded.output ? local - 501 : local - 1;
		return decoded.pinIndex >= 0;
	}

	bool EditStringProperty(const char* label, std::string& value)
	{
		char buffer[256]{};
		strncpy(buffer, value.c_str(), sizeof(buffer) - 1);
		if (!VansEditorWidgets::PropertyRow(label, [&] { return ImGui::InputText(label, buffer, sizeof(buffer)); }))
			return false;
		value = buffer;
		return true;
	}
}
namespace VansGraphics
{
	struct AnimGraphEditState
	{
		std::string name;
		std::vector<AnimatorParameter> parameters;
		std::vector<AnimatorClipRef> clipRefs;
		std::string selectedLayerId;
		std::string selectedGraphSetId;
		std::string selectedSlotId;
		bool isDirty = false;
		bool needsInitialLayout = false;
		int selectedNodeId = -1;
		int selectedLinkId = -1;
	};
}
// ============================================================================
// ============================================================================
VansAnimGraphEditorWindow::VansAnimGraphEditorWindow()
	: m_EditState(std::make_unique<AnimGraphEditState>())
{
}
VansAnimGraphEditorWindow::~VansAnimGraphEditorWindow()
{
	if (m_NodeEditorCtx)
	{
		ne::DestroyEditor(m_NodeEditorCtx);
		m_NodeEditorCtx = nullptr;
	}
}
// ============================================================================
//  Open / Close
// ============================================================================
void VansAnimGraphEditorWindow::Open(const std::string& animatorFilePath)
{
	if (m_IsOpen && (m_EditState->isDirty || (m_Document && m_Document->IsDirty())))
	{
		m_LastError = "Save or discard the current Animator before opening another asset";
		VANS_LOG_WARN("[AnimGraphEditor] " << m_LastError);
		return;
	}
	CloseImmediately();
	m_AnimatorFilePath = animatorFilePath;
	m_Document = Vans::VansAssetDocumentRegistry::Get().GetOrOpen(m_AnimatorFilePath);
	if (!m_Document || !m_Document->sourceDocument.IsLoaded())
	{
		m_LastError = m_Document ? m_Document->lastError : "Failed to open asset document";
		VANS_LOG_ERROR("[AnimGraphEditor] " << m_LastError);
		m_AssetData.reset();
		m_Document.reset();
		return;
	}
	m_AssetData.reset();
	m_TargetGraph = nullptr;
	m_NodeCanvasPositions.clear();
	m_ActiveGraphId.clear();
	m_NeedsDecode = true;
	m_EditState->name.clear();
	m_EditState->parameters.clear();
	m_EditState->clipRefs.clear();
	m_EditState->selectedLayerId.clear();
	m_EditState->selectedGraphSetId.clear();
	m_EditState->selectedSlotId.clear();
	m_EditState->selectedNodeId = -1;
	m_EditState->selectedLinkId = -1;
	m_SelectedStateIndex = -1;
	m_SelectedTransitionIndex = -1;
	m_SelectedConditionIndex = -1;
	m_EditState->isDirty = false;
	m_EditState->needsInitialLayout = true;
	m_IsOpen = true;
	m_CloseRequested = false;
	if (m_NodeEditorCtx)
		ne::DestroyEditor(m_NodeEditorCtx);
	ne::Config config;
	config.SettingsFile          = nullptr;
	config.NavigateButtonIndex   = 2;
	config.ContextMenuButtonIndex = 1;       // 鍙抽敭鑿滃崟
	m_NodeEditorCtx = ne::CreateEditor(&config);
	m_NavigationStack.clear();
}
void VansAnimGraphEditorWindow::Close()
{
	if (m_NodeEditorCtx)
	{
		ScopedNodeEditorContext context(m_NodeEditorCtx);
		ReadNodePositions();
	}
	if (m_EditState->isDirty || (m_Document && m_Document->IsDirty()))
	{
		m_CloseRequested = true;
		m_IsOpen = true;
		return;
	}
	CloseImmediately();
}

void VansAnimGraphEditorWindow::CloseImmediately()
{
	m_InspectorRequest = InspectorSection::None;
	m_DocumentFocus = DocumentSection::None;
	m_NodeCanvasPositions.clear();
	if (m_NodeEditorCtx)
	{
		ne::DestroyEditor(m_NodeEditorCtx);
		m_NodeEditorCtx = nullptr;
	}
	m_TargetGraph = nullptr;
	m_ActiveGraphId.clear();
	m_AssetData.reset();
	m_Document.reset();
	m_DocumentStateId = 0;
	m_AnimationAPI = nullptr;
	m_AssetAPI = nullptr;
	m_AnimatorFilePath.clear();
	m_NavigationStack.clear();
	m_CloseRequested = false;
	m_NeedsDecode = false;
	m_IsOpen = false;
}
// ============================================================================
// ============================================================================
void VansAnimGraphEditorWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (!m_IsOpen) return;
	m_AnimationAPI = &editorAPI;
	m_AssetAPI = &editorAPI;
	if (m_NeedsDecode)
	{
		if (!ReloadWorkingCopyFromDocument())
		{
			VANS_LOG_ERROR("[AnimGraphEditor] " << m_LastError);
			CloseImmediately();
			return;
		}
		m_NeedsDecode = false;
	}
	if (!m_AssetData || !m_TargetGraph || !m_Document)
	{
		CloseImmediately();
		return;
	}
	VansEditorWidgets::PrepareDocumentWindow();
	char title[256];
	const bool documentDirty = m_Document && m_Document->IsDirty();
	snprintf(title, sizeof(title), u8"动画图 - %s%s###AnimGraphEditor",
	         m_EditState->name.c_str(),
	         (m_EditState->isDirty || documentDirty) ? " *" : "");
	const bool windowVisible = ImGui::Begin(title, &m_IsOpen, ImGuiWindowFlags_MenuBar);
	if (!m_IsOpen)
	{
		m_IsOpen = true;
		Close();
		if (!m_IsOpen)
		{
			ImGui::End();
			return;
		}
	}
	if (!m_EditState->isDirty
		&& m_DocumentStateId != m_Document->sourceDocument.CurrentStateId())
		ReloadWorkingCopyFromDocument();
	// ============================================================================
	// ?????????????????????
	if (m_CloseRequested)
		ImGui::OpenPopup("UnsavedChanges");
	bool closeAfterPopup = false;
	VansEditorWidgets::PrepareCompactPopup(true);
	if (ImGui::BeginPopupModal("UnsavedChanges", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		VansEditorWidgets::PanelHeader(u8"未保存的修改", VansEditorIcon::Document);
		ImGui::TextWrapped(u8"当前动画图有未保存的修改。是否保存后关闭？");
		ImGui::Separator();
		if (VansEditorWidgets::HistoryButton("Save", u8"保存并关闭") && Save(editorAPI))
		{
			ImGui::CloseCurrentPopup();
			closeAfterPopup = true;
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"放弃并关闭").x + ImGui::GetStyle().FramePadding.x * 2);
		if (VansEditorWidgets::HistoryButton("Discard", u8"放弃并关闭"))
		{
			if (!m_Document || HasDocumentConflict() ||
				Vans::VansAssetDocumentEditService::RevertToSaved(m_Document->sourceDocument))
			{
				ImGui::CloseCurrentPopup();
				closeAfterPopup = true;
			}
			else
				m_LastError = "Unable to discard Animator document edits";
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize(u8"取消").x + ImGui::GetStyle().FramePadding.x * 2);
		if (VansEditorWidgets::HistoryButton("Cancel", u8"取消")) { m_CloseRequested = false; ImGui::CloseCurrentPopup(); }
		if (!m_LastError.empty()) ImGui::TextWrapped("%s", m_LastError.c_str());
		ImGui::EndPopup();
	}
	if (closeAfterPopup)
	{
		CloseImmediately();
		ImGui::End();
		return;
	}
	if (!windowVisible)
	{
		ImGui::End();
		return;
	}
	DrawMenuBar(editorAPI);
	if (!m_IsOpen)
	{
		ImGui::End();
		return;
	}
	const bool conflict = HasDocumentConflict();
	if (conflict)
	{
		ImGui::TextWrapped("The shared Animator changed. This draft has been kept.");
		if (ImGui::Button("Discard Draft and Reload")) ReloadWorkingCopyFromDocument();
	}
	ImGui::BeginDisabled(conflict);
	DrawNavigationBar();
	const float workspaceWidth = ImGui::GetContentRegionAvail().x;
	const float leftPanelWidth = workspaceWidth * VansEditorTheme::Metrics().graphLayout.leftRatio;
	const float propertiesWidth = workspaceWidth * VansEditorTheme::Metrics().graphLayout.rightRatio;
	const float canvasWidth = std::max(1.0f, workspaceWidth-leftPanelWidth-propertiesWidth-ImGui::GetStyle().ItemSpacing.x*2.0f);
	ImGui::BeginChild("LeftPanel", ImVec2(leftPanelWidth, -ImGui::GetFrameHeightWithSpacing()),
	                   ImGuiChildFlags_None);
	const VansEditorWidgets::VansPanelIdentity propertiesIdentity;
	DrawLeftPanel();
	ImGui::EndChild();
	ImGui::SameLine();
	// Animation Graph Editor只负责Animator资产的图编辑。场景动画预览由
	// Animation/Scene Animation Preview独立窗口持有，避免编辑文档与场景
	// 临时状态共享生命周期。
	ImGui::BeginChild("AnimationWorkspace", ImVec2(canvasWidth, -ImGui::GetFrameHeightWithSpacing()));
	ImGui::BeginChild("GraphCanvas", ImVec2(0, 0));
	DrawGraphCanvas();
	ImGui::EndChild();
	ImGui::EndChild();
	ImGui::SameLine();
	ImGui::BeginChild("NodeProperties", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), true);
	// 重排节点属性但保留原 LeftPanel 的控件 ID 和折叠 storage。
	{
		VansEditorWidgets::VansPanelIdentityScope identity(propertiesIdentity);
		DrawInspectorPanel();
	}
	ImGui::EndChild();
	ImGui::EndDisabled();
	DrawStatusBar();
	if (m_EditState->isDirty && !HasDocumentConflict() && !ImGui::IsAnyItemActive())
		CommitWorkingCopyToDocument();
	if (static_cast<Vans::EditorAPI::IPlayModeEditorAPI&>(editorAPI).GetPlayState() ==
		Vans::EditorAPI::EnginePlayState::Edit)
	{
		const auto commands = VansEditorShellCommandController::PollAuthoringShortcuts(ImGuiInputFlags_RouteFocused);
		if (commands.save) Save(editorAPI);
		else if (commands.undo) Undo();
		else if (commands.redo) Redo();
	}
	if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
		IsRootGraphView() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F))
		FitGraphView(false);
	ImGui::End();
}
// ============================================================================
// DrawGraphCanvas - imgui-node-editor 即时模式渲染
// ============================================================================
void VansAnimGraphEditorWindow::DrawGraphCanvas()
{
	if (!IsRootGraphView())
	{
		DrawSubgraphPreviewCanvas();
		return;
	}
	ScopedNodeEditorContext context(m_NodeEditorCtx);
	// 专业画布的边界有业务意义；几何仍消费公共主题，不沿用库内默认圆角。
	auto& nodeStyle = ne::GetStyle();
	const float scale = VansEditorTheme::ContentScale();
	const float padding = ImGui::GetStyle().FramePadding.x;
	nodeStyle.NodePadding = ImVec4(padding, padding, padding, padding);
	nodeStyle.NodeBorderWidth = scale;
	nodeStyle.HoveredNodeBorderWidth = scale;
	nodeStyle.SelectedNodeBorderWidth = 2.0f * scale;
	nodeStyle.LinkStrength = 80.0f * scale;
	nodeStyle.NodeRounding = ImGui::GetStyle().FrameRounding;
	nodeStyle.GroupRounding = ImGui::GetStyle().FrameRounding;
	nodeStyle.PinRounding = ImGui::GetStyle().FrameRounding;
	nodeStyle.Colors[ne::StyleColor_Bg] = VansEditorTheme::Color(VansEditorColor::Surface3);
	nodeStyle.Colors[ne::StyleColor_Grid] = VansEditorTheme::Color(VansEditorColor::Surface1);
	nodeStyle.Colors[ne::StyleColor_NodeBg] = VansEditorTheme::Color(VansEditorColor::Surface1);
	nodeStyle.Colors[ne::StyleColor_NodeBorder] = VansEditorTheme::Color(VansEditorColor::ControlBorder);
	nodeStyle.Colors[ne::StyleColor_HovNodeBorder] = VansEditorTheme::Color(VansEditorColor::Secondary);
	nodeStyle.Colors[ne::StyleColor_SelNodeBorder] = VansEditorTheme::Color(VansEditorColor::Warning);
	nodeStyle.Colors[ne::StyleColor_HovLinkBorder] = VansEditorTheme::Color(VansEditorColor::Secondary);
	nodeStyle.Colors[ne::StyleColor_SelLinkBorder] = VansEditorTheme::Color(VansEditorColor::Warning);
	nodeStyle.Colors[ne::StyleColor_GroupBg] = VansEditorTheme::Color(VansEditorColor::Surface1);
	nodeStyle.Colors[ne::StyleColor_GroupBorder] = VansEditorTheme::Color(VansEditorColor::ControlBorder);
	ne::Begin("AnimGraphCanvas");
	const bool fitInitialLayout = m_EditState->needsInitialLayout;
	if (fitInitialLayout)
	{
		ApplyNodePositions();
		m_EditState->needsInitialLayout = false;
	}
	else if (std::fabs(m_NodeLayoutScale - scale) > 0.001f)
	{
		// 作者坐标是逻辑单位；DPI 改变只重投影，先按旧比例读取已有拖动。
		ReadNodePositions();
		ApplyNodePositions();
	}
	DrawGraphEditorCanvas();
	ne::End();
	// End 已完成本帧拖动；在普通作者事务提交前回读，保证撤销与保存可见。
	ReadNodePositions();
	// 此时所有节点已有实际边界；提前取景只看到位置，可能裁掉最右侧节点。
	if (fitInitialLayout) ne::NavigateToContent(0.0f);
	// 节点库在 End 中处理本帧选择；Begin 会更新上一帧快照，提前读取会漏掉单击。
	SyncSelection();
}
// ============================================================================
//  宸︿晶闈㈡澘
// ============================================================================
void VansAnimGraphEditorWindow::DrawLeftPanel()
{
	VansEditorWidgets::PanelHeader(u8"图表 / Animator", VansEditorIcon::Node);
	// TabBar 本身也压入 ID；各页继续沿用重排前 LeftPanel 的字段身份。
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	if (ImGui::BeginTabBar("##animator-sections"))
	{
		if (ImGui::BeginTabItem(u8"图表###structure", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			VansEditorWidgets::VansScrollableBody body("##animator-structure", 0);
			DrawAnimatorOutline();
			body.Close();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem(u8"参数###parameters", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			VansEditorWidgets::VansScrollableBody body("##animator-parameters", 0);
			DrawParametersPanel();
			body.Close();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem(u8"动画资源###clips", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			VansEditorWidgets::VansScrollableBody body("##animator-clips", 0);
			DrawClipsPanel();
			body.Close();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
}
void VansAnimGraphEditorWindow::ActivateGraph(const std::string& graphId)
{
	if (m_NodeEditorCtx)
	{
		ScopedNodeEditorContext context(m_NodeEditorCtx);
		ReadNodePositions();
		// 图切换已经清空工作副本选择；节点库也需同步，才能再次单击同一节点。
		ne::ClearSelection();
	}
	m_ActiveGraphId = graphId;
	m_TargetGraph = m_AssetData->FindGraph(graphId);
	m_EditState->selectedNodeId = -1;
	m_EditState->selectedLinkId = -1;
	m_EditState->needsInitialLayout = true;
	m_NavigationStack.clear();
}
void VansAnimGraphEditorWindow::DrawAnimatorOutline()
{
	if (!m_AssetData) return;
	auto findBinding = [&](VansAnimationGraphSetDefinition& graphSet,
		const std::string& layerId) -> VansAnimationGraphBindingDefinition*
	{
		for (auto& binding : graphSet.bindings)
			if (binding.layerId == layerId) return &binding;
		return nullptr;
	};
	if (m_EditState->selectedGraphSetId.empty())
		m_EditState->selectedGraphSetId = m_AssetData->defaultGraphSetId;
	auto selectedGraphSet = [&]()
	{
		return std::find_if(m_AssetData->graphSets.begin(), m_AssetData->graphSets.end(),
			[&](const VansAnimationGraphSetDefinition& graphSet)
			{ return graphSet.id == m_EditState->selectedGraphSetId; });
	};
	if (selectedGraphSet() == m_AssetData->graphSets.end() && !m_AssetData->graphSets.empty())
		m_EditState->selectedGraphSetId = m_AssetData->graphSets.front().id;

	VansEditorWidgets::ObjectHeading(m_EditState->name.c_str(), u8"选择图表、Layer 或 Slot 查看配置");
	if (VansEditorWidgets::SectionHeader(u8"图表集 / Graph Sets", ImGuiTreeNodeFlags_DefaultOpen))
	{
		for (std::size_t index = 0; index < m_AssetData->graphSets.size(); ++index)
		{
			auto& graphSet = m_AssetData->graphSets[index];
			ImGui::PushID(static_cast<int>(index) + 3000);
			const std::string label = (graphSet.id == m_AssetData->defaultGraphSetId ? "[Default] " : "")
				+ graphSet.name;
			if (VansEditorWidgets::IconSelectable(label.c_str(), label.c_str(), VansEditorIcon::Folder, graphSet.id == m_EditState->selectedGraphSetId))
			{
				m_EditState->selectedGraphSetId = graphSet.id;
				m_DocumentFocus = DocumentSection::GraphSet;
				m_InspectorRequest = InspectorSection::Document;
				if (auto* binding = findBinding(graphSet, m_EditState->selectedLayerId);
					binding && binding->enabled) ActivateGraph(binding->graphId);
			}
			ImGui::PopID();
		}
	}
	if (VansEditorWidgets::SectionHeader(u8"图层 / Layers", ImGuiTreeNodeFlags_DefaultOpen))
	{
		for (std::size_t index = 0; index < m_AssetData->layers.size(); ++index)
		{
			VansAnimationLayerDefinition& layer = m_AssetData->layers[index];
			ImGui::PushID(static_cast<int>(index) + 4000);
			const bool selected = layer.id == m_EditState->selectedLayerId;
			const std::string label = (layer.kind == VansAnimationLayerKind::Base ? "[Base] " : "[Overlay] ") + layer.name;
			if (VansEditorWidgets::IconSelectable(label.c_str(), label.c_str(), VansEditorIcon::Node, selected))
			{
				m_EditState->selectedLayerId = layer.id;
				m_DocumentFocus = DocumentSection::Layer;
				m_InspectorRequest = InspectorSection::Document;
				if (auto graphSet = selectedGraphSet(); graphSet != m_AssetData->graphSets.end())
					if (auto* binding = findBinding(*graphSet, layer.id); binding && binding->enabled)
						ActivateGraph(binding->graphId);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Mask: %s", layer.maskPathHint.c_str());
			ImGui::PopID();
		}

	}
	if (VansEditorWidgets::SectionHeader(u8"插槽 / Slots", ImGuiTreeNodeFlags_DefaultOpen))
	{
		for (std::size_t index = 0; index < m_AssetData->slots.size(); ++index)
		{
			VansAnimationSlotDefinition& slot = m_AssetData->slots[index];
			ImGui::PushID(static_cast<int>(index) + 6000);
			if (VansEditorWidgets::IconSelectable(slot.name.c_str(), slot.name.c_str(), VansEditorIcon::Socket, slot.id == m_EditState->selectedSlotId))
			{
				m_EditState->selectedSlotId = slot.id;
				m_DocumentFocus = DocumentSection::Slot;
				m_InspectorRequest = InspectorSection::Document;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("ID: %s\nLayer: %s", slot.id.c_str(), slot.layerId.c_str());
			ImGui::PopID();
		}

	}
	if (VansEditorWidgets::SectionHeader(u8"合成 / Composition", ImGuiTreeNodeFlags_DefaultOpen))
	{
		AnimatorGraphAsset* targetPostProcess = nullptr;
		for (AnimatorGraphAsset& graph : m_AssetData->graphs)
		{
			if (graph.role == AnimatorGraphAsset::Role::TargetPostProcess)
			{
				targetPostProcess = &graph;
				break;
			}
		}
		if (targetPostProcess)
		{
			const bool selected = targetPostProcess->id == m_ActiveGraphId;
			if (VansEditorWidgets::IconSelectable(("[Target Post Process] " + targetPostProcess->name).c_str(), targetPostProcess->name.c_str(), VansEditorIcon::Node, selected))
			{
				m_EditState->selectedLayerId.clear();
				m_DocumentFocus = DocumentSection::Composition;
				m_InspectorRequest = InspectorSection::Document;
				ActivateGraph(targetPostProcess->id);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Runs after Layer composition and after Retarget on the target skeleton");
		}
		AnimatorGraphAsset* finalComposition = nullptr;
		for (AnimatorGraphAsset& graph : m_AssetData->graphs)
		{
			if (graph.role == AnimatorGraphAsset::Role::FinalComposition)
			{
				finalComposition = &graph;
				break;
			}
		}
		if (finalComposition)
		{
			const bool selected = finalComposition->id == m_ActiveGraphId;
			if (VansEditorWidgets::IconSelectable(("[Final Composition] " + finalComposition->name).c_str(), finalComposition->name.c_str(), VansEditorIcon::Node, selected))
			{
				m_EditState->selectedLayerId.clear();
				m_DocumentFocus = DocumentSection::Composition;
				m_InspectorRequest = InspectorSection::Document;
				ActivateGraph(finalComposition->id);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Blends the composed target pose with authored playback branches");
		}
	}
}
void VansAnimGraphEditorWindow::DrawInspectorPanel()
{
	VansEditorWidgets::PanelHeader(u8"属性 / Properties", VansEditorIcon::Settings);
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	if (ImGui::BeginTabBar("##animator-inspector"))
	{
		const auto requested = m_InspectorRequest;
		if (ImGui::BeginTabItem(u8"节点###node-properties", nullptr, ImGuiTabItemFlags_NoPushId |
			(requested == InspectorSection::Node ? ImGuiTabItemFlags_SetSelected : 0)))
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			VansEditorWidgets::VansScrollableBody body("##animator-node-properties", 0);
			DrawPropertiesPanel();
			body.Close();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem(u8"文档###document-properties", nullptr, ImGuiTabItemFlags_NoPushId |
			(requested == InspectorSection::Document ? ImGuiTabItemFlags_SetSelected : 0)))
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			VansEditorWidgets::VansScrollableBody body("##animator-document-properties", 0);
			DrawAnimatorStructure();
			body.Close();
			ImGui::EndTabItem();
		}
		m_InspectorRequest = InspectorSection::None;
		ImGui::EndTabBar();
	}
}
void VansAnimGraphEditorWindow::DrawAnimatorStructure()
{
	if (!m_AssetData) return;
	if (EditStringProperty("Name", m_EditState->name))
		m_EditState->isDirty = true;
	if(m_AssetData && ImGui::Checkbox("Restore Import Root Pose",&m_AssetData->normalizeRootPose))
		m_EditState->isDirty=true;
	if(m_AssetData && ImGui::Checkbox("External Pose Target Allows Graph Sets",&m_AssetData->externalPoseTargetAllowsGraphSets))m_EditState->isDirty=true;
	if (auto combo = VansEditorWidgets::VansPropertyCombo("External Pose Overlay Graph Set",m_AssetData->externalPoseLayerGraphSetId.empty()?"None":m_AssetData->externalPoseLayerGraphSetId.c_str()))
	{
		if(ImGui::Selectable("None",m_AssetData->externalPoseLayerGraphSetId.empty())){m_AssetData->externalPoseLayerGraphSetId.clear();m_EditState->isDirty=true;}
		for(const auto& set:m_AssetData->graphSets)if(ImGui::Selectable(set.name.c_str(),m_AssetData->externalPoseLayerGraphSetId==set.id))
		{m_AssetData->externalPoseLayerGraphSetId=set.id;m_EditState->isDirty=true;}
	}
	if(m_AssetData && ImGui::Checkbox("Compose After Procedural Solve",&m_AssetData->finalCompositionAfterProcedural))
		m_EditState->isDirty=true;
	if(m_AssetData && ImGui::Checkbox("Compose Before Retarget",&m_AssetData->composeBeforeRetarget))
		m_EditState->isDirty=true;
	ImGui::Spacing();
	DrawLayersPanel();
	ImGui::Spacing();
	DrawSlotsPanel();
}
void VansAnimGraphEditorWindow::DrawParametersPanel()
{
	VansEditorWidgets::PanelHeader(u8"参数 / Parameters", VansEditorIcon::Settings);
	const bool compact = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 15.0f;
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	if (ImGui::BeginTable("##animator-parameter-table", compact ? 2 : 4,
		ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn(u8"名称", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		if (!compact)
		{
			ImGui::TableSetupColumn(u8"类型", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.6f);
			ImGui::TableSetupColumn(u8"默认值", ImGuiTableColumnFlags_WidthStretch, 1.3f);
		}
		ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
		ImGui::TableHeadersRow();
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			for (int i = 0; i < (int)m_EditState->parameters.size(); ++i)
			{
				auto& param = m_EditState->parameters[i];
				ImGui::PushID(i);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				char nameBuf[128]{};
				strncpy(nameBuf, param.name.c_str(), sizeof(nameBuf)-1);
				ImGui::SetNextItemWidth(-1);
				if (ImGui::InputText("##name", nameBuf, sizeof(nameBuf)))
				{ param.name = nameBuf; m_EditState->isDirty = true; }
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", param.name.c_str());
				const char* typeNames[] = { "Float", "Bool", "Int", "Trigger", "Vec3", "Quat" };
				if (!compact) ImGui::TableSetColumnIndex(1);
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Secondary), "%s", typeNames[(int)param.type]);
				if (!compact) ImGui::TableSetColumnIndex(2);
				ImGui::SetNextItemWidth(-1);
				switch (param.type)
				{
				case AnimatorParamType::Float:
					if (ImGui::DragFloat("##val", &param.floatVal, 0.01f)) m_EditState->isDirty = true;
					break;
				case AnimatorParamType::Bool:
					if (ImGui::Checkbox("##val", &param.boolVal)) m_EditState->isDirty = true;
					break;
				case AnimatorParamType::Int:
					if (ImGui::InputInt("##val", &param.intVal)) m_EditState->isDirty = true;
					break;
				case AnimatorParamType::Trigger:
					ImGui::TextWrapped(u8"自动复位");
					break;
				case AnimatorParamType::Vector3:
					if (VansEditorWidgets::VectorProperty("##val", &param.vec3Val.x, 3, 0.01f)) m_EditState->isDirty = true;
					break;
				case AnimatorParamType::Quaternion:
				{
					float q[4] = { param.quatVal.x, param.quatVal.y, param.quatVal.z, param.quatVal.w };
					if (VansEditorWidgets::VectorProperty("##val", q, 4, 0.01f))
					{
						const float length = std::sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
						if (length > 1.0e-6f) param.quatVal = { q[0]/length, q[1]/length, q[2]/length, q[3]/length };
						else param.quatVal = {};
						m_EditState->isDirty = true;
					}
					break;
				}
				}
				ImGui::TableSetColumnIndex(compact ? 1 : 3);
				if (ImGui::SmallButton("X"))
				{
					m_EditState->parameters.erase(m_EditState->parameters.begin()+i);
					m_EditState->isDirty = true;
					--i;
				}
				ImGui::PopID();
			}
		}
		ImGui::EndTable();
	}
	if (VansEditorWidgets::HistoryButton("+ Add Parameter", u8"添加参数"))
		ImGui::OpenPopup("AddParamPopup");
	VansEditorWidgets::PrepareCompactPopup();
	if (ImGui::BeginPopup("AddParamPopup"))
	{
		static char newParamName[128] = "";
		static int newParamType = 0;
		VansEditorWidgets::PanelHeader(u8"添加参数", VansEditorIcon::Settings);
		VansEditorWidgets::PropertyRow(u8"名称 / Name", [&] { return ImGui::InputText("Name", newParamName, sizeof(newParamName)); });
		VansEditorWidgets::PropertyRow(u8"类型 / Type", [&] { return ImGui::Combo("Type", &newParamType, "Float\0Bool\0Int\0Trigger\0Vector3\0Quaternion\0"); });
		ImGui::Separator();
		if (VansEditorWidgets::HistoryButton("Add", u8"添加") && strlen(newParamName) > 0)
		{
			AnimatorParameter p;
			p.name = newParamName;
			p.type = (AnimatorParamType)newParamType;
			m_EditState->parameters.push_back(p);
			m_EditState->isDirty = true;
			newParamName[0] = '\0';
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}
void VansAnimGraphEditorWindow::DrawClipsPanel()
{
	VansEditorWidgets::PanelHeader(u8"动画资源 / Clips", VansEditorIcon::Timeline);
	const VansEditorWidgets::VansPanelIdentity originalIdentity;
	if (ImGui::BeginTable("##animator-clip-table", 3,
		ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn(u8"动画资源", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn(u8"事件", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize()*4);
		ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
		ImGui::TableHeadersRow();
		{
			VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
			for (int i = 0; i < (int)m_EditState->clipRefs.size(); ++i)
			{
				auto& clip = m_EditState->clipRefs[i];
				ImGui::PushID(i + 1000);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				VansEditorWidgets::IconSelectable(clip.name.c_str(), clip.name.c_str(), VansEditorIcon::Timeline);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\nGUID: %s", clip.pathHint.c_str(), clip.assetGuid.c_str());
				ImGui::TableSetColumnIndex(1);
				if (VansEditorWidgets::HistoryButton("Events", u8"事件"))
				{
					if (Vans::EditorAPI::OpenAnimationClipEvents(clip.assetGuid, m_ClipEvents, m_LastError))
					{
						m_ClipEventsDirty = false;
						ImGui::OpenPopup("Clip Events");
					}
				}
				VansEditorWidgets::PrepareDialogWindow();
				if (ImGui::BeginPopupModal("Clip Events", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking))
				{
					const auto action = DrawAnimationClipEventsPanel(m_ClipEvents, m_ClipEventsDirty, clip.name.c_str(), m_LastError);
					if (action == VansAnimationClipEventsAction::Save)
					{
						if (Vans::EditorAPI::SaveAnimationClipEvents(m_ClipEvents, m_LastError)) m_ClipEventsDirty = false;
					}
					else if (action == VansAnimationClipEventsAction::Close) ImGui::CloseCurrentPopup();
					ImGui::EndPopup();
				}
				ImGui::TableSetColumnIndex(2);
				if (ImGui::SmallButton("X"))
				{
					m_EditState->clipRefs.erase(m_EditState->clipRefs.begin() + i);
					m_EditState->isDirty = true;
					--i;
				}
				ImGui::PopID();
			}
		}
		ImGui::EndTable();
	}
	if (VansEditorWidgets::HistoryButton("+ Add Clip", u8"添加动画资源"))
		ImGui::OpenPopup("AddClipPopup");
	VansEditorWidgets::PrepareCompactPopup();
	if (ImGui::BeginPopup("AddClipPopup"))
	{
		static char newClipName[128] = "";
		static char newClipPath[256] = "";
		VansEditorWidgets::PanelHeader(u8"添加动画资源 / Clip", VansEditorIcon::Timeline);
		VansEditorWidgets::PropertyRow(u8"名称 / Name", [&] { return ImGui::InputText("Name", newClipName, sizeof(newClipName)); });
		VansEditorWidgets::PropertyRow(u8"资源路径 (.vclip)", [&] { return ImGui::InputText("Path (.vclip)", newClipPath, sizeof(newClipPath)); });
		ImGui::Separator();
		if (VansEditorWidgets::HistoryButton("Add", u8"添加") && strlen(newClipName) > 0 && strlen(newClipPath) > 0)
		{
			const auto asset = m_AssetAPI ? m_AssetAPI->ResolveAssetPath(newClipPath) : std::nullopt;
			if (!asset || asset->type != Vans::EditorAPI::AssetType::AnimationClip)
			{
				m_LastError = "Clip path must resolve to a registered Animation Clip asset";
			}
			else
			{
				AnimatorClipRef ref;
				ref.name = newClipName;
				ref.assetGuid = asset->guid;
				ref.pathHint = newClipPath;
				m_EditState->clipRefs.push_back(std::move(ref));
				m_EditState->isDirty = true;
				newClipName[0] = '\0';
				newClipPath[0] = '\0';
				m_LastError.clear();
				ImGui::CloseCurrentPopup();
			}
		}
		if (!m_LastError.empty()) ImGui::TextWrapped("%s", m_LastError.c_str());
		ImGui::EndPopup();
	}
}
// ============================================================================
// ============================================================================
// ============================================================================
void VansAnimGraphEditorWindow::DrawMenuBar(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (ImGui::BeginMenuBar())
	{
		if (VansEditorWidgets::BeginMenu("File", u8"文件"))
		{
			if (VansEditorWidgets::MenuItem("Save", u8"保存", "Ctrl+S", false, true, VansEditorIcon::Save))
				Save(editorAPI);
			ImGui::Separator();
			if (VansEditorWidgets::MenuItem("Close", u8"关闭", nullptr, false, true, VansEditorIcon::Document))
				Close();
			ImGui::EndMenu();
		}
		if (VansEditorWidgets::BeginMenu("View", u8"视图"))
		{
			if (!IsRootGraphView())
				ImGui::BeginDisabled();
			if (VansEditorWidgets::MenuItem("Fit All Nodes", u8"适配全部节点", nullptr, false, true, VansEditorIcon::Search))
				FitGraphView(false);
			if (VansEditorWidgets::MenuItem("Fit Selected", u8"适配选中节点", nullptr, false, true, VansEditorIcon::Move))
				FitGraphView(true);
			if (!IsRootGraphView())
				ImGui::EndDisabled();
			ImGui::EndMenu();
		}
		if (VansEditorWidgets::BeginMenu("Edit", u8"编辑"))
		{
			const bool canUndo = m_EditState->isDirty || (m_Document
				&& Vans::VansAssetDocumentEditService::CanUndo(m_Document->sourceDocument));
			const bool canRedo = m_Document
				&& Vans::VansAssetDocumentEditService::CanRedo(m_Document->sourceDocument);
			if (VansEditorWidgets::MenuItem("Undo", u8"撤销", "Ctrl+Z", false, canUndo, VansEditorIcon::Undo)) Undo();
			if (VansEditorWidgets::MenuItem("Redo", u8"重做", "Ctrl+Y", false, canRedo, VansEditorIcon::Redo)) Redo();
			ImGui::EndMenu();
		}
		ImGui::EndMenuBar();
	}
}
// ============================================================================
// ============================================================================
void VansAnimGraphEditorWindow::DrawStatusBar()
{
	ImGui::Spacing();
	if (m_EditState->isDirty || (m_Document && m_Document->IsDirty()))
		VansEditorWidgets::StatusLabel("Modified", VansEditorColor::Warning);
	else
		VansEditorWidgets::StatusLabel("Saved", VansEditorColor::Success);
	ImGui::SameLine(200);
	if (m_TargetGraph)
	{
		ImGui::Text("Nodes: %d  Links: %d",
		            (int)m_TargetGraph->GetNodes().size(),
		            (int)m_TargetGraph->GetLinks().size());
	}
	if (!m_LastError.empty())
	{
		ImGui::SameLine();
		ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "%s", m_LastError.c_str());
	}
}

void VansAnimGraphEditorWindow::DrawLayersPanel()
{
	ImGui::Text("Layers");
	VansEditorWidgets::TaskSpacing();
	if (!m_AssetData)
		return;
	auto makeUniqueId = [](const std::string& prefix, const auto& exists)
	{
		std::string id = prefix;
		int suffix = 2;
		while (exists(id))
			id = prefix + "-" + std::to_string(suffix++);
		return id;
	};
	auto findBinding = [&](VansAnimationGraphSetDefinition& graphSet,
		const std::string& layerId) -> VansAnimationGraphBindingDefinition*
	{
		for (auto& binding : graphSet.bindings)
			if (binding.layerId == layerId) return &binding;
		return nullptr;
	};
	auto editTransitionPolicy = [](const char* id, auto& transition)
	{
		bool changed = false;
		ImGui::PushID(id);
		changed |= VansEditorWidgets::PropertyRow("Duration", [&] { return ImGui::DragFloat("Duration", &transition.duration, 0.01f, 0.0f, 10.0f); });
		int curve = static_cast<int>(transition.curve);
		if (VansEditorWidgets::PropertyRow("Curve", [&] { return ImGui::Combo("Curve", &curve, "Linear\0Smooth Step\0"); }))
		{
			transition.curve = static_cast<Vans::EditorAPI::VansGraphSetBlendCurve>(curve);
			changed = true;
		}
		int phase = static_cast<int>(transition.phase);
		if (VansEditorWidgets::PropertyRow("Phase Handoff", [&] { return ImGui::Combo("Phase Handoff", &phase, "Restart\0Normalized Time\0Marker Sync\0"); }))
		{
			transition.phase = static_cast<Vans::EditorAPI::VansGraphSetPhasePolicy>(phase);
			changed = true;
		}
		int events = static_cast<int>(transition.events);
		if (VansEditorWidgets::PropertyRow("Transition Events", [&] { return ImGui::Combo("Transition Events", &events, "Dominant Source\0Weighted Both\0"); }))
		{
			transition.events = static_cast<Vans::EditorAPI::VansGraphSetEventPolicy>(events);
			changed = true;
		}
		int rootMotion = static_cast<int>(transition.rootMotion);
		if (VansEditorWidgets::PropertyRow("Transition Root Motion", [&] { return ImGui::Combo("Transition Root Motion", &rootMotion,
			"Blend\0Dominant Source\0Incoming Only\0"); }))
		{
			transition.rootMotion = static_cast<Vans::EditorAPI::VansGraphSetRootMotionPolicy>(rootMotion);
			changed = true;
		}
		int interruption = static_cast<int>(transition.interruption);
		if (VansEditorWidgets::PropertyRow("Interruption", [&] { return ImGui::Combo("Interruption", &interruption, "Queue Latest\0Reject\0Force\0"); }))
		{
			transition.interruption = static_cast<Vans::EditorAPI::VansGraphSetInterruptionPolicy>(interruption);
			changed = true;
		}
		changed |= ImGui::Checkbox("Require State Match", &transition.requireStateMatch);
		ImGui::PopID();
		return changed;
	};
	if (m_EditState->selectedGraphSetId.empty())
		m_EditState->selectedGraphSetId = m_AssetData->defaultGraphSetId;
	auto selectedGraphSet = [&]()
	{
		return std::find_if(m_AssetData->graphSets.begin(), m_AssetData->graphSets.end(),
			[&](const VansAnimationGraphSetDefinition& graphSet)
			{ return graphSet.id == m_EditState->selectedGraphSetId; });
	};
	if (selectedGraphSet() == m_AssetData->graphSets.end() && !m_AssetData->graphSets.empty())
		m_EditState->selectedGraphSetId = m_AssetData->graphSets.front().id;

	VansEditorWidgets::GroupHeader("Graph Sets");
	if (m_DocumentFocus == DocumentSection::GraphSet)
	{
		ImGui::SetScrollHereY(0);
		m_DocumentFocus = DocumentSection::None;
	}
	if (ImGui::SmallButton("+ Graph Set"))
	{
		VansAnimationGraphSetDefinition graphSet;
		graphSet.id = makeUniqueId("graph-set", [&](const std::string& id)
			{ return std::any_of(m_AssetData->graphSets.begin(), m_AssetData->graphSets.end(),
				[&](const auto& value) { return value.id == id; }); });
		graphSet.name = "Graph Set";
		if (auto source = selectedGraphSet(); source != m_AssetData->graphSets.end())
		{
			graphSet.bindings = source->bindings;
			graphSet.characterMotionGraphId = source->characterMotionGraphId;
		}
		else
			for (const auto& layer : m_AssetData->layers)
				graphSet.bindings.push_back({ layer.id, {}, false });
		m_EditState->selectedGraphSetId = graphSet.id;
		if (m_AssetData->graphSets.empty()) m_AssetData->defaultGraphSetId = graphSet.id;
		m_AssetData->graphSets.push_back(std::move(graphSet));
		m_EditState->isDirty = true;
	}
	auto activeSet = selectedGraphSet();
	if (activeSet != m_AssetData->graphSets.end())
	{
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Make Default").x + ImGui::GetStyle().FramePadding.x*2);
		if (ImGui::SmallButton("Make Default"))
		{
			m_AssetData->defaultGraphSetId = activeSet->id;
			m_EditState->isDirty = true;
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Delete Graph Set").x + ImGui::GetStyle().FramePadding.x*2);
		if (m_AssetData->graphSets.size() <= 1) ImGui::BeginDisabled();
		if (ImGui::SmallButton("Delete Graph Set"))
		{
			const std::string removedId = activeSet->id;
			if(m_AssetData->externalPoseLayerGraphSetId==removedId)m_AssetData->externalPoseLayerGraphSetId.clear();
			m_AssetData->graphSets.erase(activeSet);
			m_AssetData->graphSetTransitionRules.erase(
				std::remove_if(m_AssetData->graphSetTransitionRules.begin(),
					m_AssetData->graphSetTransitionRules.end(), [&](const auto& rule)
					{ return rule.fromGraphSetId == removedId || rule.toGraphSetId == removedId; }),
				m_AssetData->graphSetTransitionRules.end());
			if (m_AssetData->defaultGraphSetId == removedId)
				m_AssetData->defaultGraphSetId = m_AssetData->graphSets.front().id;
			m_EditState->selectedGraphSetId = m_AssetData->defaultGraphSetId;
			m_EditState->isDirty = true;
			return;
		}
		if (m_AssetData->graphSets.size() <= 1) ImGui::EndDisabled();
		if (EditStringProperty("Graph Set Name", activeSet->name)) m_EditState->isDirty = true;
		const auto* motionGraph=m_AssetData->FindGraph(activeSet->characterMotionGraphId);
		if (auto combo = VansEditorWidgets::VansPropertyCombo("Character Motion Graph",motionGraph?activeSet->characterMotionGraphId.c_str():"None"))
		{
			if (ImGui::Selectable("None",activeSet->characterMotionGraphId.empty()))
			{ activeSet->characterMotionGraphId.clear(); m_EditState->isDirty=true; }
			for (const auto& graph : m_AssetData->graphs)
			{
				if (graph.role!=AnimatorGraphAsset::Role::Pose) continue;
				if (ImGui::Selectable(graph.name.c_str(),activeSet->characterMotionGraphId==graph.id))
				{ activeSet->characterMotionGraphId=graph.id; ActivateGraph(graph.id); m_EditState->isDirty=true; }
			}
		}
		if (motionGraph && ImGui::SmallButton("Edit Character Motion Graph")) ActivateGraph(activeSet->characterMotionGraphId);
		VansEditorWidgets::GroupHeader("Default Transition");
		if (editTransitionPolicy("default", m_AssetData->defaultGraphSetTransition))
			m_EditState->isDirty = true;

		VansEditorWidgets::GroupHeader("Transition Rules");
		for (const auto& targetSet : m_AssetData->graphSets)
		{
			if (targetSet.id == activeSet->id)
				continue;
			const bool exists = std::any_of(
				m_AssetData->graphSetTransitionRules.begin(),
				m_AssetData->graphSetTransitionRules.end(),
				[&](const auto& rule)
				{ return rule.fromGraphSetId == activeSet->id && rule.toGraphSetId == targetSet.id; });
			if (exists)
				continue;
			ImGui::PushID(targetSet.id.c_str());
			const std::string label = "+ Rule -> " + targetSet.name;
			if (ImGui::SmallButton(label.c_str()))
			{
				Vans::EditorAPI::GraphSetTransitionRuleDTO rule;
				rule.fromGraphSetId = activeSet->id;
				rule.toGraphSetId = targetSet.id;
				rule.policy = m_AssetData->defaultGraphSetTransition;
				m_AssetData->graphSetTransitionRules.push_back(std::move(rule));
				m_EditState->isDirty = true;
			}
			ImGui::PopID();
		}
		for (std::size_t ruleIndex = 0;
			ruleIndex < m_AssetData->graphSetTransitionRules.size();)
		{
			auto& rule = m_AssetData->graphSetTransitionRules[ruleIndex];
			if (rule.fromGraphSetId != activeSet->id)
			{
				++ruleIndex;
				continue;
			}
			const auto target = std::find_if(m_AssetData->graphSets.begin(),
				m_AssetData->graphSets.end(), [&](const auto& graphSet)
				{ return graphSet.id == rule.toGraphSetId; });
			const std::string label = "To " + (target != m_AssetData->graphSets.end()
				? target->name : rule.toGraphSetId);
			ImGui::PushID(static_cast<int>(ruleIndex) + 5000);
			bool removed = false;
			if (ImGui::TreeNode(label.c_str()))
			{
				if (editTransitionPolicy("rule", rule.policy))
					m_EditState->isDirty = true;
				if (ImGui::SmallButton("Delete Rule"))
				{
					m_AssetData->graphSetTransitionRules.erase(
						m_AssetData->graphSetTransitionRules.begin() + ruleIndex);
					m_EditState->isDirty = true;
					removed = true;
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
			if (!removed)
				++ruleIndex;
		}
	}
	VansEditorWidgets::GroupHeader("Layer Stack");
	if (m_DocumentFocus == DocumentSection::Layer)
	{
		ImGui::SetScrollHereY(0);
		m_DocumentFocus = DocumentSection::None;
	}

	std::size_t selectedIndex = m_AssetData->layers.size();
	for (std::size_t index = 0; index < m_AssetData->layers.size(); ++index)
		if (m_AssetData->layers[index].id == m_EditState->selectedLayerId)
		{
			selectedIndex = index;
			break;
		}

	if (ImGui::SmallButton("+ Overlay"))
	{
		const std::string graphId = makeUniqueId("graph-overlay", [&](const std::string& id)
			{ return m_AssetData->FindGraph(id) != nullptr; });
		const std::string layerId = makeUniqueId("layer-overlay", [&](const std::string& id)
			{
				return std::any_of(m_AssetData->layers.begin(), m_AssetData->layers.end(),
					[&](const VansAnimationLayerDefinition& layer) { return layer.id == id; });
			});
		AnimatorGraphAsset graphAsset;
		graphAsset.id = graphId;
		graphAsset.name = "Overlay Graph";
		graphAsset.role = AnimatorGraphAsset::Role::Pose;
		graphAsset.graph = std::make_unique<VansAnimGraph>();
		auto clipNode = VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Clip);
		if (!m_EditState->clipRefs.empty())
			clipNode->m_ClipName = m_EditState->clipRefs.front().name;
		const int clipId = graphAsset.graph->AddNode(std::move(clipNode));
		const int outputId = graphAsset.graph->AddNode(VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Output));
		graphAsset.graph->GetNode(clipId)->m_EditorLayout.x = 40.0f;
		graphAsset.graph->GetNode(outputId)->m_EditorLayout.x = 360.0f;
		graphAsset.graph->AddLink(clipId, 0, outputId, 0);
		m_AssetData->graphs.push_back(std::move(graphAsset));
		VansAnimationLayerDefinition layer;
		layer.id = layerId;
		layer.name = "Overlay";
		layer.kind = VansAnimationLayerKind::Overlay;
		m_AssetData->layers.push_back(std::move(layer));
		for (auto& graphSet : m_AssetData->graphSets)
		{
			const bool enabled = graphSet.id == m_EditState->selectedGraphSetId;
			graphSet.bindings.push_back({ layerId, enabled ? graphId : std::string{}, enabled });
		}
		m_EditState->selectedLayerId = layerId;
		ActivateGraph(graphId);
		m_EditState->isDirty = true;
		selectedIndex = m_AssetData->layers.size() - 1;
	}
	if (selectedIndex < m_AssetData->layers.size())
	{
		VansAnimationLayerDefinition& selectedLayer = m_AssetData->layers[selectedIndex];
		const bool overlay = selectedLayer.kind == VansAnimationLayerKind::Overlay;
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Duplicate").x + ImGui::GetStyle().FramePadding.x*2);
		if (!overlay) ImGui::BeginDisabled();
		bool duplicatedLayer = false;
		if (ImGui::SmallButton("Duplicate"))
		{
			const std::string layerId = makeUniqueId(selectedLayer.id + "-copy", [&](const std::string& id)
			{
				return std::any_of(m_AssetData->layers.begin(), m_AssetData->layers.end(),
					[&](const VansAnimationLayerDefinition& layer) { return layer.id == id; });
			});
			struct PendingDuplicate
			{
				VansAnimationGraphBindingDefinition binding;
				std::optional<AnimatorGraphAsset> graph;
			};
			std::vector<PendingDuplicate> pending;
			pending.reserve(m_AssetData->graphSets.size());
			std::unordered_set<std::string> reservedGraphIds;
			std::string graphToActivate;
			for (const auto& graphSet : m_AssetData->graphSets)
			{
				PendingDuplicate duplicate;
				duplicate.binding = { layerId, {}, false };
				const VansAnimationGraphBindingDefinition sourceBinding = graphSet.bindings[selectedIndex];
				if (sourceBinding.enabled)
				{
					const VansAnimGraph* sourceGraph = m_AssetData->FindGraph(sourceBinding.graphId);
					auto graphCopy = sourceGraph ? VansAnimGraph::Clone(*sourceGraph) : nullptr;
					if (!graphCopy)
					{
						m_LastError = "Cannot duplicate Layer: one of its Graph Set bindings is invalid";
						return;
					}
					duplicate.binding.enabled = true;
					duplicate.binding.graphId = makeUniqueId(sourceBinding.graphId + "-copy", [&](const std::string& id)
						{ return m_AssetData->FindGraph(id) != nullptr || reservedGraphIds.count(id) != 0; });
					reservedGraphIds.insert(duplicate.binding.graphId);
					AnimatorGraphAsset graphAsset;
					graphAsset.id = duplicate.binding.graphId;
					graphAsset.name = selectedLayer.name + " Copy Graph";
					graphAsset.role = AnimatorGraphAsset::Role::Pose;
					graphAsset.graph = std::move(graphCopy);
					duplicate.graph = std::move(graphAsset);
					if (graphSet.id == m_EditState->selectedGraphSetId)
						graphToActivate = duplicate.binding.graphId;
				}
				pending.push_back(std::move(duplicate));
			}
			for (PendingDuplicate& duplicate : pending)
				if (duplicate.graph)
					m_AssetData->graphs.push_back(std::move(*duplicate.graph));
			for (std::size_t graphSetIndex = 0; graphSetIndex < m_AssetData->graphSets.size(); ++graphSetIndex)
				m_AssetData->graphSets[graphSetIndex].bindings.insert(
					m_AssetData->graphSets[graphSetIndex].bindings.begin() + selectedIndex + 1,
					std::move(pending[graphSetIndex].binding));
			VansAnimationLayerDefinition copy = selectedLayer;
			copy.id = layerId;
			copy.name += " Copy";
			m_AssetData->layers.insert(m_AssetData->layers.begin() + selectedIndex + 1, copy);
			m_EditState->selectedLayerId = layerId;
			if (!graphToActivate.empty()) ActivateGraph(graphToActivate);
			m_EditState->isDirty = true;
			selectedIndex += 1;
			duplicatedLayer = true;
		}
		if (duplicatedLayer)
		{
			if (!overlay) ImGui::EndDisabled();
			return;
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Delete").x + ImGui::GetStyle().FramePadding.x*2);
		if (ImGui::SmallButton("Delete"))
		{
			const std::string removedLayerId = selectedLayer.id;
			std::vector<std::string> removedGraphIds;
			for (auto& graphSet : m_AssetData->graphSets)
			{
				if (selectedIndex < graphSet.bindings.size())
				{
					if (graphSet.bindings[selectedIndex].enabled)
						removedGraphIds.push_back(graphSet.bindings[selectedIndex].graphId);
					graphSet.bindings.erase(graphSet.bindings.begin() + selectedIndex);
				}
			}
			m_AssetData->layers.erase(m_AssetData->layers.begin() + selectedIndex);
			m_AssetData->slots.erase(std::remove_if(m_AssetData->slots.begin(), m_AssetData->slots.end(),
				[&](const VansAnimationSlotDefinition& slot) { return slot.layerId == removedLayerId; }), m_AssetData->slots.end());
			for (VansAnimationLayerDefinition& layer : m_AssetData->layers)
			{
				if (layer.poseSourceLayerId == removedLayerId)
					layer.poseSourceLayerId.clear();
				if (layer.weightCurveSourceLayerId == removedLayerId)
					layer.weightCurveSourceLayerId.clear();
				if (layer.dynamicAdditiveBaseLayerId == removedLayerId)
					layer.dynamicAdditiveBaseLayerId.clear();
				if (layer.dynamicAdditiveReferenceLayerId == removedLayerId)
					layer.dynamicAdditiveReferenceLayerId.clear();
				if (layer.syncLeaderLayerId == removedLayerId)
				{
					layer.sync = VansLayerSyncMode::Independent;
					layer.syncLeaderLayerId.clear();
				}
			}
			m_AssetData->graphs.erase(std::remove_if(m_AssetData->graphs.begin(), m_AssetData->graphs.end(),
				[&](const AnimatorGraphAsset& graph)
				{
					if (std::find(removedGraphIds.begin(), removedGraphIds.end(), graph.id) == removedGraphIds.end())
						return false;
					return std::none_of(m_AssetData->graphSets.begin(), m_AssetData->graphSets.end(),
						[&](const VansAnimationGraphSetDefinition& graphSet)
						{
							if (graphSet.characterMotionGraphId==graph.id) return true;
							return std::any_of(graphSet.bindings.begin(), graphSet.bindings.end(),
								[&](const auto& binding) { return binding.enabled && binding.graphId == graph.id; });
						});
				}), m_AssetData->graphs.end());
			m_EditState->selectedLayerId = m_AssetData->layers.front().id;
			if (auto graphSet = selectedGraphSet(); graphSet != m_AssetData->graphSets.end())
				if (auto* binding = findBinding(*graphSet, m_EditState->selectedLayerId);
					binding && binding->enabled) ActivateGraph(binding->graphId);
			m_EditState->isDirty = true;
			selectedIndex = 0;
		}
		if (!overlay) ImGui::EndDisabled();

		if (selectedIndex < m_AssetData->layers.size())
		{
			VansAnimationLayerDefinition& layer = m_AssetData->layers[selectedIndex];
			const bool canMoveUp = selectedIndex > 1;
			const bool canMoveDown = selectedIndex > 0 && selectedIndex + 1 < m_AssetData->layers.size();
			bool reorderedLayer = false;
			if (!canMoveUp) ImGui::BeginDisabled();
			if (ImGui::SmallButton("Move Up"))
			{
				std::swap(m_AssetData->layers[selectedIndex], m_AssetData->layers[selectedIndex - 1]);
				for (auto& graphSet : m_AssetData->graphSets)
					std::swap(graphSet.bindings[selectedIndex], graphSet.bindings[selectedIndex - 1]);
				--selectedIndex;
				m_EditState->isDirty = true;
				reorderedLayer = true;
			}
			if (!canMoveUp) ImGui::EndDisabled();
			VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Move Down").x + ImGui::GetStyle().FramePadding.x*2);
			if (!canMoveDown) ImGui::BeginDisabled();
			if (ImGui::SmallButton("Move Down"))
			{
				std::swap(m_AssetData->layers[selectedIndex], m_AssetData->layers[selectedIndex + 1]);
				for (auto& graphSet : m_AssetData->graphSets)
					std::swap(graphSet.bindings[selectedIndex], graphSet.bindings[selectedIndex + 1]);
				++selectedIndex;
				m_EditState->isDirty = true;
				reorderedLayer = true;
			}
			if (!canMoveDown) ImGui::EndDisabled();
			if (reorderedLayer)
				return;

			VansEditorWidgets::GroupHeader("Layer Inspector");
			if (EditStringProperty("Layer Name", layer.name)) m_EditState->isDirty = true;
			if (auto graphSet = selectedGraphSet(); graphSet != m_AssetData->graphSets.end())
			{
				VansAnimationGraphBindingDefinition* binding = findBinding(*graphSet, layer.id);
				if (binding)
				{
					VansEditorWidgets::GroupHeader("Graph Set Binding");
					if (layer.kind == VansAnimationLayerKind::Base) ImGui::BeginDisabled();
					bool enabled = binding->enabled;
					if (ImGui::Checkbox("Enabled In Graph Set", &enabled))
					{
						binding->enabled = enabled;
						if (!enabled)
							binding->graphId.clear();
						else if (binding->graphId.empty())
						{
							auto poseGraph = std::find_if(m_AssetData->graphs.begin(), m_AssetData->graphs.end(),
								[](const AnimatorGraphAsset& graph)
								{ return graph.role == AnimatorGraphAsset::Role::Pose; });
							if (poseGraph != m_AssetData->graphs.end()) binding->graphId = poseGraph->id;
						}
						m_EditState->isDirty = true;
					}
					if (layer.kind == VansAnimationLayerKind::Base) ImGui::EndDisabled();
					if (binding->enabled)
					{
						const AnimatorGraphAsset* selectedGraph = nullptr;
						for (const auto& graph : m_AssetData->graphs)
							if (graph.id == binding->graphId) { selectedGraph = &graph; break; }
						const char* preview = selectedGraph ? selectedGraph->name.c_str() : "(select Pose Graph)";
						if (auto combo = VansEditorWidgets::VansPropertyCombo("Pose Graph", preview))
						{
							for (const auto& graph : m_AssetData->graphs)
							{
								if (graph.role != AnimatorGraphAsset::Role::Pose) continue;
								if (ImGui::Selectable(graph.name.c_str(), graph.id == binding->graphId))
								{
									binding->graphId = graph.id;
									ActivateGraph(graph.id);
									m_EditState->isDirty = true;
								}
							}
						}
						if (ImGui::SmallButton("+ New Pose Graph"))
						{
							AnimatorGraphAsset graph;
							graph.id = makeUniqueId("graph-pose", [&](const std::string& id)
								{ return m_AssetData->FindGraph(id) != nullptr; });
							graph.name = "Pose Graph";
							graph.role = AnimatorGraphAsset::Role::Pose;
							graph.graph = std::make_unique<VansAnimGraph>();
							const int entry = graph.graph->AddNode(VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Entry));
							const int output = graph.graph->AddNode(VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Output));
							graph.graph->AddLink(entry, 0, output, 0);
							binding->graphId = graph.id;
							m_AssetData->graphs.push_back(std::move(graph));
							ActivateGraph(binding->graphId);
							m_EditState->isDirty = true;
						}
					}
				}
			}
			if (layer.kind == VansAnimationLayerKind::Overlay)
			{
				if (EditStringProperty("Mask Path", layer.maskPathHint)) m_EditState->isDirty = true;
				if (ImGui::SmallButton("Assign Mask From Path"))
				{
					const auto asset = m_AssetAPI ? m_AssetAPI->ResolveAssetPath(layer.maskPathHint) : std::nullopt;
					if (asset && asset->type == Vans::EditorAPI::AssetType::BoneMask)
					{
						layer.maskGuid = asset->guid;
						m_LastError.clear();
						m_EditState->isDirty = true;
					}
					else
						m_LastError = "Mask path must resolve to a registered Bone Mask asset";
				}
				ImGui::TextDisabled("Mask GUID: %s", layer.maskGuid.empty() ? "(required)" : layer.maskGuid.c_str());

				int blendMode = static_cast<int>(layer.blendMode);
				if (VansEditorWidgets::PropertyRow("Blend Mode", [&] { return ImGui::Combo("Blend Mode", &blendMode, "Override\0Additive\0"); })) { layer.blendMode = static_cast<VansLayerBlendMode>(blendMode); m_EditState->isDirty = true; }
				int rotationSpace = static_cast<int>(layer.rotationSpace);
				if (VansEditorWidgets::PropertyRow("Rotation Space", [&] { return ImGui::Combo("Rotation Space", &rotationSpace, "Local\0Mesh\0"); })) { layer.rotationSpace = static_cast<VansRotationBlendSpace>(rotationSpace); m_EditState->isDirty = true; }
				if (ImGui::Checkbox("Linear Rotation Blend", &layer.linearRotationBlend)) m_EditState->isDirty = true;
				if (layer.blendMode == VansLayerBlendMode::Additive)
				{
					int referenceMode = static_cast<int>(layer.additiveReference);
					if (VansEditorWidgets::PropertyRow("Reference", [&] { return ImGui::Combo("Reference", &referenceMode, "Bind Pose\0First Frame\0Clip Time\0Reference Clip\0"); })) { layer.additiveReference = static_cast<VansAdditiveReferenceMode>(referenceMode); m_EditState->isDirty = true; }
					if (layer.additiveReference == VansAdditiveReferenceMode::ReferenceClip && EditStringProperty("Reference Clip", layer.referenceClipName)) m_EditState->isDirty = true;
					if ((layer.additiveReference == VansAdditiveReferenceMode::ClipTime || layer.additiveReference == VansAdditiveReferenceMode::ReferenceClip)
						&& VansEditorWidgets::PropertyRow("Reference Time", [&] { return ImGui::DragFloat("Reference Time", &layer.referenceTime, 0.01f, 0.0f); })) m_EditState->isDirty = true;
				}
				if (ImGui::Checkbox("Weight Parameter", &layer.useWeightParameter)) m_EditState->isDirty = true;
				if (layer.useWeightParameter)
				{
					if (EditStringProperty("Weight Param", layer.weightParameter)) m_EditState->isDirty = true;
				}
				else if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &layer.fixedWeight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Weight Smoothing", [&] { return ImGui::DragFloat("Weight Smoothing", &layer.weightSmoothingTime, 0.01f, 0.0f); })) m_EditState->isDirty = true;
				if (EditStringProperty("Weight Curve", layer.weightCurve)) m_EditState->isDirty = true;
				if (!layer.weightCurve.empty()
					&& EditStringProperty("Weight Curve Source Layer", layer.weightCurveSourceLayerId)) m_EditState->isDirty = true;
				if (!layer.weightCurve.empty()
					&& VansEditorWidgets::PropertyRow("Curve Default", [&] { return ImGui::SliderFloat("Curve Default", &layer.weightCurveDefault, 0.0f, 1.0f); }))
					m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Activation Blend In", [&] { return ImGui::DragFloat("Activation Blend In", &layer.activationBlendInSeconds, 0.01f, 0.0f); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Activation Blend Out", [&] { return ImGui::DragFloat("Activation Blend Out", &layer.activationBlendOutSeconds, 0.01f, 0.0f); })) m_EditState->isDirty = true;
				int activationCurve = static_cast<int>(layer.activationCurve);
				if (VansEditorWidgets::PropertyRow("Activation Curve", [&] { return ImGui::Combo("Activation Curve", &activationCurve, "Linear\0Smooth Step\0"); }))
				{
					layer.activationCurve = static_cast<VansLayerActivationCurve>(activationCurve);
					m_EditState->isDirty = true;
				}
				if (ImGui::Checkbox("Restart On Activation", &layer.restartOnActivation)) m_EditState->isDirty = true;
				if (ImGui::Checkbox("Dynamic Additive", &layer.dynamicAdditive)) m_EditState->isDirty = true;
				if (layer.dynamicAdditive
					&& VansEditorWidgets::PropertyRow("Dynamic Additive Weight", [&] { return ImGui::SliderFloat("Dynamic Additive Weight", &layer.dynamicAdditiveWeight, 0.0f, 1.0f); }))
					m_EditState->isDirty = true;
				if (layer.dynamicAdditive)
				{
				if (EditStringProperty("Dynamic Base Layer", layer.dynamicAdditiveBaseLayerId)) m_EditState->isDirty = true;
				if (EditStringProperty("Dynamic Reference Layer", layer.dynamicAdditiveReferenceLayerId)) m_EditState->isDirty = true;
				if (EditStringProperty("Dynamic Weight Parameter", layer.dynamicAdditiveWeightParameter)) m_EditState->isDirty = true;
				int additiveSpace = static_cast<int>(layer.dynamicAdditiveRotationSpace);
				if (VansEditorWidgets::PropertyRow("Dynamic Rotation Space", [&] { return ImGui::Combo("Dynamic Rotation Space", &additiveSpace, "Local\0Mesh\0"); }))
				{
					layer.dynamicAdditiveRotationSpace = static_cast<VansRotationBlendSpace>(additiveSpace);
					m_EditState->isDirty = true;
				}
				}
				if (VansEditorWidgets::PropertyRow("Inertialization Half Life", [&] { return ImGui::DragFloat("Inertialization Half Life", &layer.inertializationHalfLife, 0.01f, 0.0f); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Inertialization Max Duration", [&] { return ImGui::DragFloat("Inertialization Max Duration", &layer.inertializationMaxDuration, 0.01f, 0.0f); })) m_EditState->isDirty = true;
			}

			int rootMotion = static_cast<int>(layer.rootMotion);
			if (VansEditorWidgets::PropertyRow("Root Motion", [&] { return ImGui::Combo("Root Motion", &rootMotion, "Ignore\0Base\0Blend By Root Weight\0Override\0"); })) { layer.rootMotion = static_cast<VansLayerRootMotionMode>(rootMotion); m_EditState->isDirty = true; }
			int curves = static_cast<int>(layer.curves);
			if (VansEditorWidgets::PropertyRow("Curves", [&] { return ImGui::Combo("Curves", &curves, "Base Only\0Override\0Blend\0Normalize\0Min\0Max\0Accumulate\0"); })) { layer.curves = static_cast<VansLayerCurveMode>(curves); m_EditState->isDirty = true; }
			int events = static_cast<int>(layer.events);
			if (VansEditorWidgets::PropertyRow("Events", [&] { return ImGui::Combo("Events", &events, "Ignore\0Active Only\0Always\0"); })) { layer.events = static_cast<VansLayerEventMode>(events); m_EditState->isDirty = true; }
			if (VansEditorWidgets::PropertyRow("Event Threshold", [&] { return ImGui::SliderFloat("Event Threshold", &layer.eventWeightThreshold, 0.0f, 1.0f); })) m_EditState->isDirty = true;
			int nodeTracks = static_cast<int>(layer.nodeTracks);
			if (VansEditorWidgets::PropertyRow("Node Tracks", [&] { return ImGui::Combo("Node Tracks", &nodeTracks, "Ignore\0Override\0"); })) { layer.nodeTracks = static_cast<VansLayerNodeTrackMode>(nodeTracks); m_EditState->isDirty = true; }
			if (ImGui::Checkbox("Update At Zero Weight", &layer.updateWhenWeightIsZero)) m_EditState->isDirty = true;
			int syncMode = static_cast<int>(layer.sync);
			if (VansEditorWidgets::PropertyRow("Sync Mode", [&] { return ImGui::Combo("Sync Mode", &syncMode, "Independent\0Normalized Time\0Marker Sync\0Synced Graph\0"); }))
			{
				layer.sync = static_cast<VansLayerSyncMode>(syncMode);
				if (layer.sync == VansLayerSyncMode::Independent) layer.syncLeaderLayerId.clear();
				m_EditState->isDirty = true;
			}
			if (layer.sync != VansLayerSyncMode::Independent && EditStringProperty("Sync Leader", layer.syncLeaderLayerId)) m_EditState->isDirty = true;
			if (layer.kind == VansAnimationLayerKind::Overlay
				&& EditStringProperty("Pose Source Layer", layer.poseSourceLayerId)) m_EditState->isDirty = true;
			if (EditStringProperty("Slot ID", layer.slotId)) m_EditState->isDirty = true;
		}
	}

	VansEditorWidgets::GroupHeader(u8"合成 / Composition");
	if (m_DocumentFocus == DocumentSection::Composition)
	{
		ImGui::SetScrollHereY(0);
		m_DocumentFocus = DocumentSection::None;
	}
	AnimatorGraphAsset* targetPostProcess = nullptr;
	for (AnimatorGraphAsset& graph : m_AssetData->graphs)
	{
		if (graph.role == AnimatorGraphAsset::Role::TargetPostProcess)
		{
			targetPostProcess = &graph;
			break;
		}
	}
	if (targetPostProcess) ImGui::TextWrapped("Target Post Process: %s", targetPostProcess->name.c_str());
	if (!targetPostProcess && ImGui::Button("+ Target Post Process"))
	{
		std::string graphId = "graph-target-post-process";
		int suffix = 2;
		while (m_AssetData->FindGraph(graphId))
			graphId = "graph-target-post-process-" + std::to_string(suffix++);

		AnimatorGraphAsset graphAsset;
		graphAsset.id = graphId;
		graphAsset.name = "Target Post Process";
		graphAsset.role = AnimatorGraphAsset::Role::TargetPostProcess;
		graphAsset.graph = std::make_unique<VansAnimGraph>();
		const int inputId = graphAsset.graph->AddNode(
			VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::TargetPoseInput));
		const int outputId = graphAsset.graph->AddNode(
			VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Output));
		graphAsset.graph->GetNode(inputId)->m_EditorLayout.x = 40.0f;
		graphAsset.graph->GetNode(outputId)->m_EditorLayout.x = 360.0f;
		graphAsset.graph->AddLink(inputId, 0, outputId, 0);
		m_AssetData->graphs.push_back(std::move(graphAsset));
		m_ActiveGraphId = graphId;
		m_TargetGraph = m_AssetData->FindGraph(graphId);
		m_EditState->selectedNodeId = -1;
		m_EditState->selectedLinkId = -1;
		m_EditState->needsInitialLayout = true;
		m_EditState->isDirty = true;
		m_NavigationStack.clear();
	}
	AnimatorGraphAsset* finalComposition = nullptr;
	for (AnimatorGraphAsset& graph : m_AssetData->graphs)
	{
		if (graph.role == AnimatorGraphAsset::Role::FinalComposition)
		{
			finalComposition = &graph;
			break;
		}
	}
	if (finalComposition) ImGui::TextWrapped("Final Composition: %s", finalComposition->name.c_str());
	if (!finalComposition && ImGui::Button("+ Final Composition"))
	{
		std::string graphId = "graph-final-composition";
		int suffix = 2;
		while (m_AssetData->FindGraph(graphId))
			graphId = "graph-final-composition-" + std::to_string(suffix++);
		AnimatorGraphAsset graphAsset;
		graphAsset.id = graphId;
		graphAsset.name = "Final Composition";
		graphAsset.role = AnimatorGraphAsset::Role::FinalComposition;
		graphAsset.graph = std::make_unique<VansAnimGraph>();
		const int inputId = graphAsset.graph->AddNode(
			VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::TargetPoseInput));
		const int outputId = graphAsset.graph->AddNode(
			VansAnimGraph::CreateNodeByType(VansAnimGraphNodeType::Output));
		graphAsset.graph->GetNode(inputId)->m_EditorLayout.x = 40.0f;
		graphAsset.graph->GetNode(outputId)->m_EditorLayout.x = 360.0f;
		graphAsset.graph->AddLink(inputId, 0, outputId, 0);
		m_AssetData->graphs.push_back(std::move(graphAsset));
		ActivateGraph(graphId);
		m_EditState->isDirty = true;
	}
}

void VansAnimGraphEditorWindow::DrawSlotsPanel()
{
	VansEditorWidgets::GroupHeader(u8"插槽 / Slots");
	if (m_DocumentFocus == DocumentSection::Slot)
	{
		ImGui::SetScrollHereY(0);
		m_DocumentFocus = DocumentSection::None;
	}
	VansEditorWidgets::TaskSpacing();
	if (!m_AssetData)
		return;
	if (ImGui::SmallButton("Create From Selected Slot Node"))
	{
		VansAnimGraphNode* selectedNode = m_TargetGraph
			? m_TargetGraph->GetNode(m_EditState->selectedNodeId) : nullptr;
		if (!selectedNode || selectedNode->GetType() != VansAnimGraphNodeType::Slot)
		{
			m_LastError = "Select a Slot node in a Layer Graph before binding a Slot definition";
		}
		else
		{
			auto* slotNode = static_cast<AnimGraphSlotNode*>(selectedNode);
			if (slotNode->m_SlotId.empty())
				slotNode->m_SlotId = "slot-" + std::to_string(selectedNode->GetNodeId());
			const auto duplicate = std::find_if(m_AssetData->slots.begin(), m_AssetData->slots.end(),
				[&](const VansAnimationSlotDefinition& slot)
				{
					return slot.id == slotNode->m_SlotId;
				});
			if (duplicate != m_AssetData->slots.end())
			{
				m_EditState->selectedSlotId = duplicate->id;
				m_LastError = "Selected Slot node is already bound";
			}
			else
			{
				VansAnimationSlotDefinition slot;
				slot.id = slotNode->m_SlotId;
				slot.name = slotNode->m_SlotId;
				slot.layerId = m_EditState->selectedLayerId;
				m_AssetData->slots.push_back(slot);
				m_EditState->selectedSlotId = slot.id;
				m_EditState->isDirty = true;
				m_LastError.clear();
			}
		}
	}

	auto selected = std::find_if(m_AssetData->slots.begin(), m_AssetData->slots.end(),
		[&](const VansAnimationSlotDefinition& slot) { return slot.id == m_EditState->selectedSlotId; });
	if (selected == m_AssetData->slots.end())
		return;
	VansEditorWidgets::GroupHeader("Slot Inspector");
	if (EditStringProperty("Slot Name", selected->name)) m_EditState->isDirty = true;
	ImGui::TextDisabled("ID: %s", selected->id.c_str());
	ImGui::TextDisabled("Layer: %s", selected->layerId.c_str());
	int concurrency = static_cast<int>(selected->concurrency);
	if (VansEditorWidgets::PropertyRow("Concurrency", [&] { return ImGui::Combo("Concurrency", &concurrency, "Replace\0Queue\0Reject\0"); }))
	{
		selected->concurrency = static_cast<VansSlotConcurrency>(concurrency);
		m_EditState->isDirty = true;
	}
	int queueDepth = static_cast<int>(selected->maxQueueDepth);
	if (VansEditorWidgets::PropertyRow("Max Queue", [&] { return ImGui::InputInt("Max Queue", &queueDepth); }))
	{
		selected->maxQueueDepth = static_cast<std::uint32_t>((std::max)(0, queueDepth));
		m_EditState->isDirty = true;
	}
	if (VansEditorWidgets::PropertyRow("Blend In", [&] { return ImGui::DragFloat("Blend In", &selected->defaultBlendIn, 0.01f, 0.0f); })) m_EditState->isDirty = true;
	if (VansEditorWidgets::PropertyRow("Blend Out", [&] { return ImGui::DragFloat("Blend Out", &selected->defaultBlendOut, 0.01f, 0.0f); })) m_EditState->isDirty = true;
	if (ImGui::Checkbox("Interruptible", &selected->interruptible)) m_EditState->isDirty = true;
	if (ImGui::SmallButton("Remove Slot Binding"))
	{
		m_AssetData->slots.erase(selected);
		m_EditState->selectedSlotId.clear();
		m_EditState->isDirty = true;
	}
}

bool VansAnimGraphEditorWindow::IsEditingTargetPostProcessGraph() const
{
	if (!m_AssetData)
		return false;
	for (const AnimatorGraphAsset& graph : m_AssetData->graphs)
		if (graph.id == m_ActiveGraphId)
			return graph.role == AnimatorGraphAsset::Role::TargetPostProcess;
	return false;
}
// ============================================================================
//  AnimGraph 娓叉煋
// ============================================================================
void VansAnimGraphEditorWindow::DrawNavigationBar()
{
    VansEditorWidgets::TaskSpacing();
    const bool rootView = IsRootGraphView();
    ImGui::BeginDisabled(rootView);
    if (VansEditorWidgets::HistoryButton("< Back", u8"返回"))
        NavigateBack();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!IsRootGraphView());
    if (VansEditorWidgets::IconButton("##fit-all-nodes", u8"适配全部节点 (F)", VansEditorIcon::Search))
        FitGraphView(false);
    ImGui::SameLine();
    if (VansEditorWidgets::IconButton("##fit-selected-nodes", u8"适配选中节点", VansEditorIcon::Move))
        FitGraphView(true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextUnformatted("Graph");
    for (const auto& frame : m_NavigationStack)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(">");
        ImGui::SameLine();
        ImGui::TextUnformatted(frame.title.c_str());
    }
    VansEditorWidgets::TaskSpacing();
}
void VansAnimGraphEditorWindow::FitGraphView(bool selectedOnly)
{
    if (!m_NodeEditorCtx || !IsRootGraphView()) return;
    ScopedNodeEditorContext context(m_NodeEditorCtx);
    if (selectedOnly) ne::NavigateToSelection(true);
    else ne::NavigateToContent();
}
bool VansAnimGraphEditorWindow::CanOpenNodeSubgraph(VansAnimGraphNode* node) const
{
    if (!node)
        return false;
    return node->GetType() == VansAnimGraphNodeType::StateMachine ||
           node->GetType() == VansAnimGraphNodeType::MotionMatching;
}
void VansAnimGraphEditorWindow::OpenNodeSubgraph(int nodeId)
{
    if (!m_TargetGraph)
        return;
    VansAnimGraphNode* node = m_TargetGraph->GetNode(nodeId);
    if (!CanOpenNodeSubgraph(node))
        return;
    NavigationFrame frame;
    frame.nodeId = nodeId;
    frame.title = std::string(VansAnimGraphNode::TypeToString(node->GetType())) + ": " + node->GetName();
    m_NavigationStack.push_back(frame);
    m_EditState->selectedNodeId = nodeId;
    m_EditState->selectedLinkId = -1;
}
void VansAnimGraphEditorWindow::NavigateBack()
{
    if (!m_NavigationStack.empty())
        m_NavigationStack.pop_back();
}
void VansAnimGraphEditorWindow::DrawSubgraphPreviewCanvas()
{
    if (m_NavigationStack.empty() || !m_TargetGraph)
        return;
    VansAnimGraphNode* node = m_TargetGraph->GetNode(m_NavigationStack.back().nodeId);
    if (!node)
    {
        ImGui::TextDisabled("Missing node.");
        return;
    }
    ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Info), "[%s] %s", VansAnimGraphNode::TypeToString(node->GetType()), node->GetName().c_str());
    VansEditorWidgets::TaskSpacing();
    if (node->GetType() == VansAnimGraphNodeType::StateMachine)
        DrawStateMachineSubgraphPreview(node);
    else if (node->GetType() == VansAnimGraphNodeType::MotionMatching)
        DrawMotionMatchingSubgraphPreview(node);
}
void VansAnimGraphEditorWindow::DrawStateMachineSubgraphPreview(VansAnimGraphNode* node)
{
    auto* sm = static_cast<AnimGraphStateMachineNode*>(node);
    ImGui::Text("Default State: %s", sm->m_DefaultStateName.empty() ? "(none)" : sm->m_DefaultStateName.c_str());
    VansEditorWidgets::TaskSpacing();
    ImGui::Text("States");
    for (const auto& state : sm->m_States)
    {
        ImGui::BulletText("%s  Clip=%s  Speed=%.2f  Loop=%s  RootMotion=%s", state.name.c_str(), state.clipName.c_str(), state.speed, state.loop ? "true" : "false", state.rootMotion ? "true" : "false");
        ImGui::TextDisabled("    Range %.2f -> %.2f", state.startTime, state.endTime);
    }
    VansEditorWidgets::TaskSpacing();
    ImGui::Text("Transitions");
    for (const auto& transition : sm->m_Transitions)
    {
        ImGui::BulletText("%s -> %s  Blend=%.2f  Exit=%s %.2f  Conditions=%d", transition.fromState.c_str(), transition.toState.c_str(), transition.blendDuration, transition.hasExitTime ? "true" : "false", transition.exitTime, (int)transition.conditions.size());
    }
}
void VansAnimGraphEditorWindow::DrawMotionMatchingSubgraphPreview(VansAnimGraphNode* node)
{
    auto* mm = static_cast<AnimGraphMotionMatchingNode*>(node);
    ImGui::Text("Fallback Input: %s", mm->m_EnableFallbackInput ? "enabled" : "disabled");
    ImGui::Text("Runtime Param: UseMotionMatching");
    VansEditorWidgets::TaskSpacing();
	ImGui::TextDisabled("Scene runtime state is isolated from this asset document.");
    VansEditorWidgets::TaskSpacing();
    ImGui::Text("Pipeline");
    ImGui::BulletText("Query Parameters");
    ImGui::BulletText("Trajectory And Pose Feature Extraction");
    ImGui::BulletText("Database Search");
    ImGui::BulletText("Candidate Ranking");
    ImGui::BulletText("Pose Output");
    ImGui::BulletText("Fallback Pose");
}
static VansEditorIcon GetNodeIcon(VansAnimGraphNodeType type);
void VansAnimGraphEditorWindow::DrawGraphEditorCanvas()
{
	if (!m_TargetGraph) return;
	for (auto& [id, node] : m_TargetGraph->GetNodes())
		DrawGraphNode(node.get());
	DrawGraphLinks();

	if (ne::BeginCreate())
	{
		ne::PinId startPinId;
		ne::PinId endPinId;
		if (ne::QueryNewLink(&startPinId, &endPinId))
		{
			DecodedAnimGraphPin startPin;
			DecodedAnimGraphPin endPin;
			if (DecodeAnimGraphPin(startPinId, startPin)
			    && DecodeAnimGraphPin(endPinId, endPin))
			{
				if (!startPin.output && endPin.output)
					std::swap(startPin, endPin);
				if (startPin.output && !endPin.output)
				{
					if (ne::AcceptNewItem()
					    && m_TargetGraph->AddLink(startPin.nodeId, startPin.pinIndex,
					                              endPin.nodeId, endPin.pinIndex) >= 0)
						m_EditState->isDirty = true;
				}
				else
					ne::RejectNewItem();
			}
			else
				ne::RejectNewItem();
		}
	}
	ne::EndCreate();

	if (ne::BeginDelete())
	{
		ne::LinkId deletedLink;
		while (ne::QueryDeletedLink(&deletedLink))
		{
			if (ne::AcceptDeletedItem())
			{
				m_TargetGraph->RemoveLink(static_cast<int>(deletedLink.Get()) - 1000000);
				m_EditState->isDirty = true;
			}
		}
		ne::NodeId deletedNode;
		while (ne::QueryDeletedNode(&deletedNode))
		{
			const int nodeId = static_cast<int>(deletedNode.Get());
			VansAnimGraphNode* node = m_TargetGraph->GetNode(nodeId);
			if (node && node->GetType() != VansAnimGraphNodeType::Output
				&& node->GetType() != VansAnimGraphNodeType::TargetPoseInput
				&& ne::AcceptDeletedItem())
			{
				m_TargetGraph->RemoveNode(nodeId);
				m_NodeCanvasPositions.erase(nodeId);
				m_EditState->isDirty = true;
			}
			else
				ne::RejectDeletedItem();
		}
	}
	ne::EndDelete();

	// NodeEditor 的画布会临时转换 ImGui 鼠标坐标；原生菜单必须回到屏幕空间。
	ne::Suspend();
	static ImVec2 createPosition(0.0f, 0.0f);
	if (ne::ShowBackgroundContextMenu())
	{
		createPosition = ne::ScreenToCanvas(ImGui::GetMousePos());
		ImGui::OpenPopup("CreateAnimGraphNode");
	}
	if (ImGui::BeginPopup("CreateAnimGraphNode"))
	{
		auto addNode = [&](VansAnimGraphNodeType type)
		{
			auto node = VansAnimGraph::CreateNodeByType(type);
			if (type == VansAnimGraphNodeType::BlendListByEnum)
			{
				node->m_EnumValues = { 0 };
				node->m_BlendTimes = { .2f, .2f };
			}
			const int nodeId = m_TargetGraph->AddNode(std::move(node));
			if (nodeId >= 0)
			{
				ne::SetNodePosition(AnimGraphIds::MakeNodeId(nodeId), createPosition);
				auto* added = m_TargetGraph->GetNode(nodeId);
				added->m_EditorLayout.x = createPosition.x / m_NodeLayoutScale;
				added->m_EditorLayout.y = createPosition.y / m_NodeLayoutScale;
				m_NodeCanvasPositions[nodeId] = ne::GetNodePosition(AnimGraphIds::MakeNodeId(nodeId));
				m_EditState->isDirty = true;
			}
			ImGui::CloseCurrentPopup();
		};
		// 此目录只描述已有入口的分类和文字，不替代节点工厂或扩大各图的可添加类型。
		enum class NodeCategory { Source, Blend, Logic, Pose, IK };
		enum class NodeContext { Standard, PostProcess, Both };
		struct NodeMenuItem { const char* id; const char* caption; VansAnimGraphNodeType type; NodeCategory category; NodeContext context; };
		static const NodeMenuItem items[] = {
			{"Clip", u8"动画片段 / Clip", VansAnimGraphNodeType::Clip, NodeCategory::Source, NodeContext::Standard},
			{"Blend", u8"混合 / Blend", VansAnimGraphNodeType::Blend, NodeCategory::Blend, NodeContext::Both},
			{"Blend 1D", u8"一维混合 / Blend 1D", VansAnimGraphNodeType::Blend1D, NodeCategory::Blend, NodeContext::Both},
			{"Blend Space 2D", u8"二维混合空间 / Blend Space 2D", VansAnimGraphNodeType::BlendSpace2D, NodeCategory::Blend, NodeContext::Both},
			{"Multi-Way Blend", u8"多路混合 / Multi-Way Blend", VansAnimGraphNodeType::MultiWayBlend, NodeCategory::Blend, NodeContext::Both},
			{"Modify Curve", u8"修改曲线 / Modify Curve", VansAnimGraphNodeType::ModifyCurve, NodeCategory::Pose, NodeContext::Both},
			{"Component Bone Scale", u8"组件空间骨骼缩放", VansAnimGraphNodeType::ComponentBoneScale, NodeCategory::Pose, NodeContext::Both},
			{"Component Bone Transform", u8"组件空间骨骼变换", VansAnimGraphNodeType::ComponentBoneTransform, NodeCategory::Pose, NodeContext::Both},
			{"If Condition", u8"条件 / If Condition", VansAnimGraphNodeType::IfCondition, NodeCategory::Logic, NodeContext::Both},
			{"Switch", u8"分支 / Switch", VansAnimGraphNodeType::Switch, NodeCategory::Logic, NodeContext::Both},
			{"Blend List By Enum", u8"枚举混合 / Blend List By Enum", VansAnimGraphNodeType::BlendListByEnum, NodeCategory::Blend, NodeContext::Standard},
			{"Pose Snapshot", u8"姿态快照 / Pose Snapshot", VansAnimGraphNodeType::PoseSnapshot, NodeCategory::Source, NodeContext::Standard},
			{"Additive Blend", u8"叠加混合 / Additive Blend", VansAnimGraphNodeType::AdditiveBlend, NodeCategory::Blend, NodeContext::Both},
			{"Inertialization", u8"惯性化 / Inertialization", VansAnimGraphNodeType::Inertialization, NodeCategory::Blend, NodeContext::Standard},
			{"Pose History Blend", u8"历史姿态混合 / Pose History Blend", VansAnimGraphNodeType::PoseHistoryBlend, NodeCategory::Blend, NodeContext::Standard},
			{"Speed Scale", u8"速度缩放 / Speed Scale", VansAnimGraphNodeType::SpeedScale, NodeCategory::Blend, NodeContext::Standard},
			{"State Machine", u8"状态机 / State Machine", VansAnimGraphNodeType::StateMachine, NodeCategory::Logic, NodeContext::Standard},
			{"Motion Matching", u8"运动匹配 / Motion Matching", VansAnimGraphNodeType::MotionMatching, NodeCategory::Source, NodeContext::Standard},
			{"Slot", u8"插槽 / Slot", VansAnimGraphNodeType::Slot, NodeCategory::Source, NodeContext::Standard},
			{"Goal", u8"目标 / Goal", VansAnimGraphNodeType::Goal, NodeCategory::Pose, NodeContext::Both},
			{"Aim Constraint", u8"朝向约束 / Aim Constraint", VansAnimGraphNodeType::AimConstraint, NodeCategory::Pose, NodeContext::Both},
			{"Grounding", u8"地面适配 / Grounding", VansAnimGraphNodeType::Grounding, NodeCategory::IK, NodeContext::PostProcess},
			{"Limb IK", u8"肢体 IK", VansAnimGraphNodeType::LimbIK, NodeCategory::IK, NodeContext::PostProcess},
			{"Chain IK", u8"链式 IK", VansAnimGraphNodeType::ChainIK, NodeCategory::IK, NodeContext::PostProcess},
			{"Spline IK", u8"曲线骨链 / Spline IK", VansAnimGraphNodeType::SplineIK, NodeCategory::IK, NodeContext::PostProcess},
			{"Pose Checkpoint", u8"姿态检查点 / Pose Checkpoint", VansAnimGraphNodeType::PoseCheckpoint, NodeCategory::IK, NodeContext::PostProcess},
			{"Rotation Distribution", u8"旋转分配 / Rotation Distribution", VansAnimGraphNodeType::RotationDistribution, NodeCategory::IK, NodeContext::PostProcess},
		};
		struct Category { const char* id; const char* caption; NodeCategory category; };
		static const Category categories[] = {
			{"Source", u8"输入与资源", NodeCategory::Source}, {"Blend", u8"姿态混合", NodeCategory::Blend},
			{"Logic", u8"逻辑与状态", NodeCategory::Logic}, {"Pose", u8"姿态与骨骼", NodeCategory::Pose},
			{"IK", u8"后处理与 IK", NodeCategory::IK}
		};
		const bool targetPostProcess = IsEditingTargetPostProcessGraph();
		const auto available = [targetPostProcess](const NodeMenuItem& item) {
			return item.context == NodeContext::Both || (targetPostProcess ?
				item.context == NodeContext::PostProcess : item.context == NodeContext::Standard);
		};
		const VansEditorWidgets::VansPanelIdentity originalIdentity;
		if (VansEditorWidgets::BeginMenu("AddNode", u8"添加节点", true, VansEditorIcon::Node))
		{
			for (const auto& category : categories)
			{
				const bool hasItems = std::any_of(std::begin(items), std::end(items), [&](const NodeMenuItem& item) {
					return item.category == category.category && available(item); });
				if (hasItems && VansEditorWidgets::BeginMenu(category.id, category.caption, true, VansEditorIcon::Folder))
				{
					// 分类不改变原创建命令 ID；原 Popup 身份只用于 item，不覆盖分类自身的导航身份。
					{
						VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
						for (const auto& item : items)
							if (item.category == category.category && available(item) &&
								VansEditorWidgets::MenuItem(item.id, item.caption, nullptr, false, true, GetNodeIcon(item.type)))
								addNode(item.type);
					}
					ImGui::EndMenu();
				}
			}
			ImGui::EndMenu();
		}
		ImGui::EndPopup();
	}

	ne::Resume();
	ne::NodeId doubleClickedNode = ne::GetDoubleClickedNode();
	if (doubleClickedNode)
		OpenNodeSubgraph(static_cast<int>(doubleClickedNode.Get()));
	// ============================================================================
	// ????
}
static VansEditorIcon GetNodeIcon(VansAnimGraphNodeType type)
{
	switch (type)
	{
	case VansAnimGraphNodeType::Entry: return VansEditorIcon::Play;
	case VansAnimGraphNodeType::Output: return VansEditorIcon::Screen;
	case VansAnimGraphNodeType::Clip: return VansEditorIcon::Timeline;
	case VansAnimGraphNodeType::Slot: return VansEditorIcon::Socket;
	case VansAnimGraphNodeType::TargetPoseInput:
	case VansAnimGraphNodeType::ComponentBoneScale:
	case VansAnimGraphNodeType::ComponentBoneTransform: return VansEditorIcon::Bone;
	default: return VansEditorIcon::Node;
	}
}
static ImVec4 GetPinColor(Vans::EditorAPI::AnimGraphPinType type)
{
	using PinType = Vans::EditorAPI::AnimGraphPinType;
	switch (type)
	{
	case PinType::Pose: return VansEditorTheme::Color(VansEditorColor::Info);
	case PinType::Float: return VansEditorTheme::Color(VansEditorColor::Success);
	case PinType::Bool: return VansEditorTheme::Color(VansEditorColor::Error);
	case PinType::Int: return VansEditorTheme::Color(VansEditorColor::Warning);
	}
	return VansEditorTheme::Color(VansEditorColor::Secondary);
}
static const char* GetNodeSubtitle(VansAnimGraphNode* node)
{
	switch (node->GetType())
	{
	case VansAnimGraphNodeType::Clip:
	{
		auto* n = static_cast<AnimGraphClipNode*>(node);
		return n->m_ClipName.c_str();
	}
	case VansAnimGraphNodeType::Blend:
	{
		auto* n = static_cast<AnimGraphBlendNode*>(node);
		return n->m_UseParam ? n->m_ParamName.c_str() : "(fixed)";
	}
	case VansAnimGraphNodeType::Blend1D:
	{
		auto* n = static_cast<AnimGraphBlend1DNode*>(node);
		return n->m_ParamName.c_str();
	}
	case VansAnimGraphNodeType::BlendSpace2D:
	{
		auto* n = static_cast<AnimGraphBlendSpace2DNode*>(node);
		return n->m_XParamName.c_str();
	}
	case VansAnimGraphNodeType::MultiWayBlend:
		return "Independent normalized pose weights";
	case VansAnimGraphNodeType::IfCondition:
	{
		auto* n = static_cast<AnimGraphIfConditionNode*>(node);
		return n->m_ParamName.c_str();
	}
	case VansAnimGraphNodeType::Switch:
	{
		auto* n = static_cast<AnimGraphSwitchNode*>(node);
		return n->m_ParamName.c_str();
	}
	case VansAnimGraphNodeType::BlendListByEnum:
		return node->m_ParamName.c_str();
	case VansAnimGraphNodeType::PoseSnapshot:
		return node->m_CacheName.c_str();
	case VansAnimGraphNodeType::MotionMatching:
		return "UseMotionMatching";
	case VansAnimGraphNodeType::Slot:
		return static_cast<AnimGraphSlotNode*>(node)->m_SlotId.c_str();
	default:
		return "";
	}
}
void VansAnimGraphEditorWindow::DrawGraphNode(VansAnimGraphNode* node)
{
	if (!node) return;
	const int nodeId = node->GetNodeId();
	const float scale = VansEditorTheme::ContentScale();
	const float fontSize = ImGui::GetFontSize();
	const float gap = ImGui::GetStyle().ItemSpacing.x;
	const float padding = ImGui::GetStyle().FramePadding.x;
	const float pinSize = fontSize * .65f;
	const char* typeName = VansAnimGraphNode::TypeToString(node->GetType());
	const std::string caption = node->GetName().empty() ? typeName : node->GetName();
	std::string subtitle = typeName;
	if (const char* detail = GetNodeSubtitle(node); detail && detail[0]) subtitle += std::string(" / ") + detail;
	auto pins = node->GetPins();
	std::vector<const AnimGraphPin*> inputPins, outputPins;
	float pinTextWidth = 0;
	for (auto& pin : pins)
	{
		pinTextWidth = std::max(pinTextWidth, ImGui::CalcTextSize(pin.name.c_str()).x);
		if (pin.kind == AnimGraphPinKind::Input)
			inputPins.push_back(&pin);
		else
			outputPins.push_back(&pin);
	}
	const float width = std::clamp(std::max(ImGui::CalcTextSize(caption.c_str()).x + fontSize + gap,
		2.0f * (pinTextWidth + pinSize + gap) + gap), 170.0f * scale, 320.0f * scale);
	const float halfWidth = (width - gap) * .5f;
	ne::BeginNode(AnimGraphIds::MakeNodeId(nodeId));
	const ImVec2 header = ImGui::GetCursorScreenPos();
	const float headerHeight = fontSize * 2.0f + ImGui::GetStyle().ItemSpacing.y;
	auto* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(ImVec2(header.x - padding, header.y - padding),
		ImVec2(header.x + width + padding, header.y + headerHeight), VansEditorTheme::ColorU32(VansEditorColor::Surface2));
	draw->AddLine(ImVec2(header.x - padding, header.y - padding),
		ImVec2(header.x + width + padding, header.y - padding), VansEditorTheme::ColorU32(VansEditorColor::ControlBorder), scale);
	draw->AddLine(ImVec2(header.x - padding, header.y + headerHeight),
		ImVec2(header.x + width + padding, header.y + headerHeight), VansEditorTheme::ColorU32(VansEditorColor::Line), scale);
	DrawEditorIcon(GetNodeIcon(node->GetType()), header, fontSize);
	const ImVec4 titleClip(header.x + fontSize + gap, header.y, header.x + width, header.y + headerHeight);
	draw->AddText(ImGui::GetFont(), fontSize, ImVec2(titleClip.x, header.y),
		VansEditorTheme::ColorU32(VansEditorColor::Text), caption.c_str(), nullptr, 0, &titleClip);
	draw->AddText(ImGui::GetFont(), fontSize, ImVec2(titleClip.x, header.y + fontSize),
		VansEditorTheme::ColorU32(VansEditorColor::Secondary), subtitle.c_str(), nullptr, 0, &titleClip);
	ImGui::Dummy(ImVec2(width, headerHeight));
	if (ImGui::IsItemHovered() && (ImGui::CalcTextSize(caption.c_str()).x > width-fontSize-gap ||
		ImGui::CalcTextSize(subtitle.c_str()).x > width-fontSize-gap))
		ImGui::SetTooltip("%s\n%s", caption.c_str(), subtitle.c_str());
	const auto drawPin = [&](const AnimGraphPin* pin, bool output)
	{
		const float rowHeight = VansEditorTheme::Metrics().rowHeight;
		if (!pin) { ImGui::Dummy(ImVec2(halfWidth, rowHeight)); return; }
		ne::BeginPin(output ? AnimGraphIds::MakeOutputPin(nodeId, pin->pinIndex) : AnimGraphIds::MakeInputPin(nodeId, pin->pinIndex),
			output ? ne::PinKind::Output : ne::PinKind::Input);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::Dummy(ImVec2(halfWidth, rowHeight));
		const ImVec2 square(origin.x + (output ? halfWidth-pinSize : 0), origin.y+(rowHeight-pinSize)*.5f);
		const ImVec2 squareEnd(square.x+pinSize, square.y+pinSize);
		draw->AddRectFilled(square, squareEnd, ImGui::GetColorU32(GetPinColor(pin->type)));
		draw->AddRect(square, squareEnd, VansEditorTheme::ColorU32(VansEditorColor::ControlBorder), 0, 0, scale);
		const float textLeft = origin.x + (output ? 0 : pinSize+gap);
		const float textRight = origin.x + halfWidth - (output ? pinSize+gap : 0);
		const ImVec4 clip(textLeft, origin.y, textRight, origin.y+rowHeight);
		const float textX = output ? std::max(textLeft, textRight-ImGui::CalcTextSize(pin->name.c_str()).x) : textLeft;
		draw->AddText(ImGui::GetFont(), fontSize, ImVec2(textX, origin.y+(rowHeight-fontSize)*.5f),
			VansEditorTheme::ColorU32(VansEditorColor::Text), pin->name.c_str(), nullptr, 0, &clip);
		// 整个文字行仍可连线；连线锚点落在真实方形端口中心。
		ne::PinRect(origin, ImVec2(origin.x+halfWidth, origin.y+rowHeight));
		const ImVec2 pivot(square.x+pinSize*.5f, square.y+pinSize*.5f);
		ne::PinPivotRect(pivot, pivot);
		ne::EndPin();
	};
	const size_t rowCount = (std::max)(inputPins.size(), outputPins.size());
	for (size_t row = 0; row < rowCount; ++row)
	{
		drawPin(row < inputPins.size() ? inputPins[row] : nullptr, false);
		ImGui::SameLine(0, gap);
		drawPin(row < outputPins.size() ? outputPins[row] : nullptr, true);
	}
	ne::EndNode();
}
void VansAnimGraphEditorWindow::DrawGraphLinks()
{
	if (!m_TargetGraph) return;
	for (auto& link : m_TargetGraph->GetLinks())
	{
		ne::PinId startPin = AnimGraphIds::MakeOutputPin(link.fromNodeId, link.fromPinIndex);
		ne::PinId endPin   = AnimGraphIds::MakeInputPin(link.toNodeId, link.toPinIndex);
		ne::LinkId linkId  = AnimGraphIds::MakeLinkId(link.linkId);
		auto color = VansEditorTheme::Color(VansEditorColor::Secondary);
		if (const auto* source = m_TargetGraph->GetNode(link.fromNodeId))
			for (const auto& pin : source->GetPins())
				if (pin.kind == AnimGraphPinKind::Output && pin.pinIndex == link.fromPinIndex) color = GetPinColor(pin.type);
		ne::Link(linkId, startPin, endPin, color, 2.0f * VansEditorTheme::ContentScale());
	}
}
void VansAnimGraphEditorWindow::DrawPropertiesPanel()
{
	if (!m_TargetGraph || m_EditState->selectedNodeId < 0)
	{
		ImGui::TextDisabled(u8"选择节点查看属性，或切换到文档配置。");
		return;
	}
	VansAnimGraphNode* node = m_TargetGraph->GetNode(m_EditState->selectedNodeId);
	if (!node) return;
	ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Info), "[%s]",
	                   VansAnimGraphNode::TypeToString(node->GetType()));
	std::string nodeName = node->GetName();
	// 文档名与节点名现在同时可见，不能继续共享旧 LeftPanel 的 Name ID。
	if (EditStringProperty("Name##Node", nodeName))
	{
		node->SetName(nodeName);
		m_EditState->isDirty = true;
	}
	ImGui::Text("ID:   %d", node->GetNodeId());
	VansEditorWidgets::TaskSpacing();
	auto editParameterBinding = [&](const char* label, std::string& value,
		AnimatorParamType requiredType, bool optional = true)
	{
		bool changed = false;
		if (auto combo = VansEditorWidgets::VansPropertyCombo(label, value.empty() ? "(none)" : value.c_str()))
		{
			if (optional && ImGui::Selectable("(none)", value.empty()))
			{
				value.clear();
				changed = true;
			}
			for (const AnimatorParameter& parameter : m_EditState->parameters)
				if (parameter.type == requiredType
					&& ImGui::Selectable(parameter.name.c_str(), parameter.name == value))
				{
					value = parameter.name;
					changed = true;
				}
		}
		return changed;
	};
	auto editGoal = [&](const char* label, AnimationGoalDefinition& goal, bool positionOnly = false)
	{
		bool changed = false;
		VansEditorWidgets::GroupHeader(label);
		if (!positionOnly) changed |= EditStringProperty("Goal ID", goal.goalId);
		int source = static_cast<int>(goal.source);
		if (VansEditorWidgets::PropertyRow("Source", [&] { return ImGui::Combo("Source", &source, "Binding\0Parameters\0Fixed Model Space\0Pose Bone\0"); }))
		{
			goal.source = static_cast<AnimationGoalSource>(source);
			changed = true;
		}
		if (goal.source == AnimationGoalSource::Binding)
			changed |= EditStringProperty("Binding", goal.binding);
		else if (goal.source == AnimationGoalSource::Parameters)
		{
			changed |= editParameterBinding("Position Parameter", goal.positionParameter,
				AnimatorParamType::Vector3, false);
			if (!positionOnly) changed |= editParameterBinding("Rotation Parameter", goal.rotationParameter,
				AnimatorParamType::Quaternion);

		}
		else if (goal.source == AnimationGoalSource::PoseBone)
		{
			changed |= EditStringProperty("Bone", goal.boneName);
			changed |= editParameterBinding("Position Offset", goal.positionParameter,
				AnimatorParamType::Vector3);
			if (!positionOnly) changed |= editParameterBinding("Rotation Offset", goal.rotationParameter,
				AnimatorParamType::Quaternion);
		}
		else
		{
			changed |= VansEditorWidgets::PropertyRow("Position", [&] { return ImGui::DragFloat3("Position", &goal.fixedPositionModel.x, 0.01f); });
			if (!positionOnly) changed |= VansEditorWidgets::PropertyRow("Rotation (xyzw)", [&] { return ImGui::DragFloat4("Rotation (xyzw)", &goal.fixedRotationModel.x, 0.01f); });

		}
		if (!positionOnly) changed |= EditStringProperty("Pole Bone", goal.poleBoneName);
		if (!positionOnly) changed |= VansEditorWidgets::PropertyRow("Pole Offset (Local)", [&] { return ImGui::DragFloat3("Pole Offset (Local)", &goal.poleOffsetLocal.x, 0.1f); });
		changed |= VansEditorWidgets::PropertyRow("Position Weight", [&] { return ImGui::SliderFloat("Position Weight", &goal.fixedPositionWeight, 0.0f, 1.0f); });
		if (!positionOnly) changed |= VansEditorWidgets::PropertyRow("Rotation Weight", [&] { return ImGui::SliderFloat("Rotation Weight", &goal.fixedRotationWeight, 0.0f, 1.0f); });
		changed |= editParameterBinding("Weight Parameter", goal.weightParameter, AnimatorParamType::Float);
		changed |= EditStringProperty("Weight Curve", goal.weightCurve);
		if (goal.source == AnimationGoalSource::PoseBone)
			changed |= EditStringProperty("Offset Weight Curve", goal.offsetWeightCurve);
		return changed;
	};
	auto editStringList = [&](const char* label, std::vector<std::string>& values)
	{
		bool changed = false;
		VansEditorWidgets::GroupHeader(label);
		for (int index = 0; index < static_cast<int>(values.size()); ++index)
		{
			ImGui::PushID(index + 24000);
			changed |= EditStringProperty("ID", values[static_cast<std::size_t>(index)]);
			VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x*2);
			if (ImGui::SmallButton("Remove"))
			{
				values.erase(values.begin() + index);
				changed = true;
				ImGui::PopID();
				break;
			}
			ImGui::PopID();
		}
		if (ImGui::SmallButton("Add ID"))
		{
			values.emplace_back();
			changed = true;
		}
		return changed;
	};
	switch (node->GetType())
	{
	case VansAnimGraphNodeType::LayeredBlendPerBone:
	{
		int curveMode = static_cast<int>(node->m_LayerCurveMode);
		if (VansEditorWidgets::PropertyRow("Curves", [&] { return ImGui::Combo("Curves", &curveMode, "Base Only\0Override\0Blend\0Normalize\0Min\0Max\0Accumulate\0"); }))
		{ node->m_LayerCurveMode = static_cast<VansLayerCurveMode>(curveMode); m_EditState->isDirty = true; }
		if (ImGui::Checkbox("Linear Rotation Blend", &node->m_LinearRotationBlend)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Mesh Space Rotation Only", &node->m_MeshSpaceRotationOnly))
		{
			if (node->m_MeshSpaceRotationOnly)
			{
				node->m_LayerRotationSpace = Vans::EditorAPI::VansRotationBlendSpace::Mesh;
				node->m_LayerBlendMode = Vans::EditorAPI::VansLayerBlendMode::Override;
				node->m_ApplyLayerAdditiveInput = false;
			}
			m_EditState->isDirty = true;
		}
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &node->m_LayerFixedWeight, 0, 1); })) m_EditState->isDirty = true;
		if (EditStringProperty("Weight Parameter", node->m_LayerWeightParameter)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Use Weight Parameter", &node->m_UseLayerWeightParameter)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::Clip:
	{
		auto* n = static_cast<AnimGraphClipNode*>(node);
		if (EditStringProperty("Clip", n->m_ClipName)) m_EditState->isDirty = true;
		if (EditStringProperty("Sync Group", n->m_SyncGroup)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Speed", [&] { return ImGui::DragFloat("Speed", &n->m_Speed, 0.01f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Loop", &n->m_Loop)) m_EditState->isDirty = true;
		if (EditStringProperty("Sample Time Parameter (seconds)", n->m_SampleTimeParameter)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Sample Time (-1 = playback)", [&] { return ImGui::DragFloat("Sample Time (-1 = playback)", &n->m_SampleTime,.001f,-1,1000); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("External Time Motion / Events", &n->m_SampleTimeOutputs)) m_EditState->isDirty = true;
		if(EditStringProperty("Sample Epoch Parameter",n->m_SampleEpochParameter))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Traverse From Zero On Epoch",&n->m_SampleFromZeroOnEpoch))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Root Translation In Reference Frame",&n->m_RootMotionReferenceSpace))m_EditState->isDirty=true;
		if (VansEditorWidgets::PropertyRow("Start Position (seconds)", [&] { return ImGui::DragFloat("Start Position (seconds)", &n->m_StartPosition,.001f,0,1000); })) m_EditState->isDirty = true;
		if (EditStringProperty("Loop Parameter (bool)", n->m_LoopParameter)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Additive Reference Time (-1 = off)", [&] { return ImGui::DragFloat("Additive Reference Time (-1 = off)", &n->m_AdditiveReferenceTime,.01f,-1,1000); })) m_EditState->isDirty=true;
		if (EditStringProperty("Additive Reference Clip (empty = self)", n->m_AdditiveReferenceClip)) m_EditState->isDirty=true;
		{
			int mode=static_cast<int>(n->m_AdditiveMode);
			if(VansEditorWidgets::PropertyRow("Additive Mode", [&] { return ImGui::Combo("Additive Mode",&mode,"Local: spherical, post multiply\0Local: linear, pre multiply\0Mesh rotation: linear\0Local: spherical, pre multiply\0"); }))
			{n->m_AdditiveMode=static_cast<VansGraphics::VansAdditivePoseMode>(mode);m_EditState->isDirty=true;}
		}
		break;
	}
	case VansAnimGraphNodeType::Blend:
	{
		auto* n = static_cast<AnimGraphBlendNode*>(node);
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Fixed Alpha", [&] { return ImGui::SliderFloat("Fixed Alpha", &n->m_FixedAlpha, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Map Alpha Range", &n->m_MapAlpha)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Linear Rotation Blend", &n->m_LinearRotationBlend)) m_EditState->isDirty = true;
		if (n->m_MapAlpha)
		{
			if (VansEditorWidgets::PropertyRow("Input Minimum", [&] { return ImGui::DragFloat("Input Minimum", &n->m_AlphaInMin, .01f); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Input Maximum", [&] { return ImGui::DragFloat("Input Maximum", &n->m_AlphaInMax, .01f); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Output Minimum", [&] { return ImGui::DragFloat("Output Minimum", &n->m_AlphaOutMin, .01f); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Output Maximum", [&] { return ImGui::DragFloat("Output Maximum", &n->m_AlphaOutMax, .01f); })) m_EditState->isDirty = true;
		}
		if (ImGui::Checkbox("Interpolate Alpha", &n->m_InterpolateAlpha)) m_EditState->isDirty = true;
		if (n->m_InterpolateAlpha)
		{
			if (VansEditorWidgets::PropertyRow("Increasing Speed", [&] { return ImGui::DragFloat("Increasing Speed", &n->m_AlphaSpeedIncreasing, .1f, 0, 100); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Decreasing Speed", [&] { return ImGui::DragFloat("Decreasing Speed", &n->m_AlphaSpeedDecreasing, .1f, 0, 100); })) m_EditState->isDirty = true;
		}
		if (ImGui::Checkbox("Use Parameter", &n->m_UseParam)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::MultiWayBlend:
	{
		int count = static_cast<int>(node->m_WeightParameters.size());
		if (VansEditorWidgets::PropertyRow("Pose Count", [&] { return ImGui::InputInt("Pose Count", &count); }))
		{
			node->m_WeightParameters.resize(static_cast<size_t>(std::clamp(count, 1, 32)));
			m_EditState->isDirty = true;
		}
		for (int index = 0; index < static_cast<int>(node->m_WeightParameters.size()); ++index)
		{
			ImGui::PushID(index);
			if (EditStringProperty("Weight Parameter", node->m_WeightParameters[index])) m_EditState->isDirty = true;
			ImGui::PopID();
		}
		break;
	}
	case VansAnimGraphNodeType::ModifyCurve:
	{
		int mode=static_cast<int>(node->m_CurveMode);
		if (VansEditorWidgets::PropertyRow("Mode", [&] { return ImGui::Combo("Mode",&mode,"Blend\0Scale\0"); }))
		{ node->m_CurveMode=static_cast<VansGraphics::VansCurveModifyMode>(mode); m_EditState->isDirty=true; }
		if (VansEditorWidgets::PropertyRow("Alpha", [&] { return ImGui::DragFloat("Alpha",&node->m_CurveAlpha,.01f,0,1); })) m_EditState->isDirty=true;
		if (EditStringProperty("Alpha Parameter",node->m_CurveAlphaParameter)) m_EditState->isDirty=true;
		int count=static_cast<int>(node->m_Curves.size());
		if (VansEditorWidgets::PropertyRow("Curve Count", [&] { return ImGui::InputInt("Curve Count",&count); }))
		{ node->m_Curves.resize(static_cast<size_t>(std::clamp(count,0,256))); m_EditState->isDirty=true; }
		for (int i=0;i<static_cast<int>(node->m_Curves.size());++i)
		{
			ImGui::PushID(i); auto& c=node->m_Curves[i];
			if (EditStringProperty("Curve",c.name)) m_EditState->isDirty=true;
			if (VansEditorWidgets::PropertyRow("Value", [&] { return ImGui::DragFloat("Value",&c.value,.01f); })) m_EditState->isDirty=true;
			if (EditStringProperty("Value Parameter",c.parameter)) m_EditState->isDirty=true;
			ImGui::PopID();
		}
		break;
	}
	case VansAnimGraphNodeType::ComponentBoneScale:
	{
		if(EditStringProperty("Bone",node->m_BoneScaleName))m_EditState->isDirty=true;
		float scale[]={node->m_BoneScaleX,node->m_BoneScaleY,node->m_BoneScaleZ};
		if(VansEditorWidgets::PropertyRow("Scale Multiplier", [&] { return ImGui::DragFloat3("Scale Multiplier",scale,.01f); }))
		{
			node->m_BoneScaleX=scale[0];node->m_BoneScaleY=scale[1];node->m_BoneScaleZ=scale[2];
			m_EditState->isDirty=true;
		}
		if(VansEditorWidgets::PropertyRow("Alpha", [&] { return ImGui::DragFloat("Alpha",&node->m_BoneScaleAlpha,.01f,0,1); }))m_EditState->isDirty=true;
		if(EditStringProperty("Alpha Parameter",node->m_BoneScaleAlphaParameter))m_EditState->isDirty=true;
		break;
	}
	case VansAnimGraphNodeType::ComponentBoneTransform:
	{
		if(EditStringProperty("Bone",node->m_BoneTransformName))m_EditState->isDirty=true;
		if(EditStringProperty("Position Parameter",node->m_BonePositionParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Rotation Parameter",node->m_BoneRotationParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Alpha Parameter",node->m_BoneTransformAlphaParameter))m_EditState->isDirty=true;
		if(VansEditorWidgets::PropertyRow("Alpha", [&] { return ImGui::DragFloat("Alpha",&node->m_BoneTransformAlpha,.01f,0,1); }))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Add Position",&node->m_BonePositionAdditive))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Add Rotation",&node->m_BoneRotationAdditive))m_EditState->isDirty=true;
		if(ImGui::Checkbox("World Space",&node->m_BoneTransformWorldSpace))m_EditState->isDirty=true;
		break;
	}
	case VansAnimGraphNodeType::Blend1D:
	{
		auto* n = static_cast<AnimGraphBlend1DNode*>(node);
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		ImGui::Text("Thresholds: %d", (int)n->m_Thresholds.size());
		for (int index = 0; index < static_cast<int>(n->m_Thresholds.size()); ++index)
		{
			ImGui::PushID(index);
			if (ImGui::DragFloat("##Threshold", &n->m_Thresholds[index], 0.01f))
				m_EditState->isDirty = true;
			ImGui::PopID();
		}
		break;
	}
	case VansAnimGraphNodeType::BlendSpace2D:
	{
		auto* n = static_cast<AnimGraphBlendSpace2DNode*>(node);
		if (EditStringProperty("X Parameter", n->m_XParamName)) m_EditState->isDirty = true;
		if (EditStringProperty("Y Parameter", n->m_YParamName)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Bilinear Grid (4 corners)", &n->m_BilinearGrid)) m_EditState->isDirty = true;
		bool bakedGrid=n->m_SampleGrid.IsEnabled();
		if(ImGui::Checkbox("Baked Sample Grid",&bakedGrid))
		{
			n->m_SampleGrid={};
			if(bakedGrid)
			{
				n->m_BilinearGrid=false;
				n->m_SampleGrid.columns=n->m_SampleGrid.rows=2;
				n->m_SampleGrid.cells.resize(4,{{0,1}});
			}
			m_EditState->isDirty=true;
		}
		if(bakedGrid)
		{
			auto& g=n->m_SampleGrid;
			int dimensions[2]={g.columns,g.rows};
			if(VansEditorWidgets::PropertyRow("Grid Points X/Y", [&] { return ImGui::InputInt2("Grid Points X/Y",dimensions); }))
			{
				g.columns=std::clamp(dimensions[0],2,128);g.rows=std::clamp(dimensions[1],2,128);
				g.cells.resize(size_t(g.columns)*g.rows,{{0,1}});
				m_EditState->isDirty=true;
			}
			if(VansEditorWidgets::PropertyRow("Grid Min X", [&] { return ImGui::DragFloat("Grid Min X",&g.minX,.01f); }))m_EditState->isDirty=true;
			if(VansEditorWidgets::PropertyRow("Grid Max X", [&] { return ImGui::DragFloat("Grid Max X",&g.maxX,.01f); }))m_EditState->isDirty=true;
			if(VansEditorWidgets::PropertyRow("Grid Min Y", [&] { return ImGui::DragFloat("Grid Min Y",&g.minY,.01f); }))m_EditState->isDirty=true;
			if(VansEditorWidgets::PropertyRow("Grid Max Y", [&] { return ImGui::DragFloat("Grid Max Y",&g.maxY,.01f); }))m_EditState->isDirty=true;
			for(size_t i=0;i<g.cells.size();++i)
			{
				ImGui::PushID(static_cast<int>(i));
				if(ImGui::TreeNode("Grid Point","Point %d",static_cast<int>(i)))
				{
					auto& cell=g.cells[i];int count=static_cast<int>(cell.size());
					if(VansEditorWidgets::PropertyRow("Influences", [&] { return ImGui::SliderInt("Influences",&count,1,3); }))
					{cell.resize(count);m_EditState->isDirty=true;}
					for(size_t j=0;j<cell.size();++j)
					{
						ImGui::PushID(static_cast<int>(j));
						if(VansEditorWidgets::PropertyRow("Sample Index", [&] { return ImGui::InputInt("Sample Index",&cell[j].sampleIndex); }))m_EditState->isDirty=true;
						if(VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::DragFloat("Weight",&cell[j].weight,.01f,0,1); }))m_EditState->isDirty=true;
						ImGui::PopID();
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
		}
		if (VansEditorWidgets::PropertyRow(u8"同步采样", [&] { return ImGui::Checkbox("Synchronize Clip Samples", &n->m_SynchronizeSamples); })) m_EditState->isDirty = true;
		if (EditStringProperty("Sync Group", n->m_SyncGroup)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Start Position", [&] { return ImGui::SliderFloat("Start Position", &n->m_StartPosition, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("X Cubic Filter Window", [&] { return ImGui::DragFloat("X Cubic Filter Window", &n->m_CubicFilterWindowX, 0.01f, 0, 10); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Y Cubic Filter Window", [&] { return ImGui::DragFloat("Y Cubic Filter Window", &n->m_CubicFilterWindowY, 0.01f, 0, 10); })) m_EditState->isDirty = true;
		ImGui::Text("Samples: %d", static_cast<int>(n->m_BlendSpaceSamples.size()));
		for (int index = 0; index < static_cast<int>(n->m_BlendSpaceSamples.size()); ++index)
		{
			ImGui::PushID(index);
			if (ImGui::DragFloat2("##Sample", &n->m_BlendSpaceSamples[static_cast<size_t>(index)].x, 0.01f))
				m_EditState->isDirty = true;
			ImGui::PopID();
		}
		break;
	}
	case VansAnimGraphNodeType::IfCondition:
	{
		auto* n = static_cast<AnimGraphIfConditionNode*>(node);
		const char* opStr[] = { ">", "<", "==", "!=", ">=", "<=", "abs >=", "abs <" };
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		int operation = static_cast<int>(n->m_CompareOp);
		if (VansEditorWidgets::PropertyRow("Operation", [&] { return ImGui::Combo("Operation", &operation, opStr, IM_ARRAYSIZE(opStr)); }))
		{
			n->m_CompareOp = static_cast<CompareOp>(operation);
			m_EditState->isDirty = true;
		}
		if (VansEditorWidgets::PropertyRow("Float Value", [&] { return ImGui::DragFloat("Float Value", &n->m_FloatVal, 0.01f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Int Value", [&] { return ImGui::InputInt("Int Value", &n->m_IntVal); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Bool Value", &n->m_BoolVal)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::Switch:
	{
		auto* n = static_cast<AnimGraphSwitchNode*>(node);
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Case Count", [&] { return ImGui::InputInt("Case Count", &n->m_CaseCount); }))
		{
			n->m_CaseCount = (std::max)(1, n->m_CaseCount);
			m_EditState->isDirty = true;
		}
		break;
	}
	case VansAnimGraphNodeType::BlendListByEnum:
	{
		auto* n = node;
		if (EditStringProperty("Enum Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		int count = static_cast<int>(n->m_EnumValues.size());
		if (VansEditorWidgets::PropertyRow("Enum Case Count", [&] { return ImGui::InputInt("Enum Case Count", &count); }))
		{
			n->m_EnumValues.resize(static_cast<std::size_t>(std::clamp(count, 1, 32)));
			n->m_BlendTimes.resize(n->m_EnumValues.size() + 1, .2f);
			m_EditState->isDirty = true;
		}
		if (n->m_BlendTimes.size() != n->m_EnumValues.size() + 1)
			n->m_BlendTimes.resize(n->m_EnumValues.size() + 1, .2f);
		if (VansEditorWidgets::PropertyRow("Default Blend Time", [&] { return ImGui::DragFloat("Default Blend Time", &n->m_BlendTimes[0], .01f, 0.0f, 10.0f); }))
			m_EditState->isDirty = true;
		for (std::size_t index = 0; index < n->m_EnumValues.size(); ++index)
		{
			ImGui::PushID(static_cast<int>(index));
			if (VansEditorWidgets::PropertyRow("Enum Value", [&] { return ImGui::InputInt("Enum Value", &n->m_EnumValues[index]); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Blend Time", [&] { return ImGui::DragFloat("Blend Time", &n->m_BlendTimes[index + 1], .01f, 0.0f, 10.0f); }))
				m_EditState->isDirty = true;
			ImGui::PopID();
		}
		if (ImGui::Checkbox("Hermite Cubic", &n->m_HermiteCubic)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::SaveCachedPose:
	case VansAnimGraphNodeType::UseCachedPose:
		if (EditStringProperty("Cache Name", node->m_CacheName)) m_EditState->isDirty = true;
		break;
	case VansAnimGraphNodeType::PoseSnapshot:
	{
		if (EditStringProperty("Snapshot Name", node->m_CacheName)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::AdditiveBlend:
	{
		auto* n = static_cast<AnimGraphAdditiveBlendNode*>(node);
		{
			int mode=static_cast<int>(n->m_AdditiveMode);
			if(VansEditorWidgets::PropertyRow("Additive Mode", [&] { return ImGui::Combo("Additive Mode",&mode,"Local: spherical, post multiply\0Local: linear, pre multiply\0Mesh rotation: linear\0Local: spherical, pre multiply\0"); }))
			{n->m_AdditiveMode=static_cast<VansGraphics::VansAdditivePoseMode>(mode);m_EditState->isDirty=true;}
		}
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &n->m_FixedWeight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Use Parameter", &n->m_UseParam)) m_EditState->isDirty = true;
		if(n->m_AdditiveMode==VansGraphics::VansAdditivePoseMode::LocalSphericalLeft)
		{
			if(ImGui::Checkbox("Use TRS Bone Mask",&n->m_UseAdditiveBoneMask))
			{
				if(n->m_UseAdditiveBoneMask && n->m_AdditiveBoneMask.id.empty()){n->m_AdditiveBoneMask.id="additive-mask";n->m_AdditiveBoneMask.name="Additive Mask";n->m_AdditiveBoneMask.defaultWeight=1;}
				m_EditState->isDirty=true;
			}
			if(n->m_UseAdditiveBoneMask)
			{
				if(EditStringProperty("Mask ID",n->m_AdditiveBoneMask.id))m_EditState->isDirty=true;
				if(EditStringProperty("Mask Name",n->m_AdditiveBoneMask.name))m_EditState->isDirty=true;
				if(VansEditorWidgets::PropertyRow("Mask Default Weight", [&] { return ImGui::SliderFloat("Mask Default Weight",&n->m_AdditiveBoneMask.defaultWeight,0,1); }))m_EditState->isDirty=true;
				ImGui::Text("Explicit weights: %zu, TRS channels: %zu",n->m_AdditiveBoneMask.explicitWeights.size(),n->m_AdditiveBoneMask.explicitChannelWeights.size());
			}
		}
		break;
	}
	case VansAnimGraphNodeType::PoseHistoryBlend:
	{
		if(EditStringProperty("Revision Parameter",node->m_HistoryRevisionParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Alpha Parameter",node->m_HistoryAlphaParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Mode Parameter (0 snapshot, 1 offset, 2 bypass)",node->m_HistoryModeParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Mask Index Parameter",node->m_HistoryMaskIndexParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Active Parameter",node->m_HistoryActiveParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Output Weight Parameter",node->m_HistoryOutputWeightParameter))m_EditState->isDirty=true;
		if(EditStringProperty("History Snapshot Name",node->m_HistorySnapshotName))m_EditState->isDirty=true;
		if(EditStringProperty("History Snapshot Capture Parameter",node->m_HistorySnapshotParameter))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Retain Current Mask Weights",&node->m_HistoryRetainCurrentMaskWeights))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Union Mask Coverage",&node->m_HistoryUnionCoverage))m_EditState->isDirty=true;
		if(ImGui::Checkbox("Align Root Children To World",&node->m_HistoryAlignRootChildren))m_EditState->isDirty=true;
		if(VansEditorWidgets::PropertyRow("Damping Seconds", [&] { return ImGui::DragFloat("Damping Seconds",&node->m_HistoryDampingSeconds,.001f,0,10); }))m_EditState->isDirty=true;
		ImGui::Text("Masks: %zu (empty = full pose)",node->m_HistoryMasks.size());
		if(ImGui::Button("Add History Mask")){Vans::EditorAPI::VansBoneMaskDocumentDTO mask;mask.id="history-mask-"+std::to_string(node->m_HistoryMasks.size());mask.name="History Mask";mask.defaultWeight=1;node->m_HistoryMasks.push_back(std::move(mask));m_EditState->isDirty=true;}
		for(std::size_t i=0;i<node->m_HistoryMasks.size();++i){ImGui::PushID(static_cast<int>(i));auto& mask=node->m_HistoryMasks[i];if(EditStringProperty("Mask ID",mask.id))m_EditState->isDirty=true;if(EditStringProperty("Mask Name",mask.name))m_EditState->isDirty=true;if(VansEditorWidgets::PropertyRow("Default Weight", [&] { return ImGui::SliderFloat("Default Weight",&mask.defaultWeight,0,1); }))m_EditState->isDirty=true;ImGui::Text("Bone weights: %zu, channels: %zu",mask.explicitWeights.size(),mask.explicitChannelWeights.size());ImGui::PopID();}
		if(node->m_HistoryDampingSeconds>0){auto& mask=node->m_HistoryDampingMask;if(mask.id.empty()){mask.id="history-damping";mask.name="Damping Mask";mask.defaultWeight=1;}if(EditStringProperty("Damping Mask ID",mask.id))m_EditState->isDirty=true;if(EditStringProperty("Damping Mask Name",mask.name))m_EditState->isDirty=true;if(VansEditorWidgets::PropertyRow("Damping Default Weight", [&] { return ImGui::SliderFloat("Damping Default Weight",&mask.defaultWeight,0,1); }))m_EditState->isDirty=true;}
		break;
	}
	case VansAnimGraphNodeType::Inertialization:
		if (VansEditorWidgets::PropertyRow("Teleport Distance (m)", [&] { return ImGui::DragFloat("Teleport Distance (m)", &node->m_TeleportDistance, 0.01f, 0.0f, 1000.0f); })) m_EditState->isDirty = true;
		if(EditStringProperty("Inertial Trigger",node->m_TriggerParameter))m_EditState->isDirty=true;
		if(EditStringProperty("Duration Parameter",node->m_DurationParameter))m_EditState->isDirty=true;
		if(VansEditorWidgets::PropertyRow("Inertial Duration", [&] { return ImGui::DragFloat("Inertial Duration",&node->m_Duration,.01f,0,10); }))m_EditState->isDirty=true;
		break;
	case VansAnimGraphNodeType::SpeedScale:
	{
		auto* n = static_cast<AnimGraphSpeedScaleNode*>(node);
		if (EditStringProperty("Parameter", n->m_ParamName)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Speed", [&] { return ImGui::DragFloat("Speed", &n->m_FixedSpeed, 0.01f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Use Parameter", &n->m_UseParam)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::StateMachine:
	{
		auto* n = static_cast<AnimGraphStateMachineNode*>(node);
		auto chooseState = [&](const char* label, std::string& value, bool allowAny)
		{
			bool changed = false;
			if (auto combo = VansEditorWidgets::VansPropertyCombo(label, value.empty() ? "(none)" : value.c_str()))
			{
				if (allowAny && ImGui::Selectable("Any State (*)", value == "*"))
				{
					value = "*";
					changed = true;
				}
				for (const AnimatorState& state : n->m_States)
					if (ImGui::Selectable(state.name.c_str(), state.name == value))
					{
						value = state.name;
						changed = true;
					}
			}
			return changed;
		};
		auto chooseClip = [&](const char* label, std::string& value)
		{
			bool changed = false;
			if (auto combo = VansEditorWidgets::VansPropertyCombo(label, value.empty() ? "(none)" : value.c_str()))
			{
				for (const AnimatorClipRef& clip : m_EditState->clipRefs)
					if (ImGui::Selectable(clip.name.c_str(), clip.name == value))
					{
						value = clip.name;
						changed = true;
					}
			}
			return changed;
		};

		VansEditorWidgets::GroupHeader("States");
		if (ImGui::Checkbox("Skip First Update Transition", &n->m_SkipFirstUpdateTransition)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Linear Rotation Blend", &n->m_LinearRotationBlend)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Transitions Per Frame", [&] { return ImGui::InputInt("Max Transitions Per Frame", &n->m_MaxTransitionsPerFrame); }))
		{
			n->m_MaxTransitionsPerFrame = std::max(1, n->m_MaxTransitionsPerFrame);
			m_EditState->isDirty = true;
		}
		{
			const VansEditorWidgets::VansPanelIdentity originalIdentity;
			const float rows = static_cast<float>(std::clamp<size_t>(n->m_States.size(), 1, 6));
			ImGui::BeginChild("##states-list", ImVec2(0, rows * ImGui::GetTextLineHeightWithSpacing() +
				ImGui::GetStyle().WindowPadding.y * 2), true);
			{
				VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
				for (int index = 0; index < static_cast<int>(n->m_States.size()); ++index)
				{
					ImGui::PushID(index + 8100);
					if (ImGui::Selectable(n->m_States[index].name.c_str(), m_SelectedStateIndex == index))
						m_SelectedStateIndex = index;
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
		}
		if (ImGui::SmallButton("+ State"))
		{
			std::string name = "State";
			int suffix = 2;
			while (std::any_of(n->m_States.begin(), n->m_States.end(),
				[&](const AnimatorState& state) { return state.name == name; }))
				name = "State " + std::to_string(suffix++);
			AnimatorState state;
			state.name = name;
			if (!m_EditState->clipRefs.empty()) state.clipName = m_EditState->clipRefs.front().name;
			n->m_States.push_back(std::move(state));
			m_SelectedStateIndex = static_cast<int>(n->m_States.size()) - 1;
			if (n->m_DefaultStateName.empty()) n->m_DefaultStateName = name;
			m_EditState->isDirty = true;
		}
		m_SelectedStateIndex = std::clamp(m_SelectedStateIndex, -1,
			static_cast<int>(n->m_States.size()) - 1);
		if (m_SelectedStateIndex >= 0)
		{
			AnimatorState& state = n->m_States[m_SelectedStateIndex];
			ImGui::PushID("StateInspector");
			const std::string oldName = state.name;
			if (EditStringProperty("Name", state.name))
			{
				const bool duplicate = state.name.empty() || std::any_of(n->m_States.begin(), n->m_States.end(),
					[&](const AnimatorState& candidate) { return &candidate != &state && candidate.name == state.name; });
				if (duplicate)
				{
					state.name = oldName;
					m_LastError = "State names must be unique and non-empty";
				}
				else
				{
					if (n->m_DefaultStateName == oldName) n->m_DefaultStateName = state.name;
					for (AnimatorTransition& transition : n->m_Transitions)
					{
						if (transition.fromState == oldName) transition.fromState = state.name;
						if (transition.toState == oldName) transition.toState = state.name;
					}
					m_EditState->isDirty = true;
					m_LastError.clear();
				}
			}
			if (ImGui::Checkbox("Conduit", &state.conduit))
			{
				if (state.conduit) { state.clipName.clear(); state.poseNodeId = -1; }
				else state.entryConditionParameter.clear();
				m_EditState->isDirty = true;
			}
			if (state.conduit && EditStringProperty("Entry Bool Parameter", state.entryConditionParameter)) m_EditState->isDirty = true;
			if (chooseClip("Clip", state.clipName)) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Speed", [&] { return ImGui::DragFloat("Speed", &state.speed, 0.01f); })) m_EditState->isDirty = true;
			if (EditStringProperty("Speed Parameter", state.speedParameter)) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Pose Node Id", [&] { return ImGui::InputInt("Pose Node Id", &state.poseNodeId); })) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Always Reset On Entry", &state.alwaysResetOnEntry)) m_EditState->isDirty = true;
			if (EditStringProperty("Entered Event", state.enteredEvent)) m_EditState->isDirty = true;
			if (EditStringProperty("Left Event", state.leftEvent)) m_EditState->isDirty = true;
			if (EditStringProperty("Fully Blended Event", state.fullyBlendedEvent)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Loop", &state.loop)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Root Motion", &state.rootMotion)) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Start Time", [&] { return ImGui::DragFloat("Start Time", &state.startTime, 0.01f, 0.0f); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("End Time (-1 = Clip End)", [&] { return ImGui::DragFloat("End Time (-1 = Clip End)", &state.endTime, 0.01f, -1.0f); })) m_EditState->isDirty = true;
			if (ImGui::RadioButton("Default State", n->m_DefaultStateName == state.name))
			{
				n->m_DefaultStateName = state.name;
				m_EditState->isDirty = true;
			}
			if (ImGui::SmallButton("Delete State"))
			{
				const std::string removed = state.name;
				n->m_States.erase(n->m_States.begin() + m_SelectedStateIndex);
				n->m_Transitions.erase(std::remove_if(n->m_Transitions.begin(), n->m_Transitions.end(),
					[&](const AnimatorTransition& transition)
					{ return transition.fromState == removed || transition.toState == removed; }), n->m_Transitions.end());
				if (n->m_DefaultStateName == removed)
					n->m_DefaultStateName = n->m_States.empty() ? "" : n->m_States.front().name;
				m_SelectedStateIndex = n->m_States.empty() ? -1
					: std::min(m_SelectedStateIndex, static_cast<int>(n->m_States.size()) - 1);
				m_SelectedTransitionIndex = -1;
				m_EditState->isDirty = true;
				ImGui::PopID();
				break;
			}
			ImGui::PopID();
		}

		VansEditorWidgets::GroupHeader("Transitions");
		{
			const VansEditorWidgets::VansPanelIdentity originalIdentity;
			const float rows = static_cast<float>(std::clamp<size_t>(n->m_Transitions.size(), 1, 6));
			ImGui::BeginChild("##transitions-list", ImVec2(0, rows * ImGui::GetTextLineHeightWithSpacing() +
				ImGui::GetStyle().WindowPadding.y * 2), true);
			{
				VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
				for (int index = 0; index < static_cast<int>(n->m_Transitions.size()); ++index)
				{
					const AnimatorTransition& transition = n->m_Transitions[index];
					const std::string label = transition.fromState + " -> " + transition.toState;
					ImGui::PushID(index + 9100);
					if (ImGui::Selectable(label.c_str(), m_SelectedTransitionIndex == index))
					{
						m_SelectedTransitionIndex = index;
						m_SelectedConditionIndex = -1;
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
		}
		if (!n->m_States.empty() && ImGui::SmallButton("+ Transition"))
		{
			AnimatorTransition transition;
			transition.fromState = n->m_States.front().name;
			transition.toState = n->m_States.size() > 1 ? n->m_States[1].name : n->m_States.front().name;
			n->m_Transitions.push_back(std::move(transition));
			m_SelectedTransitionIndex = static_cast<int>(n->m_Transitions.size()) - 1;
			m_EditState->isDirty = true;
		}
		m_SelectedTransitionIndex = std::clamp(m_SelectedTransitionIndex, -1,
			static_cast<int>(n->m_Transitions.size()) - 1);
		if (m_SelectedTransitionIndex >= 0)
		{
			AnimatorTransition& transition = n->m_Transitions[m_SelectedTransitionIndex];
			if (EditStringProperty("Start Event", transition.startEvent)) m_EditState->isDirty = true;
			if (EditStringProperty("End Event", transition.endEvent)) m_EditState->isDirty = true;
			if (EditStringProperty("Interrupt Event", transition.interruptEvent)) m_EditState->isDirty = true;
			ImGui::PushID("TransitionInspector");
			if (chooseState("From", transition.fromState, true)) m_EditState->isDirty = true;
			if (chooseState("To", transition.toState, false)) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Blend Duration", [&] { return ImGui::DragFloat("Blend Duration", &transition.blendDuration, 0.01f, 0.0f); })) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Require Fully Blended Source", &transition.requireSourceFullyBlended)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Wait For Relevant Clip End", &transition.requireRelevantClipFinished)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Inertialization", &transition.inertialization)) m_EditState->isDirty = true;
			if (ImGui::Button("Use Cubic Blend"))
			{
				transition.blendCurve = { {0, 0, 0, 0}, {1, 1, 0, 0} };
				m_EditState->isDirty = true;
			}
			VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Use Linear Blend").x + ImGui::GetStyle().FramePadding.x*2);
			if (ImGui::Button("Use Linear Blend")) { transition.blendCurve.clear(); m_EditState->isDirty = true; }
			for (size_t keyIndex = 0; keyIndex < transition.blendCurve.size(); ++keyIndex)
			{
				ImGui::PushID(static_cast<int>(keyIndex));
				auto& key = transition.blendCurve[keyIndex];
				if (VansEditorWidgets::PropertyRow("Time", [&] { return ImGui::DragFloat("Time", &key.time, 0.01f, 0, 1); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Value", [&] { return ImGui::DragFloat("Value", &key.value, 0.01f); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Arrive Tangent", [&] { return ImGui::DragFloat("Arrive Tangent", &key.arriveTangent, 0.01f); })) m_EditState->isDirty = true;
				if (VansEditorWidgets::PropertyRow("Leave Tangent", [&] { return ImGui::DragFloat("Leave Tangent", &key.leaveTangent, 0.01f); })) m_EditState->isDirty = true;
				ImGui::PopID();
			}
			if (ImGui::TreeNode("Duration Scale Curve"))
			{
				if (ImGui::Button("Use Hermite Duration Scaling")) { transition.durationScaleCurve = {{0,0,5.0f/3,5.0f/3},{1,1,5.0f/3,5.0f/3}}; m_EditState->isDirty = true; }
				if (ImGui::Button("Use Linear Duration Scaling")) { transition.durationScaleCurve.clear(); m_EditState->isDirty = true; }
				for (size_t i=0;i<transition.durationScaleCurve.size();++i)
				{
					ImGui::PushID(static_cast<int>(i)); auto& key=transition.durationScaleCurve[i];
					if (VansEditorWidgets::PropertyRow("Time", [&] { return ImGui::DragFloat("Time",&key.time,.01f,0,1); })) m_EditState->isDirty=true;
					if (VansEditorWidgets::PropertyRow("Value", [&] { return ImGui::DragFloat("Value",&key.value,.01f,0,1); })) m_EditState->isDirty=true;
					if (VansEditorWidgets::PropertyRow("Arrive Tangent", [&] { return ImGui::DragFloat("Arrive Tangent",&key.arriveTangent,.01f); })) m_EditState->isDirty=true;
					if (VansEditorWidgets::PropertyRow("Leave Tangent", [&] { return ImGui::DragFloat("Leave Tangent",&key.leaveTangent,.01f); })) m_EditState->isDirty=true;
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			if (ImGui::TreeNode("Bone Blend Factors"))
			{
				for (auto it = transition.boneBlendFactors.begin(); it != transition.boneBlendFactors.end();)
				{
					ImGui::PushID(it->first.c_str());
					if (VansEditorWidgets::PropertyRow(it->first.c_str(), [&] { return ImGui::DragFloat(it->first.c_str(), &it->second, 0.01f, 0.00001f, 100.0f); })) m_EditState->isDirty = true;
					VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x*2);
					const bool remove = ImGui::SmallButton("Remove");
					ImGui::PopID();
					if (remove) { it = transition.boneBlendFactors.erase(it); m_EditState->isDirty = true; }
					else ++it;
				}
				ImGui::TreePop();
			}
			if (ImGui::Checkbox("Has Exit Time", &transition.hasExitTime)) m_EditState->isDirty = true;
			if (transition.hasExitTime && VansEditorWidgets::PropertyRow("Exit Time", [&] { return ImGui::SliderFloat("Exit Time", &transition.exitTime, 0.0f, 1.0f); })) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Automatic Remaining Time", &transition.automaticRemainingTime)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("Match Any Condition (OR)", &transition.matchAnyCondition)) m_EditState->isDirty = true;
			VansEditorWidgets::GroupHeader("Conditions");
			{
				const VansEditorWidgets::VansPanelIdentity originalIdentity;
				const float rows = static_cast<float>(std::clamp<size_t>(transition.conditions.size(), 1, 4));
				ImGui::BeginChild("##conditions-list", ImVec2(0, rows * ImGui::GetTextLineHeightWithSpacing() +
					ImGui::GetStyle().WindowPadding.y * 2), true);
				{
					VansEditorWidgets::VansPanelIdentityScope identity(originalIdentity);
					for (int index = 0; index < static_cast<int>(transition.conditions.size()); ++index)
					{
						ImGui::PushID(index + 10100);
						const std::string label = transition.conditions[index].paramName.empty()
							? "(unbound)" : transition.conditions[index].paramName;
						if (ImGui::Selectable(label.c_str(), m_SelectedConditionIndex == index))
							m_SelectedConditionIndex = index;
						ImGui::PopID();
					}
				}
				ImGui::EndChild();
			}
			if (ImGui::SmallButton("+ Condition"))
			{
				TransitionCondition condition;
				for (const AnimatorParameter& parameter : m_EditState->parameters)
					if (parameter.type != AnimatorParamType::Vector3 && parameter.type != AnimatorParamType::Quaternion)
					{
						condition.paramName = parameter.name;
						break;
					}
				transition.conditions.push_back(std::move(condition));
				m_SelectedConditionIndex = static_cast<int>(transition.conditions.size()) - 1;
				m_EditState->isDirty = true;
			}
			m_SelectedConditionIndex = std::clamp(m_SelectedConditionIndex, -1,
				static_cast<int>(transition.conditions.size()) - 1);
			if (m_SelectedConditionIndex >= 0)
			{
				TransitionCondition& condition = transition.conditions[m_SelectedConditionIndex];
				int conditionSource = static_cast<int>(condition.source);
				if (VansEditorWidgets::PropertyRow("Source", [&] { return ImGui::Combo("Source", &conditionSource, "Parameter\0Machine Weight\0State Elapsed Time\0"); }))
				{
					condition.source = static_cast<AnimatorConditionSource>(conditionSource);
					condition.paramName.clear(); condition.machineNodeId = -1;
					m_EditState->isDirty = true;
				}
				if (condition.source != AnimatorConditionSource::Parameter
					&& VansEditorWidgets::PropertyRow("Machine Node (-1: current)", [&] { return ImGui::InputInt("Machine Node (-1: current)", &condition.machineNodeId); })) m_EditState->isDirty = true;
				if (condition.source == AnimatorConditionSource::Parameter)
				{
					if (auto combo = VansEditorWidgets::VansPropertyCombo("Parameter", condition.paramName.empty() ? "(none)" : condition.paramName.c_str()))
					{
						for (const AnimatorParameter& parameter : m_EditState->parameters)
						{
							if (parameter.type == AnimatorParamType::Vector3 || parameter.type == AnimatorParamType::Quaternion) continue;
							if (ImGui::Selectable(parameter.name.c_str(), parameter.name == condition.paramName))
							{
								condition.paramName = parameter.name;
								condition.op = CompareOp::Equal;
								m_EditState->isDirty = true;
							}
						}
					}
				}
				const auto parameter = std::find_if(m_EditState->parameters.begin(), m_EditState->parameters.end(),
					[&](const AnimatorParameter& value) { return value.name == condition.paramName; });
				const bool boolean = condition.source == AnimatorConditionSource::Parameter && parameter != m_EditState->parameters.end()
					&& (parameter->type == AnimatorParamType::Bool || parameter->type == AnimatorParamType::Trigger);
				int operation = static_cast<int>(condition.op);
				if (boolean)
				{
					operation = condition.op == CompareOp::NotEqual ? 1 : 0;
					if (VansEditorWidgets::PropertyRow("Operation", [&] { return ImGui::Combo("Operation", &operation, "Equal\0Not Equal\0"); }))
					{
						condition.op = operation == 0 ? CompareOp::Equal : CompareOp::NotEqual;
						m_EditState->isDirty = true;
					}
					if (ImGui::Checkbox("Value", &condition.boolVal)) m_EditState->isDirty = true;
				}
				else
				{
					if (VansEditorWidgets::PropertyRow("Operation", [&] { return ImGui::Combo("Operation", &operation, ">\0<\0==\0!=\0>=\0<=\0abs >=\0abs <\0"); }))
					{
						condition.op = static_cast<CompareOp>(operation);
						m_EditState->isDirty = true;
					}
					if (parameter != m_EditState->parameters.end() && parameter->type == AnimatorParamType::Int)
					{
						if (VansEditorWidgets::PropertyRow("Value", [&] { return ImGui::InputInt("Value", &condition.intVal); })) m_EditState->isDirty = true;
					}
					else if (VansEditorWidgets::PropertyRow("Value", [&] { return ImGui::DragFloat("Value", &condition.floatVal, 0.01f); })) m_EditState->isDirty = true;
				}
				if (ImGui::SmallButton("Delete Condition"))
				{
					transition.conditions.erase(transition.conditions.begin() + m_SelectedConditionIndex);
					m_SelectedConditionIndex = -1;
					m_EditState->isDirty = true;
				}
			}
			if (ImGui::SmallButton("Delete Transition"))
			{
				n->m_Transitions.erase(n->m_Transitions.begin() + m_SelectedTransitionIndex);
				m_SelectedTransitionIndex = -1;
				m_SelectedConditionIndex = -1;
				m_EditState->isDirty = true;
			}
			ImGui::PopID();
		}
		break;
	}
	case VansAnimGraphNodeType::MotionMatching:
	{
		auto* n = static_cast<AnimGraphMotionMatchingNode*>(node);
		if (ImGui::Checkbox("Fallback Input", &n->m_EnableFallbackInput)) m_EditState->isDirty = true;
		ImGui::Text("Runtime Param: UseMotionMatching");
		break;
	}
	case VansAnimGraphNodeType::Slot:
	{
		auto* n = static_cast<AnimGraphSlotNode*>(node);
		const std::string previousSlotId = n->m_SlotId;
		if (EditStringProperty("Slot ID", n->m_SlotId))
		{
			for (VansAnimationSlotDefinition& slot : m_AssetData->slots)
				if (slot.id == previousSlotId && slot.layerId == m_EditState->selectedLayerId)
				{
					slot.id = n->m_SlotId;
					m_EditState->selectedSlotId = n->m_SlotId;
					break;
				}
			m_EditState->isDirty = true;
		}
		if (ImGui::Checkbox("Fallback Input", &n->m_EnableFallbackInput)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Linear Rotation Blend", &n->m_LinearRotationBlend)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::Goal:
	{
		auto* n = static_cast<AnimGraphGoalNode*>(node);
		if (editGoal("Goal Definition", n->m_Goal)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::AimConstraint:
	{
		auto* n = static_cast<AnimGraphAimConstraintNode*>(node);
		if (EditStringProperty("Rig Chain ID", n->m_ChainId)) m_EditState->isDirty = true;
		int mode = static_cast<int>(n->m_AimSettings.mode);
		if (VansEditorWidgets::PropertyRow("Aim Mode", [&] { return ImGui::Combo("Aim Mode", &mode, "Look At Point\0Look At Direction\0Pitch Offset\0Weapon Ray\0"); }))
		{
			n->m_AimSettings.mode = static_cast<Vans::EditorAPI::AnimationAimConstraintMode>(mode);
			m_EditState->isDirty = true;
		}
		if (mode == 0 || mode == 3)
		{
			if (editGoal("Aim Target", n->m_Target)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("World Space Point",&n->m_TargetIsWorldSpace)) m_EditState->isDirty = true;
		}
		else
		{
			if (EditStringProperty("Direction Parameter", n->m_DirectionParameter)) m_EditState->isDirty = true;
			if (EditStringProperty("Direction Weight Parameter", n->m_DirectionWeightParameter)) m_EditState->isDirty = true;
			if (ImGui::Checkbox("World Space Direction", &n->m_DirectionIsWorldSpace)) m_EditState->isDirty = true;
		}
		if (mode == 2 && EditStringProperty("Pivot Bone (optional)", n->m_PivotBone)) m_EditState->isDirty = true;
		if (mode == 3)
		{
			if (EditStringProperty("Weapon Geometry Bone", n->m_GeometryBone)) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Muzzle Local", [&] { return ImGui::DragFloat3("Muzzle Local", &n->m_AimSettings.muzzleLocal.x, 0.01f); })) m_EditState->isDirty = true;
			if (VansEditorWidgets::PropertyRow("Barrel Local", [&] { return ImGui::DragFloat3("Barrel Local", &n->m_AimSettings.barrelLocal.x, 0.01f); })) m_EditState->isDirty = true;
		}
		if (VansEditorWidgets::PropertyRow("Yaw Min / Max", [&] { return ImGui::DragFloat2("Yaw Min / Max", &n->m_AimSettings.minYawDegrees, 0.5f, -180.0f, 180.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Pitch Min / Max", [&] { return ImGui::DragFloat2("Pitch Min / Max", &n->m_AimSettings.minPitchDegrees, 0.5f, -180.0f, 180.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Angular Speed", [&] { return ImGui::DragFloat("Max Angular Speed", &n->m_AimSettings.maxAngularSpeedDegrees, 1.0f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &n->m_AimSettings.weight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Target Half-Life", [&] { return ImGui::DragFloat("Target Half-Life", &n->m_TargetHalfLife, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::Grounding:
	{
		auto* n = static_cast<AnimGraphGroundingNode*>(node);
		auto& settings = n->m_GroundingSettings;
		if (editStringList("Rig Contact IDs", settings.contacts)) m_EditState->isDirty = true;
		if (EditStringProperty("Physics Query Profile", settings.query.profile)) m_EditState->isDirty = true;
		if (EditStringProperty("Plant Signal", settings.plantSignal)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Probe Start", [&] { return ImGui::DragFloat("Probe Start", &settings.query.startDistanceAgainstApproach, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Probe End", [&] { return ImGui::DragFloat("Probe End", &settings.query.endDistanceAlongApproach, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Step Up", [&] { return ImGui::DragFloat("Max Step Up", &settings.query.maxStepUp, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Step Down", [&] { return ImGui::DragFloat("Max Step Down", &settings.query.maxStepDown, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Slope", [&] { return ImGui::SliderFloat("Max Slope", &settings.query.maxSlopeDegrees, 0.0f, 89.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Plane Residual", [&] { return ImGui::DragFloat("Max Plane Residual", &settings.query.maxPlaneResidual, 0.001f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Normal Deviation", [&] { return ImGui::SliderFloat("Max Normal Deviation", &settings.query.maxNormalDeviationDegrees, 0.0f, 89.0f); })) m_EditState->isDirty = true;
		VansEditorWidgets::GroupHeader("Contact Alignment");
		if (VansEditorWidgets::PropertyRow("Full Contact Height", [&] { return ImGui::DragFloat("Full Contact Height", &settings.alignment.fullContactHeight, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Contact Fade Height", [&] { return ImGui::DragFloat("Contact Fade Height", &settings.alignment.contactFadeHeight, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Normal Half-Life", [&] { return ImGui::DragFloat("Normal Half-Life", &settings.alignment.normalHalfLife, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Rotation Weight", [&] { return ImGui::SliderFloat("Rotation Weight", &settings.alignment.rotationWeight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		VansEditorWidgets::GroupHeader("Plant Lock");
		if (ImGui::Checkbox("Lock Enabled", &settings.plant.lockEnabled)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Enter Phase", [&] { return ImGui::SliderFloat("Enter Phase", &settings.plant.enterPhase, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Exit Phase", [&] { return ImGui::SliderFloat("Exit Phase", &settings.plant.exitPhase, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Unplant Distance", [&] { return ImGui::DragFloat("Unplant Distance", &settings.plant.unplantDistance, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Replant Distance", [&] { return ImGui::DragFloat("Replant Distance", &settings.plant.replantDistance, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Unplant Angle", [&] { return ImGui::SliderFloat("Unplant Angle", &settings.plant.unplantAngleDegrees, 0.0f, 90.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Replant Angle", [&] { return ImGui::SliderFloat("Replant Angle", &settings.plant.replantAngleDegrees, 0.0f, 90.0f); })) m_EditState->isDirty = true;
		int pivot = static_cast<int>(settings.plant.pivot);
		if (VansEditorWidgets::PropertyRow("Plant Pivot", [&] { return ImGui::Combo("Plant Pivot", &pivot, "Heel\0Ball\0Ankle\0"); }))
		{
			settings.plant.pivot = static_cast<AnimationPlantPivot>(pivot);
			m_EditState->isDirty = true;
		}
		if (VansEditorWidgets::PropertyRow("Lock Weight Half-Life", [&] { return ImGui::DragFloat("Lock Weight Half-Life", &settings.plant.weightHalfLife, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		VansEditorWidgets::GroupHeader("Pelvis");
		if (VansEditorWidgets::PropertyRow("Max Up Offset", [&] { return ImGui::DragFloat("Max Up Offset", &settings.pelvis.maxUpOffset, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Down Offset", [&] { return ImGui::DragFloat("Max Down Offset", &settings.pelvis.maxDownOffset, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Horizontal Offset", [&] { return ImGui::DragFloat("Max Horizontal Offset", &settings.pelvis.maxHorizontalOffset, 0.01f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Pelvis Half-Life", [&] { return ImGui::DragFloat("Pelvis Half-Life", &settings.pelvis.halfLife, 0.005f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &settings.weight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::LimbIK:
	{
		auto* n = static_cast<AnimGraphLimbIKNode*>(node);
		if (editStringList("Rig Chain IDs", n->m_ChainIds)) m_EditState->isDirty = true;
		int mode = static_cast<int>(n->m_LimbSettings.tipRotationMode);
		if (VansEditorWidgets::PropertyRow("Tip Rotation", [&] { return ImGui::Combo("Tip Rotation", &mode, "Preserve Input\0Match Goal\0Follow Chain\0"); }))
		{
			n->m_LimbSettings.tipRotationMode = static_cast<AnimationLimbTipRotationMode>(mode);
			m_EditState->isDirty = true;
		}
		if (VansEditorWidgets::PropertyRow("Position Tolerance", [&] { return ImGui::DragFloat("Position Tolerance", &n->m_LimbSettings.positionTolerance, 0.0001f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &n->m_LimbSettings.weight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Commit Clamped Pose", &n->m_LimbSettings.commitClampedPose)) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Linear Pose Blend", &n->m_LimbSettings.linearPoseBlend)) m_EditState->isDirty = true;
		break;
	}
	case VansAnimGraphNodeType::PoseCheckpoint:
		if (EditStringProperty("Checkpoint", node->m_CheckpointId) | editStringList("Captured Bones", node->m_CheckpointBones)) m_EditState->isDirty = true;
		break;
	case VansAnimGraphNodeType::SplineIK:
	{
		if (EditStringProperty("Spline Rig Chain", node->m_SplineChainId)) m_EditState->isDirty = true;
		auto& settings = node->m_SplineSettings;
		bool changed = VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &settings.weight, 0, 1); });
		changed |= editParameterBinding("Weight Parameter", node->m_SplineWeightParameter, AnimatorParamType::Float);
		changed |= VansEditorWidgets::PropertyRow("Roll (degrees)", [&] { return ImGui::DragFloat("Roll (degrees)", &settings.rollDegrees, 1); });
		changed |= editParameterBinding("Roll Parameter", node->m_RollParameter, AnimatorParamType::Float);
		changed |= VansEditorWidgets::PropertyRow("Start Twist (degrees)", [&] { return ImGui::DragFloat("Start Twist (degrees)", &settings.startTwistDegrees, 1); });
		changed |= editParameterBinding("Start Twist Parameter", node->m_StartTwistParameter, AnimatorParamType::Float);
		changed |= VansEditorWidgets::PropertyRow("End Twist (degrees)", [&] { return ImGui::DragFloat("End Twist (degrees)", &settings.endTwistDegrees, 1); });
		changed |= editParameterBinding("End Twist Parameter", node->m_EndTwistParameter, AnimatorParamType::Float);
		changed |= VansEditorWidgets::PropertyRow("Position Tolerance", [&] { return ImGui::DragFloat("Position Tolerance", &settings.positionTolerance, .0001f); });
		ImGui::TextWrapped(u8"根位置自动取输入骨链；最后一点是路径延续点，不保证尖端到达。点权重的最小值影响整条约束。多圈扭转请在满权重下执行，再解扭退出。");
		for (std::size_t i = 0; i < node->m_ControlPoints.size(); ++i)
		{
			ImGui::PushID(static_cast<int>(i) + 87000);
			const auto label = "Point " + std::to_string(i + 1);
			changed |= editGoal(label.c_str(), node->m_ControlPoints[i], true);
			if (i && ImGui::SmallButton("Move Up"))
			{ std::swap(node->m_ControlPoints[i], node->m_ControlPoints[i - 1]); changed = true; }
			if (i + 1 < node->m_ControlPoints.size() && ImGui::SmallButton("Move Down"))
			{ std::swap(node->m_ControlPoints[i], node->m_ControlPoints[i + 1]); changed = true; }
			if (ImGui::SmallButton("Remove Point"))
			{ node->m_ControlPoints.erase(node->m_ControlPoints.begin() + i); changed = true; ImGui::PopID(); break; }
			ImGui::PopID();
		}
		ImGui::BeginDisabled(node->m_ControlPoints.size() >= 15);
		if (ImGui::Button("Add Control Point")) { node->m_ControlPoints.emplace_back(); changed = true; }
		ImGui::EndDisabled();
		m_EditState->isDirty |= changed;
		break;
	}
	case VansAnimGraphNodeType::RotationDistribution:
		if (EditStringProperty("Rig Rotation Profile", node->m_RotationProfileId)) m_EditState->isDirty = true;
		ImGui::TextWrapped("Connect after position IK. Rig defines the segment, recipients and limits; Goal supplies rotation and activation.");
		break;
	case VansAnimGraphNodeType::ChainIK:
	{
		auto* n = static_cast<AnimGraphChainIKNode*>(node);
		if (editStringList("Rig Chain IDs", n->m_ChainIds)) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Max Iterations", [&] { return ImGui::InputInt("Max Iterations", &n->m_ChainSettings.maxIterations); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Position Tolerance", [&] { return ImGui::DragFloat("Position Tolerance", &n->m_ChainSettings.positionTolerance, 0.0001f, 0.0f); })) m_EditState->isDirty = true;
		if (VansEditorWidgets::PropertyRow("Weight", [&] { return ImGui::SliderFloat("Weight", &n->m_ChainSettings.weight, 0.0f, 1.0f); })) m_EditState->isDirty = true;
		if (ImGui::Checkbox("Commit Clamped Pose", &n->m_ChainSettings.commitClampedPose)) m_EditState->isDirty = true;
		break;
	}
	default:
		ImGui::TextDisabled("No editable properties.");
		break;
	}
}
void VansAnimGraphEditorWindow::SyncSelection()
{
	if (!ne::HasSelectionChanged()) return;
	const int previousNode = m_EditState->selectedNodeId;
	m_EditState->selectedNodeId = -1;
	m_EditState->selectedLinkId = -1;
	int selCount = ne::GetSelectedObjectCount();
	if (selCount > 0)
	{
		std::vector<ne::NodeId> selectedNodes(selCount);
		int count = ne::GetSelectedNodes(selectedNodes.data(), selCount);
		if (count > 0)
			m_EditState->selectedNodeId = (int)selectedNodes[0].Get();
		std::vector<ne::LinkId> selectedLinks(selCount);
		int linkCount = ne::GetSelectedLinks(selectedLinks.data(), selCount);
		if (linkCount > 0)
			m_EditState->selectedLinkId = (int)selectedLinks[0].Get() - 1000000;
	}
	if (m_EditState->selectedNodeId >= 0 && previousNode != m_EditState->selectedNodeId &&
		m_InspectorRequest != InspectorSection::Document)
		m_InspectorRequest = InspectorSection::Node;
}
// ============================================================================
//  AnimGraph layout
// ============================================================================
void VansAnimGraphEditorWindow::ApplyNodePositions()
{
	if (!m_TargetGraph) return;
	m_NodeLayoutScale = VansEditorTheme::ContentScale();
	m_NodeCanvasPositions.clear();
	for (auto& [id, node] : m_TargetGraph->GetNodes())
	{
		ne::SetNodePosition(
			AnimGraphIds::MakeNodeId(id),
			ImVec2(node->m_EditorLayout.x * m_NodeLayoutScale, node->m_EditorLayout.y * m_NodeLayoutScale));
		m_NodeCanvasPositions[id] = ne::GetNodePosition(AnimGraphIds::MakeNodeId(id));
	}
}
void VansAnimGraphEditorWindow::ReadNodePositions()
{
	if (!m_TargetGraph || m_EditState->needsInitialLayout) return;
	for (auto& [id, node] : m_TargetGraph->GetNodes())
	{
		ImVec2 pos = ne::GetNodePosition(AnimGraphIds::MakeNodeId(id));
		const auto previous = m_NodeCanvasPositions.find(id);
		if (previous == m_NodeCanvasPositions.end()) continue;
		const ImVec2 delta(pos.x - previous->second.x, pos.y - previous->second.y);
		if (std::fabs(delta.x) > 0.01f || std::fabs(delta.y) > 0.01f)
		{
			m_EditState->isDirty = true;
			node->m_EditorLayout.x += delta.x / m_NodeLayoutScale;
			node->m_EditorLayout.y += delta.y / m_NodeLayoutScale;
			previous->second = pos;
		}
	}
}
// ============================================================================
// ============================================================================
// ============================================================================
bool VansAnimGraphEditorWindow::HasDocumentConflict() const
{
	return m_EditState->isDirty && m_Document &&
		m_DocumentStateId != m_Document->sourceDocument.CurrentStateId();
}

bool VansAnimGraphEditorWindow::CommitWorkingCopyToDocument()
{
	if (!m_EditState->isDirty)
		return true;
	if (!m_AssetData || !m_Document || !m_AnimationAPI)
	{
		m_LastError = "Animator authoring API is not available";
		return false;
	}
	if (HasDocumentConflict())
	{
		m_LastError = "The shared Animator changed. This draft has been kept.";
		return false;
	}
	m_AssetData->name = m_EditState->name;
	m_AssetData->parameters = m_EditState->parameters;
	m_AssetData->clipRefs = m_EditState->clipRefs;

	const auto encoded = m_AnimationAPI->EncodeAnimatorDocument(*m_AssetData);
	if (!encoded.success)
	{
		m_LastError = encoded.message;
		return false;
	}
	const nlohmann::json canonicalRoot = nlohmann::json::parse(encoded.canonicalJson);
	const Vans::AssetDocumentEditResult editResult = Vans::VansAssetDocumentEditService::ReplaceRoot(
		m_Document->sourceDocument,
		Vans::DecodeSerializedValueJson(canonicalRoot), m_DocumentStateId);
	if (!editResult && editResult.message != "Asset property is unchanged")
	{
		m_LastError = editResult.message;
		return false;
	}
	m_EditState->isDirty = false;
	m_DocumentStateId = m_Document->sourceDocument.CurrentStateId();
	m_LastError = editResult.previewError.empty() ? std::string{} : "Animator draft updated. " + editResult.previewError;
	return true;
}

bool VansAnimGraphEditorWindow::ReloadWorkingCopyFromDocument()
{
	if (!m_Document || !m_Document->sourceDocument.IsLoaded() || !m_AnimationAPI)
		return false;
	const nlohmann::json root = Vans::EncodeSerializedValueJson<nlohmann::json>(
		m_Document->sourceDocument.SerializedRootSnapshot());
	auto decoded = m_AnimationAPI->DecodeAnimatorDocument(root.dump());
	if (!decoded.success || !decoded.document)
	{
		m_LastError = decoded.message;
		return false;
	}
	auto reloaded = std::move(decoded.document);
	if (reloaded->layers.empty())
	{
		m_LastError = "Animator has no Base Layer";
		return false;
	}
	const std::string previousGraphId = m_ActiveGraphId;
	const std::string previousLayerId = m_EditState->selectedLayerId;
	const std::string previousGraphSetId = m_EditState->selectedGraphSetId;
	m_AssetData = std::move(reloaded);
	m_EditState->name = m_AssetData->name;
	m_EditState->parameters = m_AssetData->parameters;
	m_EditState->clipRefs = m_AssetData->clipRefs;
	m_EditState->selectedLayerId = previousLayerId.empty()
		? m_AssetData->layers.front().id : previousLayerId;
	m_EditState->selectedGraphSetId = previousGraphSetId.empty()
		? m_AssetData->defaultGraphSetId : previousGraphSetId;
	if (std::none_of(m_AssetData->graphSets.begin(), m_AssetData->graphSets.end(),
		[&](const auto& graphSet) { return graphSet.id == m_EditState->selectedGraphSetId; }))
		m_EditState->selectedGraphSetId = m_AssetData->defaultGraphSetId;
	if (std::none_of(m_AssetData->layers.begin(), m_AssetData->layers.end(),
		[&](const VansAnimationLayerDefinition& layer) { return layer.id == previousLayerId; }))
		m_EditState->selectedLayerId = m_AssetData->layers.front().id;
	if (std::none_of(m_AssetData->slots.begin(), m_AssetData->slots.end(),
		[&](const VansAnimationSlotDefinition& slot) { return slot.id == m_EditState->selectedSlotId; }))
		m_EditState->selectedSlotId.clear();
	auto resolveSelectedBindingGraph = [&]() -> std::string
	{
		for (const auto& graphSet : m_AssetData->graphSets)
			if (graphSet.id == m_EditState->selectedGraphSetId)
				for (const auto& binding : graphSet.bindings)
					if (binding.layerId == m_EditState->selectedLayerId && binding.enabled)
						return binding.graphId;
		return {};
	};
	m_ActiveGraphId = previousGraphId.empty() ? resolveSelectedBindingGraph() : previousGraphId;
	m_TargetGraph = m_AssetData->FindGraph(m_ActiveGraphId);
	if (!m_TargetGraph)
	{
		m_ActiveGraphId = resolveSelectedBindingGraph();
		m_TargetGraph = m_AssetData->FindGraph(m_ActiveGraphId);
	}
	if (m_NodeEditorCtx)
	{
		ScopedNodeEditorContext context(m_NodeEditorCtx);
		// 历史重载同步清空节点库选择，之后单击原节点仍能触发属性选择。
		ne::ClearSelection();
	}
	m_EditState->selectedNodeId = -1;
	m_EditState->selectedLinkId = -1;
	m_EditState->needsInitialLayout = true;
	m_EditState->isDirty = false;
	m_DocumentStateId = m_Document->sourceDocument.CurrentStateId();
	m_NavigationStack.clear();
	m_LastError.clear();
	return m_TargetGraph != nullptr;
}

bool VansAnimGraphEditorWindow::Undo()
{
	if (!m_Document)
		return false;
	if (m_EditState->isDirty && !CommitWorkingCopyToDocument())
	{
		// 校验失败时 Undo 恢复最新有效快照。共享文档发生冲突时保留当前草稿。
		return !HasDocumentConflict() && ReloadWorkingCopyFromDocument();
	}
	const Vans::AssetDocumentEditResult result =
		Vans::VansAssetDocumentEditService::Undo(m_Document->sourceDocument);
	if (!result)
	{
		m_LastError = result.message;
		return false;
	}
	if (!ReloadWorkingCopyFromDocument()) return false;
	if (!result.previewError.empty()) m_LastError = "Animator history applied. " + result.previewError;
	return true;
}

bool VansAnimGraphEditorWindow::Redo()
{
	if (!m_Document)
		return false;
	if (m_EditState->isDirty && !CommitWorkingCopyToDocument())
		return false;
	const Vans::AssetDocumentEditResult result =
		Vans::VansAssetDocumentEditService::Redo(m_Document->sourceDocument);
	if (!result)
	{
		m_LastError = result.message;
		return false;
	}
	if (!ReloadWorkingCopyFromDocument()) return false;
	if (!result.previewError.empty()) m_LastError = "Animator history applied. " + result.previewError;
	return true;
}

bool VansAnimGraphEditorWindow::Save(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (!m_EditState->isDirty && (!m_Document || !m_Document->IsDirty()))
		return true;
	if (m_EditState->isDirty)
	{
		if (!m_AssetData || !m_TargetGraph || !m_Document)
		{
			m_LastError = "Animator document is not available";
			return false;
		}
		if (!HasDocumentConflict() && m_NodeEditorCtx)
		{
			ScopedNodeEditorContext context(m_NodeEditorCtx);
			ReadNodePositions();
		}
		if (!CommitWorkingCopyToDocument())
			return false;
	}

	const auto saved = Vans::VansEditorAssetSaveService::Get().SaveAsset(editorAPI, m_Document);
	if (!saved)
	{
		m_LastError = saved.message.empty() ? "Animator save failed" : saved.message;
		VANS_LOG_ERROR("[AnimGraphEditor] Save failed: " << m_LastError);
		return false;
	}
	m_LastError = saved.previewError.empty() ? std::string{} : "Animator saved. " + saved.previewError;
	return true;
}
