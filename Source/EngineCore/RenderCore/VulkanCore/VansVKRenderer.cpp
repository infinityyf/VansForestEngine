#include "VansVKDevice.h"
#include "../../../Graphics/Vulkan/VansStreamlineRuntime.h"
#include "../PathTracingCore/VansPathTracer.h"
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
#include "../WaterCore/VansWaterSystem.h"
#include "../WeatherCore/VansRainRenderSystem.h"
#include "../VansRenderBootstrapSettings.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansProfiler.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include <algorithm>
#include "../VansRenderDiagnostics.h"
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
		constexpr std::array<const char*, 3> AmbientSkyCacheResourceNames{
			"AmbientSkyCacheX", "AmbientSkyCacheY", "AmbientSkyCacheZ"};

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
			constexpr const char* GraphicsSSR = "GraphicsSSR";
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
			&& (!m_StartupResources.features.decals || (slot.decalSecondaryCommands && slot.decalSecondaryCommands->IsReady())))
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
		if (m_StartupResources.features.decals && (!slot.decalSecondaryCommands || !slot.decalSecondaryCommands->IsReady())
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
            if (m_DeviceLost) ReportDeviceFault("frameWait", &CurrentFrameSlot());
            return;
        }
        if (CurrentFrameSubmitGraph().HasSubmittedNodes() && !ResetSubmittedAsyncFrameCommands(CurrentAsyncFrameCommands())) return;
        rayTracingContext.DiscardGIProbeUpdate(GetFrameRecordingSerial());
		CurrentGraphicsCommandBuffer().ResetCommandBuffer(false);
		for (const auto& entry : CurrentAsyncFrameCommands().Entries())
            if (entry.buffer.m_CommandBufferFinishSubmitFence) entry.buffer.ResetCommandBuffer(false);
		ResetSecondaryCommandBuffersIfNeeded(CurrentFrameSlot());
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
		CurrentFrameContext().fsrCompositionWrite = VansFSRCompositionWrite::None;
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
		ReleaseFrameGenerationAtIdle();

		if (!m_VansVKSurface.CreateVulkanSwapChain(m_VansVKPhysicalDevice, m_VansVKLogicDevice, {width, height}))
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
		if (m_DeviceLost) return false;
		if (!EnsureFrameContextRingResources() ||
			!RecreateSwapchainPresentSemaphores())
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer semaphores.");
			return false;
		}
		const VkExtent2D initialRenderExtent = CalculateUpscalerRenderExtent();
		m_RenderWidth = initialRenderExtent.width;
		m_RenderHeight = initialRenderExtent.height;
		if (!GrowFrameInputsAtIdle(m_ConfiguredFramesInFlight))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize frame inputs.");
			return false;
		}
		if (!m_DrawInstanceArena.Initialize(m_VansVKLogicDevice))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to initialize renderer-owned draw-instance resources.");
			return false;
		}

		auto renderPassManager = VansRenderPassManager::GetInstance();
		renderPassManager->SetupVansDeferredRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue,
			{ m_RenderWidth, m_RenderHeight }, m_ConfiguredFramesInFlight, m_StartupResources.features);
		if (m_StartupResources.features.punctualShadows) m_PunctualShadowFrameState.m_Manager = VansPunctualShadowManager(m_StartupResources.punctualAtlasResolution);
		renderPassManager->SetupVansShadowRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue,
			m_StartupResources.cascadeResolution, m_StartupResources.worldShadowResolution);
		if (m_StartupResources.features.punctualShadows) renderPassManager->SetupVansPunctualShadowRenderPass(m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue, m_StartupResources.punctualAtlasResolution);
		renderPassManager->SetupVansSkyMotionVectorRenderPass(m_VansVKLogicDevice, { m_RenderWidth, m_RenderHeight });
		renderPassManager->SetupHairPasses(m_VansVKLogicDevice, m_VansVKPhysicalDevice,
            { m_RenderWidth, m_RenderHeight }, m_ConfiguredFramesInFlight);
        if (m_StartupResources.features.hair) m_Hair.Initialize(m_VansVKLogicDevice, m_StartupResources.debugPreviews);
		m_Hair.PrepareCompositeAtIdle(*renderPassManager);
		ConfigureTransmissionGlassAtIdle(*renderPassManager);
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

		auto& shaders = VansShaderManager::Get();
		m_SkyMotionVectorShader = shaders.FindGraphicsShader("SkyMotionVector");
		if (m_StartupResources.features.temporalUpscaling) m_OpaqueTemporalHints.BindPrograms();
		if (m_StartupResources.features.occlusion) m_MainCameraVisibilityState.InitializeHiZCullPass();
		PrepareRenderingData();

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
			renderPassManager->GetFinalDisplayColor().GetImageView(),
			fsrDisplayExtent);

		return true;
	}

	void VansVKDevice::BuildCurrentRenderFramePlan(VansRenderPassManager* renderPassManager)
	{
		VANS_PROFILE_SCOPE("Render::BuildRenderFramePlan", Vans::ProfileCategory::RenderPrepare);
		(void)renderPassManager;

		CurrentFrameContext().swapchainImageIndex = m_SwapChainImageIndex;
		BindFrameSyncResources(CurrentFrameSlot());
		CurrentFrameContext().frameSubmitSucceeded = true;
		auto& features = m_CurrentRenderSceneSnapshot.features;
        if (m_PathTracingConfig.mode != VansRenderMode::Raster &&
            (!m_PathTracer || !m_PathTracer->MatchesGeometry(*m_Scene)))
        {
            std::string error;
            if (!ApplyPathTracingConfigAtIdle(m_PathTracingConfig, error, &m_CurrentRenderSceneSnapshot))
                throw std::runtime_error("Path tracing preparation failed: " + error);
        }
        features.pathTracing = bool(m_PathTracer);
        features.pathUpscaling = features.pathTracing && m_DLSSEnabled;
        features.pathRRBloom = features.pathUpscaling && m_PathTracingConfig.RequestsRR() &&
            m_CurrentRenderSceneSnapshot.postProcess.enableBloom && !IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
        features.hasSurfaceParticles = m_PathTracer && !m_Scene->GetPreparedParticles().DrawItems().empty();
        features.usesParticleGI = !m_PathTracer && m_Scene && m_Scene->GetPreparedParticles().UsesProbeLighting();
		features.usesUnifiedTransparency = m_TransparencyFrameActive;
		features.usesResolvedTemporalSurfaces = UsesTemporalSurfaceOutputs();
        features.usesRayTracingGI = SupportsRayTracing();
        features.usesFixedWorldGI = m_SSGI.directional;
        features.ssgiEnabled = m_StartupResources.features.ssgi;
    features.ssrEnabled = m_StartupResources.features.ssr;
        features.terrainEnabled = m_StartupResources.features.terrain;
        features.vegetationEnabled = m_StartupResources.features.vegetation;
        features.waterEnabled = m_StartupResources.features.water;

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
		if (!WaitForDevice() && !m_DeviceIdle.DrainedAfterLoss(m_VansVKLogicDevice))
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
		frame.graphicsSSRFence = slot.asyncCommands.graphicsSSR.m_CommandBufferFinishSubmitFence;
		frame.graphicsScreenFence = slot.asyncCommands.graphicsScreen.m_CommandBufferFinishSubmitFence;
		frame.shadowMapsFence = slot.asyncCommands.shadowMaps.m_CommandBufferFinishSubmitFence;
		frame.gbufferFence = slot.asyncCommands.gbuffer.m_CommandBufferFinishSubmitFence;
		frame.gbufferMaterialFence = slot.asyncCommands.gbufferMaterial.m_CommandBufferFinishSubmitFence;
		frame.vegetationFence = slot.asyncCommands.vegetation.m_CommandBufferFinishSubmitFence;
		frame.earlyAuxFence = slot.asyncCommands.earlyAux.m_CommandBufferFinishSubmitFence;
		frame.asyncAtmosphereFence = slot.asyncCommands.asyncAtmosphere.m_CommandBufferFinishSubmitFence;
		frame.giTraceFence = slot.asyncCommands.giTrace.m_CommandBufferFinishSubmitFence;
		frame.giProbeUpdateFence = slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence;
		frame.giDataFence = slot.asyncCommands.giData.m_CommandBufferFinishSubmitFence;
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
		frame.fsrCompositionWrite = VansFSRCompositionWrite::None;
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
            slot.submitGraph.Shutdown(&m_DeviceIdle);
            slot.submitGraph.Bind(m_VansVKLogicDevice, m_VansVKGraphicsQueue, m_VansVKComputeQueue);
            // 设备丢失后映射内存内容未定义。只退役已确认完成的反馈。
            if (slot.gpuWorkPending && !m_DeviceLost)
            {
                rayTracingContext.CompleteGIProbeUpdate(slot.submittedWithAsyncCompute
                    ? slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence
                    : slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
                RetireGIConsumerWork(slot);
            }
            slot.giConsumerWork = {};
            slot.profilerFrameIndex = UINT64_MAX;
			slot.deferredDeletes.Flush();
			slot.projectPreludeSubmit.Shutdown(&m_DeviceIdle);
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
		if (m_DeviceLost) return false;
		if (slot.projectPreludeSubmit.HasPendingWork())
		{
			if (!slot.projectPreludeSubmit.WaitForCompletion())
			{
				m_DeviceLost = slot.projectPreludeSubmit.WasDeviceLost();
				slot.frameContext.frameSubmitSucceeded = false;
				return false;
			}
			const auto fence = slot.projectPreludeCommandBuffer.m_CommandBufferFinishSubmitFence;
			const auto result = vkResetFences(m_VansVKLogicDevice, 1, &fence);
			if (result != VK_SUCCESS)
			{
				m_DeviceLost = result == VK_ERROR_DEVICE_LOST;
				slot.frameContext.frameSubmitSucceeded = false;
				return false;
			}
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
            if (m_DeviceLost) ReportDeviceFault("frameSlotWait", &slot);
			slot.frameContext.frameSubmitSucceeded = false;
			return false;
		}
        {
            VANS_PROFILE_SCOPE("Vulkan::RetireTextureReaders", Vans::ProfileCategory::RenderPrepare);
            slot.textureReaderLeases.clear();
            if (m_TextureStreaming) m_TextureStreaming->RetireFrameSlot(slot.slotIndex);
        }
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
        {
            VANS_PROFILE_SCOPE("Vulkan::RetireGIConsumers", Vans::ProfileCategory::RenderPrepare);
            RetireGIConsumerWork(slot);
        }
        Vans::VansGpuProfiler::Get().MarkSubmittedFrameRetired(slot.profilerFrameIndex);
		slot.profilerFrameIndex = UINT64_MAX;
        {
            VANS_PROFILE_SCOPE("Vulkan::RetireGIProbeUpdate", Vans::ProfileCategory::RenderPrepare);
            rayTracingContext.CompleteGIProbeUpdate(slot.submittedWithAsyncCompute
                ? slot.asyncCommands.giProbeUpdate.m_CommandBufferFinishSubmitFence : fence);
        }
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
			(!m_FrameQueueTimelines.IsReady()))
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
        const auto trimSlots = [&](uint32_t count) {
            if (m_Scene) m_Scene->ShrinkRenderFrameSlotsAtIdle(count);
            m_TileLightLists.TrimAtIdle(m_VansVKLogicDevice, count);
            TrimFrameInputsAtIdle(count);
        };
        const bool growing = framesInFlight > previousFramesInFlight;
		const auto rollbackFrameTargetGrowth = [&]()
		{
            if (growing) trimSlots(previousFramesInFlight);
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
        if (growing && ((m_FrameContextRingSlots[0].cameraDataBuffer.GetNativeBuffer() && !GrowFrameInputsAtIdle(framesInFlight)) ||
            !m_TileLightLists.GrowAtIdle(m_VansVKLogicDevice, framesInFlight) ||
            (m_Scene && !m_Scene->GrowRenderFrameSlotsAtIdle(framesInFlight))))
        {
            rollbackFrameTargetGrowth();
            VANS_LOG_ERROR("[VansVKDevice] Failed to grow render frame slots.");
            return false;
        }
		if (!ApplyFrameContextRingStateAtIdle(framesInFlight))
		{
			rollbackFrameTargetGrowth();
			return false;
		}
        if (framesInFlight < previousFramesInFlight) trimSlots(framesInFlight);
        if (growing && m_Scene) PublishGlobalTileLightDescriptors(*m_Scene);
		if (renderPassManager != nullptr)
			renderPassManager->ShrinkFrameTargetsAtIdle(framesInFlight,
				m_MaintenanceGraphicsCommandBuffer, m_VansVKGraphicsQueue);
		if (previousTargets.hair != 0u && previousTargets.hair != framesInFlight)
			m_Hair.RebindFrameTargetsAtIdle(*renderPassManager);
		if (previousTargets.opaqueSceneColor != 0u &&
			previousTargets.opaqueSceneColor != framesInFlight)
			m_TransmissionGlass.BindSharedTargetsAtIdle(*renderPassManager);
		if (previousTargets.decal != 0u && previousTargets.decal != framesInFlight && m_Scene != nullptr)
			m_Scene->MarkRenderNodeDescriptorSetsDirty();
		if (previousTargets.gbuffer != 0u && previousTargets.gbuffer != framesInFlight)
		{
			m_GTAO.BindGBufferAtIdle(*renderPassManager);
			m_HZB.BindGBufferAtIdle(*renderPassManager);
			if (m_StartupResources.features.ssr) m_SSR.BindGBufferAtIdle(*renderPassManager);
			m_ScreenSpaceShadow.BindGBufferAtIdle(*renderPassManager, GetSceneDepthPyramid());
			ResetFeatureDescriptorSets();
		}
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
		// Queued frames must wait for the host to supply a valid framebuffer extent.
		slot.frameContext.surfaceResizeRequired = m_SwapchainAcquireState != SwapchainAcquireState::None;
		if (slot.frameContext.surfaceResizeRequired) return false;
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

    void VansVKDevice::RecordPostDepthTransparency(VansRenderPassManager* passes, VansVKCommandBuffer& command)
    {
        const bool isolatedDebug = IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
        const auto frameSlot = static_cast<int>(GetFrameResourceSlot());
        const auto gbufferSlot = static_cast<int>(GetCurrentGBufferTargetSlot());

        const VansHairRenderFrame hairFrame{*passes, *m_Scene, command, m_globalRenderStateData,
            static_cast<std::uint32_t>(frameSlot)};
        const bool hairVisible = !isolatedDebug && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairVisibility);
        if (hairVisible) m_Hair.RecordVisibility(hairFrame);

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

        const bool hasMedia = m_TransparencyRawCaptureRecorded && m_TransparencyCaptureRegion &&
            m_TransparencyCaptureWorkload.RequiresHairMediaLighting();
        const bool packed = hasMedia && hairVisible && m_Hair.LightingReady() &&
            m_TransparencyCaptureWorkload.RequiresRadianceQueries() &&
            IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairDepthResolve) &&
            IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HairLighting);
        VansTransparencyResolveParamsGPU hairRegion{};
        if (hasMedia)
        {
            const auto& region = *m_TransparencyCaptureRegion;
            hairRegion = {region.x, region.y, region.width, region.height, 0u, 0u, 0u, 0u};
            if (packed) RecordHairMediaPrefix(passes, command, region, hairRegion, true);
        }
        if (hairVisible)
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HairDepthResolve, [&]()
            {
                m_Hair.RecordDepthResolve(hairFrame, packed ? &hairRegion : nullptr);
            });
        if (!isolatedDebug)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HairLighting, [&]()
            {
                VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Hair Lighting Pass");
                if (hasMedia && !packed)
                    RecordHairMediaPrefix(passes, command, *m_TransparencyCaptureRegion, hairRegion, false);
                m_Hair.RecordLighting(hairFrame, hasMedia ? &hairRegion : nullptr, packed,
                    Vans::VansGpuProfiler::Get().IsFrameCaptureActive() ? command.GetVKCommandBuffer() : VK_NULL_HANDLE);
            });
            if (kRenderDiagnostics) RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HairDebug, [&]()
            {
                CurrentFrameContext().hairDebugPreviewWritten = m_Hair.RecordDebugPreview(hairFrame);
            });
        }

        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::DepthOfFieldPrepare, [&]()
        {
            VkMemoryBarrier sceneColorToPostProcess{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            sceneColorToPostProcess.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            sceneColorToPostProcess.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                {sceneColorToPostProcess});

            const auto& postProcess = m_CurrentRenderSceneSnapshot.postProcess;
            if (!isolatedDebug && postProcess.enableDepthOfField &&
                GetCurrentGBufferTargetSlot() < passes->GetGBufferFrameTargetCount())
            {
                m_DepthOfField.Record(command, GetFrameResourceSlot(), passes->GetColor(),
                    passes->GetGbuffer2(GetCurrentGBufferTargetSlot()), m_Scene->GetGlobalDescriptorSetLayout(),
                    m_Scene->GetGlobalDescriptorSet(), postProcess.prepared ? &postProcess.depthOfField : nullptr);
            }

            VkMemoryBarrier postProcessComputeToFragment{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            postProcessComputeToFragment.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            postProcessComputeToFragment.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                {postProcessComputeToFragment});
        });

        if (!isolatedDebug)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TransparentSceneColorPrepare,
                [&]()
                {
                    const auto slot = static_cast<std::uint32_t>(frameSlot);
                    m_SceneColorSnapshots.RecordRaw(passes->GetRawOpaqueSceneColor(slot), command);
                    const auto& profile = m_CurrentRenderSceneSnapshot.postProcess;
                    const auto recordBackground = [&]()
                    {
                        m_SceneColorSnapshots.Record(VansSceneColorSnapshotStage::ViewBackground,
                            passes->GetColor(), passes->GetViewBackground(slot), command);
                    };
                    if (profile.enableDepthOfField && !profile.blurTransmissionBackground)
                        recordBackground();
                    if (profile.enableDepthOfField)
                        m_DepthOfField.ResolveInto(command, passes->GetColor());
                    if (!profile.enableDepthOfField || profile.blurTransmissionBackground)
                        recordBackground();
                });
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
        m_TemporalSurface.BeginFrame();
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
			m_Scene->PrepareRenderObjectFrameData(m_CurrentRenderSceneSnapshot);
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
        auto* preparePasses=VansRenderPassManager::GetInstance();
        preparePasses->EnsureWorldShadowResources();
		const auto drawContext=[&](VansVKRenderPass& pass)
        {
            const auto info=preparePasses->GetRenderPassRuntimeInfo(pass);
            auto state=m_globalRenderStateData;state.currentRenderPass=info.renderPass;state.currentSubpass=info.subpass;state.renderPassOwner=&pass;
            state.viewport=info.viewport;state.scissor=info.scissor;
            return state;
        };
        m_Scene->PrepareRenderBackendData(m_CurrentRenderView,m_CurrentRenderSceneSnapshot,
            drawContext(preparePasses->m_VansGBufferPass),drawContext(preparePasses->m_VansShadowPass),
            drawContext(preparePasses->m_VansPunctualShadowPass),drawContext(preparePasses->m_WorldShadowPass));
        m_Volumes.Prepare(*this,*m_Scene,m_StartupResources,m_TextureStreamingIO,frameResourceSlot);
        m_SmokeShadows.Prepare(*this,m_StartupResources.smokeShadows,m_CurrentRenderView,
            m_CurrentRenderSceneSnapshot,m_PunctualShadowFrameState.GetGPUShadowData(),
            *m_Scene,m_Volumes.Casters(),frameResourceSlot);
		m_DrawInstanceArena.BeginFrame(frameResourceSlot);
        if (!m_Scene->BindProjectRenderPassOutputs(frameResourceSlot))
            throw std::runtime_error("Project RenderTexture frame descriptor binding failed.");
		VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);

		auto renderPassManager = VansRenderPassManager::GetInstance();
        m_SceneColorSnapshots.BeginFrame();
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
		// Overlap the first lighting build with the independent passes preceding it.
		VansPipelineBuild lighting[2];
		const bool prewarm = CurrentFrameContext().frameNumber == 1 && Vans::VansJobSystem::Get().IsRunning();
		if (prewarm &&
			IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::RawOpaqueLighting))
		{
			m_Scene->PrewarmDeferredShading(GetLogicDevice(),
				drawContext(renderPassManager->GetVansRawOpaqueLightingPass()), lighting);
		}
        auto* vegetation = m_Scene->GetVegetationCollection();
        if (vegetation)
            vegetation->PrepareTreeTemporalTarget(
                renderPassManager->GetOpaqueTemporalHints(GetCurrentGBufferTargetSlot()).GetImageView(),
                renderPassManager->GetGBufferFrameTargetGeneration(), GetFrameResourceSlot());
        // A bound image alone does not provide depth history. The PT plan omits the HZB pass.
        const bool producesHZB = IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::HZB);
        // PT uses one graphics command here. Keep every marker outside render passes.
        const auto ptBoundary = [&](VansVKCommandBuffer& command, const char* name)
        {
            if (!m_PathTracer || m_AsyncComputeEnabled) return;
            MarkGraphics(command.GetVKCommandBuffer(), name);
        };
        const auto recordVegetationSimulation = [&](VansVKCommandBuffer& command)
        {
            if (!vegetation)
                return;
            const auto& snapshot = m_CurrentRenderSceneSnapshot;
            const auto& lights = snapshot.light.directionalLights;
            vegetation->RecordSimulation(command, GetFrameResourceSlot(), !m_AsyncComputeEnabled,
                static_cast<float>(GetCurrentRenderTimingSnapshot().renderDeltaSeconds),
                lights.empty() ? nullptr : &lights.front(), producesHZB, m_CameraData);
        };


        const auto recordCrowdPreparation = [&](VansVKCommandBuffer& commandBuffer)
        {
            if (auto* crowd = m_Scene->GetCrowdDrawBatch())
            {
                const bool resetHistory = m_CameraRenderFrameIndex == 0 ||
                    m_CurrentRenderView.historyReset != VansRenderViewHistoryReset::None;
                crowd->RecordPrepare(commandBuffer, GetFrameResourceSlot(),
                    m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet(),
                    GetOcclusionDepthPyramid(), producesHZB ? static_cast<int>(GetDepthPyramidMipCount()) : 0,
                    resetHistory, m_CurrentRenderSceneSnapshot.crowd);
            }
        };

		const auto recordSceneGBuffer = [&](VansVKCommandBuffer& commandBuffer, const char* submitNode)
		{
            const auto info=renderPassManager->GetRenderPassRuntimeInfo(
                renderPassManager->m_VansGBufferPass,static_cast<int>(GetCurrentGBufferTargetSlot()),0);
            GlobalStateData gbufferState=m_globalRenderStateData;
            gbufferState.currentRenderPass=info.renderPass;gbufferState.currentSubpass=info.subpass;
            gbufferState.renderPassOwner=&renderPassManager->m_VansGBufferPass;
            gbufferState.viewport=info.viewport;gbufferState.scissor=info.scissor;
            {
                VANS_PROFILE_SCOPE("GBuffer::PrepareResourcePipelines",Vans::ProfileCategory::RenderPrepare);
                m_Scene->ForEachPublishedOpaqueShader([&](VansGraphicsShader& shader)
                {
                    shader.PrepareDrawBindings(GetLogicDevice(), gbufferState);
                });
            }
            PrepareMainOpaqueGpuDraw(renderPassManager,commandBuffer,static_cast<int>(GetCurrentGBufferTargetSlot()));
            auto& submission=m_Scene->GetOpaqueDrawSubmissionScratch();
            if(!m_MainOpaqueGpuPrepared && !m_Scene->BuildOpaqueDrawSubmission(gbufferState,submission,false,m_PathTracer ? m_PathTracer->GBuffer() : nullptr))
                throw std::runtime_error("Published GBuffer instance upload failed");
            auto& hints = renderPassManager->GetOpaqueTemporalHints(GetCurrentGBufferTargetSlot());
            if (hints.GetImage())
            {
                ptBoundary(commandBuffer,"hints.begin");
                m_OpaqueTemporalHints.Clear(commandBuffer, hints, GetFrameRecordingSerial());
            }
            ptBoundary(commandBuffer,"gbuffer.begin");
			if (!RecordSceneGBufferParallel(renderPassManager, commandBuffer,
				static_cast<int>(GetCurrentGBufferTargetSlot()),submission))
			{
				RecordFrameGraphicsPassNoGpuScope(
					m_CurrentFramePlan,
					VansRenderPassNames::GBuffer,
					renderPassManager,
					renderPassManager->m_VansGBufferPass,
					commandBuffer,
					m_globalRenderStateData,
					[&]() { RecordPreparedSceneGBuffer(commandBuffer,gbufferState,submission); },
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
                    &renderPassManager->GetTreeLocalVisibility(target) };
                for (auto* color : colors) if (color->GetImage()) color->SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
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
				m_Scene->RecordTerrainRvtFeedback(commandBuffer, GetFrameResourceSlot());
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
        if (m_PathTracer && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::SkyMotionVector))
            ptBoundary(commandBuffer,"sky.end");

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
        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::PathTracing, [&]() {
            std::string error;
            MarkGraphics(commandBuffer.GetVKCommandBuffer(),"pt.begin");
            if (!m_PathTracer || !m_PathTracer->Record(commandBuffer, GetFrameResourceSlot(),
                m_CurrentRenderSceneSnapshot, m_CameraData, m_DLSSEnabled ? &m_CameraTemporalJitter : nullptr,
                m_LightCookieDescriptors, renderPassManager->GetColor(),
                m_CurrentRenderView.historyReset != VansRenderViewHistoryReset::None, error,
                &renderPassManager->GetGbuffer1(GetCurrentGBufferTargetSlot()),
                &renderPassManager->GetGbuffer2(GetCurrentGBufferTargetSlot())))
                throw std::runtime_error("Path tracing recording failed: " + error);
            MarkGraphics(commandBuffer.GetVKCommandBuffer(),"pt.end");
        });
		RecordFrameGraphicsPass(
			m_CurrentFramePlan,
			VansRenderPassNames::RawOpaqueLighting,
			"Raw Opaque Lighting Pass",
			renderPassManager,
			renderPassManager->GetVansRawOpaqueLightingPass(),
			commandBuffer,
			m_globalRenderStateData,
			[&]() { m_Scene->DeferredShading(commandBuffer, m_globalRenderStateData); },
			static_cast<int>(GetFrameResourceSlot()));
            if (IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::RawOpaqueLighting))
            {
                // RenderPass 的隐式 finalLayout 已生效；后续拷贝不能仍按 UNDEFINED 丢弃这些输出。
                renderPassManager->GetRawOpaqueSceneColor(GetFrameResourceSlot()).SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                if (m_StartupResources.features.ssgi) renderPassManager->GetDiffuseExitantRadianceHistory().SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
		};

		auto* water = m_Scene->GetWaterSystem();
		const auto waterFrameSlot = GetFrameResourceSlot();
		const bool drawWaterSurfaces = m_Scene->HasWaterNodes();
		const auto recordWaterGBuffer = [&](VansVKCommandBuffer& commandBuffer)
		{
		if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot) &&
			IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterGBuffer))
		{
			if (water != nullptr)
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
				water->Update(waterFrameSlot, waterDelta, camPos, viewMatrix,
					vpMatrix,
                        mainLightDir, mainLightColor);
				RecordFrameGpuStep(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterWaveCompute,
					"Water Wave Compute",
					commandBuffer.GetVKCommandBuffer(),
					[&]()
					{
						water->UpdateWaveSimulation(commandBuffer, waterFrameSlot);
					});
				RecordFrameGraphicsPass(
					m_CurrentFramePlan,
					VansRenderPassNames::WaterGBuffer,
					"Water GBuffer Pass",
					renderPassManager,
					renderPassManager->GetVansWaterGBufferPass(),
					commandBuffer,
					m_globalRenderStateData,
					[&]()
					{
						if (drawWaterSurfaces)
							water->RenderWaterGBuffer(commandBuffer, m_globalRenderStateData, waterFrameSlot);
					},
					static_cast<int>(GetCurrentGBufferTargetSlot()));
			}
		}
		};

		const auto gbufferSlot = GetCurrentGBufferTargetSlot();
		const auto sceneGlobalLayout = m_Scene->GetGlobalDescriptorSetLayout();
		const auto sceneGlobalSet = m_Scene->GetGlobalDescriptorSet();
        // 功能录制只接收实际命令缓冲。单队列与异步路径仅安排顺序、同步点和提交边界。
        const auto recordUploads = [&](VansVKCommandBuffer& command)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::VideoTextureUpload, [&]() {
                m_Scene->RecordFrameUploads(command, GetFrameResourceSlot(), m_CurrentRenderSceneSnapshot, m_GILightingContentChanges);
            });
            m_Volumes.RecordUploads(command,GetFrameResourceSlot());
            m_SmokeShadows.Record(command,GetFrameResourceSlot());
            if (m_TextureStreaming)
                m_TextureStreaming->RecordUploads(command, GetFrameResourceSlot());
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ClothVertexUpload, [&]() {
                VANS_PROFILE_SCOPE("Vulkan::RecordClothVertexUploads", Vans::ProfileCategory::CommandRecord);
                m_Scene->RecordClothVertexUploads(command, m_CurrentRenderSceneSnapshot);
            });
        };
        const auto recordCulling = [&](VansVKCommandBuffer& command)
        {
            if (m_StartupResources.features.occlusion) RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::MainCameraHiZCull, [&]() {
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Main Camera HiZ Cull",
                    m_AsyncComputeEnabled ? Vans::VansGpuQueueLane::Compute : Vans::VansGpuQueueLane::Graphics);
                m_MainCameraVisibilityState.RecordHiZCull(*this, command, GetOcclusionDepthPyramid(),
                    GetDepthPyramidMipCount(), sceneGlobalLayout, sceneGlobalSet,
                    static_cast<uint32_t>(m_RenderFrameNumber), m_CameraData.lastViewMatrix);
            });
        };
        const auto recordGeometry = [&](VansVKCommandBuffer& command, const char* submitNode)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SurfaceWeatherRipple, [&]() {
                if (auto* rain = m_Scene->GetRainRenderSystem())
                    rain->GenerateSurfaceRipple(command, m_CurrentRenderSceneSnapshot.surfaceWeather);
            });
            RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::GBuffer, "GBuffer Pass",
                command.GetVKCommandBuffer(), [&]() {
                    if (m_AsyncComputeEnabled) recordCrowdPreparation(command);
                    recordSceneGBuffer(command, submitNode);
                });
            recordTerrainFeedback(command);
        };
        const auto recordShadows = [&](VansVKCommandBuffer& command)
        {
            auto cmd = command.GetVKCommandBuffer();
            {
                VANS_GPU_SCOPE(cmd, "Cascade Shadow");
                for (int cascade = 0; cascade < static_cast<int>(kVansRenderBootstrapSettings.cascadeCount); ++cascade)
                {
                    m_globalRenderStateData.cascadeIndex = cascade;
                    RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::CascadeShadow, CascadeShadowGpuScopes[cascade], cmd, [&]() {
                        if (m_AsyncComputeEnabled)
                            RecordCascadeShadowLayer(renderPassManager, command, cascade);
                        else
                            RecordFrameGraphicsPassNoGpuScope(m_CurrentFramePlan, VansRenderPassNames::CascadeShadow,
                                renderPassManager, renderPassManager->m_VansShadowPass, command, m_globalRenderStateData,
                                [&]() { DrawShadowMap(renderPassManager, cmd); }, cascade);
                    });
                }
                m_globalRenderStateData.cascadeIndex = -1;
            }
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::WorldShadowCache,
                [&]() { RecordWorldShadowCache(renderPassManager, command); });
            for (uint32_t atlas = 0; atlas < VANS_PUNCTUAL_SHADOW_ATLAS_COUNT; ++atlas)
            {
                if (!HasPunctualShadowJobsForAtlas(m_CurrentRenderSceneSnapshot, atlas)) continue;
                RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::PunctualShadow,
                    atlas == VANS_PUNCTUAL_SHADOW_PRIMARY_ATLAS_INDEX ? "Punctual Shadow Atlas 0" : "Punctual Shadow Atlas 1",
                    renderPassManager, renderPassManager->m_VansPunctualShadowPass, command, m_globalRenderStateData,
                    [&]() { DrawPunctualShadowMap(atlas); }, static_cast<int>(atlas));
            }
        };
        const auto recordAO = [&](VansVKCommandBuffer& command)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODepth,
                [&]() { m_GTAO.RecordDepth(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet, m_AsyncComputeEnabled); });
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAOMain,
                [&]() { m_GTAO.RecordMain(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet, m_AsyncComputeEnabled); });
        };
        const auto recordAtmosphere = [&](VansVKCommandBuffer& command)
        {
            auto* sky = m_Scene->GetAtmosphereSystem();
            if (sky) sky->UploadEnvironmentParameters(CurrentFrameContext().frameNumber, m_CurrentRenderSceneSnapshot.atmosphereLighting);
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AtmosphereStaticLuts, [&]() {
                m_AtmosphereFrameRecorded = true;
                CurrentFrameContext().atmosphereStaticLutsWritten = sky && sky->RecordStaticLutUpdates(command);
            });
            if (auto* clouds = m_Scene->GetVolumetricCloudSystem())
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::CloudShadow, [&]() {
                    m_CloudFrameRecorded = true;
                    clouds->RecordShadow(command);
                });
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AtmosphereViewLuts, [&]() {
                if (sky) sky->RecordViewLutUpdates(command);
            });
        };
        const auto recordSSR = [&](VansVKCommandBuffer& command)
        {
            RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::SSR, "SSR", command.GetVKCommandBuffer(), [&]() {
                m_SSR.Record(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet, m_TemporalReprojectionJitterUV);
            });
        };
        const bool earlyCloud = m_AsyncComputeEnabled && CanRecordCloudBeforeOpaque(m_CurrentFramePlan);
        const auto recordCloud = [&](VansVKCommandBuffer& command)
        {
            if (m_Scene->GetVolumetricCloudSystem()) RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::VolumetricCloud, "Cloud Ray March",
                command.GetVKCommandBuffer(), [&]() { UpdateVolumetricCloud(command); });
        };
        const auto recordScreenShadow = [&](VansVKCommandBuffer& command)
        {
            RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::ScreenSpaceShadow, "Screen Space Shadow",
                command.GetVKCommandBuffer(), [&]() {
                    m_ScreenSpaceShadow.Record(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet);
                });
        };
        const auto recordAODenoise = [&](VansVKCommandBuffer& command)
        {
            RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GTAODenoise,
                [&]() { m_GTAO.RecordDenoise(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet, false); });
        };
        const auto recordShadowPreview = [&](VansVKCommandBuffer& command)
        {
            if (kRenderDiagnostics) RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::PunctualShadowDebug,
                [&]() { UpdatePunctualShadowDebugPreview(*renderPassManager, command); });
        };
        const auto recordLocalMedia = [&](VansVKCommandBuffer& command)
        {
            RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::LocalMedia, "Local Media",
                command.GetVKCommandBuffer(), [&]() { UpdateLocalMedia(command); });
        };
        auto& graphics = CurrentGraphicsCommandBuffer();
        auto& frame = CurrentFrameContext();
        const auto begin = [&](VansVKCommandBuffer& command, const char* name)
        {
            m_pActiveCommandBuffer = &command;
            if (command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)) return true;
            VANS_LOG_ERROR("[VansVKDevice] Failed to begin " << name);
            frame.frameSubmitSucceeded = false;
            if (m_AsyncComputeEnabled) ResetAsyncFrameCommandBuffersAfterFailure();
            return false;
        };
        if (!m_AsyncComputeEnabled)
        {
            {
                VANS_PROFILE_SCOPE("Vulkan::BeginCommandBuffer", Vans::ProfileCategory::CommandRecord);
                if (!begin(graphics, "graphics")) return;
            }
            const auto cmd = graphics.GetVKCommandBuffer();
            ptBoundary(graphics,"graphics.begin");
#if VANS_PROFILER_ENABLED
            Vans::VansGpuProfiler::Get().BeginQueue(cmd, Vans::VansGpuQueueLane::Graphics);
#endif
            {
                VANS_GPU_SCOPE(cmd, "Graphics Frame Preparation");
                recordUploads(graphics);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::VegetationCompute, [&]() {
                    VANS_PROFILE_SCOPE("Vulkan::RecordVegetationCompute", Vans::ProfileCategory::CommandRecord);
                    recordVegetationSimulation(graphics);
                });
                recordCulling(graphics);
                recordCrowdPreparation(graphics);
            }
            {
                VANS_GPU_SCOPE(cmd, "Shadow Pass");
                recordShadows(graphics);
            }
            recordGeometry(graphics, VansFrameSubmitNodeNames::GraphicsFrame);
            ptBoundary(graphics,"gbuffer.end");
            recordSkyMotionAndDecals(graphics);
            recordAO(graphics);
            {
                VANS_GPU_SCOPE(cmd, "Compute Between GBuffer And Deferred");
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TileLightBuild,
                    [&]() { m_TileLightLists.Record(graphics, GetFrameResourceSlot(), sceneGlobalLayout, sceneGlobalSet, false); });
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::HZB,
                    [&]() { m_HZB.Record(graphics, gbufferSlot, sceneGlobalLayout, sceneGlobalSet); });
                recordShadowPreview(graphics);
                recordAODenoise(graphics);
                recordScreenShadow(graphics);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GITrace, [&]() { UpdateGITrace(graphics); });
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIProbeUpdate, [&]() { UpdateGIProbe(graphics); });
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                graphics.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
                recordAtmosphere(graphics);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AmbientSkyCache, [&]() { UpdateAmbientSkyCache(graphics); });
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIData, [&]() { UpdateGIData(renderPassManager, graphics); });
                recordSSR(graphics);
                recordLocalMedia(graphics);
                graphics.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {ready});
            }
        }
        else
        {
            auto& batch = CurrentAsyncFrameCommands();
            const auto recordBatch = [&](VansVKCommandBuffer& command, bool& recorded, const char* scope, auto&& record)
            {
                VANS_PROFILE_SCOPE(scope, Vans::ProfileCategory::CommandRecord);
                if (!begin(command, scope)) return false;
                record(command);
                if (!command.EndCommandBufferRecord())
                {
                    VANS_LOG_ERROR("[VansVKDevice] Failed to end " << scope);
                    frame.frameSubmitSucceeded = false;
                    ResetAsyncFrameCommandBuffersAfterFailure();
                    return false;
                }
                recorded = true;
                return true;
            };
            const auto submitPrefix = [&](RecordedFrameSubmitPhase phase, const char* scope)
            {
                if (!m_FrameQueueTimelines.IsReady()) return true;
                VANS_PROFILE_SCOPE(scope, Vans::ProfileCategory::VulkanSubmit);
                if (SubmitRecordedFrameCommands(CurrentFrameSubmitGraph(), phase)) return true;
                frame.frameSubmitSucceeded = false;
                ResetAsyncFrameCommandBuffersAfterFailure();
                return false;
            };
            constexpr auto computeLane = Vans::VansGpuQueueLane::Compute;
            constexpr auto graphicsLane = Vans::VansGpuQueueLane::Graphics;
            if (m_StartupResources.features.vegetation && !recordBatch(batch.vegetation, frame.vegetationRecorded, "Vulkan::RecordVegetation", [&](auto& command) {
                Vans::VansGpuProfiler::Get().BeginQueue(command.GetVKCommandBuffer(), computeLane);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::VegetationCompute, [&]() {
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Vegetation Compute", computeLane);
                    recordVegetationSimulation(command);
                });
            })) return;
            if (!recordBatch(batch.earlyAux, frame.earlyAuxRecorded, "Vulkan::RecordEarlyAux", [&](auto& command) {
                if (!m_StartupResources.features.vegetation)
                    Vans::VansGpuProfiler::Get().BeginQueue(command.GetVKCommandBuffer(), computeLane);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TileLightBuild, [&]() {
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Tile Light Build", computeLane);
                    m_TileLightLists.Record(command, GetFrameResourceSlot(), sceneGlobalLayout, sceneGlobalSet, true);
                });
                recordCulling(command);
            })) return;
            if (!recordBatch(batch.asyncAtmosphere, frame.asyncAtmosphereRecorded, "Vulkan::RecordAsyncAtmosphere", [&](auto& command) {
                recordAO(command);
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Async Atmosphere", computeLane);
                recordAtmosphere(command);
            })) return;
            if (!recordBatch(batch.gbuffer, frame.gbufferRecorded, "Vulkan::RecordGBufferCB", [&](auto& command) {
                Vans::VansGpuProfiler::Get().BeginQueue(command.GetVKCommandBuffer(), graphicsLane);
                recordUploads(command);
                recordGeometry(command, VansFrameSubmitNodeNames::GBuffer);
            })) return;
            if (!recordBatch(batch.gbufferMaterial, frame.gbufferMaterialRecorded, "Vulkan::RecordGBufferMaterialCB", [&](auto& command) {
                const auto cmd = command.GetVKCommandBuffer();
                Vans::VansGpuProfiler::Get().BeginQueue(cmd, graphicsLane);
                recordSkyMotionAndDecals(command);
                VkMemoryBarrier geometryToHZB{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                geometryToHZB.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
                geometryToHZB.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {geometryToHZB});
                RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::HZB, "HZB", cmd,
                    [&]() { m_HZB.Record(command, gbufferSlot, sceneGlobalLayout, sceneGlobalSet); });
            })) return;
            if (m_StartupResources.features.ssr && !recordBatch(batch.graphicsSSR, frame.graphicsSSRRecorded, "Vulkan::RecordGraphicsSSR", recordSSR)) return;

            const bool trace = m_CurrentRenderSceneSnapshot.features.usesRayTracingGI;
            if (trace && !recordBatch(batch.giTrace, frame.giTraceRecorded, "Vulkan::RecordGITrace", [&](auto& command) {
                {
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Ray Tracing", computeLane);
                    RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GITrace, [&]() { UpdateGITrace(command); });
                }
                VkMemoryBarrier geometryToSky{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                geometryToSky.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
                geometryToSky.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {geometryToSky});
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::AmbientSkyCache, [&]() { UpdateAmbientSkyCache(command); });
            })) return;
            if (!submitPrefix(RecordedFrameSubmitPhase::Geometry, "Vulkan::SubmitRecordedGeometry")) return;
            if (!recordBatch(batch.shadowMaps, frame.shadowMapsRecorded, "Vulkan::RecordShadowMaps", [&](auto& command) {
                Vans::VansGpuProfiler::Get().BeginQueue(command.GetVKCommandBuffer(), graphicsLane);
                recordShadows(command);
            })) return;
            if (!submitPrefix(RecordedFrameSubmitPhase::Shadows, "Vulkan::SubmitRecordedShadows")) return;
            if (trace && !recordBatch(batch.giProbeUpdate, frame.giProbeUpdateRecorded, "Vulkan::RecordGIProbeUpdate", [&](auto& command) {
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Ray Tracing", computeLane);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIProbeUpdate, [&]() { UpdateGIProbe(command); });
            })) return;
            if (m_StartupResources.features.ssgi && !recordBatch(batch.giData, frame.giDataRecorded, "Vulkan::RecordGIData", [&](auto& command) {
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                command.PipelineBarrier(GIStages(),
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {ready});
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "GI Data", computeLane);
                RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::GIData, [&]() { UpdateGIData(renderPassManager, command); });
            })) return;
            if (!recordBatch(batch.graphicsScreen, frame.graphicsScreenRecorded, "Vulkan::RecordGraphicsScreen", [&](auto& command) {
                recordAODenoise(command);
                VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "Graphics Screen Compute", graphicsLane);
                recordShadowPreview(command);
                recordScreenShadow(command);
                recordLocalMedia(command);
                if (earlyCloud) recordCloud(command);
            })) return;
            VANS_PROFILE_SCOPE("Vulkan::BeginCommandBuffer.GraphicsMain", Vans::ProfileCategory::CommandRecord);
            if (!begin(graphics, "graphics")) return;
        }

        // 两种提交方式共享不透明、介质、水面与透明合成路径。
        const bool isolated = IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot);
        VansPipelineBuild transparent;
        if (prewarm && !isolated && !m_PathTracer && !m_CurrentRenderSceneSnapshot.features.usesUnifiedTransparency &&
            IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::TransparentPostProcess))
            m_Scene->PrewarmTransparentShading(GetLogicDevice(),
                drawContext(renderPassManager->m_VansTransparentPass), transparent);
        for (auto& program : lighting) program.Publish();
        recordRawOpaque(graphics);
        RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::ForwardOpaquePreAtmosphere,
            "Forward Opaque Pre Atmosphere Pass", renderPassManager, renderPassManager->GetVansPreAtmosphereSurfacePass(),
            graphics, m_globalRenderStateData, [&]() {
                if (!isolated) m_Scene->DrawForwardOpaquePreAtmosphereNodes();
            }, static_cast<int>(GetFrameResourceSlot()));
        if (!earlyCloud) recordCloud(graphics);
        if (m_StartupResources.features.water)
        {
            recordWaterGBuffer(graphics);
            if (!isolated)
            {
                RecordFrameGpuStep(m_CurrentFramePlan, VansRenderPassNames::WaterSceneColorPyramidPrepare,
                    "Water SceneColor Pyramid Prepare", graphics.GetVKCommandBuffer(), [&]() {
                        m_SceneColorSnapshots.Record(VansSceneColorSnapshotStage::BeforeIndependentSurface,
                            renderPassManager->GetRawOpaqueSceneColor(waterFrameSlot),
                            renderPassManager->GetWaterBackgroundPyramid(), graphics);
                    });
                if (water && IsFramePassEnabled(m_CurrentFramePlan, VansRenderPassNames::WaterPreCompute))
                    water->RecordPreCompute(graphics, waterFrameSlot, GetSceneDepthPyramid());
            }
            RecordFrameGraphicsPass(m_CurrentFramePlan, VansRenderPassNames::WaterCompositePreAtmosphere,
                "Water Composite Pre Atmosphere Pass", renderPassManager, renderPassManager->GetVansPreAtmosphereSurfacePass(),
                graphics, m_globalRenderStateData, [&]() {
                    VANS_GPU_SCOPE(graphics.GetVKCommandBuffer(), "Water Composite Pre Atmosphere");
                    if (drawWaterSurfaces) water->RenderWaterComposite(graphics, m_globalRenderStateData, waterFrameSlot);
                }, static_cast<int>(GetFrameResourceSlot()));
        }
        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::SceneMediaBackgroundResolve,
            [&]() { RecordSceneMediaBackground(renderPassManager, graphics); });
        transparent.Publish();
        RecordPostDepthTransparency(renderPassManager, graphics);

		// 后续公共尾部仍会通过 Scene 的便捷绘制入口读取活动命令缓冲。
		// 帧上下文环启用时必须保持绑定当前 slot，不能回退到未开始录制的旧主缓冲。
		m_pActiveCommandBuffer = &CurrentGraphicsCommandBuffer();

        const bool rrBloom = m_CurrentRenderSceneSnapshot.features.pathRRBloom;
        const auto recordBloom = [&](VansVKCommandBuffer& command, VansVKImage& source)
        {
            const auto& post = m_CurrentRenderSceneSnapshot.postProcess;
            m_Bloom.Record(command, GetFrameResourceSlot(), source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet(), post.bloom, post.bloomShape);
            MarkGraphics(command.GetVKCommandBuffer(), "bloom.end");
        };

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::ExposureBloom, [&]()
		{
			VansVKCommandBuffer& postTransparentCommandBuffer = CurrentGraphicsCommandBuffer();
			VkMemoryBarrier sceneColorToPostProcess{};
			sceneColorToPostProcess.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			sceneColorToPostProcess.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			sceneColorToPostProcess.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			postTransparentCommandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				{ sceneColorToPostProcess });
			const auto& postProcess = m_CurrentRenderSceneSnapshot.postProcess;
			const auto frameSlot = GetFrameResourceSlot();
			const auto globalLayout = m_Scene->GetGlobalDescriptorSetLayout();
			const auto globalSet = m_Scene->GetGlobalDescriptorSet();
			auto& sceneColor = renderPassManager->GetColor();
            MarkGraphics(postTransparentCommandBuffer.GetVKCommandBuffer(),"exposure.begin");
			m_Exposure.Record(postTransparentCommandBuffer, frameSlot, sceneColor, globalLayout, globalSet,
				postProcess.enableAutoExposure, postProcess.prepared ? &postProcess.exposure : nullptr);
            MarkGraphics(postTransparentCommandBuffer.GetVKCommandBuffer(),"exposure.end");
            if (postProcess.enableBloom && !isolated && !rrBloom)
                recordBloom(postTransparentCommandBuffer, sceneColor);
			VkMemoryBarrier postProcessToUpscaler{};
			postProcessToUpscaler.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			postProcessToUpscaler.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			postProcessToUpscaler.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			postTransparentCommandBuffer.PipelineBarrier(
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				{ postProcessToUpscaler });
		});

        RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::TemporalUpscale, [&]()
        {
            auto& command = CurrentGraphicsCommandBuffer();
            RecordTemporalUpscale(command);
            if (!rrBloom) return;

            // Only consume this frame's successful RR output. A failed dispatch retains
            // the original scene-colour bloom, including when native copy was needed.
            const bool reconstructed = m_RecordedTemporalFrameNumber != 0 &&
                m_RecordedTemporalFrameNumber == CurrentFrameContext().frameNumber &&
                m_UpscalerManager.GetEffectiveConfig().backend == VansUpscalerBackend::DLSS &&
                m_PathTracer->GetReconstructionGuides().normalRoughness.GetImage() != VK_NULL_HANDLE;
            if (reconstructed)
            {
                VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, m_UpscalerOutputImage,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    m_UpscalerOutputImage.GetImageLayout(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            recordBloom(command, reconstructed ? m_UpscalerOutputImage : renderPassManager->GetColor());
            VkMemoryBarrier bloomReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            bloomReady.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            bloomReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                { bloomReady });
        });

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::DisplayPostProcess, [&]()
		{
			VANS_PROFILE_SCOPE("Vulkan::RecordDisplayPostProcess", Vans::ProfileCategory::CommandRecord);
			VansVKCommandBuffer& frameGraphicsCommandBuffer = CurrentGraphicsCommandBuffer();
			RecordDisplayPostProcess(frameGraphicsCommandBuffer);
            MarkGraphics(frameGraphicsCommandBuffer.GetVKCommandBuffer(),"display.end");
		});

		RecordFrameStep(m_CurrentFramePlan, VansRenderPassNames::RuntimeUI, [&]()
		{
			VANS_PROFILE_SCOPE("Vulkan::RecordRuntimeUI", Vans::ProfileCategory::CommandRecord);
			VkCommandBuffer cmd = CurrentGraphicsCommandBuffer().GetVKCommandBuffer();
			VANS_GPU_SCOPE(cmd, "Runtime UI");
			VansVKImage& finalDisplay = renderPassManager->GetFinalDisplayColor();
			if (m_PresentFinalDisplayToSwapchain && VansStreamlineRuntime::Get().HasFrameGenerationInputs())
				RecordHudlessColor(finalDisplay);
			if (m_UIFrames.empty())
			{
				// 无界面时只退役当前槽并满足最终输出的布局合同，无需开启 LOAD/STORE pass。
				m_UIRenderer.Prepare(m_VansVKLogicDevice, cmd, VK_NULL_HANDLE, GetFrameResourceSlot(), m_UIFrames);
				VansRenderGraphVulkanSyncRecorder::RecordImageTransition(
					CurrentGraphicsCommandBuffer(), finalDisplay,
					VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			}
			else
			{
				VANS_PROFILE_SCOPE("RuntimeUI::RenderDocuments", Vans::ProfileCategory::RuntimeUI);
				VANS_GPU_SCOPE(cmd, "ForestUI.Draw");
				if (!m_UIRenderer.Prepare(m_VansVKLogicDevice, cmd, GetSceneUIRenderPassHandle(),
					GetFrameResourceSlot(), m_UIFrames))
					throw std::runtime_error("ForestUI frame upload failed");
				BeginSceneUIRenderPass();
				m_UIRenderer.Draw(cmd);
				EndSceneUIRenderPass();
			}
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
        if (!submitted) m_SmokeShadows.DiscardFrame(GetFrameResourceSlot());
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
            if (m_Scene && m_CurrentRenderSceneSnapshot.sceneReady && m_CurrentRenderSceneSnapshot.sceneEpoch != 0 &&
                m_CurrentRenderSceneSnapshot.sceneEpoch == m_Scene->GetRenderSceneEpoch())
            {
                const auto selection = GetCurrentFrameResourceSelection();
                const auto& ssgi = m_SSGI;
                const auto& bias = m_GIReceiverVisibility.bias;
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
            m_Volumes.ResolveUploads(GetFrameResourceSlot(), uploadsSubmitted);
            m_Volumes.ResolveScreen(submitted);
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
        if (auto* vegetation = m_Scene ? m_Scene->GetVegetationCollection() : nullptr)
        {
            const bool vegetationSubmitted = submitted || (graphExecuted &&
                (CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::Vegetation).has_value() ||
                 CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame).has_value()));
            vegetation->ResolveRecordedTransfers(vegetationSubmitted);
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
			m_GIReceiverVisibility.state.ResolveRecordedFrame(submitted);
			m_GIReceiverVisibilityFrameRecorded = false;
		}
		if (m_Scene != nullptr)
			m_SSGI.history.ResolveRecordedFrame(submitted, graphExecuted);
        if (m_PathTracer)
        {
            const bool graphicsQueued = submitted || (graphExecuted &&
                CurrentFrameSubmitGraph().GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame).has_value());
            m_PathTracer->ResolveRecordedFrame(submitted, graphExecuted, graphicsQueued);
            const auto stats = m_PathTracer->Statistics();
            m_PathTracingSampleCounts.store((std::uint64_t(stats.accumulatedSamples) << 32) | stats.lastFrameSpp,
                std::memory_order_release);
        }
		m_AmbientSkyCache.ResolveRecordedFrame(submitted);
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
        m_UIRenderer.Submitted(submitted);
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
        if (m_DeviceLost) ReportDeviceFault("frameSubmit", &slot);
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
        uint32_t count = 0;
        for (const auto& entry : entries)
            if (auto fence = entry.buffer.m_CommandBufferFinishSubmitFence) fences[count++] = fence;
        const VkResult resetResult = VansGraphics::vkResetFences(m_VansVKLogicDevice, count,
			fences.data());
		if (resetResult != VK_SUCCESS)
		{
			m_DeviceLost = m_DeviceLost || resetResult == VK_ERROR_DEVICE_LOST;
			VANS_LOG_ERROR("[VansVKDevice] Failed to reset async frame fences.");
			return false;
		}
		for (const auto& entry : entries)
		{
            if (entry.buffer.m_CommandBufferFinishSubmitFence && !entry.buffer.ResetCommandBuffer(false))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to reset " << entry.resetName << " command buffer.");
				return false;
			}
		}
		return true;
	}

    void VansVKDevice::RetireGIConsumerWork(VansFrameContextRingSlot& slot)
    {
        if(slot.giConsumerWork.available && m_Scene)
            m_SSGI.ReadSamplingStats(slot.slotIndex,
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
			m_SkyRebuildRequestEpoch == epoch || !scene.GetSkyLighting().Radiance())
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
		auto& sky = m_Scene->GetSkyLighting();
		if (sky.HasPendingRebuild()) return;
		const bool force = m_SkyRebuildRequestEpoch == m_Scene->GetRenderSceneEpoch() &&
			m_SkyRebuildState == Vans::VansSkyLightingRebuildState::Queued;
		const auto settings = m_Scene->GetSkyLightingSettings();
		auto* atmosphere = m_Scene->GetAtmosphereSystem();
		auto* clouds = m_Scene->GetVolumetricCloudSystem();
		if (!sky.Radiance() || !atmosphere) return;
		if (settings.enabled && !atmosphere->HasCommittedSkyCaptureInputs(m_Scene->GetEnvironmentSettingsGeneration())) return;
		auto& frameGraph = CurrentFrameSubmitGraph();
		auto inputsReady = frameGraph.GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::AsyncAtmosphere);
		if (!inputsReady) inputsReady = frameGraph.GetSubmittedTimelinePoint(VansFrameSubmitNodeNames::GraphicsFrame);
		const auto result = sky.BeginRebuild(*this, *atmosphere, clouds, settings, m_FrameQueueTimelines,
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
		auto& sky = m_Scene->GetSkyLighting();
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
		m_SSGI.history.Invalidate();
		m_Hair.RefreshLightingAtIdle(m_Scene->GetSkyLighting().DiffuseIrradiance(), rayTracingContext, m_AmbientSkyCache);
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
        const auto* vegetationCollection = m_Scene ? m_Scene->GetVegetationCollection() : nullptr;
        const auto vegetationResources = vegetationCollection
            ? vegetationCollection->CollectFrameResources(GetFrameResourceSlot())
            : VansVegetationCollection::FrameResources{};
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
						{ CurrentFrameContext().imageAcquiredSemaphore, m_StartupResources.dlssFrameGeneration ?
							VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : SwapchainAcquireStages(m_PresentFinalDisplayToSwapchain) }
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
						"MotionVector", "TreeLocalVisibility", "Depth"
					};
					const std::array<VkImage, std::size(names)> images = {
						renderPasses->GetNormal(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer0(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer1(gbufferTargetSlot).GetImage(),
						renderPasses->GetGbuffer2(gbufferTargetSlot).GetImage(),
						renderPasses->GetMotionVector(gbufferTargetSlot).GetImage(),
                        renderPasses->GetTreeLocalVisibility(gbufferTargetSlot).GetImage(),
						renderPasses->GetDepth(gbufferTargetSlot).GetImage()
					};
					for (std::size_t index = 0; index < images.size(); ++index)
						if (images[index]) graphics.resources.push_back({ names[index], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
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
                    if (m_PathTracer)
                    {
                        // The PT plan uses one graphics queue. Its shared buffers
                        // and history outlive both frame slots and idle drains.
                        graphics.waitForPreviousQueueSubmission = m_FrameQueueTimelines.IsReady();
                        m_PathTracer->AppendFrameResources(graphics, GetFrameResourceSlot());
                    }
                    AppendOpaqueTemporalResources(graphics, true, true);
					if (m_UpscalerOutputImage.GetImage()) graphics.resources.push_back({ "UpscalerOutput",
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
                        if (m_StartupResources.features.ssgi) graphics.resources.push_back({ "DiffuseExitantRadianceHistory", VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            true, true, false, false, VansPhysicalResourceIdentity::ForImage(renderPasses->GetDiffuseExitantRadianceHistory().GetImage()) });
				if (auto* rain = m_Scene->GetRainRenderSystem())
				    if (auto* ripple = rain->GetSurfaceRippleImage())
				        AppendPhysicalImage(graphics, "SurfaceWeatherRippleNormal", ripple->GetImage(),
				            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, true);
						graphics.resources.push_back({ "MaterialTiles", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false,
                            VansPhysicalResourceIdentity::ForBuffer(renderPasses->MaterialTiles(GetCurrentGBufferTargetSlot()).GetNativeBuffer()) });
                        if (m_StartupResources.features.ssgi && !m_GIReceiverVisibility.enabled)
                            graphics.resources.push_back({ "GIReceiverVisibilityCurrent",
								VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT,
								VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false,
								VansPhysicalResourceIdentity::ForBuffer(
									m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer()) });
						for (const auto& [name, image] : {
							std::pair{ "HZB", GetSceneDepthPyramid() },
							std::pair{ "OcclusionHZB", GetOcclusionDepthPyramid() },
							std::pair{ "CascadeShadowMinMax", GetCascadeShadowMinMax() },
							std::pair{ "ScreenSpaceShadow", GetScreenSpaceShadowResult() } })
						{
							if (image)
								graphics.resources.push_back({ name, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
									VK_IMAGE_LAYOUT_GENERAL, true, true, false, false,
									VansPhysicalResourceIdentity::ForImage(image->GetImage()) });
						}
						const auto ambientSkyImages = m_AmbientSkyCache.GetImages();
						for (std::size_t axis = 0; axis < ambientSkyImages.size(); ++axis)
						{
							if (auto* image = ambientSkyImages[axis])
								graphics.resources.push_back({ AmbientSkyCacheResourceNames[axis], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
									VK_IMAGE_LAYOUT_GENERAL, true, true, false, false,
									VansPhysicalResourceIdentity::ForImage(image->GetImage()) });
						}
						const auto gtao = m_GTAO.GetImages();
						for (const auto& [name, image] : {
							std::pair{ "GTAODepth", gtao.depth }, std::pair{ "GTAOEdges", gtao.edges },
							std::pair{ "GTAORaw", gtao.raw }, std::pair{ "GTAO", gtao.result } })
						{
							if (image)
								graphics.resources.push_back({ name, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
									VK_IMAGE_LAYOUT_GENERAL, true, true, false, false,
									VansPhysicalResourceIdentity::ForImage(image->GetImage()) });
						}
                    graphics.resources.push_back({"WorldShadowDepth",VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                        static_cast<VkAccessFlags>(VK_ACCESS_SHADER_READ_BIT|(m_WorldShadowWritten?VK_ACCESS_MEMORY_WRITE_BIT:0)),
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_WorldShadowWritten,true,false,
                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())});
						if (auto* preview = m_PunctualShadowPreview.Output())
							AppendPhysicalImage(graphics, "PunctualShadowDebugPreview",
								preview->GetImage(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
								VK_ACCESS_SHADER_READ_BIT |
									(CurrentFrameContext().punctualShadowDebugPreviewWritten
										? VK_ACCESS_SHADER_WRITE_BIT : 0u),
								CurrentFrameContext().punctualShadowDebugPreviewWritten);
						if (m_StartupResources.features.ssgi) AppendSSGIFrameResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
						AppendSSRResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
						AppendTileLightBuffers(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true);
                        if (m_StartupResources.features.vegetation) vegetationResources.AppendTo(graphics, VansVegetationCollection::FrameAccess::SimulationAndDraw);
						AppendNearMediaWrites(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
						AppendCloudViewResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
						AppendGIReceiverBuffers(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
							VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, false);
                            AppendGIReceiverBiasBuffer(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, true);
						AppendWaterResources(graphics);
						m_SceneColorSnapshots.AppendViewBackgroundUse(graphics);
                        rayTracingContext.AppendFrameResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VansGIFrameAccess::Combined);
                        if (kRenderDiagnostics) m_Hair.AppendDebugWrite(graphics, CurrentFrameContext().hairDebugPreviewWritten);
                    }
                    AppendPostProcessWrites(graphics, true, true);
                    AppendFSRMaskWrites(graphics);
                    AppendOverlaySampledImages(graphics);
                }
                AppendVideoResources(graphics, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, true, true);
                m_Scene->AppendClothUploadResources(graphics);
                m_Scene->AppendClothDrawResources(graphics);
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
                auto interaction = m_Scene->TerrainInteractionReadResources();
                if (m_PathTracer) for (auto& read : interaction) read.stages |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
                graph.AddQueueReadResources(VansQueueRole::Graphics,interaction);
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
            const auto& frame = CurrentFrameContext();
            const bool trace = m_CurrentRenderSceneSnapshot.features.usesRayTracingGI;
            if (!frame.frameSubmitSucceeded || (m_StartupResources.features.vegetation && !frame.vegetationRecorded) || !frame.earlyAuxRecorded ||
                !frame.asyncAtmosphereRecorded || !frame.gbufferRecorded || !frame.gbufferMaterialRecorded ||
                (m_StartupResources.features.ssr && !frame.graphicsSSRRecorded) || (trace && !frame.giTraceRecorded) ||
                (!geometry && !frame.shadowMapsRecorded) ||
                (!geometry && !shadows && (!frame.graphicsScreenRecorded || (m_StartupResources.features.ssgi && !frame.giDataRecorded) ||
                    (trace && !frame.giProbeUpdateRecorded))))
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
				const auto appendShadows = [&](VansFrameSubmitNode& node, VkPipelineStageFlags stages, bool write = false)
				{
				    const VkAccessFlags access = write ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
				    if (!write) node.resources.push_back({"CascadeShadowMap", stages, access,
				        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false, cascadeShadowImage});
				    for (uint32_t i = 0; i < VANS_PUNCTUAL_SHADOW_ATLAS_COUNT; ++i)
				        if (auto image = renderPasses->GetPunctualShadowAtlasImage(i))
				            node.resources.push_back({i ? "PunctualShadowAtlas1" : "PunctualShadowAtlas0", stages, access,
				                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, write, true, false, VansPhysicalResourceIdentity::ForImage(image)});
				};
				auto* clouds = m_Scene->GetVolumetricCloudSystem();
				const auto cloudShadow = clouds ? clouds->GetShadowImage() : VK_NULL_HANDLE;
				const auto atmosphereImages = m_Scene->GetAtmosphereSystem()
					? m_Scene->GetAtmosphereSystem()->GetResourceImages()
					: VansAtmosphereSystem::ResourceImages{};
				constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
				constexpr auto fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
				const auto appendAtmosphere = [&](VansFrameSubmitNode& node, bool write, bool aerial, bool staticWrite = false)
				{
				    const auto stages = !write && aerial ? compute | fragment : compute;
				    const auto access = write ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
				    const auto lut = staticWrite ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
				    AppendPhysicalImage(node, "AtmosphereTransmittance", atmosphereImages.transmittance, stages, lut, staticWrite);
				    AppendPhysicalImage(node, "AtmosphereMultiScattering", atmosphereImages.multiScattering, compute, lut, staticWrite);
				    AppendPhysicalImage(node, "AtmosphereSkyView", atmosphereImages.skyView, stages, access, write);
				    AppendPhysicalImage(node, "CloudShadow", cloudShadow, stages, access, write);
				    if (!aerial) return;
				    AppendPhysicalImage(node, "AtmosphereAerialScattering", atmosphereImages.aerialScattering, stages, access, write);
				    AppendPhysicalImage(node, "AtmosphereAerialClearScattering", atmosphereImages.aerialClearScattering, compute, access, write);
				    AppendPhysicalImage(node, "AtmosphereAerialOpticalDepth", atmosphereImages.aerialOpticalDepth, stages, access, write);
				};
				auto* rain = m_Scene->GetRainRenderSystem();
				auto* ripple = rain ? rain->GetSurfaceRippleImage() : nullptr;
				const auto surfaceRipple = ripple ? ripple->GetImage() : VK_NULL_HANDLE;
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
				const auto tiles = VansPhysicalResourceIdentity::ForBuffer(renderPasses->MaterialTiles(GetCurrentGBufferTargetSlot()).GetNativeBuffer());
				const auto receiverCurrentBuffer = VansPhysicalResourceIdentity::ForBuffer(
					m_GIReceiverVisibility.WriteBuffer().GetNativeBuffer());
				const auto diffuseExitantRadianceHistoryImage = VansPhysicalResourceIdentity::ForImage(
					renderPasses->GetDiffuseExitantRadianceHistory().GetImage());
				const auto hzbImage = VansPhysicalResourceIdentity::ForImage(GetSceneDepthPyramid()->GetImage());
				auto* occlusion = GetOcclusionDepthPyramid();
				const auto occlusionHZBImage = VansPhysicalResourceIdentity::ForImage(occlusion ? occlusion->GetImage() : VK_NULL_HANDLE);
				const auto gtao = m_GTAO.GetImages();
				const auto gtaoDepthImage = VansPhysicalResourceIdentity::ForImage(gtao.depth->GetImage());
				const auto gtaoEdgesImage = VansPhysicalResourceIdentity::ForImage(gtao.edges->GetImage());
				const auto gtaoRawImage = VansPhysicalResourceIdentity::ForImage(gtao.raw->GetImage());
				const auto gtaoResultImage = VansPhysicalResourceIdentity::ForImage(gtao.result->GetImage());
				const auto cascadeShadowMinMaxImage = VansPhysicalResourceIdentity::ForImage(GetCascadeShadowMinMax()->GetImage());
				const auto screenSpaceShadowImage = VansPhysicalResourceIdentity::ForImage(GetScreenSpaceShadowResult()->GetImage());
				const auto ambientSkyImages = m_AmbientSkyCache.GetImages();
				std::array<VansPhysicalResourceIdentity, 3> ambientSkyImageIdentities;
				for (std::size_t axis = 0; axis < ambientSkyImages.size(); ++axis)
					ambientSkyImageIdentities[axis] = VansPhysicalResourceIdentity::ForImage(
						ambientSkyImages[axis] ? ambientSkyImages[axis]->GetImage() : VK_NULL_HANDLE);
				const auto appendGBufferImages = [&gbufferImages](VansFrameSubmitNode& node,
					VkPipelineStageFlags stages, VkAccessFlags access, bool write)
				{
					constexpr const char* names[] = {
						"GBufferNormal", "GBuffer0", "GBuffer1", "GBuffer2", "TreeLocalVisibility"
					};
					for (std::size_t index = 0; index < gbufferImages.size(); ++index)
					{
						if (!gbufferImages[index].IsValid()) continue;
						node.resources.push_back({ names[index], stages, access,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, write,
							false, false, gbufferImages[index] });
					}
				};

            const auto appendVegetationDraw = [&](VansFrameSubmitNode& node) {
                if (!m_StartupResources.features.vegetation) return;
                constexpr auto stages = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
                node.waits.push_back({ VansSyncPoint::VegetationReady, stages });
                node.resources.push_back({ "VegetationDrawData", stages,
                    VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false });
                vegetationResources.AppendTo(node, VansVegetationCollection::FrameAccess::Draw);
            };
            if (graph.IsEmpty())
            {
				if (m_StartupResources.features.vegetation)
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
					vegetationResources.AppendTo(vegetation, VansVegetationCollection::FrameAccess::Simulation);
					vegetation.fence = CurrentFrameContext().vegetationFence;
					graph.AddNode(std::move(vegetation));
				}
				VansFrameSubmitNode earlyAux;
				earlyAux.name = VansFrameSubmitNodeNames::EarlyAux;
				earlyAux.queue = VansQueueRole::Compute;
				earlyAux.commandBuffers = { CurrentAsyncFrameCommands().earlyAux.GetVKCommandBuffer() };
				earlyAux.resources = {
					{ "MainCameraCullObjects", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "MainCameraVisibility", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, true },

					{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, true, false, false }
				};
				if (occlusion) earlyAux.resources.push_back({"OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, occlusionHZBImage});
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

            if (!graph.ContainsNode(VansFrameSubmitNodeNames::GBuffer))
            {
				VansFrameSubmitNode gbuffer;
				gbuffer.name = VansFrameSubmitNodeNames::GBuffer;
				gbuffer.queue = VansQueueRole::Graphics;
				gbuffer.commandBuffers = { CurrentAsyncFrameCommands().gbuffer.GetVKCommandBuffer() };
				gbuffer.signals = { VansSyncPoint::DepthReady };
				gbuffer.resources = {
					{ "MotionVector", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false, motionVectorImage },
					{ "Depth", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, false, false, depthImage },
				};
				AppendPhysicalImage(gbuffer, "SurfaceWeatherRippleNormal", surfaceRipple, compute | fragment, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true);
                appendVegetationDraw(gbuffer);
                if (const auto* crowd = m_Scene->GetCrowdDrawBatch(); crowd && crowd->AppendFrameResources(gbuffer, true))
                {
                    if (occlusion) gbuffer.resources.push_back({"OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
                        occlusionHZBImage});
                }
				appendGBufferImages(gbuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
                AppendOpaqueTemporalResources(gbuffer,true,false);
				gbuffer.fence = CurrentFrameContext().gbufferFence;
				AppendVideoResources(gbuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, true, true);
                m_Scene->AppendClothUploadResources(gbuffer);
                m_Scene->AppendClothDrawResources(gbuffer);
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

                const auto submitTrace = [&] {
                    VansFrameSubmitNode traceVideoInputs;
                    AppendVideoResources(traceVideoInputs,
                        GIStages(), true, false);
                    auto giTrace = VansGIFrameSubmission::BuildTrace(
                        CurrentAsyncFrameCommands().giTrace.GetVKCommandBuffer(), CurrentFrameContext().giTraceFence,
                        std::move(traceVideoInputs.resources), GIStages());
                    rayTracingContext.AppendFrameResources(giTrace,
                        GIStages() |
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VansGIFrameAccess::Trace);
                    if (m_AmbientSkyCache.HasRecordedFrame())
                    {
                        rayTracingContext.GetGIWorld()->AppendFrameResources(giTrace, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VansGIWorldFrameAccess::Sample);
                        for (std::size_t axis = 0; axis < ambientSkyImageIdentities.size(); ++axis)
                        {
                            giTrace.resources.push_back({ AmbientSkyCacheResourceNames[axis], VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                                VK_IMAGE_LAYOUT_GENERAL, true, true, true, false,
                                ambientSkyImageIdentities[axis] });
                        }
                    }
                    if (m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI)
                    {
                        const auto receiverStages = GIStages();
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
                                VansPhysicalResourceIdentity::ForImage(m_SSGI.GetImage(VansVKSSGI::Image::ProbeCacheSurface)->GetImage())});
                            const uint32_t write=m_SSGI.history.WriteIndex();
                            giTrace.resources.push_back({write?"SSGISurfaceHistoryB":"SSGISurfaceHistoryA",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,true,true,true,false,
                                VansPhysicalResourceIdentity::ForImage(m_SSGI.GetImage(VansVKSSGI::SurfaceHistoryImage(write))->GetImage())});
                        }
                        AppendGIReceiverBiasBuffer(giTrace,receiverStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,true);
                    }
                    graph.AddNode(std::move(giTrace));
                };
                const bool fixedWorldGI = m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI;
                if (trace && !fixedWorldGI) submitTrace();
				VansFrameSubmitNode gbufferMaterial;
				gbufferMaterial.name = VansFrameSubmitNodeNames::GBufferMaterial;
				gbufferMaterial.queue = VansQueueRole::Graphics;
				gbufferMaterial.commandBuffers = { CurrentAsyncFrameCommands().gbufferMaterial.GetVKCommandBuffer() };
				gbufferMaterial.signals = { VansSyncPoint::GBufferMaterialReady };
                gbufferMaterial.waits = {{VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT}};
				gbufferMaterial.resources = {
					{ "MotionVector", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
						VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, false, false, motionVectorImage },
					{ "Depth", VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, false, false, depthImage },
				};
				AppendPhysicalImage(gbufferMaterial, "SurfaceWeatherRippleNormal", surfaceRipple, fragment, VK_ACCESS_SHADER_READ_BIT, false);
				appendGBufferImages(gbufferMaterial, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true);
                for (auto& resource : gbufferMaterial.resources)
                    if (resource.name == "GBuffer2")
                    {
                        resource.stages |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
                        resource.access |= VK_ACCESS_SHADER_READ_BIT;
                    }
                gbufferMaterial.resources.push_back({"HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, hzbImage});
                if (occlusion) gbufferMaterial.resources.push_back({"OcclusionHZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, occlusionHZBImage});
				gbufferMaterial.fence = CurrentFrameContext().gbufferMaterialFence;
				AppendVideoResources(gbufferMaterial, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, false, false);
                m_Scene->AppendClothDrawResources(gbufferMaterial);
                graph.AddNode(std::move(gbufferMaterial));


                // 固定世界 trace 与 HZB 只读同帧 GBuffer；先发布 HZB，让 SSR 可与 probe trace 重叠。
                if (trace && fixedWorldGI) submitTrace();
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
				shadowMaps.signals = { VansSyncPoint::ShadowMapsReady };
				shadowMaps.resources = {
					{ "CascadeShadowMap", VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true, true, false, cascadeShadowImage },
				};
				appendShadows(shadowMaps, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, true);
                shadowMaps.resources.push_back({"WorldShadowDepth",VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    static_cast<VkAccessFlags>(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|(m_WorldShadowWritten?(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT):0)),
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_WorldShadowWritten,true,false,
                    VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())});
                appendVegetationDraw(shadowMaps);
                if (const auto* crowd = m_Scene->GetCrowdDrawBatch())
                    crowd->AppendFrameResources(shadowMaps, false);
				shadowMaps.fence = CurrentFrameContext().shadowMapsFence;
                if (m_CascadeShadowReuseRead)
                    shadowMaps.resources.push_back({"CascadeStaticDepthCache",
                        VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                        static_cast<VkAccessFlags>(VK_ACCESS_TRANSFER_READ_BIT|(m_CascadeShadowReuseWritten?VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT:0)),
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,m_CascadeShadowReuseWritten,true,false,
                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetCascadeShadowReuseImage())});
				AppendVideoResources(shadowMaps, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, false, false);
                m_Scene->AppendClothDrawResources(shadowMaps);
                graph.AddNode(std::move(shadowMaps));
				if (frame.graphicsSSRRecorded)
				{
					VansFrameSubmitNode graphicsSSR;
					graphicsSSR.name = VansFrameSubmitNodeNames::GraphicsSSR;
					graphicsSSR.queue = VansQueueRole::Graphics;
					graphicsSSR.commandBuffers = { CurrentAsyncFrameCommands().graphicsSSR.GetVKCommandBuffer() };
					graphicsSSR.signals = { VansSyncPoint::SSRReady };
					graphicsSSR.waits = {{ VansSyncPoint::GBufferMaterialReady, compute }};
					graphicsSSR.resources = {
						{ "HZB", compute, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
						{ "MotionVector", compute, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, false, false, motionVectorImage },
						// Read the previous frame before GraphicsMain overwrites this physical image.
						{ "SceneColor", compute, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false,
							VansPhysicalResourceIdentity::ForImage(renderPasses->GetColor().GetImage()) }
					};
					appendGBufferImages(graphicsSSR, compute, VK_ACCESS_SHADER_READ_BIT, false);
					AppendSSRResources(graphicsSSR, compute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
					graphicsSSR.fence = CurrentFrameContext().graphicsSSRFence;
					graph.AddNode(std::move(graphicsSSR));
				}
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
					const auto capture = m_Scene->GetSkyLighting().RebuildCompletion();
					if (capture) asyncAtmosphere.externalWaits.push_back({capture.semaphore,
						VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, capture.value, true});
				}
				appendAtmosphere(asyncAtmosphere, true, true, staticLutsWritten);
                asyncAtmosphere.waits = {{VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT}};
                appendGBufferImages(asyncAtmosphere, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_READ_BIT, false);
                asyncAtmosphere.resources.insert(asyncAtmosphere.resources.end(), {
					{ "GTAODepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoDepthImage },
					{ "GTAOEdges", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoEdgesImage },
					{ "GTAORaw", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoRawImage }
                });
				asyncAtmosphere.signals = { VansSyncPoint::AtmosphereReady };
				asyncAtmosphere.fence = CurrentFrameContext().asyncAtmosphereFence;
				graph.AddNode(std::move(asyncAtmosphere));

            }
                if (trace)
                {
                    auto giProbeUpdate = VansGIFrameSubmission::BuildUpdate(
                        CurrentAsyncFrameCommands().giProbeUpdate.GetVKCommandBuffer(), CurrentFrameContext().giProbeUpdateFence);
                    giProbeUpdate.resources = {
                        { "RayTracingGI", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
				};
				appendShadows(giProbeUpdate, compute);
					rayTracingContext.AppendFrameResources(giProbeUpdate,
					    GIStages() | VK_PIPELINE_STAGE_TRANSFER_BIT, VansGIFrameAccess::ProbeUpdate);
					AppendVideoResources(giProbeUpdate, compute, false, true);
                    if (!frame.giDataRecorded) giProbeUpdate.signals.push_back(VansSyncPoint::GIDataReady);
					graph.AddNode(std::move(giProbeUpdate));
                }
				if (frame.giDataRecorded)
				{
					VansFrameSubmitNode giData;
					giData.name = VansFrameSubmitNodeNames::GIData;
					giData.queue = VansQueueRole::Compute;
					giData.commandBuffers = { CurrentAsyncFrameCommands().giData.GetVKCommandBuffer() };
					giData.waits = {{ VansSyncPoint::ShadowMapsReady, compute }};
					giData.resources = {
						{ "HZB", compute, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
						{ "PreConvolvedDiffuseEnvironment", compute, VK_ACCESS_SHADER_READ_BIT,
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
						{ "DiffuseExitantRadianceHistory", compute, VK_ACCESS_SHADER_READ_BIT,
						    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false, diffuseExitantRadianceHistoryImage },
						{ "GIData", GIStages(), VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
					};
					appendShadows(giData, compute);
					if (trace) giData.resources.push_back({ "RayTracingGI", GIStages(), VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false });
					appendGBufferImages(giData, compute, VK_ACCESS_SHADER_READ_BIT, false);
					AppendSSGIFrameResources(giData, compute);
					const auto receiverStages = GIStages() | VK_PIPELINE_STAGE_TRANSFER_BIT;
					rayTracingContext.AppendFrameResources(giData, receiverStages, VansGIFrameAccess::Receiver);
					AppendGIReceiverBuffers(giData, receiverStages, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
					    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, !m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI);
					if (m_CurrentRenderSceneSnapshot.features.usesFixedWorldGI) AppendGIReceiverBiasBuffer(giData, compute, VK_ACCESS_SHADER_READ_BIT, false);
					giData.signals = { VansSyncPoint::GIDataReady };
					giData.fence = CurrentFrameContext().giDataFence;
					AppendVideoResources(giData, compute, false, true);
					graph.AddNode(std::move(giData));
				}

				const bool earlyCloud = CanRecordCloudBeforeOpaque(m_CurrentFramePlan);
				VansFrameSubmitNode graphicsScreen;
				graphicsScreen.name = VansFrameSubmitNodeNames::GraphicsScreen;
				graphicsScreen.queue = VansQueueRole::Graphics;
				graphicsScreen.commandBuffers = { CurrentAsyncFrameCommands().graphicsScreen.GetVKCommandBuffer() };
				graphicsScreen.waits = {
					{ VansSyncPoint::GBufferMaterialReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::ShadowMapsReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::TileLightReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT },
					{ VansSyncPoint::AtmosphereReady, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT }
				};
				graphicsScreen.signals = { VansSyncPoint::ScreenLightingReady };
				graphicsScreen.resources = {
					{ "Depth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, false, false, depthImage },
					{ "HZB", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, hzbImage },
					{ "TileLightLists", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false },
					{ "CascadeShadowMinMax", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false, cascadeShadowMinMaxImage },
                    {"WorldShadowDepth",VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,true,false,true,false,
                        VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage())},
					{ "MaterialTiles", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, false, true, true, false, tiles },
                    { "ScreenSpaceShadow", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false, screenSpaceShadowImage },
					{ "ScreenLightingData", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, false, false },
					{ "PreConvolvedDiffuseEnvironment", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "LocalMediaInjection", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false },
					{ "LocalMediaScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false },
					{ "LocalMediaOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, true, true, false }
				};
				appendShadows(graphicsScreen, compute);
				appendAtmosphere(graphicsScreen, false, false);
				if (kRenderDiagnostics && CurrentFrameContext().punctualShadowDebugPreviewWritten)
				{
					if (auto* preview = m_PunctualShadowPreview.Output())
						AppendPhysicalImage(graphicsScreen, "PunctualShadowDebugPreview",
							preview->GetImage(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
							VK_ACCESS_SHADER_WRITE_BIT, true);
				}
				AppendTileLightBuffers(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
				AppendNearMediaWrites(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
				if (earlyCloud)
					AppendCloudViewResources(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_WRITE_BIT);
				appendGBufferImages(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
                graphicsScreen.resources.insert(graphicsScreen.resources.end(), {
                    { "GTAOEdges", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, gtaoEdgesImage },
                    { "GTAORaw", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, gtaoRawImage },
                    { "GTAO", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, true, true, true, false, gtaoResultImage }
                });
				graphicsScreen.fence = CurrentFrameContext().graphicsScreenFence;
				AppendVideoResources(graphicsScreen, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, true);
                graph.AddNode(std::move(graphicsScreen));

				VansFrameSubmitNode graphicsMain;
				graphicsMain.name = VansFrameSubmitNodeNames::GraphicsMain;
				graphicsMain.queue = VansQueueRole::Graphics;
				graphicsMain.commandBuffers = { CurrentGraphicsCommandBuffer().GetVKCommandBuffer() };
				graphicsMain.waits = {{ VansSyncPoint::ScreenLightingReady, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | compute | fragment }};
				if (trace || frame.giDataRecorded)
				    graphicsMain.waits.push_back({VansSyncPoint::GIDataReady, compute | fragment | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT});
				if (frame.graphicsSSRRecorded)
				    graphicsMain.waits.push_back({VansSyncPoint::SSRReady, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT});
				if (HasWindowPresentation())
				{
					graphicsMain.externalWaits = {
						{ CurrentFrameContext().imageAcquiredSemaphore, m_StartupResources.dlssFrameGeneration ?
							VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : SwapchainAcquireStages(m_PresentFinalDisplayToSwapchain) }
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
					{ "WorldShadowDepth", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, false, true, false,
						VansPhysicalResourceIdentity::ForImage(renderPasses->GetWorldShadowImage().GetImage()) },
					{ "TileLightLists", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, false, false },
					{ "PreConvolvedDiffuseEnvironment", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "PreConvolvedSpecularEnvironment", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, false, true, false },
					{ "SkySHCoefficients", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false },
					{ "LocalMediaInjection", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "LocalMediaScattering", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ "LocalMediaOpticalDepth", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false },
					{ AmbientSkyCacheResourceNames[0], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						ambientSkyImageIdentities[0] },
					{ AmbientSkyCacheResourceNames[1], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						ambientSkyImageIdentities[1] },
					{ AmbientSkyCacheResourceNames[2], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false,
						ambientSkyImageIdentities[2] },
					{ "GTAO", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, true, false, gtaoResultImage },
					{ "ScreenLightingData", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, false, false },
					{ "MaterialTiles", VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false, tiles },
                    { "ScreenSpaceShadow", VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_IMAGE_LAYOUT_GENERAL, true, false, false, false, screenSpaceShadowImage },
					{ "SceneColor", VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
						VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
							(m_TransparencyFrameRecorded ? VK_ACCESS_SHADER_READ_BIT : 0u),
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false,
						VansPhysicalResourceIdentity::ForImage(renderPasses->GetColor().GetImage()) }
				};
				appendShadows(graphicsMain, fragment);
				appendAtmosphere(graphicsMain, false, true);
				AppendPhysicalImage(graphicsMain, "SurfaceWeatherRippleNormal", surfaceRipple, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | fragment, VK_ACCESS_SHADER_READ_BIT, false);
                const VkPipelineStageFlags giSampleStages = fragment |
                    (m_CurrentRenderSceneSnapshot.features.usesParticleGI ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0u);
                if (trace) graphicsMain.resources.push_back({ "RayTracingGI", giSampleStages, VK_ACCESS_SHADER_READ_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, true, false, true, false });
				appendGBufferImages(graphicsMain, fragment, VK_ACCESS_SHADER_READ_BIT, false);
				if (frame.giDataRecorded)
				{
				    graphicsMain.resources.push_back({"GIData", fragment, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, true, false, true, false});
				    graphicsMain.resources.push_back({"DiffuseExitantRadianceHistory", VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, true, true, false, diffuseExitantRadianceHistoryImage});
				    AppendPhysicalImage(graphicsMain, "SSGIFilterResult", m_SSGI.RecordedLightingImage()->GetImage(), fragment, VK_ACCESS_SHADER_READ_BIT, false);
				    graphicsMain.resources.push_back({"GIReceiverVisibilityCurrent", fragment, VK_ACCESS_SHADER_READ_BIT,
				        VK_IMAGE_LAYOUT_UNDEFINED, false, false, true, false, receiverCurrentBuffer});
				}
				if (auto* reflection = GetSSRHistory())
				    AppendPhysicalImage(graphicsMain, "SSRHistory", reflection->GetImage(), fragment, VK_ACCESS_SHADER_READ_BIT, false);
				AppendTileLightBuffers(graphicsMain, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
				AppendNearMediaReads(graphicsMain,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT);
				AppendCloudViewResources(graphicsMain,
					VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, cloudAccess);
			AppendWaterResources(graphicsMain);
            m_SceneColorSnapshots.AppendViewBackgroundUse(graphicsMain);
            AppendTransparencyFrameResources(graphicsMain);
            AppendOpaqueTemporalResources(graphicsMain, false, true);
            AppendPostProcessWrites(graphicsMain, true, true);
            if (kRenderDiagnostics) m_Hair.AppendDebugWrite(graphicsMain, CurrentFrameContext().hairDebugPreviewWritten);
			AppendFSRMaskWrites(graphicsMain);
			AppendOverlaySampledImages(graphicsMain);
			if (auto* preview = m_PunctualShadowPreview.Output())
				AppendPhysicalImage(graphicsMain, "PunctualShadowDebugPreview",
					preview->GetImage(), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT, false);
			rayTracingContext.AppendFrameResources(graphicsMain, giSampleStages, VansGIFrameAccess::Sample);
			if (m_UpscalerOutputImage.GetImage()) graphicsMain.resources.push_back({ "UpscalerOutput",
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
                m_Scene->AppendClothDrawResources(graphicsMain);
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
                const auto* value = VansGraphics::RenderDiagnosticOption("FORESTENGINE_FRAME_WAIT_AUDIT_FRAME");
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
			const bool preserveDepthAndMotion = VansStreamlineRuntime::Get().HasFrameGenerationInputs() &&
				!UsesTemporalSurfaceOutputs();
			VansRenderPassManager::GetInstance()->RecordFrameBufferImageLayoutReset(
				CurrentGraphicsCommandBuffer(), GetCurrentGBufferTargetSlot(), preserveDepthAndMotion);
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
			if (m_ActiveFrameContextSlot && m_SwapChainImageIndex < m_SwapchainImageInFlightFences.size())
				m_SwapchainImageInFlightFences[m_SwapChainImageIndex] = CurrentFrameContext().graphicsFence;

			{
				VANS_PROFILE_SCOPE("Vulkan::PresentImage", Vans::ProfileCategory::VulkanSubmit);
				auto& streamline = VansStreamlineRuntime::Get();
				streamline.BeginPresent();
				const VkResult presentResult = m_VansVKSurface.PresentImage(
					m_VansVKGraphicsQueue,
					{ CurrentFrameContext().renderFinishedSemaphore },
					m_SwapChainImageIndex);
				streamline.EndPresent(presentResult);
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
				else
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
		m_UIRenderer.ShutdownAtIdle();
		m_UIFrames.clear();
		DestroyParallelCommandRecording();
		m_Hair.ShutdownAtIdle();
		m_SkyMotionVectorShader = nullptr;
		m_TransmissionGlass.ReleaseAtIdle();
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
		TrimFrameInputsAtIdle(0);

		for (VkSemaphore& semaphore : m_SwapchainImageRenderFinishedSemaphores)
			DestroyVKSemaphore(semaphore);
		m_SwapchainImageRenderFinishedSemaphores.clear();
		DestroyFrameContextRingResources();
	}

    void VansVKDevice::RecordCascadeShadowLayer(VansRenderPassManager* passes,VansVKCommandBuffer& command,int cascade)
    {
        VANS_PROFILE_SCOPE("RenderRecord::CascadeShadow",Vans::ProfileCategory::CommandRecord);
        auto& submission=m_CascadeShadowReuseSubmission;
        auto& key=m_CascadeShadowContent;
        const bool keyReady=m_Scene->PrepareCascadeShadowContent(cascade,m_CurrentCascadeShadowDrawPlan.cascades[cascade],key);
        // 已有缓存先判定内容；命中时静态源不会进入实例构造、排序或上传。
        const bool staged=keyReady && passes->GetCascadeShadowReuseImage()!=VK_NULL_HANDLE && !m_CascadeShadowReuseNeedsDiscard;
        bool rebuilt=false;
        if(staged)
        {
            key.imageGeneration=passes->GetCascadeShadowReuseGeneration();
            rebuilt=m_CascadeShadowReuse.Stage(cascade,key,GetFrameRecordingSerial());
        }
        m_Scene->BuildCascadeShadowSubmission(cascade,m_CurrentCascadeShadowDrawPlan,staged && !rebuilt,submission);
        bool reusable=false;
        if(keyReady)
        {
            bool created=false;
            reusable=passes->EnsureCascadeShadowReuseResources(created);
            if(created || (reusable && m_CascadeShadowReuseNeedsDiscard))
            {
                m_CascadeShadowReuse.Invalidate();passes->DiscardCascadeShadowReuseImage();
                m_CascadeShadowReuseNeedsDiscard=false;
            }
            if(reusable && !staged)
            {
                key.imageGeneration=passes->GetCascadeShadowReuseGeneration();
                rebuilt=m_CascadeShadowReuse.Stage(cascade,key,GetFrameRecordingSerial());
            }
        }
        if (reusable)
        {
            if (rebuilt)
            {
                passes->PrepareCascadeShadowReuseImage(command);
                passes->BeginRenderPass(passes->m_VansStaticShadowPass,command,m_globalRenderStateData,cascade);
                {
                    VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
                    VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.StaticDepth.Record",Vans::VansGpuQueueLane::Graphics);
                    VansDrawSubmission::RecordPreparedStates(command,submission.staticBatches);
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
                VansDrawSubmission::RecordPreparedStates(command,submission.dynamicBatches);
            }
        }
        else
        {
            m_CascadeShadowReuse.InvalidateView(cascade);
            passes->BeginRenderPass(passes->m_VansShadowPass,command,m_globalRenderStateData,cascade);
            VANS_PROFILE_SCOPE("Shadow::RecordBatches",Vans::ProfileCategory::CommandRecord);
            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(),"CSM.PacketCasters",Vans::VansGpuQueueLane::Graphics);
            VansDrawSubmission::RecordPreparedStates(command,submission.batches);
        }
        // Hair 使用相同已发布状态；植被、crowd 和地形沿各自 owner 的绘制入口。
        if (m_StartupResources.features.vegetation) m_Scene->DrawVegetationShadowNode(command,m_globalRenderStateData);
        if (const auto* crowd = m_Scene->GetCrowdDrawBatch())
            crowd->RecordDraw(command, m_globalRenderStateData, cascade,
                m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
        if (m_StartupResources.features.terrain)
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
        if (const auto* crowd = m_Scene->GetCrowdDrawBatch())
            crowd->RecordDraw(GetCommandBuffer(), m_globalRenderStateData, m_globalRenderStateData.cascadeIndex,
				m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		if (m_StartupResources.features.terrain)
		{
			VANS_GPU_SCOPE_LANE(cmd, "CSM.Terrain", Vans::VansGpuQueueLane::Graphics);
			m_Scene->DrawTerrainNode(true);
		}
	}

	void VansVKDevice::DrawSkyMotionVectorPass(VansVKCommandBuffer& commandBuffer)
	{
		VANS_PROFILE_SCOPE("RenderRecord::SkyMotionVector", Vans::ProfileCategory::CommandRecord);
		auto* shader = m_SkyMotionVectorShader;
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
				return job.atlasIndex == atlasIndex;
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
			if (job.atlasIndex != atlasIndex)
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
        static const bool requested=[](){const char* value=VansGraphics::RenderDiagnosticOption("FORESTENGINE_MAIN_OPAQUE_GPU_DRIVEN");return value!=nullptr&&std::atoi(value)!=0;}();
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
        if(!m_Scene->BuildOpaqueDrawSubmission(state,submission,true,m_PathTracer ? m_PathTracer->GBuffer() : nullptr))return false;
        const auto& decisions=m_MainCameraVisibilityState.PrepareGpuDrawDecisions(submission);
        const bool prepared=m_MainOpaqueGpuDraw.Prepare(*this,m_MainCameraVisibilityState.GetActiveFrameSlotIndex(),
            m_Scene->GetObjectDescriptorSetLayout(),m_Scene->GetObjectDescriptorSet(),submission,
            decisions,m_MainCameraVisibilityState.GetGpuDrawSnapshotCount()) &&
            m_MainOpaqueGpuDraw.RecordCompaction(command,m_MainCameraVisibilityState.GetGpuDrawSnapshotBuffer());
        m_MainCameraVisibilityState.ResolveGpuDrawPreparation(prepared);
        if(!prepared)
            return false; // The normal path rebuilds scratch and counts visibility exactly once.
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

	void VansVKDevice::RecordPreparedSceneGBuffer(VansVKCommandBuffer& commandBuffer,GlobalStateData gbufferState,
        const VansDrawSubmissionList& submission)
	{
		VANS_PROFILE_SCOPE("RenderRecord::GBuffer", Vans::ProfileCategory::CommandRecord);
		VkCommandBuffer cmd = commandBuffer.GetVKCommandBuffer();
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Opaque");
            if(m_MainOpaqueGpuPrepared)
            {
                m_MainOpaqueGpuDraw.RecordDraws(commandBuffer,submission,0,submission.batches.size());
            }
			else VansDrawSubmission::RecordPreparedOpaque(commandBuffer,submission,0,submission.batches.size());
            if (const auto* crowd = m_Scene->GetCrowdDrawBatch())
                crowd->RecordDraw(commandBuffer, gbufferState, -1,
					m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		}
		if (m_StartupResources.features.terrain)
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Terrain");
			m_Scene->DrawTerrainNode(commandBuffer, gbufferState);
		}
		if (m_StartupResources.features.vegetation)
		{
			VANS_GPU_SCOPE(cmd, "GBuffer Vegetation");
			m_Scene->DrawVegetationNode(commandBuffer, gbufferState);
		}
	}

	bool VansVKDevice::RecordSceneGBufferParallel(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer,
        int framebufferIndex,const VansDrawSubmissionList& submission)
	{
		VANS_PROFILE_SCOPE("RenderRecord::GBufferParallel", Vans::ProfileCategory::CommandRecord);
		if (!m_EnableParallelCommandRecording || renderPassManager == nullptr || m_Scene == nullptr || !m_Scene->IsSceneReady())
			return false;
		if (!InitializeParallelCommandRecording() || !CurrentFrameSlot().gbufferSecondaryCommands || !CurrentFrameSlot().gbufferSecondaryCommands->IsReady())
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

		const bool gpuOpaque=m_MainOpaqueGpuPrepared;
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
                else VansDrawSubmission::RecordPreparedOpaque(*secondary, submission, begin, end);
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
        if (const auto* crowd = m_Scene->GetCrowdDrawBatch())
            crowd->RecordDraw(*serialSecondary, gbufferState, -1,
				m_Scene->GetGlobalDescriptorSetLayout(), m_Scene->GetGlobalDescriptorSet());
		if (m_StartupResources.features.terrain)
		{
			VANS_GPU_SCOPE(serialCmd, "GBuffer Terrain");
			m_Scene->DrawTerrainNode(*serialSecondary, gbufferState);
		}
		if (m_StartupResources.features.vegetation)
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
            m_Volumes.RecordLighting(commandBuffer,*m_Scene,GetFrameResourceSlot());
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
	// Composite transparent content into HDR SceneColor. Display conversion is
	// intentionally deferred until after FSR.
	// ============================================================
	void VansVKDevice::DrawSceneTransparentPost(VansRenderPassManager* renderPassManager, VansVKCommandBuffer& commandBuffer)
	{
        if (m_PathTracer)
        {
            m_PathTracer->RecordParticles(commandBuffer);
            return;
        }
					if (!IsIsolatedDeferredDebugOutput(m_CurrentRenderSceneSnapshot))
		{
			if (m_CurrentRenderSceneSnapshot.features.hasHair)
                m_Hair.RecordComposite({*renderPassManager, *m_Scene, commandBuffer, m_globalRenderStateData, GetFrameResourceSlot()});
			m_Scene->DrawTransParentNodes();
		}
	}

	void VansVKDevice::ConfigureHairLightingAtIdle(VansRenderPassManager& passes)
	{
		m_Hair.PrepareLightingAtIdle(passes, *m_Scene->GetIESProfileManager(),
			m_Scene->GetSkyLighting().DiffuseIrradiance(), rayTracingContext, m_AmbientSkyCache);
	}

	void VansVKDevice::ConfigureTransmissionGlassAtIdle(VansRenderPassManager& passes)
	{
		m_TransmissionGlass.InitializeAtIdle(passes);
		const auto binding = m_TransmissionGlass.Binding(GetFrameResourceSlot());
		if (!m_Scene || !binding)
			return;
		// Republish the set to current borrowers even when the next frame keeps the same slot.
		for (auto* node : m_Scene->GetTransparentRenderNodes())
			if (node && node->m_Material && node->m_Material->m_Glass)
				node->OverridePassDescriptorSet(1u, binding.layout, binding.set);
	}

	bool VansVKDevice::BindFrameOpaqueDepthReaders(
		VansRenderPassManager* renderPassManager,
		std::uint32_t frameSlot, std::uint32_t gbufferTargetSlot)
	{
		if (renderPassManager == nullptr ||
			frameSlot >= VansCommandRecordingConfig::MaximumFramesInFlight ||
			gbufferTargetSlot >= renderPassManager->GetGBufferFrameTargetCount())
			return false;
		VansVKImage& depth = renderPassManager->GetDepth(gbufferTargetSlot);
		const VkImageView view = depth.GetImageView();
		if (view == VK_NULL_HANDLE)
			return false;
		const std::uint64_t targetGeneration = renderPassManager->GetGBufferFrameTargetGeneration();
		const bool updateHair = m_Hair.NeedsOpaqueDepthBinding(frameSlot, view, targetGeneration);
		const bool updateGlass = m_TransmissionGlass.NeedsOpaqueDepthBinding(frameSlot, view, targetGeneration);
		if (!updateHair && !updateGlass)
			return true;
		auto* descriptors = VansVKDescriptorManager::GetInstance();
		if (descriptors == nullptr)
			return false;
		const VkDescriptorImageInfo depthInfo{
			depth.GetSampler(), view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
		descriptors->BeginDescriptorUpdate();
		if (updateHair)
			m_Hair.AppendOpaqueDepthBinding(*descriptors, frameSlot, depthInfo, targetGeneration);
		if (updateGlass)
			m_TransmissionGlass.AppendOpaqueDepthBinding(*descriptors, frameSlot, depthInfo, targetGeneration);
		descriptors->CommitDescriptorUpdates();
		return true;
	}
}
