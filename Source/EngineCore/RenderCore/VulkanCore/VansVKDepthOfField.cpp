#include "VansVKDepthOfField.h"

#include "../../PostProcessCore/VansPostProcessProfile.h"
#include "../../Util/VansProfiler.h"
#include "VansDescriptorSetLayouts.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>

namespace VansGraphics
{
    VansVKDepthOfField::VansVKDepthOfField() = default;
    VansVKDepthOfField::~VansVKDepthOfField() = default;

    void VansVKDepthOfField::Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
        VansComputeShader* shader, const VansDepthOfFieldParamsGPU& initialParams)
    {
        m_Result = std::make_unique<VansTexture>();
        m_Result->InitTextureWithoutData(maintenance, (std::max)(extent.width, 1u), (std::max)(extent.height, 1u), 1,
            VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_Shader = shader;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_DepthOfField(
            m_Layout, m_Sets, VansCommandRecordingConfig::MaximumFramesInFlight);
        for (VansVKBuffer& buffer : m_Params)
        {
            buffer.CreatVulkanBuffer(device, sizeof(initialParams), VK_FORMAT_R32_SFLOAT,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            buffer.SetBufferData(&initialParams, 0, sizeof(initialParams));
        }
    }

    void VansVKDepthOfField::ReleaseAtIdle(VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_Sets);
        descriptors->ReleaseDescriptorSetLayout(m_Layout);
        for (VansVKBuffer& buffer : m_Params)
            buffer.DestroyVulkanBuffer(device);
        m_Result.reset();
        m_Shader = nullptr;
        m_BoundAllocations.fill({});
    }

    VansVKImage* VansVKDepthOfField::Result() const
    {
        return m_Result ? &m_Result->GetImage() : nullptr;
    }

    void VansVKDepthOfField::UpdateBindings(std::uint32_t slot, VansVKImage& sceneColor, VansVKImage& gbufferPosition)
    {
        const std::array allocations{sceneColor.GetAllocationRevision(), gbufferPosition.GetAllocationRevision()};
        if (m_BoundAllocations[slot] == allocations)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const auto set = m_Sets[slot];
        auto& output = m_Result->GetImage();
        const auto& params = m_Params[slot];
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(set, DOF_BINDING_SRC_COLOR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ sceneColor.GetSampler(), sceneColor.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptors->WriteImageDescriptor(set, DOF_BINDING_GBUFFER2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ gbufferPosition.GetSampler(), gbufferPosition.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptors->WriteImageDescriptor(set, DOF_BINDING_DST_COLOR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{ output.GetSampler(), output.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        descriptors->WriteBufferDescriptor(set, DOF_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            {{ params.GetNativeBuffer(), 0, params.GetBufferSize() }});
        descriptors->CommitDescriptorUpdates();
        m_BoundAllocations[slot] = allocations;
    }

    void VansVKDepthOfField::Record(VansVKCommandBuffer& commands, std::uint32_t slot, VansVKImage& sceneColor,
        VansVKImage& gbufferPosition, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        const VansDepthOfFieldParamsGPU* params)
    {
        VANS_GPU_SCOPE(commands.GetVKCommandBuffer(), "Depth Of Field");
        if (!m_Shader || !m_Result || slot >= m_Sets.size() ||
            gbufferPosition.GetImageView() == VK_NULL_HANDLE || m_Params[slot].GetNativeBuffer() == VK_NULL_HANDLE)
            return;
        if (params)
            m_Params[slot].SetBufferData(params, 0, sizeof(*params));
        UpdateBindings(slot, sceneColor, gbufferPosition);

        const auto extent = m_Result->GetImage().GetImageDimension();
        const auto groupsX = (std::max)(extent.width + 7u, 8u) / 8u;
        const auto groupsY = (std::max)(extent.height + 7u, 8u) / 8u;
        commands.EnsureComputeShader(*m_Shader, { globalLayout, m_Layout });
        commands.DispatchCompute(*m_Shader, groupsX, groupsY, 1, { globalSet, m_Sets[slot] });

        VkMemoryBarrier outputToReaders{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        outputToReaders.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        outputToReaders.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, {outputToReaders});
    }

    void VansVKDepthOfField::ResolveInto(VansVKCommandBuffer& commandBuffer, VansVKImage& target)
    {
        if (!m_Result)
            return;
        auto& source = m_Result->GetImage();
        const VkExtent3D sourceExtent = source.GetImageDimension();
        const VkExtent3D targetExtent = target.GetImageDimension();
        const VkExtent3D copyExtent =
        {
            std::min(sourceExtent.width, targetExtent.width),
            std::min(sourceExtent.height, targetExtent.height),
            std::min(sourceExtent.depth, targetExtent.depth)
        };
        if (copyExtent.width == 0 || copyExtent.height == 0 || copyExtent.depth == 0)
        {
            return;
        }

        const VkImageLayout oldSourceLayout = source.GetImageLayout();
        const VkImageLayout oldTargetLayout = target.GetImageLayout();

        VkImageMemoryBarrier toCopy[2]{};
        toCopy[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        toCopy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toCopy[0].oldLayout = oldSourceLayout;
        toCopy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toCopy[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[0].image = source.GetImage();
        toCopy[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        toCopy[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        toCopy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toCopy[1].oldLayout = oldTargetLayout;
        toCopy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toCopy[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[1].image = target.GetImage();
        toCopy[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        commandBuffer.PipelineBarrier(
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            {}, {}, { toCopy[0], toCopy[1] });

        VkImageCopy copyRegion{};
        copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copyRegion.extent = copyExtent;
        commandBuffer.CopyImageRegions(
            source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            { copyRegion });

        VkImageMemoryBarrier toShader[2]{};
        toShader[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toShader[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toShader[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        toShader[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toShader[0].newLayout = oldSourceLayout;
        toShader[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[0].image = source.GetImage();
        toShader[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        toShader[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toShader[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toShader[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT |
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        toShader[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toShader[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        toShader[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[1].image = target.GetImage();
        toShader[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        commandBuffer.PipelineBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            {}, {}, { toShader[0], toShader[1] });

        source.SetTrackedImageLayout(oldSourceLayout);
        target.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
}
