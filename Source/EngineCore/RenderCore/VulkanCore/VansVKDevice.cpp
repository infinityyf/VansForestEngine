#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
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
#include "../VansRenderBootstrapSettings.h"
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
		VansPresentationMode presentationMode, bool requirePresentCompletion)
	{
		m_PresentationMode = presentationMode;
		m_RequirePresentCompletion = requirePresentCompletion;
		m_RenderWidth = resolution.width;
		m_RenderHeight = resolution.height;
		m_GraphicsAPI = GRAPHICS_API::VULKAN;
		m_NativeWindowProvider = nativeWindowProvider;
		m_VulkanInitialized = VulkanSetUp(resolution);
	}

	VansVKDevice::~VansVKDevice()
	{
		m_GraphicsAPI = GRAPHICS_API::INVALIDE;
		if (m_VulkanInitialized) VulkanDestroy();
	}

	void VansVKDevice::SetTextureStreamingIO(std::shared_ptr<Vans::VansAsyncIO> io)
	{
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
				*m_TextureStreamingIO);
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

	std::vector<const char*> RayTracingDeviceExtensions =
	{
		VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
		VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
		VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
		VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
	};

	//get call avaliable extensions
	bool VansVKDevice::CheckAvaliableInstanceExtensions(std::vector<VkExtensionProperties>& available_extensions)
	{
		uint32_t extensions_count = 0;
		VkResult result = VK_SUCCESS;
		result = VansGraphics::vkEnumerateInstanceExtensionProperties(nullptr, &extensions_count, nullptr);
		if ((result != VK_SUCCESS) || (extensions_count == 0))
		{
			VANS_LOG_ERROR("Could not get the number of Instance extensions.");
			return false;
		}

		available_extensions.resize(extensions_count);
		result = VansGraphics::vkEnumerateInstanceExtensionProperties(nullptr, &extensions_count, &available_extensions[0]);
		if ((result != VK_SUCCESS) || (extensions_count == 0))
		{
			VANS_LOG_ERROR("Could not enumerate Instance extensions.");
			return false;
		}
		return true;
	}

	bool VansVKDevice::CheckAvaliableInstanceLayer(std::vector<VkLayerProperties>& available_layers)
	{
		uint32_t layer_count;
		VkResult result = VK_SUCCESS;
		result = VansGraphics::vkEnumerateInstanceLayerProperties(&layer_count, nullptr);
		if ((result != VK_SUCCESS) || (layer_count == 0))
		{
			VANS_LOG_ERROR("Could not get the number of Instance layers.");
			return false;
		}
		available_layers.resize(layer_count);
		result = VansGraphics::vkEnumerateInstanceLayerProperties(&layer_count, available_layers.data());
		if ((result != VK_SUCCESS) || (layer_count == 0))
		{
			VANS_LOG_ERROR("Could not enumerate Instance extensions.");
			return false;
		}
		return true;
	}

	bool VansVKDevice::IsExtensionSupported(const std::vector<VkExtensionProperties>& available_extensions, char const* desire_extension)
	{
		for (auto& extension : available_extensions)
		{
			if (strcmp(extension.extensionName, desire_extension) == 0)
			{
				VANS_LOG("Extension named '" << desire_extension << "' is supported.");
				return true;
			}
		}
		VANS_LOG_WARN("Extension named '" << desire_extension << "' is not supported.");
		return false;
	}

	bool VansVKDevice::IsLayersSupported(const std::vector<VkLayerProperties>& available_layers, char const* desire_layer)
	{
		for (auto& layer : available_layers)
		{
			if (strcmp(layer.layerName, desire_layer) == 0)
			{
				VANS_LOG("Layer named '" << desire_layer << "' is supported.");
				return true;
			}
		}
		VANS_LOG_WARN("Layer named '" << desire_layer << "' is not supported.");
		return false;
	}

	void VansVKDevice::RequestDeviceQueue(uint32_t queue_family_index, uint32_t queue_index, VkQueue& queue)
	{
		VansGraphics::vkGetDeviceQueue(m_VansVKLogicDevice, queue_family_index, queue_index, &queue);
	}

	bool VansVKDevice::CheckAvaliableDeviceExtensions(VkPhysicalDevice device, std::vector<VkExtensionProperties>& available_extensions)
	{
		uint32_t extensions_count = 0;
		VkResult result = VK_SUCCESS;
		result = VansGraphics::vkEnumerateDeviceExtensionProperties(device, nullptr, &extensions_count, nullptr);
		if ((result != VK_SUCCESS) || (extensions_count == 0))
		{
			VANS_LOG_ERROR("Could not get the number of device extensions.");
			return false;
		}


		available_extensions.resize(extensions_count);
		result = VansGraphics::vkEnumerateDeviceExtensionProperties(device, nullptr, &extensions_count, &available_extensions[0]);
		if ((result != VK_SUCCESS) || (extensions_count == 0))
		{
			VANS_LOG_ERROR("Could not enumerate device extensions.");
			return false;
		}
		return true;
	}

	bool VansVKDevice::CheckAvalialeDeviceQueue(VkPhysicalDevice device, uint32_t& queue_family_index, VkQueueFlags desired_capabilty)
	{

		//check queue famliy
		uint32_t queue_families_count = 0;
		VansGraphics::vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_families_count, nullptr);
		if (queue_families_count == 0)
		{
			VANS_LOG_ERROR("Could not get the number of queue families.");
			return false;
		}

		std::vector<VkQueueFamilyProperties> queue_families;
		queue_families.resize(queue_families_count);
		VansGraphics::vkGetPhysicalDeviceQueueFamilyProperties(device, &queue_families_count, &queue_families[0]);
		if (queue_families_count == 0)
		{
			VANS_LOG_ERROR("Could not acquire properties of queue families.");
			return false;
		}

		auto queueSupportsDesiredCapability = [&](uint32_t index)
		{
			if (queue_families[index].queueCount == 0)
			{
				return false;
			}

			if ((queue_families[index].queueFlags & desired_capabilty) != desired_capabilty)
			{
				return false;
			}

			if ((desired_capabilty & VK_QUEUE_GRAPHICS_BIT) != 0)
			{
				VkBool32 present_surface_support = VK_FALSE;
				VkResult result = VansGraphics::vkGetPhysicalDeviceSurfaceSupportKHR(device, index, m_VansVKSurface.m_VansVKPresentSurface, &present_surface_support);
				if (result != VK_SUCCESS || present_surface_support != VK_TRUE)
				{
					return false;
				}
			}

			return true;
		};

		// Prefer a dedicated compute family (different from graphics family) when requesting compute.
		if ((desired_capabilty & VK_QUEUE_COMPUTE_BIT) != 0)
		{
			for (uint32_t index = 0; index < static_cast<uint32_t>(queue_families.size()); ++index)
			{
				if (!queueSupportsDesiredCapability(index))
				{
					continue;
				}

				if (index != m_GraphicsQueueFamilyIndex)
				{
					queue_family_index = index;
					return true;
				}
			}
		}

		// Fallback: pick the first valid family.
		for (uint32_t index = 0; index < static_cast<uint32_t>(queue_families.size()); ++index)
		{
			if (!queueSupportsDesiredCapability(index))
			{
				continue;
			}

			queue_family_index = index;
			return true;
		}
		return false;
	}

	bool VansVKDevice::CheckPhysicDeviceFeature(VkPhysicalDevice device, bool rayQueryExtension)
	{
		// Vulkan 1.1/1.2 promoted features must be requested through the versioned
		// feature structs only. Chaining their legacy extension structs alongside
		// VkPhysicalDeviceVulkan12Features is invalid and can corrupt driver state.
		m_DeviceFeatures2 = {};
		m_Features11 = {};
		m_Features12 = {};
        m_RayQueryFeature = {};
        m_RayQueryFeature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
		m_Features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		m_Features12.pNext = nullptr;

		m_Features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
		m_Features11.pNext = &m_Features12;

		if (kVansRenderBootstrapSettings.requestRayTracing)
		{
			m_RaytracingFeature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
			m_RaytracingFeature.pNext = rayQueryExtension ? &m_RayQueryFeature : nullptr;

			m_AcceralteFeature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
			m_AcceralteFeature.pNext = &m_RaytracingFeature;

			m_Features12.pNext = &m_AcceralteFeature;
		}

		m_DeviceFeatures2.pNext = &m_Features11;
		m_DeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;


		m_AccelerationProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
		m_AccelerationProps.pNext = nullptr;

		m_RayTracingProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
		m_RayTracingProperties.pNext = &m_AccelerationProps;

		m_DeviceProperties2.pNext = &m_RayTracingProperties;
		m_DeviceProperties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		//set the feature we need for create device
		VansGraphics::vkGetPhysicalDeviceFeatures2(device, &m_DeviceFeatures2);
		VansGraphics::vkGetPhysicalDeviceProperties2(device, &m_DeviceProperties2);
		// Keep the legacy core-properties accessor in sync with the Properties2 query.
		// Several systems use GetDeviceProperties() for Vulkan limits such as buffer
		// alignment and cubemap-array capacity.
		m_DeviceProperties = m_DeviceProperties2.properties;
		return true;
	}

	bool VansVKDevice::WaitForDevice()
	{
		VkResult result = VansGraphics::vkDeviceWaitIdle(m_VansVKLogicDevice);
		if (VK_SUCCESS != result)
		{
			m_DeviceLost = m_DeviceLost || result == VK_ERROR_DEVICE_LOST;
			VANS_LOG_ERROR("Waiting on a device failed.");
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
		const bool enabled = m_AsyncComputeRequested && m_QueueCapabilities.SupportsAsyncCompute();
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

	VkDeviceAddress VansVKDevice::GetBufferAddress(VkBufferDeviceAddressInfo* bufferInfo)
	{
		return VansGraphics::vkGetBufferDeviceAddressKHR(m_VansVKLogicDevice, bufferInfo);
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
			m_Features12.hostQueryReset == VK_TRUE,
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

	bool VansVKDevice::PrepareVulkanLibrary()
	{
		if (!LoadVulkanLibrary())
		{
			return false;
		}
		if (!LoadVulkanExportedFunction())
		{
			return false;
		}
		if (!LoadVulkanGlobalLevelFunctions())
		{
			return false;
		}


		return true;
	}

	bool VansVKDevice::CreateVulkanInstance(std::vector<char const*>& desired_extensions, std::vector<char const*>& desired_layers)
	{
		uint32_t apiVersion = 0;
		VansGraphics::vkEnumerateInstanceVersion(&apiVersion);
		VANS_LOG("Vulkan API version: " << VK_VERSION_MAJOR(apiVersion) << "." << VK_VERSION_MINOR(apiVersion) << "." << VK_VERSION_PATCH(apiVersion));

		std::vector<VkExtensionProperties> available_extensions;
		if (!CheckAvaliableInstanceExtensions(available_extensions))
		{
			return false;
		}

		for (auto& extension : desired_extensions)
		{
			if (!IsExtensionSupported(available_extensions, extension))
			{
				return false;
			}
		}

#ifndef _DEBUG
		// GPU capture labels are metadata, independent of validation layers.
		// A driver without debug-utils must still run the Release renderer.
		for (const VkExtensionProperties& extension : available_extensions)
		{
			if (std::strcmp(extension.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0)
			{
				desired_extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
				break;
			}
		}
#endif

		//检查layers
		std::vector<VkLayerProperties> avaliable_layers;
		if (!CheckAvaliableInstanceLayer(avaliable_layers))
		{
			return false;
		}

		for (auto& layer : desired_layers)
		{
			if (!IsLayersSupported(avaliable_layers, layer))
			{
				return false;
			}
		}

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
			 static_cast<uint32_t>(desired_layers.size()),
			 desired_layers.size() > 0 ? &desired_layers[0] : nullptr,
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
		if ((result != VK_SUCCESS) || (m_VansVKInstance == VK_NULL_HANDLE))
		{
			VANS_LOG_ERROR("Could not create Vulkan Instance.");
			return false;
		}
		return true;
	}

	bool VansVKDevice::CreateVulkanLogicDevice(std::vector<char const*>& desired_extensions)
	{
		m_PresentCompletionEnabled = false;
		if (m_RequirePresentCompletion)
			desired_extensions.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
		m_CalibratedTimestampsEnabled = false;
		uint32_t devices_count = 0;
		VkResult result = VK_SUCCESS;
		result = VansGraphics::vkEnumeratePhysicalDevices(m_VansVKInstance, &devices_count, nullptr);
		if ((result != VK_SUCCESS) || (devices_count == 0))
		{
			VANS_LOG_ERROR("Could not get the number of available physical devices.");
			return false;
		}

		std::vector<VkPhysicalDevice> available_devices;
		available_devices.resize(devices_count);
		result = VansGraphics::vkEnumeratePhysicalDevices(m_VansVKInstance, &devices_count, &available_devices[0]);
		if ((result != VK_SUCCESS) || (devices_count == 0))
		{
			VANS_LOG_ERROR("Could not enumerate physical devices.");
			return false;
		}

		//select desire device
		for (auto& device : available_devices)
		{
			//check device extension
			std::vector<VkExtensionProperties> available_extensions;
			if (!CheckAvaliableDeviceExtensions(device, available_extensions))
			{
				continue;
			}

			bool allExtensionsSupport = true;
			for (auto& extension : desired_extensions)
			{
				if (!IsExtensionSupported(available_extensions, extension))
				{
					allExtensionsSupport = false;
					break;
				}
			}
			if (!allExtensionsSupport)
			{
				continue;
			}


			// 按宿主显式请求启用呈现完成栅栏；默认设备路径不增加扩展要求。
			VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT};
			if (m_RequirePresentCompletion)
			{
				VkPhysicalDeviceFeatures2 available{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
				available.pNext = &maintenance;
				vkGetPhysicalDeviceFeatures2(device, &available);
				if (!maintenance.swapchainMaintenance1) continue;
				maintenance.pNext = &m_DeviceFeatures2;
			}

			//check feature
			if (!CheckPhysicDeviceFeature(device, IsExtensionSupported(available_extensions, VK_KHR_RAY_QUERY_EXTENSION_NAME)))
			{
				continue;
			}

			//check queuefamily type support
			if (!CheckAvalialeDeviceQueue(device, m_GraphicsQueueFamilyIndex, VK_QUEUE_GRAPHICS_BIT| VK_QUEUE_COMPUTE_BIT))
			{
				continue;
			}

			if (!CheckAvalialeDeviceQueue(device, m_ComputeQueueFamilyIndex, VK_QUEUE_COMPUTE_BIT))
			{
				continue;
			}

			m_SharingQueueFamilyIndices.clear();
			m_SharingQueueFamilyIndices.push_back(m_GraphicsQueueFamilyIndex);
			if (m_ComputeQueueFamilyIndex != m_GraphicsQueueFamilyIndex)
			{
				m_SharingQueueFamilyIndices.push_back(m_ComputeQueueFamilyIndex);
			}
			// Ordinary buffers/images are consumed by graphics and compute queues.
			// The present queue only owns swapchain images and is not selected yet here;
			// adding it used to append an uninitialized family index to every resource.

			// Record every queue family required by the renderer.
			std::vector<QueueInfo> queue_infos;
			queue_infos.push_back({ m_GraphicsQueueFamilyIndex, { 1.0f } });
			if (m_GraphicsQueueFamilyIndex != m_ComputeQueueFamilyIndex)
			{
				queue_infos.push_back({ m_ComputeQueueFamilyIndex, { 1.0f } });
			}

			m_VansVKPhysicalDevice = device;
			VkPhysicalDeviceProperties selectedProperties{};
			VansGraphics::vkGetPhysicalDeviceProperties(device, &selectedProperties);
			//create queue
			std::vector<VkDeviceQueueCreateInfo> queue_create_infos;
			for (auto& info : queue_infos)
			{
				queue_create_infos.push_back(
				{
					VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
					nullptr,
					0,
					info.FamilyIndex,
					static_cast<uint32_t>(info.Priorities.size()),
					info.Priorities.size() > 0 ? &info.Priorities[0] : nullptr
				});
			};

			// Timestamp queries are comparable across submissions only when a
			// calibrated timestamps extension is enabled on this logical device.
			std::vector<char const*> enabled_extensions = desired_extensions;
            if (SupportsRayQuery())
                enabled_extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
			bool memoryBudgetEnabled = IsExtensionSupported(available_extensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
			if (memoryBudgetEnabled)
				enabled_extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
			const char* calibratedExtension = nullptr;
#if VANS_PROFILER_ENABLED
			if (IsExtensionSupported(available_extensions, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
				calibratedExtension = VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
			else if (IsExtensionSupported(available_extensions, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME))
				calibratedExtension = VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
#endif
			if (calibratedExtension != nullptr)
				enabled_extensions.push_back(calibratedExtension);

			//create logical device
			VkDeviceCreateInfo device_create_info =
			{
				 VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
				 m_RequirePresentCompletion ? static_cast<void*>(&maintenance) : static_cast<void*>(&m_DeviceFeatures2),
				 0,
				 static_cast<uint32_t>(queue_create_infos.size()),
				 queue_create_infos.size() > 0 ? &queue_create_infos[0] : nullptr,
				 0,
				 nullptr,
				 static_cast<uint32_t>(enabled_extensions.size()),
				 enabled_extensions.empty() ? nullptr : enabled_extensions.data(),
				 nullptr
			};

			m_VansVKLogicDevice = VK_NULL_HANDLE;
			VkResult result = VansGraphics::vkCreateDevice(device, &device_create_info, nullptr, &m_VansVKLogicDevice);
			if ((result != VK_SUCCESS || m_VansVKLogicDevice == VK_NULL_HANDLE) &&
				enabled_extensions.size() > desired_extensions.size())
			{
				enabled_extensions.resize(desired_extensions.size());
                m_RayQueryFeature.rayQuery = VK_FALSE;
                m_RaytracingFeature.pNext = nullptr;
				device_create_info.enabledExtensionCount = static_cast<uint32_t>(enabled_extensions.size());
				device_create_info.ppEnabledExtensionNames = enabled_extensions.data();
				m_VansVKLogicDevice = VK_NULL_HANDLE;
				result = VansGraphics::vkCreateDevice(device, &device_create_info, nullptr, &m_VansVKLogicDevice);
				calibratedExtension = nullptr;
				memoryBudgetEnabled = false;
			}
			if ((result != VK_SUCCESS) || (m_VansVKLogicDevice == VK_NULL_HANDLE))
			{
				VANS_LOG_WARN("[VansVKDevice] Could not create logical device for "
					<< selectedProperties.deviceName << " (VkResult=" << result
					<< "); trying the next compatible physical device.");
				m_VansVKLogicDevice = VK_NULL_HANDLE;
				continue;
			}

			m_CalibratedTimestampsEnabled = calibratedExtension != nullptr;
			m_MemoryBudgetEnabled = memoryBudgetEnabled;
			m_PresentCompletionEnabled = m_RequirePresentCompletion;
			VANS_LOG("[VansVKDevice] Selected physical device: " << selectedProperties.deviceName);
			return true;
		}
		m_VansVKPhysicalDevice = VK_NULL_HANDLE;
		VANS_LOG_ERROR("Could not create a logical device on any compatible physical device.");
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
		if (m_Features12.timelineSemaphore == VK_TRUE &&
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
		if (!VansVKMemoryAllocator::Get().Initialize(*this, VK_API_VERSION_1_2, m_MemoryBudgetEnabled))
		{
			VANS_LOG_ERROR("Failed to initialize VMA allocator.");
			return false;
		}
		VansVKDescriptorManager::GetInstance()->BindDevice(m_VansVKPhysicalDevice, m_VansVKLogicDevice, m_MaintenanceGraphicsCommandBuffer.GetVKCommandBuffer());
		VansVKDescriptorManager::GetInstance()->CreateDescriptorPool(true);

        // 这里只做 CPU 写入和 transfer source，不创建未使用的 shader texel view；让 VMA 按真实访问选择上传内存。
		if (!m_StageBuffer.CreatVulkanBuffer(m_VansVKLogicDevice, 1024 * 1024 * 512, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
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
		m_SceneRenderResourcesPrepared.store(false, std::memory_order_release);
		m_ProjectRenderPassRuntime.ShutdownAtIdle();
		m_RenderTextureCatalog.Clear();
		m_PunctualShadowPreview.ReleaseAtIdle();
		m_Hair.ReleaseLightingAtIdle();
		m_GTAO.ReleaseAtIdle();
		m_GIReceiverVisibility.Destroy(m_VansVKLogicDevice);
		m_SSGI.Destroy(m_VansVKLogicDevice);
		m_AmbientSkyCache.Destroy(m_VansVKLogicDevice);
		m_SSR.ReleaseAtIdle(m_VansVKLogicDevice);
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
			WaitForDevice();
			VANS_LOG("[VansVKDevice] Shutdown stage: logic-device idle");
			for (VansFrameContextRingSlot& slot : m_FrameContextRingSlots)
			{
				slot.submitGraph.Shutdown();
				slot.projectPreludeSubmit.Shutdown();
			}
			m_MainCameraVisibilityState.ReleaseHiZCullPassAtIdle();
			ReleaseSceneRenderResourcesAtIdle();
			m_ReflectionProbeUpload.reset();
			ClearTextureStreamingAtIdle();
			m_FrameQueueTimelines.Shutdown();
			VANS_LOG("[VansVKDevice] Shutdown stage: submit orchestrator released");
			// Persist cache entries before shader-owned pipeline objects are released.
			m_PipelineCacheService.Flush(VansPipelineCacheFlushReason::Shutdown);
			VANS_LOG("[VansVKDevice] Shutdown stage: pipeline cache flushed");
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
		m_PipelineCacheService.Shutdown();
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

	bool VansVKDevice::VulkanSetUp(VkExtent2D resolution)
	{
		// This is intentionally optional. When launched normally there is no
		// RenderDoc dependency; when RenderDoc injected its DLL, configure its API
		// before creating the Vulkan instance.
		VansRenderDocCapture::Get().Initialize();

		if (!PrepareVulkanLibrary())
		{
			return false;
		}

		std::vector<char const*> desired_instance_extrensions =
		{
			VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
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

		std::vector<char const*> desired_instance_layers =
		{
		};

		// RenderDoc's Vulkan layer is injected by RenderDoc itself. Requiring
		// VK_LAYER_RENDERDOC_Capture here makes ordinary debug launches fail on
		// machines without RenderDoc and incorrectly disables capture with RT on.

		if (!CreateVulkanInstance(desired_instance_extrensions, desired_instance_layers))
		{
			return false;
		}

		if (!LoadVulkanInstanceLevelFunctions(m_VansVKInstance))
		{
			return false;
		}

		if (!LoadVulkanInstanceLevelFunctionFromExtension(m_VansVKInstance, desired_instance_extrensions))
		{
			return false;
		}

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

		std::vector<char const*> desired_device_extrensions =
		{
			VK_KHR_SWAPCHAIN_EXTENSION_NAME,
			VK_KHR_MAINTENANCE1_EXTENSION_NAME,
			VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
			VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
		};

		if (kVansRenderBootstrapSettings.requestRayTracing)
		{
			desired_device_extrensions.insert(desired_device_extrensions.end(), RayTracingDeviceExtensions.begin(), RayTracingDeviceExtensions.end());
		}

		if (!CreateVulkanLogicDevice(desired_device_extrensions))
		{
			return false;
		}

		if (!LoadVulkanDeviceLevelFunctions(m_VansVKLogicDevice))
		{
			return false;
		}

		if (!LoadVulkanDeviceLevelFunctionFromExtension(m_VansVKLogicDevice, desired_device_extrensions))
		{
			return false;
		}
		VansStreamlineRuntime::Get().RefreshDeviceCapabilities(m_VansVKPhysicalDevice);

		// Pipeline cache persistence is an optional optimization. Failure must not
		// prevent the editor or a packaged build from starting.
		if (!m_PipelineCacheService.Initialize(m_VansVKPhysicalDevice, m_VansVKLogicDevice))
		{
			VANS_LOG_WARN("[PipelineCache] Persistent cache disabled for this run");
		}

		if (HasWindowPresentation() &&
			!m_VansVKSurface.CreateVulkanSwapChain(m_VansVKPhysicalDevice, m_VansVKLogicDevice))
		{
			return false;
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
		DrainDeferredDeletesAfterDeviceIdle();
        if (m_TransparencyCapture.GetLayout() || m_TransparencyCapture.GetMeasurementLayout() ||
            m_TransparencyResolve.layout || m_TemporalSurface.HasResources())
            DestroyTransparencyResources();
		// Normal shutdown already released these on the render thread. Keep this
		// idempotent fallback for construction failures before RenderThread startup.
		CleanupUpscalerResources();
		VansStreamlineRuntime::Get().ShutdownBeforeVulkan();
		{
			m_VansVKSurface.DestroyVulkanSwapChain(m_VansVKLogicDevice);
			m_VansVKSurface.DestroyVulkanPresentSurface(m_VansVKInstance);
		}
		DestroyVulkanLogicDevice();
#ifdef _DEBUG
		DestroyDebugMessenger();
#endif
		DestroyVulkanInstance();
		UnloadVulkanLibrary();
		return true;
	}
}
