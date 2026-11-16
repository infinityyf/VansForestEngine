#include "VansVKCrowdDraw.h"

#include "VansFrameSubmitOrchestrator.h"
#include "VansMesh.h"
#include "VansShader.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "VansVKDevice.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../VansMaterial.h"
#include "../VansShaderManager.h"
#include "../../Util/VansProfiler.h"

#include <array>
#include <cstddef>

namespace VansGraphics
{
namespace
{
constexpr std::uint32_t ShadowCascadeCount = 1;
constexpr std::uint32_t ViewCount = 1 + ShadowCascadeCount;
constexpr VkBufferUsageFlags Storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr VkMemoryPropertyFlags UploadMemory =
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

struct alignas(16) InstanceGPU
{
    glm::mat4 model;
    glm::mat4 previousModel;
    glm::vec4 sphere;
    glm::vec4 previousSphere;
    glm::uvec4 frames;
    glm::uvec4 previousFrames;
    glm::vec4 weights;
    glm::vec4 previousWeights;
    glm::uvec4 appearance;
};
static_assert(sizeof(InstanceGPU) == 240 && offsetof(InstanceGPU, weights) == 192);
static_assert(sizeof(VertexBoneData) == 32 && offsetof(VertexBoneData, weights) == 16);
static_assert(sizeof(VkDrawIndexedIndirectCommand) == 20);

struct PrepareParams
{
    std::uint32_t instanceCount;
    std::uint32_t boneCount;
    std::uint32_t cascadeCount;
    int hizMipCount;
    float hizSampleBias;
    std::uint32_t lodCount;
    std::array<float,Vans::MaximumModelLodLevelCount> lodMinDistances;
};
static_assert(sizeof(PrepareParams) == 32 && offsetof(PrepareParams,lodMinDistances)==24);

struct DrawParams
{
    std::uint32_t boneCount;
    std::uint32_t materialSlot;
    std::uint32_t cascade;
};
static_assert(sizeof(DrawParams) == 12);

VkBufferMemoryBarrier BufferBarrier(const VansVKBuffer& buffer, VkAccessFlags before, VkAccessFlags after)
{
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask = before;
    barrier.dstAccessMask = after;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = buffer.GetNativeBuffer();
    barrier.size = VK_WHOLE_SIZE;
    return barrier;
}

void WriteStorage(VkDevice device, VkDescriptorSet set, std::uint32_t binding, const VansVKBuffer& buffer)
{
    const VkDescriptorBufferInfo info{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
}
}

struct VansVKCrowdDraw::Section
{
    VansMesh* mesh = nullptr;
    std::uint32_t lod = 0;
    std::uint32_t materialSlot = 0;
    VansVKBuffer skin;
    std::vector<VkDescriptorSet> sets;
};

struct VansVKCrowdDraw::Frame
{
    VansVKBuffer instances;
    VansVKBuffer materials;
    VansVKBuffer palettes;
    VansVKBuffer visible;
    VansVKBuffer counts;
    VansVKBuffer draws;
    std::vector<VkDescriptorSet> sets;
    VkImageView hizView = VK_NULL_HANDLE;
    VkSampler hizSampler = VK_NULL_HANDLE;
};

VansVKCrowdDraw::VansVKCrowdDraw() = default;

VansVKCrowdDraw::~VansVKCrowdDraw()
{
    if (!m_Device)
        return;
    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    const auto destroy = [&](VansVKBuffer& buffer)
    {
        if (buffer.GetNativeBuffer())
            buffer.DestroyVulkanBuffer(m_Device);
    };
    for (auto& frame : m_Frames)
    {
        descriptors.DestroyDescriptorSet(frame->sets);
        destroy(frame->draws);
        destroy(frame->counts);
        destroy(frame->visible);
        destroy(frame->palettes);
        destroy(frame->instances);
        destroy(frame->materials);
    }
    for (auto& section : m_Sections)
    {
        descriptors.DestroyDescriptorSet(section->sets);
        destroy(section->skin);
    }
    destroy(m_Baked);
    if (m_SkinLayout)
        descriptors.ReleaseDescriptorSetLayout(m_SkinLayout);
    if (m_FrameLayout)
        descriptors.ReleaseDescriptorSetLayout(m_FrameLayout);
}

bool VansVKCrowdDraw::Initialize(VansVKDevice& device, std::string representationId, const MaterialSets& materials,
    std::uint32_t count, std::uint32_t boneCount, const std::vector<glm::mat4>& baked,
    const std::vector<GeometryLod>& lods, std::string& error)
{
    const auto fail = [&](const char* message)
    {
        error = message;
        return false;
    };
    const auto& limits = device.GetDeviceProperties().limits;
    if (!device.GetDeviceFeatures().drawIndirectFirstInstance || !count ||
        count > limits.maxComputeWorkGroupCount[0])
        return fail("Crowd requires indirect firstInstance and one compute group per agent");
    if (!boneCount || baked.empty() || baked.size() % boneCount || materials.empty())
        return fail("Crowd requires a skinned model and baked palette");
    if (lods.empty() || lods.size() - 1 > m_LodMinDistances.size())
        return fail("Crowd exceeds the supported geometry LOD count");
    m_LodCount = static_cast<std::uint32_t>(lods.size());
    for (std::size_t level = 1; level < lods.size(); ++level)
        m_LodMinDistances[level - 1] = lods[level].minDistanceMeters;
    const auto bucketCount=ViewCount*m_LodCount;
    const VkDeviceSize instanceBytes = VkDeviceSize(count) * sizeof(InstanceGPU);
    const VkDeviceSize paletteBytes = VkDeviceSize(count) * boneCount * 2 * sizeof(glm::mat4);
    const VkDeviceSize visibleBytes = VkDeviceSize(count) * bucketCount * sizeof(std::uint32_t);
    const VkDeviceSize bakedBytes = VkDeviceSize(baked.size()) * sizeof(glm::mat4);
    if (instanceBytes > limits.maxStorageBufferRange || paletteBytes > limits.maxStorageBufferRange ||
        visibleBytes > limits.maxStorageBufferRange || bakedBytes > limits.maxStorageBufferRange)
        return fail("Crowd GPU data exceeds the device storage buffer range");

    auto& shaders = VansShaderManager::Get();
    m_PrepareShader = shaders.FindComputeShader("CrowdPrepare");
    m_SurfaceShader = shaders.FindGraphicsShader("CrowdSurface");
    m_ShadowShader = shaders.FindGraphicsShader("CrowdShadow");
    if (!m_PrepareShader || !m_SurfaceShader || !m_ShadowShader)
        return fail("Crowd shaders are unavailable");
    m_Device = device.GetLogicDevice();
    m_Count = count;
    m_BoneCount = boneCount;
    m_Materials = materials;
    m_ResourcePrefix = "Crowd." + representationId;
    const VkDeviceSize materialBytes = materials.size() * materials.front().size() * sizeof(int);

    auto& descriptors = *VansVKDescriptorManager::GetInstance();
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    constexpr auto vertex = VK_SHADER_STAGE_VERTEX_BIT;
    constexpr auto both = compute | vertex;
    if (!descriptors.CreateDesciptorSetLayout({
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, nullptr},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr},
            {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr},
            {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, nullptr},
            {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, nullptr},
            {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, vertex, nullptr}}, m_FrameLayout) ||
        !descriptors.CreateDesciptorSetLayout({
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, vertex, nullptr}}, m_SkinLayout))
        return fail("Failed to create crowd descriptor layouts");
    const auto allocate = [&](VkDescriptorSetLayout layout, std::vector<VkDescriptorSet>& sets)
    {
        return descriptors.AllocateDescriptorSet({layout}, sets, VansDescriptorLifetimeRole::ScenePersistent) &&
            sets.size() == 1 && sets.front();
    };
    const auto create = [&](VansVKBuffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage,
        VkMemoryPropertyFlags memory = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
    {
        return buffer.CreatVulkanBuffer(m_Device, bytes, VK_FORMAT_R32_UINT, usage, memory);
    };
    if (!create(m_Baked, bakedBytes, Storage, UploadMemory) ||
        !m_Baked.SetBufferData(baked.data(), 0, bakedBytes))
        return fail("Failed to upload the crowd clip bank");
    const auto uploadSection = [&](const GeometryLod::Section& source, std::uint32_t level)
    {
        auto& section = *m_Sections.emplace_back(std::make_unique<Section>());
        section.mesh = source.mesh;
        section.lod = level;
        section.materialSlot = source.materialSlot;
        const auto& skin = *source.skin;
        const VkDeviceSize bytes = VkDeviceSize(skin.size()) * sizeof(VertexBoneData);
        if (!section.mesh || !section.mesh->GetIndexCount() || !bytes ||
            skin.size() != section.mesh->GetMeshVertexCount() || bytes > limits.maxStorageBufferRange)
            return fail("Crowd section geometry and skin weight counts disagree");
        for (const auto& influence : skin)
            for (int joint : influence.boneIDs)
                if (joint >= static_cast<int>(boneCount))
                    return fail("Crowd section references a bone outside its palette");
        if (!create(section.skin, bytes, Storage, UploadMemory) ||
            !section.skin.SetBufferData(skin.data(), 0, bytes) || !allocate(m_SkinLayout, section.sets))
            return fail("Failed to upload the crowd section skin weights");
        WriteStorage(m_Device, section.sets.front(), 0, section.skin);
        return true;
    };
    for (std::uint32_t level = 0; level < m_LodCount; ++level)
    {
        if (lods[level].sections.empty())
            return fail("Crowd geometry level must have a renderable section");
        for (const auto& section : lods[level].sections)
            if (!section.skin || section.materialSlot >= m_Materials.front().size() ||
                !uploadSection(section, level))
                return false;
    }
    std::vector<VkDrawIndexedIndirectCommand> draws;
    draws.reserve(ViewCount * m_Sections.size());
    m_IndirectCountCopies.reserve(ViewCount * m_Sections.size());
    for (std::uint32_t view = 0; view < ViewCount; ++view)
        for (const auto& section : m_Sections)
        {
            const std::uint32_t bucket = view * m_LodCount + section->lod;
            m_IndirectCountCopies.push_back({bucket * sizeof(std::uint32_t),
                draws.size() * sizeof(VkDrawIndexedIndirectCommand) + offsetof(VkDrawIndexedIndirectCommand, instanceCount),
                sizeof(std::uint32_t)});
            draws.push_back({section->mesh->GetIndexCount(), 0, 0, 0, bucket * count});
        }
    const VkDeviceSize drawBytes = VkDeviceSize(draws.size()) * sizeof(draws.front());
    const VkDeviceSize countBytes = bucketCount * sizeof(std::uint32_t);
    for (std::uint32_t slot = 0; slot < device.GetConfiguredFramesInFlight(); ++slot)
    {
        auto& frame = *m_Frames.emplace_back(std::make_unique<Frame>());
        if (!create(frame.instances, instanceBytes, Storage, UploadMemory) || !frame.instances.PersistentMap() ||
            !create(frame.materials, materialBytes, Storage, UploadMemory) || !frame.materials.PersistentMap() ||
            !create(frame.palettes, paletteBytes, Storage) || !create(frame.visible, visibleBytes, Storage) ||
            !create(frame.counts, countBytes, Storage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT) ||
            !create(frame.draws, drawBytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                UploadMemory) || !frame.draws.SetBufferData(draws.data(), 0, drawBytes) ||
            !allocate(m_FrameLayout, frame.sets))
            return fail("Failed to allocate the crowd frame slot");
        WriteStorage(m_Device, frame.sets.front(), 0, frame.instances);
        WriteStorage(m_Device, frame.sets.front(), 1, m_Baked);
        WriteStorage(m_Device, frame.sets.front(), 2, frame.palettes);
        WriteStorage(m_Device, frame.sets.front(), 3, frame.visible);
        WriteStorage(m_Device, frame.sets.front(), 4, frame.counts);
        WriteStorage(m_Device, frame.sets.front(), 6, frame.materials);
    }
    return true;
}

bool VansVKCrowdDraw::RecordPrepare(VansVKCommandBuffer& command, std::uint32_t frameSlot,
    VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, VkImageView hizView,
    VkSampler hizSampler, int hizMipCount, bool resetHistory,
    const std::vector<VansCrowdRenderInstance>& instances)
{
    VANS_PROFILE_SCOPE("Crowd::RecordPrepare", Vans::ProfileCategory::CommandRecord);
    m_Active = nullptr;
    if (instances.size() != m_Count || frameSlot >= m_Frames.size() || !hizView || !hizSampler ||
        !globalLayout || !globalSet ||
        !m_PrepareShader->GetComputePipeline(m_Device, {globalLayout, m_FrameLayout}))
        return false;
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Crowd Cull and Pose");
    auto& frame = *m_Frames[frameSlot];
    std::vector<int> materialIndices;
    materialIndices.reserve(m_Materials.size() * m_Materials.front().size());
    for (const auto& set : m_Materials)
        for (const auto* material : set)
        {
            const auto index = material->GetGlobalMaterialIndex();
            if (index < 0) return false;
            materialIndices.push_back(index);
        }
    if (!frame.materials.SetBufferData(materialIndices.data(), 0, materialIndices.size() * sizeof(int)))
        return false;
    if (hizView != frame.hizView || hizSampler != frame.hizSampler)
    {
        const VkDescriptorImageInfo info{hizSampler, hizView, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = frame.sets.front();
        write.dstBinding = 5;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
        frame.hizView = hizView;
        frame.hizSampler = hizSampler;
    }
    std::vector<InstanceGPU> upload;
    upload.reserve(m_Count);
    const auto& previous = !resetHistory && m_Previous.size() == m_Count ? m_Previous : instances;
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        const auto& current = instances[i];
        const auto& prior = previous[i].weights.w>0.f ? previous[i] : current;
        upload.push_back({current.model, prior.model, current.sphere, prior.sphere, current.frames,
            prior.frames, current.weights, prior.weights,
            glm::uvec4(current.materialSet * static_cast<std::uint32_t>(m_Materials.front().size()), 0u, 0u, 0u)});
    }
    if (!frame.instances.SetBufferData(upload.data(), 0, upload.size() * sizeof(InstanceGPU)))
        return false;

    command.FillBuffer(frame.counts.GetNativeBuffer(), 0, frame.counts.GetBufferSize(), 0);
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {},
        {BufferBarrier(frame.counts, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT)});
    const PrepareParams params{m_Count,m_BoneCount,ShadowCascadeCount,resetHistory?0:hizMipCount,0.08f,m_LodCount,m_LodMinDistances};
    command.DispatchCompute(*m_PrepareShader, m_Count, 1, 1,
        {globalSet, frame.sets.front()}, &params, sizeof(params));
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {},
        {BufferBarrier(frame.counts, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)});
    command.CopyBufferRegions(frame.counts.GetNativeBuffer(), frame.draws.GetNativeBuffer(), m_IndirectCountCopies);
    command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {},
        {BufferBarrier(frame.palettes, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
            BufferBarrier(frame.visible, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
            BufferBarrier(frame.draws, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT)});
    m_Pending = instances;
    m_Active = &frame;
    return true;
}

void VansVKCrowdDraw::RecordDraw(VansVKCommandBuffer& command, GlobalStateData state, int cascade,
    VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet) const
{
    if (!m_Active || cascade >= static_cast<int>(ShadowCascadeCount))
        return;
    VANS_PROFILE_SCOPE(cascade < 0 ? "Crowd::RecordGBuffer" : "Crowd::RecordShadow",
        Vans::ProfileCategory::CommandRecord);
    VANS_GPU_SCOPE(command.GetVKCommandBuffer(), cascade < 0 ? "Crowd GBuffer" : "Crowd Cascade Shadow");
    auto& shader = cascade < 0 ? *m_SurfaceShader : *m_ShadowShader;
    const std::size_t view = static_cast<std::size_t>(cascade + 1);
    for (std::size_t i = 0; i < m_Sections.size(); ++i)
    {
        const auto& section = *m_Sections[i];
        auto& mesh = *section.mesh;
        const DrawParams params{m_BoneCount, section.materialSlot,
            cascade < 0 ? 0u : static_cast<std::uint32_t>(cascade)};
        state.vertexInputAttributeDescriptions = &mesh.m_VertexInputAttributeDescriptions;
        state.vertexInputBindingDescriptions = &mesh.m_VertexInputBindingDescriptions;
        auto* pipeline = command.EnsureGraphicsShader(shader, state, {globalLayout, m_FrameLayout, m_SkinLayout});
        if (!pipeline)
            continue;
        command.BindGraphicsPipeline(*pipeline);
        command.SetViewport(0, {state.viewport});
        command.SetScissor(0, {state.scissor});
        command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline, 0,
            {globalSet, m_Active->sets.front(), section.sets.front()}, {});
        command.UpdatePushConstants(*pipeline, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(params), &params);
        const auto vertex = mesh.GetVertexBufferParameter();
        const auto index = mesh.GetIndexBufferParameter();
        command.BindVertexBuffers(0, 1, &vertex.Buffer, &vertex.MemoryOffset);
        command.BindIndexBuffer(index.Buffer, index.MemoryOffset, index.IndexType);
        command.DrawIndexedIndirect(m_Active->draws.GetNativeBuffer(),
            (view * m_Sections.size() + i) * sizeof(VkDrawIndexedIndirectCommand), 1,
            sizeof(VkDrawIndexedIndirectCommand));
    }
}

void VansVKCrowdDraw::AppendFrameResources(VansFrameSubmitNode& node, bool writes) const
{
    if (!m_Active)
        return;
    const auto append = [&](const char* name, const VansVKBuffer& buffer, VkPipelineStageFlags stages,
        VkAccessFlags access, bool write)
    {
        node.resources.push_back({m_ResourcePrefix + name, stages, access, VK_IMAGE_LAYOUT_UNDEFINED,
            false, write, true, false, VansPhysicalResourceIdentity::ForBuffer(buffer.GetNativeBuffer())});
    };
    append(".Instances", m_Active->instances, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
        (writes ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0), VK_ACCESS_SHADER_READ_BIT, false);
    append(".Materials", m_Active->materials, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT, false);
    append(".Palettes", m_Active->palettes, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
        (writes ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0),
        VK_ACCESS_SHADER_READ_BIT | (writes ? VK_ACCESS_SHADER_WRITE_BIT : 0), writes);
    append(".Visible", m_Active->visible, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
        (writes ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0),
        VK_ACCESS_SHADER_READ_BIT | (writes ? VK_ACCESS_SHADER_WRITE_BIT : 0), writes);
    append(".Indirect", m_Active->draws, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
        (writes ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0),
        VK_ACCESS_INDIRECT_COMMAND_READ_BIT | (writes ? VK_ACCESS_TRANSFER_WRITE_BIT : 0), writes);
}

void VansVKCrowdDraw::ResolveFrame(bool submitted)
{
    if (submitted && m_Active)
        m_Previous.swap(m_Pending);
    m_Active = nullptr;
}
}
