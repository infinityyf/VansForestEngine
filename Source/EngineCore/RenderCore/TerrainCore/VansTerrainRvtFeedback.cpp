#include "VansTerrainRvtFeedback.h"
#include "VansTerrainRvtDiagnostics.h"

#include "../VansShaderManager.h"
#include "../VulkanCore/VansRenderGraphVulkanSync.h"
#include "../VulkanCore/VansVKCommandBuffer.h"
#include "../VulkanCore/VansVKDescriptorManager.h"
#include "../../Util/VansProfiler.h"
#include "../../../../EngineAssets/Shaders/Terrain/PcgRvtDecalLayout.h"
#include "../../../../EngineAssets/Shaders/Terrain/TerrainRvtFeedbackLayout.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace VansGraphics
{
    namespace
    {
        constexpr uint32_t FeedbackTableSize = TERRAIN_RVT_FEEDBACK_TABLE_CAPACITY;
        constexpr uint32_t FeedbackScale = TERRAIN_RVT_FEEDBACK_SCALE;
        constexpr uint32_t FeedbackGroupSize = TERRAIN_RVT_FEEDBACK_GROUP_SIZE;

        struct FeedbackEntry
        {
            uint32_t key;
            uint32_t pixels;
        };
        static_assert(sizeof(FeedbackEntry) == 8);
        static_assert(sizeof(FeedbackEntry) == TERRAIN_RVT_FEEDBACK_ENTRY_BYTES);
        constexpr VkDeviceSize FeedbackBytes = TERRAIN_RVT_FEEDBACK_READBACK_BYTES;

        struct FeedbackParameters
        {
            float worldSize, inverseFocal, baseMipBias, reserved;
            uint32_t baseAxis, pcgAxis, width, height;
        };
        static_assert(sizeof(FeedbackParameters) == 32);

        bool EnsureBuffer(VkDevice& device, VansVKBuffer& buffer, VkDeviceSize bytes,
            VkBufferUsageFlags usage, VkMemoryPropertyFlags memory, bool mapped = false)
        {
            if (buffer.GetNativeBuffer() != VK_NULL_HANDLE && buffer.GetBufferSize() >= bytes)
                return !mapped || buffer.PersistentMap();

            VansVKBuffer replacement;
            if (!replacement.CreatVulkanBuffer(device, bytes, VK_FORMAT_UNDEFINED, usage, memory) ||
                (mapped && !replacement.PersistentMap()))
            {
                replacement.DestroyVulkanBuffer(device);
                return false;
            }
            buffer.DestroyVulkanBuffer(device);
            buffer = std::move(replacement);
            return true;
        }

        void DecodeDemand(std::vector<VansTerrainRvtRequest>& requests, const FeedbackEntry* entries, uint32_t baseAxis)
        {
            requests.clear();
            if (baseAxis == 0)
                return;
            constexpr uint32_t maxAxis = PCG_RVT_DECAL_MAX_AXIS;
            for (uint32_t i = 0; i < FeedbackTableSize; ++i)
            {
                const auto entry = entries[i];
                if (entry.key == 0 || entry.pixels == 0)
                    continue;
                const uint32_t index = entry.key - 1;
                const uint32_t mip = index / (maxAxis * maxAxis);
                const uint32_t x = index / maxAxis % maxAxis;
                const uint32_t z = index % maxAxis;
                if (mip < 32 && x < (baseAxis >> mip) && z < (baseAxis >> mip))
                    requests.push_back({mip, x, z, entry.pixels});
            }
        }
    }

    VansTerrainRvtFeedback::VansTerrainRvtFeedback(VkDevice device, uint32_t frameSlots)
        : m_Device(device), m_Shader(VansShaderManager::Get().FindComputeShader("TerrainRvtFeedback")),
          m_FrameSlots(frameSlots)
    {
        m_Sets.reserve(m_Frames.size());
    }

    VansTerrainRvtFeedback::~VansTerrainRvtFeedback()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_Sets);
        if (m_Layout != VK_NULL_HANDLE)
            descriptors->ReleaseDescriptorSetLayout(m_Layout);
        for (auto& frame : m_Frames)
            DestroyFrameResources(frame);
    }

    void VansTerrainRvtFeedback::DestroyFrameResources(Frame& frame)
    {
        frame.output.DestroyVulkanBuffer(m_Device);
        frame.readback.DestroyVulkanBuffer(m_Device);
        frame.coverage.DestroyVulkanBuffer(m_Device);
        frame.preview.DestroyVulkanImage(m_Device);
        frame = {};
    }

    bool VansTerrainRvtFeedback::AllocateFrameSets(uint32_t frameSlots)
    {
        std::vector<VkDescriptorSet> sets;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (!descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(frameSlots - m_Sets.size(), m_Layout),
            sets, VansDescriptorLifetimeRole::ScenePersistent))
            return false;
        m_Sets.insert(m_Sets.end(), sets.begin(), sets.end());
        return true;
    }

    bool VansTerrainRvtFeedback::GrowFrameSlotsAtIdle(uint32_t frameSlots)
    {
        if (frameSlots <= m_FrameSlots)
            return true;
        if (m_Layout && !AllocateFrameSets(frameSlots))
            return false;
        m_FrameSlots = frameSlots;
        return true;
    }

    void VansTerrainRvtFeedback::ShrinkFrameSlotsAtIdle(uint32_t frameSlots, uint64_t sceneEpoch)
    {
        if (frameSlots >= m_FrameSlots)
            return;
        if (frameSlots < m_Sets.size())
        {
            std::vector<VkDescriptorSet> retired(m_Sets.begin() + frameSlots, m_Sets.end());
            VansVKDescriptorManager::GetInstance()->DestroyDescriptorSet(retired);
            m_Sets.resize(frameSlots);
        }
        for (uint32_t slot = frameSlots; slot < m_FrameSlots; ++slot)
        {
            ConsumeRetired(slot, sceneEpoch);
            DestroyFrameResources(m_Frames[slot]);
        }
        m_FrameSlots = frameSlots;
        m_HasPreview = m_HasPreview && std::any_of(m_Frames.begin(), m_Frames.begin() + frameSlots,
            [](const auto& frame) { return frame.previewReady; });
    }

    void VansTerrainRvtFeedback::ConsumeRetired(uint32_t slot, uint64_t sceneEpoch)
    {
        VANS_PROFILE_SCOPE("Terrain RVT::FeedbackReadback", Vans::ProfileCategory::RenderPrepare);
        auto& frame = m_Frames.at(slot);
        if (!std::exchange(frame.submitted, false) || frame.sceneEpoch != sceneEpoch ||
            frame.serial <= m_LatestSerial)
            return;

        frame.readback.InvalidateMappedRange(0, FeedbackBytes);
        const auto* entries = static_cast<const FeedbackEntry*>(frame.readback.GetMappedPtr());
        DecodeDemand(m_Base, entries, frame.baseAxis);
        DecodeDemand(m_Pcg, entries + FeedbackTableSize, frame.pcgAxis);
        const auto* dropped = reinterpret_cast<const uint32_t*>(entries + TERRAIN_RVT_FEEDBACK_ENTRY_COUNT);
        m_BaseDropped = dropped[0];
        m_PcgDropped = dropped[1];
        m_BaseAxis = frame.baseAxis;
        m_PcgAxis = frame.pcgAxis;
        m_CoverageGeneration = frame.coverageGeneration;
        m_LatestSerial = frame.serial;
    }

    bool VansTerrainRvtFeedback::Prepare(VansVKCommandBuffer& command, uint32_t slot, uint64_t frameSerial,
        VansVKImage& receiver, VansVKImage& position, VkDeviceSize coverageBytes)
    {
        VANS_PROFILE_SCOPE("Terrain RVT::FeedbackPrepare", Vans::ProfileCategory::RenderPrepare);
        if (slot >= m_FrameSlots)
            return false;
        auto& frame = m_Frames.at(slot);
        frame.preparedSerial = 0;
        if (position.GetImage() == VK_NULL_HANDLE || receiver.GetImage() == VK_NULL_HANDLE ||
            position.GetImageView() == VK_NULL_HANDLE || receiver.GetImageView() == VK_NULL_HANDLE ||
            position.GetSampler() == VK_NULL_HANDLE || receiver.GetSampler() == VK_NULL_HANDLE)
            return false;
        const auto source = position.GetImageDimension();
        const auto receiverSize = receiver.GetImageDimension();
        if (source.width == 0 || source.height == 0 || receiverSize.width != source.width ||
            receiverSize.height != source.height)
            return false;

        if (!m_Shader)
            return false;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        if (m_Layout == VK_NULL_HANDLE)
        {
            constexpr auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
            const std::vector<VkDescriptorSetLayoutBinding> bindings{
                {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr},
                {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr},
                {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr},
                {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr},
                {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr}
            };
            if (!descriptors->CreateDesciptorSetLayout(bindings, m_Layout))
                return false;
            if (!AllocateFrameSets(m_FrameSlots))
            {
                descriptors->ReleaseDescriptorSetLayout(m_Layout);
                m_Layout = VK_NULL_HANDLE;
                return false;
            }
        }
        command.EnsureComputeShader(*m_Shader, {m_Layout});
        if (!m_Shader->GetComputePipeline())
            return false;

        constexpr auto outputUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (coverageBytes < sizeof(uint32_t))
            coverageBytes = sizeof(uint32_t);
        const auto previousCoverage = frame.coverage.GetNativeBuffer();
        if (!EnsureBuffer(m_Device, frame.output, FeedbackBytes, outputUsage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            !EnsureBuffer(m_Device, frame.readback, FeedbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, true) ||
            !EnsureBuffer(m_Device, frame.coverage, coverageBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true))
            return false;
        if (previousCoverage != frame.coverage.GetNativeBuffer())
            frame.uploadedCoverageGeneration = UINT64_MAX;

        const VkExtent3D previewExtent{(source.width + FeedbackScale - 1) / FeedbackScale,
            (source.height + FeedbackScale - 1) / FeedbackScale, 1};
        if (!frame.preview.HasResources() || frame.preview.GetImageDimension().width != previewExtent.width ||
            frame.preview.GetImageDimension().height != previewExtent.height)
        {
            VansVKImage replacement;
            if (!replacement.CreateVulkanImage(m_Device, previewExtent, VK_FORMAT_R8G8B8A8_UNORM, 1, 1,
                VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT,
                false, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            {
                replacement.DestroyVulkanImage(m_Device);
                return false;
            }
            frame.preview.DestroyVulkanImage(m_Device);
            frame.preview = std::move(replacement);
            frame.previewReady = false;
        }

        const auto set = m_Sets.at(slot);
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(set, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->WriteImageDescriptor(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{receiver.GetSampler(), receiver.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->WriteBufferDescriptor(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{frame.output.GetNativeBuffer(), 0, FeedbackBytes}});
        descriptors->WriteBufferDescriptor(set, 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{frame.coverage.GetNativeBuffer(), 0, coverageBytes}});
        descriptors->WriteImageDescriptor(set, 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{VK_NULL_HANDLE, frame.preview.GetImageView(), VK_IMAGE_LAYOUT_GENERAL}});
        descriptors->CommitDescriptorUpdates();
        frame.sourceExtent = source;
        frame.preparedSerial = frameSerial;
        return true;
    }

    void VansTerrainRvtFeedback::Record(VansVKCommandBuffer& command, uint32_t slot, uint64_t frameSerial,
        float worldSize, float projectionY, float baseMipBias,
        uint32_t baseAxis, uint32_t pcgAxis, const std::vector<uint32_t>& pcgCoverage,
        uint64_t coverageGeneration, uint64_t sceneEpoch)
    {
        auto& frame = m_Frames.at(slot);
        if (frame.preparedSerial != frameSerial)
            throw std::logic_error("Terrain RVT feedback must be prepared before terrain and decal draws.");
        const uint32_t coverageBits = pcgAxis != 0 && pcgAxis <= PCG_RVT_DECAL_MAX_AXIS
            ? (4 * pcgAxis * pcgAxis - 1) / 3 : 0;
        if (coverageBits == 0 || pcgCoverage.size() < (coverageBits + 31) / 32)
            pcgAxis = 0;
        if ((!baseAxis && !pcgAxis) || !std::isfinite(worldSize) || worldSize <= 0.0f)
            throw std::logic_error("Terrain RVT feedback requires an active terrain domain.");
        const VkDeviceSize coverageBytes = pcgAxis ? pcgCoverage.size() * sizeof(uint32_t) : sizeof(uint32_t);
        if (coverageBytes > frame.coverage.GetBufferSize())
            throw std::logic_error("Terrain RVT feedback coverage changed after frame preparation.");
        if (frame.sceneEpoch != sceneEpoch || frame.uploadedCoverageGeneration != coverageGeneration ||
            frame.pcgAxis != pcgAxis)
        {
            const uint32_t empty = 0;
            frame.coverage.UpdateMapped(pcgAxis ? pcgCoverage.data() : &empty, 0, coverageBytes);
            frame.uploadedCoverageGeneration = coverageGeneration;
        }
        const auto previewExtent = frame.preview.GetImageDimension();
        const auto set = m_Sets.at(slot);

        VANS_GPU_SCOPE(command.GetVKCommandBuffer(), "Terrain RVT Feedback");
        const auto output = frame.output.GetNativeBuffer();
        const auto readback = frame.readback.GetNativeBuffer();
        command.FillBuffer(output, 0, FeedbackBytes, 0);
        VkMemoryBarrier inputs{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        inputs.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT |
            VK_ACCESS_TRANSFER_WRITE_BIT;
        inputs.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {inputs});

        const auto previewLayout = frame.preview.GetImageLayout();
        const bool fresh = previewLayout == VK_IMAGE_LAYOUT_UNDEFINED;
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, frame.preview,
            fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT :
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            fresh ? 0u : VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            previewLayout, VK_IMAGE_LAYOUT_GENERAL);

        const auto source = frame.sourceExtent;
        const float focal = std::max(1.0f, std::abs(projectionY) * source.height * 0.5f);
        const FeedbackParameters params{worldSize, 1.0f / focal, baseMipBias, 0.0f,
            baseAxis, pcgAxis, source.width, source.height};
        command.DispatchCompute(*m_Shader, (previewExtent.width + FeedbackGroupSize - 1) / FeedbackGroupSize,
            (previewExtent.height + FeedbackGroupSize - 1) / FeedbackGroupSize, 1, {set}, &params, sizeof(params));
        frame.output.SetBufferMemoryBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {output, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED});
        command.CopyBuffer(output, readback, 0, 0, FeedbackBytes);
        frame.readback.SetBufferMemoryBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT, {readback, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
                VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED});
        VansRenderGraphVulkanSyncRecorder::RecordImageTransition(command, frame.preview,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);

        frame.serial = frameSerial;
        frame.sceneEpoch = sceneEpoch;
        frame.coverageGeneration = coverageGeneration;
        frame.baseAxis = baseAxis;
        frame.pcgAxis = pcgAxis;
        frame.recorded = true;
    }

    void VansTerrainRvtFeedback::FinishFrame(uint32_t slot, bool accepted)
    {
        auto& frame = m_Frames.at(slot);
        if (!std::exchange(frame.recorded, false))
            return;
        frame.submitted = accepted;
        if (accepted)
        {
            frame.previewReady = true;
            m_HasPreview = true;
        }
        else if (!frame.previewReady)
            frame.preview.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
    }

    void VansTerrainRvtFeedback::ResetDemand()
    {
        m_Base.clear();
        m_Pcg.clear();
        m_BaseAxis = m_PcgAxis = 0;
        m_CoverageGeneration = 0;
        m_BaseDropped = m_PcgDropped = 0;
        m_HasPreview = false;
        for (auto& frame : m_Frames)
        {
            frame.submitted = false;
            frame.preparedSerial = 0;
        }
    }

    std::vector<VansVKImage*> VansTerrainRvtFeedback::PreviewImages()
    {
        std::vector<VansVKImage*> images;
        if (m_HasPreview)
        {
            images.reserve(m_FrameSlots);
            for (uint32_t slot = 0; slot < m_FrameSlots; ++slot)
                images.push_back(&m_Frames[slot].preview);
        }
        return images;
    }

    void VansTerrainRvtFeedback::AppendDiagnostics(TerrainRvtDiagnostics& diagnostics) const
    {
        for (const auto& frame : m_Frames)
            diagnostics.allocatedBytes += frame.output.GetAllocationSize() + frame.readback.GetAllocationSize() +
                frame.coverage.GetAllocationSize() + frame.preview.GetAllocationSize();
        diagnostics.feedbackFrame = m_BaseAxis || m_PcgAxis ? m_LatestSerial : 0;
        diagnostics.feedbackBaseRequests = static_cast<uint32_t>(m_Base.size());
        diagnostics.feedbackPcgRequests = static_cast<uint32_t>(m_Pcg.size());
        diagnostics.feedbackBaseDropped = m_BaseDropped;
        diagnostics.feedbackPcgDropped = m_PcgDropped;
    }
}
