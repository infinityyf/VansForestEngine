#include "VansEditorPlayToolbar.h"

#include "VansEditorConfiguration.h"
#include "VansEditorTheme.h"
#include "imgui.h"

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
	// 使用矢量图形，避免字体缺少播放/暂停 Unicode 符号。
	const auto drawIcon = [buttonHeight](VansEditorPlayCommand command)
	{
		const ImVec2 origin = ImGui::GetItemRectMin();
		const float side = buttonHeight * 0.3f;
		const float x = origin.x + buttonHeight * 0.22f;
		const float y = origin.y + (buttonHeight - side) * 0.5f;
		auto* draw = ImGui::GetWindowDrawList();
		const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
		if (command == VansEditorPlayCommand::Play || command == VansEditorPlayCommand::Resume)
			draw->AddTriangleFilled(ImVec2(x,y), ImVec2(x+side,y+side*0.5f), ImVec2(x,y+side), color);
		else if (command == VansEditorPlayCommand::Pause)
		{
			draw->AddRectFilled(ImVec2(x,y), ImVec2(x+side*0.35f,y+side), color);
			draw->AddRectFilled(ImVec2(x+side*0.65f,y), ImVec2(x+side,y+side), color);
		}
		else draw->AddRectFilled(ImVec2(x,y), ImVec2(x+side,y+side), color);
	};

	ImGui::SetCursorPosX((ImGui::GetWindowWidth() - totalWidth) * 0.5f);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(buttonSpacing, 0.0f));

	if (!state.playEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Play);
	if (ImGui::Button(u8"Play###\u25b6 Play", ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(VansEditorPlayCommand::Play);
	drawIcon(VansEditorPlayCommand::Play);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.playEnabled) ImGui::EndDisabled();

	ImGui::SameLine();
	if (!state.pauseResumeEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Pause);
	const char* pauseLabel = state.showResume ? u8"Resume###\u25b6 Resume" : u8"Pause###\u23f8 Pause";
	if (ImGui::Button(pauseLabel, ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(state.pauseResumeCommand);
	drawIcon(state.pauseResumeCommand);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.pauseResumeEnabled) ImGui::EndDisabled();

	ImGui::SameLine();
	if (!state.stopEnabled) ImGui::BeginDisabled();
	VansEditorTheme::PushToolbarActionColors(VansEditorToolbarAction::Stop);
	if (ImGui::Button(u8"Stop###\u23f9 Stop", ImVec2(buttonWidth, buttonHeight)) && execute)
		execute(VansEditorPlayCommand::Stop);
	drawIcon(VansEditorPlayCommand::Stop);
	VansEditorTheme::PopToolbarActionColors();
	if (!state.stopEnabled) ImGui::EndDisabled();

	ImGui::PopStyleVar();
}
