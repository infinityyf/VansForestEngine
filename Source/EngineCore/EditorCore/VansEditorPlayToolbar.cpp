#include "VansEditorPlayToolbar.h"

#include "VansEditorConfiguration.h"
#include "VansEditorTheme.h"
#include "VansEditorIconPainter.h"
#include "VansEditorWidgets.h"
#include "imgui.h"
#include <algorithm>

VansGraphics::VansEditorPlayToolbarState
VansGraphics::VansEditorPlayToolbar::Resolve(
	Vans::EditorAPI::EnginePlayState playState,
	bool sceneReady)
{
	VansEditorPlayToolbarState state;
	state.playEnabled = sceneReady &&
		playState == Vans::EditorAPI::EnginePlayState::Edit;
	state.showResume = playState == Vans::EditorAPI::EnginePlayState::Pause;
	state.pauseResumeEnabled = sceneReady &&
		(playState == Vans::EditorAPI::EnginePlayState::Play || state.showResume);
	state.stopEnabled = sceneReady &&
		playState != Vans::EditorAPI::EnginePlayState::Edit;
	state.pauseResumeCommand = state.showResume
		? VansEditorPlayCommand::Resume
		: VansEditorPlayCommand::Pause;
	return state;
}

void VansGraphics::VansEditorPlayToolbar::Draw(
	const VansEditorPlayToolbarState& state,
	const VansEditorToolbarConfiguration& configuration,
	const CommandHandler& execute)
{
	const float buttonWidth = configuration.buttonWidth * VansEditorTheme::ContentScale();
	const float buttonHeight = configuration.buttonHeight * VansEditorTheme::ContentScale();
	const float buttonSpacing = configuration.buttonSpacing * VansEditorTheme::ContentScale();
	const float totalWidth = buttonWidth * 3.0f + buttonSpacing * 2.0f;
	// 彩色物件图与全部 Editor 工具共用；保留旧按钮稳定 ID。
	const auto drawIcon = [buttonHeight](VansEditorPlayCommand command)
	{
		const ImVec2 origin = ImGui::GetItemRectMin();
		const float side = buttonHeight * 0.72f;
		const auto maximum=ImGui::GetItemRectMax();
		DrawEditorIcon(command==VansEditorPlayCommand::Pause ? VansEditorIcon::Pause :
			command==VansEditorPlayCommand::Stop ? VansEditorIcon::Stop : VansEditorIcon::Play,
			ImVec2((origin.x+maximum.x-side)*0.5f,(origin.y+maximum.y-side)*0.5f),side);
		if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s",command==VansEditorPlayCommand::Pause ? u8"暂停 (Pause)" :
				command==VansEditorPlayCommand::Stop ? u8"停止 (Stop)" :
				command==VansEditorPlayCommand::Resume ? u8"继续 (Resume)" : u8"运行 (Play)");
	};

	ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),(ImGui::GetWindowWidth() - totalWidth) * 0.5f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(buttonSpacing, 0.0f));

	if (!state.playEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Play);
	if (VansEditorWidgets::ToolbarButton(u8"###\u25b6 Play", ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(VansEditorPlayCommand::Play);
	drawIcon(VansEditorPlayCommand::Play);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.playEnabled) ImGui::EndDisabled();

	ImGui::SameLine();
	if (!state.pauseResumeEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Pause);
	const char* pauseLabel = state.showResume ? u8"###\u25b6 Resume" : u8"###\u23f8 Pause";
	if (VansEditorWidgets::ToolbarButton(pauseLabel, ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(state.pauseResumeCommand);
	drawIcon(state.pauseResumeCommand);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.pauseResumeEnabled) ImGui::EndDisabled();

	ImGui::SameLine();
	if (!state.stopEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Stop);
	if (VansEditorWidgets::ToolbarButton(u8"###\u23f9 Stop", ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(VansEditorPlayCommand::Stop);
	drawIcon(VansEditorPlayCommand::Stop);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.stopEnabled) ImGui::EndDisabled();

	ImGui::PopStyleVar();
}
