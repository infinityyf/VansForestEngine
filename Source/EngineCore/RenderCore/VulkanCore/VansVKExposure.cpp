#include "VansVKExposure.h"

#include "VansDescriptorSetLayouts.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "../../PostProcessCore/VansPostProcessProfile.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>

namespace VansGraphics
{
    VansVKExposure::VansVKExposure() = default;
    VansVKExposure::~VansVKExposure() = default;

    void VansVKExposure::Initialize(VkDevice& device, VkQueue& queue, VansVKCommandBuffer& maintenance,
        VansComputeShader* luminanceShader, VansComputeShader* adaptShader,
        const VansExposureAdaptParamsGPU& initialParams, VkExtent2D renderExtent)
    {
        m_Luminance = std::make_unique<VansTexture>();
        m_CurrentEV = std::make_unique<VansTexture>();
        m_Multiplier = std::make_unique<VansTexture>();
        m_Luminance->InitTextureWithoutData(maintenance,
            std::clamp((renderExtent.width+3u)/4u, 16u, 512u),
            std::clamp((renderExtent.height+3u)/4u, 16u, 512u), 1,
            VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_CurrentEV->InitTextureWithoutData(maintenance, 1, 1, 1,
            VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        m_Multiplier->InitTextureWithoutData(maintenance, 1, 1, 1,
            VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

        if (maintenance.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
        {
            VkClearColorValue initialEV{};
            VkClearColorValue initialMultiplier{};
            initialMultiplier.float32[0] = 1.0f;
            maintenance.ClearColorImage(m_CurrentEV->GetImage(), VK_IMAGE_LAYOUT_GENERAL, initialEV);
            maintenance.ClearColorImage(m_Multiplier->GetImage(), VK_IMAGE_LAYOUT_GENERAL, initialMultiplier);
            VkMemoryBarrier clearToExposure{};
            clearToExposure.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            clearToExposure.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            clearToExposure.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            maintenance.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, { clearToExposure });
            const bool initialized = maintenance.EndCommandBufferRecord()
                && VansVKCommandBuffer::SubmitCommands(queue, device, { maintenance.GetVKCommandBuffer() },
                    {}, {}, maintenance.m_CommandBufferFinishSubmitFence)
                && maintenance.ResetCommandBuffer(false);
            if (!initialized)
                VANS_LOG_ERROR("[Exposure] Failed to initialize exposure state textures");
        }
        else
        {
            VANS_LOG_ERROR("[Exposure] Failed to record exposure state initialization");
        }

        m_LuminanceShader = luminanceShader;
        m_AdaptShader = adaptShader;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureLuminance(
            m_LuminanceLayout, m_LuminanceSets, static_cast<uint32_t>(m_Params.size()));
        VansDescriptorSetLayoutFactory::CreateAndAllocate_ExposureAdapt(
            m_AdaptLayout, m_AdaptSets, static_cast<uint32_t>(m_Params.size()));
        for (VansVKBuffer& buffer : m_Params)
        {
            buffer.CreatVulkanBuffer(device, sizeof(initialParams), VK_FORMAT_R32_SFLOAT,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            buffer.SetBufferData(&initialParams, 0, sizeof(initialParams));
        }
    }

    void VansVKExposure::ReleaseAtIdle(VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_LuminanceSets);
        descriptors->ReleaseDescriptorSetLayout(m_LuminanceLayout);
        descriptors->DestroyDescriptorSet(m_AdaptSets);
        descriptors->ReleaseDescriptorSetLayout(m_AdaptLayout);
        for (VansVKBuffer& buffer : m_Params)
            buffer.DestroyVulkanBuffer(device);
        m_Luminance.reset();
        m_CurrentEV.reset();
        m_Multiplier.reset();
        m_LuminanceShader = nullptr;
        m_AdaptShader = nullptr;
        m_BoundColorAllocations.fill(0);
    }

    VansVKExposureImages VansVKExposure::Images() const
    {
        return {
            m_Luminance ? &m_Luminance->GetImage() : nullptr,
            m_CurrentEV ? &m_CurrentEV->GetImage() : nullptr,
            m_Multiplier ? &m_Multiplier->GetImage() : nullptr
        };
    }

    void VansVKExposure::UpdateBindings(uint32_t slot, VansVKImage& sceneColor)
    {
        const auto allocation = sceneColor.GetAllocationRevision();
        if (m_BoundColorAllocations[slot] == allocation)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        const auto images = Images();
        const auto luminanceSet = m_LuminanceSets[slot];
        const auto adaptSet = m_AdaptSets[slot];
        const auto& params = m_Params[slot];

        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(luminanceSet, EXPOSURE_LUM_BINDING_SRC_COLOR,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ sceneColor.GetSampler(), sceneColor.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
        descriptors->WriteImageDescriptor(luminanceSet, EXPOSURE_LUM_BINDING_LUM_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{ images.luminance->GetSampler(), images.luminance->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        descriptors->CommitDescriptorUpdates();

        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(adaptSet, EXPOSURE_ADAPT_BINDING_LUM_IN,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ images.luminance->GetSampler(), images.luminance->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        descriptors->WriteImageDescriptor(adaptSet, EXPOSURE_ADAPT_BINDING_EXP_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{ images.currentEV->GetSampler(), images.currentEV->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        descriptors->WriteBufferDescriptor(adaptSet, EXPOSURE_ADAPT_BINDING_PARAMS,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {{ params.GetNativeBuffer(), 0, params.GetBufferSize() }});
        descriptors->WriteImageDescriptor(adaptSet, EXPOSURE_ADAPT_BINDING_FSR_EXP_OUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{ images.multiplier->GetSampler(), images.multiplier->GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
        descriptors->CommitDescriptorUpdates();

        m_BoundColorAllocations[slot] = allocation;
    }

    void VansVKExposure::Record(VansVKCommandBuffer& commands, uint32_t slot, VansVKImage& sceneColor,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        bool autoExposure, const VansExposureAdaptParamsGPU* params)
    {
        VANS_GPU_SCOPE(commands.GetVKCommandBuffer(), "Exposure");
        if (!m_AdaptShader || slot >= m_AdaptSets.size() || slot >= m_LuminanceSets.size())
            return;

        if (params)
            m_Params[slot].SetBufferData(params, 0, sizeof(*params));
        UpdateBindings(slot, sceneColor);
        if (autoExposure || (params && params->m_EnableLocalExposure))
        {
            if (!m_LuminanceShader)
                return;
            commands.EnsureComputeShader(*m_LuminanceShader, { globalLayout, m_LuminanceLayout });
            const auto extent=Images().luminance->GetImageCreateInfo().extent;
            commands.DispatchCompute(*m_LuminanceShader, (extent.width+7u)/8u, (extent.height+7u)/8u, 1,
                { globalSet, m_LuminanceSets[slot] });

            VkMemoryBarrier luminanceToAdapt{};
            luminanceToAdapt.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            luminanceToAdapt.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            luminanceToAdapt.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, { luminanceToAdapt });
        }

        commands.EnsureComputeShader(*m_AdaptShader, { globalLayout, m_AdaptLayout });
        commands.DispatchCompute(*m_AdaptShader, 1, 1, 1, { globalSet, m_AdaptSets[slot] });
    }
}
