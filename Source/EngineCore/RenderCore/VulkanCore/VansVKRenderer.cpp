#include "VansVKDevice.h"
#include "VansVKTextureStreaming.h"
#include "VansVKCrowdDraw.h"
#include "VansFramePassSelection.h"
#include "../AtmosphereCore/VansAtmosphereSystem.h"
#include "../AtmosphereCore/VansNearMediaSystem.h"
#include "../CloudCore/VansVolumetricCloudSystem.h"
#include "VansRenderPass.h"
#include "VansRenderPassCatalog.h"
#include "VansRenderGraphVulkanSync.h"
#include "VansGIFrameSubmission.h"
#include "VansVKDescriptorManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansVKMemoryManager.h"
#include "VansVKSecondaryCommandContext.h"
#include "../VansScene.h"
#include "../VansCamera.h"
#include "../VansShaderManager.h"
#include "../VegetationCore/VansVegetationCollection.h"
#include "../VegetationCore/VansVegetationSystem.h"
#include "../WaterCore/VansWaterSystem.h"
#include "../WeatherCore/VansRainRenderSystem.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansProfiler.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../RuntimeUI/Public/VansUISystem.h"
#include <algorithm>
#include <cstdlib>
#include <thread>
#include <utility>
#include <stdexcept>

namespace VansGraphics
{
	extern PFN_vkWaitForFences vkWaitForFences;
	extern PFN_vkResetFences vkResetFences;

	using Detail::IsFramePassEnabled;
	using Detail::IsIsolatedDeferredDebugOutput;

	namespace
	{
		constexpr std::array<const char*, kVansRenderBootstrapSettings.cascadeCount> CascadeShadowGpuScopes{
			"CSM.Cascade 1", "CSM.Cascade 2", "CSM.Cascade 3"};

		constexpr VkPipelineStageFlags SwapchainAcquireStages(bool presentFinalDisplay)
		{
			return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
				(presentFinalDisplay ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0);
		}

		// 内建提交节点的稳定身份，由创建和完成点查询共用。
		namespace VansFrameSubmitNodeNames
		{
			constexpr const char* BeforeBuiltInRender = "BeforeBuiltInRender";
			constexpr const char* GraphicsFrame = "GraphicsFrame";
			constexpr const char* Vegetation = "Vegetation";
			constexpr const char* EarlyAux = "EarlyAux";
			constexpr const char* AsyncAtmosphere = "AsyncAtmosphere";
			constexpr const char* ShadowMaps = "ShadowMaps";
			constexpr const char* GBuffer = "GBuffer";
			constexpr const char* GBufferMaterial = "GBufferMaterial";
			constexpr const char* GTAO = "GTAO";
			constexpr const char* GraphicsSSR = "GraphicsSSR";
			constexpr const char* AsyncHZB = "AsyncHZB";
			constexpr const char* GIData = "GIData";
			constexpr const char* GraphicsScreen = "GraphicsScreen";
			constexpr const char* GraphicsMain = "GraphicsMain";
		}

		class VansRenderWorkerContractScope final
		{
		public:
			VansRenderWorkerContractScope()
			{
#ifdef _DEBUG
				m_PreviousRole = g_CurrentThreadRole;
				m_PreviousPhase = g_CurrentFramePhase;
#endif
				VANS_INIT_RENDER_WORKER_THREAD();
				VANS_SET_FRAME_PHASE(VansFramePhase::ParallelGPURecord);
			}

			~VansRenderWorkerContractScope()
			{
#ifdef _DEBUG
				g_CurrentFramePhase = m_PreviousPhase;
				g_CurrentThreadRole = m_PreviousRole;
#endif
			}

		private:
#ifdef _DEBUG
			VansThreadRole m_PreviousRole = VansThreadRole::Unknown;
			VansFramePhase m_PreviousPhase = VansFramePhase::GameLogic;
#endif
		};


		bool HasPunctualShadowJobsForAtlas(
			const VansRenderSceneFrameSnapshot& snapshot,
			uint32_t atlasIndex)
		{
			return std::any_of(
				snapshot.punctualShadowJobs.begin(),
				snapshot.punctualShadowJobs.end(),
				[atlasIndex](const VansPunctualShadowRenderJob& job)
				{
					return job.atlasIndex == atlasIndex;
				});
		}


		constexpr uint64_t kRenderGraphFnvOffsetBasis = 14695981039346656037ull;
		constexpr uint64_t kRenderGraphFnvPrime = 1099511628211ull;

		void HashRenderGraphByte(uint64_t& hash, uint8_t value)
		{
			hash ^= static_cast<uint64_t>(value);
			hash *= kRenderGraphFnvPrime;
		}

		void HashRenderGraphUInt64(uint64_t& hash, uint64_t value)
		{
			for (uint32_t byteIndex = 0; byteIndex < 8; ++byteIndex)
			{
				HashRenderGraphByte(hash, static_cast<uint8_t>((value >> (byteIndex * 8)) & 0xffu));
			}
		}

		void HashRenderGraphString(uint64_t& hash, const std::string& value)
		{
			HashRenderGraphUInt64(hash, static_cast<uint64_t>(value.size()));
			for (const char character : value)
			{
				HashRenderGraphByte(hash, static_cast<uint8_t>(character));
			}
		}

		void HashRenderGraphAccess(uint64_t& hash, const VansRenderResourceAccess& access)
		{
			HashRenderGraphString(hash, access.name);
			HashRenderGraphUInt64(hash, access.resourceId);
			HashRenderGraphUInt64(hash, static_cast<uint64_t>(access.usage));
		}

		uint64_t BuildRenderFramePlanTopologyHash(const VansRenderFramePlan& framePlan)
		{
			uint64_t hash = kRenderGraphFnvOffsetBasis;
			const auto& passes = framePlan.GetPasses();
			HashRenderGraphUInt64(hash, static_cast<uint64_t>(passes.size()));

			for (const auto& pass : passes)
			{
				HashRenderGraphString(hash, pass.name);
				HashRenderGraphUInt64(hash, pass.passId);
				HashRenderGraphUInt64(hash, static_cast<uint64_t>(pass.queue));
				HashRenderGraphUInt64(hash, pass.resizeDependent ? 1ull : 0ull);
				HashRenderGraphUInt64(hash, pass.allowAsyncCompute ? 1ull : 0ull);
				HashRenderGraphUInt64(hash, pass.enabled ? 1ull : 0ull);

				HashRenderGraphUInt64(hash, static_cast<uint64_t>(pass.reads.size()));
				for (const auto& read : pass.reads)
				{
					HashRenderGraphAccess(hash, read);
				}

				HashRenderGraphUInt64(hash, static_cast<uint64_t>(pass.writes.size()));
				for (const auto& write : pass.writes)
				{
					HashRenderGraphAccess(hash, write);
				}

				HashRenderGraphUInt64(hash, static_cast<uint64_t>(pass.preservedFeatures.size()));
				for (const auto& feature : pass.preservedFeatures)
				{
					HashRenderGraphString(hash, feature);
				}
			}

			return hash;
		}

		void RebindCompiledRenderGraphPassDescs(
			VansCompiledRenderGraph& graph,
			const VansRenderFramePlan& framePlan)
		{
			const auto& passes = framePlan.GetPasses();
			for (auto& pass : graph.passes)
			{
				pass.desc = pass.index < passes.size() ? &passes[pass.index] : nullptr;
			}
		}

		void RefreshRenderGraphFrameNumbers(
			uint64_t frameNumber,
			VansCompiledRenderGraph& graph,
			VansRenderGraphBarrierPlan& barrierPlan,
			VansVulkanRenderGraphSyncPlan& syncPlan)
		{
			graph.frameNumber = frameNumber;
			barrierPlan.frameNumber = frameNumber;
			syncPlan.frameNumber = frameNumber;
		}



		template <typename DrawFunc>
		void RecordFrameGraphicsPass(
			const VansRenderFramePlan& framePlan,
			const char* passName,
			const char* gpuScopeName,
			VansRenderPassManager* renderPassManager,
			VansVKRenderPass& renderPass,
			VansVKCommandBuffer& commandBuffer,
			GlobalStateData& globalStateData,
			DrawFunc&& drawFunc,
			int framebufferIndex = 0)
		{
			if (!IsFramePassEnabled(framePlan, passName))
			{
				return;
			}

			VkCommandBuffer cmd = commandBuffer.GetVKCommandBuffer();
			VANS_GPU_SCOPE(cmd, gpuScopeName);
			renderPassManager->BeginRenderPass(renderPass, commandBuffer, globalStateData, framebufferIndex);
			drawFunc();
			renderPassManager->EndRenderPass(commandBuffer, globalStateData);
		}

		template <typename DrawFunc>
		void RecordFrameGraphicsPassNoGpuScope(
			const VansRenderFramePlan& framePlan,
			const char* passName,
			VansRenderPassManager* renderPassManager,
			VansVKRenderPass& renderPass,
			VansVKCommandBuffer& commandBuffer,
			GlobalStateData& globalStateData,
			DrawFunc&& drawFunc,
			int framebufferIndex = 0)
		{
			if (!IsFramePassEnabled(framePlan, passName))
			{
				return;
			}

			renderPassManager->BeginRenderPass(renderPass, commandBuffer, globalStateData, framebufferIndex);
			drawFunc();
			renderPassManager->EndRenderPass(commandBuffer, globalStateData);
		}

		template <typename RecordFunc>
		void RecordFrameStep(
			const VansRenderFramePlan& framePlan,
			const char* passName,
			RecordFunc&& recordFunc)
		{
			if (!IsFramePassEnabled(framePlan, passName))
			{
				return;
			}

			recordFunc();
		}

		bool CanRecordCloudBeforeOpaque(const VansRenderFramePlan& plan)
		{
			// The cloud view clamps to opaque depth. Forward opaque can still modify it.
			return IsFramePassEnabled(plan, VansRenderPassNames::VolumetricCloud) &&
				!IsFramePassEnabled(plan, VansRenderPassNames::ForwardOpaquePreAtmosphere);
		}

		template <typename RecordFunc>
		void RecordFrameGpuStep(
			const VansRenderFramePlan& framePlan,
			const char* passName,
			const char* gpuScopeName,
			VkCommandBuffer cmd,
			RecordFunc&& recordFunc)
		{
			if (!IsFramePassEnabled(framePlan, passName))
			{
				return;
			}

			VANS_GPU_SCOPE(cmd, gpuScopeName);
			recordFunc();
		}
	}

	void VansVKDevice::BeginUIRenderPass()
	{
		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->BeginRenderPass(renderPassManager->m_VansUIPass, CurrentGraphicsCommandBuffer(), m_globalRenderStateData, m_SwapChainImageIndex);
	}

	void VansVKDevice::EndUIRenderPass()
	{
		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->EndRenderPass(CurrentGraphicsCommandBuffer(), m_globalRenderStateData);
	}

	bool VansVKDevice::InitializeParallelCommandRecording()
	{
		if (!m_EnableParallelCommandRecording)
			return false;
		VansFrameContextRingSlot& slot = CurrentFrameSlot();
		if (slot.gbufferSecondaryCommands && slot.gbufferSecondaryCommands->IsReady()
			&& slot.decalSecondaryCommands && slot.decalSecondaryCommands->IsReady())
			return true;
		if (m_GraphicsQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED)
			return false;

		const uint32_t hardwareThreads = (std::max)(1u, std::thread::hardware_concurrency());
		m_ParallelRecordThreadCount = (std::min)(m_ParallelRecordThreadCount, (std::max)(1u, hardwareThreads - 1u));
		const uint32_t secondaryCount = m_ParallelRecordThreadCount + 1u;
		auto createContext = [&](std::unique_ptr<VansVKSecondaryCommandContext>& context, const char* name)
		{
			context = std::make_unique<VansVKSecondaryCommandContext>();
			if (!context->Create(*this, m_GraphicsQueueFamilyIndex, secondaryCount))
			{
				context.reset();
				VANS_LOG_ERROR("[VansVKDevice] Parallel command recording initialization failed for " << name << "; pass will use inline recording.");
				return false;
			}
			return true;
		};

		if ((!slot.gbufferSecondaryCommands || !slot.gbufferSecondaryCommands->IsReady())
			&& !createContext(slot.gbufferSecondaryCommands, "GBuffer"))
			return false;
		if ((!slot.decalSecondaryCommands || !slot.decalSecondaryCommands->IsReady())
			&& !createContext(slot.decalSecondaryCommands, "Decal"))
			return false;

		VANS_LOG("[VansVKDevice] Parallel command recording initialized. secondariesPerPass=" << secondaryCount);
		return true;
	}

	void VansVKDevice::DestroyParallelCommandRecording()
	{
		for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		{
			for (auto* context : { &slot.gbufferSecondaryCommands, &slot.decalSecondaryCommands })
			{
				if (*context)
				{
					(*context)->Destroy(m_VansVKLogicDevice);
					context->reset();
				}
			}
			slot.gbufferSecondaryNeedsReset = false;
			slot.decalSecondaryNeedsReset = false;
		}
	}

	bool VansVKDevice::ResetSecondaryCommandBuffersIfNeeded(VansFrameContextRingSlot& slot)
	{
		bool result = true;
		auto resetIfNeeded = [&](std::unique_ptr<VansVKSecondaryCommandContext>& context, bool& needReset)
		{
			if (!needReset)
				return;
			if (context)
				result = context->ResetAll(false) && result;
			needReset = false;
		};
		resetIfNeeded(slot.gbufferSecondaryCommands, slot.gbufferSecondaryNeedsReset);
		resetIfNeeded(slot.decalSecondaryCommands, slot.decalSecondaryNeedsReset);
		return result;
	}

	void VansVKDevice::ResetAsyncFrameCommandBuffersAfterFailure()
	{
        if (m_DeviceLost || CurrentFrameSubmitGraph().WasDeviceLost())
            return;

        m_AcceptedGICaptureIdentity = {};
        rayTracingContext.InvalidateRecordedGIQueueInput();
        m_CascadeShadowReuse.Invalidate();m_CascadeShadowReuseNeedsDiscard=true;
        // 录制失败时，前段可能已经执行；先退役实际工作，再复用命令池和 Fence。
        if (CurrentFrameSubmitGraph().HasPendingWork() && !CurrentFrameSubmitGraph().WaitForCompletion())
        {
            m_DeviceLost = m_DeviceLost || CurrentFrameSubmitGraph().WasDeviceLost();
            return;
        }
        if (CurrentFrameSubmitGraph().HasSubmittedNodes() && !ResetSubmittedAsyncFrameCommands(CurrentAsyncFrameCommands())) return;
        rayTracingContext.DiscardGIProbeUpdate(GetFrameRecordingSerial());
		CurrentGraphicsCommandBuffer().ResetCommandBuffer(false);
		for (const auto& entry : CurrentAsyncFrameCommands().Entries())
			entry.buffer.ResetCommandBuffer(false);
		ResetSecondaryCommandBuffersIfNeeded(CurrentFrameSlot());
		CurrentFrameContext().gtaoRecorded = false;
		CurrentFrameContext().graphicsSSRRecorded = false;
		CurrentFrameContext().graphicsScreenRecorded = false;
		CurrentFrameContext().shadowMapsRecorded = false;
		CurrentFrameContext().gbufferRecorded = false;
		CurrentFrameContext().gbufferMaterialRecorded = false;
		CurrentFrameContext().vegetationRecorded = false;
		CurrentFrameContext().earlyAuxRecorded = false;
		CurrentFrameContext().asyncAtmosphereRecorded = false;
		CurrentFrameContext().atmosphereStaticLutsWritten = false;
		CurrentFrameContext().punctualShadowDebugPreviewWritten = false;
		CurrentFrameContext().hairDebugPreviewWritten = false;
		CurrentFrameContext().fsrReactiveMaskWritten = false;
		CurrentFrameContext().fsrTransparencyMaskWritten = false;
		CurrentFrameContext().asyncHZBRecorded = false;
		CurrentFrameContext().giTraceRecorded = false;
		CurrentFrameContext().giProbeUpdateRecorded = false;
		CurrentFrameContext().giDataRecorded = false;
		m_pActiveCommandBuffer = &m_MaintenanceGraphicsCommandBuffer;
	}

	VkRenderPass VansVKDevice::GetSceneUIRenderPassHandle()
	{
		auto renderPassManager = VansRenderPassManager::GetInstance();
		return renderPassManager->m_VansSceneUIPass.GetRenderPass();
	}

	void VansVKDevice::BeginSceneUIRenderPass()
	{
		auto renderPassManager = VansRenderPassManager::GetInstance();
		// Scene UI pass 只有一个 framebuffer，固定使用索引 0。
		renderPassManager->BeginRenderPass(renderPassManager->m_VansSceneUIPass, CurrentGraphicsCommandBuffer(), m_globalRenderStateData, 0);
	}

	void VansVKDevice::EndSceneUIRenderPass()
	{
		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->EndRenderPass(CurrentGraphicsCommandBuffer(), m_globalRenderStateData);
	}

	bool VansVKDevice::OnWindowResize(uint32_t width, uint32_t height)
	{
		if (!HasWindowPresentation())
			return false; // Window geometry cannot resize an offscreen render output.
        m_AcceptedGICaptureIdentity = {};
        rayTracingContext.InvalidateRecordedGIQueueInput();
		if (width == 0 || height == 0)
			return false;

		if (m_SwapchainAcquireState == SwapchainAcquireState::AwaitingGpuWait)
		{
			// A failed frame graph can skip the node that waits on image acquire.
			// Consume that binary semaphore before the slot can be reused.
			const VkSemaphore acquireSemaphore =
				m_FrameContextRingSlots[m_AcquiredFrameContextSlotIndex].imageAcquiredSemaphore;
			if (!VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue, m_VansVKLogicDevice,
				{}, { { acquireSemaphore, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0 } },
				{}, VK_NULL_HANDLE, false))
			{
				VANS_LOG_ERROR("OnWindowResize: failed to consume outstanding image-acquire semaphore.");
				return false;
			}
			m_SwapchainAcquireState = SwapchainAcquireState::GpuWaitSubmitted;
		}
		if (!WaitForDevice())
		{
			VANS_LOG_ERROR("OnWindowResize: waiting for the device failed.");
			return false;
		}
		// A failed rebuild must be retried before any later image acquire, even
		// when the resize began without an outstanding acquire semaphore.
		m_SwapchainAcquireState = SwapchainAcquireState::RebuildRequired;

		if (!m_VansVKSurface.RecreateSwapChain(m_VansVKPhysicalDevice, m_VansVKLogicDevice))
		{
			VANS_LOG_ERROR("OnWindowResize: swap chain recreation failed.");
			return false;
		}

		VkExtent2D newDisplayExtent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
		if (!RecreateSwapchainPresentSemaphores())
		{
			VANS_LOG_ERROR("OnWindowResize: present semaphore recreation failed.");
			return false;
		}
		m_SwapchainImageInFlightFences.assign(m_VansVKSurface.m_VansVKImageCount, VK_NULL_HANDLE);

		auto renderPassManager = VansRenderPassManager::GetInstance();
		if (!renderPassManager->RecreateUIRenderPass(
			m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue,
			m_VansVKSurface, { newDisplayExtent.width, newDisplayExtent.height }
		))
		{
			VANS_LOG_ERROR("OnWindowResize: UI render pass recreation failed.");
			return false;
		}
		m_SwapchainAcquireState = SwapchainAcquireState::None;

		// The presentation target establishes the renderer-owned output extent.
		// Embedded editor preview panels only scale this image for display.
		if (m_RequestedUpscalerOutputExtent.width == 0)
		{
			m_RequestedUpscalerOutputExtent = newDisplayExtent;
			m_UpscalerConfigDirty = true;
		}

		VANS_LOG("OnWindowResize: display=" << newDisplayExtent.width << "x" << newDisplayExtent.height
			<< "  render=" << m_RenderWidth << "x" << m_RenderHeight);
		return true;
	}

	bool VansVKDevice::BeforeRendering()
	{
		m_DeviceLost = false;
		if (!EnsureFrameContextRingResources() ||
			!RecreateSwapchainPresentSemaphores())
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer semaphores.");
			return false;
		}
		const VkExtent2D initialRenderExtent = CalculateUpscalerRenderExtent();
		m_RenderWidth = initialRenderExtent.width;
		m_RenderHeight = initialRenderExtent.height;
		if (!InitializeCameraFrameResources())
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer-owned camera frame resources.");
			return false;
		}
		if (!InitializeLightFrameResources())
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer-owned light frame resources.");
			return false;
		}
		if (!m_DrawInstanceArena.Initialize(m_VansVKLogicDevice))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer-owned draw-instance resources.");
			return false;
		}

		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->SetupVansDeferredRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue,
			{ m_RenderWidth, m_RenderHeight }, m_ConfiguredFramesInFlight);
		renderPassManager->SetupVansShadowRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue);
		renderPassManager->SetupVansPunctualShadowRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue);
		renderPassManager->SetupVansSkyMotionVectorRenderPass(m_VansVKLogicDevice, { m_RenderWidth, m_RenderHeight });
		renderPassManager->SetupVansHairVisibilityPass(m_VansVKLogicDevice, m_VansVKPhysicalDevice,
			{ m_RenderWidth, m_RenderHeight });
		renderPassManager->SetupVansHairDepthResolvePass(m_VansVKLogicDevice, { m_RenderWidth, m_RenderHeight });
		renderPassManager->SetupVansHairLightingPass(m_VansVKLogicDevice,
			{ m_RenderWidth, m_RenderHeight }, m_ConfiguredFramesInFlight);
		SetupHairCompositeDescriptors(renderPassManager);
		SetupTransmissionGlassDescriptors(renderPassManager);
		// 贴花只读主深度与接收材质，输出独立修饰附件。
		renderPassManager->SetupVansDecalRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue, { m_RenderWidth, m_RenderHeight }, m_ConfiguredFramesInFlight);
		// 水面 GBuffer Pass：必须在 SetupVansDeferredRenderPass 之后调用，依赖已创建的深度图像。
		renderPassManager->SetupVansWaterGBufferPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer,
            m_VansVKGraphicsQueue, { m_RenderWidth, m_RenderHeight });
		// 注：水面 descriptor sets 在场景加载时由 VansSceneEnvironmentNodeBuilder::BuildWaterNode 调用 SetupDescriptors 完成。
		if (HasWindowPresentation())
		{
			renderPassManager->SetupVansUIRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue, m_VansVKSurface,
				{
					m_VansVKSurface.m_VansVKSwapChainImageExtent.width,
					m_VansVKSurface.m_VansVKSwapChainImageExtent.height
				}
			);
		}

		PrepareRenderingData();
		SetupTransmissionGlassDescriptors(renderPassManager);

		// Scene loading is deferred: done via LoadSceneForRendering() from the
		// editor after the user selects a project and opens a scene file.
		const VkExtent2D fsrDisplayExtent = CalculateUpscalerOutputExtent();
		if (!EnsureUpscalerOutputImage(fsrDisplayExtent))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize the upscaler output image.");
			return false;
		}
		InitializeEffectiveUpscaler();
		m_UpscalerConfigDirty = false;
		const auto active = m_UpscalerManager.GetEffectiveConfig();
		VANS_LOG("[Upscaler] desired=" << ToString(m_UpscalerManager.GetDesiredConfig().backend)
			<< " effective=" << ToString(active.backend)
			<< " quality=" << ToString(active.quality)
			<< " output=" << fsrDisplayExtent.width << "x" << fsrDisplayExtent.height
			<< " render=" << m_RenderWidth << "x" << m_RenderHeight
			<< " mipBias=" << GetTemporalUpscaleMipBias());
		renderPassManager->SetupVansDisplayPostProcessPass(
			m_VansVKLogicDevice,
			m_UpscalerOutputImage,
			fsrDisplayExtent);

		// Scene UI composites over the display-processed image.
		renderPassManager->SetupVansSceneUIRenderPass(
			m_VansVKLogicDevice,
			m_VansVKPhysicalDevice,
			renderPassManager->GetFinalDisplayColor().GetImageView(),
			fsrDisplayExtent);

		// RuntimeUI frontend initialization is performed by the application on
		// Main after this RT setup has published readiness. This backend only
		// records and tears down renderer-side Noesis work.
		return true;
	}

	void VansVKDevice::BuildCurrentRenderFramePlan(VansRenderPassManager* renderPassManager)
	{
		VANS_PROFILE_SCOPE("Render::BuildRenderFramePlan", Vans::ProfileCategory::RenderPrepare);
		(void)renderPassManager;

		CurrentFrameContext().swapchainImageIndex = m_SwapChainImageIndex;
		BindFrameSyncResources(CurrentFrameSlot());
		CurrentFrameContext().frameSubmitSucceeded = true;
		m_CurrentRenderSceneSnapshot.features.usesUnifiedTransparency = m_TransparencyFrameActive;
        m_CurrentRenderSceneSnapshot.features.usesResolvedTemporalSurfaces=UsesTemporalSurfaceOutputs();
        m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI=
            m_CurrentRenderSceneSnapshot.gi.settings.mode==VansGIMode::FixedWorldDDGI;

		VansRenderPassCatalog::BuildCompatibilityFramePlan(
			m_CurrentFramePlan,
			m_CurrentRenderSceneSnapshot.features,
			CurrentFrameContext().frameNumber,
			m_AsyncComputeEnabled);

		const uint64_t topologyHash = BuildRenderFramePlanTopologyHash(m_CurrentFramePlan);
		const bool topologyChanged =
			!m_HasCompiledRenderGraphTopology ||
			topologyHash != m_CurrentRenderGraphTopologyHash;

		if (topologyChanged)
		{
			m_CurrentRenderGraphTopologyHash = topologyHash;
			++m_CurrentRenderGraphTopologyRevision;
			m_HasCompiledRenderGraphTopology = true;

			m_CurrentCompiledRenderGraph = VansRenderGraphCompiler::CompileFramePlan(m_CurrentFramePlan);
			std::vector<std::string> asyncCatalogErrors;
			if (!VansRenderPassCatalog::AuditAsyncMigrationContracts(asyncCatalogErrors))
			{
				for (const std::string& error : asyncCatalogErrors)
					m_CurrentCompiledRenderGraph.errors.emplace_back("Async catalog audit: " + error);
			}
			m_CurrentBarrierPlan = VansRenderGraphBarrierPlanner::BuildBarrierPlan(m_CurrentCompiledRenderGraph);
			m_CurrentVulkanSyncPlan = VansRenderGraphVulkanSyncMapper::BuildSyncPlan(m_CurrentBarrierPlan);

			std::vector<std::string> requiredFeatures;
			std::vector<std::string> conditionallyDisabledFeatures;
			VansRenderPassCatalog::GetPreservedFeatureAuditList(
				m_CurrentRenderSceneSnapshot.features,
				requiredFeatures,
				conditionallyDisabledFeatures);
			m_CurrentFeatureAudit = VansRenderFeatureAuditor::AuditFramePlan(
				m_CurrentFramePlan,
				requiredFeatures,
				conditionallyDisabledFeatures);
		}
		else
		{
			RebindCompiledRenderGraphPassDescs(m_CurrentCompiledRenderGraph, m_CurrentFramePlan);
			RefreshRenderGraphFrameNumbers(
				CurrentFrameContext().frameNumber,
				m_CurrentCompiledRenderGraph,
				m_CurrentBarrierPlan,
				m_CurrentVulkanSyncPlan);
		}

		m_CurrentRenderGraphDiagnostics.available = m_HasCompiledRenderGraphTopology;
		m_CurrentRenderGraphDiagnostics.compiledGraphValid = m_CurrentCompiledRenderGraph.IsValid();
		m_CurrentRenderGraphDiagnostics.featureAuditPassed = m_CurrentFeatureAudit.Passed();
		m_CurrentRenderGraphDiagnostics.framePlanPassCount =
			static_cast<uint32_t>(m_CurrentFramePlan.GetPassCount());
		m_CurrentRenderGraphDiagnostics.compiledResourceCount =
			static_cast<uint32_t>(m_CurrentCompiledRenderGraph.resources.size());
		m_CurrentRenderGraphDiagnostics.barrierDependencyCount =
			static_cast<uint32_t>(m_CurrentBarrierPlan.dependencies.size());
		m_CurrentRenderGraphDiagnostics.topologyRevision = m_CurrentRenderGraphTopologyRevision;
		m_CurrentRenderGraphDiagnostics.topologyHash = m_CurrentRenderGraphTopologyHash;
		m_CurrentRenderGraphDiagnostics.compiledFrameNumber = CurrentFrameContext().frameNumber;
		m_CurrentRenderGraphDebugSummary.clear();
		m_CurrentRenderGraphDebugSummaryRevision = 0;

		if (!m_CurrentCompiledRenderGraph.IsValid() || !m_CurrentFeatureAudit.Passed())
		{
			static bool loggedRenderGraphCompatibilityError = false;
			if (!loggedRenderGraphCompatibilityError)
			{
				loggedRenderGraphCompatibilityError = true;
				for (const auto& error : m_CurrentCompiledRenderGraph.errors)
				{
					VANS_LOG_ERROR("RenderGraph compatibility compile error: " << error);
				}
				for (const auto& missingFeature : m_CurrentFeatureAudit.missingFeatures)
				{
					VANS_LOG_ERROR("RenderGraph compatibility audit missing preserved feature: " << missingFeature);
				}
				VANS_LOG_ERROR("RenderGraph compatibility debug summary:\n" << GetCurrentRenderGraphDebugSummary());
			}
		}
	}

	const std::string& VansVKDevice::GetCurrentRenderGraphDebugSummary() const
	{
		if (m_CurrentRenderGraphDebugSummaryRevision == m_CurrentRenderGraphTopologyRevision &&
			!m_CurrentRenderGraphDebugSummary.empty())
		{
			return m_CurrentRenderGraphDebugSummary;
		}

		m_CurrentRenderGraphDebugSummary =
			VansRenderGraphDebugDumper::BuildFramePlanSummary(m_CurrentFramePlan)
			+ VansRenderGraphDebugDumper::BuildCompiledGraphSummary(m_CurrentCompiledRenderGraph)
			+ VansRenderGraphDebugDumper::BuildBarrierPlanSummary(m_CurrentBarrierPlan)
			+ VansRenderGraphVulkanSyncDebugDumper::BuildSyncPlanSummary(m_CurrentVulkanSyncPlan)
			+ VansRenderGraphDebugDumper::BuildFeatureAuditSummary(m_CurrentFeatureAudit);
		m_CurrentRenderGraphDebugSummaryRevision = m_CurrentRenderGraphTopologyRevision;
		return m_CurrentRenderGraphDebugSummary;
	}

	void VansVKDevice::EnqueueDeferredDelete(std::function<void()> destroy)
	{
		VansDeferredDeleteQueue& deleteQueue = CurrentDeferredDeleteQueue();
		deleteQueue.Enqueue(std::move(destroy));
		CurrentFrameContext().pendingDeferredDeleteCount =
			static_cast<uint64_t>(deleteQueue.Size());
	}

	void VansVKDevice::RetireAfterCurrentFrame(std::function<void()> destroy)
	{
		VANS_ASSERT_RENDER_THREAD();
		EnqueueDeferredDelete(std::move(destroy));
	}

	bool VansVKDevice::DrainDeferredDeletesAfterDeviceIdle()
	{
		if (!WaitForDevice() && !m_DeviceLost)
			return false;

		// Releasing one retired owner can enqueue another retirement. Drain to a
		// fixed point while the device is idle, including inactive ring slots.
		constexpr uint32_t kMaxDrainPasses = 64;
		uint64_t flushedCount = 0;
		for (uint32_t pass = 0; pass < kMaxDrainPasses; ++pass)
		{
			bool hadPendingDeletes = false;
			auto flushQueue = [&hadPendingDeletes, &flushedCount](VansDeferredDeleteQueue& queue)
			{
				const uint64_t count = static_cast<uint64_t>(queue.Size());
				if (count == 0)
					return;
				hadPendingDeletes = true;
				flushedCount += count;
				queue.Flush();
			};

			for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
				flushQueue(slot.deferredDeletes);

			if (!hadPendingDeletes)
			{
				CurrentFrameContext().lastDeferredDeleteFlushCount = flushedCount;
				CurrentFrameContext().pendingDeferredDeleteCount = 0;
				return true;
			}
		}

		CurrentFrameContext().pendingDeferredDeleteCount = 0;
		for (const VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
			CurrentFrameContext().pendingDeferredDeleteCount +=
				static_cast<uint64_t>(slot.deferredDeletes.Size());
		VANS_LOG_ERROR("[VansVKDevice] Deferred delete drain did not converge after "
			<< kMaxDrainPasses << " passes");
		return false;
	}

	bool VansVKDevice::IsFrameContextRingActive() const
	{
		return m_FrameContextRingResourcesReady;
	}

	VansFrameSubmitOrchestrator& VansVKDevice::CurrentFrameSubmitGraph()
	{
		return CurrentFrameSlot().submitGraph;
	}

	VansVKDevice::VansFrameContextRingSlot& VansVKDevice::CurrentFrameSlot()
	{
		return IsFrameContextRingActive() && m_ActiveFrameContextSlot != nullptr
			? *m_ActiveFrameContextSlot : m_FrameContextRingSlots[0];
	}

	const VansVKDevice::VansFrameContextRingSlot& VansVKDevice::CurrentFrameSlot() const
	{
		return IsFrameContextRingActive() && m_ActiveFrameContextSlot != nullptr
			? *m_ActiveFrameContextSlot : m_FrameContextRingSlots[0];
	}

	VansFrameContext& VansVKDevice::CurrentFrameContext()
	{
		return CurrentFrameSlot().frameContext;
	}

	const VansFrameContext& VansVKDevice::CurrentFrameContext() const
	{
		return CurrentFrameSlot().frameContext;
	}

	VansVKDevice::VansAsyncFrameCommands& VansVKDevice::CurrentAsyncFrameCommands()
	{
		return CurrentFrameSlot().asyncCommands;
	}

	VansVKCommandBuffer& VansVKDevice::CurrentGraphicsCommandBuffer()
	{
		return CurrentFrameSlot().graphicsCommandBuffer;
	}

	const VansVKCommandBuffer& VansVKDevice::CurrentGraphicsCommandBuffer() const
	{
		return CurrentFrameSlot().graphicsCommandBuffer;
	}

	VansDeferredDeleteQueue& VansVKDevice::CurrentDeferredDeleteQueue()
	{
		return CurrentFrameSlot().deferredDeletes;
	}

	void VansVKDevice::RecordOverlaySampledImage(VkImage image, VkImageLayout layout, VkPipelineStageFlags stages, VkAccessFlags access, bool write)
	{
		VANS_ASSERT_RENDER_THREAD();
		if (image == VK_NULL_HANDLE)
			return;
		const auto found = std::find_if(m_OverlaySampledImages.begin(), m_OverlaySampledImages.end(),
			[image](const OverlaySampledImage& resource) { return resource.image == image; });
		if (found == m_OverlaySampledImages.end())
			m_OverlaySampledImages.push_back({ image, layout, stages, access, write });
		else { found->stages |= stages; found->access |= access; found->write |= write; }
	}

	void VansVKDevice::BindFrameSyncResources(VansFrameContextRingSlot& slot)
	{
		m_ActiveFrameContextSlot = &slot;
		VansFrameContext& frame = slot.frameContext;
		const uint32_t imageIndex = frame.swapchainImageIndex;
		frame.imageAcquiredSemaphore = slot.imageAcquiredSemaphore;
		frame.renderFinishedSemaphore =
			imageIndex < m_SwapchainImageRenderFinishedSemaphores.size()
			? m_SwapchainImageRenderFinishedSemaphores[imageIndex] : VK_NULL_HANDLE;
		frame.graphicsFence = slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence;
		frame.gtaoFence = slot.asyncCommands.gtao.m_CommandBufferFinishSubmitFence;
		frame.graphicsSSRFence = slot.asyncCommands.graphicsSSR.m_CommandBufferFinishSubmitFence;
		frame.graphicsScreenFence = slot.asyncCommands.graphicsScreen.m_CommandBufferFinishSubmitFence;
		frame.shadowMapsFence = slot.asyncCommands.shadowMaps.m_CommandBufferFinishSubmitFence;
		frame.gbufferFence = slot.asyncCommands.gbuffer.m_CommandBufferFinishSubmitFence;
		frame.gbufferMaterialFence = slot.asyncCommands.gbufferMaterial.m_CommandBufferFinishSubmitFence;
		frame.vegetationFence = slot.asyncCommands.vegetation.m_CommandBufferFinishSubmitFence;
		frame.earlyAuxFence = slot.asyncCommands.earlyAux.m_CommandBufferFinishSubmitFence;
		frame.asyncAtmosphereFence = slot.asyncCommands.asyncAtmosphere.m_CommandBufferFinishSubmitFence;
		frame.asyncHZBFence = slot.asyncCommands.asyncHZB.m_CommandBufferFinishSubmitFence;
		frame.giTraceFence = slot.asyncCommands.giTrace.m_CommandBufferFinishSubmitFence;
		frame.giProbeUpdateFence = slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence;
		frame.giDataFence = slot.asyncCommands.giData.m_CommandBufferFinishSubmitFence;
		frame.gtaoRecorded = false;
		frame.graphicsSSRRecorded = false;
		frame.graphicsScreenRecorded = false;
		frame.shadowMapsRecorded = false;
		frame.gbufferRecorded = false;
		frame.gbufferMaterialRecorded = false;
		frame.vegetationRecorded = false;
		frame.earlyAuxRecorded = false;
		frame.asyncAtmosphereRecorded = false;
		frame.atmosphereStaticLutsWritten = false;
		frame.punctualShadowDebugPreviewWritten = false;
		frame.hairDebugPreviewWritten = false;
		frame.fsrReactiveMaskWritten = false;
		frame.fsrTransparencyMaskWritten = false;
		frame.asyncHZBRecorded = false;
		frame.giTraceRecorded = false;
		frame.giProbeUpdateRecorded = false;
		frame.giDataRecorded = false;
		frame.pendingDeferredDeleteCount = static_cast<uint64_t>(slot.deferredDeletes.Size());
	}

	bool VansVKDevice::EnsureFrameContextRingResources()
	{
		if (m_FrameContextRingResourcesReady)
			return true;

		CommandBufferCreateParams params =
		{
			VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
			VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			1
		};

		for (uint32_t i = 0; i < m_ConfiguredFramesInFlight; ++i)
		{
			VansFrameContextRingSlot& slot = m_FrameContextRingSlots[i];
			slot.slotIndex = i;
			if (i != 0 && !slot.graphicsCommandBuffer.CreateVulkanCommandBuffer(*this, m_GraphicsQueueFamilyIndex, params))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to create frame-context-ring graphics command buffer. slot=" << i);
				DestroyFrameContextRingResources();
				return false;
			}
			if ((i != 0 && !CreateVKFence(false, slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence))
				|| !CreateVKSemaphore(slot.imageAcquiredSemaphore))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to create frame-context-ring sync resources. slot=" << i);
				DestroyFrameContextRingResources();
				return false;
			}
			if (i != 0 && !CreateAsyncFrameCommands(slot.asyncCommands))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to create frame-context-ring async command buffers. slot=" << i);
				DestroyFrameContextRingResources();
				return false;
			}
			slot.gpuWorkPending = false;
			slot.frameContext.frameSubmitSucceeded = true;
			slot.submittedWithAsyncCompute = false;
		}

		m_CurrentFrameContextSlotIndex = 0;
		m_ActiveFrameContextSlot = nullptr;
		m_SwapchainImageInFlightFences.assign(
			static_cast<size_t>(m_VansVKSurface.m_VansVKImageCount),
			VK_NULL_HANDLE);
		m_FrameContextRingResourcesReady = true;
		VANS_LOG("[VansVKDevice] Frame-context ring resources initialized. framesInFlight=" << m_ConfiguredFramesInFlight);
		return true;
	}

	bool VansVKDevice::RecreateSwapchainPresentSemaphores()
	{
		std::vector<VkSemaphore> replacements(
			static_cast<size_t>(m_VansVKSurface.m_VansVKImageCount),
			VK_NULL_HANDLE);
		for (VkSemaphore& semaphore : replacements)
		{
			if (!CreateVKSemaphore(semaphore))
			{
				for (VkSemaphore& createdSemaphore : replacements)
					DestroyVKSemaphore(createdSemaphore);
				return false;
			}
		}
		m_SwapchainImageRenderFinishedSemaphores.swap(replacements);
		for (VkSemaphore& semaphore : replacements)
			DestroyVKSemaphore(semaphore);
		return true;
	}

	void VansVKDevice::DestroyFrameContextRingResources()
	{
        m_AcceptedGICaptureIdentity = {};
        rayTracingContext.InvalidateRecordedGIQueueInput();
		if (m_VansVKLogicDevice == VK_NULL_HANDLE)
			return;
		DestroyParallelCommandRecording();

		for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		{
            // 设备丢失时 WaitForDevice 可能未退役提交图；先释放其 fence 引用，
            // 再销毁同步对象。正常帧槽重配仍复用原队列，下一次提交重新绑定 timeline/ledger。
            slot.submitGraph.Shutdown();
            slot.submitGraph.Bind(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_VansVKComputeQueue);
            // 此销毁事务已经等待设备空闲，先退役反馈，再销毁它对应的 fence。
            if (slot.gpuWorkPending)
            {
                rayTracingContext.CompleteGIProbeUpdate(slot.submittedWithAsyncCompute
                    ? slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence
                    : slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
                RetireGIConsumerWork(slot);
            }
			slot.deferredDeletes.Flush();
			slot.projectPreludeSubmit.Shutdown();
			DestroyVKFence(slot.projectPreludeCommandBuffer.m_CommandBufferFinishSubmitFence);
			slot.projectPreludeCommandBuffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
			slot.projectPreludeCompletion = {};
			DestroyVKSemaphore(slot.imageAcquiredSemaphore);
			if (slot.slotIndex != 0)
			{
				DestroyVKFence(slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
				slot.graphicsCommandBuffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
				DestroyAsyncFrameCommands(slot.asyncCommands);
			}
			slot.imageAcquiredSemaphore = VK_NULL_HANDLE;
			slot.gpuWorkPending = false;
			slot.frameContext.frameSubmitSucceeded = true;
			slot.submittedWithAsyncCompute = false;
		}

		m_SwapchainImageInFlightFences.clear();
		m_ActiveFrameContextSlot = nullptr;
		m_FrameContextRingResourcesReady = false;
	}

	bool VansVKDevice::WaitForFrameContextRingSlot(VansFrameContextRingSlot& slot)
	{
		if (slot.projectPreludeSubmit.HasPendingWork())
		{
			if (!slot.projectPreludeSubmit.WaitForCompletion()) return false;
			const auto fence = slot.projectPreludeCommandBuffer.m_CommandBufferFinishSubmitFence;
			if (vkResetFences(m_VansVKLogicDevice, 1, &fence) != VK_SUCCESS) return false;
		}
		const bool hasPendingGraph = slot.submitGraph.HasPendingWork();
		if (slot.gpuWorkPending && !hasPendingGraph)
		{
			slot.frameContext.frameSubmitSucceeded = false;
			VANS_LOG_ERROR("[VansVKDevice] Submitted frame slot has no pending submit graph.");
			return false;
		}
		if (hasPendingGraph && !slot.submitGraph.WaitForCompletion())
		{
			m_DeviceLost = m_DeviceLost || slot.submitGraph.WasDeviceLost();
			slot.frameContext.frameSubmitSucceeded = false;
			return false;
		}
		slot.textureReaderLeases.clear();
		if (m_TextureStreaming)
			m_TextureStreaming->RetireFrameSlot(slot.slotIndex);
        if (!slot.gpuWorkPending && slot.submittedWithAsyncCompute)
        {
            if (!ResetSubmittedAsyncFrameCommands(slot.asyncCommands) || !slot.graphicsCommandBuffer.ResetCommandBuffer(false)) return false;
            slot.submittedWithAsyncCompute = false;
        }
		if (!slot.gpuWorkPending)
		{
			if (!ResetSecondaryCommandBuffersIfNeeded(slot))
				return false;
			const uint64_t flushCount = static_cast<uint64_t>(slot.deferredDeletes.Size());
			slot.deferredDeletes.Flush();
			if (flushCount > 0)
				slot.frameContext.lastDeferredDeleteFlushCount = flushCount;
			slot.frameContext.pendingDeferredDeleteCount =
				static_cast<uint64_t>(slot.deferredDeletes.Size());
			return true;
		}

		const VkFence fence = slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence;
		// 提交图已等待所有实际提交的 Fence；先发布 GI 反馈，再重置本槽。
        RetireGIConsumerWork(slot);
		Vans::VansGpuProfiler::Get().MarkSubmittedFrameRetired(slot.profilerFrameIndex);
		slot.profilerFrameIndex = UINT64_MAX;
		rayTracingContext.CompleteGIProbeUpdate(slot.submittedWithAsyncCompute
			? slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence : fence);
		const VkResult resetResult = VansGraphics::vkResetFences(m_VansVKLogicDevice, 1, &fence);
		if (resetResult != VK_SUCCESS)
		{
			m_DeviceLost = m_DeviceLost || resetResult == VK_ERROR_DEVICE_LOST;
			slot.frameContext.frameSubmitSucceeded = false;
			VANS_LOG_ERROR("[VansVKDevice] Failed to reset retired frame slot fence. VkResult="
				<< static_cast<int>(resetResult));
			return false;
		}

		// 所有已提交节点的 Fence signal 都已完成，才能重置全部辅助 Fence/CB。
		slot.gpuWorkPending = false;

		if (!slot.graphicsCommandBuffer.ResetCommandBuffer(false))
		{
			slot.frameContext.frameSubmitSucceeded = false;
			return false;
		}
		if (slot.submittedWithAsyncCompute &&
			!ResetSubmittedAsyncFrameCommands(slot.asyncCommands))
		{
			slot.frameContext.frameSubmitSucceeded = false;
			return false;
		}
		if (!ResetSecondaryCommandBuffersIfNeeded(slot))
		{
			slot.frameContext.frameSubmitSucceeded = false;
			return false;
		}

		const uint64_t flushCount = static_cast<uint64_t>(slot.deferredDeletes.Size());
		slot.deferredDeletes.Flush();
		if (flushCount > 0)
			slot.frameContext.lastDeferredDeleteFlushCount = flushCount;
		slot.frameContext.pendingDeferredDeleteCount =
			static_cast<uint64_t>(slot.deferredDeletes.Size());
		slot.frameContext.frameSubmitSucceeded = true;
		slot.submittedWithAsyncCompute = false;
		for (VkFence& imageFence : m_SwapchainImageInFlightFences)
		{
			if (imageFence == fence)
				imageFence = VK_NULL_HANDLE;
		}
		return true;
	}

	void VansVKDevice::RecordSubmittedFrameDepth()
	{
		uint32_t submittedNotRetired = 0;
		for (const VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
			submittedNotRetired += slot.gpuWorkPending ? 1u : 0u;

		const uint32_t previousPeak = m_ObservedSubmittedFramePeak.load(std::memory_order_relaxed);
		if (submittedNotRetired > previousPeak)
		{
			m_ObservedSubmittedFramePeak.store(submittedNotRetired, std::memory_order_release);
			VANS_LOG("[VansVKDevice] Submitted GPU frames not retired peak="
				<< submittedNotRetired << ", configured=" << m_ConfiguredFramesInFlight);
		}
	}

	bool VansVKDevice::ApplyCommandRecordingSettings(
		bool parallelEnabled,
		uint32_t framesInFlight,
		bool asyncComputeEnabled)
	{
		if (!VansCommandRecordingConfig::ValidFramesInFlight(framesInFlight))
		{
			VANS_LOG_ERROR("[VansVKDevice] Invalid framesInFlight=" << framesInFlight);
			return false;
		}
		if (framesInFlight > 1 && m_VansVKLogicDevice != VK_NULL_HANDLE &&
			(m_Features12.timelineSemaphore != VK_TRUE || !m_FrameQueueTimelines.IsReady()))
		{
			VANS_LOG_ERROR("[VansVKDevice] Two GPU frames require timeline semaphore support.");
			return false;
		}
		if (m_SwapchainAcquireState != SwapchainAcquireState::None)
		{
			const VkExtent2D extent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
			if (!OnWindowResize(extent.width, extent.height))
				return false;
		}
		const bool ringResourcesNeedChange =
			m_ConfiguredFramesInFlight != framesInFlight ||
			!m_FrameContextRingResourcesReady;
		const uint32_t previousFramesInFlight = m_ConfiguredFramesInFlight;
		const bool asyncStateNeedsChange =
			m_AsyncComputeRequested != asyncComputeEnabled;
		if ((ringResourcesNeedChange || asyncStateNeedsChange) &&
			m_VansVKLogicDevice != VK_NULL_HANDLE && !WaitForDevice())
		{
			return false;
		}
		// FidelityFX advances its Vulkan resource-view ring once per dispatch.
		// Reactive-mask generation and upscaling therefore need independent
		// contexts when two host frames can be recorded before GPU retirement.
		const bool fsrConcurrencyChanged = m_FSREnabled &&
			framesInFlight != previousFramesInFlight;
		if (fsrConcurrencyChanged &&
			!m_FSRController.ConfigureFrameConcurrency(framesInFlight))
		{
			// A failed SDK destruction can leave its context partially released.
			// Keep the old frame ring and rebuild the output through the normal
			// upscaler configuration path before the settings transaction returns.
			VANS_LOG_ERROR("[VansVKDevice] Failed to configure FSR frame concurrency.");
			return false;
		}
		auto* renderPassManager = VansRenderPassManager::GetInstance();
		const VansRenderPassManager::FrameTargetCounts previousTargets =
			renderPassManager != nullptr ? renderPassManager->GetFrameTargetCounts()
				: VansRenderPassManager::FrameTargetCounts{};
		const auto rollbackFrameTargetGrowth = [&]()
		{
			if (fsrConcurrencyChanged &&
				!m_FSRController.ConfigureFrameConcurrency(previousFramesInFlight))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to restore FSR frame concurrency after allocation failure.");
			}
			if (renderPassManager != nullptr)
				renderPassManager->ShrinkFrameTargetsAtIdle(previousTargets,
					m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue);
		};
		if (renderPassManager != nullptr &&
			!renderPassManager->GrowFrameTargetsAtIdle(framesInFlight,
				m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue))
		{
			rollbackFrameTargetGrowth();
			return false;
		}
		if (!ApplyFrameContextRingStateAtIdle(framesInFlight))
		{
			rollbackFrameTargetGrowth();
			return false;
		}
		if (renderPassManager != nullptr)
			renderPassManager->ShrinkFrameTargetsAtIdle(framesInFlight,
				m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue);
		if (previousTargets.hair != 0u && previousTargets.hair != framesInFlight)
			UpdateHairFrameTargetDescriptors(renderPassManager);
		if (previousTargets.opaqueSceneColor != 0u &&
			previousTargets.opaqueSceneColor != framesInFlight)
			UpdateTransmissionGlassDescriptors(renderPassManager);
		if (previousTargets.decal != 0u && previousTargets.decal != framesInFlight && m_Scene != nullptr)
			m_Scene->MarkRenderNodeDescriptorSetsDirty();
		if (previousTargets.gbuffer != 0u && previousTargets.gbuffer != framesInFlight)
			ResetFeatureDescriptorSets();
		m_EnableParallelCommandRecording = parallelEnabled;
		if (asyncStateNeedsChange)
			ApplyAsyncComputeStateAtIdle(asyncComputeEnabled);
		if (ringResourcesNeedChange || asyncStateNeedsChange)
			m_ObservedSubmittedFramePeak.store(0, std::memory_order_release);
		return true;
	}

	bool VansVKDevice::ApplyFrameContextRingStateAtIdle(uint32_t framesInFlight)
	{
		const uint32_t previousFramesInFlight = m_ConfiguredFramesInFlight;
		if (previousFramesInFlight == framesInFlight && m_FrameContextRingResourcesReady)
			return true;

		if (m_FrameContextRingResourcesReady)
			DestroyFrameContextRingResources();
		m_ConfiguredFramesInFlight = framesInFlight;
		if (!EnsureFrameContextRingResources())
		{
			m_ConfiguredFramesInFlight = previousFramesInFlight;
			if (!EnsureFrameContextRingResources())
				VANS_LOG_ERROR("[VansVKDevice] Failed to restore previous frame-context resources after allocation failure.");
			else
				BindFrameSyncResources(m_FrameContextRingSlots[0]);
			VANS_LOG_ERROR("[VansVKDevice] Frame-context resource initialization failed; previous configuration requested.");
			return false;
		}
		BindFrameSyncResources(m_FrameContextRingSlots[0]);
		return true;
	}

	bool VansVKDevice::BeginFrameContextRingFrame()
	{
        m_AcceptedGICaptureIdentity = {};
        rayTracingContext.InvalidateRecordedGIQueueInput();
		{
			VANS_PROFILE_SCOPE("Vulkan::PrepareFrameContext.Resources", Vans::ProfileCategory::RenderPrepare);
			if (!EnsureFrameContextRingResources())
			{
				m_ActiveFrameContextSlot = nullptr;
				m_FrameContextRingSlots[0].frameContext.frameSubmitSucceeded = false;
				m_FrameContextRingSlots[0].frameContext.surfaceResizeRequired = false;
				return false;
			}
		}

		VansFrameContextRingSlot& slot = m_FrameContextRingSlots[m_CurrentFrameContextSlotIndex % m_ConfiguredFramesInFlight];
		m_ActiveFrameContextSlot = &slot;
		slot.frameContext.frameSubmitSucceeded = false;
		slot.frameContext.surfaceResizeRequired = false;
		if (m_SwapchainAcquireState != SwapchainAcquireState::None)
		{
			const VkExtent2D extent = m_VansVKSurface.m_VansVKSwapChainImageExtent;
			if (!OnWindowResize(extent.width, extent.height))
			{
				slot.frameContext.surfaceResizeRequired = true;
				return false;
			}
		}
		{
			VANS_PROFILE_SCOPE("Vulkan::RetireSlot.BeforeAcquire", Vans::ProfileCategory::VulkanSubmit);
			if (!WaitForFrameContextRingSlot(slot))
				return false;
		}
		slot.projectPreludeCompletion = {};
        slot.submitGraph.Reset();
		m_OverlaySampledImages.clear();
		if (m_SwapchainImageInFlightFences.size() != m_VansVKSurface.m_VansVKImageCount ||
			m_SwapchainImageRenderFinishedSemaphores.size() != m_VansVKSurface.m_VansVKImageCount)
		{
			slot.frameContext.frameSubmitSucceeded = false;
			VANS_LOG_ERROR("[VansVKDevice] Swapchain image sync resources do not match the current swapchain.");
			return false;
		}

		slot.frameContext.frameNumber = ++m_RenderFrameNumber;
		slot.frameContext.frameSubmitSucceeded = true;
		slot.submittedWithAsyncCompute = false;

		if (!HasWindowPresentation())
		{
			// The host consumes renderer-owned output; no WSI image, acquire or
			// window-size dependency participates in this frame's GPU submission.
			BindFrameSyncResources(slot);
			ResetFrameStageUploadAllocator();
			return true;
		}

		VkResult acquireResult = VK_ERROR_INITIALIZATION_FAILED;
		{
			VANS_PROFILE_SCOPE("Vulkan::AcquireSwapchainImage", Vans::ProfileCategory::CommandRecord);
			acquireResult = m_VansVKSurface.AcquireVulkanSwapChainImage(
				m_VansVKLogicDevice,
				slot.frameContext.swapchainImageIndex,
				slot.imageAcquiredSemaphore);
		}
		if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR)
		{
			m_DeviceLost = m_DeviceLost || acquireResult == VK_ERROR_DEVICE_LOST;
			slot.frameContext.frameSubmitSucceeded = false;
			slot.frameContext.surfaceResizeRequired = acquireResult == VK_ERROR_OUT_OF_DATE_KHR;
			if (slot.frameContext.surfaceResizeRequired)
				VANS_LOG("[VansVKDevice] Swapchain image is out of date; requesting surface resize.");
			else
				VANS_LOG_ERROR("[VansVKDevice] Swapchain image acquisition failed. VkResult=" << static_cast<int>(acquireResult));
			return false;
		}
		m_SwapchainAcquireState = SwapchainAcquireState::AwaitingGpuWait;
		m_AcquiredFrameContextSlotIndex = slot.slotIndex;
		if (slot.frameContext.swapchainImageIndex >= m_VansVKSurface.m_VansVKImageCount)
		{
			slot.frameContext.frameSubmitSucceeded = false;
			VANS_LOG_ERROR("[VansVKDevice] Acquired swapchain image index is out of range.");
			return false;
		}
		const VkFence imageFence = m_SwapchainImageInFlightFences[slot.frameContext.swapchainImageIndex];
		if (imageFence != VK_NULL_HANDLE)
		{
			bool ownerFound = false;
			for (VansFrameContextRingSlot& pendingSlot : m_FrameContextRingSlots)
			{
				if (pendingSlot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence == imageFence)
				{
					ownerFound = true;
					if (!WaitForFrameContextRingSlot(pendingSlot))
					{
						slot.frameContext.frameSubmitSucceeded = false;
						return false;
					}
					break;
				}
			}
			if (!ownerFound)
			{
				slot.frameContext.frameSubmitSucceeded = false;
				VANS_LOG_ERROR("[VansVKDevice] Acquired swapchain image references an unknown frame fence.");
				return false;
			}
		}

		{
			VANS_PROFILE_SCOPE("Vulkan::PrepareFrameContext.Bind", Vans::ProfileCategory::RenderPrepare);
			m_SwapChainImageIndex = slot.frameContext.swapchainImageIndex;
			BindFrameSyncResources(slot);
			ResetFrameStageUploadAllocator();
		}
		return true;
	}

	bool VansVKDevice::SubmitProjectRenderPrelude()
	{
		const auto& input = m_CurrentRenderSceneSnapshot.projectPasses;
		if (!input.configuration || input.configuration->passes.empty())
		{
			m_ProjectRenderPassRuntime.Release(*this);
			return true;
		}
		auto& slot = CurrentFrameSlot();
		auto& command = slot.projectPreludeCommandBuffer;
		if (!command.GetVKCommandBuffer())
		{
			CommandBufferCreateParams params{};
			params.pool_params = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			params.commandbuffer_level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			params.commandbuffer_count = 1;
			if (!command.CreateVulkanCommandBuffer(*this, m_QueueCapabilities.graphicsFamily, params) ||
				!CreateVKFence(false, command.m_CommandBufferFinishSubmitFence))
			{
				command.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
				return false;
			}
			slot.projectPreludeSubmit.Bind(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_VansVKComputeQueue);
			slot.projectPreludeSubmit.SetQueueTimelines(&m_FrameQueueTimelines);
			slot.projectPreludeSubmit.SetCrossFrameResourceLedger(&m_CrossFrameResourceLedger);
		}
		if (!command.ResetCommandBuffer(false)) return false;
		std::string error;
		if (!m_ProjectRenderPassRuntime.Record(*this, *m_Scene, input, command, slot.slotIndex,
			GetEffectiveFramesInFlight(), {m_RenderWidth,m_RenderHeight}, m_CurrentRenderSceneSnapshot.sceneEpoch, error))
		{
			m_ProjectRenderPassRuntime.ResolveSubmission(false);
			command.ResetCommandBuffer(false);
			VANS_LOG_ERROR("[ProjectRenderPass] Frame rejected; built-in rendering continues: " << error);
			return true;
		}
		if (!m_ProjectRenderPassRuntime.HasRecordedWork()) return true;
		slot.projectPreludeSubmit.Reset();
		VansFrameSubmitNode prelude;
		prelude.name = VansFrameSubmitNodeNames::BeforeBuiltInRender;
		prelude.commandBuffers = {command.GetVKCommandBuffer()};
		prelude.resources = m_ProjectRenderPassRuntime.RecordedResources();
		prelude.fence = command.m_CommandBufferFinishSubmitFence;
		slot.projectPreludeSubmit.AddNode(std::move(prelude));
		const bool submitted = slot.projectPreludeSubmit.Execute();
		m_ProjectRenderPassRuntime.ResolveSubmission(submitted);
		if (!submitted)
		{
			m_DeviceLost = m_DeviceLost || slot.projectPreludeSubmit.WasDeviceLost();
			VANS_LOG_ERROR("[ProjectRenderPass] Submission failed: " << slot.projectPreludeSubmit.GetLastError());
			return false;
		}
		const auto point = slot.projectPreludeSubmit.GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::BeforeBuiltInRender);
		if (!point) return false;
		slot.projectPreludeCompletion = *point;
		return true;
	}

    bool VansVKDevice::RecordWaterPreCompute(VansVKCommandBuffer& command)
    {
        auto* water=m_Scene->GetWaterSystem();if(!water)return true;
        {
            VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Water Pre-Compute");
            auto* materials=m_Scene->GetMaterialManager();
            auto* hzb=materials ? materials->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_RESULT) : nullptr;
            if(hzb)water->EnsureSSRDescriptorSet(&hzb->GetImage());
            water->DispatchWaterThicknessCS(command);water->DispatchRefractionCS(command);
            water->DispatchWaterVolumeCS(command);water->DispatchWaterVolumeFilterCS(command);
        }
        water->DispatchWaterSSR(command);return true;
    }

    void VansVKDevice::RecordPostDepthTransparency(VansRenderPassManager* passes, VansVKCommandBuffer& command)
    {
        const bool isolatedDebug = IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
        const auto frameSlot = static_cast<int>(GetFrameResourceSlot());
        const auto gbufferSlot = static_cast<int>(GetCurrentGBufferTargetSlot());

        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TransparencyRawCapture,
            [&]() { RecordTransparencyRawCapture(passes, command); });
        if (m_TransparencyConfig.enabled)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::RainPrecipitation,
                [&]() { RecordTransparencyRainSource(passes, command); });
        }
        else
        {
            RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::RainPrecipitation,
                "Rain Precipitation Pass", passes, passes->m_VansTransparentPass, command, m_globalRenderStateData,
                [&]()
                {
                    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Rain Precipitation");
                    if (auto* rain = m_Scene->GetRainRenderSystem())
                        rain->Render(command, m_globalRenderStateData);
                }, gbufferSlot);
        }

        std::optional<VansTransparencyResolveParamsGPU> packedHairRegion;
        if (!isolatedDebug && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairVisibility))
        {
            ClearHairVisibilityResources(passes, command);
            RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::HairVisibility,
                "Hair Visibility Pass", passes, passes->GetVansHairVisibilityPass(), command, m_globalRenderStateData,
                [&]() { m_Scene->DrawHairNodes(VansPass::HAIR_VISIBILITY); }, frameSlot);
            PrepareHairVisibilityForLighting(passes, command);
            static const bool packedHairRequested = [] {
                const char* value = std::getenv("FORESTENGINE_HAIR_PACKED_LIGHTING");
                return value && value[0] == '1' && value[1] == '\0';
            }();
            if (packedHairRequested && m_HairLightingDescriptorsReady && m_TransparencyRawCaptureRecorded &&
                m_TransparencyCaptureRegion && m_TransparencyCaptureWorkload.RequiresHairMediaLighting() &&
                m_TransparencyCaptureWorkload.RequiresRadianceQueries() &&
                IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairDepthResolve) &&
                IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairLighting))
            {
                const auto& region = *m_TransparencyCaptureRegion;
                packedHairRegion = VansTransparencyResolveParamsGPU{region.x,region.y,region.width,region.height,0u,0u,0u,0u};
                RecordHairMediaPrefix(passes, command, *packedHairRegion, true);
            }
            RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::HairDepthResolve,
                "Hair Depth Resolve Pass", passes, passes->GetVansHairDepthResolvePass(), command, m_globalRenderStateData,
                [&]() {
                    DrawHairFullscreen(command, packedHairRegion ? "HairPackedDepthResolve" : "HairDepthResolve",
                        packedHairRegion ? &*packedHairRegion : nullptr);
                }, frameSlot);
        }
        if (!isolatedDebug)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HairLighting,
                [&]() { RecordHairLighting(passes, command, packedHairRegion ? &*packedHairRegion : nullptr); });
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HairDebug,
                [&]() { UpdateHairDebugPreview(passes, command); });
        }

        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::DepthOfFieldPrepare, [&]()
        {
            VkMemoryBarrier sceneColorToPostProcess{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            sceneColorToPostProcess.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            sceneColorToPostProcess.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                {sceneColorToPostProcess});

            UploadPostProcessProfileIfDirty();
            if (!isolatedDebug)
                UpdateDepthOfField(passes, command);

            VkMemoryBarrier postProcessComputeToFragment{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            postProcessComputeToFragment.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            postProcessComputeToFragment.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                {postProcessComputeToFragment});
        });

        if (!isolatedDebug)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TransparentSceneColorPrepare,
                [&]() { PrepareSceneColorForTransparentPass(passes, command); });
        }
        RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::TransparentPostProcess,
            "Transparent PostProcess Pass", passes, passes->m_VansTransparentPass, command, m_globalRenderStateData,
            [&]() { DrawSceneTransparentPost(passes, command); }, gbufferSlot);
        RecordTransparencyScene(passes, command);
    }

	void VansVKDevice::Rendering()
	{
        m_CascadeShadowReuseRead=false;m_CascadeShadowReuseWritten=false;m_WorldShadowWritten=false;
		m_TransparencyFrameActive = m_TransparencyFrameRecorded = false;
        m_TemporalSurfaceOutputsRecorded=false;
		VANS_PROFILE_SCOPE("Vulkan::Rendering", Vans::ProfileCategory::CommandRecord);
		if (!BeginFrameContextRingFrame())
			return;
		m_pActiveCommandBuffer = &CurrentGraphicsCommandBuffer();

		if (!m_CurrentRenderSceneSnapshot.sceneReady)
		{
			VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);

			// No scene loaded yet; begin the command buffer so the UI render
			// pass (recorded by DrawEditorWindows) can still be appended.
			// Present() will end the recording and submit.
			if (!CurrentGraphicsCommandBuffer().BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
			{
				CurrentFrameContext().frameSubmitSucceeded = false;
				VANS_LOG_ERROR("[VansVKDevice] Failed to begin main command buffer without scene.");
			}
			return;
		}

		if (!m_HasCurrentRenderView)
		{
			CurrentFrameContext().frameSubmitSucceeded = false;
			VANS_LOG_ERROR("[VansVKDevice] Rendering called without a prepared render-frame view.");
			return;
		}

		VANS_SET_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
		const std::uint32_t frameResourceSlot =
			m_ActiveFrameContextSlot != nullptr ? m_ActiveFrameContextSlot->slotIndex : 0u;
		m_MainOpaqueGpuPrepared=false;
        m_MainOpaqueGpuPreparedCommand=VK_NULL_HANDLE;
        m_MainCameraVisibilityState.SetGpuDrawEnabled(IsMainOpaqueGpuDrivenEnabled());
		{
			VANS_PROFILE_SCOPE("Visibility::PrepareMainCamera", Vans::ProfileCategory::RenderPrepare);
			m_MainCameraVisibilityState.PrepareFrame(
				m_CurrentRenderView,
				m_CurrentRenderSceneSnapshot,
				m_RenderWorld,
				frameResourceSlot,
				CurrentFrameContext().frameNumber);
		}
		const auto& projectConfiguration = m_CurrentRenderSceneSnapshot.projectPasses.configuration;
		if (projectConfiguration && !projectConfiguration->passes.empty())
		{
			VANS_PROFILE_SCOPE("ProjectRenderPass::PrepareObjectFrameData", Vans::ProfileCategory::RenderPrepare);
			m_Scene->PrepareRenderObjectFrameData(m_CurrentRenderSceneSnapshot, m_RenderWorld);
		}
		VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);
		{
			VANS_PROFILE_SCOPE("ProjectRenderPass::SubmitPrelude", Vans::ProfileCategory::VulkanSubmit);
			if (!SubmitProjectRenderPrelude())
			{
				CurrentFrameContext().frameSubmitSucceeded = false;
				return;
			}
		}
		VANS_SET_FRAME_PHASE(VansFramePhase::RenderThreadConsume);
		// GI 重建会替换资源并标记绑定失效，必须先于本帧节点更新。
		if (m_CurrentRenderSceneSnapshot.terrainInteraction.enabled)
		{
			VANS_PROFILE_SCOPE("Vulkan::RefreshTerrainRenderTextureCatalog", Vans::ProfileCategory::RenderPrepare);
			RefreshRuntimeRenderTextureCatalog(false);
		}
		// 否则切换当帧仍会使用上一套已释放的 atlas 和 probe state。
		{
			VANS_PROFILE_SCOPE("GI::ProcessPendingSettings", Vans::ProfileCategory::RenderPrepare);
			ProcessPendingGISettings();
		}
		m_Scene->PrepareRenderBackendData(
			m_CurrentRenderView,
			m_CurrentRenderSceneSnapshot,
			m_RenderWorld);
		m_DrawInstanceArena.BeginFrame(frameResourceSlot);
        if (!m_Scene->BindProjectRenderPassOutputs(frameResourceSlot))
            throw std::runtime_error("Project RenderTexture frame descriptor binding failed.");
		VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);

		auto renderPassManager = VansRenderPassManager::GetInstance();
        std::string transparencyError;
        if (!PrepareTransparencyFrameResources(renderPassManager,transparencyError))
        {
            const auto historyBefore=m_CameraRenderFrameIndex;
            ResolvePreparedFrameHistory(FrameHistoryOutcome::NotSubmitted);
            CurrentFrameContext().frameSubmitSucceeded=false;
            VANS_LOG_ERROR("[Transparency] Frame preparation rejected: " << transparencyError
                << "; cameraHistoryBefore=" << historyBefore << " cameraHistoryAfter=" << m_CameraRenderFrameIndex
                << "; builtInSubmitted=0; presentAttempted=0");
            return;
        }
		BuildCurrentRenderFramePlan(renderPassManager);
        if(auto* vegetation=m_Scene->GetVegetationCollection())
            vegetation->ForEach([&](VansVegetationSystem& system){
                system.PrepareTreeTemporalView(renderPassManager->GetOpaqueTemporalHints(GetCurrentGBufferTargetSlot()).GetImageView(),
                    renderPassManager->GetGBufferFrameTargetGeneration(),GetFrameResourceSlot());
            });


		const auto recordCrowdPreparation = [&](VansVKCommandBuffer& commandBuffer)
		{
			const auto& draws = m_Scene->GetCrowdDraws();
			const auto& crowd = m_CurrentRenderSceneSnapshot.crowd;
			if (draws.empty() || draws.size() != crowd.size())
				return;
			auto* materials = m_Scene->GetMaterialManager();
			auto* hzb = materials->GetRuntimeRenderTexture(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
			if (!hzb)
			{
				VANS_LOG_ERROR("[Crowd] Missing occlusion depth pyramid");
				return;
			}
			auto& image = hzb->GetImage();
			const bool resetHistory = m_CameraRenderFrameIndex == 0 ||
				m_CurrentRenderView.historyReset != VansRenderViewHistoryReset::None;
			for (std::size_t index = 0; index < draws.size(); ++index)
				if (draws[index] && !draws[index]->RecordPrepare(commandBuffer, GetFrameResourceSlot(),
					m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet(),
					image.GetImageView(), image.GetSampler(), static_cast<int>(materials->m_HIZMipCount), resetHistory,
					crowd[index]))
					VANS_LOG_ERROR("[Crowd] Failed to record GPU preparation for representation " << index);
		};

		const auto recordSceneGBuffer = [&](VansVKCommandBuffer& commandBuffer, const char* submitNode)
		{
            PrepareMainOpaqueGpuDraw(renderPassManager,commandBuffer,static_cast<int>(GetCurrentGBufferTargetSlot()));
            ClearOpaqueTemporalHints(*renderPassManager,commandBuffer);
			if (!RecordSceneGBufferParallel(renderPassManager, commandBuffer,
				static_cast<int>(GetCurrentGBufferTargetSlot())))
			{
				RecordFrameGraphicsPassNoGpuScope(
					m_CurrentFramePlan,
					VansRenderPassNames::GBuffer,
					renderPassManager,
					renderPassManager->m_VansGBufferPass,
					commandBuffer,
					m_globalRenderStateData,
					[&]() { DrawSceneGBuffer(renderPassManager, commandBuffer); },
					static_cast<int>(GetCurrentGBufferTargetSlot()));
			}
            if (IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::GBuffer))
            {
                // 发布 RenderPass 已执行的隐式 finalLayout，不能沿用前一帧 reset 的 GENERAL 元数据。
                // 这里只同步结果元数据，不新增 barrier、提交或改变渲染顺序。
                const auto target = GetCurrentGBufferTargetSlot();
                VansVKImage* colors[] = { &renderPassManager->GetNormal(target),
                    &renderPassManager->GetGbuffer0(target), &renderPassManager->GetGbuffer1(target),
                    &renderPassManager->GetGbuffer2(target), &renderPassManager->GetMotionVector(target),
                    &renderPassManager->GetTreeLocalVisibility(target), &renderPassManager->GetTerrainShadowHeightOffset(target) };
                for (auto* color : colors) color->SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                renderPassManager->GetDepth(target).SetTrackedImageLayout(VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            }
            m_RecordedGBufferProducer = {
                submitNode, GetFrameRecordingSerial(), m_CurrentRenderSceneSnapshot.sceneEpoch,
                renderPassManager->GetGBufferFrameTargetGeneration(),
                GetFrameResourceSlot(), GetCurrentGBufferTargetSlot()
            };
		};

		const auto recordTerrainFeedback = [&](VansVKCommandBuffer& commandBuffer)
		{
			RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TerrainRvtFeedback, [&]()
			{
				const auto target = GetCurrentGBufferTargetSlot();
				m_Scene->RecordTerrainRvtFeedback(commandBuffer, GetFrameResourceSlot(),
					renderPassManager->GetGbuffer1(target), renderPassManager->GetGbuffer2(target));
			});
		};

		const auto recordDecalPass = [&](VansVKCommandBuffer& commandBuffer)
		{
			if (!RecordDecalPassParallel(renderPassManager, commandBuffer,
				static_cast<int>(GetFrameResourceSlot())))
			{
				RecordFrameGraphicsPassNoGpuScope(
					m_CurrentFramePlan,
					VansRenderPassNames::Decal,
					renderPassManager,
					renderPassManager->GetVansDecalPass(),
					commandBuffer,
					m_globalRenderStateData,
					[&]()
					{
						m_Scene->DrawTerrainRvtDecalResolve(commandBuffer, m_globalRenderStateData);
						m_Scene->DrawDecalNodes(commandBuffer, m_globalRenderStateData);
					},
					static_cast<int>(GetFrameResourceSlot()));
			}
		};

		const auto recordSkyMotionAndDecals = [&](VansVKCommandBuffer& commandBuffer)
		{
		RecordFrameGraphicsPass(
			m_CurrentFramePlan,
			VansRenderPassNames::SkyMotionVector,
			"Sky Motion Vector Pass",
			renderPassManager,
			renderPassManager->m_VansSkyMotionVectorPass,
			commandBuffer,
			m_globalRenderStateData,
			[&]() { DrawSkyMotionVectorPass(commandBuffer); },
			static_cast<int>(GetCurrentGBufferTargetSlot()));

		RecordFrameGpuStep(
			m_CurrentFramePlan,
			VansRenderPassNames::Decal,
			"Decal Pass",
			commandBuffer.GetVKCommandBuffer(),
			[&]()
			{
				recordDecalPass(commandBuffer);
			});
		};

		const auto recordRawOpaque = [&](VansVKCommandBuffer& commandBuffer)
		{
		RecordFrameGraphicsPass(
			m_CurrentFramePlan,
			VansRenderPassNames::RawOpaqueLighting,
			"Raw Opaque Lighting Pass",
			renderPassManager,
			renderPassManager->GetVansRawOpaqueLightingPass(),
			commandBuffer,
			m_globalRenderStateData,
			[&]() { DrawSceneRawOpaqueLighting(renderPassManager, commandBuffer); },
			static_cast<int>(GetFrameResourceSlot()));
            if (IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::RawOpaqueLighting))
            {
                // RenderPass 的隐式 finalLayout 已生效；后续拷贝不能仍按 UNDEFINED 丢弃这些输出。
                renderPassManager->GetRawOpaqueSceneColor(GetFrameResourceSlot()).SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                renderPassManager->GetDiffuseExitantRadianceHistory().SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
		};

		const auto recordWaterGBuffer = [&](VansVKCommandBuffer& commandBuffer)
		{
		if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot) &&
			IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterGBuffer))
		{
			auto* waterSys = m_Scene->GetWaterSystem();
			if (waterSys != nullptr)
			{
				const glm::vec3 camPos = m_CurrentRenderView.position;
				const glm::mat4 viewMatrix = m_CurrentRenderView.view;
				const glm::mat4 vpMatrix =
					m_CurrentRenderView.projection * viewMatrix;
				glm::vec3 mainLightDir = glm::vec3(0.35f, 1.0f, 0.25f);
				glm::vec3 mainLightColor = glm::vec3(0.0f);
				const auto& dirLights =
					m_CurrentRenderSceneSnapshot.light.directionalLights;
				if (!dirLights.empty())
				{
					mainLightDir = glm::normalize(dirLights[0].m_Direction);
					mainLightColor = glm::max(dirLights[0].m_Color, glm::vec3(0.0f)) *
						(std::max)(dirLights[0].m_Intensity, 0.0f);
				}
				// 水面预览使用渲染帧时间，编辑/暂停状态不冻结；其他系统仍使用游戏时间。
				const float waterDelta = static_cast<float>(
					m_CurrentRenderTiming.renderDeltaSeconds);
				waterSys->Update(waterDelta, camPos, viewMatrix,
					vpMatrix,
                        mainLightDir, mainLightColor);
				RecordFrameGpuStep(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterWaveCompute,
					"Water Wave Compute",
					commandBuffer.GetVKCommandBuffer(),
					[&]()
					{
						waterSys->UpdateWaveSimulation(
							commandBuffer, waterDelta);
					});
				RecordFrameGraphicsPass(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterGBuffer,
					"Water GBuffer Pass",
					renderPassManager,
					renderPassManager->GetVansWaterGBufferPass(),
					commandBuffer,
					m_globalRenderStateData,
					[&]() { m_Scene->DrawWaterGBufferNode(); },
					static_cast<int>(GetCurrentGBufferTargetSlot()));
			}
		}
		};

		if (!m_AsyncComputeEnabled)
		{
			VansVKCommandBuffer& frameGraphicsCommandBuffer = CurrentGraphicsCommandBuffer();
			m_pActiveCommandBuffer = &frameGraphicsCommandBuffer;
			// Original single-submit path.
			{
				VANS_PROFILE_SCOPE("Vulkan::BeginCommandBuffer", Vans::ProfileCategory::CommandRecord);
				if (!frameGraphicsCommandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin main graphics command buffer.");
					return;
				}
			}
			VkCommandBuffer cmd = frameGraphicsCommandBuffer.GetVKCommandBuffer();

			// 前置上传与植被同属本帧 GPU 工作，必须在录制它们之前开启采样。
#if VANS_PROFILER_ENABLED
			Vans::VansGpuProfiler::Get().BeginQueue(cmd,Vans::VansGpuQueueLane::Graphics);
#endif
			{
			VANS_GPU_SCOPE(cmd,"Graphics Frame Preparation");
			// Record video texture uploads into the main graphics submission.
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::VideoTextureUpload,
				[&]() { m_Scene->RecordFrameUploads(
					frameGraphicsCommandBuffer, GetFrameResourceSlot(), m_CurrentRenderSceneSnapshot, m_GILightingContentChanges); });
			if (m_TextureStreaming)
				m_TextureStreaming->RecordUploads(frameGraphicsCommandBuffer, GetFrameResourceSlot());

			// Upload cloth simulation results from staging buffers to device-local vertex buffers
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::ClothVertexUpload,
				[&]()
				{
					VANS_PROFILE_SCOPE("Vulkan::RecordClothVertexUploads", Vans::ProfileCategory::CommandRecord);
					m_Scene->RecordClothVertexUploads(
						frameGraphicsCommandBuffer,
						m_CurrentRenderSceneSnapshot);
				});

			// Dispatch vegetation bone-sim + skinning compute passes
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::VegetationCompute,
				[&]()
				{
					VANS_PROFILE_SCOPE("Vulkan::RecordVegetationCompute", Vans::ProfileCategory::CommandRecord);
					m_Scene->RecordVegetationCompute(frameGraphicsCommandBuffer);
				});
			}
			RecordFrameGpuStep(
				m_CurrentFramePlan,
				VansRenderPassNames::MainCameraHiZCull,
				"Main Camera HiZ Cull",
				cmd,
				[&]() { UpdateMainCameraHiZCull(renderPassManager, frameGraphicsCommandBuffer); });
			recordCrowdPreparation(frameGraphicsCommandBuffer);

			{
				VANS_GPU_SCOPE(cmd, "Shadow Pass");
				const int cascadeCount = static_cast<int>(kVansRenderBootstrapSettings.cascadeCount);
				for (int cascade = 0; cascade < cascadeCount; ++cascade)
				{
					m_globalRenderStateData.cascadeIndex = cascade;
					RecordFrameStep(
						m_CurrentFramePlan,
						VansRenderPassNames::CascadeShadow,
						[&]()
						{
							// Keep cascade shadow inline until every caster path is audited for
							// parallel recording; incorrect shadow maps create visible artifacts.
							RecordFrameGraphicsPass(
								m_CurrentFramePlan,
								VansRenderPassNames::CascadeShadow,
								CascadeShadowGpuScopes[cascade],
								renderPassManager,
								renderPassManager->m_VansShadowPass,
								frameGraphicsCommandBuffer,
								m_globalRenderStateData,
								[&]() { DrawShadowMap(renderPassManager, cmd); },
								cascade);
						});
				}
				m_globalRenderStateData.cascadeIndex = -1;
			}
            RecordFrameStep(m_CurrentFramePlan,VansRenderPassNames::WorldShadowCache,[&]() { RecordWorldShadowCache(renderPassManager,frameGraphicsCommandBuffer); });

			for (uint32_t atlasIndex = 0; atlasIndex < VANS_PUNCTUAL_SHADOW_ATLAS_COUNT; ++atlasIndex)
			{
				if (!HasPunctualShadowJobsForAtlas(m_CurrentRenderSceneSnapshot, atlasIndex))
					continue;
				RecordFrameGraphicsPass(
					m_CurrentFramePlan,
					VansRenderPassNames::PunctualShadow,
					"Punctual light Shadow Pass",
					renderPassManager,
					renderPassManager->m_VansPunctualShadowPass,
					frameGraphicsCommandBuffer,
					m_globalRenderStateData,
					[&]() { DrawPunctualShadowMap(atlasIndex); },
					static_cast<int>(atlasIndex));
			}

			RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SurfaceWeatherRipple,
				[&]()
				{
					if (auto* rain = m_Scene->GetRainRenderSystem())
						rain->GenerateSurfaceRipple(frameGraphicsCommandBuffer, m_CurrentRenderSceneSnapshot.surfaceWeather);
				});

			RecordFrameGpuStep(
				m_CurrentFramePlan,
				VansRenderPassNames::GBuffer,
				"GBuffer Pass",
				cmd,
				[&]()
				{
					recordSceneGBuffer(frameGraphicsCommandBuffer, VansFrameSubmitNodeNames::GraphicsFrame);
				});
			recordTerrainFeedback(frameGraphicsCommandBuffer);

			recordSkyMotionAndDecals(frameGraphicsCommandBuffer);

			RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODepth,
                [&]() { UpdateGTAODepth(renderPassManager, frameGraphicsCommandBuffer, false); });
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAOMain,
                [&]() { UpdateGTAOMain(renderPassManager, frameGraphicsCommandBuffer, false); });

			{
				VANS_GPU_SCOPE(cmd, "Compute Between GBuffer And Deferred");
				// Build tile-light lists before the HZB update.
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TileLightBuild, [&]() { BuildTileLightLists(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HZB, [&]() { UpdateHZB(renderPassManager, frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::PunctualShadowDebug, [&]() { UpdatePunctualShadowDebugPreview(renderPassManager, frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODenoise, [&]()
				{
					VANS_GPU_SCOPE_LANE(cmd, "GTAO.Denoise", Vans::VansGpuQueueLane::Graphics);
					DenoiseGTAO(renderPassManager, frameGraphicsCommandBuffer, false);
				});
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ScreenSpaceShadow, [&]() { UpdateScreenSpaceShadow(renderPassManager, frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GITrace, [&]() { UpdateGITrace(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIProbeUpdate, [&]() { UpdateGIProbe(frameGraphicsCommandBuffer); });
				// DDGI atlas/state writes must be visible before SSGI samples them.
				{
					VkMemoryBarrier giProbeToSSGIBarrier = {};
					giProbeToSSGIBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
					giProbeToSSGIBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
					giProbeToSSGIBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
					frameGraphicsCommandBuffer.PipelineBarrier(
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						{ giProbeToSSGIBarrier });
				}
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AtmosphereStaticLuts, [&]() { UpdateAtmosphereStaticLuts(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::CloudShadow, [&]() { UpdateCloudShadow(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AtmosphereViewLuts, [&]() { UpdateAtmosphereViewLuts(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AmbientSkyCache, [&]() { UpdateAmbientSkyCache(frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIData, [&]() { UpdateGIData(renderPassManager, frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SSR, [&]() { UpdateSSR(renderPassManager, frameGraphicsCommandBuffer); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::LocalMedia, [&]() { UpdateLocalMedia(frameGraphicsCommandBuffer); });

				// Make compute outputs visible to the deferred fragment stage.
				VkMemoryBarrier computeToFragmentBarrier = {};
				computeToFragmentBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				computeToFragmentBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
				computeToFragmentBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				frameGraphicsCommandBuffer.PipelineBarrier(
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					{ computeToFragmentBarrier });
			}

			// 延迟光照只写入未经大气的原始不透明 HDR 颜色。
			recordRawOpaque(frameGraphicsCommandBuffer);

			// Custom shaders with depthWrite=true are automatically routed here.
			// This pass writes SceneColor and the main scene depth before water coverage is generated.
			RecordFrameGraphicsPass(
				m_CurrentFramePlan,
				VansRenderPassNames::ForwardOpaquePreAtmosphere,
				"Forward Opaque Pre Atmosphere Pass",
				renderPassManager,
				renderPassManager->GetVansPreAtmosphereSurfacePass(),
				frameGraphicsCommandBuffer,
				m_globalRenderStateData,
				[&]()
				{
					if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
						m_Scene->DrawForwardOpaquePreAtmosphereNodes();
				}, static_cast<int>(GetFrameResourceSlot()));
			// 主深度已经包含 Deferred 与 Forward Opaque；云步进在最近表面终止，
			// 并读取当前帧局部雾 Froxel 处理重叠介质。
			RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::VolumetricCloud,
				[&]() { UpdateVolumetricCloud(frameGraphicsCommandBuffer); });
			// Generate water coverage only after opaque custom materials have populated main depth.
			recordWaterGBuffer(frameGraphicsCommandBuffer);
			if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
			{
				RecordFrameGpuStep(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterSceneColorPyramidPrepare,
					"Water SceneColor Pyramid Prepare",
					frameGraphicsCommandBuffer.GetVKCommandBuffer(),
					[&]()
					{
						PrepareWaterBackgroundPyramid(
							renderPassManager, frameGraphicsCommandBuffer);
					});
			}
            if(!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot) &&
                IsFramePassEnabled(m_CurrentFramePlan,VansRenderPassNames::WaterPreCompute))
            {
                if(!RecordWaterPreCompute(frameGraphicsCommandBuffer))return;
                cmd=CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
            }
			RecordFrameGraphicsPass(
				m_CurrentFramePlan,
				VansRenderPassNames::WaterCompositePreAtmosphere,
				"Water Composite Pre Atmosphere Pass",
				renderPassManager,
				renderPassManager->GetVansPreAtmosphereSurfacePass(),
				frameGraphicsCommandBuffer,
				m_globalRenderStateData,
				[&]()
				{
					VANS_GPU_SCOPE(cmd, "Water Composite Pre Atmosphere");
					m_Scene->DrawWaterCompositeNode();
				}, static_cast<int>(GetFrameResourceSlot()));
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::SceneMediaBackgroundResolve,
				[&]() { RecordSceneMediaBackground(renderPassManager, frameGraphicsCommandBuffer); });
		}
		else
		{
			// Vegetation supplies the draw data for both GBuffer and shadows.
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().vegetation;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordVegetation", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().vegetation.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin vegetation command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				Vans::VansGpuProfiler::Get().BeginQueue(
					CurrentAsyncFrameCommands().vegetation.GetVKCommandBuffer(),
					Vans::VansGpuQueueLane::Compute);
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::VegetationCompute,
					[&]()
					{
						VANS_GPU_SCOPE_LANE(
							CurrentAsyncFrameCommands().vegetation.GetVKCommandBuffer(),
							"Vegetation Compute",
							Vans::VansGpuQueueLane::Compute);
						m_Scene->RecordVegetationCompute(CurrentAsyncFrameCommands().vegetation);
					});
				if (!CurrentAsyncFrameCommands().vegetation.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end vegetation command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().vegetationRecorded = true;

			// TileLight 与上一帧 OcclusionHZB 的读取不依赖 vegetation 输出。
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().earlyAux;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordEarlyAux", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().earlyAux.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin early auxiliary command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::TileLightBuild,
					[&]()
					{
						VANS_GPU_SCOPE_LANE(
							CurrentAsyncFrameCommands().earlyAux.GetVKCommandBuffer(),
							"Tile Light Build",
							Vans::VansGpuQueueLane::Compute);
						BuildTileLightLists(CurrentAsyncFrameCommands().earlyAux);
					});
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::MainCameraHiZCull,
					[&]()
					{
						VANS_GPU_SCOPE_LANE(
							CurrentAsyncFrameCommands().earlyAux.GetVKCommandBuffer(),
							"Main Camera HiZ Cull",
							Vans::VansGpuQueueLane::Compute);
						UpdateMainCameraHiZCull(renderPassManager, CurrentAsyncFrameCommands().earlyAux);
					});
				if (!CurrentAsyncFrameCommands().earlyAux.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end early auxiliary command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().earlyAuxRecorded = true;

			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().asyncAtmosphere;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordAsyncAtmosphere", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().asyncAtmosphere.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin async atmosphere command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::AtmosphereStaticLuts,
					[&]() { UpdateAtmosphereStaticLuts(CurrentAsyncFrameCommands().asyncAtmosphere); });
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::CloudShadow,
					[&]() { UpdateCloudShadow(CurrentAsyncFrameCommands().asyncAtmosphere); });
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::AtmosphereViewLuts,
					[&]() { UpdateAtmosphereViewLuts(CurrentAsyncFrameCommands().asyncAtmosphere); });
				if (!CurrentAsyncFrameCommands().asyncAtmosphere.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end async atmosphere command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().asyncAtmosphereRecorded = true;

			// GBuffer base owns uploads, geometry, depth, and per-surface motion.
			// Sky motion plus optional decals are finalized by the following command buffer.
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().gbuffer;
			VkCommandBuffer cmd = CurrentAsyncFrameCommands().gbuffer.GetVKCommandBuffer();
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordGBufferCB", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().gbuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin GBuffer command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				Vans::VansGpuProfiler::Get().BeginQueue(cmd, Vans::VansGpuQueueLane::Graphics);
				// Upload video frames before G-buffer rendering.
				RecordFrameStep(
					m_CurrentFramePlan,
					VansRenderPassNames::VideoTextureUpload,
					[&]() { m_Scene->RecordFrameUploads(
						CurrentAsyncFrameCommands().gbuffer, GetFrameResourceSlot(), m_CurrentRenderSceneSnapshot, m_GILightingContentChanges); });
				if (m_TextureStreaming)
					m_TextureStreaming->RecordUploads(CurrentAsyncFrameCommands().gbuffer, GetFrameResourceSlot());

				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ClothVertexUpload, [&]()
				{
					m_Scene->RecordClothVertexUploads(CurrentAsyncFrameCommands().gbuffer, m_CurrentRenderSceneSnapshot);
				});

			RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SurfaceWeatherRipple,
				[&]()
				{
					if (auto* rain = m_Scene->GetRainRenderSystem())
						rain->GenerateSurfaceRipple(CurrentAsyncFrameCommands().gbuffer, m_CurrentRenderSceneSnapshot.surfaceWeather);
				});
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::GBuffer,
				[&]()
				{
					VANS_GPU_SCOPE(cmd, "GBuffer Pass");
					recordCrowdPreparation(CurrentAsyncFrameCommands().gbuffer);
					recordSceneGBuffer(CurrentAsyncFrameCommands().gbuffer, VansFrameSubmitNodeNames::GBuffer);
				});
			recordTerrainFeedback(CurrentAsyncFrameCommands().gbuffer);
				if (!CurrentAsyncFrameCommands().gbuffer.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end GBuffer command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().gbufferRecorded = true;

			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().gbufferMaterial;
			{
				VkCommandBuffer materialCmd = CurrentAsyncFrameCommands().gbufferMaterial.GetVKCommandBuffer();
				VANS_PROFILE_SCOPE("Vulkan::RecordGBufferMaterialCB", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().gbufferMaterial.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin GBuffer-material command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				Vans::VansGpuProfiler::Get().BeginQueue(materialCmd, Vans::VansGpuQueueLane::Graphics);
				recordSkyMotionAndDecals(CurrentAsyncFrameCommands().gbufferMaterial);
				if (!CurrentAsyncFrameCommands().gbufferMaterial.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end GBuffer-material command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().gbufferMaterialRecorded = true;

			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().asyncHZB;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordAsyncHZB", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().asyncHZB.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin async HZB command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				VkMemoryBarrier occlusionReadToWriteBarrier{};
				occlusionReadToWriteBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				occlusionReadToWriteBarrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
				occlusionReadToWriteBarrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
				CurrentAsyncFrameCommands().asyncHZB.PipelineBarrier(
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					{ occlusionReadToWriteBarrier });
				{
					VANS_GPU_SCOPE_LANE(
						CurrentAsyncFrameCommands().asyncHZB.GetVKCommandBuffer(),
						"Async HZB",
						Vans::VansGpuQueueLane::Compute);
					RecordFrameStep(
						m_CurrentFramePlan,
						VansRenderPassNames::HZB,
						[&]() { UpdateHZB(renderPassManager, CurrentAsyncFrameCommands().asyncHZB); });
				}
				if (!CurrentAsyncFrameCommands().asyncHZB.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end async HZB command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().asyncHZBRecorded = true;

			// HZB and SSR use the finished GBuffer and can run during shadow recording.
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().graphicsSSR;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordGraphicsSSR", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().graphicsSSR.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin graphics SSR command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SSR, [&]()
				{
					VANS_GPU_SCOPE_LANE(CurrentAsyncFrameCommands().graphicsSSR.GetVKCommandBuffer(),
						"SSR", Vans::VansGpuQueueLane::Graphics);
					UpdateSSR(renderPassManager, CurrentAsyncFrameCommands().graphicsSSR);
				});
				if (!CurrentAsyncFrameCommands().graphicsSSR.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end graphics SSR command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().graphicsSSRRecorded = true;

            // 先录制不消费 GI 反馈的阶段；原 N-1 等待仍先于本帧 GI 准备和 Geometry 前缀提交。
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().giTrace;
            {
                VANS_PROFILE_SCOPE("Vulkan::RecordGITrace", Vans::ProfileCategory::CommandRecord);
                auto& stageCommand = CurrentAsyncFrameCommands().giTrace;
                if (!stageCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    VANS_LOG_ERROR("[VansVKDevice] Failed to begin GITrace command buffer.");
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
                {
                    VANS_GPU_SCOPE_LANE(stageCommand.GetVKCommandBuffer(), "Ray Tracing", Vans::VansGpuQueueLane::Compute);
                    RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GITrace, [&]() { UpdateGITrace(stageCommand); });
                }
                if (!stageCommand.EndCommandBufferRecord())
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    VANS_LOG_ERROR("[VansVKDevice] Failed to end GITrace command buffer.");
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
            }
            CurrentFrameContext().giTraceRecorded = true;

			// Record the sky cache after the GI world geometry has been prepared.
			auto& gtaoCommand = CurrentAsyncFrameCommands().gtao;
			m_pActiveCommandBuffer = &gtaoCommand;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordGTAO", Vans::ProfileCategory::CommandRecord);
				if (!gtaoCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin GTAO command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODepth,
					[&]() { UpdateGTAODepth(renderPassManager, gtaoCommand, true); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAOMain,
					[&]() { UpdateGTAOMain(renderPassManager, gtaoCommand, true); });
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODenoise, [&]()
				{
					VANS_GPU_SCOPE_LANE(gtaoCommand.GetVKCommandBuffer(), "GTAO.Denoise", Vans::VansGpuQueueLane::Compute);
					DenoiseGTAO(renderPassManager, gtaoCommand, true);
				});
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AmbientSkyCache,
					[&]() { UpdateAmbientSkyCache(gtaoCommand); });
				if (!gtaoCommand.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end GTAO command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().gtaoRecorded = true;

            if (m_FrameQueueTimelines.IsReady())
            {
                VANS_PROFILE_SCOPE("Vulkan::SubmitRecordedGeometry", Vans::ProfileCategory::VulkanSubmit);
                if (!SubmitRecordedFrameCommands(CurrentFrameSubmitGraph(), RecordedFrameSubmitPhase::Geometry))
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
            }

			// Cascades and both punctual atlases share the graphics queue.
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().shadowMaps;
			VkCommandBuffer shadowCmd = CurrentAsyncFrameCommands().shadowMaps.GetVKCommandBuffer();
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordShadowMaps", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().shadowMaps.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin shadow-maps command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				Vans::VansGpuProfiler::Get().BeginQueue(shadowCmd, Vans::VansGpuQueueLane::Graphics);
				{
					VANS_GPU_SCOPE_LANE(shadowCmd, "Cascade Shadow", Vans::VansGpuQueueLane::Graphics);
					const int cascadeCount = static_cast<int>(kVansRenderBootstrapSettings.cascadeCount);
					for (int cascade = 0; cascade < cascadeCount; ++cascade)
					{
						m_globalRenderStateData.cascadeIndex = cascade;
						RecordFrameStep(
							m_CurrentFramePlan,
							VansRenderPassNames::CascadeShadow,
							[&]()
							{
								VANS_GPU_SCOPE_LANE(shadowCmd, CascadeShadowGpuScopes[cascade], Vans::VansGpuQueueLane::Graphics);
                                RecordCascadeShadowLayer(renderPassManager,CurrentAsyncFrameCommands().shadowMaps,cascade);
							});
					}
					m_globalRenderStateData.cascadeIndex = -1;
				}
                RecordFrameStep(m_CurrentFramePlan,VansRenderPassNames::WorldShadowCache,[&]() { RecordWorldShadowCache(renderPassManager,CurrentAsyncFrameCommands().shadowMaps); });
				for (uint32_t atlasIndex = 0; atlasIndex < VANS_PUNCTUAL_SHADOW_ATLAS_COUNT; ++atlasIndex)
				{
					if (!HasPunctualShadowJobsForAtlas(m_CurrentRenderSceneSnapshot, atlasIndex))
						continue;
					const char* scopeName = atlasIndex == VANS_PUNCTUAL_SHADOW_PRIMARY_ATLAS_INDEX
						? "Punctual Shadow Atlas 0"
						: "Punctual Shadow Atlas 1";
					VANS_GPU_SCOPE_LANE(shadowCmd, scopeName, Vans::VansGpuQueueLane::Graphics);
					RecordFrameGraphicsPassNoGpuScope(
						m_CurrentFramePlan,
						VansRenderPassNames::PunctualShadow,
						renderPassManager,
						renderPassManager->m_VansPunctualShadowPass,
						CurrentAsyncFrameCommands().shadowMaps,
						m_globalRenderStateData,
						[&, atlasIndex]() { DrawPunctualShadowMap(atlasIndex); },
						static_cast<int>(atlasIndex));
				}
				if (!CurrentAsyncFrameCommands().shadowMaps.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end shadow-maps command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().shadowMapsRecorded = true;

            if (m_FrameQueueTimelines.IsReady())
            {
                VANS_PROFILE_SCOPE("Vulkan::SubmitRecordedShadows", Vans::ProfileCategory::VulkanSubmit);
                if (!SubmitRecordedFrameCommands(CurrentFrameSubmitGraph(), RecordedFrameSubmitPhase::Shadows))
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
            }

			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().giProbeUpdate;
            {
                VANS_PROFILE_SCOPE("Vulkan::RecordGIProbeUpdate", Vans::ProfileCategory::CommandRecord);
                auto& stageCommand = CurrentAsyncFrameCommands().giProbeUpdate;
                if (!stageCommand.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    VANS_LOG_ERROR("[VansVKDevice] Failed to begin GIProbeUpdate command buffer.");
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
                {
                    VANS_GPU_SCOPE_LANE(stageCommand.GetVKCommandBuffer(), "Ray Tracing", Vans::VansGpuQueueLane::Compute);
                    RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIProbeUpdate, [&]() { UpdateGIProbe(stageCommand); });
                }
                if (!stageCommand.EndCommandBufferRecord())
                {
                    CurrentFrameContext().frameSubmitSucceeded = false;
                    VANS_LOG_ERROR("[VansVKDevice] Failed to end GIProbeUpdate command buffer.");
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return;
                }
            }
            CurrentFrameContext().giProbeUpdateRecorded = true;

			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().giData;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordGIData", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().giData.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin GI-data command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				VkMemoryBarrier giInputsToSSGIBarrier{};
				giInputsToSSGIBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				giInputsToSSGIBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
				giInputsToSSGIBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				CurrentAsyncFrameCommands().giData.PipelineBarrier(
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					{ giInputsToSSGIBarrier });
				{
					VANS_GPU_SCOPE_LANE(
						CurrentAsyncFrameCommands().giData.GetVKCommandBuffer(),
						"GI Data",
						Vans::VansGpuQueueLane::Compute);
					RecordFrameStep(
						m_CurrentFramePlan,
						VansRenderPassNames::GIData,
						[&]() { UpdateGIData(renderPassManager, CurrentAsyncFrameCommands().giData); });
				}
				if (!CurrentAsyncFrameCommands().giData.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end GI-data command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().giDataRecorded = true;

			const bool earlyCloud = CanRecordCloudBeforeOpaque(m_CurrentFramePlan);
			const auto recordCloud = [&](VansVKCommandBuffer& command)
			{
				RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::VolumetricCloud, [&]()
				{
					VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Cloud Ray March",
						Vans::VansGpuQueueLane::Graphics);
					UpdateVolumetricCloud(command);
				});
			};
			m_pActiveCommandBuffer = &CurrentAsyncFrameCommands().graphicsScreen;
			{
				VANS_PROFILE_SCOPE("Vulkan::RecordGraphicsScreen", Vans::ProfileCategory::CommandRecord);
				if (!CurrentAsyncFrameCommands().graphicsScreen.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin graphics screen command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
				cmd = CurrentAsyncFrameCommands().graphicsScreen.GetVKCommandBuffer();
				{
					VANS_GPU_SCOPE_LANE(cmd, "Graphics Screen Compute", Vans::VansGpuQueueLane::Graphics);
					RecordFrameStep(
						m_CurrentFramePlan,
						VansRenderPassNames::PunctualShadowDebug,
						[&]() { UpdatePunctualShadowDebugPreview(renderPassManager, CurrentAsyncFrameCommands().graphicsScreen); });
					RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ScreenSpaceShadow, [&]()
					{
						VANS_GPU_SCOPE_LANE(cmd, "Screen Space Shadow", Vans::VansGpuQueueLane::Graphics);
						UpdateScreenSpaceShadow(renderPassManager, CurrentAsyncFrameCommands().graphicsScreen);
					});
					RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::LocalMedia, [&]()
					{
						VANS_GPU_SCOPE_LANE(cmd, "Local Media", Vans::VansGpuQueueLane::Graphics);
						UpdateLocalMedia(CurrentAsyncFrameCommands().graphicsScreen);
					});
					if (earlyCloud)
						recordCloud(CurrentAsyncFrameCommands().graphicsScreen);
				}
				// The frame graph publishes screen lighting to the main draw.
				if (!CurrentAsyncFrameCommands().graphicsScreen.EndCommandBufferRecord())
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to end graphics screen command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			CurrentFrameContext().graphicsScreenRecorded = true;

			m_pActiveCommandBuffer = &CurrentGraphicsCommandBuffer();
			{
				VANS_PROFILE_SCOPE("Vulkan::BeginCommandBuffer.GraphicsMain", Vans::ProfileCategory::CommandRecord);
				if (!CurrentGraphicsCommandBuffer().BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
				{
					CurrentFrameContext().frameSubmitSucceeded = false;
					VANS_LOG_ERROR("[VansVKDevice] Failed to begin main graphics command buffer.");
					ResetAsyncFrameCommandBuffersAfterFailure();
					return;
				}
			}
			cmd = CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
			recordRawOpaque(CurrentGraphicsCommandBuffer());
			RecordFrameGraphicsPass(
				m_CurrentFramePlan,
				VansRenderPassNames::ForwardOpaquePreAtmosphere,
				"Forward Opaque Pre Atmosphere Pass",
				renderPassManager,
				renderPassManager->GetVansPreAtmosphereSurfacePass(),
				CurrentGraphicsCommandBuffer(),
				m_globalRenderStateData,
				[&]()
				{
					if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
						m_Scene->DrawForwardOpaquePreAtmosphereNodes();
				}, static_cast<int>(GetFrameResourceSlot()));
			if (!earlyCloud)
				recordCloud(CurrentGraphicsCommandBuffer());
			recordWaterGBuffer(CurrentGraphicsCommandBuffer());

			if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
			{
				RecordFrameGpuStep(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterSceneColorPyramidPrepare,
					"Water SceneColor Pyramid Prepare",
					CurrentGraphicsCommandBuffer().GetVKCommandBuffer(),
					[&]()
					{
						PrepareWaterBackgroundPyramid(
							renderPassManager, CurrentGraphicsCommandBuffer());
					});
			}

            if(!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot) &&
                IsFramePassEnabled(m_CurrentFramePlan,VansRenderPassNames::WaterPreCompute))
            {
                if(!RecordWaterPreCompute(CurrentGraphicsCommandBuffer()))return;
                cmd=CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
            }
			RecordFrameGraphicsPass(
				m_CurrentFramePlan,
				VansRenderPassNames::WaterCompositePreAtmosphere,
				"Water Composite Pre Atmosphere Pass",
				renderPassManager,
				renderPassManager->GetVansPreAtmosphereSurfacePass(),
				CurrentGraphicsCommandBuffer(),
				m_globalRenderStateData,
				[&]()
				{
					VANS_GPU_SCOPE(cmd, "Water Composite Pre Atmosphere");
					m_Scene->DrawWaterCompositeNode();
				}, static_cast<int>(GetFrameResourceSlot()));
			RecordFrameStep(
				m_CurrentFramePlan,
				VansRenderPassNames::SceneMediaBackgroundResolve,
				[&]() { RecordSceneMediaBackground(renderPassManager, CurrentGraphicsCommandBuffer()); });
		}

        RecordPostDepthTransparency(renderPassManager, CurrentGraphicsCommandBuffer());

		// 后续公共尾部仍会通过 Scene 的便捷绘制入口读取活动命令缓冲。
		// 帧上下文环启用时必须保持绑定当前 slot，不能回退到未开始录制的旧主缓冲。
		m_pActiveCommandBuffer = &CurrentGraphicsCommandBuffer();

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ExposureBloom, [&]()
		{
			VansVKCommandBuffer& postTransparentCommandBuffer = CurrentGraphicsCommandBuffer();
			VkMemoryBarrier sceneColorToPostProcess{};
			sceneColorToPostProcess.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			sceneColorToPostProcess.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			sceneColorToPostProcess.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			postTransparentCommandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				{ sceneColorToPostProcess });
			UploadPostProcessProfileIfDirty();
			UpdateExposure(renderPassManager, postTransparentCommandBuffer);
					if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
			{
				UpdateBloom(renderPassManager, postTransparentCommandBuffer);
			}
			VkMemoryBarrier postProcessToUpscaler{};
			postProcessToUpscaler.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			postProcessToUpscaler.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			postProcessToUpscaler.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			postTransparentCommandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				{ postProcessToUpscaler });
		});

		// ── Unified Temporal Upscale (graphics tail for serial and async) ───
		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TemporalUpscale, [&]()
		{
			VANS_PROFILE_SCOPE("Vulkan::RecordTemporalUpscale", Vans::ProfileCategory::CommandRecord);
			VansVKCommandBuffer& frameGraphicsCommandBuffer = CurrentGraphicsCommandBuffer();
			VANS_GPU_SCOPE(frameGraphicsCommandBuffer.GetVKCommandBuffer(), "Temporal Upscale");
			if (m_DLSSEnabled &&
				m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::DLSS)
			{
				const VkImageLayout outputLayout = m_UpscalerOutputImage.GetImageLayout();
				// DLSS can clear its tagged output before compute evaluation.
				// The handoff must cover that transfer write as well as shader access.
				VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
					frameGraphicsCommandBuffer,
					m_UpscalerOutputImage,
					outputLayout == VK_IMAGE_LAYOUT_UNDEFINED
						? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
						: VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
					outputLayout == VK_IMAGE_LAYOUT_UNDEFINED
						? 0u
						: VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
					outputLayout,
					VK_IMAGE_LAYOUT_GENERAL);
				VansStreamlineDLSSDispatch dispatch;
				const bool dispatched = PrepareTemporalUpscaleResources(frameGraphicsCommandBuffer) &&
					BuildDLSSDispatch(dispatch) &&
					m_DLSSController.Dispatch(dispatch);
				// Streamline records pipelines/descriptors outside our binding cache,
				// including on failed evaluation. Force subsequent passes to rebind.
				frameGraphicsCommandBuffer.InvalidateExternalBindings();
				if (dispatched)
				{
					m_RecordedTemporalFrameNumber = CurrentFrameContext().frameNumber;
				}
				else
				{
					m_UpscalerManager.GetHistory().RequestReset(
						VansUpscalerResetReason::DispatchFault);
					if (!RecordFSRFallbackUpscale(frameGraphicsCommandBuffer))
						VANS_LOG_ERROR("[DLSS] Native fallback copy also failed");
					m_UpscalerManager.ActivateRuntimeFallback(
						VansUpscalerBackend::FSR,
						m_UpscalerManager.GetEffectiveConfig().quality,
						VansUpscalerFallbackReason::DispatchFailed,
						"DLSS dispatch failed; switching to FSR");
					m_UpscalerConfigDirty = true;
				}
			}
			else if (m_FSREnabled)
			{
				VansVKImage& fsrOut = m_UpscalerOutputImage;
				const VkImageLayout fsrOutputLayout = fsrOut.GetImageLayout();
				VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
					frameGraphicsCommandBuffer,
					fsrOut,
					fsrOutputLayout == VK_IMAGE_LAYOUT_UNDEFINED
						? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
						: VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					fsrOutputLayout == VK_IMAGE_LAYOUT_UNDEFINED
						? 0u
						: VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
					fsrOutputLayout,
					VK_IMAGE_LAYOUT_GENERAL);
				VansFSRFrameInput fsrInput;
				const bool fsrInputReady = PrepareTemporalUpscaleResources(frameGraphicsCommandBuffer) &&
                    BuildFSRFrameInput(fsrInput);
				if (fsrInputReady)
					RecordFSRMasks(frameGraphicsCommandBuffer, fsrInput);
				const bool fsrDispatched = fsrInputReady &&
					m_FSRController.DispatchUpscale(
						frameGraphicsCommandBuffer.GetVKCommandBuffer(), fsrInput);
				if (fsrDispatched)
					RestoreFSRDepthLayout(frameGraphicsCommandBuffer);
				if (fsrDispatched)
				{
					m_RecordedTemporalFrameNumber = CurrentFrameContext().frameNumber;
				}
				else
				{
					// A failed frame must retain Reset so the next valid dispatch starts cleanly.
					m_UpscalerManager.GetHistory().RequestReset(VansUpscalerResetReason::DispatchFault);
					VANS_LOG_ERROR("[FSR] Upscale failed; temporal reset remains pending");
					if (!RecordFSRFallbackUpscale(frameGraphicsCommandBuffer))
						VANS_LOG_ERROR("[FSR] Fallback upscale copy also failed");
				}
			}
			else if (!RecordFSRFallbackUpscale(frameGraphicsCommandBuffer))
			{
				VANS_LOG_ERROR("[Upscaler] Native output copy failed");
			}
		});

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::DisplayPostProcess, [&]()
		{
			VANS_PROFILE_SCOPE("Vulkan::RecordDisplayPostProcess", Vans::ProfileCategory::CommandRecord);
			VansVKCommandBuffer& frameGraphicsCommandBuffer = CurrentGraphicsCommandBuffer();
			RecordDisplayPostProcess(frameGraphicsCommandBuffer);
		});

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::RuntimeUI, [&]()
		{
			VANS_PROFILE_SCOPE("Vulkan::RecordRuntimeUI", Vans::ProfileCategory::CommandRecord);
			VkCommandBuffer cmd = CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
			VANS_GPU_SCOPE(cmd, "Runtime UI");
			VansVKImage& finalDisplay = renderPassManager->GetFinalDisplayColor();
			VansRuntime::VansUISystem::Get().RenderOffscreen(static_cast<void*>(cmd));
			BeginSceneUIRenderPass();
			VansRuntime::VansUISystem::Get().RenderDocuments(
				static_cast<void*>(GetSceneUIRenderPassHandle()), 1);
			EndSceneUIRenderPass();
			finalDisplay.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

			if (HasWindowPresentation() && m_PresentFinalDisplayToSwapchain)
				RecordFinalDisplayToSwapchain();
			// The final display image is now ready for the editor scene window.
		});
	}


	void VansVKDevice::PrepareRenderingFrame()
	{
		if (m_DeviceLost)
			throw std::runtime_error("Vulkan device was lost");
		// Rendering may have failed after recording the temporal dispatch, in
		// which case RenderSystem never calls Present. Do not consume its reset.
		ResolvePreparedFrameHistory(FrameHistoryOutcome::NotSubmitted);
		// 上采样配置可能重建 GPU 资源；变更帧仍先退役，普通帧把等待留给提交准备的写入边界。
		if (m_UpscalerConfigDirty)
		{
			VANS_PROFILE_SCOPE("Vulkan::RetireSlot.UpscalerReconfigure", Vans::ProfileCategory::VulkanSubmit);
			if (!RetireSubmittedFrame())
				throw std::runtime_error("Failed to retire submitted GPU frame before upscaler reconfiguration");
			std::string error;
			if (!ProcessPendingUpscalerConfig(error))
				throw std::runtime_error(error);
		}
		m_PipelineCacheService.TickPersistence();
	}

	void VansVKDevice::ResolvePreparedFrameHistory(FrameHistoryOutcome outcome)
    {
        const bool submitted=outcome==FrameHistoryOutcome::Accepted;
        // Any cancelled/partial attempt may have written shared physical resources.
        // Only the actual accepted submission below may publish a fresh identity.
        m_AcceptedGICaptureIdentity = {};
        if(!submitted)rayTracingContext.InvalidateRecordedGIQueueInput();
        if(m_Scene) m_Scene->ResolveParticleRenderFrame(submitted);
        if(m_Scene) m_Scene->ResolveAnimationRenderFrame(submitted);
        if(m_Scene) m_Scene->ResolveClothRenderFrame(submitted);
        // 已接受的上一帧仍有在途节点；它们不能让下一帧的空取消再次失效历史。
        const bool unresolvedSubmittedWork=CurrentFrameSubmitGraph().ConsumeSubmittedWorkForOutcome();
        const bool graphExecuted=outcome!=FrameHistoryOutcome::NotSubmitted || unresolvedSubmittedWork;
        if (submitted)
        {
            rayTracingContext.AcceptGIProbeUpdate(GetFrameRecordingSerial());
            m_RecordedGIConsumerWork.available = true;
            m_RecordedGIConsumerWork.renderFrameNumber = GetFrameRecordingSerial();
            m_RecordedGIConsumerWork.profilerFrameIndex = Vans::VansGpuProfiler::Get().GetRecordingFrameIndex();
            CurrentFrameSlot().giConsumerWork = m_RecordedGIConsumerWork;
            if (m_Scene && m_Scene->GetMaterialManager() &&
                m_CurrentRenderSceneSnapshot.sceneReady && m_CurrentRenderSceneSnapshot.sceneEpoch != 0 &&
                m_CurrentRenderSceneSnapshot.sceneEpoch == m_Scene->GetRenderSceneEpoch())
            {
                const auto selection = GetCurrentFrameResourceSelection();
                auto& materials = *m_Scene->GetMaterialManager();
                const auto& ssgi = materials.m_SSGI;
                const auto& bias = materials.m_GIReceiverVisibility.bias;
                const uint64_t serial = GetFrameRecordingSerial();
                auto& accepted = m_AcceptedGICaptureIdentity;
                const auto& writer = m_RecordedGBufferProducer;
                // Freeze the writer and history identities from the accepted submission.
                accepted.valid = writer.submitNode && writer.serial == serial &&
                    writer.sceneEpoch == m_CurrentRenderSceneSnapshot.sceneEpoch &&
                    writer.frameSlot == selection.frameSlot && writer.targetSlot == selection.gbufferTargetSlot &&
                    writer.targetGeneration == VansRenderPassManager::GetInstance()->GetGBufferFrameTargetGeneration() &&
                    m_RecordedGIConsumerWork.ssgi.reconstructedPixels > 0 &&
                    ssgi.reconstructionRecordedFrame == serial &&
                    ssgi.reconstructionRecordedSlot == selection.frameSlot &&
                    m_RecordedGIConsumerWork.ssgi.reconstructionFrameSlot == selection.frameSlot &&
                    CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(writer.submitNode).has_value();
                accepted.renderFrameSerial = serial;
                accepted.frameSlot = selection.frameSlot;
                accepted.gbufferTargetSlot = selection.gbufferTargetSlot;
                accepted.gbufferTargetGeneration = writer.targetGeneration;
                accepted.sceneEpoch = m_CurrentRenderSceneSnapshot.sceneEpoch;
                accepted.featureDescriptorGeneration = m_FeatureDescriptorGeneration;
                accepted.historyReadIndex = ssgi.history.WriteIndex();
                accepted.biasBuffer = bias.GetNativeBuffer();
                accepted.biasBytes = bias.GetBufferSize();
                accepted.biasRecorded = m_GIReceiverBiasFrameRecorded && m_GIReceiverBiasRecordingSerial == serial;
                accepted.biasMeasured = accepted.biasRecorded && m_GIReceiverBiasMeasured &&
                    (m_RecordedGIConsumerWork.receiver.biasHardwareInvocations > 0 ||
                     m_RecordedGIConsumerWork.receiver.biasWorldInvocations > 0);
                accepted.biasRecordingSerial = m_GIReceiverBiasRecordingSerial;
                accepted.queueRecorded = rayTracingContext.GetRecordedGIQueueInput(serial,accepted.queueInput);
                if(accepted.queueRecorded && accepted.queueInput.frameSlot!=selection.frameSlot)
                {accepted.queueRecorded=false;accepted.queueInput={};}
                accepted.expectedQueueSerial32=accepted.queueRecorded?accepted.queueInput.queueInputSerial32:0u;
                accepted.reconstructionFrame = ssgi.reconstructionRecordedFrame;
                accepted.reconstructionSlot = ssgi.reconstructionRecordedSlot;
                accepted.reconstructionClipPlanes = m_RecordedGIConsumerWork.ssgi.reconstructionClipPlanes;
                accepted.ssgiResourceCommitGeneration = ssgi.GetReconstructionComparisonTotals().resourceCommitGeneration;
            }
        }
        m_RecordedGIConsumerWork = {};
        m_RecordedGBufferProducer = {};
        if (m_Scene || m_TextureStreaming)
        {
            auto point = CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GBuffer);
            if (!point)
                point = CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame);
            const bool uploadsSubmitted = submitted || (graphExecuted && point.has_value());
            if (m_Scene)
                m_Scene->GetVideoManager()->ResolveRecordedUploads(uploadsSubmitted);
            if (m_TextureStreaming)
            {
                m_TextureStreaming->ResolveUploads(GetFrameResourceSlot(), uploadsSubmitted,
                    point.value_or(VansQueueTimelinePoint{}));
                m_TextureStreaming->ResolveComputeAcquire(
                    submitted && m_AsyncComputeEnabled && m_VansVKGraphicsQueue != m_VansVKComputeQueue);
            }
        }
		if (m_Scene && m_Scene->GetVegetationCollection())
		{
			const bool vegetationSubmitted = submitted || (graphExecuted &&
				(CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::Vegetation).has_value() ||
				 CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame).has_value()));
			m_Scene->GetVegetationCollection()->ForEach([vegetationSubmitted](VansVegetationSystem& system)
				{ system.ResolveGrassStateTransfer(vegetationSubmitted); });
		}
		m_MainCameraVisibilityState.ResolveRecordedFrameSubmission(submitted);
		if (m_CameraFramePendingSubmission)
		{
			if (submitted)
            {
				++m_CameraRenderFrameIndex;
                m_AcceptedCameraIdentity = m_CurrentRenderView.cameraIdentity;
                m_AcceptedCameraCutSerial = m_CurrentRenderView.cameraCutSerial;
            }
			else
				m_CameraData = m_CameraDataBeforePendingFrame;
			m_CameraFramePendingSubmission = false;
		}
        // Early bias never commits geometry or advances visibility history. A cancelled
        // frame leaves no accepted identity; the next GITrace clears its header again.
        m_GIReceiverBiasFrameRecorded = false;
        m_GIReceiverBiasMeasured = false;
        m_GIReceiverBiasRecordingSerial = 0;
		if (m_GIReceiverVisibilityFrameRecorded)
		{
			if (m_Scene != nullptr && m_Scene->GetMaterialManager() != nullptr)
			{
				m_Scene->GetMaterialManager()->m_GIReceiverVisibility.state.ResolveRecordedFrame(submitted);
			}
			m_GIReceiverVisibilityFrameRecorded = false;
		}
		if (m_Scene != nullptr && m_Scene->GetMaterialManager() != nullptr)
			m_Scene->GetMaterialManager()->m_SSGI.history.ResolveRecordedFrame(submitted, graphExecuted);
		if (m_AmbientSkyCacheFrameRecorded)
		{
			if (!submitted && m_Scene != nullptr && m_Scene->GetMaterialManager() != nullptr)
			{
				auto* materials = m_Scene->GetMaterialManager();
				// The sky-cache dispatch may have already written part of the cache. The
				// next frame must clear it before using the recorded ring cursor.
				materials->m_AmbientSkyCache.initialized = false;
				materials->m_AmbientSkyCache.frameOffset = 0u;
			}
			m_AmbientSkyCacheFrameRecorded = false;
		}
		if (m_NearMediaFrameRecorded)
		{
			if (!submitted && m_Scene != nullptr)
				if (auto* nearMedia = m_Scene->GetNearMediaSystem())
					nearMedia->DiscardRecordedFrame();
			m_NearMediaFrameRecorded = false;
		}
		if (m_CloudFrameRecorded)
		{
			if (!submitted && m_Scene != nullptr)
				if (auto* clouds = m_Scene->GetVolumetricCloudSystem())
					clouds->DiscardRecordedFrame();
			m_CloudFrameRecorded = false;
		}
		if (m_AtmosphereFrameRecorded)
		{
			if (!submitted && m_Scene != nullptr)
				if (auto* atmosphere = m_Scene->GetAtmosphereSystem())
					atmosphere->DiscardRecordedFrame();
			m_AtmosphereFrameRecorded = false;
		}
		if (m_RecordedTemporalFrameNumber != 0)
		{
			const bool temporalSubmitted = submitted &&
				m_RecordedTemporalFrameNumber == CurrentFrameContext().frameNumber;
			m_UpscalerManager.GetHistory().OnTemporalDispatchSubmission(temporalSubmitted);
			// Unsubmitted FSR commands leave SDK image state ahead of the GPU.
			if (!temporalSubmitted && m_FSREnabled)
				m_UpscalerConfigDirty = true;
			m_RecordedTemporalFrameNumber = 0;
		}
	}

	void VansVKDevice::CompleteFrameSubmission(bool submitted)
    {
        auto& slot=CurrentFrameSlot();
        slot.gpuWorkPending=submitted;
        if (HasWindowPresentation() && (submitted ||
            CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame) ||
            CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsMain)))
            m_SwapchainAcquireState=SwapchainAcquireState::GpuWaitSubmitted;
        CurrentFrameContext().frameSubmitSucceeded=submitted;
        if (m_Scene)
            m_Scene->FinishTerrainRvtFrame(submitted);
        m_DeviceLost=m_DeviceLost || CurrentFrameSubmitGraph().WasDeviceLost();
        ResolvePreparedFrameHistory(submitted ? FrameHistoryOutcome::Accepted : FrameHistoryOutcome::GraphFailed);
        if (submitted)
        {
            slot.profilerFrameIndex=Vans::VansGpuProfiler::Get().GetRecordingFrameIndex();
            RecordSubmittedFrameDepth();
            NotifyPunctualShadowJobsSubmitted();
            m_CascadeShadowReuse.Commit(GetFrameRecordingSerial());
            m_WorldShadowCache.Commit(GetFrameRecordingSerial());
        }
        else
        {
            m_CascadeShadowReuse.Invalidate();m_CascadeShadowReuseNeedsDiscard=true;
            m_WorldShadowCache.Reset();m_WorldShadowNeedsDiscard=true;
            rayTracingContext.DiscardGIProbeUpdate(GetFrameRecordingSerial());
        }
    }

	bool VansVKDevice::ResetSubmittedAsyncFrameCommands(VansAsyncFrameCommands& commands)
	{
		VANS_PROFILE_SCOPE("Vulkan::ResetAsyncFrameCommandBuffers", Vans::ProfileCategory::VulkanSubmit);
		const auto entries = commands.Entries();
		std::array<VkFence, entries.size()> fences{};
		for (std::size_t i = 0; i < entries.size(); ++i)
			fences[i] = entries[i].buffer.m_CommandBufferFinishSubmitFence;
		const VkResult resetResult = VansGraphics::vkResetFences(
			m_VansVKLogicDevice,
			static_cast<uint32_t>(fences.size()),
			fences.data());
		if (resetResult != VK_SUCCESS)
		{
			m_DeviceLost = m_DeviceLost || resetResult == VK_ERROR_DEVICE_LOST;
			VANS_LOG_ERROR("[VansVKDevice] Failed to reset async frame fences.");
			return false;
		}
		for (const auto& entry : entries)
		{
			if (!entry.buffer.ResetCommandBuffer(false))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to reset " << entry.resetName << " command buffer.");
				return false;
			}
		}
		return true;
	}

    void VansVKDevice::RetireGIConsumerWork(VansFrameContextRingSlot& slot)
    {
        if(slot.giConsumerWork.available && m_Scene && m_Scene->GetMaterialManager())
            m_Scene->GetMaterialManager()->m_SSGI.ReadDirectionalStats(slot.slotIndex,
                slot.giConsumerWork.renderFrameNumber,slot.giConsumerWork.ssgi);
        m_GIFrameWorkPublication->PublishConsumers(slot.giConsumerWork);
        slot.giConsumerWork = {};
    }

	bool VansVKDevice::RetireSubmittedFrame()
	{
		VansFrameContextRingSlot& slot = CurrentFrameSlot();
		if (!WaitForFrameContextRingSlot(slot))
		{
			CurrentFrameContext().frameSubmitSucceeded = false;
			return false;
		}
		// Retirement succeeds once the prior GPU work is drained, even if that
		// frame's recording or submit failed. Rendering starts a fresh frame status.
		return true;
	}

	bool VansVKDevice::RequestSkyLightingRebuild(VansScene& scene)
	{
		const auto epoch = scene.GetRenderSceneEpoch();
		if (m_DeviceLost || &scene != m_Scene || !scene.IsSceneReady() || !m_FrameQueueTimelines.IsReady() ||
			m_SkyRebuildRequestEpoch == epoch || !scene.GetMaterialManager()->m_SkyLighting.Radiance())
			return false;
		m_SkyRebuildRequestEpoch = epoch;
		m_SkyRebuildStateEpoch = epoch;
		m_SkyRebuildState = Vans::VansSkyLightingRebuildState::Queued;
		VANS_LOG("[SkyLighting] Explicit environment rebuild queued");
		return true;
	}

	Vans::VansSkyLightingRebuildState VansVKDevice::GetSkyLightingRebuildState(std::uint64_t sceneEpoch) const
	{
		return m_SkyRebuildStateEpoch == sceneEpoch ? m_SkyRebuildState.load() : Vans::VansSkyLightingRebuildState::Ready;
	}

	void VansVKDevice::SubmitSkyLightingRebuild()
	{
		if (!m_Scene || !m_CurrentRenderSceneSnapshot.sceneReady || !m_FrameQueueTimelines.IsReady()) return;
		auto& sky = m_Scene->GetMaterialManager()->m_SkyLighting;
		if (sky.HasPendingRebuild()) return;
		const bool force = m_SkyRebuildRequestEpoch == m_Scene->GetRenderSceneEpoch() &&
			m_SkyRebuildState == Vans::VansSkyLightingRebuildState::Queued;
		const auto& settings = m_Scene->GetEnvironmentSettings().skyLighting;
		auto* atmosphere = m_Scene->GetAtmosphereSystem();
		auto* clouds = m_Scene->GetVolumetricCloudSystem();
		if (!sky.Radiance() || !atmosphere || !clouds) return;
		if (settings.enabled && !atmosphere->HasCommittedSkyCaptureInputs(m_Scene->GetEnvironmentSettingsGeneration())) return;
		auto& frameGraph = CurrentFrameSubmitGraph();
		auto inputsReady = frameGraph.GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::AsyncAtmosphere);
		if (!inputsReady) inputsReady = frameGraph.GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame);
		const auto result = sky.BeginRebuild(*this, *atmosphere, *clouds, settings, m_FrameQueueTimelines,
			m_ConfiguredFramesInFlight > 1 ? &m_CrossFrameResourceLedger : nullptr,
			inputsReady.value_or(VansQueueTimelinePoint{}), force, m_CurrentRenderSceneSnapshot.atmosphereLighting);
		if (result == VansSkyLighting::RebuildResult::Failed)
		{
			if (force)
			{
				m_SkyRebuildRequestEpoch.reset();
				m_SkyRebuildState = Vans::VansSkyLightingRebuildState::Failed;
			}
			VANS_LOG_WARN("[SkyLighting] Candidate capture rejected; retaining the published environment");
		}
		else if (force && result == VansSkyLighting::RebuildResult::Submitted)
			m_SkyRebuildState = Vans::VansSkyLightingRebuildState::Capturing;
	}

	bool VansVKDevice::PublishReadySkyLighting()
	{
		if (!m_Scene || !m_CurrentRenderSceneSnapshot.sceneReady) return true;
		if (m_SkyRebuildRequestEpoch != m_Scene->GetRenderSceneEpoch())
			m_SkyRebuildRequestEpoch.reset();
		auto& sky = m_Scene->GetMaterialManager()->m_SkyLighting;
		if (!sky.HasPendingRebuild()) return true;
		const bool explicitCapture = m_SkyRebuildRequestEpoch &&
			m_SkyRebuildState == Vans::VansSkyLightingRebuildState::Capturing;
		const auto status = sky.PollRebuild();
		if (status == VK_NOT_READY) return true;
		if (status != VK_SUCCESS)
		{
			m_DeviceLost = m_DeviceLost || status == VK_ERROR_DEVICE_LOST;
			sky.DiscardRebuild();
			if (explicitCapture)
			{
				m_SkyRebuildRequestEpoch.reset();
				m_SkyRebuildState = Vans::VansSkyLightingRebuildState::Failed;
			}
			VANS_LOG_WARN("[SkyLighting] Candidate discarded; retaining the published environment");
			return !m_DeviceLost;
		}
		// 区域 GI 描述符由两个帧槽共享，发布时退役实际旧提交。
		for (auto& slot : m_FrameContextRingSlots)
			if (&slot != m_ActiveFrameContextSlot && !WaitForFrameContextRingSlot(slot)) return false;

		m_SkyLightingPublication = sky.PublishRebuild(m_CurrentRenderSceneSnapshot.light.skyLighting.intensity);
		if (!m_SkyLightingPublication) return false;
		m_Scene->PublishSkyLightingDescriptors();
		rayTracingContext.RefreshSkyLightingBinding();
		m_GIDataDescSetGeneration.fill(0);
		m_Scene->GetMaterialManager()->m_SSGI.history.Invalidate();
		UpdateHairGILightingDescriptors(VansRenderPassManager::GetInstance());
		if (explicitCapture)
		{
			m_SkyRebuildRequestEpoch.reset();
			m_SkyRebuildState = Vans::VansSkyLightingRebuildState::Ready;
			VANS_LOG("[SkyLighting] Explicit environment rebuild published");
		}
		return true;
	}

	bool VansVKDevice::SubmitRecordedFrameCommands(VansFrameSubmitOrchestrator& graph, RecordedFrameSubmitPhase phase)
	{
        const bool final = phase == RecordedFrameSubmitPhase::Final;
        const bool geometry = phase == RecordedFrameSubmitPhase::Geometry;
        const bool shadows = phase == RecordedFrameSubmitPhase::Shadows;
        const VkFence graphicsFence = CurrentFrameContext().graphicsFence;
		graph.SetQueueTimelines(
			m_FrameQueueTimelines.IsReady() ? &m_FrameQueueTimelines : nullptr);
		graph.SetCrossFrameResourceLedger(
			m_ConfiguredFramesInFlight > 1 && m_FrameQueueTimelines.IsReady()
				? &m_CrossFrameResourceLedger : nullptr);
		struct VegetationFrameBufferAccess
		{
			VkBuffer buffer = VK_NULL_HANDLE;
			VansVegetationSystem::FrameBufferConsumer consumer =
				VansVegetationSystem::FrameBufferConsumer::ComputeOnly;
		};
		std::vector<VegetationFrameBufferAccess> vegetationFrameBuffers;
		if (m_Scene && m_Scene->GetVegetationCollection())
			m_Scene->GetVegetationCollection()->ForEachViewRelevant([&](VansVegetationSystem& system)
			{
				system.ForEachMutableFrameBuffer(GetFrameResourceSlot(), [&](VkBuffer buffer,
					VansVegetationSystem::FrameBufferConsumer consumer)
				{
					vegetationFrameBuffers.push_back({ buffer, consumer });
				});
			});
		const auto appendVegetationBuffers = [&vegetationFrameBuffers](
			VansFrameSubmitNode& node, VkPipelineStageFlags stages,
			VkAccessFlags access, bool write)
		{
			for (std::size_t index = 0; index < vegetationFrameBuffers.size(); ++index)
			{
				const auto& frameBuffer = vegetationFrameBuffers[index];
				using Consumer = VansVegetationSystem::FrameBufferConsumer;
				const bool transferRead = frameBuffer.consumer == Consumer::TransferRead;
				const bool transferWrite = frameBuffer.consumer == Consumer::TransferWrite;
				if (transferRead || transferWrite)
				{
					if (write) node.resources.push_back({ "GrassStateTransfer" + std::to_string(index),
						VK_PIPELINE_STAGE_TRANSFER_BIT,
						static_cast<VkAccessFlags>(transferWrite ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT),
						VK_IMAGE_LAYOUT_UNDEFINED, false, transferWrite, true, false,
						VansPhysicalResourceIdentity::ForBuffer(frameBuffer.buffer) });
					continue;
				}
				if (!write && frameBuffer.consumer ==
					VansVegetationSystem::FrameBufferConsumer::ComputeOnly)
					continue;
				const bool readOnly = frameBuffer.consumer == Consumer::ReadOnlyDraw;
				node.resources.push_back({ "VegetationFrameBuffer" + std::to_string(index),
					stages, readOnly ? VK_ACCESS_SHADER_READ_BIT : access,
					VK_IMAGE_LAYOUT_UNDEFINED, false, write && !readOnly, true, false,
					VansPhysicalResourceIdentity::ForBuffer(frameBuffer.buffer) });
			}
		};
		// When no scene is loaded, always use the single-submit path because
		// the async-compute command buffer was never recorded/submitted.
		if (!m_AsyncComputeEnabled || !m_Scene->IsSceneReady())
		{
			{
				VANS_PROFILE_SCOPE("Vulkan::QueueSubmit.Graphics", Vans::ProfileCategory::VulkanSubmit);
				VansFrameSubmitNode graphics;
				graphics.name = VansFrameSubmitNodeNames::GraphicsFrame;
				graphics.queue = VansQueueRole::Graphics;
				graphics.commandBuffers = { CurrentGraphicsCommandBuffer().GetVKCommandBuffer() };
				if (HasWindowPresentation())
				{
					graphics.externalWaits = {
						{ CurrentFrameContext().imageAcquiredSemaphore, SwapchainAcquireStages(m_PresentFinalDisplayToSwapchain) }
					};
					graphics.externalSignals = { { CurrentFrameContext().renderFinishedSemaphore, 0, false } };
				}
				graphics.fence = graphicsFence;
				if (m_Scene->IsSceneReady())
				{
					auto* renderPasses = VansRenderPassManager::GetInstance();
					const uint32_t gbufferTargetSlot = GetCurrentGBufferTargetSlot();
					constexpr const char* names[] = {
						"GBufferNormal", "GBuffer0", "GBuffer1", "GBuffer2",
						"MotionVector", "TreeLocalVisibility", "TerrainShadowHeightOffset", "Depth"
					};
					const std::array<VkImage, 8> images = {
						renderPasses->GetNormal(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer0(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer1(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer2(gbufferTargetSlot).GetImage(),
						renderPasses->GetMotionVector(gbufferTargetSlot).GetImage(),
                        renderPasses->GetTreeLocalVisibility(gbufferTargetSlot).GetImage(),
                        renderPasses->GetTerrainShadowHeightOffset(gbufferTargetSlot).GetImage(),
						renderPasses->GetDepth(gbufferTargetSlot).GetImage()
					};
					for (std::size_t index = 0; index < images.size(); ++index)
						graphics.resources.push_back({ names[index], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
							index + 1 == images.size() ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
								: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							true, true, false, false,
							VansPhysicalResourceIdentity::ForImage(images[index]) });
					graphics.resources.push_back({ "SceneColor",
						VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
						VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false,
						VansPhysicalResourceIdentity::ForImage(renderPasses->GetColor().GetImage()) });
                    AppendTransparencyFrameResources(graphics);
                    AppendOpaqueTemporalResources(graphics, true, true);
					graphics.resources.push_back({ "UpscalerOutput",
						VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
						VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false,
						VansPhysicalResourceIdentity::ForImage(m_UpscalerOutputImage.GetImage()) });
					graphics.resources.push_back({ "FinalDisplayColor",
						VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
						VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false,
						VansPhysicalResourceIdentity::ForImage(
							renderPasses->GetFinalDisplayColor().GetImage()) });
                    {
                        graphics.resources.push_back({ "DiffuseExitantRadianceHistory", VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            true, true, false, false, VansPhysicalResourceIdentity::ForImage(renderPasses->GetDiffuseExitantRadianceHistory().GetImage()) });
						if (auto* rain = m_Scene->GetRainRenderSystem())
						{
							if (auto* ripple = rain->GetSurfaceRippleImage())
								graphics.resources.push_back({ "SurfaceWeatherRippleNormal",
									VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
									VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
									VansPhysicalResourceIdentity::ForImage(ripple->GetImage()) });
						}
						if (auto* materials = m_Scene->GetMaterialManager())
						{
							if (!materials->m_GIReceiverVisibility.enabled)
								graphics.resources.push_back({ "GIReceiverVisibilityCurrent",
									VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT,
									VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false,
									VansPhysicalResourceIdentity::ForBuffer(
										materials->m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer()) });
							constexpr const char* runtimeNames[] = {
								VansMaterialManager::RT_HZB_RESULT,
								VansMaterialManager::RT_HZB_OCCLUSION_RESULT,
								VansMaterialManager::RT_GTAO_DEPTH,
								VansMaterialManager::RT_GTAO_EDGES,
								VansMaterialManager::RT_GTAO_RAW,
								VansMaterialManager::RT_GTAO_RESULT,
								VansMaterialManager::RT_CASCADE_SHADOW_MIN_MAX,
								VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT,
								VansVKAmbientSkyCache::TextureX,
								VansVKAmbientSkyCache::TextureY,
								VansVKAmbientSkyCache::TextureZ
							};
							constexpr const char* resourceNames[] = {
								"HZB", "OcclusionHZB", "GTAODepth",
								"GTAOEdges", "GTAORaw", "GTAO",
								"CascadeShadowMinMax", "ScreenSpaceShadow",
								"AmbientSkyCacheX", "AmbientSkyCacheY", "AmbientSkyCacheZ"
							};
							for (std::size_t index = 0; index < std::size(runtimeNames); ++index)
							{
								if (auto* texture = materials->GetRuntimeRenderTexture(runtimeNames[index]))
									graphics.resources.push_back({ resourceNames[index], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
										VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
										VK_IMAGE_LAYOUT_GENERAL, true, true, false, false,
										VansPhysicalResourceIdentity::ForImage(texture->GetImage().GetImage()) });
							}
	                    graphics.resources.push_back({"WorldShadowDepth",VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	                        static_cast<VkAccessFlags>(VK_ACCESS_SHADER_READ_BIT|(m_WorldShadowWritten?VK_ACCESS_MEMORY_WRITE_BIT:0)),
	                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_WorldShadowWritten,true,false,
	                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())});
							if (auto* preview = materials->GetRuntimeRenderTexture(
								VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW))
								AppendPhysicalImage(graphics, "PunctualShadowDebugPreview",
									preview->GetImage().GetImage(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									VK_ACCESS_SHADER_READ_BIT |
										(CurrentFrameContext().punctualShadowDebugPreviewWritten
											? VK_ACCESS_SHADER_WRITE_BIT : 0u),
									CurrentFrameContext().punctualShadowDebugPreviewWritten);
							AppendSSGIFrameResources(graphics, materials, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
							AppendSSRResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
							AppendTileLightBuffers(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true);
							appendVegetationBuffers(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, true);
							AppendNearMediaWrites(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
							AppendCloudViewResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
							AppendGIReceiverBuffers(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, false);
                            AppendGIReceiverBiasBuffer(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, true);
						}
						AppendWaterResources(graphics);
						AppendViewBackgroundSnapshot(graphics);
                        rayTracingContext.AppendFrameResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VansGIFrameAccess::Combined);
                        AppendHairDebugWrite(graphics);
                    }
                    AppendPostProcessWrites(graphics, true, true);
                    AppendFSRMaskWrites(graphics);
                    AppendOverlaySampledImages(graphics);
                }
                AppendVideoResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, true, true);
                m_Scene->AppendClothFrameResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, true);
                if(IsMainOpaqueGpuDrivenEnabled())
                {
                    m_MainCameraVisibilityState.AppendGpuDrawSnapshotProducerResources(graphics,
                        CurrentGraphicsCommandBuffer().GetVKCommandBuffer());
                    if(m_MainOpaqueGpuPrepared)
                    {
                        m_MainCameraVisibilityState.AppendGpuDrawSnapshotReadResources(graphics);
                        m_MainOpaqueGpuDraw.AppendPrepareAndDrawResources(graphics);
                    }
                    const auto currentVisibility=m_MainCameraVisibilityState.GetActiveVisibilityBuffer().GetNativeBuffer();
                    if(currentVisibility!=VK_NULL_HANDLE && m_MainCameraVisibilityState.HasRecordedActiveCull())
                        graphics.resources.push_back({"MainCameraVisibilityPhysical",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,true,
                            VansPhysicalResourceIdentity::ForBuffer(currentVisibility)});
                }
                graph.AddNode(std::move(graphics));
				graph.AddExternalPrerequisite(CurrentFrameSlot().projectPreludeCompletion);
                graph.AddQueueReadResources(VansQueueRole::Graphics,m_ProjectRenderPassRuntime.ExportedReadResources());
                graph.AddQueueReadResources(VansQueueRole::Graphics,m_Scene->TerrainInteractionReadResources());
				if (!graph.Execute())
				{
					VANS_LOG_ERROR("[VansVKDevice] Graphics frame not accepted: "
						<< graph.GetLastError());
                    return false;
				}
			}
			if (m_ActiveFrameContextSlot != nullptr)
			{
				if (!CurrentFrameContext().frameSubmitSucceeded && !CurrentFrameSlot().gpuWorkPending)
				{
					CurrentGraphicsCommandBuffer().ResetCommandBuffer(false);
				}
			}

		}
		else
		{
            if (!CurrentFrameContext().frameSubmitSucceeded ||
                !CurrentFrameContext().vegetationRecorded || !CurrentFrameContext().earlyAuxRecorded ||
                !CurrentFrameContext().asyncAtmosphereRecorded ||
                !CurrentFrameContext().gbufferRecorded || !CurrentFrameContext().giTraceRecorded ||
                !CurrentFrameContext().gbufferMaterialRecorded || !CurrentFrameContext().gtaoRecorded ||
                !CurrentFrameContext().asyncHZBRecorded || !CurrentFrameContext().graphicsSSRRecorded ||
                (!geometry && !CurrentFrameContext().shadowMapsRecorded) ||
                (!geometry && !shadows && (!CurrentFrameContext().graphicsScreenRecorded ||
                    !CurrentFrameContext().giProbeUpdateRecorded || !CurrentFrameContext().giDataRecorded)))
			{
				VANS_LOG_ERROR("[VansVKDevice] Skipping async frame submit because a prerequisite command buffer was not recorded.");
				ResolvePreparedFrameHistory(FrameHistoryOutcome::NotSubmitted);
				ResetAsyncFrameCommandBuffersAfterFailure();
				return false;
			}

			{
				VANS_PROFILE_SCOPE("Vulkan::QueueSubmit.AsyncFrameGraph", Vans::ProfileCategory::VulkanSubmit);
				auto* renderPasses = VansRenderPassManager::GetInstance();
				const auto cascadeShadowImage = VansPhysicalResourceIdentity::ForImage(
					renderPasses->GetShadowMap().GetImage());
				const auto punctualShadowImage0 = VansPhysicalResourceIdentity::ForImage(
					renderPasses->GetPunctualShadowAtlasImage(0));
				const auto punctualShadowImage1 = VansPhysicalResourceIdentity::ForImage(
					renderPasses->GetPunctualShadowAtlasImage(1));
				const auto cloudShadowImage = VansPhysicalResourceIdentity::ForImage(
					m_Scene->GetVolumetricCloudSystem()
						? m_Scene->GetVolumetricCloudSystem()->GetShadowImage() : VK_NULL_HANDLE);
				const auto atmosphereImages = m_Scene->GetAtmosphereSystem()
					? m_Scene->GetAtmosphereSystem()->GetResourceImages()
					: VansAtmosphereSystem::ResourceImages{};
				const auto transmittanceImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.transmittance);
				const auto multiScatteringImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.multiScattering);
				const auto skyViewImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.skyView);
				const auto aerialScatteringImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.aerialScattering);
				const auto aerialClearScatteringImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.aerialClearScattering);
				const auto aerialOpticalDepthImage = VansPhysicalResourceIdentity::ForImage(atmosphereImages.aerialOpticalDepth);
				VkImage surfaceRippleHandle = VK_NULL_HANDLE;
				if (auto* rain = m_Scene->GetRainRenderSystem())
				{
				if (auto* ripple = rain->GetSurfaceRippleImage())
					surfaceRippleHandle = ripple->GetImage();
				}
				const auto surfaceRippleImage = VansPhysicalResourceIdentity::ForImage(surfaceRippleHandle);
				const std::array<VansPhysicalResourceIdentity, 5> gbufferImages = {
					VansPhysicalResourceIdentity::ForImage(renderPasses->GetNormal(GetCurrentGBufferTargetSlot()).GetImage()),
					VansPhysicalResourceIdentity::ForImage(renderPasses->GetGbuffer0(GetCurrentGBufferTargetSlot()).GetImage()),
					VansPhysicalResourceIdentity::ForImage(renderPasses->GetGbuffer1(GetCurrentGBufferTargetSlot()).GetImage()),
					VansPhysicalResourceIdentity::ForImage(renderPasses->GetGbuffer2(GetCurrentGBufferTargetSlot()).GetImage()),
                    VansPhysicalResourceIdentity::ForImage(renderPasses->GetTreeLocalVisibility(GetCurrentGBufferTargetSlot()).GetImage())
				};
				const auto motionVectorImage = VansPhysicalResourceIdentity::ForImage(
				renderPasses->GetMotionVector(GetCurrentGBufferTargetSlot()).GetImage());
				const auto depthImage = VansPhysicalResourceIdentity::ForImage(
				renderPasses->GetDepth(GetCurrentGBufferTargetSlot()).GetImage());
				const auto receiverCurrentBuffer = VansPhysicalResourceIdentity::ForBuffer(
					m_Scene->GetMaterialManager()->m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer());
			const auto diffuseExitantRadianceHistoryImage = VansPhysicalResourceIdentity::ForImage(
				renderPasses->GetDiffuseExitantRadianceHistory().GetImage());
				const auto runtimeImage = [materials = m_Scene->GetMaterialManager()](const char* name)
				{
					auto* texture = materials ? materials->GetRuntimeRenderTexture(name) : nullptr;
					return VansPhysicalResourceIdentity::ForImage(
						texture ? texture->GetImage().GetImage() : VK_NULL_HANDLE);
				};
				const auto hzbImage = runtimeImage(VansMaterialManager::RT_HZB_RESULT);
				const auto occlusionHZBImage = runtimeImage(VansMaterialManager::RT_HZB_OCCLUSION_RESULT);
				const auto gtaoDepthImage = runtimeImage(VansMaterialManager::RT_GTAO_DEPTH);
				const auto gtaoEdgesImage = runtimeImage(VansMaterialManager::RT_GTAO_EDGES);
				const auto gtaoRawImage = runtimeImage(VansMaterialManager::RT_GTAO_RAW);
				const auto gtaoResultImage = runtimeImage(VansMaterialManager::RT_GTAO_RESULT);
				const auto cascadeShadowMinMaxImage = runtimeImage(VansMaterialManager::RT_CASCADE_SHADOW_MIN_MAX);
				const auto screenSpaceShadowImage = runtimeImage(VansMaterialManager::RT_SCREEN_SPACE_SHADOW_RESULT);
				const auto appendGBufferImages = [&gbufferImages](VansFrameSubmitNode& node,
					VkPipelineStageFlags stages, VkAccessFlags access, bool write)
				{
					constexpr const char* names[] = {
						"GBufferNormal", "GBuffer0", "GBuffer1", "GBuffer2", "TreeLocalVisibility"
					};
					for (std::size_t index = 0; index < gbufferImages.size(); ++index)
						node.resources.push_back({ names[index], stages, access,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, write,
							false, false, gbufferImages[index] });
				};

                const auto terrainShadowHeightOffsetImage = VansPhysicalResourceIdentity::ForImage(
                    renderPasses->GetTerrainShadowHeightOffset(GetCurrentGBufferTargetSlot()).GetImage());
                const auto appendTerrainShadowHeightOffset = [&terrainShadowHeightOffsetImage](
                    VansFrameSubmitNode& node, VkPipelineStageFlags stages, VkAccessFlags access, bool write)
                {
                    node.resources.push_back({ "TerrainShadowHeightOffset", stages, access,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, write, false, false, terrainShadowHeightOffsetImage });
                };

            if (graph.IsEmpty())
            {
				VansFrameSubmitNode vegetation;
				vegetation.name = VansFrameSubmitNodeNames::Vegetation;
				vegetation.queue = VansQueueRole::Compute;
				vegetation.commandBuffers = { CurrentAsyncFrameCommands().vegetation.GetVKCommandBuffer() };
				vegetation.signals = { VansSyncPoint::VegetationReady };
				vegetation.resources = {
					{ "VegetationDrawData", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false },
					// GrassCull / TreeCull sample the previous frame's occlusion pyramid.
					// Register that read instead of relying on compute-queue submission order.
					{ "OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, occlusionHZBImage }
				};
				appendVegetationBuffers(vegetation, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
					VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
					VK_ACCESS_TRANSFER_WRITE_BIT, true);
				vegetation.fence = CurrentFrameContext().vegetationFence;
				graph.AddNode(std::move(vegetation));

				VansFrameSubmitNode earlyAux;
				earlyAux.name = VansFrameSubmitNodeNames::EarlyAux;
				earlyAux.queue = VansQueueRole::Compute;
				earlyAux.commandBuffers = { CurrentAsyncFrameCommands().earlyAux.GetVKCommandBuffer() };
				earlyAux.resources = {
					{ "MainCameraCullObjects", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "MainCameraVisibility", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, true },
					{ "OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, occlusionHZBImage },
					{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false }
				};
				AppendTileLightBuffers(earlyAux, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_WRITE_BIT, true);
                if(IsMainOpaqueGpuDrivenEnabled())
                {
                    m_MainCameraVisibilityState.AppendGpuDrawSnapshotProducerResources(earlyAux,
                        CurrentAsyncFrameCommands().earlyAux.GetVKCommandBuffer());
                    const auto currentVisibility=m_MainCameraVisibilityState.GetActiveVisibilityBuffer().GetNativeBuffer();
                    if(currentVisibility!=VK_NULL_HANDLE && m_MainCameraVisibilityState.HasRecordedActiveCull())
                        earlyAux.resources.push_back({"MainCameraVisibilityPhysical",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,false,true,true,true,
                            VansPhysicalResourceIdentity::ForBuffer(currentVisibility)});
                }
				earlyAux.signals = { VansSyncPoint::TileLightReady };
				earlyAux.fence = CurrentFrameContext().earlyAuxFence;
				graph.AddNode(std::move(earlyAux));


            }

            if (!graph.ContainsNode(VansGIFrameSubmission::TraceName))
            {
				VansFrameSubmitNode gbuffer;
				gbuffer.name = VansFrameSubmitNodeNames::GBuffer;
				gbuffer.queue = VansQueueRole::Graphics;
				gbuffer.commandBuffers = { CurrentAsyncFrameCommands().gbuffer.GetVKCommandBuffer() };
				gbuffer.waits = {
					{ VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT }
				};
				gbuffer.signals = { VansSyncPoint::DepthReady };
				gbuffer.resources = {
					{ "VegetationDrawData", VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
						VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "MotionVector", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false, motionVectorImage },
					{ "Depth", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, false, false, depthImage },
					{ "SurfaceWeatherRippleNormal",
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, surfaceRippleImage }
				};
				appendVegetationBuffers(gbuffer,
					VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
					VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT, false);
				if (!m_Scene->GetCrowdDraws().empty())
				{
					for (const auto& crowd : m_Scene->GetCrowdDraws())
						if (crowd) crowd->AppendFrameResources(gbuffer, true);
					gbuffer.resources.push_back({"OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						occlusionHZBImage});
				}
				appendGBufferImages(gbuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
                appendTerrainShadowHeightOffset(gbuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
                AppendOpaqueTemporalResources(gbuffer,true,false);
				gbuffer.fence = CurrentFrameContext().gbufferFence;
				AppendVideoResources(gbuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, true, true);
                m_Scene->AppendClothFrameResources(gbuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, true);
                if(IsMainOpaqueGpuDrivenEnabled())
                {
                    // Acquires the snapshot copy (or carried prior compute data) before compaction.
                    gbuffer.waits.push_back({VansSyncPoint::TileLightReady,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT});
                    m_MainCameraVisibilityState.AppendGpuDrawSnapshotProducerResources(gbuffer,
                        CurrentAsyncFrameCommands().gbuffer.GetVKCommandBuffer());
                    if(m_MainOpaqueGpuPrepared)
                    {
                        m_MainCameraVisibilityState.AppendGpuDrawSnapshotReadResources(gbuffer);
                        m_MainOpaqueGpuDraw.AppendPrepareAndDrawResources(gbuffer);
                    }
                }
                graph.AddNode(std::move(gbuffer));

                VansFrameSubmitNode traceVideoInputs;
                AppendVideoResources(traceVideoInputs,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, true, false);
                auto giTrace = VansGIFrameSubmission::BuildTrace(
                    CurrentAsyncFrameCommands().giTrace.GetVKCommandBuffer(), CurrentFrameContext().giTraceFence,
                    std::move(traceVideoInputs.resources));
                rayTracingContext.AppendFrameResources(giTrace,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
                        VK_PIPELINE_STAGE_TRANSFER_BIT, VansGIFrameAccess::Trace);
                const bool fixedWorldGI=m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI;
                if(fixedWorldGI)
                {
                    constexpr VkPipelineStageFlags receiverStages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
                    giTrace.waits.push_back({VansSyncPoint::GBufferMaterialReady,receiverStages});
                    giTrace.resources.push_back({"GBuffer2",receiverStages,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,false,false,false,gbufferImages[3]});
                    giTrace.resources.push_back({"GBufferNormal",receiverStages,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,false,false,false,gbufferImages[0]});
                    giTrace.resources.push_back({"GBuffer1",receiverStages,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,false,false,false,gbufferImages[2]});
                    if(rayTracingContext.HasRecordedUniformProbeSurface(GetFrameRecordingSerial()))
                    {
                        giTrace.resources.push_back({"Depth",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,false,false,false,depthImage});
                        giTrace.resources.push_back({"SSGIProbeCacheSurface",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,true,true,true,false,
                            runtimeImage(VansVKSSGI::TextureProbeCacheSurface)});
                        const uint32_t write=m_Scene->GetMaterialManager()->m_SSGI.history.WriteIndex();
                        giTrace.resources.push_back({write?"SSGISurfaceHistoryB":"SSGISurfaceHistoryA",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,true,true,true,false,
                            runtimeImage(VansVKSSGI::SurfaceHistoryTexture(write))});
                    }
                    AppendGIReceiverBiasBuffer(giTrace,receiverStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,true);
                }
                else graph.AddNode(std::move(giTrace));
				VansFrameSubmitNode gbufferMaterial;
				gbufferMaterial.name = VansFrameSubmitNodeNames::GBufferMaterial;
				gbufferMaterial.queue = VansQueueRole::Graphics;
				gbufferMaterial.commandBuffers = { CurrentAsyncFrameCommands().gbufferMaterial.GetVKCommandBuffer() };
				gbufferMaterial.signals = { VansSyncPoint::GBufferMaterialReady };
				gbufferMaterial.resources = {
					{ "MotionVector", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
						VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false, motionVectorImage },
					{ "Depth", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, false, false, depthImage },
					{ "SurfaceWeatherRippleNormal", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
						true, false, true, false, surfaceRippleImage }
				};
				appendGBufferImages(gbufferMaterial, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
                appendTerrainShadowHeightOffset(gbufferMaterial, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
				gbufferMaterial.fence = CurrentFrameContext().gbufferMaterialFence;
				AppendVideoResources(gbufferMaterial, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, false, false);
                m_Scene->AppendClothFrameResources(gbufferMaterial,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,false);
                graph.AddNode(std::move(gbufferMaterial));


				VansFrameSubmitNode asyncHZB;
				asyncHZB.name = VansFrameSubmitNodeNames::AsyncHZB;
				asyncHZB.queue = VansQueueRole::Compute;
				asyncHZB.commandBuffers = { CurrentAsyncFrameCommands().asyncHZB.GetVKCommandBuffer() };
				// Sky motion uses the depth attachment. Sample only after it returns to read-only.
				asyncHZB.waits = {
					{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
				};
				asyncHZB.resources = {
					{ "Depth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, false, false, depthImage },
					{ "HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, hzbImage },
					{ "OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, occlusionHZBImage }
				};
				asyncHZB.signals = { VansSyncPoint::HZBReady };
				asyncHZB.fence = CurrentFrameContext().asyncHZBFence;
                if(fixedWorldGI)
                    asyncHZB.resources.push_back({"GBuffer2",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,true,false,false,false,gbufferImages[3]});
				graph.AddNode(std::move(asyncHZB));
                // 固定世界 trace 与 HZB 只读同帧 GBuffer；先发布 HZB，让 SSR 可与 probe trace 重叠。
                if(fixedWorldGI)graph.AddNode(std::move(giTrace));

				VansFrameSubmitNode gtao;
				gtao.name = VansFrameSubmitNodeNames::GTAO;
				gtao.queue = VansQueueRole::Compute;
				gtao.commandBuffers = { CurrentAsyncFrameCommands().gtao.GetVKCommandBuffer() };
				gtao.waits = {{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }};
				gtao.signals = { VansSyncPoint::GTAOReady };
				gtao.resources = {
					{ "GTAODepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoDepthImage },
					{ "GTAOEdges", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoEdgesImage },
					{ "GTAORaw", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoRawImage },
					{ "GTAO", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoResultImage },
					{ "GBufferNormal", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, false, false, gbufferImages[0] },
					{ "GBuffer1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, false, false, gbufferImages[2] },
					{ "GBuffer2", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, false, false, gbufferImages[3] }
				};
				if (m_AmbientSkyCacheFrameRecorded)
				{
					gtao.waits.push_back({ VansSyncPoint::GITraceReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT });
					rayTracingContext.GetGIWorld()->AppendFrameResources(gtao, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VansGIWorldFrameAccess::Sample);
					const char* const names[] = { "AmbientSkyCacheX", "AmbientSkyCacheY", "AmbientSkyCacheZ" };
					const char* const textures[] = { VansVKAmbientSkyCache::TextureX,
						VansVKAmbientSkyCache::TextureY, VansVKAmbientSkyCache::TextureZ };
					for (size_t index = 0; index < std::size(textures); ++index)
					{
						gtao.resources.push_back({ names[index], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
							VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
							VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
							runtimeImage(textures[index]) });
					}
				}
				gtao.fence = CurrentFrameContext().gtaoFence;
				graph.AddNode(std::move(gtao));

				VansFrameSubmitNode graphicsSSR;
				graphicsSSR.name = VansFrameSubmitNodeNames::GraphicsSSR;
				graphicsSSR.queue = VansQueueRole::Graphics;
				graphicsSSR.commandBuffers = { CurrentAsyncFrameCommands().graphicsSSR.GetVKCommandBuffer() };
				graphicsSSR.signals = { VansSyncPoint::SSRReady };
				if (IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::SSR))
				{
					graphicsSSR.waits = {{ VansSyncPoint::HZBReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }};
					graphicsSSR.resources = {
						{ "HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
						{ "MotionVector", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, false, false, motionVectorImage },
						// Read the previous frame before GraphicsMain overwrites this physical image.
						{ "SceneColor", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false,
							VansPhysicalResourceIdentity::ForImage(renderPasses->GetColor().GetImage()) }
					};
					appendGBufferImages(graphicsSSR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, false);
					AppendSSRResources(graphicsSSR,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
							VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
						VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
							VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
				}
				graphicsSSR.fence = CurrentFrameContext().graphicsSSRFence;
				graph.AddNode(std::move(graphicsSSR));


            }
            const auto submitReadyPrefix = [&]()
            {
                graph.AddExternalPrerequisite(CurrentFrameSlot().projectPreludeCompletion);
                graph.AddExternalPrerequisite(m_SkyLightingPublication);
                if (m_TextureStreaming && m_VansVKGraphicsQueue != m_VansVKComputeQueue)
                    graph.AddExternalPrerequisite(m_TextureStreaming->PendingComputeAcquire());
                graph.AddQueueReadResources(VansQueueRole::Graphics, m_ProjectRenderPassRuntime.ExportedReadResources());
                graph.AddQueueReadResources(VansQueueRole::Graphics, m_Scene->TerrainInteractionReadResources());
                const bool submitted = graph.ExecuteRecordedPrefix();
                if (graph.WasDeviceLost())
                    CompleteFrameSubmission(false);
                return submitted;
            };
            if (geometry)
                return submitReadyPrefix();

            if (!graph.ContainsNode(VansFrameSubmitNodeNames::ShadowMaps))
            {
				VansFrameSubmitNode shadowMaps;
				shadowMaps.name = VansFrameSubmitNodeNames::ShadowMaps;
				shadowMaps.queue = VansQueueRole::Graphics;
				shadowMaps.commandBuffers = { CurrentAsyncFrameCommands().shadowMaps.GetVKCommandBuffer() };
				shadowMaps.waits = {
					{ VansSyncPoint::VegetationReady, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT }
				};
				shadowMaps.signals = { VansSyncPoint::ShadowMapsReady };
				shadowMaps.resources = {
					{ "VegetationDrawData", VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
						VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "CascadeShadowMap", VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false, cascadeShadowImage },
					{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false, punctualShadowImage0 },
					{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false, punctualShadowImage1 }
				};
                shadowMaps.resources.push_back({"WorldShadowDepth",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    static_cast<VkAccessFlags>(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|(m_WorldShadowWritten?(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT):0)),
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_WorldShadowWritten,true,false,
                    VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())});
				appendVegetationBuffers(shadowMaps,
					VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
					VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT, false);
				for (const auto& crowd : m_Scene->GetCrowdDraws())
					if (crowd) crowd->AppendFrameResources(shadowMaps, false);
				shadowMaps.fence = CurrentFrameContext().shadowMapsFence;
                if (m_CascadeShadowReuseRead)
                    shadowMaps.resources.push_back({"CascadeStaticDepthCache",
                        VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                        static_cast<VkAccessFlags>(VK_ACCESS_TRANSFER_READ_BIT|(m_CascadeShadowReuseWritten?VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT:0)),
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_CascadeShadowReuseWritten,true,false,
                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetCascadeShadowReuseImage())});
				AppendVideoResources(shadowMaps, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, false, false);
                m_Scene->AppendClothFrameResources(shadowMaps,
                    VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, false);
                graph.AddNode(std::move(shadowMaps));
            }
            if (shadows)
                return submitReadyPrefix();

            {

                // A shared atmosphere LUT write may wait for the previous
                // GraphicsMain. Keep independent GI tracing ahead of that
                // queue wait; LUTs still finish before every current consumer.
				VansFrameSubmitNode asyncAtmosphere;
				asyncAtmosphere.name = VansFrameSubmitNodeNames::AsyncAtmosphere;
				asyncAtmosphere.queue = VansQueueRole::Compute;
				asyncAtmosphere.commandBuffers = { CurrentAsyncFrameCommands().asyncAtmosphere.GetVKCommandBuffer() };
				const bool staticLutsWritten = CurrentFrameContext().atmosphereStaticLutsWritten;
				if (staticLutsWritten && m_ConfiguredFramesInFlight == 1)
				{
					const auto capture = m_Scene->GetMaterialManager()->m_SkyLighting.RebuildCompletion();
					if (capture) asyncAtmosphere.externalWaits.push_back({capture.semaphore,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, capture.value, true});
				}
				const VkAccessFlags staticLutAccess = staticLutsWritten
					? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT
					: VK_ACCESS_SHADER_READ_BIT;
				asyncAtmosphere.resources = {
					{ "AtmosphereTransmittance", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						staticLutAccess,
						VK_IMAGE_LAYOUT_GENERAL, true, staticLutsWritten, true, false, transmittanceImage },
					{ "AtmosphereMultiScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						staticLutAccess,
						VK_IMAGE_LAYOUT_GENERAL, true, staticLutsWritten, true, false, multiScatteringImage },
					{ "AtmosphereSkyView", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, skyViewImage },
					{ "AtmosphereAerialScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, aerialScatteringImage },
					{ "AtmosphereAerialClearScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, aerialClearScatteringImage },
					{ "AtmosphereAerialOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, aerialOpticalDepthImage },
					{ "CloudShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, cloudShadowImage }
				};
				asyncAtmosphere.signals = { VansSyncPoint::AtmosphereReady };
				asyncAtmosphere.fence = CurrentFrameContext().asyncAtmosphereFence;
				graph.AddNode(std::move(asyncAtmosphere));

            }
                auto giProbeUpdate = VansGIFrameSubmission::BuildUpdate(
                    CurrentAsyncFrameCommands().giProbeUpdate.GetVKCommandBuffer(), CurrentFrameContext().giProbeUpdateFence);
                giProbeUpdate.resources = {
                    { "CascadeShadowMap", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, cascadeShadowImage },
                    { "PunctualShadowAtlas0", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage0 },
                    { "PunctualShadowAtlas1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage1 },
                    { "RayTracingGI", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
                };
                rayTracingContext.AppendFrameResources(giProbeUpdate,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
                        VK_PIPELINE_STAGE_TRANSFER_BIT, VansGIFrameAccess::ProbeUpdate);
                AppendVideoResources(giProbeUpdate, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, true);
                graph.AddNode(std::move(giProbeUpdate));
				VansFrameSubmitNode giData;
				giData.name = VansFrameSubmitNodeNames::GIData;
				giData.queue = VansQueueRole::Compute;
				giData.commandBuffers = { CurrentAsyncFrameCommands().giData.GetVKCommandBuffer() };
				giData.waits = {
					{ VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
				};
				giData.resources = {
					{ "CascadeShadowMap", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, cascadeShadowImage },
					{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage0 },
					{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage1 },
					{ "HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
					{ "RayTracingGI", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "PreConvolvedDiffuseEnvironment", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "GIData", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
				};
				appendGBufferImages(giData, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
			giData.resources.push_back({ "DiffuseExitantRadianceHistory",
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false,
				diffuseExitantRadianceHistoryImage });
				AppendSSGIFrameResources(giData, m_Scene->GetMaterialManager(),
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
				rayTracingContext.AppendFrameResources(giData,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
                        VK_PIPELINE_STAGE_TRANSFER_BIT, VansGIFrameAccess::Receiver);
				AppendGIReceiverBuffers(giData,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR |
						VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
						VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, !m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI);
                if (m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI)
                    AppendGIReceiverBiasBuffer(giData,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,false);
				giData.signals = { VansSyncPoint::GIDataReady };
				giData.fence = CurrentFrameContext().giDataFence;
				AppendVideoResources(giData, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, true);
                graph.AddNode(std::move(giData));

				const bool earlyCloud = CanRecordCloudBeforeOpaque(m_CurrentFramePlan);
				VansFrameSubmitNode graphicsScreen;
				graphicsScreen.name = VansFrameSubmitNodeNames::GraphicsScreen;
				graphicsScreen.queue = VansQueueRole::Graphics;
				graphicsScreen.commandBuffers = { CurrentAsyncFrameCommands().graphicsScreen.GetVKCommandBuffer() };
				graphicsScreen.waits = {
					{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::HZBReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::AtmosphereReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
				};
				graphicsScreen.signals = { VansSyncPoint::ScreenLightingReady };
				graphicsScreen.resources = {
					{ "Depth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, false, false, depthImage },
					{ "CascadeShadowMap", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, cascadeShadowImage },
					{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage0 },
					{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage1 },
					{ "HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
					{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false },
					{ "CascadeShadowMinMax", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false, cascadeShadowMinMaxImage },
                    {"WorldShadowDepth",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,false,true,false,
                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())},
					{ "ScreenSpaceShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false, screenSpaceShadowImage },
					{ "ScreenLightingData", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false },
					{ "AtmosphereTransmittance", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, transmittanceImage },
					{ "AtmosphereMultiScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, multiScatteringImage },
					{ "AtmosphereSkyView", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, skyViewImage },
					{ "PreConvolvedDiffuseEnvironment", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "CloudShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, cloudShadowImage },
					{ "LocalMediaInjection", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false },
					{ "LocalMediaScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false },
					{ "LocalMediaOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
				};
				if (CurrentFrameContext().punctualShadowDebugPreviewWritten)
				{
					if (auto* materials = m_Scene->GetMaterialManager())
						if (auto* preview = materials->GetRuntimeRenderTexture(
							VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW))
							AppendPhysicalImage(graphicsScreen, "PunctualShadowDebugPreview",
								preview->GetImage().GetImage(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
								VK_ACCESS_SHADER_WRITE_BIT, true);
				}
				AppendTileLightBuffers(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
				AppendNearMediaWrites(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
				if (earlyCloud)
				{
					for (const char* name : {"CloudRadiance", "CloudDepth", "CloudOpticalDepth"})
						graphicsScreen.resources.push_back({name, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
							VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false});
					AppendCloudViewResources(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_WRITE_BIT);
				}
				appendGBufferImages(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
                appendTerrainShadowHeightOffset(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
				graphicsScreen.fence = CurrentFrameContext().graphicsScreenFence;
				AppendVideoResources(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, true);
                graph.AddNode(std::move(graphicsScreen));

				VansFrameSubmitNode graphicsMain;
				graphicsMain.name = VansFrameSubmitNodeNames::GraphicsMain;
				graphicsMain.queue = VansQueueRole::Graphics;
				graphicsMain.commandBuffers = { CurrentGraphicsCommandBuffer().GetVKCommandBuffer() };
				graphicsMain.waits = {
					{ VansSyncPoint::ScreenLightingReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT },
					{ VansSyncPoint::GIDataReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT },
					// The editor can visualize GTAO through a compute pass in the same submission.
					{ VansSyncPoint::GTAOReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT },
					// The tail also overwrites SceneColor through transfer/layout operations.
					{ VansSyncPoint::SSRReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT },
				};
				if (HasWindowPresentation())
				{
					graphicsMain.externalWaits = {
						{ CurrentFrameContext().imageAcquiredSemaphore, SwapchainAcquireStages(m_PresentFinalDisplayToSwapchain) }
					};
					graphicsMain.externalSignals = { { CurrentFrameContext().renderFinishedSemaphore, 0, false } };
				}
				const VkAccessFlags cloudAccess = VK_ACCESS_SHADER_READ_BIT |
					static_cast<VkAccessFlags>(earlyCloud ? 0u : VK_ACCESS_SHADER_WRITE_BIT);
				graphicsMain.resources = {
					{ "Depth", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
						VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
						VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
						true, true, false, false, depthImage },
					{ "MotionVector", VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
						true, false, false, false, motionVectorImage },
					{ "SurfaceWeatherRippleNormal",
						VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
						true, false, true, false, surfaceRippleImage },
					{ "CascadeShadowMap", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, cascadeShadowImage },
					{ "WorldShadowDepth", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false,
						VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage()) },
					{ "PunctualShadowAtlas0", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage0 },
					{ "PunctualShadowAtlas1", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, punctualShadowImage1 },
					{ "TileLightLists", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false },
					{ "AtmosphereTransmittance", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, transmittanceImage },
					{ "AtmosphereMultiScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, multiScatteringImage },
					{ "AtmosphereSkyView", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, skyViewImage },
					{ "AtmosphereAerialScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, aerialScatteringImage },
					{ "AtmosphereAerialClearScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, aerialClearScatteringImage },
					{ "AtmosphereAerialOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, aerialOpticalDepthImage },
					{ "PreConvolvedDiffuseEnvironment", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "PreConvolvedSpecularEnvironment", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "SkySHCoefficients", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "CloudRadiance", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						cloudAccess, VK_IMAGE_LAYOUT_GENERAL, true, !earlyCloud, true, false },
					{ "CloudDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						cloudAccess, VK_IMAGE_LAYOUT_GENERAL, true, !earlyCloud, true, false },
					{ "CloudOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						cloudAccess, VK_IMAGE_LAYOUT_GENERAL, true, !earlyCloud, true, false },
					{ "CloudShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, cloudShadowImage },
					{ "LocalMediaInjection", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "LocalMediaScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "LocalMediaOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "GIData", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
                    { "RayTracingGI", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "AmbientSkyCacheX", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						runtimeImage(VansVKAmbientSkyCache::TextureX) },
					{ "AmbientSkyCacheY", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						runtimeImage(VansVKAmbientSkyCache::TextureY) },
					{ "AmbientSkyCacheZ", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						runtimeImage(VansVKAmbientSkyCache::TextureZ) },
					{ "GTAO", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, gtaoResultImage },
					{ "ScreenLightingData", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, false, false },
					{ "ScreenSpaceShadow", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, false, false, screenSpaceShadowImage },
					{ "SceneColor", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
						VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
							(m_TransparencyFrameRecorded ? VK_ACCESS_SHADER_READ_BIT : 0u),
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false,
						VansPhysicalResourceIdentity::ForImage(renderPasses->GetColor().GetImage()) }
				};
				appendGBufferImages(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
                appendTerrainShadowHeightOffset(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
			graphicsMain.resources.push_back({ "DiffuseExitantRadianceHistory",
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false,
				diffuseExitantRadianceHistoryImage });
				graphicsMain.resources.push_back({ "SSGIFilterResult",
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
				runtimeImage(VansVKSSGI::TextureFilterResult) });
				graphicsMain.resources.push_back({ "SSRAAResult",
					VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
					runtimeImage(VansMaterialManager::RT_SSRAA_RESULT) });
			graphicsMain.resources.push_back({ "GIReceiverVisibilityCurrent",
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false,
				receiverCurrentBuffer });
				AppendTileLightBuffers(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
				AppendNearMediaReads(graphicsMain,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT);
				AppendCloudViewResources(graphicsMain,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, cloudAccess);
			AppendWaterResources(graphicsMain);
                AppendViewBackgroundSnapshot(graphicsMain);
            AppendTransparencyFrameResources(graphicsMain);
            AppendOpaqueTemporalResources(graphicsMain, false, true);
            AppendPostProcessWrites(graphicsMain, true, true);
            AppendHairDebugWrite(graphicsMain);
			AppendFSRMaskWrites(graphicsMain);
			AppendOverlaySampledImages(graphicsMain);
			if (auto* materials = m_Scene->GetMaterialManager())
				if (auto* preview = materials->GetRuntimeRenderTexture(
					VansMaterialManager::RT_PUNCTUAL_SHADOW_DEBUG_PREVIEW))
					AppendPhysicalImage(graphicsMain, "PunctualShadowDebugPreview",
						preview->GetImage().GetImage(), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, false);
			rayTracingContext.AppendFrameResources(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VansGIFrameAccess::Sample);
			graphicsMain.resources.push_back({ "UpscalerOutput",
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false,
				VansPhysicalResourceIdentity::ForImage(m_UpscalerOutputImage.GetImage()) });
			graphicsMain.resources.push_back({ "FinalDisplayColor",
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false,
				VansPhysicalResourceIdentity::ForImage(
					renderPasses->GetFinalDisplayColor().GetImage()) });
				graphicsMain.fence = graphicsFence;
				CurrentFrameSlot().submittedWithAsyncCompute = true;
				AppendVideoResources(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, true);
                m_Scene->AppendClothFrameResources(graphicsMain,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,false);
                graph.AddNode(std::move(graphicsMain));

				graph.AddExternalPrerequisite(CurrentFrameSlot().projectPreludeCompletion);
				graph.AddExternalPrerequisite(m_SkyLightingPublication);
				if (m_TextureStreaming && m_VansVKGraphicsQueue != m_VansVKComputeQueue)
					graph.AddExternalPrerequisite(m_TextureStreaming->PendingComputeAcquire());
                graph.AddQueueReadResources(VansQueueRole::Graphics,m_ProjectRenderPassRuntime.ExportedReadResources());
                graph.AddQueueReadResources(VansQueueRole::Graphics,m_Scene->TerrainInteractionReadResources());
				if (!graph.Execute())
				{
					VANS_LOG_ERROR("[VansVKDevice] Async frame not accepted: " << graph.GetLastError());
					if (!CurrentFrameSlot().gpuWorkPending) ResetAsyncFrameCommandBuffersAfterFailure();
					return false;
				}
			}

		}

        if (final)
        {
            static const std::uint64_t auditSerial = [] {
                const auto* value = std::getenv("FORESTENGINE_FRAME_WAIT_AUDIT_FRAME");
                return value ? std::strtoull(value, nullptr, 10) : 0ull;
            }();
            if (auditSerial && GetFrameRecordingSerial() == auditSerial)
            {
                VANS_LOG("[FrameWaitAudit] begin serial=" << auditSerial
                    << " slots=" << m_ConfiguredFramesInFlight
                    << "; requirements only, not measured GPU stall time");
                for (const auto& slot : m_FrameContextRingSlots)
                    if (!slot.submitGraph.IsEmpty())
                        VANS_LOG("[FrameWaitAudit] slot=" << slot.slotIndex << " serial=" << slot.frameContext.frameNumber
                            << "\n" << slot.submitGraph.BuildCrossFrameWaitSummary());
                VANS_LOG("[FrameWaitAudit] end serial=" << auditSerial);
            }
        }

		return true;
	}

	void VansVKDevice::Present()
	{
		if (m_RenderTextureCatalogRequested.load(std::memory_order_acquire)) RefreshRuntimeRenderTextureCatalog();
		VANS_PROFILE_SCOPE("Vulkan::Present", Vans::ProfileCategory::VulkanSubmit);
		m_pActiveCommandBuffer = &m_MaintenanceGraphicsCommandBuffer;
		if (!CurrentFrameContext().frameSubmitSucceeded)
		{
			ResolvePreparedFrameHistory(FrameHistoryOutcome::NotSubmitted);
			rayTracingContext.DiscardGIProbeUpdate(GetFrameRecordingSerial());
            const auto& slot = CurrentFrameSlot();
            if (!slot.gpuWorkPending)
                CurrentGraphicsCommandBuffer().ResetCommandBuffer(false);
			VANS_LOG_ERROR("[VansVKDevice] Skipping present because frame recording failed before submit.");
			return;
		}
		if (m_Scene->IsSceneReady())
		{
			VansRenderPassManager::GetInstance()->RecordFrameBufferImageLayoutReset(
				CurrentGraphicsCommandBuffer(), GetCurrentGBufferTargetSlot());
		}

		{
			VANS_PROFILE_SCOPE("Vulkan::EndCommandBuffer", Vans::ProfileCategory::VulkanSubmit);
			// A separate endpoint includes overlay/status work after scene rendering.
			{ VANS_GPU_SCOPE(CurrentGraphicsCommandBuffer().GetVKCommandBuffer(), "Graphics Frame Tail"); }
			if (!CurrentGraphicsCommandBuffer().EndCommandBufferRecord())
			{
				CurrentFrameContext().frameSubmitSucceeded = false;
				VANS_LOG_ERROR("[VansVKDevice] Failed to end main graphics command buffer.");
			}
		}

		CompleteFrameSubmission(CurrentFrameContext().frameSubmitSucceeded && SubmitRecordedFrameCommands(CurrentFrameSubmitGraph(), RecordedFrameSubmitPhase::Final));

		if (!CurrentFrameContext().frameSubmitSucceeded)
		{
			VANS_LOG_ERROR("[VansVKDevice] Skipping present because frame submit/reset failed.");
			return;
		}
		if (CurrentFrameContext().atmosphereStaticLutsWritten && m_Scene)
		{
			if (auto* atmosphere = m_Scene->GetAtmosphereSystem())
				atmosphere->CommitStaticLutUpdate();
		}
		if (HasWindowPresentation())
		{
			if (m_ActiveFrameContextSlot != nullptr)
			{
				if (m_SwapChainImageIndex < m_SwapchainImageInFlightFences.size())
					m_SwapchainImageInFlightFences[m_SwapChainImageIndex] = CurrentFrameContext().graphicsFence;
			}

			{
				VANS_PROFILE_SCOPE("Vulkan::PresentImage", Vans::ProfileCategory::VulkanSubmit);
				const VkResult presentResult = m_VansVKSurface.PresentImage(
					m_VansVKGraphicsQueue,
					{ CurrentFrameContext().renderFinishedSemaphore },
					m_SwapChainImageIndex);
				if (presentResult == VK_SUCCESS || presentResult == VK_SUBOPTIMAL_KHR)
				{
					m_SwapchainAcquireState = SwapchainAcquireState::None;
	#if VANS_PROFILER_ENABLED
					Vans::VansProfiler::Get().RecordPresentQueued();
	                // 实际成功 Present 处的可选 CPU 诊断桥；
	                // 同映射重复写入幂等。
	                Vans::VansProfiler::Get().RecordInputBackendSerial(GetFrameRecordingSerial());
	#endif
				}
				if (presentResult != VK_SUCCESS && presentResult != VK_SUBOPTIMAL_KHR)
				{
					m_DeviceLost = m_DeviceLost || presentResult == VK_ERROR_DEVICE_LOST;
					CurrentFrameContext().frameSubmitSucceeded = false;
					CurrentFrameContext().surfaceResizeRequired = presentResult == VK_ERROR_OUT_OF_DATE_KHR;
					if (CurrentFrameContext().surfaceResizeRequired)
						VANS_LOG("[VansVKDevice] Swapchain presentation is out of date; requesting surface resize.");
					else
						VANS_LOG_ERROR("[VansVKDevice] Queue present failed. VkResult=" << static_cast<int>(presentResult));
				}
			}
		}

		if (CurrentFrameContext().frameSubmitSucceeded)
		{
			if (CurrentFrameSlot().submittedWithAsyncCompute || m_VansVKGraphicsQueue == m_VansVKComputeQueue)
				m_SkyLightingPublication = {};
			SubmitSkyLightingRebuild();
		}
		m_CurrentFrameContextSlotIndex =
			(m_CurrentFrameContextSlotIndex + 1) % m_ConfiguredFramesInFlight;
		if (m_ReflectionProbeUpload && m_Scene && CurrentFrameContext().frameSubmitSucceeded)
		{
			m_Scene->GetReflectionProbeSystem()->SubmitStreamingTail(*m_ReflectionProbeUpload);
			m_DeviceLost = m_DeviceLost || m_ReflectionProbeUpload->LastSubmitResult() == VK_ERROR_DEVICE_LOST;
		}
	}

	void VansVKDevice::AfterRendering()
	{
		m_pActiveCommandBuffer = &m_MaintenanceGraphicsCommandBuffer;
		WaitForDevice();
		// Noesis IRenderer instances are RT-affine and must be shut down before
		// their render passes and Vulkan device resources are destroyed.
		VansRuntime::VansUISystem::Get().ShutdownRendering();
		DestroyParallelCommandRecording();
		DestroyHairLightingDescriptors();
		DestroyHairCompositeDescriptors();
		DestroyTransmissionGlassDescriptors();
		DestroyTransparencyResources();
		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->DestroyRenderPass();
		// Upscaler contexts own backend GPU resources and must be released on the
		// render thread after GPU quiescence, before bootstrap destroys Vulkan.
		CleanupUpscalerResources();
		m_DrawInstanceArena.Destroy(m_VansVKLogicDevice);
		m_ProjectRenderPassRuntime.ShutdownAtIdle();
		m_RenderTextureCatalog.Clear();
        m_MainOpaqueGpuDraw.Release(m_VansVKLogicDevice);
		m_MainCameraVisibilityState.ReleaseGpuResources(m_VansVKLogicDevice);
		DestroyLightFrameResources();
		DestroyCameraFrameResources();

		for (VkSemaphore& semaphore : m_SwapchainImageRenderFinishedSemaphores)
			DestroyVKSemaphore(semaphore);
		m_SwapchainImageRenderFinishedSemaphores.clear();
		DestroyFrameContextRingResources();
	}

    void VansVKDevice::RecordCascadeShadowLayer(VansRenderPassManager* passes,VansVKCommandBuffer& command,int cascade)
    {
        VANS_PROFILE_SCOPE("RenderRecord::CascadeShadow",Vans::ProfileCategory::CommandRecord);
        const auto info=passes->GetRenderPassRuntimeInfo(passes->m_VansShadowPass,cascade,0);
        auto passState=m_globalRenderStateData;
        passState.currentRenderPass=info.renderPass;passState.currentSubpass=info.subpass;
        passState.viewport=info.viewport;passState.scissor=info.scissor;
        auto& submission=m_CascadeShadowReuseSubmission;
        auto& input=m_CascadeShadowReuseInput;
        const bool prepared=m_Scene->PrepareShadowDrawSubmission(passState,m_CurrentCascadeShadowDrawPlan,input.prepared);
        const bool keyReady=prepared && m_Scene->BuildCascadeShadowReuseInput(cascade,input);
        // 只有原资源已完整存在且不需丢弃时才提前只比较 key。
        // 首次分配/场景丢弃仍放在成功 Finalize 后，保留原失败时序。
        const bool staged=keyReady && passes->GetCascadeShadowReuseImage()!=VK_NULL_HANDLE && !m_CascadeShadowReuseNeedsDiscard;
        bool rebuilt=false;
        if (staged)
        {
            input.key.imageGeneration=passes->GetCascadeShadowReuseGeneration();
            rebuilt=m_CascadeShadowReuse.Stage(cascade,input.key,GetFrameRecordingSerial());
        }
        const auto mode=staged && !rebuilt ? VansShadowPacketMaterialization::DynamicOnly : VansShadowPacketMaterialization::All;
        const bool built=prepared && m_Scene->MaterializeShadowDrawSubmission(passState,input.prepared,mode,submission);
        if (!prepared) submission.Clear();
        bool reusable=false;
        if (built && keyReady)
        {
            bool partitioned=true;
            if (mode==VansShadowPacketMaterialization::DynamicOnly)
            {
                input.staticBatches.clear();input.dynamicBatches=submission.batches;
            }
            else partitioned=input.Partition(submission);
            bool created=false;
            reusable=partitioned && passes->EnsureCascadeShadowReuseResources(created);
            if (created || (reusable && m_CascadeShadowReuseNeedsDiscard))
            {
                m_CascadeShadowReuse.Invalidate();passes->DiscardCascadeShadowReuseImage();
                m_CascadeShadowReuseNeedsDiscard=false;
            }
            if (reusable && !staged)
            {
                input.key.imageGeneration=passes->GetCascadeShadowReuseGeneration();
                rebuilt=m_CascadeShadowReuse.Stage(cascade,input.key,GetFrameRecordingSerial());
            }
        }
        // 所有借用在下一个 view/recording context 前结束，提交包只保留物化后的值。
        input.prepared.ReleaseReferences();
        if (reusable)
        {
            if (rebuilt)
            {
                passes->PrepareCascadeShadowReuseImage(command);
                passes->BeginRenderPass(passes->m_VansStaticShadowPass,command,m_globalRenderStateData,cascade);
                {
                    VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.StaticDepth.Record",Vans::VansGpuQueueLane::Graphics);
                    VansDrawSubmission::RecordBatches(command,submission,input.staticBatches,0,input.staticBatches.size());
                }
                passes->EndRenderPass(command,m_globalRenderStateData);
                m_CascadeShadowReuseWritten=true;
            }
            {
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.StaticDepth.Copy",Vans::VansGpuQueueLane::Graphics);
                passes->CopyCascadeShadowReuseDepth(command,cascade);
            }
            m_CascadeShadowReuseRead=true;
            passes->BeginRenderPass(passes->m_VansShadowLoadPass,command,m_globalRenderStateData,cascade);
            {
                VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.PacketCasters",Vans::VansGpuQueueLane::Graphics);
                VansDrawSubmission::RecordBatches(command,submission,input.dynamicBatches,0,input.dynamicBatches.size());
            }
        }
        else
        {
            m_CascadeShadowReuse.InvalidateView(cascade);
            passes->BeginRenderPass(passes->m_VansShadowPass,command,m_globalRenderStateData,cascade);
            if (built)
            {
                VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.PacketCasters",Vans::VansGpuQueueLane::Graphics);
                VansDrawSubmission::Record(command,submission,0,submission.batches.size());
            }
        }
        // Hair 的 packet/Shader/录制沿用原路径；植被和地形继续每帧完整绘制。
        m_Scene->DrawVegetationShadowNode(command,m_globalRenderStateData);
        for (const auto& crowd : m_Scene->GetCrowdDraws())
            if (crowd) crowd->RecordDraw(command, m_globalRenderStateData, cascade,
                m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
        {
            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.Terrain",Vans::VansGpuQueueLane::Graphics);
            m_Scene->DrawTerrainNode(true);
        }
        passes->EndRenderPass(command,m_globalRenderStateData);
    }

	void VansVKDevice::DrawShadowMap(VansRenderPassManager* renderPassManager, VkCommandBuffer& cmd)
	{
		VANS_PROFILE_SCOPE("RenderRecord::CascadeShadow", Vans::ProfileCategory::CommandRecord);
		m_Scene->DrawShadowNodes(m_CurrentCascadeShadowDrawPlan);
		for (const auto& crowd : m_Scene->GetCrowdDraws())
			if (crowd) crowd->RecordDraw(GetCommandBuffer(), m_globalRenderStateData, m_globalRenderStateData.cascadeIndex,
				m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		{
			VANS_GPU_SCOPE_LANE(cmd, "CSM.Terrain", Vans::VansGpuQueueLane::Graphics);
			m_Scene->DrawTerrainNode(true);
		}
	}

	void VansVKDevice::DrawSkyMotionVectorPass(VansVKCommandBuffer& commandBuffer)
	{
		VANS_PROFILE_SCOPE("RenderRecord::SkyMotionVector", Vans::ProfileCategory::CommandRecord);
		VansGraphicsShader* shader =
			VansShaderManager::Get().FindGraphicsShader("SkyMotionVector");
		if (shader == nullptr || m_Scene == nullptr)
			return;
		m_globalRenderStateData.vertexInputBindingDescriptions = nullptr;
		m_globalRenderStateData.vertexInputAttributeDescriptions = nullptr;
		std::vector<VkDescriptorSetLayout> layouts = {
			m_Scene->GetGlobalDescriptorSetLayout()
		};
		std::vector<VkDescriptorSet> sets = {
			m_Scene->GetGlobalDescriptorSet()
		};
		if (commandBuffer.EnsureGraphicsShader(
			*shader, m_globalRenderStateData, layouts) == nullptr)
			return;
		commandBuffer.BindDescriptorSets(
			VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, sets, {});
		commandBuffer.BindGraphicsPipeline(*shader->GetGraphicsPipeline());
		commandBuffer.Draw(3, 1, 0, 0);
	}

	void VansVKDevice::DrawPunctualShadowMap(uint32_t atlasIndex)
	{
		VANS_PROFILE_SCOPE("RenderRecord::PunctualShadow", Vans::ProfileCategory::CommandRecord);
		if (m_Scene == nullptr || m_pActiveCommandBuffer == nullptr)
			return;

		VkClearAttachment clearAttachment{};
		clearAttachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		clearAttachment.clearValue.depthStencil = { 1.0f, 0 };

		const auto& jobs = m_CurrentRenderSceneSnapshot.punctualShadowJobs;
		const auto firstAtlasJob = std::find_if(jobs.begin(), jobs.end(),
			[atlasIndex](const VansPunctualShadowRenderJob& job)
			{
				return job.atlasIndex == atlasIndex &&
					job.shadowViewIndex != VANS_INVALID_SHADOW_INDEX;
			});
		if (firstAtlasJob == jobs.end())
			return;
		if (m_CurrentPunctualShadowDrawPlan.size() != jobs.size())
		{
			VANS_LOG_ERROR("[VansVKDevice] Punctual-shadow draw plan does not match the prepared frame");
			CurrentFrameContext().frameSubmitSucceeded = false;
			return;
		}
		for (std::size_t jobIndex = 0; jobIndex < jobs.size(); ++jobIndex)
		{
			const VansPunctualShadowRenderJob& job = jobs[jobIndex];
			if (job.atlasIndex != atlasIndex || job.shadowViewIndex == VANS_INVALID_SHADOW_INDEX)
				continue;
			VkClearRect clearRect{};
			clearRect.rect.offset = {
				static_cast<int32_t>(job.atlasRect.x),
				static_cast<int32_t>(job.atlasRect.y)
			};
			clearRect.rect.extent = { job.atlasRect.width, job.atlasRect.height };
			clearRect.baseArrayLayer = 0;
			clearRect.layerCount = 1;
			m_pActiveCommandBuffer->ClearAttachment(clearAttachment, clearRect);
			m_Scene->DrawPunctualShadowJob(
				job, m_CurrentPunctualShadowDrawPlan[jobIndex]);
		}
	}

	void VansVKDevice::NotifyPunctualShadowJobsSubmitted()
	{
		m_PunctualShadowFrameState.NotifyRenderJobsSubmitted();
	}

    bool VansVKDevice::IsMainOpaqueGpuDrivenEnabled() const
    {
        // Pilot opt-in: the device enables queried core features without emulation.
        static const bool requested=[](){const char* value=std::getenv("FORESTENGINE_MAIN_OPAQUE_GPU_DRIVEN");return value!=nullptr&&std::atoi(value)!=0;}();
        return requested&&GetDeviceFeatures().drawIndirectFirstInstance==VK_TRUE;
    }

    bool VansVKDevice::PrepareMainOpaqueGpuDraw(VansRenderPassManager* passes,VansVKCommandBuffer& command,int framebufferIndex)
    {
        if(!IsMainOpaqueGpuDrivenEnabled()||passes==nullptr||m_Scene==nullptr||!m_Scene->IsSceneReady())return false;
        VANS_PROFILE_SCOPE("MainOpaque::PrepareGpuDraw", Vans::ProfileCategory::CommandRecord);
        const uint64_t serial=CurrentFrameContext().frameNumber;
        if(m_MainOpaqueGpuPrepared)
            return m_MainOpaqueGpuPreparedSerial==serial&&m_MainOpaqueGpuPreparedCommand==command.GetVKCommandBuffer();
        const auto info=passes->GetRenderPassRuntimeInfo(passes->m_VansGBufferPass,framebufferIndex,0);
        if(info.renderPass==VK_NULL_HANDLE||info.framebuffer==VK_NULL_HANDLE)return false;
        // May already have copied on EarlyAux. This call is still outside any render pass.
        if(!m_MainCameraVisibilityState.RecordGpuDrawSnapshot(*this,command))return false;
        GlobalStateData state=m_globalRenderStateData;
        state.currentRenderPass=info.renderPass;state.currentSubpass=info.subpass;
        state.viewport=info.viewport;state.scissor=info.scissor;
        auto& submission=m_Scene->GetOpaqueDrawSubmissionScratch();
        if(!m_Scene->BuildOpaqueDrawSubmission(state,submission,true))return false;
        m_MainOpaqueGpuDecisions.clear();m_MainOpaqueGpuDecisions.reserve(submission.packets.size());
        for(const auto& packet:submission.packets)
            m_MainOpaqueGpuDecisions.push_back(m_MainCameraVisibilityState.GetGpuDrawDecision(packet.mainCameraProxy));
        if(!m_MainOpaqueGpuDraw.Prepare(*this,m_MainCameraVisibilityState.GetActiveFrameSlotIndex(),
            m_Scene->GetObjectDescriptorSetLayout(),m_Scene->GetObjectDescriptorSet(),submission,
            m_MainOpaqueGpuDecisions,m_MainCameraVisibilityState.GetGpuDrawSnapshotCount())||
           !m_MainOpaqueGpuDraw.RecordCompaction(command,m_MainCameraVisibilityState.GetGpuDrawSnapshotBuffer()))
            return false; // The normal path rebuilds scratch and counts visibility exactly once.
        m_Scene->ObserveOpaqueDrawVisibility(); // Retain existing debug counters; ignored for draw decisions.
        m_MainOpaqueGpuPrepared=true;m_MainOpaqueGpuPreparedSerial=serial;
        m_MainOpaqueGpuPreparedCommand=command.GetVKCommandBuffer();
        const auto epoch=m_Scene->GetRenderSceneEpoch();
        if(m_MainOpaqueGpuAnnouncedEpoch!=epoch && m_MainCameraVisibilityState.GetGpuDrawSnapshotCount()!=0u)
        {
            VANS_LOG("[MainOpaqueGpuDriven] Frozen opaque indirect prepared. epoch="<<epoch
                <<" sourceSerial="<<m_MainCameraVisibilityState.GetGpuDrawSnapshotSourceSerial()
                <<" snapshotCount="<<m_MainCameraVisibilityState.GetGpuDrawSnapshotCount()
                <<" instances="<<submission.packets.size()<<" batches="<<submission.batches.size());
            m_MainOpaqueGpuAnnouncedEpoch=epoch;
        }
        return true;
    }

	void VansVKDevice::DrawSceneGBuffer(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		VANS_PROFILE_SCOPE("RenderRecord::GBuffer", Vans::ProfileCategory::CommandRecord);
		VkCommandBuffer cmd = commandBuffer.GetVKCommandBuffer();
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Opaque");
            if(m_MainOpaqueGpuPrepared)
            {
                const auto& submission=m_Scene->GetOpaqueDrawSubmissionScratch();
                m_MainOpaqueGpuDraw.RecordDraws(commandBuffer,submission,0,submission.batches.size());
            }
            else m_Scene->DrawOpaqueNodes(commandBuffer, m_globalRenderStateData);
			for (const auto& crowd : m_Scene->GetCrowdDraws())
				if (crowd) crowd->RecordDraw(commandBuffer, m_globalRenderStateData, -1,
					m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		}
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Terrain");
			m_Scene->DrawTerrainNode(commandBuffer, m_globalRenderStateData);
		}
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Vegetation");
			m_Scene->DrawVegetationNode(commandBuffer, m_globalRenderStateData);
		}
	}

	bool VansVKDevice::RecordSceneGBufferParallel(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer, int framebufferIndex)
	{
		VANS_PROFILE_SCOPE("RenderRecord::GBufferParallel", Vans::ProfileCategory::CommandRecord);
		if (!m_EnableParallelCommandRecording || renderPassManager == nullptr || m_Scene == nullptr || !m_Scene->IsSceneReady())
			return false;
		if (!InitializeParallelCommandRecording() || !CurrentFrameSlot().gbufferSecondaryCommands || !CurrentFrameSlot().gbufferSecondaryCommands->IsReady())
			return false;

		const auto& opaqueNodes = m_Scene->GetOpaqueRenderNodes();
		const size_t opaqueNodeCount = opaqueNodes.size();
		if (opaqueNodeCount < static_cast<size_t>(m_MinDrawsPerSecondary * 2u))
			return false;

		const uint32_t availableSecondaries = CurrentFrameSlot().gbufferSecondaryCommands->GetCommandBufferCount();
		if (availableSecondaries < 3)
			return false;

		VansRenderPassRuntimeInfo runtimeInfo = renderPassManager->GetRenderPassRuntimeInfo(
			renderPassManager->m_VansGBufferPass,
			framebufferIndex,
			0);
		if (runtimeInfo.renderPass == VK_NULL_HANDLE || runtimeInfo.framebuffer == VK_NULL_HANDLE)
			return false;

		GlobalStateData gbufferState = m_globalRenderStateData;
		gbufferState.currentRenderPass = runtimeInfo.renderPass;
		gbufferState.currentSubpass = runtimeInfo.subpass;
		gbufferState.viewport = runtimeInfo.viewport;
		gbufferState.scissor = runtimeInfo.scissor;

		VansDrawSubmissionList& submission = m_Scene->GetOpaqueDrawSubmissionScratch();
		const bool gpuOpaque=m_MainOpaqueGpuPrepared;
        if (!gpuOpaque && !m_Scene->BuildOpaqueDrawSubmission(gbufferState, submission))
			return false;
		const size_t drawBatchCount = submission.batches.size();
		if (drawBatchCount < static_cast<size_t>(m_MinDrawsPerSecondary * 2u))
			return false;

		const uint32_t maxOpaqueChunks = availableSecondaries - 1u;
		uint32_t opaqueChunkCount = static_cast<uint32_t>((drawBatchCount + m_MinDrawsPerSecondary - 1u) / m_MinDrawsPerSecondary);
		opaqueChunkCount = (std::min)(opaqueChunkCount, (std::min)(m_ParallelRecordThreadCount, maxOpaqueChunks));
		if (opaqueChunkCount < 2)
			return false;

		CommandBufferInheritanceInfo inheritanceInfo = {};
		inheritanceInfo.renderPass = runtimeInfo.renderPass;
		inheritanceInfo.subpass = runtimeInfo.subpass;
		inheritanceInfo.framebuffer = runtimeInfo.framebuffer;

		std::vector<VkCommandBuffer> executableBuffers;
		executableBuffers.resize(static_cast<size_t>(opaqueChunkCount) + 1u, VK_NULL_HANDLE);
		std::vector<uint8_t> chunkSuccess(opaqueChunkCount, 0);
		std::vector<Vans::VansJobSystem::Job> jobs;
		jobs.reserve(opaqueChunkCount);

		const size_t chunkSize = (drawBatchCount + opaqueChunkCount - 1u) / opaqueChunkCount;
		for (uint32_t chunkIndex = 0; chunkIndex < opaqueChunkCount; ++chunkIndex)
		{
			const size_t begin = static_cast<size_t>(chunkIndex) * chunkSize;
			const size_t end = (std::min)(drawBatchCount, begin + chunkSize);
			VansVKCommandBuffer* secondary = CurrentFrameSlot().gbufferSecondaryCommands->Get(chunkIndex);
			if (secondary == nullptr)
				return false;

			jobs.emplace_back([this, gpuOpaque, secondary, gbufferState, inheritanceInfo, begin, end, chunkIndex, &submission, &chunkSuccess, &executableBuffers]()
			{
				VansRenderWorkerContractScope workerContract;
				if (!secondary->BeginSecondaryCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, inheritanceInfo))
					return;
				secondary->SetViewport(0, { gbufferState.viewport });
				secondary->SetScissor(0, { gbufferState.scissor });
                if(gpuOpaque)m_MainOpaqueGpuDraw.RecordDraws(*secondary,submission,begin,end);
                else VansDrawSubmission::Record(*secondary, submission, begin, end);
				if (!secondary->EndCommandBufferRecord())
					return;

				executableBuffers[chunkIndex] = secondary->GetVKCommandBuffer();
				chunkSuccess[chunkIndex] = 1;
			});
		}

		auto group = Vans::VansJobSystem::Get().QueueJobGroup(jobs);
		group->Wait();
		if (group->HasErrors())
		{
			VANS_LOG_ERROR("[VansVKDevice] GBuffer worker recording failed: " << group->GetError());
			CurrentFrameSlot().gbufferSecondaryCommands->ResetAll(false);
			return false;
		}
		for (uint8_t success : chunkSuccess)
		{
			if (!success)
			{
				VANS_LOG_ERROR("[VansVKDevice] GBuffer worker recording failed; falling back to inline recording.");
				CurrentFrameSlot().gbufferSecondaryCommands->ResetAll(false);
				return false;
			}
		}

		const uint32_t serialSecondaryIndex = opaqueChunkCount;
		VansVKCommandBuffer* serialSecondary = CurrentFrameSlot().gbufferSecondaryCommands->Get(serialSecondaryIndex);
		if (serialSecondary == nullptr)
		{
			CurrentFrameSlot().gbufferSecondaryCommands->ResetAll(false);
			return false;
		}
		if (!serialSecondary->BeginSecondaryCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, inheritanceInfo))
		{
			CurrentFrameSlot().gbufferSecondaryCommands->ResetAll(false);
			return false;
		}
		serialSecondary->SetViewport(0, { gbufferState.viewport });
		serialSecondary->SetScissor(0, { gbufferState.scissor });
		VkCommandBuffer serialCmd = serialSecondary->GetVKCommandBuffer();
		for (const auto& crowd : m_Scene->GetCrowdDraws())
			if (crowd) crowd->RecordDraw(*serialSecondary, gbufferState, -1,
				m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		{
			VANS_GPU_SCOPE(serialCmd, "GBuffer Terrain");
			m_Scene->DrawTerrainNode(*serialSecondary, gbufferState);
		}
		{
			VANS_GPU_SCOPE(serialCmd, "GBuffer Vegetation");
			m_Scene->DrawVegetationNode(*serialSecondary, gbufferState);
		}
		if (!serialSecondary->EndCommandBufferRecord())
		{
			CurrentFrameSlot().gbufferSecondaryCommands->ResetAll(false);
			return false;
		}
		executableBuffers[serialSecondaryIndex] = serialSecondary->GetVKCommandBuffer();

		renderPassManager->BeginRenderPass(
			renderPassManager->m_VansGBufferPass,
			commandBuffer,
			m_globalRenderStateData,
			framebufferIndex,
			VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
		std::vector<VkCommandBuffer> serialExecutableBuffer = { executableBuffers.back() };
		executableBuffers.pop_back();
		// SECONDARY_COMMAND_BUFFERS 子通道内，主命令流不能插入 timestamp。
		// 完整 GBuffer 由外层 pass scope 计时；这里仅执行已录制的绘制命令。
		commandBuffer.ExecuteSecondaryCommandBuffer(executableBuffers);
		commandBuffer.ExecuteSecondaryCommandBuffer(serialExecutableBuffer);
		renderPassManager->EndRenderPass(commandBuffer, m_globalRenderStateData);
		CurrentFrameSlot().gbufferSecondaryNeedsReset = true;
		return true;
	}

	bool VansVKDevice::RecordDecalPassParallel(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer, int framebufferIndex)
	{
		VANS_PROFILE_SCOPE("RenderRecord::DecalParallel", Vans::ProfileCategory::CommandRecord);
		if (!m_EnableParallelCommandRecording || renderPassManager == nullptr || m_Scene == nullptr || !m_Scene->IsSceneReady())
			return false;
		if (!InitializeParallelCommandRecording() || !CurrentFrameSlot().decalSecondaryCommands || !CurrentFrameSlot().decalSecondaryCommands->IsReady())
			return false;

		const auto& decalNodes = m_Scene->GetDecalRenderNodes();
		const size_t decalNodeCount = decalNodes.size();
		if (decalNodeCount < static_cast<size_t>(m_MinDrawsPerSecondary * 2u))
			return false;

		const uint32_t availableSecondaries = CurrentFrameSlot().decalSecondaryCommands->GetCommandBufferCount();
		const uint32_t resolveCount = m_Scene->HasTerrainRvtDecalResolve() ? 1u : 0u;
		if (availableSecondaries < 2u + resolveCount)
			return false;

		VansRenderPassRuntimeInfo runtimeInfo = renderPassManager->GetRenderPassRuntimeInfo(
			renderPassManager->GetVansDecalPass(),
			framebufferIndex,
			0);
		if (runtimeInfo.renderPass == VK_NULL_HANDLE || runtimeInfo.framebuffer == VK_NULL_HANDLE)
			return false;

		GlobalStateData passState = m_globalRenderStateData;
		passState.currentRenderPass = runtimeInfo.renderPass;
		passState.currentSubpass = runtimeInfo.subpass;
		passState.viewport = runtimeInfo.viewport;
		passState.scissor = runtimeInfo.scissor;

		VansDrawSubmissionList submission;
		if (!m_Scene->BuildDecalDrawSubmission(passState, submission))
			return false;
		const size_t drawBatchCount = submission.batches.size();
		if (drawBatchCount < static_cast<size_t>(m_MinDrawsPerSecondary * 2u))
			return false;

		uint32_t chunkCount = static_cast<uint32_t>((drawBatchCount + m_MinDrawsPerSecondary - 1u) / m_MinDrawsPerSecondary);
		chunkCount = (std::min)(chunkCount, (std::min)(m_ParallelRecordThreadCount, availableSecondaries - resolveCount));
		if (chunkCount < 2)
			return false;

		CommandBufferInheritanceInfo inheritanceInfo = {};
		inheritanceInfo.renderPass = runtimeInfo.renderPass;
		inheritanceInfo.subpass = runtimeInfo.subpass;
		inheritanceInfo.framebuffer = runtimeInfo.framebuffer;

		std::vector<VkCommandBuffer> executableBuffers(chunkCount + resolveCount, VK_NULL_HANDLE);
		std::vector<uint8_t> chunkSuccess(chunkCount, 0);
		std::vector<Vans::VansJobSystem::Job> jobs;
		jobs.reserve(chunkCount);

		const size_t chunkSize = (drawBatchCount + chunkCount - 1u) / chunkCount;
		for (uint32_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex)
		{
			const size_t begin = static_cast<size_t>(chunkIndex) * chunkSize;
			const size_t end = (std::min)(drawBatchCount, begin + chunkSize);
			VansVKCommandBuffer* secondary = CurrentFrameSlot().decalSecondaryCommands->Get(chunkIndex + resolveCount);
			if (secondary == nullptr)
				return false;

			jobs.emplace_back([secondary, passState, inheritanceInfo, begin, end, chunkIndex, resolveCount,
				&submission, &chunkSuccess, &executableBuffers]()
			{
				VansRenderWorkerContractScope workerContract;
				if (!secondary->BeginSecondaryCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, inheritanceInfo))
					return;
				secondary->SetViewport(0, { passState.viewport });
				secondary->SetScissor(0, { passState.scissor });
				VansDrawSubmission::Record(*secondary, submission, begin, end);
				if (!secondary->EndCommandBufferRecord())
					return;
				executableBuffers[chunkIndex + resolveCount] = secondary->GetVKCommandBuffer();
				chunkSuccess[chunkIndex] = 1;
			});
		}

		auto group = Vans::VansJobSystem::Get().QueueJobGroup(jobs);
		group->Wait();
		for (uint8_t success : chunkSuccess)
		{
			if (group->HasErrors() || !success)
			{
				CurrentFrameSlot().decalSecondaryCommands->ResetAll(false);
				return false;
			}
		}

		if (resolveCount)
		{
			auto* secondary = CurrentFrameSlot().decalSecondaryCommands->Get(0);
			if (!secondary || !secondary->BeginSecondaryCommandBufferRecord(
				VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, inheritanceInfo))
			{
				CurrentFrameSlot().decalSecondaryCommands->ResetAll(false);
				return false;
			}
			secondary->SetViewport(0, { passState.viewport });
			secondary->SetScissor(0, { passState.scissor });
			m_Scene->DrawTerrainRvtDecalResolve(*secondary, passState);
			if (!secondary->EndCommandBufferRecord())
			{
				CurrentFrameSlot().decalSecondaryCommands->ResetAll(false);
				return false;
			}
			executableBuffers[0] = secondary->GetVKCommandBuffer();
		}

		renderPassManager->BeginRenderPass(
			renderPassManager->GetVansDecalPass(),
			commandBuffer,
			m_globalRenderStateData,
			framebufferIndex,
			VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
		commandBuffer.ExecuteSecondaryCommandBuffer(executableBuffers);
		renderPassManager->EndRenderPass(commandBuffer, m_globalRenderStateData);
		CurrentFrameSlot().decalSecondaryNeedsReset = true;
		return true;
	}

	void VansVKDevice::UpdateAtmosphereStaticLuts(VansVKCommandBuffer& commandBuffer)
	{
		if (!m_Scene)
			return;
		if (auto* atmosphere = m_Scene->GetAtmosphereSystem())
		{
			m_AtmosphereFrameRecorded = true;
			CurrentFrameContext().atmosphereStaticLutsWritten =
				atmosphere->RecordStaticLutUpdates(
					commandBuffer, CurrentFrameContext().frameNumber, m_CurrentRenderSceneSnapshot.atmosphereLighting);
		}
	}

	void VansVKDevice::UpdateCloudShadow(VansVKCommandBuffer& commandBuffer)
	{
		if (!m_Scene)
			return;
		if (auto* clouds = m_Scene->GetVolumetricCloudSystem())
		{
			m_CloudFrameRecorded = true;
			clouds->RecordShadow(commandBuffer);
		}
	}

	void VansVKDevice::UpdateAtmosphereViewLuts(VansVKCommandBuffer& commandBuffer)
	{
		if (!m_Scene)
			return;
		if (auto* atmosphere = m_Scene->GetAtmosphereSystem())
		{
			m_AtmosphereFrameRecorded = true;
			atmosphere->RecordViewLutUpdates(commandBuffer);
		}
	}

	void VansVKDevice::UpdateLocalMedia(VansVKCommandBuffer& commandBuffer)
	{
		if (!m_Scene)
			return;
		if (auto* nearMedia = m_Scene->GetNearMediaSystem())
		{
			if (m_CurrentRenderView.historyReset !=
				VansRenderViewHistoryReset::None)
				nearMedia->InvalidateHistory();
			m_NearMediaFrameRecorded = true;
			nearMedia->Record(commandBuffer);
		}
	}

	void VansVKDevice::UpdateVolumetricCloud(VansVKCommandBuffer& commandBuffer)
	{
		if (!m_Scene)
			return;
		if (auto* clouds = m_Scene->GetVolumetricCloudSystem())
		{
			m_CloudFrameRecorded = true;
			clouds->RecordRayMarch(commandBuffer);
		}
	}

	// ============================================================
	// 延迟光照只输出未经过介质积分的原始不透明辐亮度。
	// ============================================================
	void VansVKDevice::DrawSceneRawOpaqueLighting(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		m_Scene->DeferredShading();
	}

	// ============================================================
	// Composite transparent content into HDR SceneColor. Display conversion is
	// intentionally deferred until after FSR.
	// ============================================================
	void VansVKDevice::DrawSceneTransparentPost(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
					if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
		{
			if (m_CurrentRenderSceneSnapshot.features.hasHair)
                DrawHairComposite(renderPassManager, commandBuffer);
			m_Scene->DrawTransParentNodes();
		}
	}

    void VansVKDevice::PublishSceneColorSnapshot(SceneColorSnapshotStage stage,VansVKImage& source,
        VansVKImage& target,VansVKCommandBuffer& command,VkPipelineStageFlags consumers)
    {
        auto& published=m_SceneColorSnapshotPublications.at(static_cast<std::size_t>(stage));
        if(published.target!=VK_NULL_HANDLE)
        {
            if(published.source!=source.GetImage() || published.target!=target.GetImage())
                throw std::logic_error("Scene-color stage changed its published resource within a frame");
            const auto additional=consumers & ~published.consumers;
            if(additional)
            {
                VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                visible.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,additional,{visible});
                published.consumers|=additional;
            }
            return;
        }
        if(source.GetImage()==VK_NULL_HANDLE || target.GetImage()==VK_NULL_HANDLE || source.GetImage()==target.GetImage())
            throw std::logic_error("Scene-color snapshot requires distinct live source and target images");
        BuildSceneColorPyramid(source,target,command,consumers);
        published={source.GetImage(),target.GetImage(),consumers};
    }

	void VansVKDevice::BuildSceneColorPyramid(
		VansVKImage& source,
		VansVKImage& target,
		VansVKCommandBuffer& commandBuffer,
		VkPipelineStageFlags consumerStages)
	{
		const VkImageLayout oldSourceLayout = source.GetImageLayout();
		const VkImageLayout oldTargetLayout = target.GetImageLayout();
		const uint32_t mipCount = target.GetImageCreateInfo().mipLevels;
		const VkExtent3D sourceExtent = source.GetImageDimension();

		VkImageMemoryBarrier toCopy[2]{};
		toCopy[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toCopy[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
			VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		toCopy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		toCopy[0].oldLayout = oldSourceLayout;
		toCopy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		toCopy[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[0].image = source.GetImage();
		toCopy[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		toCopy[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toCopy[1].srcAccessMask = (oldTargetLayout == VK_IMAGE_LAYOUT_UNDEFINED)
			? 0
			: (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
		toCopy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        // All destination mips are overwritten; a recorded but unsubmitted suffix
        // must not establish the old layout for the next attempt.
        toCopy[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		toCopy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		toCopy[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[1].image = target.GetImage();
		toCopy[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, 1 };

		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			{}, {}, { toCopy[0], toCopy[1] });

		VkImageCopy copyRegion{};
		copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.extent = sourceExtent;
		commandBuffer.CopyImageRegions(source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { copyRegion });

		int32_t mipWidth = static_cast<int32_t>(sourceExtent.width);
		int32_t mipHeight = static_cast<int32_t>(sourceExtent.height);
		VkImageMemoryBarrier mipBarrier{};
		mipBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		mipBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		mipBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		mipBarrier.image = target.GetImage();
		mipBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		for (uint32_t mip = 1; mip < mipCount; ++mip)
		{
			mipBarrier.subresourceRange.baseMipLevel = mip - 1;
			mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			mipBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			mipBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			commandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				{}, {}, { mipBarrier });

			const int32_t nextWidth = std::max(1, mipWidth / 2);
			const int32_t nextHeight = std::max(1, mipHeight / 2);
			VkImageBlit blit{};
			blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 1 };
			blit.srcOffsets[1] = { mipWidth, mipHeight, 1 };
			blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1 };
			blit.dstOffsets[1] = { nextWidth, nextHeight, 1 };
			commandBuffer.BlitImageRegions(
				target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				{ blit }, VK_FILTER_LINEAR);

			mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			mipBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			commandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT, consumerStages,
				{}, {}, { mipBarrier });

			mipWidth = nextWidth;
			mipHeight = nextHeight;
		}

		VkImageMemoryBarrier toShader[2]{};
		toShader[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toShader[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		toShader[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		toShader[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		toShader[0].newLayout = oldSourceLayout;
		toShader[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[0].image = source.GetImage();
		toShader[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		toShader[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toShader[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		toShader[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		toShader[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		toShader[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		toShader[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[1].image = target.GetImage();
		toShader[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mipCount - 1, 1, 0, 1 };

		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			consumerStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			{}, {}, { toShader[0], toShader[1] });

		source.SetTrackedImageLayout(oldSourceLayout);
		target.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	void VansVKDevice::PrepareRawSurfaceRadianceSnapshot(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& commandBuffer)
	{
		if (renderPassManager == nullptr)
		{
			return;
		}

        PublishSceneColorSnapshot(SceneColorSnapshotStage::RawSurfaceRadiance,
            renderPassManager->GetRawOpaqueSceneColor(GetFrameResourceSlot()),
            renderPassManager->GetRawSurfaceRadianceSnapshot(GetFrameResourceSlot()),commandBuffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	}

	void VansVKDevice::PrepareWaterBackgroundPyramid(
		VansRenderPassManager* renderPassManager,
		VansVKCommandBuffer& commandBuffer)
	{
		if (renderPassManager == nullptr)
		{
			return;
		}

		PublishSceneColorSnapshot(SceneColorSnapshotStage::BeforeIndependentSurface,
			renderPassManager->GetRawOpaqueSceneColor(GetFrameResourceSlot()),
			renderPassManager->GetWaterBackgroundPyramid(),
			commandBuffer,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	}

	void VansVKDevice::ResolveDepthOfFieldIntoSceneColor(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		if (renderPassManager == nullptr || m_Scene == nullptr)
		{
			return;
		}

		VansMaterialManager* manager = m_Scene->GetMaterialManager();
		if (manager == nullptr ||
			!m_CurrentRenderSceneSnapshot.postProcess.enableDepthOfField)
		{
			return;
		}

		VansTexture* dofResult = manager->GetRuntimeRenderTexture(VansMaterialManager::RT_DOF_RESULT);
		if (dofResult == nullptr)
		{
			return;
		}

		VansVKImage& source = dofResult->GetImage();
		VansVKImage& target = renderPassManager->GetColor();
		const VkExtent3D sourceExtent = source.GetImageDimension();
		const VkExtent3D targetExtent = target.GetImageDimension();
		const VkExtent3D copyExtent =
		{
			std::min(sourceExtent.width, targetExtent.width),
			std::min(sourceExtent.height, targetExtent.height),
			std::min(sourceExtent.depth, targetExtent.depth)
		};
		if (copyExtent.width == 0 || copyExtent.height == 0 || copyExtent.depth == 0)
		{
			return;
		}

		const VkImageLayout oldSourceLayout = source.GetImageLayout();
		const VkImageLayout oldTargetLayout = target.GetImageLayout();

		VkImageMemoryBarrier toCopy[2]{};
		toCopy[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toCopy[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
		toCopy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		toCopy[0].oldLayout = oldSourceLayout;
		toCopy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		toCopy[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[0].image = source.GetImage();
		toCopy[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		toCopy[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toCopy[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
		toCopy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		toCopy[1].oldLayout = oldTargetLayout;
		toCopy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		toCopy[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toCopy[1].image = target.GetImage();
		toCopy[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			{}, {}, { toCopy[0], toCopy[1] });

		VkImageCopy copyRegion{};
		copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.extent = copyExtent;
		commandBuffer.CopyImageRegions(
			source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			{ copyRegion });

		VkImageMemoryBarrier toShader[2]{};
		toShader[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toShader[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		toShader[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		toShader[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		toShader[0].newLayout = oldSourceLayout;
		toShader[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[0].image = source.GetImage();
		toShader[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		toShader[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toShader[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		toShader[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT |
			VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
			VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		toShader[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		toShader[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		toShader[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShader[1].image = target.GetImage();
		toShader[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			{}, {}, { toShader[0], toShader[1] });

		source.SetTrackedImageLayout(oldSourceLayout);
		target.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

    void VansVKDevice::PrepareSceneColorForTransparentPass(VansRenderPassManager* renderPassManager,VansVKCommandBuffer& commandBuffer)
    {
        if(!renderPassManager || !m_Scene) return;
        PrepareRawSurfaceRadianceSnapshot(renderPassManager,commandBuffer);
        const auto& profile=m_CurrentRenderSceneSnapshot.postProcess;
        const bool unfiltered=profile.enableDepthOfField && !profile.blurTransmissionBackground;
        const auto publish=[&]()
        {
            PublishSceneColorSnapshot(SceneColorSnapshotStage::ViewBackground,renderPassManager->GetColor(),
                renderPassManager->GetViewBackground(GetFrameResourceSlot()),commandBuffer,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        };
        if(unfiltered) publish();
        ResolveDepthOfFieldIntoSceneColor(renderPassManager,commandBuffer);
        if(!unfiltered) publish();
    }

	void VansVKDevice::SetupHairLightingDescriptors(VansRenderPassManager* renderPassManager)
	{
		DestroyHairLightingDescriptors();

		if (renderPassManager == nullptr || m_Scene == nullptr ||
            !m_Scene->GetIESProfileManager()->IsGPUResourcesCreated() ||
            renderPassManager->GetHairFrameTargetCount() == 0 ||
            renderPassManager->GetHairOpticalDepth(0).GetImage() == VK_NULL_HANDLE)
		{
			return;
		}

		VansDescriptorSetLayoutFactory::CreateAndAllocate_HairLighting(
			m_HairLightingPassLayout, m_HairLightingPassSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);

		if (m_HairLightingPassSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
		{
			return;
		}

		auto* descManager = VansVKDescriptorManager::GetInstance();
		for (std::uint32_t slot = 0; slot < m_HairLightingPassSets.size(); ++slot)
		{
		const std::uint32_t bufferSlot = slot < renderPassManager->GetHairFrameTargetCount()
			? slot : 0u;
		descManager->BeginDescriptorUpdate();
		descManager->WriteBufferDescriptor(
			m_HairLightingPassSets[slot],
			HAIR_LIGHTING_BINDING_LAYER_DEPTHS,
			VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			{{ renderPassManager->GetHairLayerDepthBuffer(bufferSlot).GetNativeBuffer(), 0,
			   renderPassManager->GetHairLayerDepthBuffer(bufferSlot).GetBufferSize() }});
        descManager->WriteImageDescriptor(m_HairLightingPassSets[slot],
            HAIR_LIGHTING_BINDING_PUNCTUAL_SHADOW, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            renderPassManager->GetPunctualShadowDescriptorInfos());

		descManager->WriteImageDescriptor(
			m_HairLightingPassSets[slot],
			HAIR_LIGHTING_BINDING_CASCADE_SHADOW,
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			{{
				renderPassManager->GetCascadeShadowSampler(),
				renderPassManager->GetCascadeShadowArrayView(),
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
			}});
        auto* ies = m_Scene->GetIESProfileManager();
        descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_IES,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ ies->GetIESProfileTexture().GetSampler(), ies->GetIESProfileArrayView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
		descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_OPAQUE_DEPTH,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{renderPassManager->GetDepth(0).GetSampler(), renderPassManager->GetDepth(0).GetImageView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
		descManager->CommitDescriptorUpdates();

        }
        UpdateHairGILightingDescriptors(renderPassManager);
    }

    void VansVKDevice::UpdateHairGILightingDescriptors(VansRenderPassManager* renderPassManager)
    {
        m_HairLightingDescriptorsReady=false;
        if(!renderPassManager || !m_Scene || m_HairLightingPassSets.size()!=VansCommandRecordingConfig::MaximumFramesInFlight)return;
        auto* descManager=VansVKDescriptorManager::GetInstance();
        for(std::uint32_t slot=0;slot<m_HairLightingPassSets.size();++slot)
        {
        // Publish readiness only after every shared lighting resource is bound.
        // The owner calls this after GI creation/rebuild or render-size recreation.
        auto* materials = m_Scene->GetMaterialManager();
        auto* sky = materials->m_SkyLighting.DiffuseIrradiance();
        const auto& layout = rayTracingContext.GetGIProbeLayoutBuffer();
        const uint32_t count = rayTracingContext.GetGIRegionCount();
        auto* skyX = materials->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureX);
        auto* skyY = materials->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureY);
        auto* skyZ = materials->GetRuntimeRenderTexture(VansVKAmbientSkyCache::TextureZ);
        if (!sky || !skyX || !skyY || !skyZ ||
            (count > 0 && layout.GetNativeBuffer() == VK_NULL_HANDLE) ||
			materials->m_AmbientSkyCache.info[slot].GetNativeBuffer() == VK_NULL_HANDLE) return;
        if (count > kGIMaximumRegionCount)
            throw std::runtime_error("Hair GI region count exceeds the shared descriptor contract");
        std::vector<VkDescriptorImageInfo> irradiance, visibility;
        std::vector<VkDescriptorBufferInfo> states;
        for (uint32_t i = 0; i < count; ++i)
        {
            auto* light = rayTracingContext.GetGIRegionIrradianceAtlas(i);
            auto* depth = rayTracingContext.GetGIRegionVisibilityAtlas(i);
            auto* state = rayTracingContext.GetGIRegionProbeStateBuffer(i);
            if (!light || !depth || !state || state->GetNativeBuffer() == VK_NULL_HANDLE)
                throw std::runtime_error("Hair GI region resources are incomplete");
            irradiance.push_back({light->GetImage().GetSampler(), light->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
            visibility.push_back({depth->GetImage().GetSampler(), depth->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL});
            states.push_back({state->GetNativeBuffer(), 0, state->GetBufferSize()});
        }
        // Unused array slots must still contain valid descriptors. Shader indexing
        // is bounded by the published layout's region count, never by this padding.
        descManager->BeginDescriptorUpdate();
        if (count > 0)
        {
            irradiance.resize(kGIMaximumRegionCount, irradiance.front());
            visibility.resize(kGIMaximumRegionCount, visibility.front());
            states.resize(kGIMaximumRegionCount, states.front());
            descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_GI_IRRADIANCE,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, irradiance);
            descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_GI_VISIBILITY,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, visibility);
            descManager->WriteBufferDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_GI_STATE,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, states);
            descManager->WriteBufferDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_GI_LAYOUT,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{layout.GetNativeBuffer(), 0, layout.GetBufferSize()}});
        }
        descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], HAIR_LIGHTING_BINDING_SKY_DIFFUSE,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{sky->GetImage().GetSampler(), sky->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        const std::pair<uint32_t, VansTexture*> caches[] = {
            {DEFERRED_BINDING_AMBIENT_SKY_CACHE_X, skyX},
            {DEFERRED_BINDING_AMBIENT_SKY_CACHE_Y, skyY},
            {DEFERRED_BINDING_AMBIENT_SKY_CACHE_Z, skyZ}};
        for (const auto& cache : caches)
            descManager->WriteImageDescriptor(m_HairLightingPassSets[slot], cache.first,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{cache.second->GetImage().GetSampler(), cache.second->GetImage().GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descManager->WriteBufferDescriptor(m_HairLightingPassSets[slot], DEFERRED_BINDING_AMBIENT_SKY_CACHE_PARAMS,
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{materials->m_AmbientSkyCache.info[slot].GetNativeBuffer(), 0,
			materials->m_AmbientSkyCache.info[slot].GetBufferSize()}});
		descManager->CommitDescriptorUpdates();
		}
		m_HairLightingDescriptorsReady = true;
		m_HairOpaqueDepthViews.fill(renderPassManager->GetDepth(0).GetImageView());
		m_HairOpaqueDepthGenerations.fill(renderPassManager->GetGBufferFrameTargetGeneration());
	}

	void VansVKDevice::UpdateHairFrameTargetDescriptors(VansRenderPassManager* renderPassManager)
	{
		if (renderPassManager == nullptr || renderPassManager->GetHairFrameTargetCount() == 0)
			return;
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		descriptors->BeginDescriptorUpdate();
		for (std::uint32_t slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
		{
			const std::uint32_t targetSlot = slot < renderPassManager->GetHairFrameTargetCount()
				? slot : 0u;
			VansVKBuffer& buffer = renderPassManager->GetHairLayerDepthBuffer(targetSlot);
			VansVKImage& color = renderPassManager->GetHairColor(targetSlot);
			VansVKImage& opticalDepth = renderPassManager->GetHairOpticalDepth(targetSlot);
			const VkDescriptorBufferInfo info{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()};
			if (slot < m_HairLightingPassSets.size())
				descriptors->WriteBufferDescriptor(m_HairLightingPassSets[slot],
					HAIR_LIGHTING_BINDING_LAYER_DEPTHS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {info});
			if (slot < m_HairCompositePassSets.size())
			{
				descriptors->WriteImageDescriptor(m_HairCompositePassSets[slot],
					HAIR_COMP_BINDING_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					{{color.GetSampler(), color.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
				descriptors->WriteImageDescriptor(m_HairCompositePassSets[slot],
					HAIR_COMP_BINDING_OPTICAL_DEPTH, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
					{{VK_NULL_HANDLE, opticalDepth.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
			}
			if (slot < m_HairDebugSets.size())
			{
				descriptors->WriteImageDescriptor(m_HairDebugSets[slot], 0,
					VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
					{{VK_NULL_HANDLE, opticalDepth.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
				descriptors->WriteBufferDescriptor(m_HairDebugSets[slot], 1,
					VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {info});
				descriptors->WriteImageDescriptor(m_HairDebugSets[slot], 2,
					VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
					{{color.GetSampler(), color.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
			}
		}
		descriptors->CommitDescriptorUpdates();
	}

	void VansVKDevice::ClearHairVisibilityResources(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		if (renderPassManager == nullptr)
			return;

        auto& depths = renderPassManager->GetHairLayerDepthBuffer(GetFrameResourceSlot());
        VkBufferMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = depths.GetNativeBuffer();
        barrier.size = depths.GetBufferSize();
        commandBuffer.PipelineBarrier((VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT),
            VK_PIPELINE_STAGE_TRANSFER_BIT, {}, { barrier }, {});
        commandBuffer.FillBuffer(depths.GetNativeBuffer(), 0, depths.GetBufferSize(), 0xffffffffu);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
            (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT), {}, { barrier }, {});
	}

	void VansVKDevice::PrepareHairVisibilityForLighting(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		if (renderPassManager == nullptr)
			return;

		VkBufferMemoryBarrier bufferBarriers[1]{};
		bufferBarriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
		bufferBarriers[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		bufferBarriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		bufferBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		bufferBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		bufferBarriers[0].buffer = renderPassManager->GetHairLayerDepthBuffer(GetFrameResourceSlot()).GetNativeBuffer();
		bufferBarriers[0].offset = 0;
		bufferBarriers[0].size = renderPassManager->GetHairLayerDepthBuffer(GetFrameResourceSlot()).GetBufferSize();

		commandBuffer.PipelineBarrier(
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			{}, { bufferBarriers[0] }, {});
	}

    void VansVKDevice::UpdateHairDebugPreview(VansRenderPassManager* passes, VansVKCommandBuffer& cmd)
    {
        if (!m_HairDebugRequested.exchange(false, std::memory_order_acq_rel) ||
            !m_CurrentRenderSceneSnapshot.features.hasHair || !passes || !m_Scene)
            return;
        auto* shader = VansShaderManager::Get().FindComputeShader("HairDebug");
        if (!shader) return;
        if (m_HairDebugImage.GetImage() == VK_NULL_HANDLE)
        {
            const auto sourceSize = passes->GetHairColor(GetFrameResourceSlot()).GetImageDimension();
            const uint32_t longestSide = (std::max)(sourceSize.width, sourceSize.height);
            if (longestSide == 0) return;
            const uint32_t previewSide = (std::min)(longestSide, 960u);
            const uint32_t width = (std::max)(1u, sourceSize.width * previewSide / longestSide);
            const uint32_t height = (std::max)(1u, sourceSize.height * previewSide / longestSide);
            if (!m_HairDebugImage.CreateVulkanImage(m_VansVKLogicDevice, {width, height, 1},
                VK_FORMAT_R8G8B8A8_UNORM, 1, 8, VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT,
                false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE) ||
				!VansDescriptorSetLayoutFactory::CreateAndAllocate_HairDebug(m_HairDebugLayout,
					m_HairDebugSets, VansCommandRecordingConfig::MaximumFramesInFlight))
            {
                auto* descriptors = VansVKDescriptorManager::GetInstance();
                descriptors->DestroyDescriptorSet(m_HairDebugSets);
                descriptors->ReleaseDescriptorSetLayout(m_HairDebugLayout);
                m_HairDebugImage.DestroyVulkanImage(m_VansVKLogicDevice);
                VANS_LOG_ERROR("[HairDebug] Could not allocate intermediate preview resources");
                return;
            }
            auto* descriptors = VansVKDescriptorManager::GetInstance();
            descriptors->BeginDescriptorUpdate();
            for (std::uint32_t slot = 0; slot < m_HairDebugSets.size(); ++slot)
            {
				const std::uint32_t targetSlot = slot < passes->GetHairFrameTargetCount()
                    ? slot : 0u;
                auto& depths = passes->GetHairLayerDepthBuffer(targetSlot);
                auto& color = passes->GetHairColor(targetSlot);
                descriptors->WriteImageDescriptor(m_HairDebugSets[slot], 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{VK_NULL_HANDLE, passes->GetHairOpticalDepth(targetSlot).GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
                descriptors->WriteBufferDescriptor(m_HairDebugSets[slot], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{depths.GetNativeBuffer(), 0, depths.GetBufferSize()}});
                descriptors->WriteImageDescriptor(m_HairDebugSets[slot], 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{color.GetSampler(), color.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
                descriptors->WriteImageDescriptor(m_HairDebugSets[slot], 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{VK_NULL_HANDLE, m_HairDebugImage.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
            }
            descriptors->CommitDescriptorUpdates();
        }
        // 生产结果只读；预览转换输出独立 RGBA8 数组，不把浮点厚度/SSBO 交给 ImGui。
        VkMemoryBarrier source{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        source.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        source.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkImageMemoryBarrier target{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        target.oldLayout = m_HairDebugImage.GetImageLayout();
        target.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        target.srcAccessMask = target.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        target.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        target.srcQueueFamilyIndex = target.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        target.image = m_HairDebugImage.GetImage();
        target.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 8};
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {source}, {}, {target});
        m_HairDebugImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_GENERAL);
        cmd.EnsureComputeShader(*shader, {m_Scene->GetGlobalDescriptorSetLayout(), m_HairDebugLayout});
        const auto size = m_HairDebugImage.GetImageDimension();
        cmd.DispatchCompute(*shader, (size.width+7)/8, (size.height+7)/8, 1,
            {m_Scene->GetGlobalDescriptorSet(), m_HairDebugSets[GetFrameResourceSlot()]});
        source.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        source.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {source});
		CurrentFrameContext().hairDebugPreviewWritten = true;
        m_HairDebugReady.store(true, std::memory_order_release);
    }

	void VansVKDevice::DestroyHairLightingDescriptors()
	{
		auto* descManager = VansVKDescriptorManager::GetInstance();
        m_HairDebugReady.store(false, std::memory_order_release);
        m_HairDebugRequested.store(false, std::memory_order_release);
        descManager->DestroyDescriptorSet(m_HairDebugSets);
        descManager->ReleaseDescriptorSetLayout(m_HairDebugLayout);
        m_HairDebugImage.DestroyVulkanImage(m_VansVKLogicDevice);
		descManager->DestroyDescriptorSet(m_HairLightingPassSets);
		descManager->ReleaseDescriptorSetLayout(m_HairLightingPassLayout);
		m_HairLightingDescriptorsReady = false;
		m_HairOpaqueDepthViews.fill(VK_NULL_HANDLE);
		m_HairOpaqueDepthGenerations.fill(0u);
	}

	void VansVKDevice::SetupHairCompositeDescriptors(VansRenderPassManager* renderPassManager)
	{
		DestroyHairCompositeDescriptors();

		if (renderPassManager == nullptr)
		{
			return;
		}

		VansDescriptorSetLayoutFactory::CreateAndAllocate_HairComposite(
			m_HairCompositePassLayout, m_HairCompositePassSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);

		if (m_HairCompositePassSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
		{
			return;
		}
		UpdateHairFrameTargetDescriptors(renderPassManager);
		m_HairCompositeDescriptorsReady = true;
	}

	void VansVKDevice::DestroyHairCompositeDescriptors()
	{
		auto* descManager = VansVKDescriptorManager::GetInstance();
		descManager->DestroyDescriptorSet(m_HairCompositePassSets);
		descManager->ReleaseDescriptorSetLayout(m_HairCompositePassLayout);
		m_HairCompositeDescriptorsReady = false;
	}

	void VansVKDevice::SetupTransmissionGlassDescriptors(VansRenderPassManager* renderPassManager)
	{
		DestroyTransmissionGlassDescriptors();

		if (renderPassManager == nullptr)
		{
			return;
		}

		VansDescriptorSetLayoutFactory::CreateAndAllocate_TransmissionGlass(
			m_TransmissionGlassPassLayout, m_TransmissionGlassPassSets,
			VansCommandRecordingConfig::MaximumFramesInFlight);

		if (m_TransmissionGlassPassSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight)
			return;
		UpdateTransmissionGlassDescriptors(renderPassManager);
	}

	void VansVKDevice::UpdateTransmissionGlassDescriptors(VansRenderPassManager* renderPassManager)
	{
		if (renderPassManager == nullptr ||
			m_TransmissionGlassPassSets.size() != VansCommandRecordingConfig::MaximumFramesInFlight ||
			renderPassManager->GetSceneColorSnapshotTargetCount() == 0)
			return;

		auto* descManager = VansVKDescriptorManager::GetInstance();
		VansTexture* ssrReflection = nullptr;
		if (m_Scene != nullptr && m_Scene->GetMaterialManager() != nullptr)
		{
			ssrReflection = m_Scene->GetMaterialManager()->GetRuntimeRenderTexture(VansMaterialManager::RT_SSRAA_RESULT);
		}
		descManager->BeginDescriptorUpdate();
		for (std::uint32_t slot = 0; slot < m_TransmissionGlassPassSets.size(); ++slot)
		{
			VansVKImage& opaqueSceneColor = renderPassManager->GetRawSurfaceRadianceSnapshot(
				std::min(slot, renderPassManager->GetSceneColorSnapshotTargetCount() - 1u));
            auto& background=renderPassManager->GetViewBackground(std::min(slot,renderPassManager->GetSceneColorSnapshotTargetCount()-1u));
            descManager->WriteImageDescriptor(m_TransmissionGlassPassSets[slot],SCENE_MEDIA_BINDING_VIEW_BACKGROUND,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{{background.GetSampler(),background.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
			descManager->WriteImageDescriptor(
				m_TransmissionGlassPassSets[slot],
				TRANSMISSION_GLASS_BINDING_OPAQUE_SCENE_COLOR,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{opaqueSceneColor.GetSampler(), opaqueSceneColor.GetImageView(),
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
			descManager->WriteImageDescriptor(
				m_TransmissionGlassPassSets[slot],
				TRANSMISSION_GLASS_BINDING_SSR_REFLECTION,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{
					ssrReflection != nullptr ? ssrReflection->GetImage().GetSampler() : opaqueSceneColor.GetSampler(),
					ssrReflection != nullptr ? ssrReflection->GetImage().GetImageView() : opaqueSceneColor.GetImageView(),
					ssrReflection != nullptr ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
				}});
			descManager->WriteImageDescriptor(
				m_TransmissionGlassPassSets[slot],
				TRANSMISSION_GLASS_BINDING_OPAQUE_DEPTH,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{renderPassManager->GetDepth(0).GetSampler(), renderPassManager->GetDepth(0).GetImageView(),
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
			descManager->WriteImageDescriptor(
				m_TransmissionGlassPassSets[slot],
				TRANSMISSION_GLASS_BINDING_CASCADE_SHADOW,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				{{renderPassManager->GetCascadeShadowSampler(), renderPassManager->GetCascadeShadowArrayView(),
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}});
			descManager->WriteImageDescriptor(
				m_TransmissionGlassPassSets[slot],
				TRANSMISSION_GLASS_BINDING_PUNCTUAL_SHADOW,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
				renderPassManager->GetPunctualShadowDescriptorInfos());
		}
		descManager->CommitDescriptorUpdates();
		m_TransmissionGlassDescriptorsReady = true;
		m_TransmissionOpaqueDepthViews.fill(renderPassManager->GetDepth(0).GetImageView());
		m_TransmissionOpaqueDepthGenerations.fill(renderPassManager->GetGBufferFrameTargetGeneration());
	}

	bool VansVKDevice::BindFrameOpaqueDepthReaders(
		VansRenderPassManager* renderPassManager,
		std::uint32_t frameSlot, std::uint32_t gbufferTargetSlot)
	{
		if (renderPassManager == nullptr ||
			frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight ||
			gbufferTargetSlot >= renderPassManager->GetGBufferFrameTargetCount())
			return false;
		if ((m_HairLightingDescriptorsReady && frameSlot >= m_HairLightingPassSets.size()) ||
			(m_TransmissionGlassDescriptorsReady && frameSlot >= m_TransmissionGlassPassSets.size()))
			return false;
		VansVKImage& depth = renderPassManager->GetDepth(gbufferTargetSlot);
		const VkImageView view = depth.GetImageView();
		if (view == VK_NULL_HANDLE)
			return false;
		const std::uint64_t targetGeneration = renderPassManager->GetGBufferFrameTargetGeneration();
		const bool updateHair = m_HairLightingDescriptorsReady &&
			(m_HairOpaqueDepthViews[frameSlot] != view ||
				m_HairOpaqueDepthGenerations[frameSlot] != targetGeneration);
		const bool updateGlass = m_TransmissionGlassDescriptorsReady &&
			(m_TransmissionOpaqueDepthViews[frameSlot] != view ||
				m_TransmissionOpaqueDepthGenerations[frameSlot] != targetGeneration);
		if (!updateHair && !updateGlass)
			return true;
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (descriptors == nullptr)
			return false;
		const VkDescriptorImageInfo depthInfo{
			depth.GetSampler(), view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
		descriptors->BeginDescriptorUpdate();
		if (updateHair)
			descriptors->WriteImageDescriptor(m_HairLightingPassSets[frameSlot],
				HAIR_LIGHTING_BINDING_OPAQUE_DEPTH,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { depthInfo });
		if (updateGlass)
			descriptors->WriteImageDescriptor(m_TransmissionGlassPassSets[frameSlot],
				TRANSMISSION_GLASS_BINDING_OPAQUE_DEPTH,
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, { depthInfo });
		descriptors->CommitDescriptorUpdates();
		if (updateHair) m_HairOpaqueDepthViews[frameSlot] = view;
		if (updateHair) m_HairOpaqueDepthGenerations[frameSlot] = targetGeneration;
		if (updateGlass) m_TransmissionOpaqueDepthViews[frameSlot] = view;
		if (updateGlass) m_TransmissionOpaqueDepthGenerations[frameSlot] = targetGeneration;
		return true;
	}

	void VansVKDevice::DestroyTransmissionGlassDescriptors()
	{
		auto* descManager = VansVKDescriptorManager::GetInstance();
		descManager->DestroyDescriptorSet(m_TransmissionGlassPassSets);
		descManager->ReleaseDescriptorSetLayout(m_TransmissionGlassPassLayout);
		m_TransmissionGlassDescriptorsReady = false;
		m_TransmissionOpaqueDepthViews.fill(VK_NULL_HANDLE);
		m_TransmissionOpaqueDepthGenerations.fill(0u);
	}

		void VansVKDevice::DrawHairLighting(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer,bool mediaPrefix)
		{
			if (!m_HairLightingDescriptorsReady || m_HairLightingPassSets.empty())
			{
				return;
			}

            const bool gi=rayTracingContext.GetGIRegionCount()>0;
            m_Scene->DrawHairNodes(mediaPrefix
                ? (gi ? VansPass::HAIR_LIGHTING_MEDIA : VansPass::HAIR_LIGHTING_MEDIA_SKY)
                : (gi ? VansPass::HAIR_LIGHTING : VansPass::HAIR_LIGHTING_SKY));
		}

    void VansVKDevice::RecordHairMediaPrefix(VansRenderPassManager* passes, VansVKCommandBuffer& command,
        const VansTransparencyResolveParamsGPU& region, bool packed)
    {
        const auto timingCommand=Vans::VansGpuProfiler::Get().IsFrameCaptureActive()
            ?command.GetVKCommandBuffer():VK_NULL_HANDLE;
        VANS_GPU_SCOPE(timingCommand,"HairLighting.CloudPrefix");
        PrepareCloudPrefixQueryInputs(passes,command);
        auto* shader=VansShaderManager::Get().FindComputeShader(packed ? "CloudHairPackedLightingPrefix" : "CloudHairLightingPrefix");
        if (!shader) throw std::runtime_error("Hair Cloud prefix shader is unavailable");
        const auto slot=GetFrameResourceSlot();
        if (!m_TransparencyCapture.RecordHairLightingParameters(slot,*m_TransparencyCaptureRegion,command,true))
            throw std::runtime_error("Hair Cloud prefix region exceeds its current pool");
        command.EnsureComputeShader(*shader,{m_Scene->GetGlobalDescriptorSetLayout(),m_TransparencyResolveLayout});
        command.DispatchCompute(*shader,(region.width+7u)/8u,(region.height+7u)/8u,1u,
            {m_Scene->GetGlobalDescriptorSet(),m_TransparencyResolveSets.at(slot)},&region,sizeof(region));
        VkMemoryBarrier queryReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        queryReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        queryReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{queryReady});
    }

    void VansVKDevice::RecordHairLighting(VansRenderPassManager* passes, VansVKCommandBuffer& command,
        const VansTransparencyResolveParamsGPU* packedRegion)
    {
        VANS_GPU_SCOPE(command.GetVKCommandBuffer(),"Hair Lighting Pass");
        const bool media = m_TransparencyRawCaptureRecorded && m_TransparencyCaptureRegion &&
            m_TransparencyCaptureWorkload.RequiresHairMediaLighting();
        const auto slot=GetFrameResourceSlot();
        const auto timingCommand=Vans::VansGpuProfiler::Get().IsFrameCaptureActive()
            ?command.GetVKCommandBuffer():VK_NULL_HANDLE;
        {
            VANS_GPU_SCOPE(timingCommand,"HairLighting.BasePass");
            passes->BeginRenderPass(passes->GetVansHairLightingPass(),command,m_globalRenderStateData,static_cast<int>(slot));
            if (!media) DrawHairLighting(passes,command);
            passes->EndRenderPass(command,m_globalRenderStateData);
        }
        if (!media) return;
        const auto& region = *m_TransparencyCaptureRegion;
        if (!packedRegion)
        {
            const VansTransparencyResolveParamsGPU parameters{region.x,region.y,region.width,region.height,0u,0u,0u,0u};
            RecordHairMediaPrefix(passes, command, parameters, false);
        }
        {
            VANS_GPU_SCOPE(timingCommand,"HairLighting.MediaDraw");
            passes->BeginRenderPass(passes->GetVansHairLightingLoadPass(),command,m_globalRenderStateData,static_cast<int>(slot));
            command.SetScissor(0u,{{{static_cast<std::int32_t>(region.x),static_cast<std::int32_t>(region.y)},{region.width,region.height}}});
            if (packedRegion)
            {
                VANS_GPU_SCOPE(timingCommand,"HairLighting.PackedSeed");
                DrawHairFullscreen(command, "HairPackedLightingSeed", packedRegion);
            }
            DrawHairLighting(passes,command,true);
            passes->EndRenderPass(command,m_globalRenderStateData);
        }
        // 半透合成继续使用片元阶段写入的查询状态。
        VkMemoryBarrier queryReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        queryReady.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        queryReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{queryReady});
    }

    void VansVKDevice::DrawHairFullscreen(VansVKCommandBuffer& commandBuffer, const char* program,
        const VansTransparencyResolveParamsGPU* region)
    {
        if (!m_HairLightingDescriptorsReady || m_HairLightingPassSets.empty()) return;
        auto* shader = VansShaderManager::Get().FindGraphicsShader(program);
        if (!shader) throw std::runtime_error(std::string(program) + " shader is not registered");
        m_globalRenderStateData.vertexInputBindingDescriptions = nullptr;
        m_globalRenderStateData.vertexInputAttributeDescriptions = nullptr;
        auto* pipeline = commandBuffer.EnsureGraphicsShader(*shader, m_globalRenderStateData,
            {m_Scene->GetGlobalDescriptorSetLayout(), m_HairLightingPassLayout});
        if (!pipeline) throw std::runtime_error(std::string(program) + " pipeline is unavailable");
        commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0,
            {m_Scene->GetGlobalDescriptorSet(), m_HairLightingPassSets[GetFrameResourceSlot()]}, {});
        commandBuffer.BindGraphicsPipeline(*pipeline);
        if (region)
            commandBuffer.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0u, sizeof(*region), region);
        commandBuffer.Draw(3, 1, 0, 0);
    }

	void VansVKDevice::DrawHairComposite(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
		if (!m_HairCompositeDescriptorsReady || m_HairCompositePassSets.empty())
		{
			return;
		}

		VansGraphicsShader* shader = VansShaderManager::Get().FindGraphicsShader("HairComposite");
		if (shader == nullptr)
		{
			return;
		}

		m_globalRenderStateData.vertexInputBindingDescriptions = nullptr;
		m_globalRenderStateData.vertexInputAttributeDescriptions = nullptr;

		std::vector<VkDescriptorSetLayout> layouts = { m_Scene->GetGlobalDescriptorSetLayout(), m_HairCompositePassLayout };
		std::vector<VkDescriptorSet> sets = { m_Scene->GetGlobalDescriptorSet(),
			m_HairCompositePassSets[GetFrameResourceSlot()] };

		commandBuffer.EnsureGraphicsShader(*shader, m_globalRenderStateData, layouts);
		commandBuffer.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *shader, 0, sets, {});
		commandBuffer.BindGraphicsPipeline(*shader->GetGraphicsPipeline());
		commandBuffer.Draw(3, 1, 0, 0);
	}

}
