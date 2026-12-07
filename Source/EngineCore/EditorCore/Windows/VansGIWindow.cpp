#include "../VansEditorWidgets.h"
#include "VansGIWindow.h"

#include "../VansEditorWindow.h"
#include "../../EngineAPILayer/Public/IGIEditorAPI.h"
#include "../../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "imgui.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace VansGraphics
{
void VansGIWindow::ShowWindow(Vans::EditorAPI::IEngineEditorAPI& editorAPI)
{
	Vans::EditorAPI::IGIEditorAPI& giAPI = editorAPI;
	if (!VansEditorWindow::IsWindowOpen(VansEditorWindowId::GI))
		return;

	if (!ImGui::Begin("GI Inspector", VansEditorWindow::WindowOpenState(VansEditorWindowId::GI)))
	{
		ImGui::End();
		return;
	}

	Vans::EditorAPI::GIInspectorSettingsSnapshot settings = giAPI.GetGISettings();
	static Vans::EditorAPI::GIInspectorSettingsSnapshot draftSettings;
	static bool draftInitialized = false;
	static bool applyFailed = false;
	static bool refreshGIResources = true;
	if (!settings.available)
	{
		draftInitialized = false;
		applyFailed = false;
		refreshGIResources = true;
		ImGui::TextDisabled("GI system is not available.");
		ImGui::End();
		return;
	}
	if (!draftInitialized)
	{
		draftSettings = settings;
		draftInitialized = true;
	}
	const auto memory = giAPI.GetGIMemorySnapshot();
	const auto* runtimeRegion = settings.regions.empty() ? nullptr : &settings.regions[std::min<std::size_t>(
		settings.selectedRegionIndex, settings.regions.size() - 1u)];
	const bool fixedWorld = settings.mode == VansGIMode::FixedWorldDDGI;
	const VansGIRegionMemory* previewRegion = nullptr;
	for (std::uint32_t i = 0; i < memory.probes.regionCount; ++i)
	{
		const auto& region = memory.probes.regions[i];
		if (fixedWorld || (runtimeRegion && region.stableId == runtimeRegion->stableId))
		{
			previewRegion = &region;
			break;
		}
	}
	const auto storageDimensions = previewRegion ? previewRegion->storageDimensions : glm::uvec3{0u};
	const auto drawDiagnostics = [&]()
	{
		if (VansEditorWidgets::SectionHeader("GI Measured Cost", u8"GI 耗时", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const auto cost = giAPI.GetGIFrameCost();
			if (!cost.capturing) ImGui::TextDisabled("Capture is stopped. Enable capture in Profiler for new samples.");
			if (!cost.hasFrame) ImGui::TextDisabled("No profiler frame is available.");
			else
			{
				ImGui::Text("Last profiler frame: %llu", static_cast<unsigned long long>(cost.frameIndex));
				if (cost.gpuValid) ImGui::Text("GPU scoped intervals: %.3f ms", cost.gpuScopedMilliseconds);
				else ImGui::TextDisabled("GPU cost unavailable: no usable GI samples in this frame.");
				if (cost.cpuValid) ImGui::Text("CPU scoped intervals: %.3f ms", cost.cpuScopedMilliseconds);
				else ImGui::TextDisabled("CPU cost unavailable: no usable GI samples in this frame.");
				ImGui::TextDisabled("Union within each queue/thread, summed across queues/threads.");
				ImGui::TextDisabled("Nested rows are included. These intervals are not frame critical-path time.");
                ImGui::TextDisabled("GPU ranges can include dependency waits; a dispatch range is not isolated kernel time.");
				if (ImGui::BeginTable("GICostStages", 3, ImGuiTableFlags_RowBg | (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
				{
					ImGui::TableSetupColumn("Stage"); ImGui::TableSetupColumn("CPU / GPU"); ImGui::TableSetupColumn("ms / samples");
					ImGui::TableHeadersRow();
					for (size_t index = 0; index < GICostStages.size(); ++index)
					{
						const auto& stage = GICostStages[index]; const auto& sample = cost.stages[index];
						ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted(stage.label);
						ImGui::TableNextColumn(); ImGui::TextUnformatted(stage.gpu ? "GPU" : "CPU");
						ImGui::TableNextColumn();
						if (sample.samples) ImGui::Text("%.3f / %u", sample.milliseconds, sample.samples);
						else ImGui::TextDisabled("--");
					}
					ImGui::EndTable();
				}
				ImGui::TextDisabled("-- means no usable sample for this stage, not zero cost.");
			}
		}
		if (VansEditorWidgets::SectionHeader("GI Completed Work", u8"已完成工作"))
		{
			const auto completed = giAPI.GetGIFrameWork();
            const auto& work = completed.probes;
			if (!work.available) ImGui::TextDisabled("No completed probe batch is available.");
			else
			{
				ImGui::Text("Last completed render frame: %llu", static_cast<unsigned long long>(work.renderFrameNumber));
				if (work.profilerFrameIndex != UINT64_MAX)
					ImGui::Text("Profiler frame: %llu", static_cast<unsigned long long>(work.profilerFrameIndex));
				const auto bytes = [](const char* label, uint64_t value)
				{ ImGui::Text("%s: %.3f KiB (%llu bytes)", label, double(value)/1024.0, static_cast<unsigned long long>(value)); };
				bytes("Probe / layout / material uploads", work.probeUploadBytes);
				bytes("Feedback readback", work.feedbackReadbackBytes);
				bytes("Diagnostic state readback", work.diagnosticReadbackBytes);
				if (work.worldRecorded)
				{
					const auto& world=work.world;
					ImGui::Text("World bricks: %u ready / %u mapped / %u capacity", world.readyBricks,world.mappedBricks,world.brickCapacity);
					ImGui::Text("Uploaded bricks: %u; pending CPU build: %u",world.uploadedBricks,world.pendingBuildBricks);
					bytes("World buffer capacity",world.bufferCapacityBytes);
					bytes("World uploads",world.UploadBytes());
					bytes("  Height / hierarchy",world.heightBytes+world.rangeBytes);
					bytes("  Surface color",world.colorBytes);
					bytes("  Page table / parameters",world.pageTableBytes+world.parameterBytes);
					bytes("  Voxels",world.voxelBytes);
					bytes("  Voxel materials",world.materialBytes);
					ImGui::Text("World buffer update commands: %u",world.updateCommands);
				}
				if (ImGui::BeginTable("GICompletedRegions", 6, ImGuiTableFlags_RowBg | (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
				{
					for (const auto* label : {"Region", "Updates / slots", "Prewarm", "Primary rays", "HW / world primary", "Rejected feedback"})
						ImGui::TableSetupColumn(label);
					ImGui::TableHeadersRow();
					for(uint32_t index=0;index<work.regionCount;++index)
					{
						const auto& region=work.regions[index];
						ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("%u",region.stableId);
						ImGui::TableNextColumn();ImGui::Text("%u / %u",region.probeUpdates,region.physicalProbes);
						ImGui::TableNextColumn();ImGui::Text("%u",region.prewarmUpdates);
						ImGui::TableNextColumn();ImGui::Text("%llu",static_cast<unsigned long long>(region.primaryRays));
						ImGui::TableNextColumn();ImGui::Text("%llu / %llu",static_cast<unsigned long long>(region.hardwareRays),static_cast<unsigned long long>(region.worldRays));
						ImGui::TableNextColumn();ImGui::Text("%u",region.rejectedFeedback);
					}
					ImGui::EndTable();
				}
				ImGui::TextDisabled("Completed attempts; probe publication can still fail. Primary rays may query both backends.");
				ImGui::TextDisabled("World buffer capacity is not physical VRAM residency. Timing and work may refer to different frames.");
                for(uint32_t index=0;index<work.regionCount;++index)
                {
                    const auto& region=work.regions[index];if(!region.fixedWorld)continue;
                    ImGui::Text("Fixed world: logical %u, slots %u, mapped %u",region.logicalProbes,region.physicalProbes,region.residentProbes);
                    ImGui::Text("Requested %u, eligible %u, already published %u",region.requestedProbes,region.eligibleProbes,region.publishedEligible);
                    ImGui::Text("Published this frame %u, deferred/failed %u, geometry reused %u",region.completedProbes,region.failedProbes,region.reusedGeometry);
                    ImGui::Text("Residency new %u, missing %u, max eligible age %u frames",region.newResidency,region.missingResidency,region.maximumEligibleAge);
                    ImGui::Text("Outside-strict-frustum publications %u",region.offscreenPublications);
                    ImGui::Text("Support policy %u: outside envelope %u, without request %u, primary outside strict %u",
                        region.support.x,region.support.y,region.support.z,region.support.w);
                    ImGui::Text("Transport support %u: inside envelope %u, overflow %u, outside envelope %u",region.transportRequests.x,
                        region.transportRequests.y,region.transportRequests.z,region.transportRequests.w);
                    ImGui::Text("Pressure: request list %u, pool %u, admission budget %u, generation %u",
                        region.residencyPressure.x,region.residencyPressure.y,region.residencyPressure.z,region.residencyPressure.w);
                    ImGui::Text("Query failures: height %u, page %u, steps %u, coverage %u",
                        region.queryFailures.x,region.queryFailures.y,region.queryFailures.z,region.queryFailures.w);
                }
			}
            const auto& consumers = completed.consumers;
            if (!consumers.available) ImGui::TextDisabled("No completed screen GI frame is available.");
            else
            {
                VansGraphics::VansEditorWidgets::TaskSpacing();
                ImGui::Text("Screen GI completed render frame: %llu", static_cast<unsigned long long>(consumers.renderFrameNumber));
                if (consumers.profilerFrameIndex != UINT64_MAX)
                    ImGui::Text("Screen GI profiler frame: %llu", static_cast<unsigned long long>(consumers.profilerFrameIndex));
                const auto count = [](const char* label, uint64_t value)
                { ImGui::Text("%s: %llu", label, static_cast<unsigned long long>(value)); };
                const auto& receiver = consumers.receiver;
                count("Receiver stable anchors", receiver.stableAnchors);
                count("Receiver prepared anchors", receiver.preparedAnchors);
                count("Receiver invalidation anchors", receiver.invalidatedAnchors);
                count("Bias invocations / hardware", receiver.biasHardwareInvocations);
                count("Bias invocations / world", receiver.biasWorldInvocations);
                count("Visibility invocations / hardware", receiver.visibilityHardwareInvocations);
                count("Visibility invocations / world", receiver.visibilityWorldInvocations);
                count("Receiver buffer clear bytes", receiver.clearBytes);
                count("Receiver and probe history copy bytes", receiver.historyCopyBytes);
                count("SSGI cache texels", consumers.ssgi.cacheTexels);
                count("SSGI reconstruction pixels", consumers.ssgi.reconstructedPixels);
                count("SSGI temporal pixels", consumers.ssgi.temporalPixels);
                count("SSGI filter pixels / all passes", consumers.ssgi.filteredPixels);
                count("Sky updated cells / six directions each", consumers.ambientSky.updatedCells);
                count("Sky clear-test cells", consumers.ambientSky.clearTestCells);
                ImGui::TextDisabled("Submitted work domains, excluding padding; shaders may exit early or issue multiple queries.");
                ImGui::TextDisabled("These are not executed ray counts. Probe and screen work retain independent completion identities.");
                if(consumers.ssgi.directionalAvailable)
                {
                    ImGui::SeparatorText("Completed directional screen queries");
                    count("Directions per anchor",consumers.ssgi.directionCount);
                    count("Executed screen rays",consumers.ssgi.tracedRays);
                    count("Reliable screen hits",consumers.ssgi.screenHits);
                    count("World L fallbacks",consumers.ssgi.worldFallbacks);
                    count("Unknown world directions",consumers.ssgi.unknownDirections);
                    count("Unsupported pixels / direct DDGI E/pi",consumers.ssgi.irradianceFallbackPixels);
                    count("Valid anchors",consumers.ssgi.validAnchors);
                    count("Source history rejections",consumers.ssgi.sourceHistoryRejects);
                    count("Surface history rejections",consumers.ssgi.surfaceHistoryRejects);
                    count("Color history rejections",consumers.ssgi.colorHistoryRejects);
                    count("Valid receiving pixels",consumers.ssgi.validPixels);
                    count("Unknown receiving pixels",consumers.ssgi.unknownPixels);
                    count("World-only receiving pixels",consumers.ssgi.fallbackPixels);
                    count("Sky L directions",consumers.ssgi.skyDirections);
                }
            }
		}
        if (VansEditorWidgets::SectionHeader("GI Resource Memory", u8"GI 资源显存"))
        {
            if (!memory.Available()) ImGui::TextDisabled("No published GI resources.");
            const auto mib = [](uint64_t bytes) { return double(bytes) / (1024.0 * 1024.0); };
            ImGui::Text("Active allocations: %.3f MiB; pending retirement: %.3f MiB",
                mib(memory.ActiveAllocationBytes()), mib(memory.retiredAllocationBytes));
            ImGui::Text("Published + retired peak: %.3f MiB", mib(memory.publishedRetainedPeakBytes));
            if (ImGui::BeginTable("GIResourceOwners", 4, ImGuiTableFlags_RowBg | (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
            {
                for (const char* label : {"Owner", "Requested buffer MiB", "Buffer allocation MiB", "Image allocation MiB"})
                    ImGui::TableSetupColumn(label);
                ImGui::TableHeadersRow();
                const auto row = [&](const char* name, const VansGraphics::VansGIMemoryUsage& usage)
                {
                    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted(name);
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(usage.bufferCapacityBytes));
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(usage.bufferAllocationBytes));
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(usage.imageAllocationBytes));
                };
                row("World", memory.probes.world);
                row("Shared probe data", memory.probes.shared);
                row("Frame probe scratch", memory.probes.frameScratch);
                row("Probe previews", memory.probes.previews);
                row("Receiver visibility", memory.receiver);
                row("SSGI", memory.ssgi);
                row("Ambient specular sky", memory.ambientSky);
                ImGui::EndTable();
            }
            if (ImGui::BeginTable("GIResourceRegions", 6, ImGuiTableFlags_RowBg | (ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBodyUntilResize)))
            {
                for (const auto* label : {"Region", "Physical probes", "Ray capacity", "Requested buffer MiB", "Buffer allocation MiB", "Image allocation MiB"})
                    ImGui::TableSetupColumn(label);
                ImGui::TableHeadersRow();
                for (uint32_t i = 0; i < memory.probes.regionCount; ++i)
                {
                    const auto& region = memory.probes.regions[i];
                    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::Text("%u", region.stableId);
                    ImGui::TableNextColumn(); ImGui::Text("%u", region.physicalProbes);
                    ImGui::TableNextColumn(); ImGui::Text("%llu", static_cast<unsigned long long>(region.rayCapacity));
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(region.storage.bufferCapacityBytes));
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(region.storage.bufferAllocationBytes));
                    ImGui::TableNextColumn(); ImGui::Text("%.3f", mib(region.storage.imageAllocationBytes));
                }
                ImGui::EndTable();
            }
            ImGui::TextDisabled("VMA allocation sizes; not heap reservation or OS VRAM residency.");
            ImGui::TextDisabled("Scope: probe/world, previews, receiver, SSGI and sky-cache storage; excludes shared scene geometry and pipelines.");
            ImGui::TextDisabled("Peak covers published resources and pending retirement on this device; excludes candidate creation and staging.");
        }
	};
	const auto drawSettings = [&]()
	{
		if (ImGui::Button("Apply Runtime GI Settings"))
		{
			draftSettings.available = true;
			applyFailed = !giAPI.ApplyGISettings(draftSettings);
			if (!applyFailed) { draftInitialized = false; refreshGIResources = true; }
		}
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Reset Draft From Runtime").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button("Reset Draft From Runtime"))
		{
			draftSettings = settings;
			applyFailed = false;
		}
		if (applyFailed)
			ImGui::TextWrapped("GI settings could not be applied. Previous lighting is retained; see the log for details.");
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Store Runtime GI in Scene").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		if (ImGui::Button("Store Runtime GI in Scene"))
			giAPI.SaveGIConfiguration();
		VansEditorWidgets::TaskSpacing();

		if (VansEditorWidgets::SectionHeader("GI Path", u8"GI 路径", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int mode = draftSettings.mode == VansGIMode::FixedWorldDDGI ? 1 : 0;
			if (ImGui::Combo("Initialization Mode", &mode, "Clipmap DDGI\0Fixed World DDGI\0"))
				draftSettings.mode = mode == 1 ? VansGIMode::FixedWorldDDGI : VansGIMode::ClipmapDDGI;
			ImGui::TextDisabled("Apply rebuilds GI resources. Store and Save Scene selects the path on the next load.");
			if (draftSettings.mode == VansGIMode::FixedWorldDDGI)
			{
				auto& fixed = draftSettings.fixedWorld;
				ImGui::DragFloat("Minimum World Probe Spacing (m)", &fixed.minProbeSpacing, 0.01f, 0.001f, 100.0f, "%.3f");
				ImGui::InputScalar("World Probe Level Count", ImGuiDataType_U32, &fixed.levelCount);
				ImGui::InputScalar("World Probe Pool (MiB)", ImGuiDataType_U32, &fixed.residentPoolMiB);
                ImGui::DragFloat("World Trace Distance (m)",&fixed.trace.maxDistance,1.f,0.001f,10000.f);
                ImGui::DragFloat("Sky Trace Limit (m)", &fixed.skyTraceMaxDistance, 1.0f, 0.0f, 10000.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Extend world probe rays only when they can leave the world bounds within this limit. 0 disables extension.");
                ImGui::SliderFloat("Screen Probe Hardware Trace Distance (m)", &draftSettings.screenProbeHardwareTraceDistance,
                    0.0f, kScreenProbeHardwareTraceMaxDistance, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("On a screen miss, fill missing world lighting with a short hardware ray. 0 disables tracing.");
                ImGui::DragFloat("World Trace Min Voxel Size (m)",&fixed.trace.minVoxelSize,0.01f,0.f,128.f);
                ImGui::DragFloat("World Scatter Min Voxel Size (m)",&fixed.trace.scatterMinVoxelSize,0.01f,0.f,128.f);
                ImGui::DragFloat("World Normal Bias (m)",&fixed.normalBias,0.005f,0.f,10.f);
				if (fixed.IsValid()) ImGui::Text("Maximum World Probe Spacing: %.3f m", fixed.MaximumProbeSpacing());
			}
		}
		if (VansEditorWidgets::SectionHeader("Terrain and PCG GI"))
		{
			auto& world = draftSettings.world;
			ImGui::Checkbox("Enable Terrain and PCG GI", &world.enabled);
			ImGui::BeginDisabled(!world.enabled);
			ImGui::DragFloat("Finest Voxel Size (m)", &world.voxelSize, 0.025f, 0.125f, 4.0f);
			ImGui::DragFloat("Detail Coverage Radius (m)", &world.coverageDistance, 1.0f, 16.0f, 2048.0f);
			ImGui::DragFloat("Canopy Extinction", &world.extinctionScale, 0.01f, 0.0f, 16.0f);
			ImGui::InputScalar("Minimum Voxel Levels", ImGuiDataType_U32, &world.levelCount);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Far voxels become coarser when needed to keep half the brick budget available for nearby detail.");
			ImGui::InputScalar("World Brick Budget", ImGuiDataType_U32, &world.maxBricks);
			ImGui::InputScalar("Brick Updates Per Frame", ImGuiDataType_U32, &world.bricksPerFrame);
			ImGui::InputScalar("World Trace Step Budget", ImGuiDataType_U32, &world.maxTraceSteps);
			ImGui::EndDisabled();
			ImGui::TextDisabled("Trees and shrubs use whole-model voxels. Grass only receives GI.");
			ImGui::TextDisabled("Disabled: no world GI resources or updates. Apply uses the safe resource transaction.");
		}
		if (VansEditorWidgets::SectionHeader("Ambient Sky Reflection Visibility"))
		{
			auto& sky = draftSettings.ambientSkyCache;
			ImGui::Checkbox("Enable Ambient Sky Cache", &sky.enabled);
			ImGui::BeginDisabled(!sky.enabled);
			ImGui::DragFloat("Cache Cell Spacing (m)", &sky.gridSpacing, 0.1f, 2.0f, 16.0f, "%.1f");
			ImGui::InputScalar("Cell Updates Per Frame", ImGuiDataType_U32, &sky.cellUpdatesPerFrame);
			sky.cellUpdatesPerFrame = std::clamp(sky.cellUpdatesPerFrame, 1u, settings.maximumAmbientSkyCellUpdatesPerFrame);
			ImGui::TextDisabled("Six direction queries per cell (%u queries per frame).", sky.cellUpdatesPerFrame * 6u);
			ImGui::EndDisabled();
			ImGui::TextDisabled("Only the uncovered sky part of ambient specular is attenuated; SSR, local probes, SSGI and direct lighting remain unchanged.");
			ImGui::TextDisabled("The cache traces the terrain and vegetation GIWorld and falls back to full sky visibility while coverage is unavailable.");
		}

		if (VansEditorWidgets::SectionHeader("Placement", ImGuiTreeNodeFlags_DefaultOpen))
		{
			auto& placement = draftSettings.placement;
			ImGui::TextDisabled("Refinement limits are shared by adaptive regions; frame budgets cover all regions.");
			ImGui::DragFloat("Minimum Probe Spacing (m)", &placement.minProbeSpacing, 0.01f, 0.001f, 100.0f, "%.3f");
			ImGui::DragFloat("Maximum Probe Spacing (m)", &placement.maxProbeSpacing, 0.05f, 0.001f, 1000.0f, "%.3f");
			ImGui::DragFloat("Parent GI Maximum Cell Size (m)", &placement.parentProbeMaxSize, 0.05f, 0.001f, 1000.0f, "%.3f");
			ImGui::InputScalar("Resident Atlas Cache (MiB)", ImGuiDataType_U32, &placement.residentAtlasMiB);
			ImGui::InputScalar("Probe Updates Per Frame", ImGuiDataType_U32, &placement.maxProbeUpdatesPerFrame);
			ImGui::InputScalar("Rays Per Frame", ImGuiDataType_U32, &placement.maxRaysPerFrame);
			ImGui::TextDisabled("GI placement is independent of reflection placement. 0.5 m is a configurable default.");
			ImGui::TextDisabled("Apply changes the runtime preview. Store Runtime GI in Scene stages the applied settings; Save Scene writes the file.");
		}

		if (draftSettings.regions.empty() || settings.regions.empty())
		{
			if (draftSettings.mode == VansGIMode::FixedWorldDDGI)
				ImGui::TextDisabled("Fixed World DDGI uses the loaded scene bounds.");
			else if (draftSettings.regions.empty())
			{
				ImGui::TextDisabled("No GI probe regions configured.");
				if (ImGui::Button("Add Region"))
				{
					draftSettings.regions.emplace_back();
					draftSettings.selectedRegionIndex = 0;
				}
			}
			if (!draftSettings.regions.empty() && settings.regions.empty())
				ImGui::TextDisabled("Apply to initialize the configured regions.");
			return;
		}
		if (ImGui::BeginCombo("Region", draftSettings.regions[std::min<std::size_t>(
            draftSettings.selectedRegionIndex, draftSettings.regions.size() - 1u)].name.c_str()))
        {
            for (std::uint32_t index = 0; index < draftSettings.regions.size(); ++index)
            {
                ImGui::PushID(static_cast<int>(index));
                if (ImGui::Selectable(draftSettings.regions[index].name.c_str(), index == draftSettings.selectedRegionIndex))
                    draftSettings.selectedRegionIndex = index;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(draftSettings.regions.size() >= settings.maximumRegionCount);
        if (ImGui::Button("Add Region"))
        {
            auto region = draftSettings.regions[std::min<std::size_t>(draftSettings.selectedRegionIndex, draftSettings.regions.size() - 1u)];
            region.stableId = 1u;
            for (const auto& existing : draftSettings.regions) region.stableId = std::max(region.stableId, existing.stableId + 1u);
            region.name = "GI Region " + std::to_string(region.stableId);
            draftSettings.regions.push_back(std::move(region));
            draftSettings.selectedRegionIndex = static_cast<std::uint32_t>(draftSettings.regions.size() - 1u);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Remove Region"))
        {
            const auto index = std::min<std::size_t>(draftSettings.selectedRegionIndex, draftSettings.regions.size() - 1u);
            draftSettings.regions.erase(draftSettings.regions.begin() + index);
            draftSettings.selectedRegionIndex = draftSettings.regions.empty() ? 0u :
                static_cast<std::uint32_t>(std::min(index, draftSettings.regions.size() - 1u));
        }
        if (draftSettings.regions.empty())
            return;
		const std::uint32_t selectedIndex = std::min<std::uint32_t>(
			draftSettings.selectedRegionIndex,
			static_cast<std::uint32_t>(draftSettings.regions.size() - 1u));
		draftSettings.selectedRegionIndex = selectedIndex;
		auto& draftRegion = draftSettings.regions[selectedIndex];
		const auto& selectedRuntimeRegion = *runtimeRegion;
		if (VansEditorWidgets::SectionHeader("Probe Volume", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int placementMode = static_cast<int>(draftRegion.mode);
            if (ImGui::Combo("Placement Mode", &placementMode, "Uniform\0Adaptive\0"))
            {
                draftRegion.mode = static_cast<Vans::EditorAPI::GIRegionPlacementMode>(placementMode);
                if (draftRegion.mode == Vans::EditorAPI::GIRegionPlacementMode::Adaptive) draftRegion.followView = false;
            }
            ImGui::Checkbox("Enabled", &draftRegion.enabled);
			ImGui::Checkbox("Terrain / PCG Region", &draftRegion.worldOnly);
            ImGui::BeginDisabled(draftRegion.mode == Vans::EditorAPI::GIRegionPlacementMode::Adaptive);
            ImGui::Checkbox("Follow View", &draftRegion.followView);
            ImGui::EndDisabled();
			ImGui::TextDisabled("Follow View uses a fixed rolling grid. Terrain / PCG selects additional geometry sources.");
			int gridDimensions[3] = {
				static_cast<int>(draftRegion.gridDimensions.x),
				static_cast<int>(draftRegion.gridDimensions.y),
				static_cast<int>(draftRegion.gridDimensions.z) };
			if (ImGui::DragInt3("Grid Dimensions XYZ", gridDimensions, 1.0f, 1, 256))
			{
				draftRegion.overrideGridDimensions = true;
				draftRegion.gridDimensions = {
					static_cast<float>(std::clamp(gridDimensions[0], 1, 256)),
					static_cast<float>(std::clamp(gridDimensions[1], 1, 256)),
					static_cast<float>(std::clamp(gridDimensions[2], 1, 256)) };
			}

			if (ImGui::DragFloat("Probe Spacing", &draftRegion.probeSpacing, 0.01f, 0.001f, 100.0f, "%.3f"))
			{
				draftRegion.probeSpacing = std::max(draftRegion.probeSpacing, 0.001f);
			}
            ImGui::BeginDisabled(draftRegion.followView);
			ImGui::DragFloat3("Region Center", &draftRegion.regionCenter.x, 0.05f);
            ImGui::EndDisabled();
			ImGui::DragFloat("Normal Bias", &draftRegion.normalBias, 0.005f, 0.0f, 10.0f, "%.3f");
			ImGui::DragFloat("Max Ray Distance", &draftRegion.trace.maxDistance, 0.1f, 0.001f, 10000.0f, "%.2f");
            ImGui::DragFloat("Trace Min Voxel Size", &draftRegion.trace.minVoxelSize, 0.01f, 0.0f, 128.0f, "%.3f m");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Minimum voxel size for geometry queries. 0 uses the finest resident level. Independent of probe spacing.");
            ImGui::DragFloat("Scatter Min Voxel Size", &draftRegion.trace.scatterMinVoxelSize, 0.01f, 0.0f, 128.0f, "%.3f m");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Minimum voxel size for incoming scattering queries; also bounded by the world field's scattering floor.");
			ImGui::DragFloat("Volume Fade Distance", &draftRegion.volumeFadeDistance, 0.05f, 0.0f, 1000.0f, "%.2f");

			const float draftVolumeSize[3] = {
				draftRegion.gridDimensions.x * draftRegion.probeSpacing,
				draftRegion.gridDimensions.y * draftRegion.probeSpacing,
				draftRegion.gridDimensions.z * draftRegion.probeSpacing };
			const std::uint32_t draftTotalProbeCount =
				static_cast<std::uint32_t>(draftRegion.gridDimensions.x) *
				static_cast<std::uint32_t>(draftRegion.gridDimensions.y) *
				static_cast<std::uint32_t>(draftRegion.gridDimensions.z);
			ImGui::Text("Applied Author Grid: %u x %u x %u",
				static_cast<unsigned>(selectedRuntimeRegion.gridDimensions.x),
				static_cast<unsigned>(selectedRuntimeRegion.gridDimensions.y),
				static_cast<unsigned>(selectedRuntimeRegion.gridDimensions.z));
            ImGui::Text("Probe Storage: %u x %u x %u", storageDimensions.x, storageDimensions.y, storageDimensions.z);
			ImGui::Text("GI Regions: %u, Regular Layout Probes: %u",
				static_cast<unsigned>(settings.regions.size()),
				static_cast<unsigned>(settings.totalProbeCount));
			ImGui::Text("Regular Layout Ray Capacity Bound: %llu",
				static_cast<unsigned long long>(settings.totalRayCacheEntries));
			ImGui::Text("Draft Regular Grid Probes: %u", draftTotalProbeCount);
			ImGui::Text("Draft Volume Size: %.2f x %.2f x %.2f", draftVolumeSize[0], draftVolumeSize[1], draftVolumeSize[2]);
			ImGui::Text("Runtime Min: %.2f, %.2f, %.2f", selectedRuntimeRegion.volumeMin.x, selectedRuntimeRegion.volumeMin.y, selectedRuntimeRegion.volumeMin.z);
			ImGui::Text("Runtime Max: %.2f, %.2f, %.2f", selectedRuntimeRegion.volumeMax.x, selectedRuntimeRegion.volumeMax.y, selectedRuntimeRegion.volumeMax.z);
			if (!settings.regions.empty() && ImGui::TreeNode("Configured Regions"))
			{
				for (size_t index = 0; index < settings.regions.size(); ++index)
				{
					const auto& region = settings.regions[index];
					ImGui::Text("%u: %s %s | %u regular probes | %llu ray capacity bound",
						static_cast<unsigned>(index),
						region.name.c_str(),
						region.enabled ? "enabled" : "disabled",
						static_cast<unsigned>(region.totalProbeCount),
						static_cast<unsigned long long>(region.rayCacheEntries));
				}
				ImGui::TreePop();
			}
		}

		if (VansEditorWidgets::SectionHeader("Update", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int samplingResolution = draftRegion.raysPerProbe <= 100u ? 0 : 1;
			if (ImGui::Combo("Directional Resolution", &samplingResolution, "10 x 10\0" "20 x 20\0"))
				draftRegion.raysPerProbe = samplingResolution == 0 ? 100u : 400u;

			ImGui::DragFloat("Max Indirect Radiance", &draftSettings.maxIndirectRadiance, 0.05f, 0.0f, 1000.0f, "%.3f");
			ImGui::DragFloat("Max Probe Radiance", &draftSettings.maxProbeRadiance, 0.05f, 0.0f, 1000.0f, "%.3f");
			ImGui::DragFloat("Distance Sharpness", &draftSettings.distanceSharpness, 0.1f, 8.0f, 16.0f, "%.2f");

            ImGui::TextDisabled("Directional resolution controls each complete estimate. Cached geometry can be relit without retracing.");
		}

		if (VansEditorWidgets::SectionHeader("Visualization", ImGuiTreeNodeFlags_DefaultOpen))
		{
			draftSettings.showProbeGizmos = settings.showProbeGizmos;
			draftSettings.showProbeVolume = settings.showProbeVolume;
			draftSettings.gizmoStride = settings.gizmoStride;
			bool visualizationChanged = ImGui::Checkbox("Show GI Probe Positions", &draftSettings.showProbeGizmos);
			visualizationChanged |= ImGui::Checkbox("Show GI Volume Bounds", &draftSettings.showProbeVolume);

			int stride = static_cast<int>(draftSettings.gizmoStride);
			const int maxGridDimension = std::max(1, static_cast<int>(std::max({
				selectedRuntimeRegion.gridDimensions.x, selectedRuntimeRegion.gridDimensions.y, selectedRuntimeRegion.gridDimensions.z })));
			if (ImGui::SliderInt("Probe Gizmo Stride", &stride, 1, maxGridDimension))
			{
				draftSettings.gizmoStride = static_cast<std::uint32_t>(std::max(1, stride));
				visualizationChanged = true;
			}
			if (visualizationChanged)
				giAPI.SetGIProbeVisualization(draftSettings.showProbeGizmos, draftSettings.showProbeVolume, draftSettings.gizmoStride);
			ImGui::TextDisabled("Display changes apply immediately. Stride 1 shows every probe.");

			ImGui::DragFloat("DDGI Atlas Exposure", &draftSettings.debugExposure, 0.05f, 0.001f, 64.0f, "%.3f");
			VansGraphics::VansEditorWidgets::TaskSpacing();
			ImGui::Checkbox("Deferred: DDGI Probe Irradiance Only", &draftSettings.probeOnlyDeferredOutput);
			if (draftSettings.mode == VansGIMode::FixedWorldDDGI)
				ImGui::Checkbox("Reference: full angular world fallback", &draftSettings.fullAngularWorldFallbackReference);
			ImGui::Checkbox("Reference: 64 screen directions", &draftSettings.fullAngularScreenReference);
			ImGui::DragFloat("Deferred Probe Display Exposure", &draftSettings.probeOnlyDeferredExposure, 0.05f, 0.001f, 64.0f, "%.3f");
			ImGui::TextDisabled("Directly displays the per-pixel DDGI atlas sample. SSGI, sky, direct lighting and BRDF are skipped.");

			VansGraphics::VansEditorWidgets::TaskSpacing();
			const auto debugSnapshot = giAPI.GetGIProbeDebugSnapshot();
			if (debugSnapshot && debugSnapshot->available)
			{
				ImGui::Text("Physical probes: %u; displayed: %u", debugSnapshot->physicalProbeCount, static_cast<unsigned>(debugSnapshot->probes.size()));
				ImGui::TextDisabled("Generated positions refresh with the layout. Relocation and lighting are shown in RT Preview.");
			}
			else if (draftSettings.showProbeGizmos && selectedRuntimeRegion.mode == Vans::EditorAPI::GIRegionPlacementMode::Adaptive)
				ImGui::TextDisabled("No generated positions are available for the selected GI region.");
		}

	};

	const auto drawGIRTPreview = [&]()
	{
		if (!runtimeRegion && !fixedWorld)
		{
			ImGui::TextDisabled("Apply a probe region to preview its cache.");
			return;
		}

		static int zSlice = 0;
		static int rayIndex = 2;
		static bool followActiveSlice = true;
		static float previewExposure = 1.0f;
		static float positionScale = 0.05f;
		static bool livePreview = true;
		static std::vector<Vans::EditorAPI::RenderTexturePreview> previews;
		static double lastPreviewRequestTime = -1.0;
		static std::uint32_t lastSlice = 0;
		static int lastRayIndex = -1;
		static float lastPreviewExposure = -1.0f;
		static float lastPositionScale = -1.0f;

		const int maxZSlice = std::max(0, static_cast<int>(storageDimensions.z) - 1);
		const int maxRayIndex = previewRegion ? std::max(0, static_cast<int>(previewRegion->raysPerProbe) - 1) : 0;
		zSlice = std::clamp(zSlice, 0, maxZSlice);
		rayIndex = std::clamp(rayIndex, 0, maxRayIndex);
		if (maxZSlice > 0)
		{
			ImGui::Checkbox("Follow Current Active Z Slice", &followActiveSlice);
			if (!followActiveSlice)
				ImGui::SliderInt("Probe Z Slice", &zSlice, 0, maxZSlice);
		}
		if (maxRayIndex > 0)
			ImGui::SliderInt("Probe Ray", &rayIndex, 0, maxRayIndex);
		ImGui::DragFloat("Position Display Scale", &positionScale, 0.001f, 0.0001f, 10.0f, "%.4f");
		ImGui::DragFloat("RT Preview Exposure", &previewExposure, 0.05f, 0.001f, 128.0f, "%.3f");

		ImGui::Checkbox("Live RT Preview", &livePreview);
		VansEditorWidgets::SameLineIfFits(ImGui::CalcTextSize("Refresh RT Preview").x + ImGui::GetStyle().FramePadding.x * 2.0f);
		const bool refreshRequested = ImGui::Button("Refresh RT Preview");
		const bool useActiveSlice = maxZSlice == 0 || followActiveSlice;
		const std::uint32_t requestedSlice = useActiveSlice ? 0xffffffffu : static_cast<std::uint32_t>(zSlice);
		const bool previewParamsChanged =
			lastSlice != requestedSlice || lastRayIndex != rayIndex ||
			lastPreviewExposure != previewExposure || lastPositionScale != positionScale;
		const double now = ImGui::GetTime();
		const bool livePreviewDue = livePreview &&
			(previewParamsChanged || lastPreviewRequestTime < 0.0 || (now - lastPreviewRequestTime) >= 0.25);
		if (refreshGIResources || refreshRequested || livePreviewDue)
		{
			previews = giAPI.RequestGIRTPreviews(requestedSlice, static_cast<std::uint32_t>(rayIndex),
				previewExposure, positionScale);
			lastPreviewRequestTime = now;
			lastSlice = requestedSlice;
			lastRayIndex = rayIndex;
			lastPreviewExposure = previewExposure;
			lastPositionScale = positionScale;
			refreshGIResources = false;
		}

		if (storageDimensions.x && storageDimensions.y)
		{
			const std::string sliceLabel = useActiveSlice
				? "current active Z" : "Z=" + std::to_string(zSlice) + "/" + std::to_string(maxZSlice);
			ImGui::Text("Storage slice: %u x %u, %s", storageDimensions.x, storageDimensions.y, sliceLabel.c_str());
		}
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("All RT, DDGI and SSGI Probe Cache diagnostic targets refresh together. Probe Ray addresses the current complete probe update.");
		ImGui::TextDisabled("Screen Probe Cache Radiance blends screen queries with DDGI or sky lighting. Surface shows geometric normal and linear depth.");
		ImGui::PopTextWrapPos();

		if (previews.empty())
		{
			ImGui::TextDisabled("Waiting for GI preview resources.");
			return;
		}

		const int columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x /
			(240.0f * VansEditorTheme::ContentScale())), 1, 3);
		if (!ImGui::BeginTable("AllGIRTPreviews", columns, ImGuiTableFlags_SizingStretchSame))
			return;
		for (const auto& preview : previews)
		{
			if (!preview.texture || !preview.width || !preview.height)
				continue;
			ImGui::TableNextColumn();
			ImGui::TextWrapped("%s", preview.name.c_str());
			const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
			const float aspect = static_cast<float>(preview.width) / static_cast<float>(preview.height);
			ImGui::Image(preview.texture, ImVec2(width, width / aspect));
		}
		ImGui::EndTable();
	};

	if (ImGui::BeginTabBar("GIInspectorTabs"))
	{
		if (ImGui::BeginTabItem(u8"运行诊断", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansScrollableBody body("##gi-diagnostics", 0.0f);
			drawDiagnostics();
			body.Close();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem(u8"设置", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansScrollableBody body("##gi-settings", 0.0f);
			drawSettings();
			body.Close();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem(u8"探针缓存预览", nullptr, ImGuiTabItemFlags_NoPushId))
		{
			VansEditorWidgets::VansScrollableBody body("##gi-previews", 0.0f);
			drawGIRTPreview();
			body.Close();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}

	ImGui::End();
}

} // namespace VansGraphics
