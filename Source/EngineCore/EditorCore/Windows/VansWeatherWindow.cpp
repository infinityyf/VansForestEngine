#include "../VansEditorWidgets.h"
#include "VansWeatherWindow.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/ISceneSettingsEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace VansGraphics
{
namespace
{
void TrackItem(bool itemChanged, bool& changed, bool& commitAfterEdit)
{
	changed |= itemChanged;
	commitAfterEdit |= ImGui::IsItemDeactivatedAfterEdit();
}

void DrawRuntimeState(const Vans::EditorAPI::RainWeatherSettingsSnapshot& settings)
{
	VansEditorWidgets::GroupHeader("Runtime Preview");
	ImGui::TextDisabled("GPU presentation: rain layers %u, splash quads %u",
		settings.rainLayerCount, settings.maximumSplashCount);
	ImGui::ProgressBar(
		std::clamp(settings.normalizedIntensity, 0.0f, 1.0f),
		ImVec2(-1.0f, 0.0f), "Rain intensity");
	ImGui::ProgressBar(
		std::clamp(settings.filmWetness, 0.0f, 1.0f),
		ImVec2(-1.0f, 0.0f), "Surface film");
}
}

void VansWeatherWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Weather))
		return;

	Vans::EditorAPI::ISceneSettingsEditorAPI& settingsAPI = editorAPI;
	const bool canPersist = editorAPI.GetPlayState() == Vans::EditorAPI::EnginePlayState::Edit;
	Vans::EditorAPI::RainWeatherSettingsSnapshot settings =
		settingsAPI.GetRainWeatherSettings();

	ImGui::SetNextWindowSize(ImVec2(430.0f, 680.0f), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Weather", VansEditorWindow::WindowOpenState(VansEditorWindowId::Weather)))
	{
		ImGui::End();
		return;
	}

	if (!settings.available)
	{
		m_Status.clear();
		m_StatusIsError = false;
		ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Load a Scene to edit and preview rain weather.");
        ImGui::PopTextWrapPos();
		ImGui::End();
		return;
	}

	VansEditorWidgets::ObjectHeading("Weather", "Current Scene / runtime preview");
	VansEditorWidgets::VansScrollableBody properties("WeatherProperties", ImGui::GetFrameHeightWithSpacing() * 2.0f);
    auto wind = settingsAPI.GetWindWeatherSettings();
    if (wind.available && VansEditorWidgets::SectionHeader("Wind", ImGuiTreeNodeFlags_DefaultOpen))
    {
        bool windChanged = false, windCommit = false;
        float direction[2] = {wind.directionX, wind.directionZ};
        const bool directionChanged = VansEditorWidgets::PropertyRow("Direction XZ", [&] {
            return ImGui::DragFloat2("##WindDirection", direction, .01f, -1.f, 1.f, "%.3f"); });
        if (directionChanged) { wind.directionX = direction[0]; wind.directionZ = direction[1]; }
        TrackItem(directionChanged, windChanged, windCommit);
        TrackItem(VansEditorWidgets::PropertyRow("Speed (m/s)", [&] {
            return ImGui::DragFloat("##WindSpeed", &wind.speedMetersPerSecond, .05f, 0.f, 100.f, "%.2f m/s"); }), windChanged, windCommit);
        TrackItem(VansEditorWidgets::PropertyRow("Turbulence intensity", [&] {
            return ImGui::DragFloat("##WindTurbulence", &wind.turbulenceIntensity, .005f, 0.f, 1.f, "%.3f"); }), windChanged, windCommit);
        TrackItem(VansEditorWidgets::PropertyRow("Turbulence size (m)", [&] {
            return ImGui::DragFloat("##WindTurbulenceSize", &wind.turbulenceLengthMeters, .01f, .02f, 10000.f, "%.2f m"); }), windChanged, windCommit);
        bool accepted = true;
        if (windChanged) {
            const auto result = settingsAPI.ApplyWindWeatherSettings(wind);
            accepted = result.accepted; m_Status = result.message; m_StatusIsError = !accepted;
        }
        if (windCommit && accepted && canPersist && !settingsAPI.CommitWindWeatherSettings()) {
            m_Status = "Unable to update Scene wind document"; m_StatusIsError = true;
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Direction follows airflow. Turbulence affects vegetation, hair and cloth.");
        ImGui::PopTextWrapPos();
    }
	DrawRuntimeState(settings);
	bool changed = false;
	bool puddleFillPreviewChanged = false;
	bool commitAfterEdit = false;

	VansEditorWidgets::GroupHeader("Rainfall");
	TrackItem(ImGui::Checkbox("Enabled", &settings.enabled), changed, commitAfterEdit);
	TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Rain rate", [&] { return ImGui::DragFloat("Rain rate", &settings.rainRateMmPerHour,
		0.25f, 0.0f, 500.0f, "%.2f mm/h"); }), changed, commitAfterEdit);
	TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Full intensity rate", [&] { return ImGui::DragFloat("Full intensity rate", &settings.fullIntensityRateMmPerHour,
		0.25f, 0.1f, 500.0f, "%.2f mm/h"); }), changed, commitAfterEdit);

	if (VansEditorWidgets::SectionHeader("Accumulation", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Wetting half-life", [&] { return ImGui::DragFloat("Wetting half-life", &settings.wettingHalfLifeSeconds,
			0.1f, 0.05f, 3600.0f, "%.2f s"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Drying half-life", [&] { return ImGui::DragFloat("Drying half-life", &settings.dryingHalfLifeSeconds,
			1.0f, 0.05f, 14400.0f, "%.1f s"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Puddle fill half-life", [&] { return ImGui::DragFloat("Puddle fill half-life", &settings.puddleFillHalfLifeSeconds,
			0.5f, 0.05f, 7200.0f, "%.1f s"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Puddle drain half-life", [&] { return ImGui::DragFloat("Puddle drain half-life", &settings.puddleDrainHalfLifeSeconds,
			1.0f, 0.05f, 28800.0f, "%.1f s"); }), changed, commitAfterEdit);
		puddleFillPreviewChanged = VansGraphics::VansEditorWidgets::PropertyRow("Puddle fill preview", [&] { return ImGui::SliderFloat(
			"Puddle fill preview", &settings.puddleFill, 0.0f, 1.0f, "%.3f"); });
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip(
				"Sets the current runtime water level once. It is not saved and then resumes normal rain accumulation.");
		}
	}

	if (VansEditorWidgets::SectionHeader("Rain Layers", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Fall speed", [&] { return ImGui::DragFloat("Fall speed", &settings.fallSpeedMetersPerSecond,
			0.05f, 0.1f, 50.0f, "%.2f m/s"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Visible distance", [&] { return ImGui::DragFloat("Visible distance", &settings.maximumVisibleDistanceMeters,
			0.5f, 1.0f, 500.0f, "%.1f m"); }), changed, commitAfterEdit);
	}

	if (VansEditorWidgets::SectionHeader("Splash and Ripple", ImGuiTreeNodeFlags_DefaultOpen))
	{
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Splash lifetime", [&] { return ImGui::DragFloat("Splash lifetime", &settings.splashLifetimeSeconds,
			0.01f, 0.02f, 5.0f, "%.2f s"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Splash radius", [&] { return ImGui::DragFloat("Splash radius", &settings.splashRadiusMeters,
			0.005f, 0.01f, 2.0f, "%.3f m"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Ripple scale", [&] { return ImGui::DragFloat("Ripple scale", &settings.rippleScaleMeters,
			0.02f, 0.05f, 50.0f, "%.2f m"); }), changed, commitAfterEdit);
		TrackItem(VansGraphics::VansEditorWidgets::PropertyRow("Ripple strength", [&] { return ImGui::SliderFloat("Ripple strength", &settings.rippleStrength,
			0.0f, 1.0f, "%.3f"); }), changed, commitAfterEdit);
	}

	bool previewAccepted = true;
	if (changed || puddleFillPreviewChanged)
	{
		settings.applyPuddleFillPreview = puddleFillPreviewChanged;
		const Vans::EditorAPI::RainWeatherApplyResult result =
			settingsAPI.ApplyRainWeatherSettings(settings);
		previewAccepted = result.accepted;
		m_Status = result.message;
		m_StatusIsError = !result.accepted;
	}

	if (!m_Status.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(
			m_StatusIsError ? VansEditorColor::Error : VansEditorColor::Success));
		ImGui::TextWrapped("%s", m_Status.c_str());
		ImGui::PopStyleColor();
	}
	ImGui::TextWrapped(
		"Rain settings preview the current Scene runtime immediately. Puddle fill preview changes only the current accumulated water level; Terrain > Layers owns the persistent puddle Noise shape.");
	properties.Close();
	ImGui::BeginDisabled(!canPersist);
	const bool applyToDocument = VansEditorWidgets::PrimaryButton("Apply to Scene Document");
	ImGui::EndDisabled();
	ImGui::TextDisabled("%s", canPersist ? "Disk write requires Save / Save All" : "Play changes affect runtime only");
	if (canPersist && (commitAfterEdit || applyToDocument) && previewAccepted)
	{
		const bool windCommitted = !applyToDocument || settingsAPI.CommitWindWeatherSettings();
		const bool committed = settingsAPI.CommitRainWeatherSettings() && windCommitted;
		m_Status = committed
			? "Scene document updated; use Save or Save All to write disk."
			: "Unable to update the Scene document.";
		m_StatusIsError = !committed;
	}

	ImGui::End();
}
}
