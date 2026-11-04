#include "VansRayTracingGeometry.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include <algorithm>
#include <stdexcept>

VansGraphics::VansRayTracingGeometry::~VansRayTracingGeometry()
{
    if(!m_Device) return;
    for(auto& slot:slots)
    {
        if(slot.top) m_Device->DestroyAccelerationStructure(slot.top);
        slot.storage.DestroyVulkanBuffer(m_Device->GetLogicDevice());
        slot.scratch.DestroyVulkanBuffer(m_Device->GetLogicDevice());
        slot.instances.DestroyVulkanBuffer(m_Device->GetLogicDevice());
    }
}

void VansGraphics::VansRayTracingGeometry::RecordTopLevelBuild(VansVKCommandBuffer& command,std::uint32_t index,bool update)
{
    auto& device=*m_Device;
    auto& slot=slots.at(index);
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType=VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.data.deviceAddress=slot.instances.GetDeviceAddress(device.GetLogicDevice());
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type=VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags=VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR|VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    build.geometryCount=1;build.pGeometries=&geometry;
    auto count=std::uint32_t(slot.instanceData.size());
    const auto alignment=device.GetAccelerationStructureScratchAlignment();
    if(!update)
    {
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        device.GetAccelerationStructureBuildSizes(&build,&count,&sizes);
        if(!slot.storage.CreatVulkanBuffer(device.GetLogicDevice(),sizes.accelerationStructureSize,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ||
            !slot.scratch.CreatVulkanBuffer(device.GetLogicDevice(),std::max(sizes.buildScratchSize,sizes.updateScratchSize)+alignment-1,
                VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT))
            throw std::runtime_error("Scene frame-slot TLAS allocation failed");
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.type=VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;create.size=sizes.accelerationStructureSize;create.buffer=slot.storage.GetNativeBuffer();
        device.CreateAccelerationStructure(&create,&slot.top);
        if(!slot.top) throw std::runtime_error("Scene frame-slot TLAS creation failed");
    }
    build.mode=update?VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR:VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.srcAccelerationStructure=update?slot.top:VK_NULL_HANDLE;build.dstAccelerationStructure=slot.top;
    build.scratchData.deviceAddress=(slot.scratch.GetDeviceAddress(device.GetLogicDevice())+alignment-1)&~(alignment-1);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask=VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR|VK_ACCESS_HOST_WRITE_BIT;
    ready.dstAccessMask=VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR|VK_ACCESS_SHADER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR|VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,{ready});
    VkAccelerationStructureBuildRangeInfoKHR range{};range.primitiveCount=count;const auto* ranges=&range;
    command.BuildAccelerationStructures(&build,ranges);
    ready.srcAccessMask=VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    ready.dstAccessMask=VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR|VK_ACCESS_SHADER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,{ready});
}

