#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansPostProcessWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IPlayModeEditorAPI.h"
#include "../../EngineAPILayer/Public/IRuntimeCommandHistoryEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneSettingsEditorAPI.h"

#include "imgui.h"

namespace
{
	struct PostProcessControls
	{
		bool commandMergeBoundaryReached = false;

		void TrackCommandMergeBoundary()
		{
			if (ImGui::IsItemDeactivatedAfterEdit())
				commandMergeBoundaryReached = true;
		}

		bool DragFloatTracked(
			const char* label,
			float* value,
			float speed,
			float minValue,
			float maxValue,
			const char* format)
		{
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat(label, value, speed, minValue, maxValue, format, ImGuiSliderFlags_AlwaysClamp); });
			TrackCommandMergeBoundary();
			return changed;
		}

		bool CheckboxTracked(const char* label, bool* value)
		{
			const bool changed = ImGui::Checkbox(label, value);
			TrackCommandMergeBoundary();
			return changed;
		}

		bool DragIntTracked(
			const char* label,
			int* value,
			float speed,
			int minValue,
			int maxValue,
			const char* format)
		{
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragInt(label, value, speed, minValue, maxValue, format, ImGuiSliderFlags_AlwaysClamp); });
			TrackCommandMergeBoundary();
			return changed;
		}

		bool ComboTracked(const char* label, int* value, const char* const items[], int itemCount)
		{
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] {
				return ImGui::Combo(label, value, items, itemCount); });
			TrackCommandMergeBoundary();
			return changed;
		}

		void BeginOptionalSection(bool enabled)
		{
			if (!enabled)
				ImGui::BeginDisabled();
		}

		void EndOptionalSection(bool enabled)
		{
			if (!enabled)
				ImGui::EndDisabled();
		}

	};

    const char* SectionTitle(const std::string& section)
    {
        if(section=="general")return "General";
        if(section=="exposure")return "Exposure";
        if(section=="bloom")return "Bloom";
        if(section=="dof")return "Depth of Field";
        if(section=="toneMapping")return "Tone Mapping";
        if(section=="colorGrading")return "Color Grading";
        if(section=="motionBlur")return "Motion Blur";
        if(section=="chromaticAberration")return "Chromatic Aberration";
        if(section=="vignette")return "Vignette";
        if(section=="filmGrain")return "Film Grain";
        if(section=="localExposure")return "Local Exposure";
        if(section=="tonalGrading")return "Tonal Range Controls";
        if(section=="shadows")return "Shadows";
        if(section=="midtones")return "Midtones";
        if(section=="highlights")return "Highlights";
        if(section=="filmic")return "Filmic Response";
        if(section=="lensFlare")return "Lens Flare";
        return section.c_str();
    }

	void FlushPendingSceneCommit(
		Vans::EditorAPI::IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI,
		Vans::EditorAPI::ISceneSettingsEditorAPI& sceneSettingsAPI,
		bool canPersist, bool& pendingSceneCommit)
	{
		if (!pendingSceneCommit)
			return;

		if (!canPersist)
		{
			pendingSceneCommit = false;
			return;
		}

		sceneSettingsAPI.CommitPostProcessSettings();
		runtimeHistoryAPI.BreakCommandMergeGroup();
		pendingSceneCommit = false;
	}
}

void VansGraphics::VansPostProcessWindow::ShowWindow(
	Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRuntimeCommandHistoryEditorAPI& runtimeHistoryAPI = editorAPI;
	Vans::EditorAPI::ISceneSettingsEditorAPI& sceneSettingsAPI = editorAPI;
	Vans::EditorAPI::IPlayModeEditorAPI& playModeAPI = editorAPI;
	PostProcessControls controls;
	const bool canPersist = playModeAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::PostProcess))
	{
		FlushPendingSceneCommit(runtimeHistoryAPI, sceneSettingsAPI, canPersist, m_PendingSceneCommit);
		return;
	}

	ImGui::SetNextWindowSize(ImVec2(460.0f, 720.0f), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Post Process", VansEditorWindow::WindowOpenState(VansEditorWindowId::PostProcess)))
	{
		FlushPendingSceneCommit(runtimeHistoryAPI, sceneSettingsAPI, canPersist, m_PendingSceneCommit);
		ImGui::End();
		return;
	}

	Vans::EditorAPI::PostProcessSettingsSnapshot settings = sceneSettingsAPI.GetPostProcessSettings();
	if (!settings.available)
	{
		FlushPendingSceneCommit(runtimeHistoryAPI, sceneSettingsAPI, canPersist, m_PendingSceneCommit);
		ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Post-process runtime is not available. Load a scene first.");
        ImGui::PopTextWrapPos();
		ImGui::End();
		return;
	}

	VansEditorWidgets::StatusLabel("Live post process", VansEditorColor::Success);
	ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
	ImGui::TextWrapped("%s", canPersist
		? "Changes are applied immediately and stored in the scene document. Use Ctrl+S to save."
		: "Play mode changes affect the active runtime only and are not saved.");
	ImGui::PopStyleColor();
	VansEditorWidgets::VansScrollableBody properties("PostProcessProperties", ImGui::GetFrameHeightWithSpacing());

	bool changed = false;

    std::string currentSection;
    bool sectionOpen=false;
    for(auto& field:settings.fields)
    {
        if(field.section!=currentSection)
        {
            currentSection=field.section;
            sectionOpen=VansEditorWidgets::SectionHeader(SectionTitle(currentSection),ImGuiTreeNodeFlags_DefaultOpen);
        }
        if(!sectionOpen)continue;
        bool enabled=true;
        if(!field.enableField.empty())
            if(const auto* gate=Vans::EditorAPI::FindPostProcessField(settings,field.enableField))
                if(const auto* value=std::get_if<bool>(&gate->value))enabled=*value;
        ImGui::PushID(field.id.c_str());
        controls.BeginOptionalSection(enabled);
        if(auto* value=std::get_if<bool>(&field.value))changed|=controls.CheckboxTracked(field.label.c_str(),value);
        else if(auto* value=std::get_if<float>(&field.value))
            changed|=controls.DragFloatTracked(field.label.c_str(),value,field.step,field.minimum,field.maximum,"%.4g");
        else if(auto* value=std::get_if<int32_t>(&field.value))
        {
            if(field.choices.empty())
                changed|=controls.DragIntTracked(field.label.c_str(),value,field.step,static_cast<int>(field.minimum),static_cast<int>(field.maximum),"%d");
            else
            {
                std::vector<const char*> labels;
                for(const auto& choice:field.choices)labels.push_back(choice.c_str());
                changed|=controls.ComboTracked(field.label.c_str(),value,labels.data(),static_cast<int>(labels.size()));
            }
        }
        controls.EndOptionalSection(enabled);
        ImGui::PopID();
    }

	if (changed)
	{
		sceneSettingsAPI.ApplyPostProcessSettings(settings);
		if (canPersist)
			m_PendingSceneCommit = true;
		else
			m_PendingSceneCommit = false;
	}
	if (controls.commandMergeBoundaryReached || !ImGui::IsAnyItemActive())
		FlushPendingSceneCommit(runtimeHistoryAPI, sceneSettingsAPI, canPersist, m_PendingSceneCommit);

	properties.Close();
	if (VansEditorWidgets::HistoryButton("Reset to Defaults", "Reset to Defaults"))
	{
		runtimeHistoryAPI.BreakCommandMergeGroup();
		sceneSettingsAPI.ResetPostProcessSettings();
		m_PendingSceneCommit = false;
		if (canPersist)
			sceneSettingsAPI.CommitPostProcessSettings();
		runtimeHistoryAPI.BreakCommandMergeGroup();
	}

	if (controls.commandMergeBoundaryReached)
		runtimeHistoryAPI.BreakCommandMergeGroup();

	ImGui::End();
}
