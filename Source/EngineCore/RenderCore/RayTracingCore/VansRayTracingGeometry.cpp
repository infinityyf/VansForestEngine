#include "VansRayTracingGeometry.h"
#include "VansRayTracingBuild.h"
#include "../VulkanCore/VansMesh.h"
#include "../../../../EngineAssets/Shaders/GI/GIEmissivePolicy.h"
#include "../VansMaterial.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
VansRayTracingMeshLayout DescribeRayTracingMesh(const VansMesh& mesh)
{
    VansRayTracingMeshLayout layout;
    layout.offsets.x = mesh.GetMeshVertexStride();
    layout.formats.y = mesh.GetDrawGeometry().indexType == VK_INDEX_TYPE_UINT16 ? 1u : 0u;
    for (const auto& attribute : mesh.m_VertexInputAttributeDescriptions)
    {
        if (attribute.binding != 0u || attribute.location > 3u) continue;
        const bool half = attribute.format == VK_FORMAT_R16G16_SFLOAT ||
            attribute.format == VK_FORMAT_R16G16B16_SFLOAT || attribute.format == VK_FORMAT_R16G16B16A16_SFLOAT;
        const bool full = attribute.format == VK_FORMAT_R32G32_SFLOAT ||
            attribute.format == VK_FORMAT_R32G32B32_SFLOAT || attribute.format == VK_FORMAT_R32G32B32A32_SFLOAT;
        if (!half && !full) continue;
        if (attribute.location == 3u)
        {
            if (attribute.format != VK_FORMAT_R16G16B16A16_SFLOAT && attribute.format != VK_FORMAT_R32G32B32A32_SFLOAT) continue;
            layout.formats.z = attribute.offset + 1u; // packed tangent and handedness, zero if absent
        }
        else layout.offsets[attribute.location + 1u] = attribute.offset;
        if (full) layout.formats.x |= 1u << attribute.location;
    }
    return layout;
}

// A convex surface projects to half the sum of
// absolute triangle projections. A single sheet projects only once.
void VansRayTracingEmission::CollectEmitter(const VansMesh& mesh, const glm::mat4& transform, uint32_t instance)
{
    const float luminance = glm::dot(glm::vec3(emission.at(instance)), glm::vec3(.2126f, .7152f, .0722f));
    if (!(luminance > 0.f) || !std::isfinite(luminance) || !mesh.HasLocalBounds()) return;
    const glm::mat3 linear(transform);
    const glm::vec3 extent = mesh.GetLocalBoundsMax() - mesh.GetLocalBoundsMin();
    const float diameter = glm::length(glm::vec3(glm::length(linear[0]), glm::length(linear[1]),
        glm::length(linear[2])) * extent);
    if (!(diameter > 1.e-5f && diameter <= 4.f)) return;
    std::shared_ptr<const Vans::VansTriangleMeshData> triangles;
    std::string error;
    if (!mesh.CaptureTriangleMeshData(512u * 1024u, triangles, error) || !triangles ||
        triangles->Empty() || triangles->indices.size() > 3u * 4096u) return;
    const auto vertex = [&](size_t i) {
        const float* p = triangles->positions.data() + 3 * triangles->indices[i];
        return linear * glm::vec3(p[0], p[1], p[2]);
    };
    std::vector<glm::vec3> areas;
    glm::vec3 centroid(0.f), sum(0.f);
    float surface = 0.f;
    for (size_t i = 0; i + 2 < triangles->indices.size(); i += 3)
    {
        const auto a = vertex(i), b = vertex(i + 1), c = vertex(i + 2);
        const auto area = .5f * glm::cross(b - a, c - a);
        const float weight = glm::length(area);
        if (weight <= 0.f) continue;
        centroid += (a + b + c) * (weight / 3.f);
        surface += weight;
        sum += area;
        areas.push_back(area);
    }
    if (!(surface > 1.e-9f) || !std::isfinite(surface)) return;
    centroid /= surface;
    const float closure = glm::length(sum) / surface;
    const bool sheet = closure > .9999f;
    if (!sheet && closure > .001f) return;
    // Reject inward facets and separated shells. The stable central ray still
    // has to intersect this exact instance for any radiance to be emitted.
    if (!sheet)
    {
        for (size_t i = 0; i + 2 < triangles->indices.size(); i += 3)
        {
            const auto a = vertex(i), normal = glm::cross(vertex(i + 1) - a, vertex(i + 2) - a);
            if (glm::dot(normal, a - centroid) < -diameter * 1.e-4f * glm::length(normal)) return;
        }
    }
    const float power = surface * luminance;
    size_t slot = emitterTable.size() / GI_EMITTER_WORDS;
    if (slot == GI_EMITTER_LIMIT)
    {
        slot = size_t(std::min_element(emitterPowers.begin(), emitterPowers.end()) - emitterPowers.begin());
        if (power <= emitterPowers[slot]) return;
        emission[emitterInstances[slot]].w = 0.f;
    }
    else emitterTable.resize(emitterTable.size() + GI_EMITTER_WORDS, glm::vec4(0.f));
    emitterPowers[slot] = power;
    emitterInstances[slot] = instance;
    emission[instance].w = float(slot + 1);
    auto* record = emitterTable.data() + slot * GI_EMITTER_WORDS;
    record[0] = glm::vec4(centroid + glm::vec3(transform[3]), luminance);
    for (uint32_t k = 0; k < GI_EMITTER_SIDE * GI_EMITTER_SIDE; ++k)
    {
        const glm::vec2 uv = glm::vec2(k % GI_EMITTER_SIDE, k / GI_EMITTER_SIDE) * (2.f / (GI_EMITTER_SIDE - 1)) - 1.f;
        glm::vec3 dir(uv, 1.f - std::abs(uv.x) - std::abs(uv.y));
        if (dir.z < 0.f)
        {
            dir.x = std::copysign(1.f - std::abs(uv.y), uv.x);
            dir.y = std::copysign(1.f - std::abs(uv.x), uv.y);
        }
        dir = glm::normalize(dir);
        float projected = 0.f;
        for (const auto& area : areas) projected += std::abs(glm::dot(area, dir));
        record[1 + k / 4][k % 4] = projected * (sheet ? 1.f : .5f);
    }
}

std::vector<glm::vec4> VansRayTracingEmission::PackEmission() const
{
    auto data = emission;
    data.insert(data.end(), emitterTable.begin(), emitterTable.end());
    // Shader 从最后一个字读取实际有效数。给跨零和更换发光图留出表内空间，不重建描述符。
    data.resize(emission.size() + GI_EMITTER_LIMIT * GI_EMITTER_WORDS, glm::vec4(0.f));
    data.emplace_back(float(emission.size()), float(emitterTable.size() / GI_EMITTER_WORDS), 0.f, 0.f);
    return data;
}

VansRayTracingTextureRange ResolvePbrRayTextureBindings(const VansLitInputs& material)
{
    const auto first = static_cast<std::uint64_t>(material.owner.GetGlobalMaterialIndex()) * 5;
    if (material.owner.GetGlobalMaterialIndex() >= 0 && first + 5 <= MAX_BINDLESS_TEXTURES)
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
            const auto* material = edit->second ? edit->second->m_Lit.get() : nullptr;
            if (!material)
                throw std::runtime_error("Ray-tracing material override requires a standard PBR material");
            range = ResolvePbrRayTextureBindings(*material);
            if (std::holds_alternative<VansTexture*>(range.front()))
                throw std::runtime_error("Ray-tracing material override requires an allocated public material range");
            next = GIInstanceMaterialGPU::Resolve(0, material->m_AlphaTestEnabled, material->m_AlphaCutoff);
            result.requiresTopLevelRebuild |= previous.InstanceFlags() != next.InstanceFlags();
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

VansGraphics::VansRayTracingTopLevel::~VansRayTracingTopLevel()
{
    if (!m_Device) return;
    if (top) m_Device->DestroyAccelerationStructure(top);
    for (auto* buffer : {&storage, &scratch, &instances}) buffer->DestroyVulkanBuffer(m_Device->GetLogicDevice());
}

VkTransformMatrixKHR VansGraphics::VansRayTracingTopLevel::Transform(const glm::mat4& transform)
{
    VkTransformMatrixKHR result{};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) result.matrix[row][col] = transform[col][row];
    return result;
}

void VansGraphics::VansRayTracingTopLevel::Record(VansVKDevice& device, VansVKCommandBuffer& command,
    std::uint32_t index, bool update)
{
    m_Device = &device;
    if (instanceData.Rows().empty() || instanceData.Rows().size()>UINT32_MAX || (update && !top))
        throw std::runtime_error("Invalid frame-slot TLAS instance count or update before first build");
    const VkDeviceSize bytes = sizeof(VkAccelerationStructureInstanceKHR) * instanceData.Rows().size();
    if (!instances.GetNativeBuffer() && !instances.CreatVulkanBuffer(device.GetLogicDevice(), bytes, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        throw std::runtime_error("Frame-slot TLAS instance allocation failed");
    if (!instanceData.Upload(instances, update))
        throw std::runtime_error("Frame-slot TLAS instance upload failed");
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType=VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.data.deviceAddress=instances.GetDeviceAddress(device.GetLogicDevice());
    if (!RayBuild::AddressRange(geometry.geometry.instances.data.deviceAddress, bytes, 16))
        throw std::runtime_error("Invalid frame-slot TLAS instance device address or range");
    auto build = RayBuild::Describe(geometry, true);
    auto count=std::uint32_t(instanceData.Rows().size());
    if(!top)
    {
        const auto sizes = RayBuild::Measure(device, build, count);
        m_RequiredScratch = sizes.requiredScratch;
        if(!storage.CreatVulkanBuffer(device.GetLogicDevice(),sizes.storage,VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ||
            !scratch.CreatVulkanBuffer(device.GetLogicDevice(),sizes.scratch,
                VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT))
            throw std::runtime_error("Scene frame-slot TLAS allocation failed");
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.type=VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;create.size=sizes.storage;create.buffer=storage.GetNativeBuffer();
        device.CreateAccelerationStructure(&create,&top);
        if(!top) throw std::runtime_error("Scene frame-slot TLAS creation failed");
        const auto suffix=std::to_string(index);
        storage.SetAllocationDiagnosticName(("AS/TLAS/Storage/"+suffix).c_str());
        scratch.SetAllocationDiagnosticName(("AS/TLAS/Scratch/"+suffix).c_str());
        instances.SetAllocationDiagnosticName(("AS/TLAS/Instances/"+suffix).c_str());
    }
    build.mode=update?VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR:VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.srcAccelerationStructure=update?top:VK_NULL_HANDLE;build.dstAccelerationStructure=top;
    build.scratchData.deviceAddress=RayBuild::CheckedScratch(device,scratch,m_RequiredScratch);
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
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
}
