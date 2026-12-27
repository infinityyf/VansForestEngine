#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include "../../Util/VansLog.h"

// VMA implementation lives ONLY in this translation unit.
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS  0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_VULKAN_VERSION           1002000  // Vulkan 1.2

// Disable VMA's default assert / debug log noise; route to our logger.
#ifdef _DEBUG
	#define VMA_DEBUG_LOG_FORMAT(format, ...) do { } while (0)
#endif

#include "vk_mem_alloc.h"

#include "VansVKMemoryAllocator.h"
#include <cassert>
#include "../VansRenderDiagnostics.h"
#include <cstring>

namespace VansGraphics
{
	VansVKMemoryAllocator& VansVKMemoryAllocator::Get()
	{
		static VansVKMemoryAllocator instance;
		return instance;
	}

	bool VansVKMemoryAllocator::Initialize(VansVKDevice& device, uint32_t apiVersion, bool memoryBudgetEnabled, uint32_t blockMiB)
	{
		if (m_Allocator != nullptr)
		{
			VANS_LOG_ERROR("[VMA] Initialize called twice.");
			return false;
		}
		m_Device = &device;

		// Provide the two entry-point loaders. VMA will resolve every other
		// Vulkan function on its own (DYNAMIC_VULKAN_FUNCTIONS = 1).
		// NOTE: the project loads Vulkan dynamically; the function pointers
		// live in the VansGraphics namespace, not at global scope.
		VmaVulkanFunctions vkFns{};
		vkFns.vkGetInstanceProcAddr = VansGraphics::vkGetInstanceProcAddr;
		vkFns.vkGetDeviceProcAddr   = VansGraphics::vkGetDeviceProcAddr;

		VmaAllocatorCreateInfo info{};
		info.vulkanApiVersion = apiVersion;
		info.physicalDevice   = device.GetPhysicalDevice();
		info.device           = device.GetLogicDevice();
		info.instance         = device.GetInstance();
		info.pVulkanFunctions = &vkFns;
		// Bound unused tails in large-heap blocks under texture-heavy scene residency.
		info.preferredLargeHeapBlockSize = VkDeviceSize(blockMiB) << 20;
    info.flags = device.SupportsRayTracing() ? VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT : 0u;
		if (memoryBudgetEnabled)
			info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;

		VkResult result = vmaCreateAllocator(&info, &m_Allocator);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaCreateAllocator failed: " << result);
			m_Allocator = nullptr;
			return false;
		}
		m_FrameIndex = 0;
		VANS_LOG("[VMA] allocator initialized (apiVersion=1.2, BDA + dedicated allocation enabled), heapBudget="
			<< (memoryBudgetEnabled ? "driver" : "estimated"));
		return true;
	}

	void VansVKMemoryAllocator::BeginFrame()
	{
		if (m_Allocator)
			vmaSetCurrentFrameIndex(m_Allocator, ++m_FrameIndex);
	}

	VansVKHeapBudget VansVKMemoryAllocator::QueryLargestDeviceLocalHeap() const
	{
		if (!m_Allocator)
			return {};
		const VkPhysicalDeviceMemoryProperties* properties = nullptr;
		vmaGetMemoryProperties(m_Allocator, &properties);
		VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
		vmaGetHeapBudgets(m_Allocator, budgets);
		VansVKHeapBudget result;
		for (uint32_t heap = 0; heap < properties->memoryHeapCount; ++heap)
		{
			const auto& budget = budgets[heap];
			if ((properties->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && budget.budget > result.budget)
				result = {budget.budget, budget.usage, budget.statistics.blockBytes, budget.statistics.allocationBytes};
		}
		return result;
	}

	void VansVKMemoryAllocator::Shutdown()
	{
		if (m_Allocator == nullptr)
		{
			return;
		}
		LogMemoryStats();
		vmaDestroyAllocator(m_Allocator);
		m_Allocator = nullptr;
		m_Device    = nullptr;
	}

	// Translates VansMemoryUsage to a (VmaMemoryUsage, VmaAllocationCreateFlags) pair.
	static void TranslateUsage(VansMemoryUsage usage,
	                           bool needPersistentMap,
	                           VmaMemoryUsage&            outUsage,
	                           VmaAllocationCreateFlags&  outFlags,
	                           VkMemoryPropertyFlags&     outRequired)
	{
		outUsage    = VMA_MEMORY_USAGE_AUTO;
		outFlags    = 0;
		outRequired = 0;

		switch (usage)
		{
		case VansMemoryUsage::GpuOnly:
			outUsage    = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			outRequired = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
			break;

		case VansMemoryUsage::CpuToGpu:
			outUsage = VMA_MEMORY_USAGE_AUTO;
			outFlags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
			break;

		case VansMemoryUsage::GpuToCpu:
			outUsage = VMA_MEMORY_USAGE_AUTO;
			outFlags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
			break;

		case VansMemoryUsage::CpuOnly:
			outUsage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
			outFlags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
			break;

		case VansMemoryUsage::PersistentUpload:
			outUsage = VMA_MEMORY_USAGE_AUTO;
			outFlags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
			         | VMA_ALLOCATION_CREATE_MAPPED_BIT;
			break;
		}

		if (needPersistentMap)
		{
			outFlags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
		}
	}

	bool VansVKMemoryAllocator::CreateBuffer(
		const VkBufferCreateInfo& bufferInfo,
		VansMemoryUsage usage,
		bool needPersistentMap,
		VkBuffer&       outBuffer,
		VmaAllocation&  outAllocation,
		void**          outPersistentPtr)
	{
		if (m_Allocator == nullptr)
		{
			VANS_LOG_ERROR("[VMA] CreateBuffer called before Initialize.");
			return false;
		}

		VmaAllocationCreateInfo allocInfo{};
		TranslateUsage(usage, needPersistentMap,
		               allocInfo.usage, allocInfo.flags, allocInfo.requiredFlags);

		VmaAllocationInfo outInfo{};
		// AS instance arrays and SBT regions have address requirements beyond buffer binding.
		VkDeviceSize alignment = (bufferInfo.usage & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR) ? 16 : 1;
		if (bufferInfo.usage & VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR)
			alignment = std::max<VkDeviceSize>(alignment, m_Device->GetRayTracingProperties().shaderGroupBaseAlignment);
		VkResult result = vmaCreateBufferWithAlignment(
			m_Allocator, &bufferInfo, &allocInfo, alignment,
			&outBuffer, &outAllocation, &outInfo);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaCreateBuffer failed: " << result
			               << " size=" << bufferInfo.size);
			outBuffer     = VK_NULL_HANDLE;
			outAllocation = nullptr;
			return false;
		}

		if (outPersistentPtr != nullptr)
		{
			*outPersistentPtr = outInfo.pMappedData; // may be nullptr if not mapped
		}
		return true;
	}

	void VansVKMemoryAllocator::DestroyBuffer(VkBuffer& buffer, VmaAllocation& allocation)
	{
		if (m_Allocator == nullptr)
		{
			return;
		}
		if ((buffer == VK_NULL_HANDLE) != (allocation == nullptr))
		{
			VANS_LOG_ERROR("[VMA] DestroyBuffer skipped half-initialized handle/allocation pair.");
			assert(false && "VMA buffer and allocation must be destroyed as a valid pair.");
		}
		else if (buffer != VK_NULL_HANDLE && allocation != nullptr)
		{
			vmaDestroyBuffer(m_Allocator, buffer, allocation);
		}
		buffer     = VK_NULL_HANDLE;
		allocation = nullptr;
	}

	bool VansVKMemoryAllocator::CreateImage(
		const VkImageCreateInfo& imageInfo,
		VansMemoryUsage usage,
		bool preferDedicated,
		VkImage&       outImage,
		VmaAllocation& outAllocation,
		VkDeviceSize allocationLimit,
		VkDeviceSize* requiredAllocationBytes,
		VkDeviceSize heapReserveBytes,
		bool* budgetDenied)
	{
		if (requiredAllocationBytes) *requiredAllocationBytes = 0;
		if (budgetDenied) *budgetDenied = false;
		if (m_Allocator == nullptr)
		{
			VANS_LOG_ERROR("[VMA] CreateImage called before Initialize.");
			return false;
		}

		VmaAllocationCreateInfo allocInfo{};
		TranslateUsage(usage, /*needPersistentMap*/ false,
		               allocInfo.usage, allocInfo.flags, allocInfo.requiredFlags);
		if (preferDedicated)
		{
			allocInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
		}

		VkResult result;
		if (allocationLimit == VK_WHOLE_SIZE && !heapReserveBytes)
		{
			result = vmaCreateImage(m_Allocator, &imageInfo, &allocInfo, &outImage, &outAllocation, nullptr);
		}
		else
		{
			if (usage != VansMemoryUsage::GpuOnly) return false;
			// 已创建的 image 走显式内存属性。AUTO 需要 VMA 自行接收 image create info。
			allocInfo.usage = VMA_MEMORY_USAGE_UNKNOWN;
			// 以同一张 VkImage 的原生要求做准入，避免分配后才发现超过硬预算。
			const VkDevice device = m_Device->GetLogicDevice();
			VkImage image = VK_NULL_HANDLE;
			result = vkCreateImage(device, &imageInfo, nullptr, &image);
			if (result == VK_SUCCESS)
			{
				VkMemoryRequirements requirements{};
				vkGetImageMemoryRequirements(device, image, &requirements);
				if (requiredAllocationBytes) *requiredAllocationBytes = requirements.size;
				if (heapReserveBytes)
				{
					const VkPhysicalDeviceMemoryProperties* properties = nullptr;
					vmaGetMemoryProperties(m_Allocator, &properties);
					VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
					vmaGetHeapBudgets(m_Allocator, budgets);
					for (uint32_t type = 0; type < properties->memoryTypeCount; ++type)
					{
						const uint32_t bit = 1u << type;
						const auto& memoryType = properties->memoryTypes[type];
						const auto& heap = budgets[memoryType.heapIndex];
						const auto free = heap.budget > heap.usage ? heap.budget - heap.usage : 0;
						if ((requirements.memoryTypeBits & bit) && (memoryType.propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
							free > heapReserveBytes && requirements.size <= free - heapReserveBytes)
							allocInfo.memoryTypeBits |= bit;
					}
					allocInfo.flags |= VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
				}
				if (requirements.size > allocationLimit || (heapReserveBytes && !allocInfo.memoryTypeBits))
				{
					if (budgetDenied) *budgetDenied = true;
					vkDestroyImage(device, image, nullptr);
					outImage = VK_NULL_HANDLE;
					outAllocation = nullptr;
					return false;
				}
				VmaAllocation allocation = nullptr;
				result = vmaAllocateMemoryForImage(m_Allocator, image, &allocInfo, &allocation, nullptr);
				if (result == VK_SUCCESS) result = vmaBindImageMemory(m_Allocator, allocation, image);
				if (result == VK_SUCCESS)
				{
					outImage = image;
					outAllocation = allocation;
				}
                else
                {
                    vkDestroyImage(device, image, nullptr);
                    if (allocation) vmaFreeMemory(m_Allocator, allocation);
                }
			}
		}
		if (result != VK_SUCCESS)
		{
			if (heapReserveBytes && result == VK_ERROR_OUT_OF_DEVICE_MEMORY && budgetDenied)
				*budgetDenied = true;
			else
				VANS_LOG_ERROR("[VMA] vmaCreateImage failed: " << result
				               << " extent=" << imageInfo.extent.width
				               << "x" << imageInfo.extent.height);
			outImage      = VK_NULL_HANDLE;
			outAllocation = nullptr;
			return false;
		}
		return true;
	}

	void VansVKMemoryAllocator::DestroyImage(VkImage& image, VmaAllocation& allocation)
	{
		if (m_Allocator == nullptr)
		{
			return;
		}
		if ((image == VK_NULL_HANDLE) != (allocation == nullptr))
		{
			VANS_LOG_ERROR("[VMA] DestroyImage skipped half-initialized handle/allocation pair.");
			assert(false && "VMA image and allocation must be destroyed as a valid pair.");
		}
		else if (image != VK_NULL_HANDLE && allocation != nullptr)
		{
			vmaDestroyImage(m_Allocator, image, allocation);
		}
		image      = VK_NULL_HANDLE;
		allocation = nullptr;
	}

	bool VansVKMemoryAllocator::WriteToAllocation(
		VmaAllocation allocation,
		VkDeviceSize  offset,
		VkDeviceSize  size,
		const void*   hostData)
	{
		if (m_Allocator == nullptr || allocation == nullptr || hostData == nullptr)
		{
			return false;
		}
		// vmaCopyMemoryToAllocation handles map/unmap and flush if non-coherent.
		VkResult result = vmaCopyMemoryToAllocation(
			m_Allocator, hostData, allocation, offset, size);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaCopyMemoryToAllocation failed: " << result);
			return false;
		}
		return true;
	}

	void* VansVKMemoryAllocator::MapAllocation(VmaAllocation allocation)
	{
		if (m_Allocator == nullptr || allocation == nullptr)
		{
			return nullptr;
		}
		void* p = nullptr;
		VkResult result = vmaMapMemory(m_Allocator, allocation, &p);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaMapMemory failed: " << result);
			return nullptr;
		}
		return p;
	}

	void VansVKMemoryAllocator::UnmapAllocation(VmaAllocation allocation)
	{
		if (m_Allocator == nullptr || allocation == nullptr)
		{
			return;
		}
		vmaUnmapMemory(m_Allocator, allocation);
	}

	void VansVKMemoryAllocator::FlushAllocation(VmaAllocation allocation, VkDeviceSize offset, VkDeviceSize size)
	{
		if (m_Allocator == nullptr || allocation == nullptr || size == 0)
		{
			return;
		}
		VkResult result = vmaFlushAllocation(m_Allocator, allocation, offset, size);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaFlushAllocation failed: " << result);
		}
	}

	VkResult VansVKMemoryAllocator::InvalidateAllocation(VmaAllocation allocation, VkDeviceSize offset, VkDeviceSize size)
	{
		if (m_Allocator == nullptr || allocation == nullptr || size == 0)
		{
			return VK_ERROR_MEMORY_MAP_FAILED;
		}
		VkResult result = vmaInvalidateAllocation(m_Allocator, allocation, offset, size);
		if (result != VK_SUCCESS)
		{
			VANS_LOG_ERROR("[VMA] vmaInvalidateAllocation failed: " << result);
		}
		return result;
	}

	void* VansVKMemoryAllocator::GetPersistentMappedPtr(VmaAllocation allocation) const
	{
		if (m_Allocator == nullptr || allocation == nullptr)
		{
			return nullptr;
		}
		VmaAllocationInfo info{};
		vmaGetAllocationInfo(m_Allocator, allocation, &info);
		return info.pMappedData;
	}

	VkDeviceSize VansVKMemoryAllocator::GetAllocationSize(VmaAllocation allocation) const
	{
		if (!m_Allocator || !allocation) return 0;
		VmaAllocationInfo info{};
		vmaGetAllocationInfo(m_Allocator, allocation, &info);
		return info.size;
	}

	bool VansVKMemoryAllocator::GetAllocationMemoryProperties(VmaAllocation allocation,
		uint32_t& memoryTypeIndex, VkMemoryPropertyFlags& properties) const
	{
		memoryTypeIndex=UINT32_MAX;properties=0;
		if (!m_Allocator || !allocation) return false;
		VmaAllocationInfo info{};
		vmaGetAllocationInfo(m_Allocator,allocation,&info);
		memoryTypeIndex=info.memoryType;
		vmaGetAllocationMemoryProperties(m_Allocator,allocation,&properties);
		return true;
	}

    std::string VansVKMemoryAllocator::BuildDetailedAllocationMap() const
    {
        if(!m_Allocator)return {};
        char* data=nullptr;
        vmaBuildStatsString(m_Allocator,&data,VK_TRUE);
        const std::string result=data?data:"";
        if(data)vmaFreeStatsString(m_Allocator,data);
        return result;
    }

    void VansVKMemoryAllocator::RecordAllocationOrigin(VmaAllocation allocation, const char* origin)
    {
        static const bool profiling = VansGraphics::RenderDiagnosticOption("FORESTENGINE_GPU_PROFILE_DUMP_DIR") != nullptr;
        if (profiling && origin && *origin)
            SetAllocationDiagnosticName(allocation, (std::string("Origin/") + origin).c_str(), false);
    }

    void VansVKMemoryAllocator::SetAllocationDiagnosticName(VmaAllocation allocation,const char* name,bool overwrite)
    {
        if(!m_Allocator || !allocation)return;
        if(!overwrite)
        {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(m_Allocator,allocation,&info);
            if (info.pName && *info.pName && std::strncmp(info.pName, "Origin/", 7) != 0) return;
        }
        vmaSetAllocationName(m_Allocator,allocation,name);
    }

	VansGpuMemorySnapshot VansVKMemoryAllocator::QueryMemorySnapshot() const
	{
		VansGpuMemorySnapshot snapshot{};
		if (m_Allocator == nullptr)
			return snapshot;

		VmaTotalStatistics stats{};
		vmaCalculateStatistics(m_Allocator, &stats);
		const VkPhysicalDeviceMemoryProperties* memoryProperties = nullptr;
		vmaGetMemoryProperties(m_Allocator, &memoryProperties);
		if (memoryProperties == nullptr)
			return snapshot;

		snapshot.available = true;
		snapshot.allocationCount = stats.total.statistics.allocationCount;
		snapshot.blockCount = stats.total.statistics.blockCount;
		snapshot.allocationBytes = stats.total.statistics.allocationBytes;
		snapshot.blockBytes = stats.total.statistics.blockBytes;
		for (std::uint32_t heapIndex = 0; heapIndex < memoryProperties->memoryHeapCount; ++heapIndex)
		{
			if ((memoryProperties->memoryHeaps[heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0)
				continue;
			const auto& heap = stats.memoryHeap[heapIndex].statistics;
			snapshot.deviceLocalAllocationBytes += heap.allocationBytes;
			snapshot.deviceLocalBlockBytes += heap.blockBytes;
		}
		return snapshot;
	}

	void VansVKMemoryAllocator::LogMemoryStats() const
	{
		const auto snapshot = QueryMemorySnapshot();
		if (!snapshot.available)
			return;
		VANS_LOG("[VMA] stats: blocks=" << snapshot.blockCount
		         << " allocations=" << snapshot.allocationCount
		         << " allocBytes=" << snapshot.allocationBytes
		         << " blockBytes=" << snapshot.blockBytes);
	}
}
