#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansTerrainWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/ITerrainEditorAPI.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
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

void VansTerrainWindow::ReleaseRvtPhysicalPreview(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
	if (m_RvtPreviewRegistration)
		renderAPI.UnregisterRenderTexturePreview(m_RvtPreviewRegistration);
	m_RvtPreviewRegistration = 0;
}

void VansTerrainWindow::ReleaseRvtBaseGallery(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
	for (auto& registration : m_RvtBaseGalleryRegistrations)
	{
		if (registration)
			renderAPI.UnregisterRenderTexturePreview(registration);
		registration = 0;
	}
}

void VansTerrainWindow::ReleaseRvtPreview(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
	ReleaseRvtPhysicalPreview(renderAPI);
	ReleaseRvtBaseGallery(renderAPI);
	if (m_RvtFeedbackRegistration)
		renderAPI.UnregisterRenderTexturePreview(m_RvtFeedbackRegistration);
	m_RvtFeedbackRegistration = 0;
}

void VansTerrainWindow::DrawRvtFeedback(Vans::EditorAPI::IRenderEditorAPI& renderAPI, unsigned mipCount)
{
	ImGui::Checkbox("Screen mip and tile feedback", &m_RvtShowFeedback);
	if (!m_RvtShowFeedback)
	{
		if (m_RvtFeedbackRegistration)
			renderAPI.UnregisterRenderTexturePreview(m_RvtFeedbackRegistration);
		m_RvtFeedbackRegistration = 0;
		return;
	}
	if (!m_RvtFeedbackRegistration)
	{
		const auto registration = renderAPI.RegisterRenderTexturePreview("terrain.rvt.feedback", {});
		if (!registration.accepted)
		{
			ImGui::TextDisabled("%s", registration.error.c_str());
			return;
		}
		m_RvtFeedbackRegistration = registration.registration;
	}

	ImGui::TextWrapped("Virtual pages requested by visible terrain. Hue identifies mip; brightness varies by tile ID. "
		"Saturated = PCG spline, pastel = Base, black = no request. Mip uses original render-pixel gradients.");
	const auto previews = renderAPI.QueryRegisteredRenderTexturePreviews();
	const auto feedback = std::find_if(previews.begin(), previews.end(), [this](const auto& value)
	{
		return value.registration == m_RvtFeedbackRegistration;
	});
	if (feedback == previews.end())
	{
		m_RvtFeedbackRegistration = 0;
		return;
	}
	if (!feedback->texture || !feedback->width || !feedback->height)
	{
		ImGui::TextDisabled("Waiting for screen feedback. %s", feedback->status.c_str());
		return;
	}
	ImGui::Text("%u x %u  |  Feedback frame %llu", feedback->width, feedback->height,
		static_cast<unsigned long long>(feedback->frameSerial));
	const float width = std::min(480.0f, std::max(1.0f, ImGui::GetContentRegionAvail().x));
	ImGui::Image(feedback->texture, {width, width * feedback->height / feedback->width});
	for (unsigned mip = 0; mip < mipCount; ++mip)
	{
		float r, g, b;
		const float hue = std::fmod(float(mip) * 0.61803399f, 1.0f);
		ImGui::ColorConvertHSVtoRGB(hue, 0.85f, 1.0f, r, g, b);
		if (mip % 4 != 0)
			ImGui::SameLine();
		ImGui::TextColored({r, g, b, 1.0f}, "M%u", mip);
	}
}

void VansTerrainWindow::DrawRvtBaseGallery(Vans::EditorAPI::IRenderEditorAPI& renderAPI, const char* key,
	const Vans::EditorAPI::RenderTexturePreviewViewSpec& view, unsigned capacity)
{
	const int lastGroup = (static_cast<int>(capacity) - 1) / RvtBaseTilesPerGroup;
	m_RvtBaseGalleryGroup = std::clamp(m_RvtBaseGalleryGroup, 0, lastGroup);
	if (ImGui::SliderInt("Tile group", &m_RvtBaseGalleryGroup, 0, lastGroup))
		ReleaseRvtBaseGallery(renderAPI);

	const unsigned firstSlot = m_RvtBaseGalleryGroup * RvtBaseTilesPerGroup;
	const unsigned count = std::min(static_cast<unsigned>(RvtBaseTilesPerGroup), capacity - firstSlot);
	ImGui::TextDisabled("Physical layers %u-%u  |  Click a tile to inspect", firstSlot, firstSlot + count - 1);
	for (unsigned i = 0; i < count; ++i)
	{
		auto& registration = m_RvtBaseGalleryRegistrations[i];
		if (registration)
			continue;
		auto tileView = view;
		tileView.layer = firstSlot + i;
		const auto result = renderAPI.RegisterRenderTexturePreview(key, tileView);
		if (!result.accepted)
		{
			ImGui::TextDisabled("%s", result.error.c_str());
			break;
		}
		registration = result.registration;
	}

	const auto previews = renderAPI.QueryRegisteredRenderTexturePreviews();
	if (!ImGui::BeginTable("Terrain RVT physical layers", 4, ImGuiTableFlags_SizingStretchSame))
		return;
	for (unsigned i = 0; i < count; ++i)
	{
		ImGui::TableNextColumn();
		const int slot = static_cast<int>(firstSlot + i);
		const auto registration = m_RvtBaseGalleryRegistrations[i];
		const auto tile = std::find_if(previews.begin(), previews.end(), [registration](const auto& value)
		{
			return value.registration == registration;
		});
		if (tile != previews.end() && tile->texture)
		{
			const float side = std::min(static_cast<float>(tile->width), std::max(1.0f, ImGui::GetContentRegionAvail().x));
			ImGui::Image(tile->texture, {side, side});
			if (ImGui::IsItemClicked())
			{
				m_RvtPhysicalSlot = slot;
				ReleaseRvtPhysicalPreview(renderAPI);
			}
		}
		else if (tile == previews.end())
			m_RvtBaseGalleryRegistrations[i] = 0;
		ImGui::TextDisabled("%s%d", slot == m_RvtPhysicalSlot ? "* " : "", slot);
	}
	ImGui::EndTable();
}

void VansTerrainWindow::DrawRvtDiagnostics(Vans::EditorAPI::IRenderEditorAPI& renderAPI,
	const Vans::EditorAPI::TerrainRvtDiagnosticsSnapshot& diagnostics)
{
	using namespace Vans::EditorAPI;
	if (!diagnostics.available)
	{
		ReleaseRvtPreview(renderAPI);
		ImGui::TextDisabled("Waiting for a terrain frame.");
		return;
	}
	ImGui::Text("Requested %s  |  Effective %s", diagnostics.requested ? "On" : "Off",
		diagnostics.effective ? "On" : "Off");
	if (!diagnostics.message.empty())
		ImGui::TextWrapped("%s", diagnostics.message.c_str());
	if (!diagnostics.effective)
	{
		ReleaseRvtPreview(renderAPI);
		return;
	}

	ImGui::Text("Frame %llu  |  Ready Base pages %u / %u  |  %.2f MiB",
		static_cast<unsigned long long>(diagnostics.frameIndex), diagnostics.baseResidentPages,
		diagnostics.capacity, static_cast<double>(diagnostics.allocatedBytes) / (1024.0 * 1024.0));
	ImGui::Text("Base queued %u  |  Built %u  |  Evicted %u", diagnostics.queued, diagnostics.built,
		diagnostics.evicted);
	ImGui::Text("Projected PCG splines owned by RVT %u", diagnostics.routedSplineDecals);
	ImGui::Text("PCG pages resident %u / %u  |  Mapped %u  |  Evicted %u", diagnostics.decalResidentPages,
		diagnostics.decalCapacity, diagnostics.decalRoutedPages, diagnostics.decalEvicted);
	ImGui::Text("Feedback frame %llu  |  Base %u  |  PCG %u",
		static_cast<unsigned long long>(diagnostics.feedbackFrame),
		diagnostics.feedbackBaseRequests, diagnostics.feedbackPcgRequests);
	ImGui::Text("Feedback dropped  |  Base %u  |  PCG %u",
		diagnostics.feedbackBaseDropped, diagnostics.feedbackPcgDropped);

	if (m_RvtGeneration != diagnostics.generation)
	{
		m_RvtGeneration = diagnostics.generation;
		m_RvtPhysicalSlot = -1;
		m_RvtPcgPreviewChannel = 0;
		m_RvtBaseGalleryGroup = 0;
		ReleaseRvtPreview(renderAPI);
	}
	DrawRvtFeedback(renderAPI, std::max(diagnostics.mipCount, diagnostics.decalMipCount));
	if (ImGui::Checkbox("Inspect PCG decal cache", &m_RvtInspectDecals))
	{
		m_RvtPhysicalSlot = -1;
		ReleaseRvtPhysicalPreview(renderAPI);
		ReleaseRvtBaseGallery(renderAPI);
	}

	const auto& pages = m_RvtInspectDecals ? diagnostics.decalPages : diagnostics.pages;
	const auto baseAxis = m_RvtInspectDecals ? diagnostics.decalBasePagesPerAxis : diagnostics.basePagesPerAxis;
	const auto capacity = m_RvtInspectDecals ? diagnostics.decalCapacity : diagnostics.capacity;
	if (capacity == 0 || baseAxis == 0)
	{
		ReleaseRvtPhysicalPreview(renderAPI);
		ReleaseRvtBaseGallery(renderAPI);
		ImGui::TextDisabled("Waiting for physical cache allocation.");
		return;
	}

	std::array<unsigned, 32> mappedByMip{};
	for (const auto& page : pages)
		if (page.mapped && page.mip < mappedByMip.size())
			++mappedByMip[page.mip];

	std::string mappedSummary;
	for (std::size_t mip = 0; mip < mappedByMip.size(); ++mip)
		if (mappedByMip[mip])
			mappedSummary += "  M" + std::to_string(mip) + "=" + std::to_string(mappedByMip[mip]);
	ImGui::TextWrapped("Mapped pages by mip%s", mappedSummary.empty() ? "  None" : mappedSummary.c_str());

	const auto resident = std::find_if(pages.begin(), pages.end(), [](const auto& page)
	{
		return page.state == TerrainRvtPageState::Ready;
	});
	if (m_RvtPhysicalSlot < 0 && resident != pages.end())
	{
		m_RvtPhysicalSlot = static_cast<int>(resident->physicalSlot);
		if (!m_RvtInspectDecals)
			ReleaseRvtPhysicalPreview(renderAPI);
	}
	const int lastSlot = static_cast<int>(capacity) - 1;
	int slot = std::clamp(m_RvtPhysicalSlot, 0, lastSlot);
	if (ImGui::SliderInt("Physical slot", &slot, 0, lastSlot))
	{
		m_RvtPhysicalSlot = slot;
		if (!m_RvtInspectDecals)
			ReleaseRvtPhysicalPreview(renderAPI);
	}

	const auto selected = std::find_if(pages.begin(), pages.end(), [slot](const auto& page)
	{
		return page.state == TerrainRvtPageState::Ready && page.physicalSlot == static_cast<unsigned>(slot);
	});
	if (selected == pages.end())
		ImGui::TextDisabled("Slot %d has no resident virtual page.", slot);
	else
	{
		const char* mapping = selected->mapped
			? (selected->requested ? "Mapped / requested" : "Mapped / retained") : "Cached / unmapped";
		const auto axis = std::max(1u, baseAxis >> std::min(selected->mip, 31u));
		const float pageMeters = diagnostics.worldSize / static_cast<float>(axis);
		const float terrainMin = -0.5f * diagnostics.worldSize;
		ImGui::Text("Slot %d  |  Mip %u, X %u, Z %u  |  %s", slot, selected->mip, selected->x,
			selected->z, mapping);
		ImGui::TextDisabled("World XZ %.2f, %.2f m  |  %.2f m per side",
			terrainMin + pageMeters * selected->x, terrainMin + pageMeters * selected->z, pageMeters);
		if (m_RvtInspectDecals)
			ImGui::TextDisabled("%u PCG contributors  |  GPU pixels %u", selected->contributorCount, selected->demandPixels);
	}

	ImGui::TextUnformatted("Physical cache texture");
	RenderTexturePreviewViewSpec view;
	const char* key = "terrain.rvt.pcgAtlas";
	if (!m_RvtInspectDecals)
	{
		const char* channels[] = {"Base color", "Ambient occlusion", "Tangent normal", "Roughness"};
		if (ImGui::Combo("Base channel", &m_RvtBasePreviewChannel, channels, static_cast<int>(std::size(channels))))
		{
			ReleaseRvtPhysicalPreview(renderAPI);
			ReleaseRvtBaseGallery(renderAPI);
		}
		key = m_RvtBasePreviewChannel < 2 ? "terrain.rvt.baseColor" : "terrain.rvt.baseSurface";
		if (m_RvtBasePreviewChannel == 1 || m_RvtBasePreviewChannel == 3)
			view.channel = RenderTexturePreviewChannel::A;
		if (ImGui::Checkbox("Show Base physical tiles", &m_RvtShowBaseGallery))
		{
			m_RvtBaseGalleryGroup = slot / RvtBaseTilesPerGroup;
			ReleaseRvtBaseGallery(renderAPI);
		}
		if (m_RvtShowBaseGallery)
			DrawRvtBaseGallery(renderAPI, key, view, capacity);
		slot = std::clamp(m_RvtPhysicalSlot, 0, lastSlot);
		view.layer = static_cast<unsigned>(slot);
	}

	if (!m_RvtPreviewRegistration)
	{
		const auto registration = renderAPI.RegisterRenderTexturePreview(key, view);
		if (!registration.accepted)
		{
			ImGui::TextDisabled("%s", registration.error.c_str());
			return;
		}
		m_RvtPreviewRegistration = registration.registration;
	}

	const auto previews = renderAPI.QueryRegisteredRenderTexturePreviews();
	const auto preview = std::find_if(previews.begin(), previews.end(), [this](const auto& value)
	{
		return value.registration == m_RvtPreviewRegistration;
	});
	if (preview == previews.end())
	{
		m_RvtPreviewRegistration = 0;
		return;
	}
	if (!preview->texture || preview->width == 0 || preview->height == 0)
	{
		ImGui::TextDisabled("%s", preview->status.c_str());
		return;
	}

	ImGui::Text("%u x %u  |  Preview frame %llu", preview->width, preview->height,
		static_cast<unsigned long long>(preview->frameSerial));
	const float availableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
	const float width = static_cast<float>(preview->width);
	const float height = static_cast<float>(preview->height);
	if (!m_RvtInspectDecals)
	{
		ImGui::TextDisabled("Base layer %d detail", slot);
		const float scale = std::min(availableWidth / width, 2.0f);
		ImGui::Image(preview->texture, {width * scale, height * scale});
		return;
	}

	constexpr unsigned channelCount = 6;
	const unsigned columns = diagnostics.decalAtlasColumns;
	const unsigned extent = diagnostics.decalPageExtent;
	if (columns == 0 || extent == 0)
	{
		ImGui::TextDisabled("Waiting for physical atlas layout.");
		return;
	}
	const unsigned rows = (capacity * channelCount + columns - 1) / columns;
	if (preview->width != columns * extent || preview->height != rows * extent)
	{
		ImGui::TextDisabled("Physical atlas layout is updating.");
		return;
	}
	const float fit = std::min(availableWidth / width, 1.0f);
	ImGui::Image(preview->texture, {width * fit, height * fit});
	if (ImGui::IsItemClicked())
	{
		const ImVec2 origin = ImGui::GetItemRectMin();
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const unsigned x = std::min(static_cast<unsigned>(std::max(0.0f, mouse.x - origin.x) / (width * fit) * columns), columns - 1);
		const unsigned y = std::min(static_cast<unsigned>(std::max(0.0f, mouse.y - origin.y) / (height * fit) * rows), rows - 1);
		const unsigned tile = y * columns + x;
		if (tile < capacity * channelCount)
		{
			m_RvtPhysicalSlot = static_cast<int>(tile % capacity);
			m_RvtPcgPreviewChannel = static_cast<int>(tile / capacity);
			slot = m_RvtPhysicalSlot;
		}
	}
	ImGui::TextDisabled("%u x %u physical channel tiles  |  Click a tile to select its slot", columns, rows);
	ImGui::TextWrapped("The atlas contains the actual cached channel tiles, including page borders. Unused trailing tiles are padding.");
	ImGui::Text("Slot %d detail  |  %u x %u per channel", slot, extent, extent);
	const char* channelNames[] = {"Road color", "Road normal", "Road roughness",
		"Spline color", "Spline normal", "Spline roughness"};
	const float tileDisplay = std::min(std::max(1.0f, (availableWidth - ImGui::GetStyle().ItemSpacing.x) * 0.5f), static_cast<float>(extent));
	for (unsigned row = 0; row < 3; ++row)
	{
		for (unsigned group = 0; group < 2; ++group)
		{
			if (group)
				ImGui::SameLine();
			ImGui::BeginGroup();
			const unsigned channel = group * 3 + row;
			const unsigned tile = channel * capacity + static_cast<unsigned>(slot);
			const unsigned x = tile % columns;
			const unsigned y = tile / columns;
			ImGui::TextUnformatted(channelNames[channel]);
			ImGui::Image(preview->texture, {tileDisplay, tileDisplay},
				{static_cast<float>(x * extent) / width, static_cast<float>(y * extent) / height},
				{static_cast<float>((x + 1) * extent) / width, static_cast<float>((y + 1) * extent) / height});
			if (static_cast<int>(channel) == m_RvtPcgPreviewChannel)
				ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
					ImGui::GetColorU32(ImGuiCol_CheckMark), 0.0f, 0, 2.0f);
			ImGui::EndGroup();
		}
	}
}

void VansTerrainWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::ITerrainEditorAPI& terrainAPI = editorAPI;
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
    if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::Terrain))
    {
        ReleaseRvtPreview(renderAPI);
        return;
    }

    if (!ImGui::Begin("Terrain"))
    {
        ReleaseRvtPreview(renderAPI);
        ImGui::End();
        return;
    }
    const Vans::EditorAPI::TerrainEditorSnapshot terrain =
		terrainAPI.GetTerrainEditorSnapshot();
    const Vans::EditorAPI::TerrainSettingsSnapshot currentSettings =
		terrainAPI.GetTerrainSettings();

    if (!terrain.available || !currentSettings.available)
    {
        ReleaseRvtPreview(renderAPI);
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
		if (m_SettingsAssetGuid != terrain.assetGuid)
		{
			m_RvtGeneration = 0;
			m_RvtPhysicalSlot = -1;
			ReleaseRvtPreview(renderAPI);
		}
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

    if (VansEditorWidgets::SectionHeader("Runtime Virtual Texture"))
    {
		ImGui::BeginDisabled(!terrain.editable);
		if (ImGui::Checkbox("Enable Terrain RVT", &m_SettingsDraft.rvtEnabled))
			applySettings();
		VansEditorWidgets::PropertyRow("Texels per meter", [&]
		{
			return ImGui::InputFloat("Texels per meter", &m_SettingsDraft.rvtTexelsPerMeter, 0.0f, 0.0f, "%.2f");
		});
		if (ImGui::IsItemDeactivatedAfterEdit())
			applySettings();
		ImGui::EndDisabled();
		DrawRvtDiagnostics(renderAPI, terrainAPI.GetTerrainRvtDiagnostics());
    }
    else
        ReleaseRvtPreview(renderAPI);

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
