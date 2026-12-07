#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace VansGraphics
{
	struct VansGeometryKey
	{
		VkBuffer vertexBuffer = VK_NULL_HANDLE;
		VkDeviceSize vertexOffset = 0;
		VkBuffer indexBuffer = VK_NULL_HANDLE;
		VkDeviceSize indexOffset = 0;
		VkIndexType indexType = VK_INDEX_TYPE_UINT32;
		std::uint32_t indexCount = 0;
		std::uint32_t firstIndex = 0;
		std::int32_t vertexBase = 0;

		bool operator==(const VansGeometryKey& rhs) const
		{
			return vertexBuffer == rhs.vertexBuffer
				&& vertexOffset == rhs.vertexOffset
				&& indexBuffer == rhs.indexBuffer
				&& indexOffset == rhs.indexOffset
				&& indexType == rhs.indexType
				&& indexCount == rhs.indexCount
				&& firstIndex == rhs.firstIndex
				&& vertexBase == rhs.vertexBase;
		}
	};
}
