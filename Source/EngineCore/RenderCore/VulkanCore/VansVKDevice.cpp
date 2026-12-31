#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "VansVKFaultReport.h"
#include "../VansRenderDiagnostics.h"
#include "../PathTracingCore/VansPathTracer.h"
#include "../PathTracingCore/VansPathNRC.h"
#include "VansVKTextureStreaming.h"
#include "VansVKSampler.h"
#include "VansTexture.h"
#include "../ReflectionProbeCore/VansReflectionProbePageUpload.h"
#include "../../../Graphics/Vulkan/VansStreamlineRuntime.h"
#include "VansVKMemoryManager.h"
#include "VansVKMemoryAllocator.h"
#include "VansVKDescriptorManager.h"
#include "VansRenderDocCapture.h"
#include "VansPipelineRegistry.h"
#include "VansRenderPass.h"
#include "VansMesh.h"
#include "VansShader.h"
#include "../VansShaderManager.h"
#include "../VansRenderThreadTransaction.h"
#include "../VansScene.h"
#include "../VansGBufferLayout.h"
#include <algorithm>
#include "../../AssetCore/Importers/Shader/VansShaderCompiler.h"
#include "../../Interfaces/INativeWindowProvider.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../VansTimer.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <iostream>
#include <cstring>
#include <map>

#ifdef _WIN32
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

namespace VansGraphics
{
	VansVKDevice::VansVKDevice(VkExtent2D resolution, INativeWindowProvider* nativeWindowProvider,
		VansPresentationMode presentationMode, bool requirePresentCompletion, VkPresentModeKHR presentMode,
		const VansRenderStartupResources& resources)
		: m_StartupResources(resources)
	{
		m_VansVKSurface.requestedPresentMode = presentMode;
		m_VansVKSurface.minimumImages = resources.minimumSwapchainImages;
		m_PresentationMode = presentationMode;
		m_RequirePresentCompletion = requirePresentCompletion;
		m_RenderWidth = resolution.width;
		m_RenderHeight = resolution.height;
		m_GraphicsAPI = GRAPHICS_API::VULKAN;
		m_NativeWindowProvider = nativeWindowProvider;
		m_VulkanInitialized = VulkanSetUp();
	}

	VansVKDevice::~VansVKDevice()
	{
		m_GraphicsAPI = GRAPHICS_API::INVALIDE;
		if (m_VulkanInitialized) VulkanDestroy();
	}

	void VansVKDevice::SetTextureStreamingIO(std::shared_ptr<Vans::VansAsyncIO> io)
	{
		if (m_TextureStreamingIO != io) m_Volumes.ReleaseAtIdle();
		m_TextureStreamingIO = std::move(io);
	}

	bool VansVKDevice::SubmitShaderCandidate(IVansRenderThreadTransactionExecutor& executor,
		std::string programId, std::vector<Vans::VansCompiledShaderStage> stages, std::string& error)
	{
		if (programId.empty() || stages.empty())
		{
			error = "shader candidate is missing program id or stages";
			return false;
		}

		struct ShaderApplyTransaction final : IVansRenderThreadTransaction
		{
			ShaderApplyTransaction(std::string id, std::vector<Vans::VansCompiledShaderStage> compiledStages,
				std::string& applyError)
				: programId(std::move(id)), stages(std::move(compiledStages)), error(applyError) {}

			bool Execute(VansGraphicsDevice& backend) override
			{
				auto* device = dynamic_cast<VansVKDevice*>(&backend);
				if (device == nullptr)
				{
					error = "shader apply requires a Vulkan render backend";
					return false;
				}
				return device->ApplyShaderCandidateAtIdle(programId, stages, error);
			}

			std::string programId;
			std::vector<Vans::VansCompiledShaderStage> stages;
			std::string& error;
		};

		error.clear();
		const bool applied = executor.ExecuteRenderThreadTransaction(
			std::make_unique<ShaderApplyTransaction>(std::move(programId), std::move(stages), error));
		if (!applied && error.empty())
			error = "render-thread shader apply transaction failed";
		return applied;
	}

	bool VansVKDevice::ApplyShaderCandidateAtIdle(const std::string& programId,
		std::vector<Vans::VansCompiledShaderStage>& stages, std::string& error)
	{
		VANS_ASSERT_RENDER_THREAD();
		std::map<VkShaderStageFlagBits, std::vector<std::uint32_t>> stageSpirv;
		for (auto& compiledStage : stages)
		{
			const auto stage = ResolveVulkanShaderStage(compiledStage.stage);
			if (stage == 0)
			{
				error = "shader candidate contains an invalid stage: " + compiledStage.stage;
				return false;
			}
			if (!stageSpirv.try_emplace(stage, std::move(compiledStage.spirv)).second)
			{
				error = "shader candidate contains duplicate stage: " + compiledStage.stage;
				return false;
			}
		}

		return m_ProjectRenderPassRuntime.ValidateShaderCandidate(programId, stageSpirv, error) &&
			VansShaderManager::Get().ApplyCompiledShaderCandidate(programId, stageSpirv, error);
	}

	VansVKTextureStreaming* VansVKDevice::GetOrCreateTextureStreaming()
	{
		if (!m_TextureStreamingIO)
			return nullptr;
		if (!m_TextureStreaming)
			m_TextureStreaming = std::make_unique<VansVKTextureStreaming>(*this,
				*m_TextureStreamingIO, VkDeviceSize(m_StartupResources.textureStreamingBudgetMiB) << 20);
		return m_TextureStreaming.get();
	}

	std::uint64_t VansVKDevice::GetTextureStreamHandle(const VansTexture& texture)
	{
		return texture.m_StreamingHandle;
	}

	bool VansVKDevice::MatchesTextureStreamSampler(const VansTexture& texture, VkSamplerAddressMode addressMode)
	{
		return texture.m_StreamingHandle && texture.m_StreamingAddressMode == addressMode;
	}

	bool VansVKDevice::RegisterTextureStream(VansTexture& texture, VansTextureStreamSource source,
		bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode,
		IVansTextureViewChangeSink& viewChanges)
	{
		auto* streaming = source.locator ? GetOrCreateTextureStreaming() : nullptr;
		return streaming && streaming->Register(texture, std::move(source),
			srgb, useCompress, importChannels, addressMode, viewChanges) != 0;
	}

	void VansVKDevice::UnregisterTextureStream(VansTexture& texture)
	{
		if (m_TextureStreaming && texture.m_StreamingHandle)
			m_TextureStreaming->Unregister(texture.m_StreamingHandle);
	}

	bool VansVKDevice::ReplaceTextureStreamSource(std::uint64_t texture, VansTextureStreamSource source,
		Vans::VansReadFileMetadata file, bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode)
	{
		VANS_ASSERT_RENDER_THREAD();
		return m_TextureStreaming && m_TextureStreaming->ReplaceSource(texture, std::move(source), file,
			srgb, useCompress, importChannels, addressMode);
	}

	bool VansVKDevice::CanKeepStreamedTexture(const VansTexture& texture, const Vans::VansReadFileMetadata& file,
		std::uint32_t maxResidentDimension, bool srgb, bool useCompress, int importChannels,
		VkSamplerAddressMode addressMode) const
	{
		return m_TextureStreaming && m_TextureStreaming->CanKeepResident(texture, file, maxResidentDimension,
			srgb, useCompress, importChannels, addressMode);
	}

	std::shared_ptr<const VansTextureResidencyTicket> VansVKDevice::PrepareResidentTexture(const VansTexture* texture,
		VansTextureStreamSource source, const Vans::VansReadFileMetadata& file, bool srgb, bool useCompress, int importChannels,
		VkSamplerAddressMode addressMode, VansTextureResidencyTarget target)
	{
		auto* streaming = source.locator ? GetOrCreateTextureStreaming() : nullptr;
		return streaming ? streaming->PrepareResident(texture, std::move(source), file,
			srgb, useCompress, importChannels, addressMode, target) : nullptr;
	}

	void VansVKDevice::DiscardPreparedResidentTexture(const VansTextureResidencyTicket& ticket)
	{
		if (m_TextureStreaming)
			m_TextureStreaming->DiscardPreparedResident(ticket);
	}

	void VansVKDevice::CommitPreparedResidentTextureAtIdle(VansTexture& texture,
		const VansTextureResidencyTicket& ticket, const Vans::VansReadFileMetadata& file)
	{
		m_TextureStreaming->CommitPreparedResidentAtIdle(texture, ticket, file);
	}

	void VansVKDevice::KeepResidentTextureAtIdle(VansTexture& texture, const Vans::VansReadFileMetadata& file)
	{
		const auto handle = texture.m_StreamingHandle;
		auto& image = texture.GetImage();
		const auto extent = image.GetImageDimension();
		image.m_AllocationLease.reset();
		texture.m_CookedImageFile = file;
		UnregisterTextureStream(texture);
		VANS_LOG("[TextureStreaming] Kept resident texture=" << handle
			<< " extent=" << extent.width << 'x' << extent.height);
	}

	void VansVKDevice::CommitResidentTextureAtIdle(VansTexture& texture, VansTexture& candidate)
	{
		const auto handle = texture.m_StreamingHandle;
		auto& replacement = candidate.GetImage();
		if (const auto sampler = texture.GetImage().m_SharedSampler)
		{
			VansVKSampler::DestroySampler(m_VansVKLogicDevice, replacement.m_Sampler);
			replacement.m_SharedSampler = sampler;
			replacement.m_Sampler = *sampler;
		}
		const auto extent = replacement.GetImageDimension();
		texture.ExchangeStreamedImage(replacement);
		texture.m_RetainedRgba8Image = std::move(candidate.m_RetainedRgba8Image);
		texture.m_CookedImageFile = std::move(candidate.m_CookedImageFile);
        texture.NotifySampledContentChanged();
		UnregisterTextureStream(texture);
		VANS_LOG("[TextureStreaming] Fixed resident texture=" << handle
			<< " extent=" << extent.width << 'x' << extent.height);
	}

	bool VansVKDevice::HasTextureStreams() const
	{
		return m_TextureStreaming && m_TextureStreaming->HasBindings();
	}

	void VansVKDevice::ClearTextureStreamingAtIdle()
	{
		m_TextureStreaming.reset();
		for (auto& slot : m_FrameContextRingSlots)
			slot.textureReaderLeases.clear();
	}

	bool VansVKDevice::CanPublishStreamedTexture() const
	{
		return m_Scene && m_CurrentRenderSceneSnapshot.sceneReady && !m_DeviceLost;
	}

	void VansVKDevice::ExchangeStreamedTexture(VansTexture& texture, VansVKImage& candidate)
	{
		VANS_ASSERT_RENDER_THREAD();
		auto& previous = texture.GetImage();
		if (previous.HasResources())
			for (auto& slot : m_FrameContextRingSlots)
				if (slot.gpuWorkPending || slot.submitGraph.HasPendingWork() || slot.projectPreludeSubmit.HasPendingWork())
					slot.textureReaderLeases.push_back(previous.RetainNativeResources());

		texture.ExchangeStreamedImage(candidate);
	}

	//get call avaliable extensions
	static bool EnumerateExtensions(VkPhysicalDevice device, std::vector<VkExtensionProperties>& extensions)
	{
		const auto query = [device](uint32_t& count, VkExtensionProperties* values) {
			return device ? vkEnumerateDeviceExtensionProperties(device, nullptr, &count, values)
				: vkEnumerateInstanceExtensionProperties(nullptr, &count, values);
		};
		uint32_t count = 0;
		auto result = query(count, nullptr);
		if (result == VK_SUCCESS && count)
		{
			extensions.resize(count);
			result = query(count, extensions.data());
			if (result == VK_SUCCESS && count)
			{
				extensions.resize(count);
				return true;
			}
		}
		extensions.clear();
		VANS_LOG_ERROR("[Vulkan] Cannot enumerate " << (device ? "device" : "instance")
			<< " extensions, count=" << count << " result=" << result);
		return false;
	}

	static bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name)
	{
		return std::any_of(extensions.begin(), extensions.end(),
			[name](const auto& entry) { return std::strcmp(entry.extensionName, name) == 0; });
	}

	void VansVKDevice::RequestDeviceQueue(uint32_t queue_family_index, uint32_t queue_index, VkQueue& queue)
	{
		VansGraphics::vkGetDeviceQueue(m_VansVKLogicDevice, queue_family_index, queue_index, &queue);
	}

    void VansVKDevice::ReportGraphicsProgress(VkResult result, const char* operation)
    {
        if (result!=VK_ERROR_DEVICE_LOST || !m_GraphicsCheckpoints.Enabled()) return;
        const auto progress=m_GraphicsCheckpoints.Report(result,m_VansVKGraphicsQueue);
        if (!progress.empty()) VANS_LOG_ERROR("[Vulkan checkpoints] observedAt="<<operation<<" "<<progress);
    }

    void VansVKDevice::ReportDeviceFault(const char* operation, const VansFrameContextRingSlot* failed)
    {
        if (!m_DeviceLost) return;
        ReportGraphicsProgress(VK_ERROR_DEVICE_LOST,operation);
        if (!m_ReadDeviceFault) return;
        const auto report = ReadVulkanFaultOnce(m_VansVKLogicDevice, VK_ERROR_DEVICE_LOST, m_ReadDeviceFault,
            m_DeviceFaultDumpPath.c_str());
        VANS_LOG_ERROR("[Vulkan device fault] " << report << " observedAt=" << operation);
        for (auto& slot : m_FrameContextRingSlots)
            if (&slot == failed || slot.submitGraph.HasPendingWork())
            {
                // Host records only. A pending slot does not imply a faulting command.
                VANS_LOG_ERROR("[Vulkan pending] slot=" << slot.slotIndex << " serial=" << slot.frameContext.frameNumber
                    << " observed=" << (&slot == failed) << " cmd=" << slot.graphicsCommandBuffer.GetVKCommandBuffer()
                    << "\n" << slot.submitGraph.BuildCrossFrameWaitSummary());
            }
    }

	bool VansVKDevice::WaitForDevice()
	{
		if (m_DeviceIdle.DrainedAfterLoss(m_VansVKLogicDevice)) return false;
		auto result = m_DeviceIdle.Wait(m_VansVKLogicDevice, m_DeviceLost);
        if (m_ReadbackRetirement.Pending())
            result = m_ReadbackRetirement.Retire(m_VansVKLogicDevice, m_ImmediateGraphicsCommandBuffer, result);
		if (VK_SUCCESS != result)
		{
			m_DeviceLost = m_DeviceLost || result == VK_ERROR_DEVICE_LOST;
            if (result == VK_ERROR_DEVICE_LOST) ReportDeviceFault("deviceIdle");
			VANS_LOG_ERROR("[VansVKDevice] Device idle failed, result=" << static_cast<int>(result));
			return false;
		}

		if (!RetireSubmittedFrame()) return false;
		for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		{
			if (!WaitForFrameContextRingSlot(slot))
			{
				VANS_LOG_ERROR("[VansVKDevice] Failed to retire frame slot. slot="
					<< slot.slotIndex);
				return false;
			}
		}
		Vans::VansGpuProfiler::Get().ReclaimDiscardedFramesAtDeviceIdle();

		// VansGraphics::vkDeviceWaitIdle 之后所有已提交的 CB fence 都处于 signaled 状态。
		// 若不在此处 reset，下一帧 async 路径直接用 signaled fence 提交 vkQueueSubmit
		// 会触发 Vulkan Validation Error（NSight 对此会直接 crash）。
		auto resetIfValid = [&](VkFence f)
		{
			if (f == VK_NULL_HANDLE)
				return true;
			const VkResult resetResult = VansGraphics::vkResetFences(m_VansVKLogicDevice, 1, &f);
			m_DeviceLost = m_DeviceLost || resetResult == VK_ERROR_DEVICE_LOST;
			if (resetResult != VK_SUCCESS)
				VANS_LOG_ERROR("[VansVKDevice] Failed to reset a frame fence after device idle. VkResult="
					<< static_cast<int>(resetResult));
			return resetResult == VK_SUCCESS;
		};
		if (!resetIfValid(m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence))
			return false;
		for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		{
			if (!resetIfValid(slot.graphicsCommandBuffer.m_CommandBufferFinishSubmitFence))
				return false;
			for (const auto& entry : slot.asyncCommands.Entries())
				if (!resetIfValid(entry.buffer.m_CommandBufferFinishSubmitFence))
					return false;
			slot.gpuWorkPending = false;
		}
		std::fill(
			m_SwapchainImageInFlightFences.begin(),
			m_SwapchainImageInFlightFences.end(),
			VK_NULL_HANDLE);
		m_CrossFrameResourceLedger.Clear();

		return true;
	}

	void VansVKDevice::ApplyAsyncComputeStateAtIdle(bool enabled)
	{
		m_AsyncComputeRequested = enabled;
		RefreshAsyncComputeState();
	}

	void VansVKDevice::RefreshAsyncComputeState()
	{
		const bool enabled = m_AsyncComputeRequested && m_QueueCapabilities.SupportsAsyncCompute() &&
            m_PathTracingConfig.mode == VansRenderMode::Raster;
		if (enabled == m_AsyncComputeEnabled)
			return;
		m_AsyncComputeEnabled = enabled;
		m_HasCompiledRenderGraphTopology = false;
		VANS_LOG("[VansVKDevice] Async compute requested=" << (m_AsyncComputeRequested ? "true" : "false")
			<< " enabled=" << (m_AsyncComputeEnabled ? "true" : "false")
			<< " graphicsFamily=" << m_QueueCapabilities.graphicsFamily
			<< " computeFamily=" << m_QueueCapabilities.computeFamily
			<< " dedicatedCompute=" << (m_QueueCapabilities.hasDedicatedAsyncComputeQueue ? "true" : "false")
			<< " schedule=GraphicsScreenParallelWithGI");
	}

	VkDeviceAddress VansVKDevice::GetAccelerationAddress(VkAccelerationStructureDeviceAddressInfoKHR* addressInfo)
	{
		return VansGraphics::vkGetAccelerationStructureDeviceAddressKHR(m_VansVKLogicDevice, addressInfo);
	}

	void VansVKDevice::GetAccelerationStructureBuildSizes(VkAccelerationStructureBuildGeometryInfoKHR* buildInfo, uint32_t* maxPrimitiveCounts, VkAccelerationStructureBuildSizesInfoKHR* buildSizeInfo)
	{
		VansGraphics::vkGetAccelerationStructureBuildSizesKHR(
			m_VansVKLogicDevice,
			VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
			buildInfo,
			maxPrimitiveCounts,
			buildSizeInfo);
	}

	void VansVKDevice::CreateAccelerationStructure(VkAccelerationStructureCreateInfoKHR* createInfo, VkAccelerationStructureKHR* as)
	{
		VkResult result = VansGraphics::vkCreateAccelerationStructureKHR(m_VansVKLogicDevice, createInfo, nullptr, as);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("CreateAccelerationStructure failed");
		}
	}

	void VansVKDevice::DestroyAccelerationStructure(VkAccelerationStructureKHR as)
	{
		if (as != VK_NULL_HANDLE)
		{
			VansGraphics::vkDestroyAccelerationStructureKHR(m_VansVKLogicDevice, as, nullptr);
		}
	}

	PFN_vkGetDeviceProcAddr VansVKDevice::GetDeviceProcAddr()
	{
		return VansGraphics::vkGetDeviceProcAddr;
	}

	double VansVKDevice::GetTimestampPeriodMs(VkPhysicalDevice physicalDevice)
	{
		VkPhysicalDeviceProperties props{};
		VansGraphics::vkGetPhysicalDeviceProperties(physicalDevice, &props);
		return static_cast<double>(props.limits.timestampPeriod) * 1e-6;
	}

	uint32_t VansVKDevice::GetQueueFamilyTimestampValidBits(
		VkPhysicalDevice physicalDevice,
		uint32_t queueFamilyIndex)
	{
		if (physicalDevice == VK_NULL_HANDLE || queueFamilyIndex == VK_QUEUE_FAMILY_IGNORED)
			return 0u;

		uint32_t queueFamilyCount = 0u;
		VansGraphics::vkGetPhysicalDeviceQueueFamilyProperties(
			physicalDevice,
			&queueFamilyCount,
			nullptr);
		if (queueFamilyIndex >= queueFamilyCount)
			return 0u;

		std::vector<VkQueueFamilyProperties> properties(queueFamilyCount);
		VansGraphics::vkGetPhysicalDeviceQueueFamilyProperties(
			physicalDevice,
			&queueFamilyCount,
			properties.data());
		return properties[queueFamilyIndex].timestampValidBits;
	}

	bool VansVKDevice::CreateQueryPool(VkDevice device, const VkQueryPoolCreateInfo& createInfo, VkQueryPool& pool)
	{
		VkResult result = VansGraphics::vkCreateQueryPool(device, &createInfo, nullptr, &pool);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to create query pool: " << result);
			pool = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	void VansVKDevice::DestroyQueryPool(VkDevice device, VkQueryPool& pool)
	{
		if (pool != VK_NULL_HANDLE)
		{
			VansGraphics::vkDestroyQueryPool(device, pool, nullptr);
			pool = VK_NULL_HANDLE;
		}
	}

	void VansVKDevice::ResetQueryPool(VkDevice device, VkQueryPool pool, uint32_t firstQuery, uint32_t queryCount)
	{
		VansGraphics::vkResetQueryPool(device, pool, firstQuery, queryCount);
	}

	void VansVKDevice::CmdWriteTimestamp(VkCommandBuffer commandBuffer, VkPipelineStageFlagBits pipelineStage, VkQueryPool pool, uint32_t query)
	{
		VansGraphics::vkCmdWriteTimestamp(commandBuffer, pipelineStage, pool, query);
	}

	void VansVKDevice::CmdBeginDebugLabel(VkCommandBuffer commandBuffer, const VkDebugUtilsLabelEXT& labelInfo)
	{
		if (VansGraphics::vkCmdBeginDebugUtilsLabelEXT &&
			VansGraphics::vkCmdEndDebugUtilsLabelEXT)
		{
			VansGraphics::vkCmdBeginDebugUtilsLabelEXT(commandBuffer, &labelInfo);
		}
	}

	void VansVKDevice::CmdEndDebugLabel(VkCommandBuffer commandBuffer)
	{
		if (VansGraphics::vkCmdBeginDebugUtilsLabelEXT &&
			VansGraphics::vkCmdEndDebugUtilsLabelEXT)
		{
			VansGraphics::vkCmdEndDebugUtilsLabelEXT(commandBuffer);
		}
	}

	VkResult VansVKDevice::GetQueryPoolResults(VkDevice device, VkQueryPool pool, uint32_t firstQuery, uint32_t queryCount, size_t dataSize, void* data, VkDeviceSize stride, VkQueryResultFlags flags)
	{
		return VansGraphics::vkGetQueryPoolResults(device, pool, firstQuery, queryCount, dataSize, data, stride, flags);
	}

	void VansVKDevice::InitializeGpuProfiler()
	{
#if VANS_PROFILER_ENABLED
		Vans::VansGpuProfiler::Get().Init(
			GetLogicDevice(),
			GetPhysicalDevice(),
			GetGraphicsQueueFamilyIndex(),
			GetComputeQueueFamilyIndex(),
			m_HostQueryReset,
			m_CalibratedTimestampsEnabled,
			GetInstance());
#endif
	}

	VansGpuMemorySnapshot VansVKDevice::QueryGpuMemorySnapshot() const
	{
		return VansVKMemoryAllocator::Get().QueryMemorySnapshot();
	}

    bool VansVKDevice::CaptureGpuMemoryAllocationMap(std::string& json,std::string& error)
    {
        // 仅诊断采样时枚举现有借用目录并命名，不创建、复制或接管任何 GPU 资源。
        using Group = VansRenderTextureDiagnosticGroup;
        std::uint32_t groups = 0;
        for (const auto group : {Group::GBuffer, Group::WaterGBuffer, Group::Water, Group::Spline,
            Group::RenderDebug, Group::Hair, Group::DirectionalShadow})
            groups |= static_cast<std::uint32_t>(group);
        m_RenderTextureCatalogRequested.fetch_or(RenderTextureCatalogRequested | groups, std::memory_order_release);
        RefreshRuntimeRenderTextureCatalog(true);
        m_RenderTextureCatalog.AnnotateAllocationDiagnostics();
        json=VansVKMemoryAllocator::Get().BuildDetailedAllocationMap();
        error=json.empty()?"VMA allocation-map capture is unavailable.":"";
        return !json.empty();
    }

	void* VansVKDevice::GetNativeGraphicsDevice()
	{
		return &m_VansVKLogicDevice;
	}

	void* VansVKDevice::GetNativeCommandBuffer()
	{
		return &(CurrentGraphicsCommandBuffer().GetVKCommandBuffer());
	}

	bool VansVKDevice::CreateVKFence(bool signaled, VkFence& fence)
	{
		VkFenceCreateInfo fence_create_info =
		{
			 VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
			 nullptr,
			 signaled ? VK_FENCE_CREATE_SIGNALED_BIT : static_cast<VkFenceCreateFlags>(0)
		};

		VkResult result = VansGraphics::vkCreateFence(m_VansVKLogicDevice, &fence_create_info, nullptr, &fence);
		if (VK_SUCCESS != result)
		{
			VANS_LOG_ERROR("Could not create a fence.");
			return false;
		}
		return true;
	}

	bool VansVKDevice::CreateVKSemaphore(VkSemaphore& semaphore)
	{
		VkSemaphoreCreateInfo semaphore_create_info =
		{
			 VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
			 nullptr,
			 0
		};

		VkResult result = VansGraphics::vkCreateSemaphore(m_VansVKLogicDevice, &semaphore_create_info, nullptr, &semaphore);
		if (VK_SUCCESS != result)
		{
			VANS_LOG_ERROR("Could not create a semaphore.");
			return false;
		}
		return true;
	}

	void VansVKDevice::DestroyVKFence(VkFence& fence)
	{
		if (fence == VK_NULL_HANDLE)
			return;
		VansGraphics::vkDestroyFence(m_VansVKLogicDevice, fence, nullptr);
		fence = VK_NULL_HANDLE;
	}

	void VansVKDevice::DestroyVKSemaphore(VkSemaphore& semaphore)
	{
		if (semaphore == VK_NULL_HANDLE)
			return;
		VansGraphics::vkDestroySemaphore(m_VansVKLogicDevice, semaphore, nullptr);
		semaphore = VK_NULL_HANDLE;
	}

	bool VansVKDevice::CreateVulkanInstance(std::vector<char const*>& desired_extensions)
	{
		uint32_t apiVersion = 0;
        if (VansGraphics::vkEnumerateInstanceVersion(&apiVersion) != VK_SUCCESS || apiVersion < VK_API_VERSION_1_2)
        {
            VANS_LOG_ERROR("[Vulkan] Vulkan 1.2 loader required");
            return false;
        }
		VANS_LOG("Vulkan API version: " << VK_VERSION_MAJOR(apiVersion) << "." << VK_VERSION_MINOR(apiVersion) << "." << VK_VERSION_PATCH(apiVersion));

		std::vector<VkExtensionProperties> available_extensions;
		if (!EnumerateExtensions(VK_NULL_HANDLE, available_extensions))
			return false;

		for (auto& extension : desired_extensions)
		{
			if (!HasExtension(available_extensions, extension))
			{
				VANS_LOG_WARN("Extension named '" << extension << "' is not supported.");
				return false;
			}
			VANS_LOG("Extension named '" << extension << "' is supported.");
		}

#ifndef _DEBUG
		// GPU capture labels are metadata, independent of validation layers.
		// A driver without debug-utils must still run the Release renderer.
		if (HasExtension(available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
			desired_extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif

        const auto baseExtensionCount = static_cast<uint32_t>(desired_extensions.size());
        m_NrcUnavailable = PTNrc::PrepareInstance(m_StartupResources.prepareNRC, available_extensions, desired_extensions);
		//application info
		VkApplicationInfo application_info =
		{
			 VK_STRUCTURE_TYPE_APPLICATION_INFO,
			 nullptr,
			 "ForestEngine",
			 VK_MAKE_VERSION(1, 0, 0),
			 "ForestEngine",
			 VK_MAKE_VERSION(1, 0, 0),
			 VK_MAKE_VERSION(1, 2, 0)//api level
		};

		VkInstanceCreateInfo instance_create_info =
		{
			 VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
			 nullptr, // instance pNext
			 0,
			 &application_info,
             0, nullptr,
			 static_cast<uint32_t>(desired_extensions.size()),
			 desired_extensions.size() > 0 ? &desired_extensions[0] : nullptr
		};

#ifdef _DEBUG
		// Chain the messenger create info so the validation layer can report
		// errors that occur during VansGraphics::vkCreateInstance / VansGraphics::vkDestroyInstance.
		VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo = MakeDebugMessengerCreateInfo();
		instance_create_info.pNext = &debugCreateInfo;
#endif

		VkResult result = VansGraphics::vkCreateInstance(&instance_create_info, nullptr, &m_VansVKInstance);
        if (result != VK_SUCCESS && instance_create_info.enabledExtensionCount > baseExtensionCount)
        {
            m_NrcUnavailable = "NRC extensions rejected by the Vulkan instance";
            instance_create_info.enabledExtensionCount = baseExtensionCount;
            result = VansGraphics::vkCreateInstance(&instance_create_info, nullptr, &m_VansVKInstance);
        }
		if ((result != VK_SUCCESS) || (m_VansVKInstance == VK_NULL_HANDLE))
		{
			VANS_LOG_ERROR("Could not create Vulkan Instance.");
			return false;
		}
		return true;
	}

    bool VansVKDevice::CreateVulkanLogicDevice(bool& extensionRejected)
    {
        uint32_t count = 0;
        if (vkEnumeratePhysicalDevices(m_VansVKInstance, &count, nullptr) != VK_SUCCESS || !count)
            return false;
        std::vector<VkPhysicalDevice> devices(count);
        if (vkEnumeratePhysicalDevices(m_VansVKInstance, &count, devices.data()) != VK_SUCCESS)
            return false;
        devices.resize(count);

        // 优先保留原有可用的光追设备。所有候选失败后才尝试不带 AS 的 SSGI。
        constexpr const char* rtExtensions[] = {VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
            VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
        struct Candidate
        {
            VkPhysicalDeviceProperties properties{};
            std::vector<VkExtensionProperties> extensions;
        };
        std::vector<Candidate> candidates(devices.size());
        for (bool trace : {true, false})
        for (size_t index = 0; index < devices.size(); ++index)
        {
            if (trace && !m_StartupResources.rayTracing) continue;
            const auto device = devices[index];
            auto& candidate = candidates[index];
            auto& properties = candidate.properties;
            if (!properties.apiVersion) vkGetPhysicalDeviceProperties(device, &properties);
            const auto& limits = properties.limits;
            if (properties.apiVersion < VK_API_VERSION_1_2 || limits.maxColorAttachments < VansGBufferColorAttachmentCount ||
                limits.maxFragmentOutputAttachments < VansGBufferColorAttachmentCount)
                continue;
            auto& available = candidate.extensions;
            if (available.empty() && !EnumerateExtensions(device, available)) continue;
            const auto supports = [&](const char* name) { return HasExtension(available, name); };
            std::vector<const char*> required{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
            if (supports("VK_KHR_portability_subset")) continue; // 现有采样器依赖完整 Vulkan 语义。
            if (m_RequirePresentCompletion) required.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
            if (trace) required.insert(required.end(), std::begin(rtExtensions), std::end(rtExtensions));
            if (!std::all_of(required.begin(), required.end(), supports)) continue;

            VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
            VkPhysicalDeviceRayTracingPipelineFeaturesKHR pipeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
            VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
            VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
            VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            VkPhysicalDeviceVulkan11Features v11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &v12};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v11};
            if (trace)
            {
                if (supports(VK_KHR_RAY_QUERY_EXTENSION_NAME)) pipeline.pNext = &query;
                acceleration.pNext = &pipeline;
                v12.pNext = &acceleration;
            }
            if (m_RequirePresentCompletion)
            {
                maintenance.pNext = v12.pNext;
                v12.pNext = &maintenance;
            }
            vkGetPhysicalDeviceFeatures2(device, &features);
            if ((m_RequirePresentCompletion && !maintenance.swapchainMaintenance1) ||
                (trace && (!acceleration.accelerationStructure || !pipeline.rayTracingPipeline || !v12.bufferDeviceAddress)))
                continue;
            if (!v12.descriptorBindingSampledImageUpdateAfterBind || !v12.descriptorBindingPartiallyBound ||
                !v12.runtimeDescriptorArray || !v12.shaderSampledImageArrayNonUniformIndexing ||
                !features.features.shaderStorageImageExtendedFormats || !features.features.imageCubeArray)
            {
                VANS_LOG_WARN("[Vulkan] Missing baseline descriptor or image features on " << properties.deviceName);
                continue;
            }
            // 只请求实际使用的索引更新方式，避免无关的 buffer UAB 与 robustBufferAccess 互斥。
            v12.descriptorBindingUniformBufferUpdateAfterBind = v12.descriptorBindingStorageBufferUpdateAfterBind = VK_FALSE;
            v12.descriptorBindingUniformTexelBufferUpdateAfterBind = v12.descriptorBindingStorageTexelBufferUpdateAfterBind = VK_FALSE;
            v12.bufferDeviceAddressCaptureReplay = v12.bufferDeviceAddressMultiDevice = VK_FALSE;
            v12.bufferDeviceAddress = trace;
            acceleration.accelerationStructureCaptureReplay = acceleration.accelerationStructureHostCommands = VK_FALSE;
            pipeline.rayTracingPipelineShaderGroupHandleCaptureReplay = VK_FALSE;
            pipeline.rayTracingPipelineShaderGroupHandleCaptureReplayMixed = VK_FALSE;

            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());
            uint32_t graphics = VK_QUEUE_FAMILY_IGNORED;
            for (uint32_t i = 0; i < familyCount; ++i)
            {
                constexpr auto both = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
                if (!families[i].queueCount || (families[i].queueFlags & both) != both) continue;
                VkBool32 present = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(device, i, m_VansVKSurface.m_VansVKPresentSurface, &present) == VK_SUCCESS && present)
                {
                    graphics = i;
                    break;
                }
            }
            if (graphics == VK_QUEUE_FAMILY_IGNORED) continue;
            if (HasWindowPresentation() && m_VansVKSurface.SelectSurfaceFormat(device) == VK_FORMAT_UNDEFINED)
                continue;
            uint32_t compute = graphics;
            for (uint32_t i = 0; i < familyCount; ++i)
                if (i != graphics && families[i].queueCount && (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
                {
                    compute = i;
                    break;
                }
            const float priority = 1.0f;
            const VkDeviceQueueCreateInfo queues[] = {
                {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, graphics, 1, &priority},
                {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, compute, 1, &priority}};

            const char* calibrated = nullptr;
#if VANS_PROFILER_ENABLED
            if (supports(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) calibrated = VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
            else if (supports(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) calibrated = VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
#endif
            bool budget = supports(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            auto enabled = required;
            if (query.rayQuery) enabled.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            else pipeline.pNext = nullptr;
            if (budget) enabled.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            if (calibrated) enabled.push_back(calibrated);
            VkPhysicalDeviceFaultFeaturesEXT fault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
            const auto* dump = RenderDiagnosticOption("FORESTENGINE_VK_DEVICE_FAULT_DUMP");
            const char* diagnostics = RenderDiagnosticOption("FORESTENGINE_VK_DEVICE_FAULT");
            if (diagnostics && !std::strcmp(diagnostics,"1") && supports(VK_EXT_DEVICE_FAULT_EXTENSION_NAME))
            {
                VkPhysicalDeviceFeatures2 probe{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &fault};
                vkGetPhysicalDeviceFeatures2(device, &probe);
                if (!dump || !*dump) fault.deviceFaultVendorBinary = VK_FALSE;
            }
            VkDevice logical = VK_NULL_HANDLE;
            const bool checkpointRequested=VansVKGraphicsCheckpoints::Requested(diagnostics,
                RenderDiagnosticOption("FORESTENGINE_VK_CHECKPOINTS"));
            VkPipelineStageFlags checkpointStages=0;
            if (checkpointRequested && supports(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME))
                checkpointStages=VansVKGraphicsCheckpoints::Stages(device,graphics,familyCount,
                    reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties2>(
                        vkGetInstanceProcAddr(m_VansVKInstance,"vkGetPhysicalDeviceQueueFamilyProperties2")));
            const auto createLogical = [&](VkDeviceCreateInfo& info) {
                if (checkpointStages)
                {
                    enabled.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
                    info.enabledExtensionCount=static_cast<uint32_t>(enabled.size());
                    info.ppEnabledExtensionNames=enabled.data();
                    const auto result=vkCreateDevice(device,&info,nullptr,&logical);
                    if (result==VK_SUCCESS && logical) return result;
                    logical=VK_NULL_HANDLE;
                    checkpointStages=0;
                    enabled.pop_back();
                    info.enabledExtensionCount=static_cast<uint32_t>(enabled.size());
                    info.ppEnabledExtensionNames=enabled.data();
                    VANS_LOG_WARN("[Vulkan checkpoints] optional extension unavailable result="<<result);
                }
                return vkCreateDevice(device,&info,nullptr,&logical);
            };
            const auto create = [&]() {
                VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features};
                info.queueCreateInfoCount = graphics == compute ? 1u : 2u;
                info.pQueueCreateInfos = queues;
                // If optional diagnostics fail, retry the identical rendering
                // feature set before considering any renderer fallback.
                if (fault.deviceFault)
                {
                    auto requested = features;
                    fault.pNext = requested.pNext;
                    requested.pNext = &fault;
                    info.pNext = &requested;
                    enabled.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
                    info.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
                    info.ppEnabledExtensionNames = enabled.data();
                    if (createLogical(info) == VK_SUCCESS && logical) return true;
                    logical = VK_NULL_HANDLE;
                    enabled.pop_back();
                    fault.deviceFault = VK_FALSE;
                    info.pNext = &features;
                    VANS_LOG_WARN("[Vulkan] Device fault diagnostics unavailable, retrying without diagnostics");
                }
                info.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
                info.ppEnabledExtensionNames = enabled.data();
                const auto result = createLogical(info);
                if (result == VK_ERROR_EXTENSION_NOT_PRESENT) extensionRejected = true;
                if (result == VK_SUCCESS && logical) return true;
                VANS_LOG_WARN("[Vulkan] " << properties.deviceName << " RT=" << trace << " Query=" << query.rayQuery
                    << " budget=" << budget << " calibrated=" << bool(calibrated) << " create failed: " << result);
                logical = VK_NULL_HANDLE;
                return false;
            };
            const auto baseCount = enabled.size();
            const char* nrcReason = m_NrcUnavailable;
            if (!nrcReason)
            {
                nrcReason = query.rayQuery ? PTNrc::PrepareDevice(v12, available, enabled) : "NRC requires ray queries";
                if (!nrcReason && !create())
                {
                    enabled.resize(baseCount);
                    nrcReason = "NRC extensions rejected by the Vulkan device";
                }
            }
            if (!logical && !create())
            {
                if (enabled.size() == required.size()) continue;
                enabled = required;
                pipeline.pNext = nullptr;
                query.rayQuery = VK_FALSE;
                calibrated = nullptr;
                budget = false;
                if (!create()) continue;
            }
            if (!LoadVulkanDeviceLevelFunctions(logical) || !LoadVulkanDeviceLevelFunctionFromExtension(logical, enabled))
            {
                if (auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(vkGetDeviceProcAddr(logical, "vkDestroyDevice")))
                    destroy(logical, nullptr);
                continue;
            }

            // 不保留局部 pNext 链。只发布本次创建且入口装载成功的设备和能力。
            m_VansVKLogicDevice = logical;
            if (checkpointRequested)
            {
                if (checkpointStages)
                    m_GraphicsCheckpoints.Configure(graphics,checkpointStages,
                        reinterpret_cast<PFN_vkCmdSetCheckpointNV>(vkGetDeviceProcAddr(logical,"vkCmdSetCheckpointNV")),
                        reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>(vkGetDeviceProcAddr(logical,"vkGetQueueCheckpointDataNV")));
                VANS_LOG("[Vulkan checkpoints] graphicsFamily="<<graphics<<" mask="<<checkpointStages
                    <<" enabled="<<m_GraphicsCheckpoints.Enabled()<<" progress=unknown");
            }
            m_ReadDeviceFault = nullptr;
            m_DeviceFaultDumpPath.clear();
            if (fault.deviceFault)
            {
                m_ReadDeviceFault = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
                    vkGetDeviceProcAddr(logical,"vkGetDeviceFaultInfoEXT"));
                if (m_ReadDeviceFault && fault.deviceFaultVendorBinary && dump) m_DeviceFaultDumpPath = dump;
                VANS_LOG("[Vulkan] Device fault diagnostics enabled=" << bool(m_ReadDeviceFault)
                    << " vendorBinary=" << !m_DeviceFaultDumpPath.empty() << " path=" << m_DeviceFaultDumpPath);
            }
            m_NrcUnavailable = nrcReason;
            m_SharcSupported = features.features.shaderInt64 && v11.storageBuffer16BitAccess &&
                v12.shaderFloat16 && v12.shaderBufferInt64Atomics;
            m_SharcUnavailable = m_SharcSupported ? nullptr : "SHaRC needs FP16 storage/arithmetic and Int64 buffer atomics";
            m_VansVKPhysicalDevice = device;
            m_DeviceProperties = properties;
            m_EnabledFeatures = features.features;
            // PT reads packed uint16_t vertices and indices from non-uniform buffer arrays.
            m_PathShaderUnavailable = !v12.shaderStorageBufferArrayNonUniformIndexing ?
                "PT requires non-uniform storage buffer indexing" :
                !v11.storageBuffer16BitAccess ? "PT requires 16-bit storage buffer access" :
                !features.features.shaderInt16 ? "PT requires shader 16-bit integers" : nullptr;
            m_ShaderTarget = {trace, query.rayQuery == VK_TRUE,
                m_StartupResources.depthOfField, m_StartupResources.debugPreviews, m_StartupResources.features,
                m_StartupResources.lightingFeatures};
            m_IndirectRayTracing = trace && pipeline.rayTracingPipelineTraceRaysIndirect;
            m_HostQueryReset = v12.hostQueryReset;
            m_TimelineSemaphore = v12.timelineSemaphore;
            m_GraphicsQueueFamilyIndex = graphics;
            m_ComputeQueueFamilyIndex = compute;
            m_SharingQueueFamilyIndices = {graphics};
            if (compute != graphics) m_SharingQueueFamilyIndices.push_back(compute);
            m_CalibratedTimestampsEnabled = calibrated != nullptr;
            m_MemoryBudgetEnabled = budget;
            m_PresentCompletionEnabled = m_RequirePresentCompletion;
            if (trace)
            {
                m_AccelerationProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
                m_RayTracingProperties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR, &m_AccelerationProps};
                VkPhysicalDeviceProperties2 rt{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &m_RayTracingProperties};
                vkGetPhysicalDeviceProperties2(device, &rt);
                m_RayTracingProperties.pNext = nullptr;
            }
            VANS_LOG("[VansVKDevice] Selected physical device: " << properties.deviceName << " driver=" << properties.driverVersion
                << " GI=" << (m_ShaderTarget.features.ssgi ? (trace ? "RT+SSGI" : "SSGI") : (trace ? "RT" : "Sky"))
                << " SSR=" << m_ShaderTarget.features.ssr << " Query=" << SupportsRayQuery() << " indirect=" << m_IndirectRayTracing
                << " queues=" << graphics << "/" << compute << " timeline=" << m_TimelineSemaphore << " budget=" << budget);
            return true;
        }
        return false;
    }

	bool VansVKDevice::CreateAsyncFrameCommands(VansAsyncFrameCommands& commands)
	{
		CommandBufferCreateParams params = {
			VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
			VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			1
		};
		for (const auto& entry : commands.Entries())
		{
			using Requirement = VansAsyncFrameCommands::Requirement;
			if (entry.requirement == Requirement::RayTracing && !SupportsRayTracing()) continue;
			if (entry.requirement == Requirement::Vegetation && !m_StartupResources.features.vegetation) continue;
			if (entry.requirement == Requirement::SSGI && !m_StartupResources.features.ssgi) continue;
			if (entry.requirement == Requirement::SSR && !m_StartupResources.features.ssr) continue;
			const uint32_t queueFamily = entry.queue == VansQueueRole::Graphics
				? m_GraphicsQueueFamilyIndex : m_ComputeQueueFamilyIndex;
			if (!entry.buffer.CreateVulkanCommandBuffer(*this, queueFamily, params) ||
				!CreateVKFence(false, entry.buffer.m_CommandBufferFinishSubmitFence))
			{
				VANS_LOG_ERROR("create " << entry.createName << " frame command buffer failed");
				DestroyAsyncFrameCommands(commands);
				return false;
			}
		}
		return true;
	}

	void VansVKDevice::DestroyAsyncFrameCommands(VansAsyncFrameCommands& commands)
	{
		for (const auto& entry : commands.Entries())
		{
			DestroyVKFence(entry.buffer.m_CommandBufferFinishSubmitFence);
			entry.buffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
		}
	}

	bool VansVKDevice::InitVulkanLogicDevice()
	{
		//request queue
		RequestDeviceQueue(m_GraphicsQueueFamilyIndex, 0, m_VansVKGraphicsQueue);
		RequestDeviceQueue(m_ComputeQueueFamilyIndex, 0, m_VansVKComputeQueue);

		m_QueueCapabilities.graphicsFamily = m_GraphicsQueueFamilyIndex;
		m_QueueCapabilities.computeFamily = m_ComputeQueueFamilyIndex;
		m_QueueCapabilities.hasDedicatedAsyncComputeQueue =
			m_ComputeQueueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
			m_ComputeQueueFamilyIndex != m_GraphicsQueueFamilyIndex;
		if (m_TimelineSemaphore &&
			!m_FrameQueueTimelines.Initialize(m_VansVKLogicDevice,
				m_VansVKGraphicsQueue, m_VansVKComputeQueue))
		{
			VANS_LOG_WARN("[VansVKDevice] Queue timelines unavailable; two GPU frames cannot be enabled.");
		}
		for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
		{
			slot.submitGraph.Bind(
				m_VansVKLogicDevice,
				m_VansVKGraphicsQueue,
				m_VansVKComputeQueue);
		}
		RefreshAsyncComputeState();

		CommandBufferCreateParams params =
		{
			VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
			VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			1
		};
		auto createFrameCommandBuffer = [&](VansVKCommandBuffer& commandBuffer, uint32_t queueFamily, const char* name)
		{
			if (!commandBuffer.CreateVulkanCommandBuffer(*this, queueFamily, params)
				|| !CreateVKFence(false, commandBuffer.m_CommandBufferFinishSubmitFence))
			{
				VANS_LOG_ERROR("create " << name << " failed");
				return false;
			}
			return true;
		};

		if (!createFrameCommandBuffer(m_MaintenanceGraphicsCommandBuffer, m_GraphicsQueueFamilyIndex, "MaintenanceGraphics")
			|| !createFrameCommandBuffer(m_FrameContextRingSlots[0].graphicsCommandBuffer, m_GraphicsQueueFamilyIndex, "GraphicsFrameSlot0")
			|| !CreateAsyncFrameCommands(m_FrameContextRingSlots[0].asyncCommands)
			|| !createFrameCommandBuffer(m_ImmediateGraphicsCommandBuffer, m_GraphicsQueueFamilyIndex, "ImmediateGraphics"))
		{
			return false;
		}


		VansVKMemoryManager::GetInstance()->BindDevice(*this);
		// Bring up the VMA allocator before any buffer/image is created.
		if (!VansVKMemoryAllocator::Get().Initialize(*this, VK_API_VERSION_1_2, m_MemoryBudgetEnabled, m_StartupResources.heapBlockMiB))
		{
			VANS_LOG_ERROR("Failed to initialize VMA allocator.");
			return false;
		}
        VansVKDescriptorManager::GetInstance()->BindDevice(m_VansVKPhysicalDevice, m_VansVKLogicDevice);

        // 这里只做 CPU 写入和 transfer source，不创建未使用的 shader texel view；让 VMA 按真实访问选择上传内存。
		if (!m_StageBuffer.CreatVulkanBuffer(m_VansVKLogicDevice, VkDeviceSize(m_StartupResources.uploadStagingMiB) << 20, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
			!m_StageBuffer.PersistentMap())
		{
			VANS_LOG_ERROR("create persistently mapped frame stage buffer failed");
			return false;
		}

        m_StageBuffer.SetAllocationDiagnosticName("Upload/DeviceStage/Main");

		return true;
	}

	void VansVKDevice::ReleaseSceneRenderResourcesAtIdle()
	{
		ReleaseFrameGenerationAtIdle();
        // Scene changes can keep the same DLSS dimensions and viewport. Drop
        // the RR history at idle before destroying the scene-owned guide images.
        if (m_PathTracer && m_DLSSEnabled && m_PathTracingConfig.RequestsRR())
            VansStreamlineRuntime::Get().ReleaseDLSSResources();
        m_PathTracer.reset();
        m_EffectiveRenderMode.store(VansRenderMode::Raster, std::memory_order_release);
        m_PathTracingSampleCounts.store(0, std::memory_order_release);
		m_SceneRenderResourcesPrepared.store(false, std::memory_order_release);
		m_ProjectRenderPassRuntime.ShutdownAtIdle();
		m_RenderTextureCatalog.Clear();
		m_PunctualShadowPreview.ReleaseAtIdle();
        m_SmokeShadows.ReleaseAtIdle();
        m_Volumes.ReleaseAtIdle();
		m_Hair.ReleaseLightingAtIdle();
		m_GTAO.ReleaseAtIdle();
		m_GIReceiverVisibility.Destroy(m_VansVKLogicDevice);
		m_SSGI.Destroy(m_VansVKLogicDevice);
		m_AmbientSkyCache.Destroy(m_VansVKLogicDevice);
		m_SSR.ReleaseAtIdle();
		m_ScreenSpaceShadow.ReleaseAtIdle(m_VansVKLogicDevice);
		m_HZB.ReleaseAtIdle();
		m_TileLightLists.ReleaseAtIdle(m_VansVKLogicDevice);
		ReleasePostProcessRenderDataAtIdle();
	}

	bool VansVKDevice::DestroyVulkanLogicDevice()
	{
		VANS_LOG("[VansVKDevice] Shutdown stage: logic-device begin");
		if (m_VansVKLogicDevice != VK_NULL_HANDLE)
		{
			if (WaitForDevice())
			{
				VANS_LOG("[VansVKDevice] Shutdown stage: logic-device idle");
			}
			else
			{
				VANS_LOG_WARN("[VansVKDevice] Shutdown stage: logic-device wait failed, deviceLost=" << m_DeviceLost);
			}
			for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
			{
				slot.submitGraph.Shutdown(&m_DeviceIdle);
				slot.projectPreludeSubmit.Shutdown(&m_DeviceIdle);
			}
			m_MainCameraVisibilityState.ReleaseHiZCullPassAtIdle();
			ReleaseSceneRenderResourcesAtIdle();
			m_ReflectionProbeUpload.reset();
			ClearTextureStreamingAtIdle();
			m_FrameQueueTimelines.Shutdown();
			VANS_LOG("[VansVKDevice] Shutdown stage: submit orchestrator released");
		}

        // 退役代际必须先释放其 Shader 管线变体，不能延后到 VulkanDestroy。
        if (!DrainDeferredDeletesAfterDeviceIdle())
            std::terminate();
		m_SkyMotionVectorShader = nullptr;
		m_Hair.ShutdownAtIdle();
        VansShaderManager::Get().ReleaseLoadedShaderAssets();
		VANS_LOG("[VansVKDevice] Shutdown stage: loaded shader assets released");
		VansPipelineRegistry::Get().Clear();
		VANS_LOG("[VansVKDevice] Shutdown stage: pipeline registry cleared");
		m_PipelineCacheService.Shutdown(m_DeviceLost);
		VANS_LOG("[VansVKDevice] Shutdown stage: pipeline cache released");

		VansVKDescriptorManager::GetInstance()->DestroyDescriptorPool();
		VANS_LOG("[VansVKDevice] Shutdown stage: descriptor pool released");

		m_StageBuffer.DestroyVulkanBuffer(m_VansVKLogicDevice);
		DestroyFrameContextRingResources();

		DestroyVKFence(m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
		DestroyVKFence(m_FrameContextRingSlots[0].graphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
		DestroyVKFence(m_ImmediateGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence);
		m_MaintenanceGraphicsCommandBuffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
		m_FrameContextRingSlots[0].graphicsCommandBuffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);
		DestroyAsyncFrameCommands(m_FrameContextRingSlots[0].asyncCommands);
		m_ImmediateGraphicsCommandBuffer.DestroyVulkanCommandBuffer(m_VansVKLogicDevice);

		// Tear down VMA before destroying the logical device. All buffer/image
		// owners must have released their allocations by this point.
		VansVKMemoryAllocator::Get().Shutdown();
		VANS_LOG("[VansVKDevice] Shutdown stage: allocator released");

		if (m_VansVKLogicDevice)
		{
			VansGraphics::vkDestroyDevice(m_VansVKLogicDevice, nullptr);
            m_GraphicsCheckpoints.ResetAfterDestroy();
			m_VansVKLogicDevice = VK_NULL_HANDLE;
		}
		return true;
	}

	bool VansVKDevice::DestroyVulkanInstance()
	{
		if (m_VansVKInstance)
		{
			VansGraphics::vkDestroyInstance(m_VansVKInstance, nullptr);
			m_VansVKInstance = VK_NULL_HANDLE;
		}
		return true;
	}

	bool VansVKDevice::PrepareVulkanSurface(bool allowStreamline)
	{
		if (!LoadVulkanLibrary(allowStreamline, HasWindowPresentation() && m_StartupResources.dlssFrameGeneration) ||
			!LoadVulkanExportedFunction() || !LoadVulkanGlobalLevelFunctions())
			return false;
		std::vector<char const*> desired_instance_extrensions =
		{
			VK_KHR_SURFACE_EXTENSION_NAME,
#ifdef VK_USE_PLATFORM_WIN32_KHR
			VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#elif defined VK_USE_PLATFORM_XCB_KHR
			VK_KHR_XCB_SURFACE_EXTENSION_NAME,
#elif defined VK_USE_PLATFORM_XLIB_KHR
			VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#endif
#ifdef _DEBUG
			VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
#endif
		};

		if (m_RequirePresentCompletion)
		{
			desired_instance_extrensions.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
			desired_instance_extrensions.push_back(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
		}

		if (!CreateVulkanInstance(desired_instance_extrensions) ||
			!LoadVulkanInstanceLevelFunctions(m_VansVKInstance) ||
			!LoadVulkanInstanceLevelFunctionFromExtension(m_VansVKInstance, desired_instance_extrensions))
			return false;

#ifdef _DEBUG
		SetupDebugMessenger();
#endif

		if (!m_NativeWindowProvider)
		{
			VANS_LOG_ERROR("Vulkan surface creation failed: native window provider is null");
			return false;
		}

		if (!m_VansVKSurface.CreateVulkanPresentSurface(
			m_VansVKInstance,
			static_cast<GLFWwindow*>(m_NativeWindowProvider->GetNativeWindowHandle())))
		{
			return false;
		}

#ifdef _WIN32
		VansRenderDocCapture::Get().BindVulkanWindow(
			static_cast<void*>(m_VansVKInstance),
			static_cast<void*>(glfwGetWin32Window(
				static_cast<GLFWwindow*>(m_NativeWindowProvider->GetNativeWindowHandle()))));
#endif

		return true;
	}

	bool VansVKDevice::VulkanSetUp()
	{
		// Configure an injected RenderDoc before the first Vulkan instance.
		VansRenderDocCapture::Get().Initialize();
		for (bool allowStreamline : {true, false})
		{
			if (!PrepareVulkanSurface(allowStreamline))
				return false;
			bool extensionRejected = false;
			if (CreateVulkanLogicDevice(extensionRejected))
				break;

			// An interposer can require extensions absent from the engine's request.
			// Exhaust both device passes first. Never mix dispatch tables or reuse the surface.
			const bool retry = allowStreamline && extensionRejected && VansStreamlineRuntime::Get().IsInitialized();
			VulkanDestroy();
			if (!retry)
			{
				VANS_LOG_ERROR("[Vulkan] No compatible Vulkan 1.2 device for the active surface");
				return false;
			}
			VANS_LOG_WARN("[Vulkan] Required extension rejected with Streamline, retrying the system loader");
		}
		VansStreamlineRuntime::Get().RefreshDeviceCapabilities(m_VansVKPhysicalDevice);

		// Pipeline cache persistence is an optional optimization. Failure must not
		// prevent the editor or a packaged build from starting.
		if (!m_PipelineCacheService.Initialize(m_VansVKPhysicalDevice, m_VansVKLogicDevice))
		{
			VANS_LOG_WARN("[PipelineCache] Persistent cache disabled for this run");
		}

		if (HasWindowPresentation())
		{
			int width = 0, height = 0;
			glfwGetFramebufferSize(static_cast<GLFWwindow*>(m_NativeWindowProvider->GetNativeWindowHandle()), &width, &height);
			if (width <= 0 || height <= 0 || !m_VansVKSurface.CreateVulkanSwapChain(
				m_VansVKPhysicalDevice, m_VansVKLogicDevice, {uint32_t(width), uint32_t(height)}))
			{
				VulkanDestroy();
				return false;
			}
		}

		if (!InitVulkanLogicDevice())
		{
			// 完整初始化标记尚未发布，析构不会接管已创建的 Vulkan/SDK 资源。
			VulkanDestroy();
			return false;
		}

		return true;
	}

	#ifdef _DEBUG
	VkDebugUtilsMessengerCreateInfoEXT VansVKDevice::MakeDebugMessengerCreateInfo()
	{
		VkDebugUtilsMessengerCreateInfoEXT createInfo{};
		createInfo.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		createInfo.messageSeverity =
			VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		createInfo.messageType =
			VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
			VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		// Use OutputDebugStringA – safe to call from any context including inside
		// a Vulkan API call. Avoid engine logger here to prevent re-entrancy.
		createInfo.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT severity,
			VkDebugUtilsMessageTypeFlagsEXT,
			const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
			void*) -> VkBool32
		{
			// Skip benign layer-naming warnings (e.g. NVIDIA GPU Trace layer)
			if (pCallbackData->pMessageIdName &&
				strcmp(pCallbackData->pMessageIdName, "Loader Message") == 0 &&
				strstr(pCallbackData->pMessage, "does not conform to naming standard"))
			{
				return VK_FALSE;
			}
			const char* prefix = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
				? "[VK ERROR] " : "[VK WARN]  ";
			OutputDebugStringA(prefix);
			OutputDebugStringA(pCallbackData->pMessage);
			OutputDebugStringA("\n");
			return VK_FALSE;
		};
		return createInfo;
	}

	bool VansVKDevice::SetupDebugMessenger()
	{
		VkDebugUtilsMessengerCreateInfoEXT createInfo = MakeDebugMessengerCreateInfo();
		VkResult result = VansGraphics::vkCreateDebugUtilsMessengerEXT(m_VansVKInstance, &createInfo, nullptr, &m_DebugMessenger);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_WARN("Could not create debug utils messenger. Validation output will be unavailable.");
			return false;
		}
		VANS_LOG("Vulkan validation layer debug messenger created.");
		return true;
	}

	void VansVKDevice::DestroyDebugMessenger()
	{
		if (m_DebugMessenger != VK_NULL_HANDLE)
		{
			VansGraphics::vkDestroyDebugUtilsMessengerEXT(m_VansVKInstance, m_DebugMessenger, nullptr);
			m_DebugMessenger = VK_NULL_HANDLE;
		}
	}
	#endif

	bool VansVKDevice::VulkanDestroy()
	{
		if (m_VansVKLogicDevice)
		{
			ReleaseFrameGenerationAtIdle();
			DrainDeferredDeletesAfterDeviceIdle();
	        if (m_TransparencyCapture.GetLayout() || m_TransparencyCapture.GetMeasurementLayout() ||
	            m_TransparencyResolve.layout || m_TransparencyResolve.backgroundLayout || m_TemporalSurface.HasResources())
	            DestroyTransparencyResources();
			// Normal shutdown already released these on the render thread. Keep this
			// idempotent fallback for construction failures before RenderThread startup.
			CleanupUpscalerResources();
		}
		{
			m_VansVKSurface.DestroyVulkanSwapChain(m_VansVKLogicDevice);
			m_VansVKSurface.DestroyVulkanPresentSurface(m_VansVKInstance);
		}
		VansStreamlineRuntime::Get().ShutdownBeforeVulkan();
		if (m_VansVKLogicDevice) DestroyVulkanLogicDevice();
#ifdef _DEBUG
		DestroyDebugMessenger();
#endif
		DestroyVulkanInstance();
		UnloadVulkanLibrary();
		return true;
	}
}
