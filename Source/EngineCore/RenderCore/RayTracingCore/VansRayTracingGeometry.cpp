#include "VansRayTracingGeometry.h"
#include "../VansMaterial.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
VansRayTracingTextureRange ResolvePbrRayTextureBindings(const VansPBRMaterial& material)
{
    const auto first = static_cast<std::uint64_t>(material.m_MaterialIndex) * 5;
    if (material.m_MaterialIndex >= 0 && first + 5 <= MAX_BINDLESS_TEXTURES)
    {
        const auto base = static_cast<std::uint32_t>(first);
        return {base, base + 1, base + 2, base + 3, base + 4};
    }
    return {material.m_BaseColorTexture, material.m_NormalTexture, material.m_MetalTexture,
        material.m_RoughnessTexture, material.m_AoTexture};
}

VansRayTracingMaterialBindings VansRayTracingGeometry::ProjectMaterialOverrides(
    const VansRayTracingMaterialOverrides& overrides) const
{
    if (instanceNodes.size() != materials.size())
        throw std::runtime_error("Ray-tracing material projection has no matching instance topology");

    std::unordered_map<std::uint32_t, std::uint32_t> linkedOffsets;
    std::unordered_map<std::uint32_t, std::uint32_t> directOffsets;
    VansRayTracingMaterialBindings result;
    result.instances.reserve(materials.size());
    result.textures.reserve(textureBindings.size());
    for (std::size_t i = 0; i < materials.size(); ++i)
    {
        const auto& previous = materials[i];
        auto next = previous;
        VansRayTracingTextureRange range;
        std::uint32_t directBase = UINT32_MAX;
        if (const auto edit = overrides.find(instanceNodes[i]); edit != overrides.end())
        {
            const auto* material = dynamic_cast<const VansPBRMaterial*>(edit->second);
            if (!material || material->m_MaterialType != VAN_PBR)
                throw std::runtime_error("Ray-tracing material override requires a standard PBR material");
            range = ResolvePbrRayTextureBindings(*material);
            if (std::holds_alternative<VansTexture*>(range.front()))
                throw std::runtime_error("Ray-tracing material override requires an allocated public material range");
            next = GIInstanceMaterialGPU::Resolve(0, material->m_AlphaTestEnabled, material->m_AlphaCutoff);
            result.requiresTopLevelRebuild |= previous.InstanceFlags() != next.InstanceFlags();
            result.coverageChanged |= previous.alphaCutoff > 0.f || next.alphaCutoff > 0.f;
        }
        else
        {
            if (previous.packedTextureIndex == 0xffffffffu)
            {
                result.instances.push_back(previous);
                continue;
            }
            const auto first = previous.packedTextureIndex & GIInstanceMaterialGPU::TextureIndexMask;
            if (first + range.size() > textureBindings.size())
                throw std::runtime_error("Ray-tracing instance references an unavailable material texture range");
            std::copy_n(textureBindings.begin() + first, range.size(), range.begin());
            if (std::holds_alternative<VansTexture*>(range.front()))
                directBase = first;
        }

        // Direct ranges keep their owners even when two materials currently share identical images.
        const bool direct = directBase != UINT32_MAX;
        auto& offsets = direct ? directOffsets : linkedOffsets;
        const auto key = direct ? directBase : std::get<std::uint32_t>(range.front());
        const auto [entry, inserted] = offsets.try_emplace(key, static_cast<std::uint32_t>(result.textures.size()));
        const auto offset = entry->second;
        if ((next.packedTextureIndex & GIInstanceMaterialGPU::ClothFlag) &&
            offset + range.size() > MaxClothRayTextureBindings)
            throw std::runtime_error("Ray-tracing material override exceeds the Cloth descriptor capacity");
        if (inserted)
            result.textures.insert(result.textures.end(), range.begin(), range.end());
        next.packedTextureIndex = (next.packedTextureIndex & ~GIInstanceMaterialGPU::TextureIndexMask) | offset;
        result.instances.push_back(next);
    }
    if (!IsBindlessTextureCountSupported(result.textures.size()))
        throw std::runtime_error("Ray-tracing material override exceeds the sampled descriptor capacity");
    return result;
}
}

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
        const auto suffix=std::to_string(index);
        slot.storage.SetAllocationDiagnosticName(("AS/TLAS/Storage/"+suffix).c_str());
        slot.scratch.SetAllocationDiagnosticName(("AS/TLAS/Scratch/"+suffix).c_str());
        slot.instances.SetAllocationDiagnosticName(("AS/TLAS/Instances/"+suffix).c_str());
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

