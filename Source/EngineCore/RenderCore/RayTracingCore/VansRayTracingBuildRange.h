#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

namespace VansGraphics::RayBuild
{
// Allocation and refit in this renderer always use a single geometry. Its
// input addresses may change between slots, its layout must stay fixed.
struct Layout
{
    uint32_t count = 0, maxVertex = 0;
    VkBuildAccelerationStructureFlagsKHR flags = 0;
    VkGeometryFlagsKHR geometryFlags = 0;
    VkGeometryTypeKHR type = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkIndexType index = VK_INDEX_TYPE_NONE_KHR;
    VkDeviceSize stride = 0;

    bool operator==(const Layout& other) const
    {
        return count == other.count && maxVertex == other.maxVertex && flags == other.flags &&
            geometryFlags == other.geometryFlags && type == other.type && format == other.format &&
            index == other.index && stride == other.stride;
    }
};

inline Layout DescribeLayout(const VkAccelerationStructureGeometryKHR& geo, uint32_t count,
    VkBuildAccelerationStructureFlagsKHR flags)
{
    Layout result{};
    result.count = count;
    result.type = geo.geometryType;
    result.flags = flags;
    result.geometryFlags = geo.flags;
    if (geo.geometryType == VK_GEOMETRY_TYPE_TRIANGLES_KHR)
    {
        const auto& input = geo.geometry.triangles;
        result.format = input.vertexFormat;
        result.maxVertex = input.maxVertex;
        result.index = input.indexType;
        result.stride = input.vertexStride;
    }
    else if (geo.geometryType == VK_GEOMETRY_TYPE_AABBS_KHR)
        result.stride = geo.geometry.aabbs.stride;
    return result;
}

// All build inputs in this backend start at byte zero. Check the device
// address as well as the buffer size before passing raw addresses to Vulkan.
constexpr bool AddressRange(VkDeviceAddress base, VkDeviceSize bytes, VkDeviceSize alignment)
{
    return base && bytes && alignment && !(alignment & (alignment - 1)) &&
        !(base & (alignment - 1)) && bytes - 1 <= UINT64_MAX - base;
}

constexpr VkDeviceSize PaddedScratch(VkDeviceSize required, VkDeviceSize alignment)
{
    if (!alignment || (alignment & (alignment - 1)) || required > UINT64_MAX - (alignment - 1)) return 0;
    return required + (alignment - 1);
}

constexpr VkDeviceAddress ScratchAddress(VkDeviceAddress base, VkDeviceSize bytes,
    VkDeviceSize required, VkDeviceSize alignment)
{
    if (!AddressRange(base, bytes, 1) || !alignment || (alignment & (alignment - 1))) return 0;
    const auto skip = (0u - base) & (alignment - 1);
    return skip < bytes && required <= bytes - skip ? base + skip : 0;
}
}
