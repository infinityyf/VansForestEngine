#include "../VansEditorTheme.h"
#include "../VansEditorWidgets.h"
#include "VansRenderDebugWindow.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IRenderEditorAPI.h"
#include "imgui.h"

#include <cfloat>
#include <cstdint>
#include <algorithm>
#include <string>
#include <vector>

namespace
{
	unsigned long long ToImGuiCount(std::uint64_t value)
	{
		return static_cast<unsigned long long>(value);
	}

	void DrawPreviewTable(
		const char* tableId,
		const std::vector<Vans::EditorAPI::RenderTexturePreview>& previews)
	{
		if (previews.empty())
		{
			ImGui::TextDisabled("No render texture previews are available.");
			return;
		}

		if (ImGui::BeginTable(tableId, 2, (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize) | ImGuiTableFlags_Resizable))
		{
			for (const auto& preview : previews)
			{
				ImGui::TableNextColumn();
				ImGui::Text("%s", preview.name.c_str());
				if (!preview.texture || preview.width == 0 || preview.height == 0)
				{
					ImGui::TextDisabled("(image not created)");
					continue;
				}

				const float width = ImGui::GetContentRegionAvail().x;
				const float aspect = static_cast<float>(preview.width) / static_cast<float>(preview.height);
				ImGui::Image(preview.texture, ImVec2(width, width / aspect));
			}
			ImGui::EndTable();
		}
	}

	void DrawHairPreviews(Vans::EditorAPI::IRenderEditorAPI& renderAPI)
	{
		ImGui::Text("Hair ShortCut (3 depth layers)");
		ImGui::Text("Nearest depths + total optical depth; bounded storage.");
        ImGui::TextWrapped("White coverage = opaque; optical depth is scaled by 16. Depth: black = no sample, brighter = farther (log distance). Color uses C/(1+C) and gamma for inspection.");
        ImGui::TextWrapped("Previews refresh while this section is visible. No active Hair = no preview; after resize, wait one frame. Depth layers are nearest samples, not separate lit layers.");
		VansGraphics::VansEditorWidgets::TaskSpacing();

		Vans::EditorAPI::RenderTextureFilter filter;
		filter.category = "hair_debug";
		DrawPreviewTable("HairDebugTable", renderAPI.QueryRenderTexturePreviews(filter));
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
		if (!VansEditorWidgets::SectionHeader("RenderDoc Capture", ImGuiTreeNodeFlags_DefaultOpen))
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
			ImGui::TextDisabled("Open RenderDoc, choose ForestEngine.exe as the executable, then Launch Application.");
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
		if (ImGui::Checkbox("Capture API validation messages", &apiValidation))
		{
			editorAPI.SetRenderDocAPIValidationEnabled(apiValidation);
		}

		bool referenceAllResources = status.referenceAllResources;
		if (ImGui::Checkbox("Reference all live resources (larger capture)", &referenceAllResources))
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

		ImGui::SameLine();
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
}

void VansGraphics::VansRenderDebugWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IRenderEditorAPI& renderAPI = editorAPI;
	if (!VansGraphics::VansEditorWindow::IsWindowOpen(VansGraphics::VansEditorWindowId::RenderDebug) &&
		!VansGraphics::VansEditorWindow::IsWindowOpen(VansGraphics::VansEditorWindowId::HairDebug))
	{
		return;
	}

	if (VansGraphics::VansEditorWindow::IsWindowOpen(VansGraphics::VansEditorWindowId::RenderDebug))
	{
		if (ImGui::Begin("Render Debug", VansGraphics::VansEditorWindow::WindowOpenState(VansGraphics::VansEditorWindowId::RenderDebug)))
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
			Vans::EditorAPI::RenderTextureFilter filter;
			filter.category = "render_debug";
			if (VansEditorWidgets::SectionHeader("Hair Intermediate Results"))
				DrawHairPreviews(renderAPI);
			DrawPreviewTable("RenderDebugTable", renderAPI.QueryRenderTexturePreviews(filter));
			VansGraphics::VansEditorWidgets::TaskSpacing();
			DrawRenderDocControls(renderAPI);
			VansGraphics::VansEditorWidgets::TaskSpacing();
			DrawRenderBackendDiagnostics(renderAPI);
			VansGraphics::VansEditorWidgets::TaskSpacing();
			DrawPipelineRegistryStats(renderAPI);
		}
		ImGui::End();
	}

	if (VansGraphics::VansEditorWindow::IsWindowOpen(VansGraphics::VansEditorWindowId::HairDebug))
	{
		if (ImGui::Begin("Hair Debug", VansGraphics::VansEditorWindow::WindowOpenState(VansGraphics::VansEditorWindowId::HairDebug)))
			DrawHairPreviews(renderAPI);
		ImGui::End();
	}
}
