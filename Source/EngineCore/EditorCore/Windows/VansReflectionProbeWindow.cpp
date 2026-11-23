#include "../VansEditorWidgets.h"
#include "VansReflectionProbeWindow.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../../EngineAPILayer/Public/IReflectionProbeEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
namespace
{
	bool EditVec3(const char* label, Vans::EditorAPI::Vec3& value, float speed)
	{
		float values[3] = { value.x, value.y, value.z };
		if (!VansGraphics::VansEditorWidgets::PropertyRow(label, [&] { return ImGui::DragFloat3(label, values, speed); }))
			return false;

		value = { values[0], values[1], values[2] };
		return true;
	}
}

void VansReflectionProbeWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	Vans::EditorAPI::IReflectionProbeEditorAPI& probeAPI = editorAPI;
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::ReflectionProbe))
		return;

	ImGui::SetNextWindowSize(ImVec2(460.0f, 720.0f), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Reflection Probe Inspector", VansEditorWindow::WindowOpenState(VansEditorWindowId::ReflectionProbe)))
	{
		ImGui::End();
		return;
	}

	Vans::EditorAPI::ReflectionProbeSettingsSnapshot settings = probeAPI.GetReflectionProbeSettings();
	if (!settings.available)
	{
		m_PlacementScene.clear();
		m_PlacementDirty = false;
		ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Reflection probe system is not available.");
        ImGui::PopTextWrapPos();
		ImGui::End();
		return;
	}

	VansEditorWidgets::ObjectHeading("Reflection probes", "Placement / partitions / capture preview");
	VansEditorWidgets::VansScrollableBody properties("ReflectionProbeProperties", 0.0f);
	bool changed = false;

	if (VansEditorWidgets::SectionHeader("Scene Gizmos", ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed |= ImGui::Checkbox("Show Probe Gizmos", &settings.editor.showProbeGizmos);
		changed |= ImGui::Checkbox("Show Influence Volumes", &settings.editor.showInfluenceVolumes);
		changed |= ImGui::Checkbox("Show Blend Volumes", &settings.editor.showBlendVolumes);
		changed |= ImGui::Checkbox("Show Placement Grid", &settings.editor.showPlacementGrid);
		changed |= ImGui::Checkbox("Show Regions", &settings.editor.showRegions);

	}

	if (VansEditorWidgets::SectionHeader("Viewport Diagnostics", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const char* debugViews[] = {
			"None", "Influence", "Probe Color", "SSR Confidence",
			"Region Id", "Parallax", "Fallback Only", "SSR Only",
			"Local Probe Radiance (No Material)", "Probe + Sky Radiance (No Material)",
			"Sky Fallback Contribution (No Material)", "Local Probe Coverage",
			"Indirect Specular (Material + SSR)", "Indirect Diffuse (Material + GI)", "Direct Lighting (Material)"
		};
		int debugIndex = std::clamp(settings.editor.debugView, 0, int(IM_ARRAYSIZE(debugViews)) - 1);
		if (VansEditorWidgets::PropertyRow("Debug View", [&] {
			return ImGui::Combo("Debug View", &debugIndex, debugViews, IM_ARRAYSIZE(debugViews)); }))
		{
			settings.editor.debugView = debugIndex;
			changed = true;
		}
		if (settings.editor.debugView >= 8)
		{
			if (settings.editor.debugView <= 10) changed |= VansGraphics::VansEditorWidgets::PropertyRow("Diagnostic Roughness", [&] { return ImGui::SliderFloat("Diagnostic Roughness", &settings.editor.debugRoughness, 0.0f, 1.0f, "%.2f"); });
			if (settings.editor.debugView != 11)
				changed |= VansGraphics::VansEditorWidgets::PropertyRow("Diagnostic Exposure (EV)", [&] { return ImGui::SliderFloat("Diagnostic Exposure (EV)", &settings.editor.debugExposureEV, -10.0f, 10.0f, "%.1f"); });
			if (settings.editor.debugView <= 11) ImGui::TextWrapped("Uses geometric normals and fixed roughness. No surface textures, BRDF, AO, SSR, fog or bloom. Captured scene lighting remains in the cubemap.");
			if (settings.editor.debugView >= 12)
				ImGui::TextWrapped("Actual opaque lighting contribution, including material properties. Compare all three at the same EV. No auto exposure, fog or bloom.");
			if (settings.editor.debugView == 8)
				ImGui::TextWrapped("Normalized local probe radiance before coverage fade. Black: no valid local probe.");
			else if (settings.editor.debugView == 11)
				ImGui::TextWrapped("White: full local coverage. Black: full sky fallback. Gray: blended coverage.");
		}
	}

	auto& placementScene = m_PlacementScene;
	auto& placementDraft = m_PlacementDraft;
	auto& placementDirty = m_PlacementDirty;
	if (placementScene != settings.scenePath || !placementDirty)
	{
		placementScene = settings.scenePath; placementDraft = settings.placement; placementDirty = false;
	}
	if (VansEditorWidgets::SectionHeader("Placement", ImGuiTreeNodeFlags_DefaultOpen))
	{
		placementDirty |= EditVec3("Volume Min", placementDraft.volumeMin, 0.25f);
		placementDirty |= EditVec3("Volume Max", placementDraft.volumeMax, 0.25f);
		placementDirty |= VansGraphics::VansEditorWidgets::PropertyRow("Surface Analysis Cell (m)", [&] { return ImGui::DragFloat("Surface Analysis Cell (m)", &placementDraft.cellSize, 0.1f, 0.05f, 100.0f, "%.2f"); });
		placementDirty |= VansGraphics::VansEditorWidgets::PropertyRow("Surface Clearance (m)", [&] { return ImGui::DragFloat("Surface Clearance (m)", &placementDraft.minCaptureClearance, 0.01f, 0.001f, 10.0f, "%.3f"); });
		placementDirty |= VansGraphics::VansEditorWidgets::PropertyRow("Indoor Spacing (m)", [&] { return ImGui::DragFloat("Indoor Spacing (m)", &placementDraft.indoorSpacing, 0.1f, 0.05f, 1000.0f, "%.2f"); });
		placementDirty |= VansGraphics::VansEditorWidgets::PropertyRow("Corridor Spacing (m)", [&] { return ImGui::DragFloat("Corridor Spacing (m)", &placementDraft.corridorSpacing, 0.1f, 0.05f, 1000.0f, "%.2f"); });
		placementDirty |= VansGraphics::VansEditorWidgets::PropertyRow("Outdoor Spacing (m)", [&] { return ImGui::DragFloat("Outdoor Spacing (m)", &placementDraft.outdoorSpacing, 0.1f, 0.05f, 1000.0f, "%.2f"); });
		float targetCoverage = 100.0f * (1.0f - placementDraft.refinementThreshold);
		if (VansGraphics::VansEditorWidgets::PropertyRow("Coverage Target (%)", [&] { return ImGui::SliderFloat("Coverage Target (%)", &targetCoverage, 90.0f, 100.0f, "%.1f"); }))
		{ placementDraft.refinementThreshold = 1.0f - targetCoverage * 0.01f; placementDirty = true; }
		int resolution = static_cast<int>(placementDraft.uniformProbeResolution);
		if (VansGraphics::VansEditorWidgets::PropertyRow("Capture Resolution", [&] { return ImGui::InputInt("Capture Resolution", &resolution); }))
		{ placementDraft.uniformProbeResolution = static_cast<std::uint32_t>(std::clamp(resolution, 32, 512)); placementDirty = true; }
		int count = static_cast<int>(placementDraft.maxProbeCount);
		if (VansGraphics::VansEditorWidgets::PropertyRow("Probe Budget", [&] { return ImGui::InputInt("Probe Budget", &count); }))
		{ placementDraft.maxProbeCount = static_cast<std::uint32_t>(std::clamp(count, 1, 4096)); placementDirty = true; }
		ImGui::BeginDisabled(!placementDirty);
		if (ImGui::Button("Apply Placement"))
		{
			settings.placement = placementDraft;
			const bool applied = probeAPI.ApplyReflectionProbeSettings(settings); changed = false;
			settings = probeAPI.GetReflectionProbeSettings();
			if (applied) { placementDraft = settings.placement; placementDirty = false; }
		}
		ImGui::EndDisabled();
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Generate Layout Preview").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		ImGui::BeginDisabled(placementDirty);
		if (ImGui::Button("Generate Layout Preview"))
		{
			probeAPI.GenerateAutoReflectionProbes();
			settings = probeAPI.GetReflectionProbeSettings();
		}
		ImGui::EndDisabled();
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Discard Preview").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		ImGui::BeginDisabled(!settings.hasPlacementPreview);
		if (ImGui::Button("Discard Preview"))
		{
			probeAPI.ClearAutoReflectionProbes(); settings = probeAPI.GetReflectionProbeSettings();
			placementDraft = settings.placement; placementDirty = false;
		}
		ImGui::EndDisabled();
		if (settings.hasPlacementPreview)
		{
			if (ImGui::Button("Adopt Layout"))
			{
				probeAPI.AdoptReflectionProbePlacement();
				settings = probeAPI.GetReflectionProbeSettings();
			}
			ImGui::Text("Covered receiver samples: %u / %u", settings.coveredReceiverCount, settings.receiverCount);
			ImGui::Text("Visible surface area: %.1f%%", settings.coveredSurfaceFraction * 100.0f);
			ImGui::Text("Area reachable by candidates: %.1f%%", settings.reachableSurfaceFraction * 100.0f);
			ImGui::TextWrapped("Coverage requires a visible capture inside its full influence box. Hidden and inaccessible geometry remains in the total area. Influence colors alone do not prove visibility.");
		}
		ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Secondary));
		ImGui::TextWrapped("Adopt Layout stages the partition in the scene. Save Scene writes the file before baking.");
		ImGui::PopStyleColor();
		if (!settings.placementError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, VansEditorTheme::Color(VansEditorColor::Error));
			ImGui::TextWrapped("%s", settings.placementError.c_str());
			ImGui::PopStyleColor();
		}
	}

	if (VansEditorWidgets::SectionHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen))
	{
		int maxBlend = static_cast<int>(settings.lighting.maxBlendCount);
		if (VansGraphics::VansEditorWidgets::PropertyRow("Max Blend Count", [&] { return ImGui::SliderInt("Max Blend Count", &maxBlend, 1, 4); }))
		{
			settings.lighting.maxBlendCount = static_cast<std::uint32_t>(maxBlend);
			changed = true;
		}
		changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSR Roughness Fade Start", [&] { return ImGui::DragFloat("SSR Roughness Fade Start", &settings.lighting.ssrRoughnessFadeStart, 0.01f, 0.0f, 1.0f, "%.2f"); });
		changed |= VansGraphics::VansEditorWidgets::PropertyRow("SSR Roughness Fade End", [&] { return ImGui::DragFloat("SSR Roughness Fade End", &settings.lighting.ssrRoughnessFadeEnd, 0.01f, 0.0f, 1.0f, "%.2f"); });
	}

	if (VansEditorWidgets::SectionHeader("Bake", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("Texture Pages: %u", settings.texturePageCount);
		ImGui::Text("Texture Data: %.2f MiB", double(settings.residentTextureBytes) / (1024.0 * 1024.0));
		if (ImGui::Button("Rebake Enabled Partitions"))
			probeAPI.BakeReflectionPartitions();
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Store Runtime Config in Scene").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button("Store Runtime Config in Scene"))
			probeAPI.SaveReflectionProbeConfiguration();
	}

	if (VansEditorWidgets::SectionHeader("Probes", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("Probe Count: %d", static_cast<int>(settings.probes.size()));
        const float tableWidth = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 36.0f);
        const float tableHeight = std::min(12.0f, float(settings.probes.size() + 1)) * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetFrameHeight();
        if (ImGui::BeginTable("ReflectionProbeTable", 5, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize |
            ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY,
            ImVec2(0, tableHeight), tableWidth))
		{
			ImGui::TableSetupColumn("Index", ImGuiTableColumnFlags_WidthFixed, 45.0f);
			ImGui::TableSetupColumn("Name");
			ImGui::TableSetupColumn("Partition", ImGuiTableColumnFlags_WidthFixed, 110.0f);
			ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 140.0f);
			ImGui::TableSetupColumn("Enabled", ImGuiTableColumnFlags_WidthFixed, 65.0f);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(settings.probes.size()));
			while (clipper.Step())
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
			{
				auto& probe = settings.probes[i];
				ImGui::PushID(i);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::Text("%d", i);
				ImGui::TableNextColumn();
				const bool selected = settings.editor.selectedProbeIndex == i;
				if (ImGui::Selectable(probe.name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
				{
					settings.editor.selectedProbeIndex = i;
					changed = true;
				}
				ImGui::TableNextColumn();
				ImGui::Text("%s", probe.partitionName.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(probe.bakeStatus.empty() ? "No bake result" : probe.bakeStatus.c_str());
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", probe.bakeStatus.c_str());
				ImGui::TableNextColumn();
                changed |= ImGui::Checkbox("##enabled", &probe.enabled);
                ImGui::PopID();
			}
			ImGui::EndTable();
		}

		if (settings.editor.selectedProbeIndex >= 0
			&& settings.editor.selectedProbeIndex < static_cast<int>(settings.probes.size()))
		{
			VansGraphics::VansEditorWidgets::TaskSpacing();
			const int selectedIndex = settings.editor.selectedProbeIndex;
			auto& probe = settings.probes[selectedIndex];
			ImGui::Text("Selected: %s", probe.name.c_str());

			changed |= EditVec3("Position", probe.position, 0.1f);
			changed |= EditVec3("Capture Position", probe.capturePosition, 0.1f);
			float captureFar = probe.farPlane;
			if (VansGraphics::VansEditorWidgets::PropertyRow("Capture Far (m)", [&] {
				return ImGui::InputFloat("Capture Far (m)", &captureFar, 1.0f, 10.0f, "%.1f");
			}) && std::isfinite(captureFar) && captureFar > probe.nearPlane)
			{
				probe.farPlane = captureFar;
				changed = true;
			}
			if (probe.shape == 1)
			{
				changed |= EditVec3("Box Min", probe.boxMin, 0.1f);
				changed |= EditVec3("Box Max", probe.boxMax, 0.1f);
				changed |= ImGui::Checkbox("Box Projection", &probe.boxProjection);
			}
			else
			{
				changed |= VansGraphics::VansEditorWidgets::PropertyRow("Radius", [&] { return ImGui::DragFloat("Radius", &probe.radius, 0.1f, 0.01f, 10000.0f, "%.2f"); });
			}
			changed |= VansGraphics::VansEditorWidgets::PropertyRow("Blend Distance", [&] { return ImGui::DragFloat("Blend Distance", &probe.blendDistance, 0.05f, 0.001f, 1000.0f, "%.2f"); });
			changed |= VansGraphics::VansEditorWidgets::PropertyRow("Intensity", [&] { return ImGui::DragFloat("Intensity", &probe.intensity, 0.05f, 0.0f, 100.0f, "%.2f"); });
			changed |= VansGraphics::VansEditorWidgets::PropertyRow("Specular Intensity", [&] { return ImGui::DragFloat("Specular Intensity", &probe.specularIntensity, 0.05f, 0.0f, 100.0f, "%.2f"); });
			changed |= VansGraphics::VansEditorWidgets::PropertyRow("Priority", [&] { return ImGui::DragFloat("Priority", &probe.priority, 0.05f, -1000.0f, 1000.0f, "%.2f"); });
            if (ImGui::Button("Rebake Selected Partition"))
            {
                const bool applied = !changed || probeAPI.ApplyReflectionProbeSettings(settings);
                changed = false;
                if (applied) probeAPI.BakeSelectedReflectionPartition(static_cast<std::uint32_t>(selectedIndex));
            }
            VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Pin Probe").x + ImGui::GetStyle().FramePadding.x * 2.0f);
            if (!probe.pinned && ImGui::Button("Pin Probe"))
            {
                const bool applied = !changed || probeAPI.ApplyReflectionProbeSettings(settings);
                changed = false;
                if (applied) probeAPI.PinReflectionProbe(static_cast<std::uint32_t>(selectedIndex));
            }

			if (VansEditorWidgets::SectionHeader("Cubemap Preview", ImGuiTreeNodeFlags_DefaultOpen))
			{
				changed |= ImGui::Checkbox("Preview Cubemap", &settings.editor.previewCubemap);
				const char* faces[] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
				settings.editor.previewFace = std::clamp(settings.editor.previewFace, 0, 5);
				if (VansEditorWidgets::PropertyRow("Face", [&] {
					return ImGui::Combo("Face", &settings.editor.previewFace, faces, IM_ARRAYSIZE(faces)); }))
					changed = true;
				changed |= VansGraphics::VansEditorWidgets::PropertyRow("Roughness", [&] { return ImGui::SliderFloat("Roughness", &settings.editor.previewRoughness, 0.0f, 1.0f, "%.2f"); });

				if (settings.editor.previewCubemap)
				{
					const std::uint32_t mipCount = std::max(1u, probe.mipCount);
					const std::uint32_t mip = static_cast<std::uint32_t>(
						std::round(std::clamp(settings.editor.previewRoughness, 0.0f, 1.0f) * float(mipCount - 1)));
                    const auto preview = renderAPI.QueryReflectionProbePreview({
                        static_cast<std::uint32_t>(selectedIndex),
                        static_cast<std::uint32_t>(settings.editor.previewFace), settings.editor.previewRoughness});
					if (preview.texture)
					{
						const float maxPreviewSize = std::min(ImGui::GetContentRegionAvail().x, 320.0f);
						const float previewSize = std::max(96.0f, std::min(maxPreviewSize, static_cast<float>(preview.width)));
						ImGui::Text("Mip %u / %u", mip, mipCount - 1);
						ImGui::Image(preview.texture, ImVec2(previewSize, previewSize));
					}
					else
					{
						ImGui::TextDisabled("Preview texture is not available.");
					}
				}
			}
		}
	}

	if (!settings.validationErrors.empty() && VansEditorWidgets::SectionHeader("Validation", ImGuiTreeNodeFlags_DefaultOpen))
	{
		for (const std::string& error : settings.validationErrors)
			ImGui::TextWrapped("%s", error.c_str());
	}

	if (changed)
		probeAPI.ApplyReflectionProbeSettings(settings);

	properties.Close();
	ImGui::End();
}

} // namespace VansGraphics
