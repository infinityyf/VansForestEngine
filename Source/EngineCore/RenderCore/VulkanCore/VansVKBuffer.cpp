#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKBuffer.h"
#include "VansVKCommandBuffer.h"
#include "VansVKMemoryManager.h"
#include "VansVKMemoryAllocator.h"
#include "../../Util/VansLog.h"
#include <iostream>

VkDeviceSize VansGraphics::VansVKBuffer::GetAllocationSize() const
{
	return VansVKMemoryAllocator::Get().GetAllocationSize(m_VansVKBufferAllocation);
}

void VansGraphics::VansVKBuffer::SetAllocationDiagnosticName(const char* name,bool overwrite) const
{
    VansVKMemoryAllocator::Get().SetAllocationDiagnosticName(m_VansVKBufferAllocation,name,overwrite);
}

bool VansGraphics::VansVKBuffer::GetAllocationMemoryProperties(
    uint32_t& memoryTypeIndex, VkMemoryPropertyFlags& properties) const
{
    return VansVKMemoryAllocator::Get().GetAllocationMemoryProperties(
        m_VansVKBufferAllocation,memoryTypeIndex,properties);
}

namespace
{
	// 根据 CPU 访问方向选择 VMA 策略；读回需要随机读取，不能分配成顺序写入的上传内存。
	VansGraphics::VansMemoryUsage SelectMemoryUsage(
		VkMemoryPropertyFlags props, VkBufferUsageFlags usage)
	{
		const bool deviceLocal = (props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
		const bool hostVisible = (props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;

		if (hostVisible)
		{
			if (props & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
				return VansGraphics::VansMemoryUsage::GpuToCpu;
			// Frequently-updated small buffers (UBO/SSBO) read by the GPU each frame
			// are best served by a persistent mapping.
			const bool persistentCandidate =
				(usage & (VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
				        | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
				        | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT
				        | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT)) != 0
				&& (usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT) == 0;

			return persistentCandidate ? VansGraphics::VansMemoryUsage::PersistentUpload
			                           : VansGraphics::VansMemoryUsage::CpuToGpu;
		}
		(void)deviceLocal;
		return VansGraphics::VansMemoryUsage::GpuOnly;
	}
}

bool VansGraphics::VansVKBuffer::CreatVulkanBuffer(VkDevice& logical_device, VkDeviceSize size, VkFormat format, VkBufferUsageFlags usage, VkMemoryPropertyFlags memory_properties, const char* origin)
{
	m_BufferSize = size;
	m_BufferFormat = format;

	const auto& sharingFamilies = VansVKMemoryManager::GetInstance()->GetSharingQueueFamilyIndices();
	const bool concurrentSharing = sharingFamilies.size() > 1;

	VkBufferCreateInfo buffer_create_info =
	{
		 VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		 nullptr,
		 0,
		 size,
		 usage,
		 concurrentSharing ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
		 concurrentSharing ? static_cast<uint32_t>(sharingFamilies.size()) : 0u,
		 concurrentSharing ? sharingFamilies.data() : nullptr
	};

	const VansMemoryUsage vu = SelectMemoryUsage(memory_properties, usage);
	const bool wantPersistent = (vu == VansMemoryUsage::PersistentUpload);

	if (!VansVKMemoryAllocator::Get().CreateBuffer(
			buffer_create_info, vu, wantPersistent,
			m_VansVKBuffer, m_VansVKBufferAllocation, &m_MappedPtr))
	{
		VANS_LOG_ERROR("Could not create a buffer (VMA).");
		return false;
	}

	VansVKMemoryAllocator::Get().RecordAllocationOrigin(m_VansVKBufferAllocation, origin);

	if ((usage & (VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT)) != 0)
	{
		// Buffer views are only valid/needed for texel buffers. Plain UBO/SSBO
		// descriptors bind VkBuffer directly and large SSBOs may exceed texel view limits.
		VkBufferViewCreateInfo buffer_view_create_info =
		{
			 VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,
			 nullptr,
			 0,
			 m_VansVKBuffer,
			 format,
			 0,
			 size
		};

		VkResult result = VansGraphics::vkCreateBufferView(logical_device, &buffer_view_create_info, nullptr, &m_VansVKBufferView);
		if (VK_SUCCESS != result)
		{
			VANS_LOG_ERROR("Could not creat buffer view.");
			return false;
		}
	}

	return true;
}

void VansGraphics::VansVKBuffer::DestroyVulkanBuffer(VkDevice& logical_device)
{
	// Preserve the allocation and explicit mapping until submitted readers finish.
	// The public wrapper becomes empty immediately and can own a new allocation.
	auto release=[device=logical_device,buffer=m_VansVKBuffer,allocation=m_VansVKBufferAllocation,
		view=m_VansVKBufferView,explicitlyMapped=m_ExplicitlyMapped]() mutable
	{
		if(explicitlyMapped && allocation)VansVKMemoryAllocator::Get().UnmapAllocation(allocation);
		if(view)VansGraphics::vkDestroyBufferView(device,view,nullptr);
		VansVKMemoryAllocator::Get().DestroyBuffer(buffer,allocation);
	};
	VansVKResourceLifetime::Retire(m_ResourceLifetime,std::move(release));
	m_VansVKBuffer=VK_NULL_HANDLE;m_VansVKBufferAllocation=nullptr;m_VansVKBufferView=VK_NULL_HANDLE;
	m_MappedPtr=nullptr;
	// 释放后容量也必须失效，否则按容量复用的调用者会跳过重新分配。
	m_BufferSize = 0;
	m_BufferFormat = VK_FORMAT_UNDEFINED;
	m_BufferStride = 0;
	m_ExplicitlyMapped = false;
	m_BufferMemoryBarriers.clear();
}

void VansGraphics::VansVKBuffer::AddTransitionBufferAccess(BufferTransition& transition)
{
	//creat barrier
	m_BufferMemoryBarriers.push_back(
		{
		 VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
		 nullptr,
		 transition.CurrentAccess,
		 transition.NewAccess,
		 transition.CurrentQueueFamily,
		 transition.NewQueueFamily,
		 transition.Buffer,
		 0,
		 VK_WHOLE_SIZE
		}
	);
}

void VansGraphics::VansVKBuffer::SetBufferMemoryBarrier(VansVKCommandBuffer& commandBuffer, VkPipelineStageFlags generating_stages, VkPipelineStageFlags consuming_stages, BufferTransition bufferTransition)
{
	this->AddTransitionBufferAccess(bufferTransition);
	commandBuffer.PipelineBarrier(generating_stages, consuming_stages, {}, m_BufferMemoryBarriers, {});
	m_BufferMemoryBarriers.clear();

}

bool VansGraphics::VansVKBuffer::SetBufferData(const void* data, VkDeviceSize offset, VkDeviceSize size)
{
	if (!data || offset > m_BufferSize || size > m_BufferSize - offset)
	{
		VANS_LOG_ERROR("VansVKBuffer::SetBufferData rejected out-of-bounds write: offset="
			<< offset << ", size=" << size << ", bufferSize=" << m_BufferSize);
		return false;
	}

	// Fast path: persistent mapping was set up at creation time.
	if (m_MappedPtr)
	{
		std::memcpy(static_cast<char*>(m_MappedPtr) + offset, data, size);
		VansVKMemoryAllocator::Get().FlushAllocation(m_VansVKBufferAllocation, offset, size);
		return true;
	}
	return VansVKMemoryAllocator::Get().WriteToAllocation(
		m_VansVKBufferAllocation, offset, size, data);
}

bool VansGraphics::VansVKBuffer::PersistentMap()
{
	if (m_MappedPtr)
		return true; // Already mapped (either persistent at creation or mapped on demand)

	m_MappedPtr = VansVKMemoryAllocator::Get().MapAllocation(m_VansVKBufferAllocation);
	if (!m_MappedPtr)
	{
		VANS_LOG_ERROR("PersistentMap: vmaMapMemory failed.");
		return false;
	}
	// 显式 vmaMapMemory 路径，销毁时需 vmaUnmapMemory。
	m_ExplicitlyMapped = true;
	return true;
}

void VansGraphics::VansVKBuffer::Unmap()
{
	if (!m_MappedPtr)
		return;

	// 仅在显式 vmaMapMemory 路径下需要 vmaUnmapMemory；
	// 持久映射 (VMA_ALLOCATION_CREATE_MAPPED_BIT) 不能被 unmap。
	if (m_ExplicitlyMapped)
	{
		VansVKMemoryAllocator::Get().UnmapAllocation(m_VansVKBufferAllocation);
		m_ExplicitlyMapped = false;
	}
	m_MappedPtr = nullptr;
}

void VansGraphics::VansVKBuffer::UpdateMapped(const void* data, VkDeviceSize offset, VkDeviceSize size)
{
	if (!m_MappedPtr)
		return;
	if (!data || offset > m_BufferSize || size > m_BufferSize - offset)
	{
		VANS_LOG_ERROR("VansVKBuffer::UpdateMapped rejected out-of-bounds write: offset="
			<< offset << ", size=" << size << ", bufferSize=" << m_BufferSize);
		return;
	}
	std::memcpy(static_cast<char*>(m_MappedPtr) + offset, data, size);
	VansVKMemoryAllocator::Get().FlushAllocation(m_VansVKBufferAllocation, offset, size);
}

void VansGraphics::VansVKBuffer::FlushMappedRange(VkDeviceSize offset, VkDeviceSize size)
{
	if (!m_MappedPtr)
		return;
	VansVKMemoryAllocator::Get().FlushAllocation(m_VansVKBufferAllocation, offset, size);
}

VkResult VansGraphics::VansVKBuffer::InvalidateMappedRange(VkDeviceSize offset, VkDeviceSize size)
{
	if (!m_MappedPtr)
		return VK_ERROR_MEMORY_MAP_FAILED;
	return VansVKMemoryAllocator::Get().InvalidateAllocation(m_VansVKBufferAllocation, offset, size);
}

VkDeviceAddress VansGraphics::VansVKBuffer::GetDeviceAddress(VkDevice& logical_device) const
{
	VkBufferDeviceAddressInfoKHR address_info{};
	address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO_KHR;
	address_info.buffer = m_VansVKBuffer;
	return VansGraphics::vkGetBufferDeviceAddress(logical_device, &address_info);
}
