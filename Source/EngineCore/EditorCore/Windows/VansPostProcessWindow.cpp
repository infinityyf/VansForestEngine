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
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat(label, value, speed, minValue, maxValue, format); });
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
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragInt(label, value, speed, minValue, maxValue, format); });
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

		bool ColorEdit3Tracked(const char* label, float* value)
		{
			const bool changed = VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::ColorEdit3(
				label,
				value,
				ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR); });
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

	if (VansEditorWidgets::SectionHeader("Exposure", ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed |= controls.CheckboxTracked("Auto Exposure", &settings.enableAutoExposure);
		changed |= controls.DragFloatTracked("Compensation (EV)", &settings.exposureCompensation, 0.05f, -16.0f, 16.0f, "%+.2f EV");
		controls.BeginOptionalSection(settings.enableAutoExposure);
		changed |= controls.DragFloatTracked("Minimum EV100", &settings.minEV100, 0.1f, -24.0f, 24.0f, "%.1f");
		changed |= controls.DragFloatTracked("Maximum EV100", &settings.maxEV100, 0.1f, settings.minEV100, 24.0f, "%.1f");
		changed |= controls.DragFloatTracked("Adapt Speed Up", &settings.adaptationSpeedUp, 0.05f, 0.0f, 20.0f, "%.2f");
		changed |= controls.DragFloatTracked("Adapt Speed Down", &settings.adaptationSpeedDown, 0.05f, 0.0f, 20.0f, "%.2f");
		controls.EndOptionalSection(settings.enableAutoExposure);
	}

	if (VansEditorWidgets::SectionHeader("Bloom", ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed |= controls.CheckboxTracked("Enable Bloom", &settings.enableBloom);
		controls.BeginOptionalSection(settings.enableBloom);
		changed |= controls.DragFloatTracked("Threshold", &settings.bloomThreshold, 0.02f, 0.0f, 64.0f, "%.2f");
		changed |= controls.DragFloatTracked("Soft Knee", &settings.bloomKnee, 0.01f, 0.0f, 1.0f, "%.2f");
		changed |= controls.DragFloatTracked("Intensity", &settings.bloomIntensity, 0.01f, 0.0f, 10.0f, "%.3f");
		changed |= controls.DragFloatTracked("Scatter", &settings.bloomScatter, 0.01f, 0.0f, 1.0f, "%.2f");
		changed |= controls.DragFloatTracked("Clamp", &settings.bloomClamp, 0.1f, 0.0f, 1024.0f, "%.1f");
		float bloomTint[3] = { settings.bloomTintR, settings.bloomTintG, settings.bloomTintB };
		if (controls.ColorEdit3Tracked("Tint", bloomTint))
		{
			settings.bloomTintR = bloomTint[0];
			settings.bloomTintG = bloomTint[1];
			settings.bloomTintB = bloomTint[2];
			changed = true;
		}
		const char* bloomShapeNames[] = { "Standard", "Anamorphic", "Star" };
		changed |= controls.ComboTracked("Shape", &settings.bloomShapeMode, bloomShapeNames, 3);
		const bool shapeEnabled = settings.enableBloom && settings.bloomShapeMode != 0;
		controls.BeginOptionalSection(shapeEnabled);
		changed |= controls.DragFloatTracked("Shape Intensity", &settings.bloomShapeIntensity, 0.01f, 0.0f, 4.0f, "%.2f");
		changed |= controls.DragFloatTracked("Shape Blend", &settings.bloomShapeBlend, 0.01f, 0.0f, 1.0f, "%.2f");
		changed |= controls.DragFloatTracked("Shape Angle", &settings.bloomShapeAngleDeg, 0.25f, -360.0f, 360.0f, "%.1f deg");
		changed |= controls.DragFloatTracked("Streak Length", &settings.bloomStreakLength, 0.25f, 0.0f, 128.0f, "%.1f px");
		changed |= controls.DragFloatTracked("Streak Attenuation", &settings.bloomStreakAttenuation, 0.005f, 0.0f, 0.98f, "%.3f");
		if (settings.bloomShapeMode == 1)
		{
			changed |= controls.DragFloatTracked("Anamorphic Stretch", &settings.bloomAnamorphicStretch, 0.05f, 0.0f, 16.0f, "%.2f");
		}
		else if (settings.bloomShapeMode == 2)
		{
			changed |= controls.DragIntTracked("Star Arms", &settings.bloomStreakCount, 0.05f, 2, 8, "%d");
		}
		controls.EndOptionalSection(shapeEnabled);
		controls.EndOptionalSection(settings.enableBloom);
	}

	if (VansEditorWidgets::SectionHeader("Depth of Field", ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed |= controls.CheckboxTracked("Enable DOF", &settings.enableDOF);
		controls.BeginOptionalSection(settings.enableDOF);
		changed |= controls.DragFloatTracked("Focus Distance", &settings.focusDistance, 0.05f, 0.01f, 100000.0f, "%.2f m");
		changed |= controls.DragFloatTracked("Focal Length", &settings.focalLengthMm, 0.25f, 8.0f, 300.0f, "%.1f mm");
		changed |= controls.DragFloatTracked("F-Stop", &settings.fStop, 0.05f, 0.7f, 32.0f, "f/%.1f");
		changed |= controls.DragFloatTracked("Sensor Height", &settings.sensorHeightMm, 0.1f, 1.0f, 80.0f, "%.1f mm");
		changed |= controls.DragFloatTracked("Max CoC", &settings.maxCoC, 0.25f, 0.0f, 64.0f, "%.1f px");
		changed |= controls.CheckboxTracked("Blur Transmission Background", &settings.dofBlurTransmissionBackground);
		controls.EndOptionalSection(settings.enableDOF);
	}

	if (VansEditorWidgets::SectionHeader("Tone Mapping", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const char* toneMapperNames[] = { "Linear", "ACES", "Reinhard" };
		changed |= controls.ComboTracked("Operator", &settings.toneMapperType, toneMapperNames, 3);
		if (settings.toneMapperType == 2)
			changed |= controls.DragFloatTracked("White Point", &settings.whitePoint, 0.1f, 0.1f, 64.0f, "%.2f");
	}

	if (VansEditorWidgets::SectionHeader("Color Grading", ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed |= controls.CheckboxTracked("Enable Color Grading", &settings.enableColorGrading);
		controls.BeginOptionalSection(settings.enableColorGrading);
		changed |= controls.DragFloatTracked("Contrast", &settings.contrast, 0.01f, 0.0f, 4.0f, "%.2f");
		changed |= controls.DragFloatTracked("Saturation", &settings.saturation, 0.01f, 0.0f, 4.0f, "%.2f");
		changed |= controls.DragFloatTracked("Hue Shift", &settings.hueShift, 0.005f, -1.0f, 1.0f, "%+.3f");
		changed |= controls.DragFloatTracked("Temperature", &settings.temperature, 0.005f, -1.0f, 1.0f, "%+.3f");
		changed |= controls.DragFloatTracked("Tint", &settings.tint, 0.005f, -1.0f, 1.0f, "%+.3f");
		controls.EndOptionalSection(settings.enableColorGrading);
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
		Vans::EditorAPI::PostProcessSettingsSnapshot defaults;
		defaults.available = true;
		runtimeHistoryAPI.BreakCommandMergeGroup();
		sceneSettingsAPI.ApplyPostProcessSettings(defaults);
		m_PendingSceneCommit = false;
		if (canPersist)
			sceneSettingsAPI.CommitPostProcessSettings();
		runtimeHistoryAPI.BreakCommandMergeGroup();
	}

	if (controls.commandMergeBoundaryReached)
		runtimeHistoryAPI.BreakCommandMergeGroup();

	ImGui::End();
}
