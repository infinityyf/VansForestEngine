#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "../PathTracingCore/VansPathTracer.h"
#include "VansVKMemoryAllocator.h"
#include "VansRenderPass.h"
#include "VansRenderGraphVulkanSync.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansTemporalProjection.h"
#include "../WaterCore/VansWaterSystem.h"
#include "../UpscalingCore/VansTemporalJitterSequence.h"
#include "../../../Graphics/Vulkan/VansStreamlineRuntime.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../../RuntimeCore/VansRuntimePhaseGuard.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <stdexcept>

namespace VansGraphics
{
	bool VansVKDevice::PrepareTemporalUpscaleResources(VansVKCommandBuffer& commandBuffer)
	{
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr)
			return false;
		const std::uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
        const bool temporal=UsesTemporalSurfaceOutputs();
        if(temporal && !m_TemporalSurface.Published())
            throw std::runtime_error("Temporal surface inputs were not published by this frame");
        const auto frameSlot = GetFrameResourceSlot();
        if (!m_PathTracer) m_OpaqueTemporalHints.Resolve(commandBuffer,
            {renderPassManager->GetOpaqueTemporalHints(gbufferTargetSlot),
                renderPassManager->GetOpaqueTemporalReactive(gbufferTargetSlot),
                temporal ? &m_TemporalSurface.Images(frameSlot).reactive : nullptr},
            {m_RenderWidth, m_RenderHeight}, frameSlot, GetFrameRecordingSerial());


		// These are the final layouts declared by the scene-color, GBuffer and
		// motion-vector render passes. Render-pass implicit transitions do not pass
		// through VansVKImage::SetImageMemoryBarrier, so synchronize the resources
		// and refresh their tracked layouts before either temporal upscaler reads them.
		// Vulkan resource state is mandatory in sl::Resource and must describe the
		// state at the point where slEvaluateFeature records its work.
		auto synchronizeReadOnlyInput = [&](VansVKImage& image,
			VkPipelineStageFlags producerStages,
			VkAccessFlags producerAccess,
			VkImageLayout readOnlyLayout)
		{
			if (image.GetImage() == VK_NULL_HANDLE)
				return false;
			VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
				commandBuffer,
				image,
				producerStages,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				producerAccess,
				VK_ACCESS_SHADER_READ_BIT,
				readOnlyLayout,
				readOnlyLayout);
			return true;
		};

		if (!synchronizeReadOnlyInput(
			renderPassManager->GetColor(),
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ||
			!synchronizeReadOnlyInput(
				renderPassManager->GetDepth(gbufferTargetSlot),
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
					VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
					VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) ||
			!synchronizeReadOnlyInput(
				renderPassManager->GetMotionVector(gbufferTargetSlot),
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		{
			return false;
		}

        if(temporal)
        {
            for (auto* image : m_TemporalSurface.Images(frameSlot).All())
                if(!synchronizeReadOnlyInput(*image,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) return false;
        }

		if (auto* exposureImage = m_Exposure.Images().multiplier)
		{
			if (exposureImage->GetImage() == VK_NULL_HANDLE)
				return false;
			VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
				commandBuffer,
				*exposureImage,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_ACCESS_SHADER_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL,
				VK_IMAGE_LAYOUT_GENERAL);
		}
		return true;
	}

	bool VansVKDevice::BuildDLSSDispatch(VansStreamlineDLSSDispatch& output)
	{
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr || !m_HasCurrentRenderView)
			return false;

		const std::uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
		VansVKImage& color = renderPassManager->GetColor();
        const bool temporal=UsesTemporalSurfaceOutputs();
        auto* surface = temporal ? &m_TemporalSurface.Images(GetFrameResourceSlot()) : nullptr;
        VansVKImage& depth = surface ? surface->depth : renderPassManager->GetDepth(gbufferTargetSlot);
        VansVKImage& motion = surface ? surface->motion : renderPassManager->GetMotionVector(gbufferTargetSlot);
		const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
		const VansTemporalCameraSnapshot cameraSnapshot =
			CaptureTemporalCameraSnapshot();
		output = {};
		output.commandBuffer = CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
		output.color = { color.GetImage(), color.GetImageView(),
			color.GetImageCreateInfo(), color.GetImageLayout() };
		output.depth = { depth.GetImage(), depth.GetImageView(),
			depth.GetImageCreateInfo(), depth.GetImageLayout() };
		output.motionVectors = { motion.GetImage(), motion.GetImageView(),
			motion.GetImageCreateInfo(), motion.GetImageLayout() };
		if (!m_PathTracer)
        {
            auto& reactive = renderPassManager->GetOpaqueTemporalReactive(gbufferTargetSlot);
            output.biasCurrentColorHint = { reactive.GetImage(), reactive.GetImageView(),
                reactive.GetImageCreateInfo(), reactive.GetImageLayout() };
        }

		output.output = { m_UpscalerOutputImage.GetImage(),
			m_UpscalerOutputImage.GetImageView(),
			m_UpscalerOutputImage.GetImageCreateInfo(),
			m_UpscalerOutputImage.GetImageLayout() };
		output.renderWidth = m_RenderWidth;
		output.renderHeight = m_RenderHeight;
		output.outputWidth = outputExtent.width;
		output.outputHeight = outputExtent.height;
		output.frameTokenIndex = static_cast<std::uint32_t>(CurrentFrameContext().frameNumber);
		if (m_PathTracer && m_PathTracingConfig.RequestsRR())
        {
            const auto guides = m_PathTracer->GetReconstructionGuides();
            const auto tag = [](VansVKImage& image) -> VansStreamlineImageResource {
                return {image.GetImage(),image.GetImageView(),image.GetImageCreateInfo(),image.GetImageLayout()};
            };
            output.diffuseAlbedo = tag(guides.diffuse);
            output.specularAlbedo = tag(guides.specular);
            output.normalRoughness = tag(guides.normalRoughness);
            output.specularHitDistance = tag(guides.hitDistance);
        }
        output.jitterPixels = cameraSnapshot.jitter.samplePixels;
		output.motionVectorScale = { -1.0f, -1.0f };
		output.view = cameraSnapshot.view;
		output.projection = cameraSnapshot.projection;
		output.previousViewProjection = cameraSnapshot.previousViewProjection;
		output.cameraPosition = cameraSnapshot.position;
		output.cameraUp = cameraSnapshot.up;
		output.cameraRight = cameraSnapshot.right;
		output.cameraForward = cameraSnapshot.forward;
		output.cameraNear = cameraSnapshot.nearClip;
		output.cameraFar = cameraSnapshot.farClip;
		output.cameraFovRadians = cameraSnapshot.fovRadians;

		if (auto* image = m_Exposure.Images().multiplier)
		{
			output.exposure = { image->GetImage(), image->GetImageView(),
				image->GetImageCreateInfo(), image->GetImageLayout() };
		}

		auto& history = m_UpscalerManager.GetHistory();
		const VansUpscalerConfig& effective = m_UpscalerManager.GetEffectiveConfig();
		history.ObserveFrame(
			cameraSnapshot.frameIndex, m_CurrentRenderView.cameraIdentity,
			{ m_RenderWidth, m_RenderHeight },
			{ outputExtent.width, outputExtent.height },
			effective.backend, effective.quality);
		output.reset = history.IsResetPending();
		return true;
	}

	bool VansVKDevice::BuildFSRFrameInput(VansFSRFrameInput& output)
	{
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr || !m_HasCurrentRenderView)
		{
			VANS_LOG_ERROR("[FSR] Cannot build frame input without render passes and an active camera");
			return false;
		}

		const std::uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
        auto* surface = m_TemporalSurface.Published() ? &m_TemporalSurface.Images(GetFrameResourceSlot()) : nullptr;
        auto& depth = surface ? surface->depth : renderPassManager->GetDepth(gbufferTargetSlot);
        auto& motionVector = surface ? surface->motion : renderPassManager->GetMotionVector(gbufferTargetSlot);
		auto& sceneColorHDR = renderPassManager->GetColor();
		const VkExtent2D displayExtent = m_FSRController.GetDisplayExtent();
		const VansTemporalCameraSnapshot cameraSnapshot =
			CaptureTemporalCameraSnapshot();

		output = {};
		output.color = sceneColorHDR.GetImage();
		output.colorCreateInfo = sceneColorHDR.GetImageCreateInfo();
		output.depth = depth.GetImage();
		output.depthCreateInfo = depth.GetImageCreateInfo();
		output.motionVectors = motionVector.GetImage();
		output.motionVectorsCreateInfo = motionVector.GetImageCreateInfo();
		output.renderWidth = m_RenderWidth;
		output.renderHeight = m_RenderHeight;
		output.displayWidth = displayExtent.width;
		output.displayHeight = displayExtent.height;
		output.cameraFovAngleVerticalRadians = cameraSnapshot.fovRadians;
		const VansDeviceDepthRange depthRange =
			ExtractVulkanDeviceDepthRange(cameraSnapshot.projection);
		if (!depthRange.valid || !depthRange.finiteFar)
		{
			VANS_LOG_ERROR("[FSR] Cannot derive a finite Vulkan device-depth range from the active projection");
			return false;
		}
		output.cameraNear = depthRange.nearDistance;
		output.cameraFar = depthRange.farDistance;
		const VansTemporalJitter& temporalJitter = cameraSnapshot.jitter;
		output.jitterSamplePixelX = temporalJitter.samplePixels.x;
		output.jitterSamplePixelY = temporalJitter.samplePixels.y;
		output.frameTimeDeltaMs = static_cast<float>(
			std::clamp(m_CurrentRenderTiming.renderDeltaSeconds * 1000.0, 1.0, 1000.0));
		output.preExposure = 1.0f;
		if (auto* image = m_Exposure.Images().multiplier)
		{
			output.exposure = image->GetImage();
			output.exposureCreateInfo = image->GetImageCreateInfo();
		}

		auto& history = m_UpscalerManager.GetHistory();
		const VansUpscalerConfig& effective = m_UpscalerManager.GetEffectiveConfig();
		history.ObserveFrame(
			cameraSnapshot.frameIndex,
			m_CurrentRenderView.cameraIdentity,
			{ output.renderWidth, output.renderHeight },
			{ output.displayWidth, output.displayHeight },
			effective.backend,
			effective.quality);
		output.reset = history.IsResetPending();
		return true;
	}

	void VansVKDevice::RecordTemporalUpscale(VansVKCommandBuffer& command)
	{
		VANS_PROFILE_SCOPE("Vulkan::RecordTemporalUpscale", Vans::ProfileCategory::CommandRecord);
		VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Temporal Upscale");
		const auto& config = m_UpscalerManager.GetEffectiveConfig();
		const bool dlss = m_DLSSEnabled && config.backend == VansUpscalerBackend::DLSS;
		if (dlss || m_FSREnabled)
		{
			// DLSS 还会在计算前清空输出，需覆盖传输写入。
			const auto layout = m_UpscalerOutputImage.GetImageLayout();
			const bool fresh = layout == VK_IMAGE_LAYOUT_UNDEFINED;
			VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, m_UpscalerOutputImage,
				fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : dlss ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT :
					VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (dlss ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0u),
				fresh ? 0u : dlss ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT :
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | (dlss ? VK_ACCESS_TRANSFER_WRITE_BIT : 0u),
				layout, VK_IMAGE_LAYOUT_GENERAL);
			bool dispatched = false;
			if (PrepareTemporalUpscaleResources(command))
			{
				if (dlss)
				{
					VansStreamlineDLSSDispatch input;
					if (BuildDLSSDispatch(input))
                    {
                        const bool rr=input.normalRoughness.image!=VK_NULL_HANDLE;
                        MarkGraphics(input.commandBuffer,rr ? "rr.begin" : "sr.begin");
                        dispatched=m_DLSSController.Dispatch(input);
                        MarkGraphics(input.commandBuffer,rr ? "rr.end" : "sr.end");
                    }
					command.InvalidateExternalBindings();
				}
				else
				{
					VansFSRFrameInput input;
					if (BuildFSRFrameInput(input))
					{
						RecordFSRMasks(command, input);
						dispatched = m_FSRController.DispatchUpscale(command.GetVKCommandBuffer(), input);
						if (dispatched) RestoreFSRDepthLayout(command);
					}
				}
			}
			if (dispatched)
			{
				m_RecordedTemporalFrameNumber = CurrentFrameContext().frameNumber;
				return;
			}
			m_UpscalerManager.GetHistory().RequestReset(VansUpscalerResetReason::DispatchFault);
			if (dlss && m_PathTracer)
			{
				VANS_LOG_ERROR("[PT] DLSS dispatch failed. Displaying the unreconstructed frame and resetting history");
			}
			else if (dlss)
			{
				m_UpscalerManager.ActivateRuntimeFallback(VansUpscalerBackend::FSR, config.quality,
					VansUpscalerFallbackReason::DispatchFailed, "DLSS dispatch failed; switching to FSR");
				m_UpscalerConfigDirty = true;
			}
			else VANS_LOG_ERROR("[FSR] Upscale failed; temporal reset remains pending");
		}
		if (m_UpscalerOutputImage.GetImage() && !CopyNativeOutput(command))
			VANS_LOG_ERROR("[Upscaler] Native output copy failed");
	}

	bool VansVKDevice::CopyNativeOutput(VansVKCommandBuffer& commandBuffer)
	{
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr)
			return false;

		VansVKImage& source = renderPassManager->GetColor();
		VansVKImage& output = m_UpscalerOutputImage;
		const VkImageLayout sourceLayout = source.GetImageLayout();
		const VkImageLayout outputLayout = output.GetImageLayout();
		const VkExtent3D sourceExtent = source.GetImageDimension();
		const VkExtent3D outputExtent = output.GetImageDimension();
		if (sourceExtent.width == 0 || sourceExtent.height == 0 ||
			outputExtent.width == 0 || outputExtent.height == 0)
		{
			return false;
		}

		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			commandBuffer,
			source,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
			VK_ACCESS_TRANSFER_READ_BIT,
			sourceLayout,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			commandBuffer,
			output,
			outputLayout == VK_IMAGE_LAYOUT_UNDEFINED
				? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
				: VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			outputLayout == VK_IMAGE_LAYOUT_UNDEFINED
				? 0u
				: VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, // the full output is overwritten, including after an unsubmitted suffix
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

		VkImageBlit region{};
		region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		region.srcOffsets[1] = {
			static_cast<std::int32_t>(sourceExtent.width),
			static_cast<std::int32_t>(sourceExtent.height),
			1 };
		region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		region.dstOffsets[1] = {
			static_cast<std::int32_t>(outputExtent.width),
			static_cast<std::int32_t>(outputExtent.height),
			1 };
		commandBuffer.BlitImageRegions(
			source.GetImage(),
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			output.GetImage(),
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			{ region },
			VK_FILTER_LINEAR);

		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			commandBuffer,
			source,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_TRANSFER_READ_BIT,
			VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			sourceLayout);
		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			commandBuffer,
			output,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		return true;
	}

	void VansVKDevice::RecordFSRMasks(VansVKCommandBuffer& commandBuffer, VansFSRFrameInput& input)
	{
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr)
			return;

        const auto slot = GetFrameResourceSlot();
        auto& opaqueReactive = renderPassManager->GetOpaqueTemporalReactive(GetCurrentGBufferTargetSlot());
		VansVKImage& opaqueOnly = renderPassManager->GetRawOpaqueSceneColor(slot);
		VansVKImage& sceneColor = renderPassManager->GetColor();
		VansVKImage& reactive = m_FSRController.GetReactiveMaskImage();
		VansVKImage& transparency = m_FSRController.GetTransparencyAndCompositionImage();

		auto& generated = m_FSRController.GetAutoReactiveImage();
		constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
		constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
		using Sync = VansRenderGraphVulkanSyncRecorder;
		Sync::RecordImageTransition(commandBuffer, generated, transfer | compute, compute,
			VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
		const bool reactiveGenerated = m_FSRController.GenerateReactiveMask(
			commandBuffer.GetVKCommandBuffer(),
			opaqueOnly.GetImage(),
			opaqueOnly.GetImageCreateInfo(),
			sceneColor.GetImage(),
			sceneColor.GetImageCreateInfo());
		CurrentFrameContext().fsrReactiveMaskWritten = reactiveGenerated;

		const VkExtent2D extent{m_RenderWidth, m_RenderHeight};
		if (reactiveGenerated)
		{
			Sync::RecordImageTransition(commandBuffer, generated, compute, transfer,
				VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		}
		// Convert to the existing R8 contract once per destination. The full extent is overwritten.
		const auto writeMask = [&](VansVKImage& target)
		{
			Sync::RecordImageTransition(commandBuffer, target, compute | transfer, transfer,
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			if (reactiveGenerated)
			{
				VkImageBlit region{};
				region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.srcOffsets[1] = region.dstOffsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
				commandBuffer.BlitImageRegions(generated, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, {region}, VK_FILTER_NEAREST);
			}
			else
			{
				// Never expose a stale mask if auto-reactive generation fails.
				VkClearColorValue zeroMask{};
				commandBuffer.ClearColorImage(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, zeroMask);
			}
			Sync::RecordImageTransition(commandBuffer, target, transfer, compute, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
		};

		if (reactiveGenerated)
			writeMask(reactive);
		if (reactiveGenerated && m_TemporalSurface.Published())
		{
			m_FSRCompositionMasks.RecordTransparent(commandBuffer, slot, extent,
				{reactive, transparency, m_TemporalSurface.Images(slot).coverage, opaqueReactive});
			CurrentFrameContext().fsrCompositionWrite = VansFSRCompositionWrite::Compute;
		}
		else
		{
			// The opaque/full-color delta is also a conservative approximation for
			// transparency-and-composition pixels until individual material passes
			// write a more selective mask.
			writeMask(transparency);
			CurrentFrameContext().fsrCompositionWrite = VansFSRCompositionWrite::Transfer;
			if (reactiveGenerated)
				m_FSRCompositionMasks.RecordOpaqueReactive(commandBuffer, slot, extent, reactive, opaqueReactive);
		}
		auto& selected = reactiveGenerated ? reactive : opaqueReactive;
		input.reactive = selected.GetImage();
		input.reactiveCreateInfo = selected.GetImageCreateInfo();
		input.transparencyAndComposition = transparency.GetImage();
		input.transparencyAndCompositionCreateInfo = transparency.GetImageCreateInfo();
	}

	void VansVKDevice::RestoreFSRDepthLayout(VansVKCommandBuffer& commandBuffer)
	{
        // The public R32 color image has no depth/stencil aspect to restore.
        if (m_TemporalSurface.Published()) return;
		auto* passes = VansRenderPassManager::GetInstance();
		if (passes == nullptr)
			return;

		// FidelityFX returns COMPUTE_READ depth to shader-read layout. Its depth
		// view excludes stencil, which retained the depth/stencil read layout.
		VansVKImage& depth = passes->GetDepth(GetCurrentGBufferTargetSlot());
		VkImageMemoryBarrier depthBarrier{};
		depthBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		depthBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		depthBarrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
			VK_ACCESS_SHADER_READ_BIT;
		depthBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		depthBarrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		depthBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		depthBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		depthBarrier.image = depth.GetImage();
		depthBarrier.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0,
			VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
		commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, {}, {}, { depthBarrier });
		depth.SetTrackedImageLayout(VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
	}

	void VansVKDevice::ReleaseFrameGenerationAtIdle()
	{
		if (!m_StartupResources.dlssFrameGeneration || !HasWindowPresentation()) return;
		VansStreamlineRuntime::Get().ReleaseFrameGeneration();
		if (m_FrameGenerationHudless.GetImage())
			m_FrameGenerationHudless.DestroyVulkanImage(m_VansVKLogicDevice);
		if (m_FrameGenerationEncoded.GetImage())
			m_FrameGenerationEncoded.DestroyVulkanImage(m_VansVKLogicDevice);
	}

	void VansVKDevice::BlitDisplayColor(VansVKImage& display, VkImage target)
	{
		const auto extent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
		const auto format = m_VansVKSurface.m_VansVKSwapChainImageFormat;
		const bool encode = format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_B8G8R8A8_UNORM;
		auto& command = CurrentGraphicsCommandBuffer();
		auto& encoded = m_FrameGenerationEncoded;
		using Sync = VansRenderGraphVulkanSyncRecorder;
		constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
		if (encode)
		{
			if (!encoded.GetImage())
			{
				const auto srgb = format == VK_FORMAT_R8G8B8A8_UNORM ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_B8G8R8A8_SRGB;
				if (!encoded.CreateVulkanImage(m_VansVKLogicDevice, { extent.width, extent.height, 1 },
					srgb, 1, 1, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT))
					throw std::runtime_error("Cannot allocate sRGB presentation image");
				encoded.SetAllocationDiagnosticName("RenderTarget/Presentation/DLSSG/Encoded");
			}
			Sync::RecordImageTransition(command, encoded, transfer, transfer,
				encoded.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ? 0u : VK_ACCESS_TRANSFER_READ_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT, encoded.GetImageLayout(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		}
		const auto source = display.GetImageDimension();
		VkImageBlit region{};
		region.srcSubresource = region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		region.srcOffsets[1] = { int32_t(source.width), int32_t(source.height), 1 };
		region.dstOffsets[1] = { int32_t(extent.width), int32_t(extent.height), 1 };
		command.BlitImageRegions(display.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			encode ? encoded.GetImage() : target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { region }, VK_FILTER_LINEAR);
		if (encode)
		{
			Sync::RecordImageTransition(command, encoded, transfer, transfer, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			VkImageCopy copy{};
			copy.srcSubresource = copy.dstSubresource = region.dstSubresource;
			copy.extent = { extent.width, extent.height, 1 };
			vkCmdCopyImage(command.GetVKCommandBuffer(), encoded.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		}
	}

	// Use the same filter, format, color transfer and extent as the final blit.
	// Runtime UI draws into the source image immediately after this copy.
	void VansVKDevice::RecordHudlessColor(VansVKImage& display)
	{
		auto& hudless = m_FrameGenerationHudless;
		const auto extent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
		if (!hudless.GetImage())
		{
			if (!hudless.CreateVulkanImage(m_VansVKLogicDevice, { extent.width, extent.height, 1 },
				m_VansVKSurface.m_VansVKSwapChainImageFormat, 1, 1, VK_IMAGE_TYPE_2D,
				VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
				VK_SAMPLE_COUNT_1_BIT))
			{
				VANS_LOG_WARN("[DLSS-G] Cannot allocate HUD-less image");
				return;
			}
			hudless.SetAllocationDiagnosticName("RenderTarget/Presentation/DLSSG/Hudless");
		}
		auto& command = CurrentGraphicsCommandBuffer();
		VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "DLSS-G HUD-less Blit");
		using Sync = VansRenderGraphVulkanSyncRecorder;
		constexpr auto color = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
		Sync::RecordImageTransition(command, display, color, transfer, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
			VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		Sync::RecordImageTransition(command, hudless, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, transfer,
			hudless.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED ? 0u : VK_ACCESS_MEMORY_READ_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT, hudless.GetImageLayout(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		BlitDisplayColor(display, hudless.GetImage());
		Sync::RecordImageTransition(command, display, transfer, color, VK_ACCESS_TRANSFER_READ_BIT,
			VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		Sync::RecordImageTransition(command, hudless, transfer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		VansStreamlineRuntime::Get().TagHudlessColor({ hudless.GetImage(), hudless.GetImageView(),
			hudless.GetImageCreateInfo(), hudless.GetImageLayout() }, command.GetVKCommandBuffer());
	}

	void VansVKDevice::RecordFinalDisplayToSwapchain()
	{
		VansVKCommandBuffer& frameGraphicsCommandBuffer = CurrentGraphicsCommandBuffer();
		VANS_GPU_SCOPE(frameGraphicsCommandBuffer.GetVKCommandBuffer(), "Final Display Blit");
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		VansVKImage& finalDisplay = renderPassManager->GetFinalDisplayColor();
		const VkImageLayout previousLayout = finalDisplay.GetImageLayout();

		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			frameGraphicsCommandBuffer,
			finalDisplay,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
			VK_ACCESS_TRANSFER_READ_BIT,
			previousLayout,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

		m_VansVKSurface.RecordSwapChainImageBarrier(
			frameGraphicsCommandBuffer,
			// 首次传输布局转换必须衔接 acquire 信号量的等待阶段。
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			{
				m_VansVKSurface.GetSwapChainImage(m_SwapChainImageIndex),
				VK_ACCESS_NONE,
				VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED,
				VK_IMAGE_ASPECT_COLOR_BIT
			});

		BlitDisplayColor(finalDisplay, m_VansVKSurface.GetSwapChainImage(m_SwapChainImageIndex));

		m_VansVKSurface.RecordSwapChainImageBarrier(
			frameGraphicsCommandBuffer,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
			{
				m_VansVKSurface.GetSwapChainImage(m_SwapChainImageIndex),
				VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_NONE,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED,
				VK_IMAGE_ASPECT_COLOR_BIT
			});

		VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
			frameGraphicsCommandBuffer,
			finalDisplay,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_ACCESS_TRANSFER_READ_BIT,
			VK_ACCESS_SHADER_READ_BIT,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	void VansVKDevice::RecordDisplayPostProcess(VansVKCommandBuffer& commandBuffer)
	{
		VANS_GPU_SCOPE(commandBuffer.GetVKCommandBuffer(), "Display PostProcess");
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr || m_Scene == nullptr)
			return;

		const auto& postProcess = m_CurrentRenderSceneSnapshot.postProcess;
		if (postProcess.prepared)
			m_PostProcessParams[GetFrameResourceSlot()].SetBufferData(&postProcess.params, 0, sizeof(postProcess.params));

		VansVKImage& upscalerOutput = *renderPassManager->GetDisplayPostProcessInput();
		const VkImageLayout outputLayout = upscalerOutput.GetImageLayout();
		if (outputLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
				commandBuffer,
				upscalerOutput,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT,
				outputLayout,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}

		        auto* surface=m_TemporalSurface.Published()?&m_TemporalSurface.Images(GetFrameResourceSlot()):nullptr;
        auto& depth=surface?surface->depth:renderPassManager->GetDepth(GetCurrentGBufferTargetSlot());
        auto& motion=surface?surface->motion:renderPassManager->GetMotionVector(GetCurrentGBufferTargetSlot());
        const auto synchronize=[&](VansVKImage& image,VkImageLayout layout)
        {
            VansRenderGraphVulkanSyncRecorder::RecordImageTransition(commandBuffer,image,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,image.GetImageLayout(),layout);
        };
        synchronize(depth,surface?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        synchronize(motion,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        synchronize(renderPassManager->GetNormal(GetCurrentGBufferTargetSlot()),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        renderPassManager->BeginRenderPass(
			renderPassManager->m_VansDisplayPostProcessPass,
			commandBuffer,
			m_globalRenderStateData,
			0);
		m_Scene->DrawPostProcessNodes();
		renderPassManager->EndRenderPass(commandBuffer, m_globalRenderStateData);
		renderPassManager->GetFinalDisplayColor().SetTrackedImageLayout(
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	}

	VansVKImage& VansVKDevice::GetFinalDisplayImage()
	{
		return VansRenderPassManager::GetInstance()->GetFinalDisplayColor();
	}

	bool VansVKDevice::InitializeFSR()
	{
		const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
		if (!EnsureUpscalerOutputImage(outputExtent))
			return false;
		m_FSREnabled = m_FSRController.InitializeContext(
			m_VansVKLogicDevice,
			m_VansVKPhysicalDevice,
			m_RenderWidth,
			m_RenderHeight,
			outputExtent.width,
			outputExtent.height,
			m_UpscalerOutputImage,
			m_ConfiguredFramesInFlight);
        if (m_FSREnabled)
            m_FSRCompositionMasks.BindPrograms();
        else
            VANS_LOG_ERROR("[FSR] Failed to initialize upscaling context; using native HDR display fallback");
		m_UpscalerManager.GetHistory().RequestReset(VansUpscalerResetReason::ContextRecreated);
		return m_FSREnabled;
	}

	bool VansVKDevice::InitializeDLSS()
	{
		const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
		if (!EnsureUpscalerOutputImage(outputExtent))
			return false;
		m_DLSSEnabled = m_DLSSController.InitializeContext(
			m_UpscalerManager.GetEffectiveConfig().quality,
			outputExtent.width,
			outputExtent.height,
			true);
		if (!m_DLSSEnabled)
			VANS_LOG_ERROR("[DLSS] Failed to initialize context");
		m_UpscalerManager.GetHistory().RequestReset(
			VansUpscalerResetReason::ContextRecreated);
		return m_DLSSEnabled;
	}

	// With spatial scaling, the existing display pass samples the small HDR image
	// in normalized UVs. Only the display target and scene UI need output pixels.
	VkExtent2D VansVKDevice::DisplayInputExtent(VkExtent2D output) const
	{
		const auto cap = m_StartupResources.maxSceneHeight;
		if (!cap || output.height <= cap || m_UpscalerManager.GetEffectiveConfig().backend != VansUpscalerBackend::Off)
			return output;
		return {std::max(1u, (output.width * cap + output.height / 2) / output.height), cap};
	}

	bool VansVKDevice::MatchesDisplayInput(VkExtent2D output)
	{
		const bool native = m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::Off;
		return output.width == m_UpscalerOutputExtent.width && output.height == m_UpscalerOutputExtent.height &&
			(m_UpscalerOutputImage.GetImage() == VK_NULL_HANDLE) == native;
	}

	bool VansVKDevice::EnsureUpscalerOutputImage(const VkExtent2D& outputExtent)
	{
		if (MatchesDisplayInput(outputExtent))
			return true;

		VansVKImage replacement{};
		if (!CreateUpscalerOutputImage(replacement, outputExtent))
			return false;
		CleanupUpscalerOutputImage();
		m_UpscalerOutputImage = std::move(replacement);
		m_UpscalerOutputExtent = outputExtent;
		return true;
	}

	bool VansVKDevice::CreateUpscalerOutputImage(VansVKImage& image, const VkExtent2D& outputExtent)
	{
		if (outputExtent.width == 0 || outputExtent.height == 0)
			return false;
		if (m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::Off) return true;
		if (!image.CreateVulkanImage(
			m_VansVKLogicDevice,
			{outputExtent.width, outputExtent.height, 1},
			VK_FORMAT_R16G16B16A16_SFLOAT,
			1, 1, VK_IMAGE_TYPE_2D,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			VK_SAMPLE_COUNT_1_BIT, false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
		{
			if (image.HasResources()) image.DestroyVulkanImage(m_VansVKLogicDevice);
			VANS_LOG_ERROR("[Upscaler] Failed to create stable output image "
				<< outputExtent.width << "x" << outputExtent.height);
			return false;
		}

		// Establish GENERAL before the first descriptor publication.
		VansVKCommandBuffer& command = GetImmediateGraphicsCommandBuffer();
		if (command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			image.SetImageMemoryBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				{image.GetImage(), VK_ACCESS_NONE,
				 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
				 image.GetImageLayout(), VK_IMAGE_LAYOUT_GENERAL,
				 VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, VK_IMAGE_ASPECT_COLOR_BIT});
			if (command.EndCommandBufferRecord() &&
				VansVKCommandBuffer::SubmitCommands(GetGraphicsQueue(), m_VansVKLogicDevice,
					{command.GetVKCommandBuffer()}, {}, {}, command.m_CommandBufferFinishSubmitFence, true) &&
				command.ResetCommandBuffer(false))
				return true;
		}
		image.DestroyVulkanImage(m_VansVKLogicDevice);
		VANS_LOG_ERROR("[Upscaler] Failed to establish GENERAL layout for output image");
		return false;
	}

	void VansVKDevice::CleanupUpscalerOutputImage()
	{
		if (m_UpscalerOutputImage.GetImage() != VK_NULL_HANDLE &&
			m_VansVKLogicDevice != VK_NULL_HANDLE)
		{
			m_UpscalerOutputImage.DestroyVulkanImage(m_VansVKLogicDevice);
		}
		m_UpscalerOutputExtent = { 0, 0 };
	}

	void VansVKDevice::CleanupFSR()
	{
		m_FSRController.Cleanup();
		m_FSREnabled = false;
	}

	void VansVKDevice::CleanupDLSS()
	{
		m_DLSSController.Cleanup();
		m_DLSSEnabled = false;
	}

	void VansVKDevice::CleanupUpscalerResources()
	{
        m_OpaqueTemporalHints.ReleaseAtIdle();
        m_FSRCompositionMasks.ReleaseAtIdle();
		// This method is intentionally idempotent: AfterRendering owns the normal
		// render-thread teardown, while VulkanDestroy retains a partial-startup
		// fallback before the device is destroyed.
		CleanupFSR();
		CleanupDLSS();
		CleanupUpscalerOutputImage();
	}

	bool VansVKDevice::GetTemporalUpscaleJitterOffset(
		uint32_t frameIndex,
		float& outPixelX,
		float& outPixelY)
	{
		outPixelX = 0.0f;
		outPixelY = 0.0f;
		const VansUpscalerBackend backend =
			m_UpscalerManager.GetEffectiveConfig().backend;
		if (backend == VansUpscalerBackend::DLSS && m_DLSSEnabled)
		{
			const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
			const std::int32_t phaseCount =
				VansTemporalJitterSequence::CalculatePhaseCount(
					m_RenderWidth, outputExtent.width);
			return VansTemporalJitterSequence::Sample(
				frameIndex, phaseCount, outPixelX, outPixelY);
		}
		if (backend != VansUpscalerBackend::FSR || !m_FSREnabled)
			return false;
		int32_t phaseCount = m_FSRController.GetJitterPhaseCount();
		if (phaseCount <= 0) return false;
		return m_FSRController.GetJitterOffset(
			static_cast<int32_t>(frameIndex % static_cast<uint32_t>(phaseCount)),
			outPixelX, outPixelY);
	}

	VkExtent2D VansVKDevice::CalculateUpscalerOutputExtent() const
	{
		if (m_RequestedUpscalerOutputExtent.width > 0 &&
			m_RequestedUpscalerOutputExtent.height > 0)
		{
			return m_RequestedUpscalerOutputExtent;
		}
		const VkExtent2D surfaceExtent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
		if (surfaceExtent.width > 0 && surfaceExtent.height > 0)
			return surfaceExtent;
		return { std::max(m_RenderWidth, 1u), std::max(m_RenderHeight, 1u) };
	}

	VkExtent2D VansVKDevice::CalculateUpscalerRenderExtent() const
	{
		const VkExtent2D output = CalculateUpscalerOutputExtent();
		const VansUpscalerConfig& effective = m_UpscalerManager.GetEffectiveConfig();
		if (effective.backend == VansUpscalerBackend::Off) return DisplayInputExtent(output);
		VansExtent2D recommendation;
		if (effective.backend == VansUpscalerBackend::DLSS)
		{
			m_DLSSController.QueryRecommendedRenderExtent(
				effective.quality,
				output.width,
				output.height,
				recommendation);
		}
		const VansUpscaleResolution resolved = VansUpscaleResolutionPolicy::Resolve(
			effective,
			{ output.width, output.height },
			recommendation);
		if (!resolved.valid)
			return output;
		return { resolved.renderExtent.width, resolved.renderExtent.height };
	}

	void VansVKDevice::RecreateSceneResolutionResources(const VkExtent2D& renderExtent)
	{
		if (renderExtent.width == 0 || renderExtent.height == 0)
		{
			VANS_LOG_ERROR("[Upscaler] Refusing scene-resolution resource rebuild with invalid extent "
				<< renderExtent.width << "x" << renderExtent.height);
			return;
		}
		if (renderExtent.width == m_RenderWidth && renderExtent.height == m_RenderHeight)
			return;
        m_PathTracer.reset();
        m_EffectiveRenderMode.store(VansRenderMode::Raster, std::memory_order_release);
        m_PathTracingSampleCounts.store(0, std::memory_order_release);
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		if (renderPassManager == nullptr || m_Scene == nullptr ||
			m_Scene->GetMaterialManager() == nullptr)
		{
			return;
		}

		DestroyParallelCommandRecording();
		m_Hair.ReleaseTargetsAtIdle();
		m_TransmissionGlass.ReleaseAtIdle();
		m_GTAO.ReleaseAtIdle();
		m_GIReceiverVisibility.Destroy(m_VansVKLogicDevice);
		m_SSGI.Destroy(m_VansVKLogicDevice);
		m_SSR.ReleaseAtIdle();
		m_ScreenSpaceShadow.ReleaseAtIdle(m_VansVKLogicDevice);
		m_HZB.ReleaseAtIdle();
		m_TileLightLists.ReleaseAtIdle(m_VansVKLogicDevice);
		ReleasePostProcessRenderDataAtIdle();
        m_TemporalSurface.ReleaseTargetsAtIdle(m_VansVKLogicDevice);
		renderPassManager->DestroySceneResolutionRenderPasses();
		m_RenderWidth = renderExtent.width;
		m_RenderHeight = renderExtent.height;
		renderPassManager->SetupVansDeferredRenderPass(
			m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue,
			renderExtent, m_ConfiguredFramesInFlight, m_StartupResources.features);
		renderPassManager->SetupVansSkyMotionVectorRenderPass(m_VansVKLogicDevice, renderExtent);
		renderPassManager->SetupHairPasses(m_VansVKLogicDevice, m_VansVKPhysicalDevice, renderExtent, m_ConfiguredFramesInFlight);
		renderPassManager->SetupVansDecalRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue, renderExtent, m_ConfiguredFramesInFlight);
		renderPassManager->SetupVansWaterGBufferPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer,
            m_VansVKGraphicsQueue, renderExtent);
		PrepareResolutionDependentRenderingData(*renderPassManager);
		if (!m_Scene->ReinitializeEnvironmentRendering(*this))
			throw std::runtime_error("Failed to rebuild view-dependent environment resources");
		if (auto* waterSystem = m_Scene->GetWaterSystem())
		{
			waterSystem->ReinitializeResolutionResources(
				renderExtent.width,
				renderExtent.height,
				renderPassManager,
				m_Scene->GetGlobalDescriptorSetLayout(),
				m_Scene->GetGlobalDescriptorSet(),
				GetSceneDepthPyramid());
		}
		ConfigureHairLightingAtIdle(*renderPassManager);
		m_Hair.PrepareCompositeAtIdle(*renderPassManager);
		ConfigureTransmissionGlassAtIdle(*renderPassManager);
		ResetFeatureDescriptorSets();
		m_Scene->MarkRenderNodeDescriptorSetsDirty();
		m_UpscalerManager.GetHistory().RequestReset(
			VansUpscalerResetReason::RenderSizeChange);
	}

	float VansVKDevice::GetTemporalUpscaleMipBias() const
	{
		if (!m_StartupResources.automaticMipBias) return 0.0f;
		const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
		return VansUpscaleResolutionPolicy::ComputeMipBias(
			{ m_RenderWidth, m_RenderHeight },
			{ outputExtent.width, outputExtent.height });
	}

	VansUpscalerSelectionChange VansVKDevice::RequestUpscalerConfig(
		const VansUpscalerConfig& requestedConfig, const VansRenderOutputConfig& output,
		const VansRenderRuntimeConfig* project)
	{
		VansUpscalerSelectionChange rejected;
		if (!m_StartupResources.features.temporalUpscaling && requestedConfig.backend != VansUpscalerBackend::Off)
		{
			rejected.error = "Temporal upscaling is not available in this target";
			return rejected;
		}
		const auto limit = m_DeviceProperties.limits.maxImageDimension2D;
		if (!VansUpscaleResolutionPolicy::ValidateOutputExtent({output.width, output.height}, true, 0, rejected.error))
			return rejected;

		// A window-sized request must derive from the host, even when the previous
		// project published an explicit extent.
		const auto surface = m_VansVKSurface.m_VansVKSwapChainImageExtent;
		VansExtent2D extent{output.width, output.height};
		if (output.UsesWindowExtent())
			extent = surface.width && surface.height ? VansExtent2D{surface.width, surface.height}
				: VansExtent2D{m_RenderWidth, m_RenderHeight};
		if (m_PresentFinalDisplayToSwapchain)
		{
			const auto heap = VansVKMemoryAllocator::Get().QueryLargestDeviceLocalHeap();
			auto reserve = VansVKMemoryAllocator::StreamingHeapReserveBytes;
			if (project && project->transparency.enabled && !m_UpscalerOutputExtent.width)
				reserve += VkDeviceSize(project->transparency.captureBudgetMiB) << 20;
			const auto requested = extent;
			extent = VansUpscaleResolutionPolicy::FitRuntimeOutput(requested, limit, heap.budget, heap.usage,
				reserve, m_UpscalerOutputExtent.width ? VansExtent2D{m_RenderWidth, m_RenderHeight} : VansExtent2D{});
			VANS_LOG("[Upscaler] requested=" << requested.width << "x" << requested.height
				<< " output=" << extent.width << "x" << extent.height << " limit=" << limit
				<< " budget=" << heap.budget << " usage=" << heap.usage << " reserve=" << reserve
				<< " driverBudget=" << m_MemoryBudgetEnabled);
			if (!extent.IsValid())
			{
				rejected.error = "Device limits or available graphics memory cannot fit the minimum output";
				return rejected;
			}
		}
		else if (!VansUpscaleResolutionPolicy::ValidateOutputExtent(extent, false, limit, rejected.error))
			return rejected;
		const VkExtent2D actualExtent{extent.width, extent.height};

		VansUpscalerCapabilitySet capabilities;
		capabilities.off = GetUpscalerCapabilities(VansUpscalerBackend::Off);
		if (requestedConfig.backend != VansUpscalerBackend::Off)
			capabilities.fsr = GetUpscalerCapabilities(VansUpscalerBackend::FSR);
		if (requestedConfig.backend == VansUpscalerBackend::DLSS)
			capabilities.dlss = GetUpscalerCapabilities(VansUpscalerBackend::DLSS);
		if (!project && !m_PresentFinalDisplayToSwapchain && requestedConfig.backend == VansUpscalerBackend::FSR &&
			(!capabilities.fsr.deviceSupported || !capabilities.fsr.Supports(requestedConfig.quality)))
		{
			rejected.error = capabilities.fsr.unavailableReason.empty()
				? "Selected FSR configuration is unavailable" : capabilities.fsr.unavailableReason;
			return rejected;
		}
		const VansUpscalerSelectionChange change =
			m_UpscalerManager.RequestConfig(requestedConfig, capabilities);
		if (!change.accepted)
		{
			VANS_LOG_ERROR("[Upscaler] Rejected configuration: " << change.error);
			return change;
		}

		const VkExtent2D previousExtent = CalculateUpscalerOutputExtent();
		const bool extentChanged = previousExtent.width != actualExtent.width || previousExtent.height != actualExtent.height;
		const VansUpscalerConfig& effective = m_UpscalerManager.GetEffectiveConfig();
		const bool sharpnessChanged =
			std::abs(m_FSRController.GetSharpness() - effective.fsrSharpness) > 0.0001f;

		m_RequestedUpscalerOutputExtent = actualExtent;
		m_FSRController.SetSharpness(effective.fsrSharpness);
		m_FSRController.SetDebugViewEnabled(effective.fsrDebugView);
		m_UpscalerConfigDirty =
			m_UpscalerConfigDirty || change.RequiresContextRebuild() || extentChanged;
		const auto render = CalculateUpscalerRenderExtent();
		const auto& transparency = project ? project->transparency : m_TransparencyConfig;
		const auto slots = project ? project->commandRecording.framesInFlight : GetEffectiveFramesInFlight();
		if (!ValidateTransparencySceneBudget(transparency, render.width, render.height, slots, rejected.error))
			return rejected;

		if (sharpnessChanged)
			VANS_LOG("[FSR] RCAS sharpness=" << effective.fsrSharpness);
		return change;
	}

	VansVKDevice::UpscalerRequestState VansVKDevice::CaptureUpscalerRequestState() const
	{
		return {m_UpscalerManager, m_RequestedUpscalerOutputExtent, m_UpscalerConfigDirty,
			m_FSRController.GetSharpness(), m_FSRController.IsDebugViewEnabled()};
	}

	void VansVKDevice::RestoreUpscalerRequestState(UpscalerRequestState state)
	{
		m_UpscalerManager = std::move(state.manager);
		m_RequestedUpscalerOutputExtent = state.extent;
		m_UpscalerConfigDirty = state.dirty;
		m_FSRController.SetSharpness(state.sharpness);
		m_FSRController.SetDebugViewEnabled(state.debugView);
	}

	bool VansVKDevice::StageRenderRuntimeConfig(const VansRenderRuntimeConfig& config,
		VansVKImage* preparedOutput, std::string& error)
	{
        if (!config.startupResources.sparseVolume.Valid())
        { error = "Invalid sparse volume settings"; return false; }
        if (!config.startupResources.smokeShadows.Valid())
        { error = "Invalid smoke shadow settings"; return false; }
        if (!ValidatePathTracingConfig(config.pathTracing, error)) return false;
        if (config.startupResources.rayTracing != m_StartupResources.rayTracing && m_Scene && m_Scene->IsSceneReady())
        { error = "Unload scene resources before changing the project ray tracing setting"; return false; }
        if (config.pathTracing.mode != VansRenderMode::Raster)
        {
            if (!config.startupResources.rayTracing)
            { error = "Path tracing requires ray tracing in the project render settings"; return false; }
            if (!GetPathTracingCapabilities().hardwareSupported)
            { error = GetPathTracingCapabilities().reason; return false; }
            if (config.pathTracing.RequestsRR() && config.upscaler.backend != VansUpscalerBackend::DLSS)
            { error = "Ray reconstruction requires DLSS"; return false; }
            if (config.upscaler.backend != VansUpscalerBackend::Off &&
                !(config.pathTracing.mode == VansRenderMode::PathTracing && config.upscaler.backend == VansUpscalerBackend::DLSS))
            { error = "Only realtime path tracing supports DLSS. Otherwise use native resolution"; return false; }
        }
		if (!ValidateTransparencyConfig(config.transparency, error))
			return false;
		const auto selection = RequestUpscalerConfig(config.upscaler, config.output, &config);
		if (!selection.accepted)
		{
			error = selection.error;
			return false;
		}
		if (preparedOutput && !PreparePendingUpscalerConfig(*preparedOutput, error))
			return false;
		if ((config.transparency.enabled != m_TransparencyConfig.enabled ||
			config.transparency.captureBudgetMiB != m_TransparencyConfig.captureBudgetMiB) &&
			m_TransparencyCapture.GetLayout() && m_TransparencyCapture.GetLayout()->workspaceBytes &&
			!RetireSubmittedFrame())
		{
			error = "Cannot retire transparency resources before applying render settings";
			return false;
		}
		const auto& frames = config.commandRecording;
		if (!ApplyCommandRecordingSettings(frames.parallelEnabled, frames.framesInFlight, frames.asyncComputeEnabled))
		{
			error = "Command-recording frame resources could not be applied";
			return false;
		}
		m_AtmosphereQualityConfig = config.atmosphere;
		m_NearMediaQualityConfig = config.nearMedia;
		m_CloudShadowQualityConfig = config.cloudShadow;
		if (!config.transparency.enabled)
		{
			DestroyTransparencyResources();
			m_FSRCompositionMasks.ReleaseTransparentDescriptorsAtIdle();
		}
		m_TransparencyConfig = config.transparency;
        StorePathTracingConfig(config.pathTracing);
        RefreshAsyncComputeState();
		return true;
	}

	bool VansVKDevice::ConfigureRenderSettingsForStartup(const VansRenderRuntimeConfig& config, std::string& error)
	{
		if (m_UpscalerOutputExtent.width != 0)
		{
			error = "A running renderer must apply settings at a maintenance safe point";
			return false;
		}
		auto previous = CaptureUpscalerRequestState();
		if (!config.startupResources.Valid() || config.startupResources.rayTracing != m_StartupResources.rayTracing)
		{
			error = "Invalid startup resource settings";
			return false;
		}
		if (StageRenderRuntimeConfig(config, nullptr, error))
			return true;
		RestoreUpscalerRequestState(std::move(previous));
		return false;
	}

	bool VansVKDevice::RecoverFailedFSRAtSafePoint(std::string& error)
	{
		if (!m_FSRController.HasContextDestructionFailure() ||
			m_UpscalerManager.GetEffectiveConfig().backend != VansUpscalerBackend::FSR)
			return true;
		DeactivateFailedFSRContext();
		return ProcessPendingUpscalerConfig(error);
	}

    bool VansVKDevice::ApplyPathTracingConfigAtIdle(const VansPathTracingConfig& config, std::string& error,
            const VansRenderSceneFrameSnapshot* prepared)
    {
        if (!ValidatePathTracingConfig(config, error)) return false;
        if (config.mode == VansRenderMode::Raster && !m_PathTracer)
        {
            StorePathTracingConfig(config);
            return true;
        }
        if (config.mode != VansRenderMode::Raster)
        {
            const auto capability = GetPathTracingCapabilities();
            if (!capability.rendererAvailable) { error = capability.reason; return false; }
            if (config.RequestsNRC() && capability.nrcUnavailable && !m_StartupResources.prepareNRC)
            { error = capability.nrcUnavailable; return false; }
            const auto backend = m_UpscalerManager.GetEffectiveConfig().backend;
            const bool reconstruct = config.mode == VansRenderMode::PathTracing &&
                backend == VansUpscalerBackend::DLSS && m_DLSSEnabled;
            if (config.RequestsRR() && (!reconstruct || !VansStreamlineRuntime::Get().IsRRAvailable()))
            { error = "Ray reconstruction requires DLSS and a supported RR runtime"; return false; }
            if (backend != VansUpscalerBackend::Off && !reconstruct)
            { error = "Path tracing requires native resolution or active realtime DLSS"; return false; }
            const auto output = CalculateUpscalerOutputExtent();
            if (!reconstruct && (output.width != m_RenderWidth || output.height != m_RenderHeight))
            { error = "Path tracing requires the full output extent without a scene-resolution cap"; return false; }
        }
        if (!WaitForDevice()) { error = "Could not retire work before changing the path tracer"; return false; }
        const bool wasTracing = bool(m_PathTracer);
        if (config.mode == VansRenderMode::Raster) m_PathTracer.reset();
        else
        {
            if (!m_Scene) { error = "Path tracing requires a scene"; return false; }
            if (!VansPathTracer::ConfigureAtIdle(m_PathTracer, *this, *m_Scene, config, error,
                m_StartupResources.debugPreviews, prepared)) return false;
            if (SupportsSHaRC()) m_SharcUnavailable.store(m_PathTracer->SHaRCFailure());
            if (const auto* failure = m_PathTracer->NRCFailure()) m_NrcUnavailable.store(failure);
        }
        // Switching integrators invalidates previous-frame lighting and reprojection.
        // Let normal camera preparation reset every temporal consumer together.
        if (wasTracing != bool(m_PathTracer)) m_AcceptedCameraIdentity = 0;
        StorePathTracingConfig(config);
        m_EffectiveRenderMode.store(config.mode, std::memory_order_release);
        m_PathTracingSampleCounts.store(0, std::memory_order_release);
        RefreshAsyncComputeState();
        error.clear(); return true;
    }

	VansRenderSettingsResult VansVKDevice::ApplyRenderSettingsAtSafePoint(const VansRenderSettingsChange& change)
	{
		const auto result = [&](bool accepted, std::string error = {}) {
			return VansRenderSettingsResult{accepted, m_UpscalerManager.GetEffectiveConfig(),
				m_UpscalerManager.GetFallbackReason(), m_UpscalerManager.GetFallbackMessage(),
				{m_RenderWidth, m_RenderHeight},
				{m_UpscalerOutputExtent.width, m_UpscalerOutputExtent.height}, std::move(error)};
		};
		if (HasDeviceLost())
			return result(false, "The render device was lost");
		if (std::holds_alternative<VansRefreshPipelineCachePath>(change))
		{
			m_PipelineCacheService.RefreshPersistencePath();
			return result(true);
		}
		std::string error;
        if (const auto* tracing = std::get_if<VansPathTracingConfig>(&change))
        {
            const bool applied = ApplyPathTracingConfigAtIdle(*tracing, error);
            return result(applied, std::move(error));
        }
        if (const auto* volume = std::get_if<VansSparseVolumeQuality>(&change))
        {
            if (!volume->Valid()) return result(false, "Invalid sparse volume settings");
            m_StartupResources.sparseVolume = *volume;
            return result(true);
        }
		if (const auto* transparency = std::get_if<VansTransparencyConfig>(&change))
		{
			const bool applied = ApplyTransparencyConfigAtSafePoint(*transparency, error);
			return result(applied, std::move(error));
		}
		if (const auto* frames = std::get_if<VansCommandRecordingConfig>(&change))
		{
			const bool applied = ApplyCommandRecordingSettings(
				frames->parallelEnabled, frames->framesInFlight, frames->asyncComputeEnabled);
			if (applied)
				return result(true);
			error = "Command-recording frame resources could not be applied";
			std::string recoveryError;
			if (!RecoverFailedFSRAtSafePoint(recoveryError))
				error += ". " + recoveryError;
			return result(false, std::move(error));
		}

		if (m_UpscalerOutputExtent.width == 0)
			return result(false, "Render output has not been initialized");

		const auto* project = std::get_if<VansRenderRuntimeConfig>(&change);
		if (project)
			m_PipelineCacheService.RefreshPersistencePath();
		auto previousRequest = CaptureUpscalerRequestState();
		const VansCommandRecordingConfig previousFrames{
			m_EnableParallelCommandRecording, m_ConfiguredFramesInFlight, m_AsyncComputeRequested};
		const auto previousAtmosphere = m_AtmosphereQualityConfig;
		const auto previousNearMedia = m_NearMediaQualityConfig;
		const auto previousCloudShadow = m_CloudShadowQualityConfig;
		const auto previousTransparency = m_TransparencyConfig;
        const auto previousPathTracing = m_PathTracingConfig;
		VansVKImage preparedOutput{};
		Vans::VansRuntimePhaseGuard releasePrepared([&] {
			if (preparedOutput.HasResources()) preparedOutput.DestroyVulkanImage(m_VansVKLogicDevice);
		});
		bool staged = false;
		try
		{
			if (project)
				staged = StageRenderRuntimeConfig(*project, &preparedOutput, error);
			else
			{
				const auto& settings = std::get<VansUpscalerSettingsChange>(change);
				const auto selection = RequestUpscalerConfig(settings.config, settings.output);
				error = selection.error;
				staged = selection.accepted && PreparePendingUpscalerConfig(preparedOutput, error);
			}
		}
		catch (const std::exception& failure)
		{
			error = failure.what();
		}
		if (!staged)
		{
			RestoreUpscalerRequestState(std::move(previousRequest));
			std::string recoveryError;
			if (!RecoverFailedFSRAtSafePoint(recoveryError))
				error += ". " + recoveryError;
			return result(false, std::move(error));
		}

		try
		{
			CommitPendingUpscalerConfig(preparedOutput);
			if (project && m_Scene && !m_Scene->ReinitializeEnvironmentRendering(*this))
				throw std::runtime_error("Environment quality update failed");
            if ((m_PathTracingConfig.mode == VansRenderMode::Raster || (m_Scene && m_Scene->IsSceneReady())) &&
                !ApplyPathTracingConfigAtIdle(m_PathTracingConfig, error))
                throw std::runtime_error(error);
		}
		catch (const std::exception& failure)
		{
			error = failure.what();
			RestoreUpscalerRequestState(std::move(previousRequest));
			if (project)
			{
				m_AtmosphereQualityConfig = previousAtmosphere;
				m_NearMediaQualityConfig = previousNearMedia;
				m_CloudShadowQualityConfig = previousCloudShadow;
				m_TransparencyConfig = previousTransparency;
                StorePathTracingConfig(previousPathTracing);
                RefreshAsyncComputeState();
				if (!HasDeviceLost() && !ApplyCommandRecordingSettings(previousFrames.parallelEnabled,
					previousFrames.framesInFlight, previousFrames.asyncComputeEnabled))
					error += ". Previous command-recording resources could not be restored";
			}
			// The display passes may have been torn down before the exception.
			if (preparedOutput.HasResources()) preparedOutput.DestroyVulkanImage(m_VansVKLogicDevice);
			m_UpscalerConfigDirty = true;
			std::string recoveryError;
			if (!HasDeviceLost() && !ProcessPendingUpscalerConfig(recoveryError))
				error += ". Previous render output could not be restored: " + recoveryError;
			if (project && m_Scene && !HasDeviceLost() && !m_Scene->ReinitializeEnvironmentRendering(*this))
				error += ". Previous environment resources could not be restored";
			return result(false, std::move(error));
		}
        // 项目设置事务成功后、首批网格上传前生效。失败时保留上一个项目的选择。
        if (project)
        {
            m_StartupResources.rayTracing = project->startupResources.rayTracing;
            // The editor creates its device before it opens a project. The atlas
            // is allocated lazily, so commit its budget with the project transaction.
            m_StartupResources.smokeShadows = project->startupResources.smokeShadows;
            m_StartupResources.sparseVolume = project->startupResources.sparseVolume;
            VANS_LOG("[VansVKDevice] Project ray tracing requested=" << m_StartupResources.rayTracing
                << " supported=" << m_ShaderTarget.rayTracing << " enabled=" << SupportsRayTracing()
                << " SSGI=" << m_StartupResources.features.ssgi);
        }
		return result(true);
	}

	bool VansVKDevice::PreparePendingUpscalerConfig(VansVKImage& output, std::string& error)
	{
		if (!m_UpscalerConfigDirty)
			return true;
		if (!WaitForDevice())
		{
			error = "Unable to retire the device before applying render settings";
			return false;
		}
		const VkExtent2D extent = CalculateUpscalerOutputExtent();
		if (MatchesDisplayInput(extent))
			return true;
		if (CreateUpscalerOutputImage(output, extent))
			return true;
		error = "Unable to allocate the requested render output";
		return false;
	}

	bool VansVKDevice::ProcessPendingUpscalerConfig(std::string& error)
	{
		VansVKImage output{};
		Vans::VansRuntimePhaseGuard releaseOutput([&] {
			if (output.HasResources()) output.DestroyVulkanImage(m_VansVKLogicDevice);
		});
		if (!PreparePendingUpscalerConfig(output, error))
			return false;
		try
		{
			CommitPendingUpscalerConfig(output);
			return true;
		}
		catch (const std::exception& failure)
		{
			error = failure.what();
			return false;
		}
	}

	void VansVKDevice::CommitPendingUpscalerConfig(VansVKImage& output)
	{
		if (!m_UpscalerConfigDirty)
			return;

		const VkExtent2D requestedExtent = CalculateUpscalerOutputExtent();
		const VkExtent2D requestedRenderExtent = CalculateUpscalerRenderExtent();
		const VkExtent2D currentExtent = m_FSREnabled
			? m_FSRController.GetDisplayExtent()
			: VkExtent2D{ 0, 0 };
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		const bool replaceOutput = !MatchesDisplayInput(requestedExtent);
		const bool rebuildDisplay = replaceOutput || !renderPassManager->HasDisplayRenderPasses();
		const VansUpscalerConfig& effective = m_UpscalerManager.GetEffectiveConfig();
        if (requestedExtent.width == currentExtent.width &&
            requestedExtent.height == currentExtent.height &&
            requestedRenderExtent.width == m_RenderWidth &&
            requestedRenderExtent.height == m_RenderHeight &&
            effective.backend == VansUpscalerBackend::FSR && !rebuildDisplay)
        {
            if ((m_UpscalerManager.GetHistory().GetPendingReasons() & VansUpscalerResetReason::DispatchFault) !=
                VansUpscalerResetReason::None)
            {
                if (!InitializeFSR())
                    throw std::runtime_error("FSR private context recovery failed");
                // The rejected commands did not establish these recorded layouts.
                // New contexts overwrite these targets; UNDEFINED legally discards their old contents.
                m_FSRController.GetReactiveMaskImage().SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                m_FSRController.GetTransparencyAndCompositionImage().SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                m_UpscalerOutputImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                VANS_LOG("[FSR] Unsubmitted dispatch recovered; public render targets preserved");
            }
            m_UpscalerConfigDirty = false;
            return;
        }

		if (rebuildDisplay)
		{
			renderPassManager->DestroySceneUIRenderPass();
			renderPassManager->DestroyDisplayPostProcessPass();
		}
		CleanupFSR();
		CleanupDLSS();
		if (replaceOutput)
		{
			std::swap(m_UpscalerOutputImage, output);
			m_UpscalerOutputExtent = requestedExtent;
		}
		RecreateSceneResolutionResources(requestedRenderExtent);
		InitializeEffectiveUpscaler();
		const VansUpscalerConfig& active = m_UpscalerManager.GetEffectiveConfig();
		if (rebuildDisplay)
		{
			renderPassManager->SetupVansDisplayPostProcessPass(
				m_VansVKLogicDevice, m_UpscalerOutputImage, requestedExtent);
			renderPassManager->SetupVansSceneUIRenderPass(
				m_VansVKLogicDevice,
				renderPassManager->GetFinalDisplayColor().GetImageView(), requestedExtent);
		}
		if (m_Scene != nullptr)
			m_Scene->MarkRenderNodeDescriptorSetsDirty();

		m_UpscalerConfigDirty = false;
		VANS_LOG("[Upscaler] desired=" << ToString(m_UpscalerManager.GetDesiredConfig().backend)
			<< " effective=" << ToString(active.backend)
			<< " quality=" << ToString(active.quality)
			<< " output=" << requestedExtent.width << "x" << requestedExtent.height
			<< " render=" << m_RenderWidth << "x" << m_RenderHeight
			<< " mipBias=" << GetTemporalUpscaleMipBias());
	}

	void VansVKDevice::InitializeEffectiveUpscaler()
	{
		const auto effective = m_UpscalerManager.GetEffectiveConfig();
		if (effective.backend == VansUpscalerBackend::DLSS)
		{
			if (InitializeDLSS())
				return;
			m_UpscalerManager.ActivateRuntimeFallback(
				VansUpscalerBackend::FSR, effective.quality,
				VansUpscalerFallbackReason::ContextCreationFailed,
				"DLSS context creation failed; using FSR");
			RecreateSceneResolutionResources(CalculateUpscalerRenderExtent());
		}
		if (m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::FSR)
		{
			if (InitializeFSR())
				return;
			m_UpscalerManager.ActivateRuntimeFallback(
				VansUpscalerBackend::Off, VansUpscaleQualityMode::NativeAA,
				VansUpscalerFallbackReason::ContextCreationFailed,
				"FSR context creation failed; using native output");
			RecreateSceneResolutionResources(CalculateUpscalerRenderExtent());
		}
		m_UpscalerManager.GetHistory().ClearForOffBackend();
	}

	void VansVKDevice::DeactivateFailedFSRContext()
	{
		if (!m_FSRController.HasContextDestructionFailure())
			return;
		m_FSREnabled = false;
		m_UpscalerManager.ActivateRuntimeFallback(
			VansUpscalerBackend::Off,
			VansUpscaleQualityMode::NativeAA,
			VansUpscalerFallbackReason::RuntimeUnavailable,
			"FSR context destruction failed; using native output until renderer restart");
		m_UpscalerConfigDirty = true;
	}

	VansUpscalerCapabilities VansVKDevice::GetUpscalerCapabilities(
		VansUpscalerBackend backend) const
	{
		VansUpscalerCapabilities capabilities;
		capabilities.backend = backend;
		const auto qualityBit = [](VansUpscaleQualityMode quality)
		{
			return 1u << static_cast<std::uint32_t>(quality);
		};

		const auto temporalQualities = qualityBit(VansUpscaleQualityMode::NativeAA) |
			qualityBit(VansUpscaleQualityMode::Quality) |
			qualityBit(VansUpscaleQualityMode::Balanced) |
			qualityBit(VansUpscaleQualityMode::Performance) |
			qualityBit(VansUpscaleQualityMode::UltraPerformance);
		switch (backend)
		{
		case VansUpscalerBackend::Off:
			capabilities.compiledIn = true;
			capabilities.runtimeAvailable = true;
			capabilities.deviceSupported = true;
			capabilities.supportedQualityMask =
				qualityBit(VansUpscaleQualityMode::NativeAA);
			capabilities.featureVersion = "Built-in";
			break;
		case VansUpscalerBackend::FSR:
			capabilities.compiledIn = true;
			if (m_FSRController.HasContextDestructionFailure())
			{
				capabilities.unavailableReason =
					"FSR context destruction failed; restart the renderer before using FSR";
			}
			else
			{
				capabilities.runtimeAvailable = VansFSR::QueryRuntimeCapability(
					capabilities.featureVersion, capabilities.unavailableReason);
			}
			if (!capabilities.runtimeAvailable)
				capabilities.unavailableReasonCode = VansUpscalerFallbackReason::RuntimeUnavailable;
			else if (!m_VansVKLogicDevice || !VansFSR::SupportsMasks(m_VansVKPhysicalDevice))
			{
				capabilities.unavailableReasonCode = VansUpscalerFallbackReason::UnsupportedDevice;
				capabilities.unavailableReason = "FSR requires a Vulkan device with R32f to R8 storage mask conversion";
			}
			else
			{
				capabilities.deviceSupported = true;
				capabilities.supportedQualityMask = temporalQualities;
			}
			break;
		case VansUpscalerBackend::DLSS:
		{
		#if defined(VANS_HAS_STREAMLINE)
			capabilities.compiledIn = true;
			const VansStreamlineRuntime& streamline = VansStreamlineRuntime::Get();
			capabilities.runtimeAvailable = streamline.IsInitialized();
			capabilities.deviceSupported = streamline.IsDLSSAvailable();
			switch (streamline.GetDLSSAvailability())
			{
			case VansStreamlineDLSSAvailability::MissingRuntimeBinary:
				capabilities.unavailableReasonCode =
					VansUpscalerFallbackReason::MissingRuntimeBinary;
				break;
			case VansStreamlineDLSSAvailability::RuntimeIntegrityRejected:
				capabilities.unavailableReasonCode =
					VansUpscalerFallbackReason::RuntimeIntegrityRejected;
				break;
			case VansStreamlineDLSSAvailability::UnsupportedDevice:
				capabilities.unavailableReasonCode =
					VansUpscalerFallbackReason::UnsupportedDevice;
				break;
			case VansStreamlineDLSSAvailability::DriverOutOfDate:
				capabilities.unavailableReasonCode =
					VansUpscalerFallbackReason::DriverOutOfDate;
				break;
			case VansStreamlineDLSSAvailability::Available:
				capabilities.supportedQualityMask = temporalQualities;
				break;
			case VansStreamlineDLSSAvailability::NotInitialized:
			case VansStreamlineDLSSAvailability::RuntimeUnavailable:
			case VansStreamlineDLSSAvailability::CapabilityPending:
			default:
				capabilities.unavailableReasonCode =
					VansUpscalerFallbackReason::RuntimeUnavailable;
				break;
			}
			capabilities.featureVersion =
				streamline.GetFeatureVersion();
			capabilities.unavailableReason =
				streamline.GetUnavailableReason();
		#else
			capabilities.compiledIn = false;
			capabilities.runtimeAvailable = false;
			capabilities.deviceSupported = false;
			capabilities.supportedQualityMask = 0;
			capabilities.unavailableReasonCode =
				VansUpscalerFallbackReason::NotCompiled;
			capabilities.featureVersion = "Not compiled";
			capabilities.unavailableReason =
				"Streamline DLSS is disabled in this build";
		#endif
			break;
		}
		default:
			capabilities.unavailableReason = "Unknown upscaler backend";
			break;
		}
		return capabilities;
	}

	VansUpscalerRuntimeDiagnostics VansVKDevice::GetUpscalerDiagnostics() const
	{
		VansUpscalerRuntimeDiagnostics diagnostics;
		diagnostics.desired = m_UpscalerManager.GetDesiredConfig();
		diagnostics.effective = m_UpscalerManager.GetEffectiveConfig();
		diagnostics.fallbackReason = m_UpscalerManager.GetFallbackReason();
		diagnostics.fallbackMessage = m_UpscalerManager.GetFallbackMessage();
		diagnostics.renderExtent = { m_RenderWidth, m_RenderHeight };
		const VkExtent2D outputExtent = CalculateUpscalerOutputExtent();
		diagnostics.outputExtent = { outputExtent.width, outputExtent.height };
		diagnostics.mipBias = GetTemporalUpscaleMipBias();
		diagnostics.pendingResetReasons = m_UpscalerManager.GetHistory().GetPendingReasons();
		diagnostics.lastConsumedResetReasons =
			m_UpscalerManager.GetHistory().GetLastConsumedResetReasons();
		diagnostics.featureVersion =
			GetUpscalerCapabilities(diagnostics.effective.backend).featureVersion;

		if (diagnostics.effective.backend == VansUpscalerBackend::FSR ||
			diagnostics.desired.backend == VansUpscalerBackend::FSR)
		{
			const VansFSRDiagnostics& fsr = m_FSRController.GetDiagnostics();
			diagnostics.contextReady = fsr.contextReady;
			diagnostics.lastDispatchSucceeded = fsr.lastDispatchSucceeded;
			diagnostics.lastDispatchReset = fsr.lastDispatchReset;
			diagnostics.backendCreateCode = fsr.lastCreateReturnCode;
			diagnostics.backendQueryCode = fsr.lastQueryReturnCode;
			diagnostics.backendDispatchCode = fsr.lastDispatchReturnCode;
			diagnostics.backendAuxiliaryCode = fsr.lastReactiveReturnCode;
			diagnostics.successfulDispatchCount = fsr.successfulDispatchCount;
			diagnostics.failedDispatchCount = fsr.failedDispatchCount;
			diagnostics.auxiliaryDispatchCount = fsr.generatedReactiveMaskCount;
			diagnostics.gpuMemoryUsageBytes = fsr.gpuMemoryUsageBytes;
			diagnostics.gpuMemoryAliasableBytes = fsr.gpuMemoryAliasableBytes;
			diagnostics.jitterPhaseCount = fsr.jitterPhaseCount;
			diagnostics.lastError = fsr.lastError;
		}
		else if (diagnostics.effective.backend == VansUpscalerBackend::DLSS ||
			diagnostics.desired.backend == VansUpscalerBackend::DLSS)
		{
			const VansDLSSDiagnostics& dlss = m_DLSSController.GetDiagnostics();
			diagnostics.contextReady = dlss.contextReady;
			diagnostics.lastDispatchSucceeded = dlss.lastDispatchSucceeded;
			diagnostics.backendCreateCode = dlss.lastCreateCode;
			diagnostics.backendDispatchCode = dlss.lastDispatchCode;
			diagnostics.successfulDispatchCount = dlss.successfulDispatchCount;
			diagnostics.failedDispatchCount = dlss.failedDispatchCount;
			diagnostics.jitterPhaseCount =
				VansTemporalJitterSequence::CalculatePhaseCount(
					m_RenderWidth, outputExtent.width);
			diagnostics.lastError = dlss.lastError;
		}
		return diagnostics;
	}
}
