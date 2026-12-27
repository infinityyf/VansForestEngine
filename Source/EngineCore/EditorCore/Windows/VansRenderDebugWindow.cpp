#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansRenderDebugWindow.h"
#include "VansGBufferWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../VansEditorWorkspaces.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "imgui.h"

#include <cfloat>
#include <cstdint>
#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace
{
	unsigned long long ToImGuiCount(std::uint64_t value)
	{
		return static_cast<unsigned long long>(value);
	}

	using namespace VansGraphics;
	using namespace Vans::EditorAPI;

	void DrawToolGroup(const char* id, const char* label, const VansEditorWindowId* begin,
		const VansEditorWindowId* end, const ImGuiTextFilter& filter, ImGuiTreeNodeFlags flags = 0)
	{
		if (!filter.IsActive() && !VansEditorWidgets::SectionHeader(id, label, flags))
			return;
		for (auto it = begin; it != end; ++it)
		{
			const auto& catalog = VansEditorWindowCatalog::All();
			const auto entry = std::find_if(catalog.begin(), catalog.end(), [it](const auto& item) {
				return item.id == *it;
			});
			if (entry == catalog.end() || (!filter.PassFilter(entry->menuLabel.data()) &&
				!filter.PassFilter(entry->configurationKey.data())))
				continue;
			bool* open = VansEditorWindow::WindowOpenState(entry->id);
			if (VansEditorWidgets::IconSelectable(entry->configurationKey.data(), entry->menuLabel.data(),
				VansEditorIcon::Document, *open))
				VansEditorWindow::OpenAndFocusWindow(entry->id);
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
				ImGui::SetTooltip("%s", entry->menuLabel.data());
		}
	}

	void DrawDiagnosticTools()
	{
		using Window = VansEditorWindowId;
		constexpr Window render[] = {Window::RenderDebug, Window::GBuffer, Window::WaterGBuffer, Window::ShadowDebugger,
			Window::GI, Window::HiZCull, Window::ReflectionProbe, Window::Water, Window::PostProcess};
		constexpr Window performance[] = {Window::Profiler, Window::Console};
		constexpr Window runtime[] = {Window::AIDebug, Window::GAFDebugger, Window::SkeletonDebug,
			Window::MotionMatchingDebug, Window::AudioDebug, Window::ParticleDebug, Window::HairDebug};
		static ImGuiTextFilter filter;
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint("##DiagnosticSearch", u8"搜索诊断工具…", filter.InputBuf,
			sizeof(filter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll))
			filter.Build();
		DrawToolGroup("RenderDiagnosticTools", u8"渲染", std::begin(render), std::end(render), filter, ImGuiTreeNodeFlags_DefaultOpen);
		DrawToolGroup("PerformanceDiagnosticTools", u8"性能与日志", std::begin(performance), std::end(performance), filter);
		DrawToolGroup("RuntimeDiagnosticTools", u8"运行时", std::begin(runtime), std::end(runtime), filter);
	}

	void DrawResourceDetails(IRenderEditorAPI& api, const RenderTexturePreview* preview)
	{
		if (!preview)
		{
			ImGui::TextWrapped(u8"当前没有可检查的缓冲。");
			return;
		}
		ImGui::TextWrapped("%s", preview->name.c_str());
		const auto sources = api.QueryAvailableRenderTextures({preview->resourceKey});
		const auto source = std::find_if(sources.begin(), sources.end(), [&](const auto& item) {
			return item.resourceKey == preview->resourceKey;
		});
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("%s", preview->resourceKey.c_str());
		if (source != sources.end())
		{
			ImGui::Text(u8"来源  %s", source->owner.c_str());
			ImGui::Text(u8"格式  %s", source->format.c_str());
			ImGui::Text(u8"尺寸  %u × %u", source->width, source->height);
			ImGui::Text(u8"层  %u   Mip  %u", source->layers, source->mips);
		}
		ImGui::Text(u8"代际  %llu", ToImGuiCount(preview->generation));
		if (preview->frameSerial)
			ImGui::Text(u8"生成帧  %llu", ToImGuiCount(preview->frameSerial));
		if (!preview->status.empty())
			ImGui::TextDisabled("%s", preview->status.c_str());
		ImGui::PopTextWrapPos();

		if (source != sources.end() &&
			VansEditorWidgets::HistoryButton("InspectDiagnosticTexture", u8"在纹理预览中检查"))
			VansEditorWindow::OpenRenderTexturePreview(*source);
	}

	using DiagnosticGroup = RenderTextureDiagnosticGroup;
	constexpr DiagnosticGroup BufferGroups[] = {DiagnosticGroup::GBuffer, DiagnosticGroup::WaterGBuffer,
		DiagnosticGroup::RenderDebug, DiagnosticGroup::Hair, DiagnosticGroup::Water, DiagnosticGroup::Spline};

	std::vector<RenderTexturePreview> QueryDiagnosticBuffers(
		IRenderEditorAPI& api, int groupIndex, std::string& selectedKey)
	{
		auto previews = api.QueryRenderTextureDiagnostics(BufferGroups[groupIndex]);
		if (!previews.empty() && std::none_of(previews.begin(), previews.end(), [&](const auto& preview) {
			return preview.resourceKey == selectedKey;
		}))
			selectedKey = previews.front().resourceKey;
		return previews;
	}

	void DrawBufferSelector(int& groupIndex, std::string& selectedKey, bool pathTracing)
	{
		const char* labels[] = {"GBuffer", u8"水体 GBuffer", u8"渲染中间缓冲", u8"毛发", u8"水体", u8"样条"};
		static_assert(IM_ARRAYSIZE(labels) == IM_ARRAYSIZE(BufferGroups));
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(u8"缓冲组");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 13.0f));
		if (pathTracing)
		{
			const char* ptLabels[] = {u8"PT 表面与运动", u8"PT 光照与重建"};
			int selected = groupIndex == 0 ? 0 : 1;
			if (ImGui::Combo("##PTBufferGroup", &selected, ptLabels, IM_ARRAYSIZE(ptLabels)))
			{
				groupIndex = selected == 0 ? 0 : 2;
				selectedKey.clear();
			}
		}
		else if (ImGui::Combo("##DiagnosticBufferGroup", &groupIndex, labels, IM_ARRAYSIZE(labels)))
			selectedKey.clear();
	}

	void DrawDiagnosticResources(IRenderEditorAPI& api, const std::vector<RenderTexturePreview>& previews,
		std::string& selectedKey)
	{
		const auto selected = std::find_if(previews.begin(), previews.end(), [&](const auto& preview) {
			return preview.resourceKey == selectedKey;
		});
		if (VansEditorWidgets::SectionHeader("DiagnosticDisplaySettings", u8"选中缓冲", ImGuiTreeNodeFlags_DefaultOpen))
			DrawResourceDetails(api, selected == previews.end() ? nullptr : &*selected);

		if (previews.empty())
			return;
		VansEditorWidgets::TaskSpacing();
		if (!VansEditorWidgets::SectionHeader("DiagnosticResources", u8"资源列表", ImGuiTreeNodeFlags_DefaultOpen))
			return;
		const float textWidth = ImGui::GetFontSize();
		const bool showMetadata = ImGui::GetContentRegionAvail().x >= 23.0f * textWidth;
		if (!ImGui::BeginTable("DiagnosticResourceList", showMetadata ? 4 : 2,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
			return;
		ImGui::TableSetupColumn(u8"缓冲", ImGuiTableColumnFlags_WidthStretch);
		if (showMetadata)
		{
			ImGui::TableSetupColumn(u8"格式", ImGuiTableColumnFlags_WidthFixed, 7.0f * textWidth);
			ImGui::TableSetupColumn(u8"尺寸", ImGuiTableColumnFlags_WidthFixed, 5.8f * textWidth);
		}
		ImGui::TableSetupColumn(u8"生成帧", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableHeadersRow();
		for (const auto& preview : previews)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::PushID(preview.resourceKey.c_str());
			if (ImGui::Selectable(preview.name.c_str(), preview.resourceKey == selectedKey, ImGuiSelectableFlags_SpanAllColumns))
				selectedKey = preview.resourceKey;
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
				ImGui::SetTooltip(u8"%s\n%s  ·  %u × %u", preview.name.c_str(),
					preview.format.empty() ? "—" : preview.format.c_str(), preview.width, preview.height);
			ImGui::PopID();
			if (showMetadata)
			{
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(preview.format.empty() ? "—" : preview.format.c_str());
				ImGui::TableNextColumn();
				ImGui::Text(u8"%u × %u", preview.width, preview.height);
			}
			ImGui::TableNextColumn();
			if (preview.frameSerial)
				ImGui::Text("%llu", ToImGuiCount(preview.frameSerial));
			else
				ImGui::TextDisabled("—");
		}
		ImGui::EndTable();
	}

	void DrawHairPreviews(Vans::EditorAPI::IRenderEditorAPI& renderAPI, ImGuiTextFilter& filter)
	{
		const auto previews = renderAPI.QueryRenderTextureDiagnostics(Vans::EditorAPI::RenderTextureDiagnosticGroup::Hair);
		if (previews.empty())
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled(u8"当前没有可用的毛发缓冲。打开含活动毛发的场景，等待缓冲生成。");
			ImGui::PopTextWrapPos();
			return;
		}

		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint("##HairBufferSearch", u8"搜索缓冲名称或资源键…",
			filter.InputBuf, sizeof(filter.InputBuf), ImGuiInputTextFlags_EscapeClearsAll))
			filter.Build();
		if (VansGraphics::VansEditorWidgets::SectionHeader("HairBufferLegend", u8"缓冲读法"))
		{
			ImGui::TextWrapped(u8"ShortCut 保留最近的三层深度样本和总光学深度。覆盖率白色表示不透明，光学深度按 16 缩放。");
			ImGui::TextWrapped(u8"深度黑色表示无样本，越亮距离越远（对数）。颜色预览使用 C/(1+C) 与伽马映射。");
			ImGui::TextWrapped(u8"可见时实时刷新，调整尺寸后等待一帧。三层深度为几何样本。");
		}
		const float available = ImGui::GetContentRegionAvail().x;
		const int columns = available >= 35.0f * ImGui::GetFontSize() ? 2 : 1;
		bool hasMatch = false;
		if (ImGui::BeginTable("HairDebugTable", columns, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV))
		{
			for (const auto& preview : previews)
			{
				if (filter.IsActive() && !filter.PassFilter((preview.name + " " + preview.resourceKey).c_str()))
					continue;
				hasMatch = true;
				ImGui::TableNextColumn();
				ImGui::TextWrapped("%s", preview.name.c_str());
				if (!preview.texture || !preview.width || !preview.height)
				{
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextDisabled("%s", preview.status.empty() ? u8"等待图像" : preview.status.c_str());
					ImGui::PopTextWrapPos();
					continue;
				}
				ImGui::TextDisabled("%u × %u", preview.width, preview.height);
				const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
				const float aspect = static_cast<float>(preview.width) / static_cast<float>(preview.height);
				ImGui::Image(preview.texture, ImVec2(width, width / aspect));
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
					ImGui::SetTooltip("%s", preview.resourceKey.c_str());
				VansGraphics::VansEditorWidgets::TaskSpacing();
			}
			ImGui::EndTable();
			if (!hasMatch)
				ImGui::TextDisabled(u8"没有匹配的毛发缓冲。");
		}
	}

	void DrawPipelineRegistryRow(
		const char* label,
		const Vans::EditorAPI::PipelineRegistryMapStatsSnapshot& stats)
	{
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(label);
		ImGui::TableNextColumn();
		ImGui::Text("%llu", ToImGuiCount(stats.bucketCount));
		ImGui::TableNextColumn();
		ImGui::Text("%llu", ToImGuiCount(stats.activeCount));
		ImGui::TableNextColumn();
		ImGui::Text("%llu", ToImGuiCount(stats.expiredCount));
	}

	void DrawPipelineRegistryStats(Vans::EditorAPI::IRenderEditorAPI& editorAPI)
	{
		if (!VansEditorWidgets::SectionHeader("Pipeline Registry", ImGuiTreeNodeFlags_DefaultOpen))
		{
			return;
		}

		const Vans::EditorAPI::PipelineRegistryStatsSnapshot stats =
			editorAPI.GetPipelineRegistryStats();

		ImGui::Text("Total Active: %llu", ToImGuiCount(stats.totalActiveCount));
		ImGui::Text("Total Expired: %llu", ToImGuiCount(stats.totalExpiredCount));

		if (ImGui::BeginTable("PipelineRegistryStatsTable", 4, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Type");
			ImGui::TableSetupColumn("Buckets");
			ImGui::TableSetupColumn("Active");
			ImGui::TableSetupColumn("Expired");
			ImGui::TableHeadersRow();

			DrawPipelineRegistryRow("Graphics", stats.graphics);
			DrawPipelineRegistryRow("Compute", stats.compute);
			DrawPipelineRegistryRow("Ray Tracing", stats.rayTracing);
			ImGui::EndTable();
		}
	}

	void DrawRenderDocControls(Vans::EditorAPI::IRenderEditorAPI& editorAPI)
	{
		if (!VansEditorWidgets::SectionHeader("RenderDoc Capture", u8"捕获", ImGuiTreeNodeFlags_DefaultOpen))
		{
			return;
		}

		Vans::EditorAPI::RenderDocStatusSnapshot status = editorAPI.GetRenderDocStatus();
		const ImVec4 statusColor = status.available
			? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success)
			: VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Warning);
		ImGui::TextColored(statusColor, "%s", status.available ? "Injected / ready" : "Not injected");
		ImGui::TextWrapped("%s", status.message.c_str());

		if (!status.available)
		{
			ImGui::BeginDisabled();
			ImGui::Button("Capture Next Frame");
			ImGui::EndDisabled();
			return;
		}

		ImGui::Text("API: %d.%d.%d", status.apiMajor, status.apiMinor, status.apiPatch);
		ImGui::Text("Target control: %s", status.targetControlConnected ? "connected" : "not connected");
		ImGui::Text("Captures: %u", status.captureCount);
		ImGui::TextWrapped("Capture template: %s", status.capturePathTemplate.c_str());
		if (!status.lastCapturePath.empty())
		{
			ImGui::TextWrapped("Last capture: %s", status.lastCapturePath.c_str());
		}

		bool apiValidation = status.apiValidationEnabled;
		if (ImGui::Checkbox(u8"捕获 API 校验消息", &apiValidation))
		{
			editorAPI.SetRenderDocAPIValidationEnabled(apiValidation);
		}

		bool referenceAllResources = status.referenceAllResources;
		if (ImGui::Checkbox(u8"引用全部资源", &referenceAllResources))
		{
			editorAPI.SetRenderDocReferenceAllResources(referenceAllResources);
		}

		if (status.frameCapturing)
		{
			ImGui::TextColored(VansEditorTheme::Color(VansEditorColor::Error), "Capturing frame...");
		}
		else if (ImGui::Button("Capture Next Frame"))
		{
			editorAPI.CaptureNextRenderDocFrame();
		}

		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Open RenderDoc UI").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button("Open RenderDoc UI"))
		{
			editorAPI.OpenRenderDocUI();
		}
	}

	void DrawRenderBackendDiagnostics(Vans::EditorAPI::IRenderEditorAPI& editorAPI)
	{
		if (!VansEditorWidgets::SectionHeader("Render Backend Diagnostics", ImGuiTreeNodeFlags_DefaultOpen))
		{
			return;
		}

		const Vans::EditorAPI::RenderBackendDiagnostics diagnostics =
			editorAPI.GetRenderBackendDiagnostics(false);

		if (ImGui::BeginTable("RenderBackendDiagnosticsTable", 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Metric");
			ImGui::TableSetupColumn("Value");
			ImGui::TableHeadersRow();

			auto drawBoolRow = [](const char* label, bool value)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label);
				ImGui::TableNextColumn();
				ImGui::TextColored(
					value ? VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Success) : VansGraphics::VansEditorTheme::Color(VansGraphics::VansEditorColor::Error),
					"%s",
					value ? "true" : "false");
			};

			auto drawCountRow = [](const char* label, std::uint32_t value)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label);
				ImGui::TableNextColumn();
				ImGui::Text("%u", value);
			};

			auto drawCount64Row = [](const char* label, std::uint64_t value)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label);
				ImGui::TableNextColumn();
				ImGui::Text("%llu", static_cast<unsigned long long>(value));
			};

			drawBoolRow("Graph Diagnostics Available", diagnostics.available);
			drawBoolRow("Frame Submit Succeeded", diagnostics.frameSubmitSucceeded);
			drawBoolRow("Async Shadow Maps Submitted", diagnostics.shadowMapsSubmitted);
			drawBoolRow("Async GBuffer Submitted", diagnostics.gbufferSubmitted);
			drawBoolRow("Async Vegetation Submitted", diagnostics.vegetationSubmitted);
			drawCount64Row("Frame Number", diagnostics.frameNumber);
			drawCountRow("Swapchain Image", diagnostics.swapchainImageIndex);
			drawCountRow("Descriptor Standard Pools", diagnostics.descriptorStandardPoolCount);
			drawCountRow("Descriptor Update-After-Bind Pools", diagnostics.descriptorUpdateAfterBindPoolCount);
			drawCountRow("Descriptor Tracked Sets", diagnostics.descriptorTrackedSetCount);
			drawCountRow("Descriptor UAB Layouts", diagnostics.descriptorUpdateAfterBindLayoutCount);
			drawCountRow("Descriptor Global Persistent Sets", diagnostics.descriptorGlobalPersistentSetCount);
			drawCountRow("Descriptor Scene Persistent Sets", diagnostics.descriptorScenePersistentSetCount);
			drawCountRow("Descriptor Frame Transient Sets", diagnostics.descriptorFrameTransientSetCount);
			drawCountRow("Descriptor Pass Persistent Sets", diagnostics.descriptorPassPersistentSetCount);
			drawCountRow("Descriptor Upload Scratch Sets", diagnostics.descriptorUploadScratchSetCount);
			drawCountRow("Descriptor Ray Tracing Sets", diagnostics.descriptorRayTracingPersistentSetCount);
			drawCount64Row("Deferred Deletes Last Flush", diagnostics.deferredDeleteLastFlushCount);
			drawCount64Row("Deferred Deletes Pending", diagnostics.deferredDeletePendingCount);
			drawCount64Row("RenderNode Descriptor Failures", diagnostics.renderNodeDescriptorValidationFailureCount);
			drawCount64Row("Texture Upload Failures", diagnostics.textureUploadFailureCount);
			drawBoolRow("Compiled Graph Valid", diagnostics.compiledGraphValid);
			drawBoolRow("Feature Audit Passed", diagnostics.featureAuditPassed);
			drawCountRow("Frame Passes", diagnostics.framePlanPassCount);
			drawCountRow("Compiled Resources", diagnostics.compiledResourceCount);
			drawCountRow("Barrier Dependencies", diagnostics.barrierDependencyCount);
			drawCount64Row("Graph Topology Revision", diagnostics.renderGraphTopologyRevision);
			drawCount64Row("Graph Topology Hash", diagnostics.renderGraphTopologyHash);
			drawCount64Row("Graph Compiled Frame", diagnostics.renderGraphCompiledFrameNumber);
			ImGui::EndTable();
		}

		if (VansEditorWidgets::SectionHeader("RenderGraph Summary"))
		{
			const Vans::EditorAPI::RenderBackendDiagnostics summaryDiagnostics =
				editorAPI.GetRenderBackendDiagnostics(true);
			if (!summaryDiagnostics.available)
			{
				ImGui::TextDisabled("No render graph diagnostics are available yet.");
			}
			else
			{
				if (ImGui::BeginChild(
					"RenderGraphSummaryText",
					ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 18.0f),
					true,
					ImGuiWindowFlags_HorizontalScrollbar))
				{
					ImGui::TextUnformatted(summaryDiagnostics.renderGraphSummary.c_str());
				}
				ImGui::EndChild();
			}
		}
	}
	void DrawPipelineControls(IRenderEditorAPI& renderAPI)
	{
		ImGui::TextWrapped("GTAO: white = unoccluded, black = fully occluded. Denoised visibility feeds Deferred before material AO. Grass R/G store front/back hemisphere visibility.");
		if (VansEditorWidgets::SectionHeader("Ambient Reflection Sky Cache", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int mode = static_cast<int>(renderAPI.GetAmbientSkyCacheDebugMode());
			const char* modes[] = { "Off", "Cached Visibility", "Cache Confidence", "Sky Residual" };
			if (ImGui::Combo("Visualization", &mode, modes, IM_ARRAYSIZE(modes)))
				renderAPI.SetAmbientSkyCacheDebugMode(static_cast<std::uint32_t>(std::max(mode, 0)));
			ImGui::TextDisabled("Only the uncovered sky residual is attenuated; SSR and local probes remain unchanged.");
		}
		VansGraphics::VansEditorWidgets::TaskSpacing();
		if (VansEditorWidgets::SectionHeader("Hair Intermediate Results", u8"毛发中间缓冲"))
		{
			static ImGuiTextFilter inlineHairFilter;
			DrawHairPreviews(renderAPI, inlineHairFilter);
		}
		VansGraphics::VansEditorWidgets::TaskSpacing();
		DrawRenderBackendDiagnostics(renderAPI);
		VansGraphics::VansEditorWidgets::TaskSpacing();
		DrawPipelineRegistryStats(renderAPI);
	}

}

void VansGraphics::VansRenderDebugWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	ShowWindow(renderAPI);
}

void VansGraphics::VansRenderDebugWindow::ShowWindow(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
{
	using Window = VansEditorWindowId;
	const bool diagnosticsWorkspace = m_Workspaces.Active() == VansEditorWorkspace::RenderDiagnostics;
	const bool pathTracing = renderAPI.GetPathTracingSettings().effectiveMode != VansRenderMode::Raster;
	if (pathTracing && m_BufferGroup != 0 && m_BufferGroup != 2)
		m_BufferGroup = 2;
	std::optional<std::vector<RenderTexturePreview>> previews;
	const auto queryBuffers = [&]() -> const std::vector<RenderTexturePreview>& {
		if (!previews)
			previews = QueryDiagnosticBuffers(renderAPI, m_BufferGroup, m_SelectedResourceKey);
		return *previews;
	};

	if (VansEditorWindow::IsWindowOpen(Window::RenderDebug))
	{
		if (ImGui::Begin("Render Debug", VansEditorWindow::WindowOpenState(Window::RenderDebug)))
		{
			if (ImGui::BeginTabBar("RenderDiagnosticTabs"))
			{
				if (ImGui::BeginTabItem(u8"缓冲预览"))
				{
					DrawBufferSelector(m_BufferGroup, m_SelectedResourceKey, pathTracing);
					if (ImGui::BeginChild("DiagnosticGrid"))
						DrawDiagnosticTextureGrid("DiagnosticTextures", queryBuffers(), &m_SelectedResourceKey);
					ImGui::EndChild();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem(u8"渲染管线"))
				{
					if (ImGui::BeginChild("RenderPipelineDiagnostics"))
						DrawPipelineControls(renderAPI);
					ImGui::EndChild();
					ImGui::EndTabItem();
				}
				if (!diagnosticsWorkspace)
				{
					if (ImGui::BeginTabItem(u8"工具与捕获"))
					{
						DrawDiagnosticTools();
						VansEditorWidgets::TaskSpacing();
						DrawRenderDocControls(renderAPI);
						ImGui::EndTabItem();
					}
					if (ImGui::BeginTabItem(u8"资源属性"))
					{
						DrawBufferSelector(m_BufferGroup, m_SelectedResourceKey, pathTracing);
						DrawDiagnosticResources(renderAPI, queryBuffers(), m_SelectedResourceKey);
						ImGui::EndTabItem();
					}
				}
				ImGui::EndTabBar();
			}
		}
		ImGui::End();
	}

	if (diagnosticsWorkspace)
	{
		VansEditorWidgets::PrepareCompanionWindow("Hierarchy");
		if (ImGui::Begin(VansEditorWorkspaces::DiagnosticToolsWindow))
		{
			DrawDiagnosticTools();
			VansEditorWidgets::TaskSpacing();
			DrawRenderDocControls(renderAPI);
		}
		ImGui::End();

		VansEditorWidgets::PrepareCompanionWindow("Inspector");
		if (ImGui::Begin(VansEditorWorkspaces::DiagnosticResourcesWindow))
			DrawDiagnosticResources(renderAPI, queryBuffers(), m_SelectedResourceKey);
		ImGui::End();
	}

	if (VansEditorWindow::IsWindowOpen(Window::HairDebug))
	{
		VansEditorWidgets::PrepareCompanionWindow("Inspector");
		if (ImGui::Begin("Hair Debug", VansEditorWindow::WindowOpenState(Window::HairDebug)))
		{
			static ImGuiTextFilter hairWindowFilter;
			DrawHairPreviews(renderAPI, hairWindowFilter);
		}
		ImGui::End();
	}
}
