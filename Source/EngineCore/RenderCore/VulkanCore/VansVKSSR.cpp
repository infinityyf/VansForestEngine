#include "VansVKSSR.h"

#include "../../../../EngineAssets/Shaders/Common/SSRResolution.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansShaderManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>

namespace VansGraphics
{
    namespace
    {
        constexpr std::array<const char*, VansVKSSR::TargetCount> ImageNames = {
            "Runtime.SSR.HitDistance", "Runtime.SSR.Result",
            "Runtime.SSR.AA.ResultA", "Runtime.SSR.AA.ResultB",
            "Runtime.SSR.AA.SurfaceA", "Runtime.SSR.AA.SurfaceB", "Runtime.SSR.AA.Result"
        };
    }

    VansVKSSR::VansVKSSR() = default;
    VansVKSSR::~VansVKSSR() = default;

    void VansVKSSR::Initialize(VkDevice& device, VkQueue graphics, VansVKCommandBuffer& maintenance,
        VkExtent2D extent, VansRenderPassManager& passes, VansVKImage* hzb)
    {
        if (!hzb || !hzb->GetImageView())
            return;

        m_Extent = extent;
        m_TraceExtent = { VansSSRTraceExtent(extent.width), VansSSRTraceExtent(extent.height) };
        if (!Allocate(device, graphics, maintenance))
        {
            ReleaseAtIdle(device);
            return;
        }

        m_HZB = hzb;
        BindGBufferAtIdle(passes);
    }

    bool VansVKSSR::Allocate(VkDevice& device, VkQueue graphics, VansVKCommandBuffer& maintenance)
    {
        const auto create = [&](Target target, VkFormat format, VkExtent2D extent)
        {
            auto texture = std::make_unique<VansTexture>();
            const auto index = static_cast<std::size_t>(target);
            if (!texture->InitTextureWithoutData(maintenance, extent.width, extent.height, 1,
                format, VK_IMAGE_VIEW_TYPE_2D, false, true))
            {
                VANS_LOG_ERROR("[SSR] Failed to create " << ImageNames[index]);
                return false;
            }
            m_Targets[index] = std::move(texture);
            return true;
        };

        if (!create(Target::Radiance, VK_FORMAT_R32G32B32A32_SFLOAT, m_TraceExtent) ||
            !create(Target::HitDistance, VK_FORMAT_R32_SFLOAT, m_TraceExtent) ||
            !create(Target::HistoryA, VK_FORMAT_R32G32B32A32_SFLOAT, m_Extent) ||
            !create(Target::HistoryB, VK_FORMAT_R32G32B32A32_SFLOAT, m_Extent) ||
            !create(Target::SurfaceA, VK_FORMAT_R32_UINT, m_Extent) ||
            !create(Target::SurfaceB, VK_FORMAT_R32_UINT, m_Extent))
            return false;

        // A same-size scene switch also replaces these images. Unwritten surface history is invalid.
        if (!maintenance.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
        {
            VANS_LOG_ERROR("[SSR] Failed to begin temporal surface initialization.");
            return false;
        }
        maintenance.ClearColorImage(*Image(Target::SurfaceA), VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{});
        maintenance.ClearColorImage(*Image(Target::SurfaceB), VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{});
        VkMemoryBarrier surfaceClear{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        surfaceClear.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        surfaceClear.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        maintenance.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { surfaceClear });
        if (!maintenance.EndCommandBufferRecord() ||
            !VansVKCommandBuffer::SubmitCommands(graphics, device,
                { maintenance.GetVKCommandBuffer() }, {}, {}, maintenance.m_CommandBufferFinishSubmitFence) ||
            !maintenance.ResetCommandBuffer(false))
        {
            VANS_LOG_ERROR("[SSR] Failed to initialize temporal surface history.");
            return false;
        }

        if (!create(Target::Result, VK_FORMAT_R32G32B32A32_SFLOAT, m_Extent))
            return false;

        // Each 8x8 tile stores a linear index and two 32-bit active-ray masks.
        constexpr VkDeviceSize tileSize = 8;
        constexpr VkDeviceSize tileRecordWords = 3;
        const VkDeviceSize tileGridWidth = (VkDeviceSize(m_TraceExtent.width) + tileSize - 1) / tileSize;
        const VkDeviceSize tileGridHeight = (VkDeviceSize(m_TraceExtent.height) + tileSize - 1) / tileSize;
        const VkDeviceSize tileCapacity = (std::max)(VkDeviceSize(1), tileGridWidth * tileGridHeight);
        const bool rayListReady = m_RayList.CreatVulkanBuffer(device,
            tileCapacity * tileRecordWords * sizeof(std::uint32_t), VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        const bool controlReady = m_TraceControl.CreatVulkanBuffer(device, 4u * sizeof(std::uint32_t),
            VK_FORMAT_R32_UINT, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!rayListReady || !controlReady)
        {
            VANS_LOG_ERROR("[VansVKDevice] Failed to create SSR ray-list resources.");
            return false;
        }

        VANS_LOG("[SSR] Trace=" << m_TraceExtent.width << "x" << m_TraceExtent.height
            << " temporal=" << m_Extent.width << "x" << m_Extent.height);

        auto& shaders = VansShaderManager::Get();
        m_ClassifyShader = shaders.FindComputeShader("SSRClassify");
        m_PrepareIndirectShader = shaders.FindComputeShader("SSRPrepareIndirect");
        m_TraceShader = shaders.FindComputeShader("SSRTrace");
        m_TemporalShader = shaders.FindComputeShader("SSRTemporalAA");
        if (!m_ClassifyShader || !m_PrepareIndirectShader || !m_TraceShader || !m_TemporalShader)
        {
            VANS_LOG_ERROR("[SSR] Required compute shaders are missing.");
            return false;
        }

        constexpr auto count = VansCommandRecordingConfig::MaximumFramesInFlight;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_Trace(m_TraceLayout, m_TraceSets, count);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_SSR_TemporalAA(m_TemporalLayout, m_TemporalSets, count);
        if (m_TraceSets.size() != count || m_TemporalSets.size() != count)
        {
            VANS_LOG_ERROR("[SSR] Failed to allocate frame descriptor sets.");
            return false;
        }
        return true;
    }

    void VansVKSSR::ReleaseAtIdle(VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_TraceSets);
        descriptors->ReleaseDescriptorSetLayout(m_TraceLayout);
        descriptors->DestroyDescriptorSet(m_TemporalSets);
        descriptors->ReleaseDescriptorSetLayout(m_TemporalLayout);
        m_RayList.DestroyVulkanBuffer(device);
        m_TraceControl.DestroyVulkanBuffer(device);
        for (auto& texture : m_Targets)
            texture.reset();
        m_HZB = nullptr;
        m_ClassifyShader = nullptr;
        m_PrepareIndirectShader = nullptr;
        m_TraceShader = nullptr;
        m_TemporalShader = nullptr;
    }

    VansVKImage* VansVKSSR::Image(Target target) const
    {
        const auto& texture = m_Targets[static_cast<std::size_t>(target)];
        return texture ? &texture->GetImage() : nullptr;
    }

    std::array<VansVKSSR::NamedImage, VansVKSSR::TargetCount> VansVKSSR::Images() const
    {
        std::array<NamedImage, TargetCount> images{};
        for (std::size_t index = 0; index < images.size(); ++index)
            images[index] = { ImageNames[index], Image(static_cast<Target>(index)) };
        return images;
    }

    VansVKSSR::BufferHandles VansVKSSR::GetBuffers() const
    {
        return { m_RayList.GetNativeBuffer(), m_TraceControl.GetNativeBuffer() };
    }

    void VansVKSSR::BindGBufferAtIdle(VansRenderPassManager& passes)
    {
        if (!m_HZB)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const auto sample = [&](VkDescriptorSet set, std::uint32_t binding, VansVKImage& image,
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ image.GetSampler(), image.GetImageView(), layout }});
        };
        const auto storage = [&](VkDescriptorSet set, std::uint32_t binding, Target target)
        {
            descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ VK_NULL_HANDLE, Image(target)->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        };
        const auto buffer = [&](VkDescriptorSet set, std::uint32_t binding, const VansVKBuffer& value)
        {
            descriptors->WriteBufferDescriptor(set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{ value.GetNativeBuffer(), 0, value.GetBufferSize() }});
        };

        auto& color = passes.GetColor();
        descriptors->BeginDescriptorUpdate();
        for (std::uint32_t slot = 0; slot < passes.GetGBufferFrameTargetCount(); ++slot)
        {
            auto& normal = passes.GetNormal(slot);
            auto& position = passes.GetGbuffer2(slot);
            auto& roughness = passes.GetGbuffer0(slot);
            auto& motion = passes.GetMotionVector(slot);
            const auto traceSet = m_TraceSets[slot];
            const auto temporalSet = m_TemporalSets[slot];

            sample(traceSet, SSR_TRACE_BINDING_NORMAL, normal);
            sample(traceSet, SSR_TRACE_BINDING_ROUGHNESS, roughness);
            sample(traceSet, SSR_TRACE_BINDING_POSITION, position);
            sample(traceSet, SSR_TRACE_BINDING_HIZ, *m_HZB, VK_IMAGE_LAYOUT_GENERAL);
            storage(traceSet, SSR_TRACE_BINDING_RESULT, Target::Radiance);
            storage(traceSet, SSR_TRACE_BINDING_HIT_DISTANCE, Target::HitDistance);
            buffer(traceSet, SSR_TRACE_BINDING_RAY_LIST, m_RayList);
            buffer(traceSet, SSR_TRACE_BINDING_CONTROL, m_TraceControl);
            sample(traceSet, SSR_TRACE_BINDING_COLOR, color, VK_IMAGE_LAYOUT_GENERAL);
            sample(traceSet, SSR_TRACE_BINDING_MOTION, motion);
            sample(temporalSet, SSR_TAA_BINDING_COLOR, *Image(Target::Radiance), VK_IMAGE_LAYOUT_GENERAL);
            sample(temporalSet, SSR_TAA_BINDING_POSITION, position);
            storage(temporalSet, SSR_TAA_BINDING_RESULT_A, Target::HistoryA);
            storage(temporalSet, SSR_TAA_BINDING_RESULT_B, Target::HistoryB);
            storage(temporalSet, SSR_TAA_BINDING_RESULT, Target::Result);
            sample(temporalSet, SSR_TAA_BINDING_MOTION_VECTOR, motion);
            sample(temporalSet, SSR_TAA_BINDING_NORMAL, normal);
            sample(temporalSet, SSR_TAA_BINDING_ROUGHNESS, roughness);
            storage(temporalSet, SSR_TAA_BINDING_SURFACE_A, Target::SurfaceA);
            storage(temporalSet, SSR_TAA_BINDING_SURFACE_B, Target::SurfaceB);
            sample(temporalSet, SSR_TAA_BINDING_HIT_DISTANCE, *Image(Target::HitDistance), VK_IMAGE_LAYOUT_GENERAL);
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKSSR::Record(VansVKCommandBuffer& computeCmd, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, const glm::vec2& jitterDelta)
    {
        if (!m_HZB)
            return;
        const VkCommandBuffer commandBuffer = computeCmd.GetVKCommandBuffer();
        // Both the single-queue path and the independent SSR submission run on graphics.
        constexpr Vans::VansGpuQueueLane queueLane = Vans::VansGpuQueueLane::Graphics;

        VkBuffer controlBuffer = m_TraceControl.GetNativeBuffer();
        const std::vector<VkDescriptorSet> traceSets = {
            globalSet, m_TraceSets[slot] };

        // rayCount and VkDispatchIndirectCommand share one 16-byte GPU buffer.
        // Resetting on the command buffer keeps the resource device-local and
        // avoids a host readback in the asynchronous rendering path.
        computeCmd.FillBuffer(controlBuffer, 0, m_TraceControl.GetBufferSize(), 0u);
        VkMemoryBarrier transferToClassify = {};
        transferToClassify.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        transferToClassify.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        transferToClassify.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        computeCmd.PipelineBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            { transferToClassify });

        {
            VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.Classify", queueLane);
            computeCmd.EnsureComputeShader(*m_ClassifyShader,
                { globalLayout, m_TraceLayout });
            computeCmd.DispatchCompute(*m_ClassifyShader,
                (m_TraceExtent.width + 7) / 8, (m_TraceExtent.height + 7) / 8, 1, traceSets);
        }
        VkMemoryBarrier classifyToPrepare = {};
        classifyToPrepare.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        classifyToPrepare.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        classifyToPrepare.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        computeCmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            { classifyToPrepare });

        {
            VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.PrepareIndirect", queueLane);
            computeCmd.EnsureComputeShader(*m_PrepareIndirectShader,
                { globalLayout, m_TraceLayout });
            computeCmd.DispatchCompute(*m_PrepareIndirectShader, 1, 1, 1, traceSets);
        }

        VkMemoryBarrier prepareToTrace = {};
        prepareToTrace.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        prepareToTrace.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        prepareToTrace.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        computeCmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            { prepareToTrace });

        {
            VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.Trace", queueLane);
            computeCmd.EnsureComputeShader(*m_TraceShader,
                { globalLayout, m_TraceLayout });
            computeCmd.DispatchComputeIndirect(
                *m_TraceShader, controlBuffer, sizeof(uint32_t), traceSets,
                &jitterDelta, sizeof(jitterDelta));
        }
        VkMemoryBarrier traceToTemporal{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        traceToTemporal.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        traceToTemporal.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        computeCmd.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            { traceToTemporal });
        {
            VANS_GPU_SCOPE_LANE(commandBuffer, "SSR.TemporalAA", queueLane);
            computeCmd.EnsureComputeShader(*m_TemporalShader, { globalLayout, m_TemporalLayout });
            computeCmd.DispatchCompute(*m_TemporalShader, (m_Extent.width + 7) / 8, (m_Extent.height + 7) / 8, 1,
                { globalSet, m_TemporalSets[slot] },
                &jitterDelta, sizeof(jitterDelta));
        }
    }
}
