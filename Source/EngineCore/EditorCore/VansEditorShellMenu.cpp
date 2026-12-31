#include "VansEditorShellMenu.h"
#include "VansEditorWidgets.h"
#include "VansEditorConfiguration.h"

#include "imgui.h"

namespace
{
	using namespace VansGraphics;

	void Execute(
		const VansEditorShellMenu::CommandHandler& handler,
		VansEditorShellCommandType type)
	{
		if (handler)
			handler({ type });
	}

	void DrawAssetGroup(
		VansEditorAssetMenuGroup group,
		const VansEditorShellMenu::CommandHandler& handler)
	{
		for (const VansEditorAssetMenuEntry& entry :
			VansEditorShellMenu::AssetCreationEntries())
		{
			if (entry.group != group)
				continue;
			if (ImGui::MenuItem(entry.label.data()) && handler)
			{
				VansEditorShellCommand command;
				command.type = VansEditorShellCommandType::CreateAsset;
				command.assetCreationKind = entry.kind;
				handler(command);
			}
		}
	}

	void DrawWorkspaceChoices(VansEditorWorkspace active, VansEditorWorkspaceRequest& request, bool menu)
	{
		for (unsigned index = 0; index < static_cast<unsigned>(VansEditorWorkspace::Count); ++index)
		{
			const auto workspace = static_cast<VansEditorWorkspace>(index);
			const char* label = VansEditorWorkspaces::Label(workspace);
			const bool selected = workspace == active;
			const bool activate = menu
				? ImGui::MenuItem(label, nullptr, selected)
				: ImGui::Selectable(label, selected);
			if (activate)
				request.activate = workspace;
			if (!menu && selected)
				ImGui::SetItemDefaultFocus();
		}
	}

	void DrawWindowGroup(
		VansEditorWindowMenuGroup group,
		VansEditorWindowCatalog& catalog,
		const VansEditorShellMenuState& state)
	{
		for (const VansEditorWindowDescriptor& descriptor : VansEditorWindowCatalog::All())
		{
			if (descriptor.menuGroup != group)
				continue;
			const bool available =
				(descriptor.id != VansEditorWindowId::ReflectionProbe ||
					state.reflectionProbeWindowAvailable) &&
				(descriptor.id != VansEditorWindowId::GI || state.giWindowAvailable);
			if (!available)
				ImGui::BeginDisabled();
			ImGui::MenuItem(descriptor.menuLabel.data(), nullptr,
				catalog.OpenState(descriptor.id));
			if (!available)
				ImGui::EndDisabled();
		}
	}
}

const std::array<VansGraphics::VansEditorAssetMenuEntry, 21>&
VansGraphics::VansEditorShellMenu::AssetCreationEntries()
{
	using Kind = Vans::EditorAPI::ProjectAssetCreationKind;
	static constexpr std::array<VansEditorAssetMenuEntry, 21> entries = {{
		{ "Timeline", VansEditorAssetMenuGroup::Root, Kind::Timeline },
		{ "Action", VansEditorAssetMenuGroup::GameplayAction, Kind::ActionDefinition },
		{ "Action Set", VansEditorAssetMenuGroup::GameplayAction, Kind::ActionSet },
		{ "Effect", VansEditorAssetMenuGroup::GameplayAction, Kind::GameplayEffect },
		{ "Cue", VansEditorAssetMenuGroup::GameplayAction, Kind::GameplayCue },
		{ "Attribute Set", VansEditorAssetMenuGroup::GameplayAction, Kind::AttributeSet },
		{ "Targeting Policy", VansEditorAssetMenuGroup::GameplayAction, Kind::TargetingPolicy },
		{ "Tag Tree", VansEditorAssetMenuGroup::GameplayAction, Kind::GameplayTagTree },
		{ "Payload Schema", VansEditorAssetMenuGroup::GameplayAction, Kind::PayloadSchema },
		{ "Action Graph", VansEditorAssetMenuGroup::GameplayAction, Kind::ActionGraph },
		{ "GAF Editor Layout", VansEditorAssetMenuGroup::GameplayAction, Kind::GAFEditorLayout },
		{ "Camera Rig", VansEditorAssetMenuGroup::GameplayAction, Kind::CameraRigProfile },
		{ "Camera Shake", VansEditorAssetMenuGroup::GameplayAction, Kind::CameraShakeProfile },
		{ "Skin Profile", VansEditorAssetMenuGroup::Rendering, Kind::SkinProfile },
		{ "Particle Effect", VansEditorAssetMenuGroup::Rendering, Kind::Particle },
		{ "Cloth Material", VansEditorAssetMenuGroup::Rendering, Kind::ClothMaterial },
		{ "Animator Controller", VansEditorAssetMenuGroup::Animation, Kind::AnimatorController },
		{ "Bone Mask", VansEditorAssetMenuGroup::Animation, Kind::BoneMask },
		{ "Reverb Preset", VansEditorAssetMenuGroup::Audio, Kind::AudioReverbPreset },
		{ "Bus Snapshot", VansEditorAssetMenuGroup::Audio, Kind::AudioBusSnapshot },
		{ "Ducking Rules", VansEditorAssetMenuGroup::Audio, Kind::AudioDuckingRules }
	}};
	return entries;
}

VansGraphics::VansEditorWorkspaceRequest VansGraphics::VansEditorShellMenu::Draw(
	const VansEditorShellMenuState& state,
	VansEditorWindowCatalog& windowCatalog,
	const CommandHandler& execute,
	const EmbeddedDraw& drawBuildMenu,
	const EmbeddedDraw& drawPlayToolbar)
{
	VansEditorWorkspaceRequest request;
	if (!ImGui::BeginMenuBar())
		return request;

	if (ImGui::BeginMenu(u8"文件"))
	{
		if (ImGui::MenuItem(u8"保存场景", "Ctrl+S", false, state.canSaveScene))
			Execute(execute, VansEditorShellCommandType::SaveScene);
		if (ImGui::MenuItem(u8"保存资源", nullptr, false, state.canSaveAsset))
			Execute(execute, VansEditorShellCommandType::SaveAsset);
		if (ImGui::MenuItem(u8"保存项目文档", nullptr, false,
			state.canSaveProjectDocuments))
		{
			Execute(execute, VansEditorShellCommandType::SaveProjectDocuments);
		}
		if (ImGui::MenuItem(u8"全部保存", "Ctrl+Shift+S", false, state.canSaveAll))
			Execute(execute, VansEditorShellCommandType::SaveAll);
		ImGui::Separator();
		if (ImGui::MenuItem(u8"退出"))
			Execute(execute, VansEditorShellCommandType::Exit);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(u8"编辑"))
	{
		if (ImGui::MenuItem(u8"撤销", "Ctrl+Z", false, state.canUndo))
			Execute(execute, VansEditorShellCommandType::Undo);
		if (ImGui::MenuItem(u8"重做", "Ctrl+Y", false, state.canRedo))
			Execute(execute, VansEditorShellCommandType::Redo);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(u8"视图"))
	{
		if (state.wireframeMode)
			ImGui::MenuItem(u8"线框", nullptr, state.wireframeMode);
		if (state.vehicleDebugGizmos)
			ImGui::MenuItem(u8"车辆调试线框", nullptr, state.vehicleDebugGizmos);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(u8"资源"))
	{
		const bool canCreateAssets = state.canCreateAssets && state.canCreateAssets();
		if (ImGui::BeginMenu(u8"创建", canCreateAssets))
		{
			DrawAssetGroup(VansEditorAssetMenuGroup::Root, execute);
			if (ImGui::BeginMenu("Gameplay Action"))
			{
				DrawAssetGroup(VansEditorAssetMenuGroup::GameplayAction, execute);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(u8"渲染"))
			{
				DrawAssetGroup(VansEditorAssetMenuGroup::Rendering, execute);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(u8"动画"))
			{
				DrawAssetGroup(VansEditorAssetMenuGroup::Animation, execute);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(u8"音频"))
			{
				DrawAssetGroup(VansEditorAssetMenuGroup::Audio, execute);
				ImGui::EndMenu();
			}
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}

	if (drawBuildMenu)
		drawBuildMenu();

	if (ImGui::BeginMenu(u8"窗口"))
	{
		request.restoreDefaults = ImGui::MenuItem(u8"恢复默认布局");
		ImGui::Separator();
		DrawWindowGroup(VansEditorWindowMenuGroup::General, windowCatalog, state);
		ImGui::Separator();
		if (ImGui::BeginMenu(u8"动画"))
		{
			bool previewOpen = state.sceneAnimationPreviewOpen;
			if (ImGui::MenuItem(u8"场景动画预览", nullptr, &previewOpen) &&
				state.sceneAnimationPreviewAvailable && execute)
			{
				VansEditorShellCommand command;
				command.type = VansEditorShellCommandType::SetSceneAnimationPreviewOpen;
				command.open = previewOpen;
				execute(command);
			}
			if (ImGui::MenuItem(u8"动画图", nullptr, false,
				state.canOpenSelectedAnimationGraph))
			{
				Execute(execute, VansEditorShellCommandType::OpenSelectedAnimationGraph);
			}
			DrawWindowGroup(VansEditorWindowMenuGroup::Animation, windowCatalog, state);
			if (!state.canOpenSelectedAnimationGraph)
				ImGui::TextDisabled("Select an entity with Animation");
			ImGui::EndMenu();
		}
		ImGui::Separator();
		DrawWindowGroup(VansEditorWindowMenuGroup::Rendering, windowCatalog, state);
		ImGui::Separator();
		if (ImGui::BeginMenu(u8"工作区"))
		{
			DrawWorkspaceChoices(state.workspace, request, true);
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}

	ImGui::EndMenuBar();

	const float scale=VansEditorTheme::ContentScale();
	ImGui::PushStyleColor(ImGuiCol_ChildBg,VansEditorTheme::Color(VansEditorColor::Surface2));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(4*scale,2*scale));
	ImGui::BeginChild("##EditorToolbar",ImVec2(0,VansEditorTheme::Metrics().toolbarHeight),true,
		ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
	const auto action=[&](const char* id,const char* caption,VansEditorIcon icon,bool enabled,VansEditorShellCommandType command)
	{
		ImGui::BeginDisabled(!enabled);
		if(VansEditorWidgets::IconButton(id,caption,icon)) Execute(execute,command);
		ImGui::EndDisabled(); ImGui::SameLine();
	};
	const auto separator=[]
	{
		const auto p=ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddLine(p,ImVec2(p.x,p.y+ImGui::GetFrameHeight()),
			ImGui::GetColorU32(VansEditorTheme::Color(VansEditorColor::ControlBorder)));
		ImGui::Dummy(ImVec2(4*VansEditorTheme::ContentScale(),ImGui::GetFrameHeight()));ImGui::SameLine();
	};
	action("##SaveScene",u8"保存场景 (Ctrl+S)",VansEditorIcon::Save,state.canSaveScene,VansEditorShellCommandType::SaveScene);
	action("##SaveAll",u8"全部保存 (Ctrl+Shift+S)",VansEditorIcon::SaveAll,state.canSaveAll,VansEditorShellCommandType::SaveAll);
	separator();
	action("##Undo",u8"撤销 (Ctrl+Z)",VansEditorIcon::Undo,state.canUndo,VansEditorShellCommandType::Undo);
	action("##Redo",u8"重做 (Ctrl+Y)",VansEditorIcon::Redo,state.canRedo,VansEditorShellCommandType::Redo);
	separator();
	const auto tool=[&](const char* id,const char* caption,VansEditorIcon icon,VansEditorWindowId window)
	{
		bool* open=windowCatalog.OpenState(window);
		if(VansEditorWidgets::IconButton(id,caption,icon,open&&*open)&&open) *open=!*open;
		ImGui::SameLine();
	};
	tool("##Light",u8"灯光",VansEditorIcon::Light,VansEditorWindowId::Light);
	tool("##Terrain",u8"地形",VansEditorIcon::Terrain,VansEditorWindowId::Terrain);
	tool("##Pcg",u8"PCG 与样条",VansEditorIcon::Plant,VansEditorWindowId::Pcg);
	action("##AnimationGraph",u8"打开选中对象的动画图",VansEditorIcon::Node,state.canOpenSelectedAnimationGraph,VansEditorShellCommandType::OpenSelectedAnimationGraph);
	tool("##UI",u8"UI 资源与预览",VansEditorIcon::Screen,VansEditorWindowId::UIEditor);
	separator();
	tool("##Console",u8"Console",VansEditorIcon::Console,VansEditorWindowId::Console);
	tool("##Profiler",u8"Profiler",VansEditorIcon::Profiler,VansEditorWindowId::Profiler);
	tool("##Settings",u8"项目设置",VansEditorIcon::Settings,VansEditorWindowId::ProjectSettings);
	if(drawPlayToolbar) drawPlayToolbar();
	ImGui::SameLine();
	const float workspaceWidth = 148.0f * scale;
	if (ImGui::GetContentRegionAvail().x >= workspaceWidth)
	{
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - workspaceWidth);
		ImGui::SetNextItemWidth(workspaceWidth);
		if (ImGui::BeginCombo("##EditorWorkspace", VansEditorWorkspaces::Label(state.workspace)))
		{
			DrawWorkspaceChoices(state.workspace, request, false);
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
			ImGui::SetTooltip(u8"切换工作区");
	}
	ImGui::EndChild();ImGui::PopStyleVar();ImGui::PopStyleColor();
	return request;
}
