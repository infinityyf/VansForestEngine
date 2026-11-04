#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansTerrainWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <iterator>

namespace VansGraphics
{
namespace
{
bool IsSculptTool(Vans::EditorAPI::TerrainBrushTool tool)
{
	using Tool = Vans::EditorAPI::TerrainBrushTool;
	return tool == Tool::Raise || tool == Tool::Lower || tool == Tool::SmoothHeight ||
		tool == Tool::Flatten || tool == Tool::Noise;
}

bool IsPaintTool(Vans::EditorAPI::TerrainBrushTool tool)
{
	using Tool = Vans::EditorAPI::TerrainBrushTool;
	return tool == Tool::PaintLayer || tool == Tool::EraseLayer ||
		tool == Tool::SmoothWeights;
}

const char* BrushPatternName(Vans::EditorAPI::TerrainBrushPattern pattern)
{
	using Pattern = Vans::EditorAPI::TerrainBrushPattern;
	switch (pattern)
	{
	case Pattern::SmoothCircle: return "Smooth Circle";
	case Pattern::LinearCircle: return "Linear Circle";
	case Pattern::Sphere: return "Sphere";
	case Pattern::Tip: return "Tip";
	case Pattern::SoftSquare: return "Soft Square";
	case Pattern::Ridge: return "Ridge";
	case Pattern::Crater: return "Crater Rim";
	case Pattern::Rocky: return "Rocky Noise";
	}
	return "Smooth Circle";
}
}

void VansTerrainWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::ITerrainEditorAPI& terrainAPI = editorAPI;
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Terrain))
        return;

    if (!ImGui::Begin("Terrain"))
    {
        ImGui::End();
        return;
    }
    const Vans::EditorAPI::TerrainEditorSnapshot terrain =
		terrainAPI.GetTerrainEditorSnapshot();
    const Vans::EditorAPI::TerrainSettingsSnapshot currentSettings =
		terrainAPI.GetTerrainSettings();

    if (!terrain.available || !currentSettings.available)
    {
		ImGui::TextDisabled("No editable terrain asset is loaded.");
		if (!terrain.message.empty())
			ImGui::TextWrapped("%s", terrain.message.c_str());
        ImGui::End();
        return;
    }

	if (!m_HasSettingsDraft || m_SettingsAssetGuid != terrain.assetGuid ||
		!ImGui::IsAnyItemActive())
	{
		m_SettingsDraft = currentSettings;
		if (!m_InteractionDraftDirty || m_SettingsAssetGuid != terrain.assetGuid)
		{
			m_InteractionDraft = terrainAPI.GetTerrainInteraction();
			m_InteractionDraftDirty = false;
		}
		m_SettingsAssetGuid = terrain.assetGuid;
		m_HasSettingsDraft = true;
	}

	Vans::EditorAPI::TerrainBrushConfiguration brush;
	brush.enabled = terrain.brushEnabled;
	brush.tool = terrain.tool;
	brush.radius = terrain.radius;
	brush.strength = terrain.strength;
	brush.hardness = terrain.hardness;
	brush.pattern = terrain.pattern;
	brush.rotationRadians = terrain.rotationRadians;
	brush.flattenHeight = terrain.flattenHeight;
	brush.selectedLayer = terrain.selectedLayer;
	if (m_BrushStateAssetGuid != terrain.assetGuid)
	{
		m_BrushStateAssetGuid = terrain.assetGuid;
		m_ActiveBrushMode = BrushMode::None;
		m_LastSculptTool = IsSculptTool(brush.tool)
			? brush.tool : Vans::EditorAPI::TerrainBrushTool::Raise;
		m_LastPaintTool = IsPaintTool(brush.tool)
			? brush.tool : Vans::EditorAPI::TerrainBrushTool::PaintLayer;
	}

	const auto configureBrush = [&]()
	{
		const auto result = terrainAPI.ConfigureTerrainBrush(brush);
		m_StatusMessage = result.success ? std::string{} : result.message;
		return result.success;
	};
	const auto activateBrushMode = [&](BrushMode mode)
	{
		if (!terrain.editable || m_ActiveBrushMode == mode)
			return;
		brush.tool = mode == BrushMode::Sculpt ? m_LastSculptTool : m_LastPaintTool;
		if (configureBrush())
			m_ActiveBrushMode = mode;
	};
	const auto drawBrushControls = [&]()
	{
		using Pattern = Vans::EditorAPI::TerrainBrushPattern;
		constexpr Pattern patterns[] = {
			Pattern::SmoothCircle,
			Pattern::LinearCircle,
			Pattern::Sphere,
			Pattern::Tip,
			Pattern::SoftSquare,
			Pattern::Ridge,
			Pattern::Crater,
			Pattern::Rocky
		};
		VansEditorWidgets::GroupHeader("Brush");
		if (ImGui::BeginCombo("Pattern", BrushPatternName(brush.pattern)))
		{
			for (const Pattern pattern : patterns)
			{
				const bool selected = brush.pattern == pattern;
				if (ImGui::Selectable(BrushPatternName(pattern), selected))
				{
					brush.pattern = pattern;
					configureBrush();
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		if (VansGraphics::VansEditorWidgets::PropertyRow("Radius", [&] { return ImGui::DragFloat("Radius", &brush.radius, 0.25f, 0.25f,
			std::max(1.0f, currentSettings.terrainSize * 0.25f), "%.2f m"); })) configureBrush();
		if (VansGraphics::VansEditorWidgets::PropertyRow("Strength", [&] { return ImGui::SliderFloat("Strength", &brush.strength, 0.001f, 1.0f, "%.3f"); })) configureBrush();
		if (VansGraphics::VansEditorWidgets::PropertyRow("Hardness", [&] { return ImGui::SliderFloat("Hardness", &brush.hardness, 0.0f, 1.0f, "%.2f"); })) configureBrush();
		if (ImGui::SliderAngle("Rotation", &brush.rotationRadians, -180.0f, 180.0f, "%.0f deg"))
			configureBrush();
	};
	const auto applySettings = [&]()
	{
		const auto result = terrainAPI.ApplyTerrainSettings(m_SettingsDraft);
		m_StatusMessage = result.success ? std::string{} : result.message;
	};
	const auto operation = [&](const Vans::EditorAPI::TerrainEditorOperationResult& result)
	{
		m_StatusMessage = result.success ? std::string{} : result.message;
		m_HasSettingsDraft = false;
	};

	ImGui::BeginDisabled(!terrain.editable);
	if (ImGui::Checkbox("Edit Terrain", &brush.enabled)) configureBrush();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::TextDisabled("%ux%u  %s", terrain.width, terrain.height,
		terrain.dirty ? "Modified" : "Saved");

	ImGui::BeginDisabled(!terrain.editable || !terrain.canUndo);
	if (ImGui::Button("Undo")) operation(terrainAPI.UndoTerrainEdit());
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!terrain.editable || !terrain.canRedo);
	if (ImGui::Button("Redo")) operation(terrainAPI.RedoTerrainEdit());
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!terrain.editable || !terrain.dirty);
	if (ImGui::Button("Revert")) operation(terrainAPI.RevertTerrainEdits());
	ImGui::SameLine();
	if (ImGui::Button("Save")) operation(terrainAPI.SaveTerrainAsset());
	ImGui::EndDisabled();
	if (!terrain.editable)
		ImGui::TextDisabled("Terrain authoring is available in Edit mode.");
	if (!m_StatusMessage.empty())
		ImGui::TextWrapped("%s", m_StatusMessage.c_str());
	ImGui::TextDisabled("Ctrl+Z / Ctrl+Y undo or redo one completed terrain stroke.");
	VansGraphics::VansEditorWidgets::TaskSpacing();

    if (ImGui::BeginTabBar("TerrainTabs"))
    {
		if (ImGui::BeginTabItem("Sculpt"))
		{
			activateBrushMode(BrushMode::Sculpt);
			ImGui::BeginDisabled(!terrain.editable);
			const std::pair<const char*, Vans::EditorAPI::TerrainBrushTool> tools[] = {
				{ "Raise", Vans::EditorAPI::TerrainBrushTool::Raise },
				{ "Lower", Vans::EditorAPI::TerrainBrushTool::Lower },
				{ "Smooth", Vans::EditorAPI::TerrainBrushTool::SmoothHeight },
				{ "Flatten", Vans::EditorAPI::TerrainBrushTool::Flatten },
				{ "Noise", Vans::EditorAPI::TerrainBrushTool::Noise }
			};
			for (std::size_t index = 0; index < std::size(tools); ++index)
			{
				if (index != 0) ImGui::SameLine();
				if (ImGui::RadioButton(tools[index].first, brush.tool == tools[index].second))
				{
					brush.tool = tools[index].second;
					if (configureBrush()) m_LastSculptTool = brush.tool;
				}
			}
			drawBrushControls();
			if (brush.tool == Vans::EditorAPI::TerrainBrushTool::Flatten &&
				VansGraphics::VansEditorWidgets::PropertyRow("Target Height", [&] { return ImGui::SliderFloat("Target Height", &brush.flattenHeight, 0.0f, 1.0f, "%.3f"); }))
				configureBrush();
			ImGui::TextDisabled("LMB sculpts. Hold Shift to invert Raise/Lower.");
			ImGui::EndDisabled();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Paint"))
		{
			activateBrushMode(BrushMode::Paint);
			ImGui::BeginDisabled(!terrain.editable);
			const std::pair<const char*, Vans::EditorAPI::TerrainBrushTool> tools[] = {
				{ "Paint", Vans::EditorAPI::TerrainBrushTool::PaintLayer },
				{ "Erase", Vans::EditorAPI::TerrainBrushTool::EraseLayer },
				{ "Smooth", Vans::EditorAPI::TerrainBrushTool::SmoothWeights }
			};
			for (std::size_t index = 0; index < std::size(tools); ++index)
			{
				if (index != 0) ImGui::SameLine();
				if (ImGui::RadioButton(tools[index].first, brush.tool == tools[index].second))
				{
					brush.tool = tools[index].second;
					if (configureBrush()) m_LastPaintTool = brush.tool;
				}
			}
			VansEditorWidgets::GroupHeader("Layer");
			for (const auto& layer : terrain.layers)
			{
				const std::string label = std::to_string(layer.index + 1u) + ". " + layer.name +
					"##terrainLayer" + std::to_string(layer.index);
				if (ImGui::Selectable(label.c_str(), brush.selectedLayer == layer.index))
				{
					brush.selectedLayer = layer.index;
					configureBrush();
				}
			}
			drawBrushControls();
			ImGui::TextDisabled("Eight normalized channels are stored across Splat0 RGBA and Splat1 RGBA.");
			ImGui::TextDisabled("Hold Shift to invert Paint/Erase.");
			ImGui::EndDisabled();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Layers"))
		{
			for (const auto& layer : terrain.layers)
			{
				const char* mapName = layer.index < 4u ? "Splat0" : "Splat1";
				const char channel = "RGBA"[layer.index % 4u];
				ImGui::Text("%u  %s", layer.index + 1u, layer.name.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("%s.%c  %s", mapName, channel, layer.id.c_str());
			}
			VansEditorWidgets::GroupHeader("Wet Surface");
			ImGui::TextDisabled("Wet film changes albedo/roughness only. Accumulated water is a separate water-layer response.");
			ImGui::BeginDisabled(!terrain.editable);
			VansGraphics::VansEditorWidgets::PropertyRow("Wet albedo scale", [&] { return ImGui::SliderFloat("Wet albedo scale", &m_SettingsDraft.wetAlbedoScale, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Linear-space color multiplier at full wetness.");
			VansGraphics::VansEditorWidgets::PropertyRow("Wet roughness", [&] { return ImGui::SliderFloat("Wet roughness", &m_SettingsDraft.wetRoughness, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Maximum target roughness. Already smoother layers remain unchanged.");
			VansEditorWidgets::GroupHeader("Puddle Depth Field");
			VansGraphics::VansEditorWidgets::PropertyRow("Noise scale", [&] { return ImGui::DragFloat("Noise scale", &m_SettingsDraft.puddleNoiseScaleMeters, 0.25f, 0.25f, 256.0f, "%.2f m"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansGraphics::VansEditorWidgets::PropertyRow("Noise detail scale", [&] { return ImGui::SliderFloat("Noise detail scale", &m_SettingsDraft.puddleNoiseDetailScale, 1.01f, 8.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansGraphics::VansEditorWidgets::PropertyRow("Puddle coverage threshold", [&] { return ImGui::SliderFloat("Puddle coverage threshold", &m_SettingsDraft.puddleNoiseThreshold, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lower values expose more of the Noise field as puddle area; higher values expose less.");
			VansGraphics::VansEditorWidgets::PropertyRow("Puddle softness", [&] { return ImGui::SliderFloat("Puddle softness", &m_SettingsDraft.puddleNoiseSoftness, 0.001f, 0.5f, "%.3f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Width of the continuous basin-depth transition; flood level grows and shrinks through this gradient.");
			VansGraphics::VansEditorWidgets::PropertyRow("Puddle strength", [&] { return ImGui::SliderFloat("Puddle strength", &m_SettingsDraft.puddleNoiseStrength, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansGraphics::VansEditorWidgets::PropertyRow("Noise seed", [&] { return ImGui::DragFloat("Noise seed", &m_SettingsDraft.puddleNoiseSeed, 1.0f, -65536.0f, 65536.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			ImGui::EndDisabled();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("LOD & Detail"))
        {
			ImGui::BeginDisabled(!terrain.editable);
            if (ImGui::Checkbox("Enable Tessellation", &m_SettingsDraft.tessellationEnabled))
				applySettings();
            VansGraphics::VansEditorWidgets::TaskSpacing();

            if (m_SettingsDraft.tessellationEnabled)
                ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Success), "Tessellation ACTIVE");
            else
                ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Warning), "Tessellation OFF (using VS path)");
            VansGraphics::VansEditorWidgets::TaskSpacing();

            VansGraphics::VansEditorWidgets::PropertyRow("Tess Distance (m)", [&] { return ImGui::DragFloat("Tess Distance (m)", &m_SettingsDraft.tessellationDistance, 1.0f, 1.0f, 2000.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Patches within this distance use GPU tessellation. Beyond: VS-only path.");

            VansGraphics::VansEditorWidgets::PropertyRow("Max Tess Level", [&] { return ImGui::SliderFloat("Max Tess Level", &m_SettingsDraft.maxTessellationLevel, 1.0f, 64.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Maximum triangle subdivision level. Higher = more detail but more GPU cost.");

            VansGraphics::VansEditorWidgets::PropertyRow("Target Edge Pixels", [&] { return ImGui::DragFloat("Target Edge Pixels", &m_SettingsDraft.tessellationTargetPixels, 0.5f, 2.0f, 64.0f, "%.1f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Target screen-space length per tessellated edge. Lower values add detail and GPU cost.");

            VansGraphics::VansEditorWidgets::TaskSpacing();
            ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Info), "Material Height Detail");

            if (ImGui::Checkbox("Enable Height Detail", &m_SettingsDraft.heightDetailEnabled))
				applySettings();

            if (m_SettingsDraft.heightDetailEnabled)
            {
                VansGraphics::VansEditorWidgets::PropertyRow("Strength (m)", [&] { return ImGui::DragFloat("Strength (m)", &m_SettingsDraft.heightDetailStrength, 0.001f, 0.0f, 0.5f, "%.3f"); });
				if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mask-map height displacement in world meters. 0.03 = up to 3cm. Only active on tessellated terrain.");

                VansGraphics::VansEditorWidgets::PropertyRow("Fade Start", [&] { return ImGui::SliderFloat("Fade Start", &m_SettingsDraft.heightDetailFadeStart, 0.0f, 1.0f, "%.2f"); });
				if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Distance ratio where height detail begins fading out. 0.7 = fade starts at 70%% of tess distance.");
            }

            VansGraphics::VansEditorWidgets::TaskSpacing();
            VansGraphics::VansEditorWidgets::PropertyRow("Material AO Floor", [&] { return ImGui::SliderFloat("Material AO Floor", &m_SettingsDraft.ambientOcclusionFloor, 0.0f, 1.0f, "%.2f"); });
            if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Minimum material ambient visibility. GTAO contact occlusion remains active.");
            VansGraphics::VansEditorWidgets::TaskSpacing();
            ImGui::Text("Terrain Size: %.0f m", m_SettingsDraft.terrainSize);
            VansGraphics::VansEditorWidgets::PropertyRow("Finest LOD Distance", [&] { return ImGui::DragFloat("Finest LOD Distance", &m_SettingsDraft.lodBaseDistance, 1.0f, 1.0f, 4096.0f, "%.0f m"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Outer distance of the finest regular-grid LOD.");

            VansGraphics::VansEditorWidgets::PropertyRow("LOD Range Ratio", [&] { return ImGui::DragFloat("LOD Range Ratio", &m_SettingsDraft.lodRangeRatio, 0.1f, 2.0f, 8.0f, "%.1f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Distance growth between adjacent CDLOD levels. Values below 2 cannot maintain a balanced quadtree.");

            VansGraphics::VansEditorWidgets::PropertyRow("Morph Start Ratio", [&] { return ImGui::SliderFloat("Morph Start Ratio", &m_SettingsDraft.morphStartRatio, 0.05f, 0.95f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fraction of each LOD range where geometry starts morphing to the next coarser surface.");
			ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    if (VansEditorWidgets::SectionHeader("Runtime Interaction"))
    {
        bool apply=ImGui::Checkbox("Enable Interaction",&m_InteractionDraft.enabled);
        if (ImGui::Checkbox("Camera-centered Pixel Snapping",&m_InteractionDraft.window.cameraCentered)) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("World Minimum XZ", [&] { return ImGui::DragFloat2("World Minimum XZ",&m_InteractionDraft.window.worldRect.x,0.1f); })) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("World Range XZ (m)", [&] { return ImGui::DragFloat2("World Range XZ (m)",&m_InteractionDraft.window.worldRect.z,0.1f,0.001f,10000); })) m_InteractionDraftDirty=true;
        int resolution[2]={static_cast<int>(m_InteractionDraft.window.resolution.x),static_cast<int>(m_InteractionDraft.window.resolution.y)};
        if (VansGraphics::VansEditorWidgets::PropertyRow("Window Resolution", [&] { return ImGui::InputInt2("Window Resolution",resolution); }))
        {
            m_InteractionDraftDirty=true;
            for (int i=0;i<2;++i) m_InteractionDraft.window.resolution[i]=static_cast<unsigned>(std::max(resolution[i],0));
        }
        Vans::EditorAPI::IRenderEditorAPI& renderAPI=editorAPI;
        const auto resources=renderAPI.QueryAvailableRenderTextures({});
        const auto texture=[&](const char* label,std::string& key)
        {
            const auto selected=std::find_if(resources.begin(),resources.end(),[&](const auto& resource){return resource.resourceKey==key;});
            const char* name=key.empty()?"Neutral":selected==resources.end()?key.c_str():selected->name.c_str();
            if (ImGui::BeginCombo(label,name))
            {
                if (ImGui::Selectable("Neutral",key.empty())) {key.clear();m_InteractionDraftDirty=true;}
                for (const auto& resource : resources)
                {
                    if (resource.layers!=1 || resource.samples!=1) continue;
                    ImGui::PushID(resource.resourceKey.c_str());
                    if (ImGui::Selectable(resource.name.c_str(),key==resource.resourceKey))
                    {key=resource.resourceKey;m_InteractionDraft.window.resolution={resource.width,resource.height};m_InteractionDraftDirty=true;}
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        };
        texture("Albedo RT",m_InteractionDraft.albedo);
        texture("World Normal RT",m_InteractionDraft.normal);
        texture("Height RT",m_InteractionDraft.height);
        if (VansGraphics::VansEditorWidgets::PropertyRow("Albedo Strength", [&] { return ImGui::SliderFloat("Albedo Strength",&m_InteractionDraft.albedoStrength,0,1); })) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("Normal Strength", [&] { return ImGui::SliderFloat("Normal Strength",&m_InteractionDraft.normalStrength,0,1); })) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("Height Channel Weights", [&] { return ImGui::DragFloat4("Height Channel Weights",&m_InteractionDraft.heightWeights.x,0.01f); })) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("Displacement Bound (m)", [&] { return ImGui::DragFloat("Displacement Bound (m)",&m_InteractionDraft.maxDisplacementMeters,0.001f,0,10); })) m_InteractionDraftDirty=true;
        if (VansGraphics::VansEditorWidgets::PropertyRow("Window Edge Fade (m)", [&] { return ImGui::DragFloat("Window Edge Fade (m)",&m_InteractionDraft.edgeFadeMeters,0.01f,0,100); })) m_InteractionDraftDirty=true;
        apply=ImGui::Button("Apply Interaction") || apply;
        if (apply)
        {
            const auto result=terrainAPI.ApplyTerrainInteraction(m_InteractionDraft);
            if (result.success) m_InteractionDraftDirty=false;
            m_StatusMessage=result.success?"Runtime interaction applied":result.message;
        }
    }
    ImGui::End();
}

} // namespace VansGraphics
