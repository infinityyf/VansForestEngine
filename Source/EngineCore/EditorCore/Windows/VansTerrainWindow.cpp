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
struct BrushPresentation { const char* caption; VansEditorIcon icon; };
BrushPresentation BrushPatternPresentation(Vans::EditorAPI::TerrainBrushPattern pattern)
{
	using Pattern = Vans::EditorAPI::TerrainBrushPattern;
	switch (pattern) {
	case Pattern::SmoothCircle: return {u8"柔圆", VansEditorIcon::BrushSmoothCircle};
	case Pattern::LinearCircle: return {u8"线性", VansEditorIcon::BrushLinearCircle};
	case Pattern::Sphere: return {u8"球面", VansEditorIcon::BrushSphere};
	case Pattern::Tip: return {u8"尖峰", VansEditorIcon::BrushTip};
	case Pattern::SoftSquare: return {u8"软方", VansEditorIcon::BrushSoftSquare};
	case Pattern::Ridge: return {u8"山脊", VansEditorIcon::BrushRidge};
	case Pattern::Crater: return {u8"环形", VansEditorIcon::BrushCrater};
	case Pattern::Rocky: return {u8"岩石", VansEditorIcon::BrushRocky};
	}
	return {u8"柔圆", VansEditorIcon::BrushSmoothCircle};
}
BrushPresentation BrushToolPresentation(Vans::EditorAPI::TerrainBrushTool tool)
{
	using Tool = Vans::EditorAPI::TerrainBrushTool;
	switch (tool) {
	case Tool::Raise: return {u8"抬高", VansEditorIcon::Raise};
	case Tool::Lower: return {u8"降低", VansEditorIcon::Lower};
	case Tool::SmoothHeight: return {u8"平滑", VansEditorIcon::Smooth};
	case Tool::Flatten: return {u8"压平", VansEditorIcon::Flatten};
	case Tool::Noise: return {u8"噪声", VansEditorIcon::Noise};
	case Tool::PaintLayer: return {u8"绘制", VansEditorIcon::Paint};
	case Tool::EraseLayer: return {u8"擦除", VansEditorIcon::Erase};
	case Tool::SmoothWeights: return {u8"平滑", VansEditorIcon::Smooth};
	}
	return {u8"地形", VansEditorIcon::Terrain};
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
	VansEditorWidgets::BooleanProperty("Screen mip and tile feedback", u8"屏幕 Mip 反馈", &m_RvtShowFeedback, true);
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

	ImGui::TextWrapped(u8"可见地形请求的虚拟页：色相表示 Mip，亮度区分页。鲜艳色为 PCG 样条，浅色为 Base，黑色表示无请求；Mip 使用原始渲染像素梯度。");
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
		ImGui::TextDisabled(u8"等待屏幕反馈。%s", feedback->status.c_str());
		return;
	}
	ImGui::Text(u8"%u × %u  |  反馈帧 %llu", feedback->width, feedback->height,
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
	if (VansEditorWidgets::CompactPropertyRow(u8"物理页组", [&] { return ImGui::SliderInt("Tile group", &m_RvtBaseGalleryGroup, 0, lastGroup); }))
		ReleaseRvtBaseGallery(renderAPI);

	const unsigned firstSlot = m_RvtBaseGalleryGroup * RvtBaseTilesPerGroup;
	const unsigned count = std::min(static_cast<unsigned>(RvtBaseTilesPerGroup), capacity - firstSlot);
	ImGui::TextDisabled(u8"物理层 %u–%u；点击查看", firstSlot, firstSlot + count - 1);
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
		ImGui::TextDisabled(u8"等待地形帧。");
		return;
	}
	ImGui::TextWrapped(u8"请求 %s  |  生效 %s", diagnostics.requested ? "On" : "Off",
		diagnostics.effective ? "On" : "Off");
	if (!diagnostics.message.empty())
		ImGui::TextWrapped("%s", diagnostics.message.c_str());
	if (!diagnostics.effective)
	{
		ReleaseRvtPreview(renderAPI);
		return;
	}

	ImGui::TextWrapped(u8"帧 %llu  |  Base 驻留 %u / %u  |  %.2f MiB",
		static_cast<unsigned long long>(diagnostics.frameIndex), diagnostics.baseResidentPages,
		diagnostics.capacity, static_cast<double>(diagnostics.allocatedBytes) / (1024.0 * 1024.0));
	ImGui::TextWrapped(u8"Base 排队 %u  |  已构建 %u  |  已移出 %u", diagnostics.queued, diagnostics.built,
		diagnostics.evicted);
	ImGui::TextWrapped(u8"RVT 接管的 PCG 样条 %u", diagnostics.routedSplineDecals);
	ImGui::TextWrapped(u8"PCG 驻留 %u / %u  |  已映射 %u  |  已移出 %u", diagnostics.decalResidentPages,
		diagnostics.decalCapacity, diagnostics.decalRoutedPages, diagnostics.decalEvicted);
	ImGui::TextWrapped(u8"反馈帧 %llu  |  Base %u  |  PCG %u",
		static_cast<unsigned long long>(diagnostics.feedbackFrame),
		diagnostics.feedbackBaseRequests, diagnostics.feedbackPcgRequests);
	ImGui::TextWrapped(u8"丢弃反馈  |  Base %u  |  PCG %u",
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
	if (VansEditorWidgets::BooleanProperty("Inspect PCG decal cache", u8"检查 PCG 缓存", &m_RvtInspectDecals, true))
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
		ImGui::TextDisabled(u8"等待物理缓存分配。");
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
	ImGui::TextWrapped(u8"Mip 映射页%s", mappedSummary.empty() ? "  None" : mappedSummary.c_str());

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
	if (VansEditorWidgets::CompactPropertyRow(u8"物理槽位", [&] { return ImGui::SliderInt("Physical slot", &slot, 0, lastSlot); }))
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
		ImGui::TextDisabled(u8"槽位 %d 没有驻留虚拟页。", slot);
	else
	{
		const char* mapping = selected->mapped
			? (selected->requested ? u8"已映射／请求中" : u8"已映射／保留") : u8"已缓存／未映射";
		const auto axis = std::max(1u, baseAxis >> std::min(selected->mip, 31u));
		const float pageMeters = diagnostics.worldSize / static_cast<float>(axis);
		const float terrainMin = -0.5f * diagnostics.worldSize;
		ImGui::TextWrapped(u8"槽位 %d  |  Mip %u, X %u, Z %u  |  %s", slot, selected->mip, selected->x,
			selected->z, mapping);
		ImGui::TextDisabled(u8"世界 XZ %.2f, %.2f m  |  边长 %.2f m",
			terrainMin + pageMeters * selected->x, terrainMin + pageMeters * selected->z, pageMeters);
		if (m_RvtInspectDecals)
			ImGui::TextDisabled(u8"PCG 来源 %u  |  GPU 像素 %u", selected->contributorCount, selected->demandPixels);
	}

	ImGui::TextUnformatted(u8"物理缓存纹理");
	RenderTexturePreviewViewSpec view;
	const char* key = "terrain.rvt.pcgAtlas";
	if (!m_RvtInspectDecals)
	{
		const char* channels[] = {"Base color", "Ambient occlusion", "Tangent normal", "Roughness"};
		if (VansEditorWidgets::CompactPropertyRow(u8"Base 通道", [&] { return ImGui::Combo("Base channel", &m_RvtBasePreviewChannel, channels, static_cast<int>(std::size(channels))); }))
		{
			ReleaseRvtPhysicalPreview(renderAPI);
			ReleaseRvtBaseGallery(renderAPI);
		}
		key = m_RvtBasePreviewChannel < 2 ? "terrain.rvt.baseColor" : "terrain.rvt.baseSurface";
		if (m_RvtBasePreviewChannel == 1 || m_RvtBasePreviewChannel == 3)
			view.channel = RenderTexturePreviewChannel::A;
		if (VansEditorWidgets::BooleanProperty("Show Base physical tiles", u8"Base 物理页", &m_RvtShowBaseGallery, true))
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

	ImGui::Text(u8"%u × %u  |  预览帧 %llu", preview->width, preview->height,
		static_cast<unsigned long long>(preview->frameSerial));
	const float availableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
	const float width = static_cast<float>(preview->width);
	const float height = static_cast<float>(preview->height);
	if (!m_RvtInspectDecals)
	{
		ImGui::TextDisabled(u8"Base 层 %d 细节", slot);
		const float scale = std::min(availableWidth / width, 2.0f);
		ImGui::Image(preview->texture, {width * scale, height * scale});
		return;
	}

	constexpr unsigned channelCount = 6;
	const unsigned columns = diagnostics.decalAtlasColumns;
	const unsigned extent = diagnostics.decalPageExtent;
	if (columns == 0 || extent == 0)
	{
		ImGui::TextDisabled(u8"等待物理图集布局。");
		return;
	}
	const unsigned rows = (capacity * channelCount + columns - 1) / columns;
	if (preview->width != columns * extent || preview->height != rows * extent)
	{
		ImGui::TextDisabled(u8"物理图集布局更新中。");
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
	ImGui::TextDisabled(u8"%u × %u 个物理通道块；点击选择槽位", columns, rows);
	ImGui::TextWrapped(u8"图集显示实际缓存的通道块及页边界；尾部未使用的块为填充区。");
	ImGui::Text(u8"槽位 %d 细节  |  每通道 %u × %u", slot, extent, extent);
	const char* channelNames[] = {u8"道路颜色", u8"道路法线", u8"道路粗糙度",
		u8"样条颜色", u8"样条法线", u8"样条粗糙度"};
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

    if (!ImGui::Begin("Terrain", VansEditorWindow::WindowOpenState(VansEditorWindowId::Terrain)))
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
		VansEditorWidgets::PanelHeader(u8"地形工具 / Terrain", VansEditorIcon::Terrain);
		ImGui::TextWrapped(u8"当前未加载可编辑的地形资源。");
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
		VansEditorWidgets::GroupHeader(u8"画笔形状");
		for (std::size_t index = 0; index < std::size(patterns); ++index) {
			if (index) VansEditorWidgets::SameLineIfFits(VansEditorWidgets::ToolTileWidth());
			const auto presentation = BrushPatternPresentation(patterns[index]);
			if (VansEditorWidgets::ToolTile(BrushPatternName(patterns[index]), presentation.caption,
				presentation.icon, brush.pattern == patterns[index])) {
				brush.pattern = patterns[index];
				configureBrush();
			}
		}
		// 原 Combo 保持自身及原选择项的身份；工具格只是相同配置的直达入口。
		if (const VansEditorWidgets::VansPropertyCombo combo("Pattern", BrushPatternName(brush.pattern), 0, u8"笔刷形状", true); combo)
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
		}
		VansEditorWidgets::GroupHeader(u8"画笔参数");
		if (VansGraphics::VansEditorWidgets::CompactPropertyRow(u8"半径", [&] { return ImGui::DragFloat("Radius", &brush.radius, 0.25f, 0.25f,
			std::max(1.0f, currentSettings.terrainSize * 0.25f), "%.2f m"); })) configureBrush();
		if (VansGraphics::VansEditorWidgets::CompactPropertyRow(u8"强度", [&] { return ImGui::SliderFloat("Strength", &brush.strength, 0.001f, 1.0f, "%.3f"); })) configureBrush();
		if (VansGraphics::VansEditorWidgets::CompactPropertyRow(u8"硬度", [&] { return ImGui::SliderFloat("Hardness", &brush.hardness, 0.0f, 1.0f, "%.2f"); })) configureBrush();
		if (VansEditorWidgets::CompactPropertyRow(u8"旋转", [&] { return ImGui::SliderAngle("Rotation", &brush.rotationRadians, -180.0f, 180.0f, "%.0f deg"); }))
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

	VansEditorWidgets::PanelHeader(u8"地形工具 / Terrain", VansEditorIcon::Terrain);
	ImGui::BeginDisabled(!terrain.editable);
	if (VansEditorWidgets::BooleanProperty("Edit Terrain", u8"启用地形编辑", &brush.enabled, true)) configureBrush();
	ImGui::EndDisabled();
	ImGui::TextDisabled("%ux%u  %s", terrain.width, terrain.height,
		terrain.dirty ? u8"已修改" : u8"已保存");

	ImGui::BeginDisabled(!terrain.editable || !terrain.canUndo);
	if (VansEditorWidgets::IconButton("Undo", u8"撤销笔触 / Ctrl+Z", VansEditorIcon::Undo)) operation(terrainAPI.UndoTerrainEdit());
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!terrain.editable || !terrain.canRedo);
	if (VansEditorWidgets::IconButton("Redo", u8"重做笔触 / Ctrl+Y", VansEditorIcon::Redo)) operation(terrainAPI.RedoTerrainEdit());
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!terrain.editable || !terrain.dirty);
	if (VansEditorWidgets::IconButton("Revert", u8"放弃地形修改", VansEditorIcon::Refresh)) operation(terrainAPI.RevertTerrainEdits());
	ImGui::SameLine();
	if (VansEditorWidgets::IconButton("Save", u8"保存地形", VansEditorIcon::Save))
	{
		const auto result = terrainAPI.SaveTerrainAsset();
		operation(result);
		if (result.reloadScene)
			VansEditorWindow::ReloadCurrentSceneForEditing();
	}
	ImGui::EndDisabled();
	if (!terrain.editable)
		ImGui::TextWrapped(u8"地形编辑仅在 Edit 模式可用。");
	if (!m_StatusMessage.empty())
		ImGui::TextWrapped("%s", m_StatusMessage.c_str());
	VansGraphics::VansEditorWidgets::TaskSpacing();
	VansEditorWidgets::VansScrollableBody body("##terrain-properties", 0);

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
				if (index != 0) VansEditorWidgets::SameLineIfFits(VansEditorWidgets::ToolTileWidth());
				const auto presentation = BrushToolPresentation(tools[index].second);
				if (VansEditorWidgets::ToolTile(tools[index].first, presentation.caption, presentation.icon, brush.tool == tools[index].second))
				{
					brush.tool = tools[index].second;
					if (configureBrush()) m_LastSculptTool = brush.tool;
				}
			}
			drawBrushControls();
			if (brush.tool == Vans::EditorAPI::TerrainBrushTool::Flatten &&
				VansGraphics::VansEditorWidgets::CompactPropertyRow(u8"目标高度", [&] { return ImGui::SliderFloat("Target Height", &brush.flattenHeight, 0.0f, 1.0f, "%.3f"); }))
				configureBrush();
			ImGui::TextWrapped(u8"鼠标左键雕刻；按住 Shift 反转抬高／降低。");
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
				if (index != 0) VansEditorWidgets::SameLineIfFits(VansEditorWidgets::ToolTileWidth());
				const auto presentation = BrushToolPresentation(tools[index].second);
				if (VansEditorWidgets::ToolTile(tools[index].first, presentation.caption, presentation.icon, brush.tool == tools[index].second))
				{
					brush.tool = tools[index].second;
					if (configureBrush()) m_LastPaintTool = brush.tool;
				}
			}
			VansEditorWidgets::GroupHeader(u8"绘制图层");
			for (const auto& layer : terrain.layers)
			{
				const std::string label = std::to_string(layer.index + 1u) + ". " + layer.name +
					"##terrainLayer" + std::to_string(layer.index);
				if (VansEditorWidgets::IconSelectable(label.c_str(), layer.name.c_str(), VansEditorIcon::Texture, brush.selectedLayer == layer.index))
				{
					brush.selectedLayer = layer.index;
					configureBrush();
				}
			}
			drawBrushControls();
			ImGui::TextWrapped(u8"8 个归一化图层通道：Splat0 / Splat1 RGBA。");
			ImGui::TextWrapped(u8"按住 Shift 反转绘制／擦除。");
			ImGui::EndDisabled();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Layers"))
		{
			VansEditorWidgets::PanelHeader(u8"地形图层", VansEditorIcon::Texture);
			if (ImGui::BeginTable("##terrain-layer-info", 3,
				ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
				ImGui::TableSetupColumn(u8"序号", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize()*2);
				ImGui::TableSetupColumn(u8"名称", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn(u8"通道", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize()*5);
				ImGui::TableHeadersRow();
				for (const auto& layer : terrain.layers) {
					ImGui::TableNextRow(); ImGui::TableNextColumn();
					ImGui::Text("%u", layer.index+1u); ImGui::TableNextColumn();
					ImGui::TextUnformatted(layer.name.c_str());
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", layer.name.c_str(), layer.id.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%s.%c", layer.index < 4u ? "Splat0" : "Splat1", "RGBA"[layer.index%4u]);
				}
				ImGui::EndTable();
			}
			VansEditorWidgets::PanelHeader(u8"湿润表面", VansEditorIcon::Texture);
			ImGui::TextWrapped(u8"湿润层影响颜色和粗糙度；积水使用独立的水层响应。");
			ImGui::BeginDisabled(!terrain.editable);
			VansEditorWidgets::CompactPropertyRow(u8"湿润颜色倍率", [&] { return ImGui::SliderFloat("Wet albedo scale", &m_SettingsDraft.wetAlbedoScale, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"完全湿润时的线性空间颜色倍率。");
			VansEditorWidgets::CompactPropertyRow(u8"湿润粗糙度", [&] { return ImGui::SliderFloat("Wet roughness", &m_SettingsDraft.wetRoughness, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"目标粗糙度上限；原本更光滑的图层保持不变。");
			VansEditorWidgets::PanelHeader(u8"积水深度场", VansEditorIcon::Noise);
			VansEditorWidgets::CompactPropertyRow(u8"噪声尺度", [&] { return ImGui::DragFloat("Noise scale", &m_SettingsDraft.puddleNoiseScaleMeters, 0.25f, 0.25f, 256.0f, "%.2f m"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansEditorWidgets::CompactPropertyRow(u8"细节尺度", [&] { return ImGui::SliderFloat("Noise detail scale", &m_SettingsDraft.puddleNoiseDetailScale, 1.01f, 8.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansEditorWidgets::CompactPropertyRow(u8"积水阈值", [&] { return ImGui::SliderFloat("Puddle coverage threshold", &m_SettingsDraft.puddleNoiseThreshold, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"阈值越低，积水覆盖范围越大；阈值越高，覆盖范围越小。");
			VansEditorWidgets::CompactPropertyRow(u8"积水柔和度", [&] { return ImGui::SliderFloat("Puddle softness", &m_SettingsDraft.puddleNoiseSoftness, 0.001f, 0.5f, "%.3f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"连续盆地深度的过渡宽度；水位沿此梯度扩展或收缩。");
			VansEditorWidgets::CompactPropertyRow(u8"积水强度", [&] { return ImGui::SliderFloat("Puddle strength", &m_SettingsDraft.puddleNoiseStrength, 0.0f, 1.0f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			VansEditorWidgets::CompactPropertyRow(u8"噪声种子", [&] { return ImGui::DragFloat("Noise seed", &m_SettingsDraft.puddleNoiseSeed, 1.0f, -65536.0f, 65536.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
			ImGui::EndDisabled();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("LOD & Detail"))
        {
			ImGui::BeginDisabled(!terrain.editable);
            VansEditorWidgets::PanelHeader(u8"几何细分", VansEditorIcon::Terrain);
            if (VansEditorWidgets::BooleanProperty("Enable Tessellation", u8"启用细分", &m_SettingsDraft.tessellationEnabled, true))
				applySettings();

            if (m_SettingsDraft.tessellationEnabled)
                ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Success), u8"细分已启用");
            else
                ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Warning), u8"细分已关闭（VS 路径）");

            VansEditorWidgets::CompactPropertyRow(u8"细分距离 (m)", [&] { return ImGui::DragFloat("Tess Distance (m)", &m_SettingsDraft.tessellationDistance, 1.0f, 1.0f, 2000.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"范围内使用 GPU 细分，范围外使用 VS 路径。");

            VansEditorWidgets::CompactPropertyRow(u8"最大细分级别", [&] { return ImGui::SliderFloat("Max Tess Level", &m_SettingsDraft.maxTessellationLevel, 1.0f, 64.0f, "%.0f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"三角形最大细分级别；级别越高，细节和 GPU 成本越高。");

            VansEditorWidgets::CompactPropertyRow(u8"边长目标 (px)", [&] { return ImGui::DragFloat("Target Edge Pixels", &m_SettingsDraft.tessellationTargetPixels, 0.5f, 2.0f, 64.0f, "%.1f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"细分边在屏幕上的目标长度；数值越小，细节和 GPU 成本越高。");

            VansEditorWidgets::PanelHeader(u8"材质高度细节", VansEditorIcon::Raise);

            if (VansEditorWidgets::BooleanProperty("Enable Height Detail", u8"启用高度细节", &m_SettingsDraft.heightDetailEnabled, true))
				applySettings();

            if (m_SettingsDraft.heightDetailEnabled)
            {
                VansEditorWidgets::CompactPropertyRow(u8"位移强度 (m)", [&] { return ImGui::DragFloat("Strength (m)", &m_SettingsDraft.heightDetailStrength, 0.001f, 0.0f, 0.5f, "%.3f"); });
				if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"Mask 高度位移，单位为米；0.03 表示最多 3 cm，仅在细分地形上生效。");

                VansEditorWidgets::CompactPropertyRow(u8"淡出起点", [&] { return ImGui::SliderFloat("Fade Start", &m_SettingsDraft.heightDetailFadeStart, 0.0f, 1.0f, "%.2f"); });
				if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"高度细节开始淡出的距离比例；0.7 表示从细分距离的 70%% 开始淡出。");
            }

            VansEditorWidgets::PanelHeader(u8"材质遮蔽与 LOD", VansEditorIcon::Grid);
            VansEditorWidgets::CompactPropertyRow(u8"材质 AO 下限", [&] { return ImGui::SliderFloat("Material AO Floor", &m_SettingsDraft.ambientOcclusionFloor, 0.0f, 1.0f, "%.2f"); });
            if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"材质环境可见度下限；GTAO 接触遮蔽仍保持生效。");
            ImGui::TextDisabled(u8"地形尺寸：%.0f m", m_SettingsDraft.terrainSize);
            VansEditorWidgets::CompactPropertyRow(u8"最高 LOD 距离", [&] { return ImGui::DragFloat("Finest LOD Distance", &m_SettingsDraft.lodBaseDistance, 1.0f, 1.0f, 4096.0f, "%.0f m"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"最高精度规则网格 LOD 的外边界距离。");

            VansEditorWidgets::CompactPropertyRow(u8"LOD 距离倍率", [&] { return ImGui::DragFloat("LOD Range Ratio", &m_SettingsDraft.lodRangeRatio, 0.1f, 2.0f, 8.0f, "%.1f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"相邻 CDLOD 级别的距离倍率；小于 2 无法保持四叉树平衡。");

            VansEditorWidgets::CompactPropertyRow(u8"渐变起点", [&] { return ImGui::SliderFloat("Morph Start Ratio", &m_SettingsDraft.morphStartRatio, 0.05f, 0.95f, "%.2f"); });
			if (ImGui::IsItemDeactivatedAfterEdit()) applySettings();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(u8"各 LOD 范围内，几何开始向下一级较粗表面渐变的位置比例。");
			ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    if (VansEditorWidgets::SectionHeader("Runtime Virtual Texture", u8"运行虚拟纹理 / RVT"))
    {
		ImGui::BeginDisabled(!terrain.editable);
		if (VansEditorWidgets::BooleanProperty("Enable Terrain RVT", u8"启用 Terrain RVT", &m_SettingsDraft.rvtEnabled, true))
			applySettings();
		VansEditorWidgets::CompactPropertyRow(u8"每米纹素", [&]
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

    if (VansEditorWidgets::SectionHeader("Runtime Interaction", u8"运行交互"))
    {
        bool apply=VansEditorWidgets::BooleanProperty("Enable Interaction", u8"启用运行交互", &m_InteractionDraft.enabled, true);
        if (VansEditorWidgets::BooleanProperty("Camera-centered Pixel Snapping", u8"跟随相机对齐", &m_InteractionDraft.window.cameraCentered, true)) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::PropertyRow(u8"世界原点 XZ", [&] { return ImGui::DragFloat2("World Minimum XZ",&m_InteractionDraft.window.worldRect.x,0.1f); })) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::PropertyRow(u8"范围 XZ (m)", [&] { return ImGui::DragFloat2("World Range XZ (m)",&m_InteractionDraft.window.worldRect.z,0.1f,0.001f,10000); })) m_InteractionDraftDirty=true;
        int resolution[2]={static_cast<int>(m_InteractionDraft.window.resolution.x),static_cast<int>(m_InteractionDraft.window.resolution.y)};
        if (VansEditorWidgets::PropertyRow(u8"窗口分辨率", [&] { return ImGui::InputInt2("Window Resolution",resolution); }))
        {
            m_InteractionDraftDirty=true;
            for (int i=0;i<2;++i) m_InteractionDraft.window.resolution[i]=static_cast<unsigned>(std::max(resolution[i],0));
        }
        const auto resources=renderAPI.QueryAvailableRenderTextures({});
        const auto texture=[&](const char* label,const char* caption,std::string& key)
        {
            const auto selected=std::find_if(resources.begin(),resources.end(),[&](const auto& resource){return resource.resourceKey==key;});
            const char* name=key.empty()?"Neutral":selected==resources.end()?key.c_str():selected->name.c_str();
            if (VansEditorWidgets::VansPropertyCombo combo{label,name,0,caption,true})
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
            }
        };
        texture("Albedo RT",u8"颜色 RT",m_InteractionDraft.albedo);
        texture("World Normal RT",u8"世界法线 RT",m_InteractionDraft.normal);
        texture("Height RT",u8"高度 RT",m_InteractionDraft.height);
        if (VansEditorWidgets::CompactPropertyRow(u8"颜色强度", [&] { return ImGui::SliderFloat("Albedo Strength",&m_InteractionDraft.albedoStrength,0,1); })) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::CompactPropertyRow(u8"法线强度", [&] { return ImGui::SliderFloat("Normal Strength",&m_InteractionDraft.normalStrength,0,1); })) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::PropertyRow(u8"高度通道权重", [&] { return ImGui::DragFloat4("Height Channel Weights",&m_InteractionDraft.heightWeights.x,0.01f); })) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::CompactPropertyRow(u8"位移边界 (m)", [&] { return ImGui::DragFloat("Displacement Bound (m)",&m_InteractionDraft.maxDisplacementMeters,0.001f,0,10); })) m_InteractionDraftDirty=true;
        if (VansEditorWidgets::CompactPropertyRow(u8"边缘淡出 (m)", [&] { return ImGui::DragFloat("Window Edge Fade (m)",&m_InteractionDraft.edgeFadeMeters,0.01f,0,100); })) m_InteractionDraftDirty=true;
        apply=VansEditorWidgets::HistoryButton("Apply Interaction",u8"应用交互设置") || apply;
        if (apply)
        {
            const auto result=terrainAPI.ApplyTerrainInteraction(m_InteractionDraft);
            if (result.success) m_InteractionDraftDirty=false;
            m_StatusMessage=result.success?u8"运行交互设置已应用":result.message;
        }
    }
    body.Close();
    ImGui::End();
}

} // namespace VansGraphics
