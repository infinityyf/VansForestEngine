#pragma once
#include "VansRayTracingBuildRange.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKDevice.h"
#include <stdexcept>

// Size queries and actual builds must agree on formats, flags and scratch alignment.
namespace VansGraphics::RayBuild
{
inline VansMeshBLAS::Triangles Mesh(const VansMesh& mesh)
{
    return {VK_FORMAT_R16G16B16A16_SFLOAT, mesh.GetMeshVertexStride(), mesh.GetMeshVertexCount(),
        mesh.GetIndexCount(), mesh.GetDrawGeometry().indexType, mesh.m_AssetName};
}

inline VkAccelerationStructureGeometryKHR Triangles(VansMeshBLAS::Triangles input)
{
    VkAccelerationStructureGeometryKHR geo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& t = geo.geometry.triangles;
    t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    t.vertexFormat = input.positionFormat;
    t.vertexStride = input.stride;
    t.maxVertex = input.vertexCount - 1;
    t.indexType = input.indexType;
    return geo;
}

inline VkAccelerationStructureBuildGeometryInfoKHR Describe(const VkAccelerationStructureGeometryKHR& geometry, bool dynamic)
{
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    const bool top = geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR;
    info.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags = dynamic && !top ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR :
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (dynamic) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    info.geometryCount = 1;
    info.pGeometries = &geometry;
    return info;
}

struct Sizes { VkDeviceSize storage, scratch, requiredScratch; };
inline Sizes Measure(VansVKDevice& device, VkAccelerationStructureBuildGeometryInfoKHR info, uint32_t count)
{
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    device.GetAccelerationStructureBuildSizes(&info, &count, &sizes);
    const auto required = std::max<VkDeviceSize>(1, std::max(sizes.buildScratchSize,sizes.updateScratchSize));
    const auto padded = PaddedScratch(required,device.GetAccelerationStructureScratchAlignment());
    if (!sizes.accelerationStructureSize || !padded)
        throw std::runtime_error("Invalid acceleration structure storage or scratch size");
    return {sizes.accelerationStructureSize, padded, required};
}

inline VkDeviceAddress CheckedScratch(VansVKDevice& device, const VansVKBuffer& buffer, VkDeviceSize required)
{
    if (!required || !buffer.GetNativeBuffer())
        throw std::runtime_error("Missing acceleration structure build scratch");
    const auto address = ScratchAddress(buffer.GetDeviceAddress(device.GetLogicDevice()),
        buffer.GetBufferSize(), required, device.GetAccelerationStructureScratchAlignment());
    if (!address) throw std::runtime_error("Invalid acceleration structure scratch address or range");
    return address;
}
}
