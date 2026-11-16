#include "VansVKMainOpaqueDraw.h"

#include "VansVKDevice.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "VansFrameSubmitOrchestrator.h"
#include "VansShader.h"
#include "../VansDrawSubmission.h"
#include "../VansShaderManager.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

#include <algorithm>
#include <cassert>
#include <limits>
#include <utility>

namespace
{
    struct alignas(16) VansMainOpaqueBatchInputGPU
    {
        glm::uvec4 span{0u};
        glm::ivec4 geometry{0};
    };
    static_assert(sizeof(VansMainOpaqueBatchInputGPU) == 32, "MainOpaqueCompact BatchInput std430 ABI");
    static_assert(offsetof(VansMainOpaqueBatchInputGPU, geometry) == 16, "MainOpaqueCompact geometry offset");
    static_assert(sizeof(glm::uvec4) == 16, "MainOpaqueCompact decision/instance stride");
    static_assert(sizeof(VkDrawIndexedIndirectCommand) == 20, "MainOpaqueCompact indirect stride");
    static_assert(offsetof(VkDrawIndexedIndirectCommand, instanceCount) == 4, "Indirect count offset");
    static_assert(offsetof(VkDrawIndexedIndirectCommand, firstInstance) == 16, "Indirect base offset");

    std::uint32_t GrowCapacity(std::uint32_t previous, std::uint32_t required,
        std::uint32_t maximum)
    {
        const auto doubled = (std::min)(std::uint64_t(maximum),
            std::uint64_t((std::max)(previous, 1u)) * 2u);
        return (std::max)(required, static_cast<std::uint32_t>(doubled));
    }

    const VansGraphics::VansVKBuffer& EmptyBuffer()
    {
        static const VansGraphics::VansVKBuffer empty{};
        return empty;
    }
}

namespace VansGraphics
{
    struct VansVKMainOpaqueDraw::FrameSlot
    {
        VansVKBuffer sourceInstances;
        VansVKBuffer decisions;
        VansVKBuffer batches;
        VansVKBuffer outputInstances;
        VansVKBuffer indirectCommands;
        std::vector<VkDescriptorSet> computeSets;
        std::vector<VkDescriptorSet> objectSets;
        VkDescriptorSetLayout objectLayout = VK_NULL_HANDLE;
        VkBuffer retiredVisibility = VK_NULL_HANDLE;
        std::uint32_t recordCapacity = 0;
        std::uint32_t batchCapacity = 0;
    };

    VansVKMainOpaqueDraw::VansVKMainOpaqueDraw() = default;

    VansVKMainOpaqueDraw::~VansVKMainOpaqueDraw()
    {
        if (m_Device != VK_NULL_HANDLE)
            Release(m_Device);
    }

    const VansVKMainOpaqueDraw::FrameSlot* VansVKMainOpaqueDraw::ActiveFrame() const
    {
        return m_Prepared && m_ActiveSlot < FrameSlotCount ? m_Frames[m_ActiveSlot].get() : nullptr;
    }

    bool VansVKMainOpaqueDraw::EnsureComputeLayout()
    {
        if (m_ComputeLayout != VK_NULL_HANDLE)
            return true;
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        bindings.reserve(6);
        for (std::uint32_t binding = 0; binding < 6; ++binding)
            bindings.push_back({binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        return VansVKDescriptorManager::GetInstance()->CreateDesciptorSetLayout(
            bindings, m_ComputeLayout);
    }

    void VansVKMainOpaqueDraw::ReleaseFrame(FrameSlot& frame, VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const bool computeReleased = descriptors->DestroyDescriptorSet(frame.computeSets);
        const bool objectReleased = descriptors->DestroyDescriptorSet(frame.objectSets);
        if (!computeReleased || !objectReleased)
            VANS_LOG_ERROR("[MainOpaqueDraw] Descriptor release failed.");
        const auto destroy = [&](VansVKBuffer& buffer)
        {
            if (buffer.GetNativeBuffer() != VK_NULL_HANDLE) buffer.DestroyVulkanBuffer(device);
        };
        destroy(frame.sourceInstances);
        destroy(frame.decisions);
        destroy(frame.batches);
        destroy(frame.outputInstances);
        destroy(frame.indirectCommands);
        frame.objectLayout = VK_NULL_HANDLE;
        frame.retiredVisibility = VK_NULL_HANDLE;
        frame.recordCapacity = 0;
        frame.batchCapacity = 0;
    }

    bool VansVKMainOpaqueDraw::CreateFrame(FrameSlot& frame, VkDevice& device,
        VkDescriptorSetLayout objectLayout, std::uint32_t recordCapacity,
        std::uint32_t batchCapacity)
    {
        const VkDeviceSize recordBytes = VkDeviceSize(recordCapacity) * sizeof(VansDrawInstanceDataGPU);
        const VkDeviceSize batchBytes = VkDeviceSize(batchCapacity) * sizeof(VansMainOpaqueBatchInputGPU);
        const VkDeviceSize commandBytes = VkDeviceSize(batchCapacity) * sizeof(VkDrawIndexedIndirectCommand);
        const auto createUpload = [&](VansVKBuffer& buffer, VkDeviceSize bytes)
        {
            return buffer.CreatVulkanBuffer(device, bytes, VK_FORMAT_R32_UINT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
                buffer.PersistentMap();
        };
        if (!createUpload(frame.sourceInstances, recordBytes) ||
            !createUpload(frame.decisions, recordBytes) ||
            !createUpload(frame.batches, batchBytes) ||
            !frame.outputInstances.CreatVulkanBuffer(device, recordBytes, VK_FORMAT_R32_UINT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            !frame.indirectCommands.CreatVulkanBuffer(device, commandBytes, VK_FORMAT_R32_UINT,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            return false;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (!descriptors->AllocateDescriptorSet({m_ComputeLayout}, frame.computeSets,
                VansDescriptorLifetimeRole::PassPersistent) ||
            !descriptors->AllocateDescriptorSet({objectLayout}, frame.objectSets,
                VansDescriptorLifetimeRole::PassPersistent) ||
            frame.computeSets.size() != 1 || frame.objectSets.size() != 1 ||
            frame.computeSets[0] == VK_NULL_HANDLE || frame.objectSets[0] == VK_NULL_HANDLE)
            return false;
        frame.objectLayout = objectLayout;
        frame.recordCapacity = recordCapacity;
        frame.batchCapacity = batchCapacity;
        return true;
    }

    bool VansVKMainOpaqueDraw::Prepare(VansVKDevice& device, std::uint32_t frameSlot,
        VkDescriptorSetLayout objectLayout, VkDescriptorSet sourceObjectSet,
        VansDrawSubmissionList& submission, const std::vector<glm::uvec2>& decisions,
        std::uint32_t visibilityCount)
    {
        VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
        m_Prepared = false;
        m_Recorded = false;
        m_Submission = nullptr;
        if (frameSlot >= FrameSlotCount || objectLayout == VK_NULL_HANDLE ||
            sourceObjectSet == VK_NULL_HANDLE ||
            device.GetDeviceFeatures().drawIndirectFirstInstance != VK_TRUE ||
            device.GetLogicDevice() == VK_NULL_HANDLE ||
            (m_Device != VK_NULL_HANDLE && m_Device != device.GetLogicDevice()))
            return false;

        const auto instanceCount = submission.instanceData.size();
        const auto batchCount = submission.batches.size();
        const auto uintMaximum = (std::numeric_limits<std::uint32_t>::max)();
        if (instanceCount > uintMaximum || batchCount > uintMaximum ||
            decisions.size() != instanceCount || submission.packets.size() != instanceCount ||
            (instanceCount == 0) != (batchCount == 0))
            return false;
        for (const auto& packet : submission.packets)
            if (packet.descriptorSets.size() <= 2 || packet.descriptorSets[2] != sourceObjectSet ||
                packet.pipeline == VK_NULL_HANDLE || packet.pipelineLayout == VK_NULL_HANDLE ||
                packet.geometry.vertexBuffer == VK_NULL_HANDLE || packet.geometry.indexBuffer == VK_NULL_HANDLE)
                return false;

        std::vector<VansMainOpaqueBatchInputGPU> batches;
        batches.reserve(batchCount);
        std::size_t cursor = 0;
        for (const auto& batch : submission.batches)
        {
            if (batch.instanceCount == 0 || batch.firstInstance != cursor ||
                batch.packetIndex != cursor || cursor >= instanceCount ||
                batch.instanceCount > instanceCount - cursor)
                return false;
            const auto& geometry = submission.packets[batch.packetIndex].geometry;
            batches.push_back({glm::uvec4(batch.firstInstance, batch.instanceCount,
                geometry.indexCount, geometry.firstIndex), glm::ivec4(geometry.vertexBase, 0, 0, 0)});
            cursor += batch.instanceCount;
        }
        if (cursor != instanceCount)
            return false;

        const auto limits = device.GetDeviceProperties().limits;
        const auto recordMaximum = limits.maxStorageBufferRange / sizeof(VansDrawInstanceDataGPU);
        const auto batchMaximum = (std::min)(limits.maxStorageBufferRange / sizeof(VansMainOpaqueBatchInputGPU),
            limits.maxStorageBufferRange / sizeof(VkDrawIndexedIndirectCommand));
        const auto workgroups = batchCount / CompactLocalSize + (batchCount % CompactLocalSize != 0);
        if (instanceCount > recordMaximum || batchCount > batchMaximum ||
            VkDeviceSize(visibilityCount) * sizeof(std::uint32_t) > limits.maxStorageBufferRange ||
            workgroups > limits.maxComputeWorkGroupCount[0] ||
            limits.maxComputeWorkGroupInvocations < CompactLocalSize ||
            limits.maxComputeWorkGroupSize[0] < CompactLocalSize)
            return false;

        m_ActiveSlot = frameSlot;
        m_InstanceCount = static_cast<std::uint32_t>(instanceCount);
        m_BatchCount = static_cast<std::uint32_t>(batchCount);
        m_VisibilityCount = visibilityCount;
        if (instanceCount == 0)
        {
            m_Submission = &submission;
            m_Prepared = true;
            return true;
        }

        m_Device = device.GetLogicDevice();
        if (!EnsureComputeLayout())
            return false;
        auto* shader = VansShaderManager::Get().FindComputeShader("MainOpaqueCompact");
        if (!shader || shader->GetPushConstantSize() != sizeof(glm::uvec4) ||
            !shader->GetComputePipeline(device.GetLogicDevice(), {m_ComputeLayout}))
            return false;

        auto& previous = m_Frames[frameSlot];
        std::unique_ptr<FrameSlot> replacement;
        FrameSlot* frame = previous.get();
        if (!frame || frame->recordCapacity < instanceCount || frame->batchCapacity < batchCount ||
            frame->objectLayout != objectLayout)
        {
            replacement = std::make_unique<FrameSlot>();
            const auto records = GrowCapacity(frame ? frame->recordCapacity : 0,
                m_InstanceCount, static_cast<std::uint32_t>(recordMaximum));
            const auto groups = GrowCapacity(frame ? frame->batchCapacity : 0,
                m_BatchCount, static_cast<std::uint32_t>(batchMaximum));
            if (!CreateFrame(*replacement, device.GetLogicDevice(), objectLayout, records, groups))
            {
                ReleaseFrame(*replacement, device.GetLogicDevice());
                return false;
            }
            frame = replacement.get();
        }

        std::vector<glm::uvec4> gpuDecisions;
        gpuDecisions.reserve(decisions.size());
        for (const auto& decision : decisions)
            gpuDecisions.emplace_back(decision.x, decision.y != 0 ? 1u : 0u, 0u, 0u);
        if (!frame->sourceInstances.SetBufferData(submission.instanceData.data(), 0,
                VkDeviceSize(instanceCount) * sizeof(VansDrawInstanceDataGPU)) ||
            !frame->decisions.SetBufferData(gpuDecisions.data(), 0,
                VkDeviceSize(instanceCount) * sizeof(glm::uvec4)) ||
            !frame->batches.SetBufferData(batches.data(), 0,
                VkDeviceSize(batchCount) * sizeof(VansMainOpaqueBatchInputGPU)))
        {
            if (replacement) ReleaseFrame(*replacement, device.GetLogicDevice());
            return false;
        }

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        const auto writeBuffer = [&](std::uint32_t binding, const VansVKBuffer& buffer)
        {
            descriptors->WriteBufferDescriptor(frame->computeSets[0], binding,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{buffer.GetNativeBuffer(), 0, buffer.GetBufferSize()}});
        };
        writeBuffer(0, frame->sourceInstances);
        writeBuffer(1, frame->decisions);
        writeBuffer(2, frame->batches);
        writeBuffer(4, frame->outputInstances);
        writeBuffer(5, frame->indirectCommands);
        descriptors->CopyDescriptor(frame->objectSets[0], OBJECT_BINDING_TRANSFORM_SSBO,
            sourceObjectSet, OBJECT_BINDING_TRANSFORM_SSBO, 1);
        descriptors->WriteBufferDescriptor(frame->objectSets[0], OBJECT_BINDING_DRAW_INSTANCE_SSBO,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{frame->outputInstances.GetNativeBuffer(), 0, frame->outputInstances.GetBufferSize()}});
        descriptors->CommitDescriptorUpdates();

        if (replacement)
        {
            if (previous) ReleaseFrame(*previous, device.GetLogicDevice());
            previous = std::move(replacement);
            frame = previous.get();
        }
        frame->retiredVisibility = VK_NULL_HANDLE;
        // 排序键和原 batch 划分已经冻结；共同 set2 的替换不会重新排序或跨组并批。
        for (auto& packet : submission.packets)
            packet.descriptorSets[2] = frame->objectSets[0];
        m_CompactShader = shader;
        m_Submission = &submission;
        m_Prepared = true;
        return true;
    }

    bool VansVKMainOpaqueDraw::RecordCompaction(VansVKCommandBuffer& command,
        VkBuffer retiredVisibilitySnapshot)
    {
        VANS_ASSERT_FRAME_PHASE(VansFramePhase::GPURecord);
        if (!m_Prepared || !m_Submission)
            return false;
        if (m_BatchCount == 0)
        {
            m_Recorded = true;
            return true;
        }
        auto* frame = m_Frames[m_ActiveSlot].get();
        if (!frame || !m_CompactShader || command.GetVKCommandBuffer() == VK_NULL_HANDLE ||
            (m_VisibilityCount != 0 && retiredVisibilitySnapshot == VK_NULL_HANDLE))
            return false;
        if (m_Recorded)
            return frame->retiredVisibility == retiredVisibilitySnapshot;
        // 显式检查返回值；void EnsureComputeShader 失败时不能误用旧 variant。
        if (!m_CompactShader->GetComputePipeline(m_Device, {m_ComputeLayout}))
            return false;

        // count=0 时绑定合法 dummy，shader 不会访问它；不依赖 nullDescriptor feature。
        const auto visibilityBuffer = retiredVisibilitySnapshot != VK_NULL_HANDLE
            ? retiredVisibilitySnapshot : frame->decisions.GetNativeBuffer();
        const auto visibilityBytes = (std::max)(VkDeviceSize(m_VisibilityCount) *
            sizeof(std::uint32_t), VkDeviceSize(sizeof(std::uint32_t)));
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteBufferDescriptor(frame->computeSets[0], 3,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {{visibilityBuffer, 0, visibilityBytes}});
        descriptors->CommitDescriptorUpdates();
        VkMemoryBarrier inputs{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        inputs.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        inputs.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {inputs});
        const glm::uvec4 constants(m_BatchCount, m_VisibilityCount, 0u, 0u);
        const auto groups = m_BatchCount / CompactLocalSize + (m_BatchCount % CompactLocalSize != 0);
        {
            VANS_GPU_SCOPE_LANE(command.GetVKCommandBuffer(), "MainOpaque.Compact", Vans::VansGpuQueueLane::Graphics);
            command.DispatchCompute(*m_CompactShader, groups, 1, 1, frame->computeSets,
                &constants, sizeof(constants));
        }

        VkMemoryBarrier outputs{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        outputs.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        outputs.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, {outputs});
        frame->retiredVisibility = retiredVisibilitySnapshot;
        m_Recorded = true;
        return true;
    }

    void VansVKMainOpaqueDraw::RecordDraws(VansVKCommandBuffer& command,
        const VansDrawSubmissionList& submission, std::size_t begin, std::size_t end) const
    {
#ifdef _DEBUG
        assert(g_CurrentFramePhase == VansFramePhase::GPURecord ||
            g_CurrentFramePhase == VansFramePhase::ParallelGPURecord);
#endif
        const auto* frame = ActiveFrame();
        if (!m_Recorded || &submission != m_Submission || !frame ||
            submission.batches.size() != m_BatchCount || begin >= m_BatchCount)
            return;
        const auto clampedEnd = (std::min)(end, submission.batches.size());
        VkBuffer boundVertex = VK_NULL_HANDLE, boundIndex = VK_NULL_HANDLE;
        VkDeviceSize boundVertexOffset = 0, boundIndexOffset = 0;
        VkIndexType boundIndexType = VK_INDEX_TYPE_UINT32;
        VkPipeline boundPipeline = VK_NULL_HANDLE;
        VkPipelineLayout boundPipelineLayout = VK_NULL_HANDLE, boundDescriptorLayout = VK_NULL_HANDLE;
        const std::vector<VkDescriptorSet>* boundDescriptors = nullptr;
        for (auto batchIndex = begin; batchIndex < clampedEnd; ++batchIndex)
        {
            const auto& batch = submission.batches[batchIndex];
            const auto& packet = submission.packets[batch.packetIndex];
            if (boundVertex != packet.geometry.vertexBuffer || boundVertexOffset != packet.geometry.vertexOffset)
            {
                command.BindVertexBuffers(0, 1, &packet.geometry.vertexBuffer, &packet.geometry.vertexOffset);
                boundVertex = packet.geometry.vertexBuffer;
                boundVertexOffset = packet.geometry.vertexOffset;
            }
            if (boundIndex != packet.geometry.indexBuffer || boundIndexOffset != packet.geometry.indexOffset ||
                boundIndexType != packet.geometry.indexType)
            {
                command.BindIndexBuffer(packet.geometry.indexBuffer, packet.geometry.indexOffset,
                    packet.geometry.indexType);
                boundIndex = packet.geometry.indexBuffer;
                boundIndexOffset = packet.geometry.indexOffset;
                boundIndexType = packet.geometry.indexType;
            }
            if (boundPipeline != packet.pipeline || boundPipelineLayout != packet.pipelineLayout)
            {
                command.BindGraphicsPipeline(packet.pipeline, packet.pipelineLayout);
                boundPipeline = packet.pipeline;
                boundPipelineLayout = packet.pipelineLayout;
            }
            if (boundDescriptorLayout != packet.pipelineLayout || !boundDescriptors ||
                *boundDescriptors != packet.descriptorSets)
            {
                command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, packet.pipelineLayout,
                    0, packet.descriptorSets, {});
                boundDescriptorLayout = packet.pipelineLayout;
                boundDescriptors = &packet.descriptorSets;
            }
            command.DrawIndexedIndirect(frame->indirectCommands.GetNativeBuffer(),
                VkDeviceSize(batchIndex) * sizeof(VkDrawIndexedIndirectCommand), 1,
                sizeof(VkDrawIndexedIndirectCommand));
        }
    }

    void VansVKMainOpaqueDraw::AppendPrepareAndDrawResources(VansFrameSubmitNode& node) const
    {
        const auto* frame = ActiveFrame();
        if (!m_Recorded || !frame || m_BatchCount == 0)
            return;
        const auto append = [&](const char* name, VkBuffer buffer, VkPipelineStageFlags stages,
            VkAccessFlags access, bool write)
        {
            if (buffer != VK_NULL_HANDLE)
                node.resources.push_back({name, stages, access, VK_IMAGE_LAYOUT_UNDEFINED,
                    false, write, true, false, VansPhysicalResourceIdentity::ForBuffer(buffer)});
        };
        append("MainOpaque.SourceInstances", frame->sourceInstances.GetNativeBuffer(),
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
        append("MainOpaque.Decisions", frame->decisions.GetNativeBuffer(),
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
        append("MainOpaque.Batches", frame->batches.GetNativeBuffer(),
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
        if (m_VisibilityCount != 0)
            append("MainOpaque.RetiredVisibility", frame->retiredVisibility,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, false);
        append("MainOpaque.OutputInstances", frame->outputInstances.GetNativeBuffer(),
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, true);
        append("MainOpaque.IndirectCommands", frame->indirectCommands.GetNativeBuffer(),
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT, true);
    }

    const VansVKBuffer& VansVKMainOpaqueDraw::GetOutputBuffer() const
    {
        const auto* frame = ActiveFrame();
        return frame ? frame->outputInstances : EmptyBuffer();
    }

    const VansVKBuffer& VansVKMainOpaqueDraw::GetIndirectBuffer() const
    {
        const auto* frame = ActiveFrame();
        return frame ? frame->indirectCommands : EmptyBuffer();
    }

    std::array<VkBuffer, 3> VansVKMainOpaqueDraw::GetInputBuffers() const
    {
        const auto* frame = ActiveFrame();
        return frame ? std::array<VkBuffer, 3>{frame->sourceInstances.GetNativeBuffer(),
            frame->decisions.GetNativeBuffer(), frame->batches.GetNativeBuffer()}
            : std::array<VkBuffer, 3>{VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    }

    void VansVKMainOpaqueDraw::Release(VkDevice device)
    {
        m_Prepared = false;
        m_Recorded = false;
        m_Submission = nullptr;
        for (auto& frame : m_Frames)
        {
            if (frame) ReleaseFrame(*frame, device);
            frame.reset();
        }
        if (m_ComputeLayout != VK_NULL_HANDLE)
            VansVKDescriptorManager::GetInstance()->ReleaseDescriptorSetLayout(m_ComputeLayout);
        m_Device = VK_NULL_HANDLE;
        m_CompactShader = nullptr;
        m_InstanceCount = 0;
        m_BatchCount = 0;
        m_VisibilityCount = 0;
        m_ActiveSlot = 0;
    }
}
