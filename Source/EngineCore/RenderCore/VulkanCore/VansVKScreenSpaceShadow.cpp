#include "VansVKScreenSpaceShadow.h"
#include "../../../../EngineAssets/Shaders/Deferred/SurfaceTiles.h"

#include "../VansRenderBootstrapSettings.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansShaderManager.h"
#include "VansDescriptorSetLayouts.h"
#include "VansRenderPass.h"
#include "VansShader.h"
#include "VansTexture.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace VansGraphics
{
    VansVKScreenSpaceShadow::VansVKScreenSpaceShadow() = default;
    VansVKScreenSpaceShadow::~VansVKScreenSpaceShadow() = default;

    void VansVKScreenSpaceShadow::Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
        VansRenderPassManager& passes, VansVKImage& hzb, const VansScreenSpacePunctualShadowSettings& settings)
    {
        m_Extent = { (std::max)(extent.width, 1u), (std::max)(extent.height, 1u) };
        m_Result = std::make_unique<VansTexture>();
        if (!m_Result->InitTextureWithoutData(maintenance, extent.width, extent.height, 1,
            VK_FORMAT_R16_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, false, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            throw std::runtime_error("Screen-space shadow image allocation failed");

        m_BaseSize = (std::max)(kVansRenderBootstrapSettings.cascadeShadowMapSize / 4u, 1u);
        const auto& radii = kVansRenderBootstrapSettings.cascadeFilterRadiusTexels;
        const float queryDiameter = (*std::max_element(radii.begin(), radii.end()) + 1.0f) * 2.0f;
        m_MipCount = (std::min)(
            1u + std::uint32_t(std::floor(std::log2(float(m_BaseSize)))),
            1u + std::uint32_t(std::ceil(std::log2((std::max)(queryDiameter * 0.25f, 1.0f)))));
        m_CascadeMinMax = std::make_unique<VansTexture>();
        if (!m_CascadeMinMax->InitTextureWithoutData(maintenance,
            int(m_BaseSize * kVansRenderBootstrapSettings.cascadeCount), int(m_BaseSize), 1,
            VK_FORMAT_R32G32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, true, true, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
            throw std::runtime_error("Cascade min/max image allocation failed");

        m_Params.screenSize = glm::vec4(float(m_Extent.width), float(m_Extent.height),
            1.0f / float(m_Extent.width), 1.0f / float(m_Extent.height));
        if (!m_ParamsBuffer.CreatVulkanBuffer(device, sizeof(m_Params), VK_FORMAT_R32_SFLOAT,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            throw std::runtime_error("Screen-space shadow parameter buffer allocation failed");
        UploadSettingsAtIdle(settings);

        auto& shaders = VansShaderManager::Get();
        m_Shader = shaders.FindComputeShader("ScreenSpaceShadow");
        m_MinMaxSeed = shaders.FindComputeShader("CascadeShadowMinMaxSeed");
        m_MinMaxReduce = shaders.FindComputeShader("CascadeShadowMinMaxReduce");
        if (!m_Shader || !m_MinMaxSeed || !m_MinMaxReduce)
            throw std::runtime_error("Required screen-space shadow compute shaders are missing");

        constexpr auto slotCount = VansCommandRecordingConfig::MaximumFramesInFlight;
        VansDescriptorSetLayoutFactory::CreateAndAllocate_ScreenSpaceShadow(m_Layout, m_Sets, slotCount);
        VansDescriptorSetLayoutFactory::CreateAndAllocate_CascadeShadowMinMax(m_MinMaxLayout, m_MinMaxSets, m_MipCount);
        if (m_Sets.size() != slotCount || m_MinMaxSets.size() != m_MipCount)
            throw std::runtime_error("Screen-space shadow descriptor allocation failed");
        BindCascadeMips(passes);
        BindGBufferAtIdle(passes, &hzb);
    }

    void VansVKScreenSpaceShadow::ReleaseAtIdle(VkDevice& device)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_Sets);
        descriptors->ReleaseDescriptorSetLayout(m_Layout);
        descriptors->DestroyDescriptorSet(m_MinMaxSets);
        descriptors->ReleaseDescriptorSetLayout(m_MinMaxLayout);
        m_ParamsBuffer.DestroyVulkanBuffer(device);
        m_Result.reset();
        m_CascadeMinMax.reset();
        m_Shader = nullptr;
        m_MinMaxSeed = nullptr;
        m_MinMaxReduce = nullptr;
    }

    void VansVKScreenSpaceShadow::UploadSettingsAtIdle(const VansScreenSpacePunctualShadowSettings& settings)
    {
        m_Params.punctualRayParams = glm::vec4(settings.maxTraceDistance, settings.thickness,
            settings.normalBias, static_cast<float>(settings.maxSteps));
        m_Params.fadeParams.w = settings.strength;
        if (m_ParamsBuffer.GetNativeBuffer() != VK_NULL_HANDLE)
            m_ParamsBuffer.SetBufferData(&m_Params, 0, sizeof(m_Params));
    }

    VansVKImage* VansVKScreenSpaceShadow::Result() const
    {
        return m_Result ? &m_Result->GetImage() : nullptr;
    }

    VansVKImage* VansVKScreenSpaceShadow::CascadeMinMax() const
    {
        return m_CascadeMinMax ? &m_CascadeMinMax->GetImage() : nullptr;
    }

    VkDescriptorBufferInfo VansVKScreenSpaceShadow::ParamsBinding() const
    {
        return { m_ParamsBuffer.GetNativeBuffer(), 0, m_ParamsBuffer.GetBufferSize() };
    }

    void VansVKScreenSpaceShadow::BindCascadeMips(VansRenderPassManager& passes)
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        auto& minMax = m_CascadeMinMax->GetImage();
        descriptors->BeginDescriptorUpdate();
        // Seed each packed cascade tile with the min and max of a 4x4 depth block.
        descriptors->WriteImageDescriptor(m_MinMaxSets[0], CASCADE_MIN_MAX_BINDING_INPUT,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{ passes.GetCascadeShadowSampler(), passes.GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
        descriptors->WriteImageDescriptor(m_MinMaxSets[0], CASCADE_MIN_MAX_BINDING_OUTPUT,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            {{ minMax.GetSampler(), minMax.GetImageMipView(0), VK_IMAGE_LAYOUT_GENERAL }});
        for (std::uint32_t mip = 1; mip < m_MipCount; ++mip)
        {
            descriptors->WriteImageDescriptor(m_MinMaxSets[mip], CASCADE_MIN_MAX_BINDING_INPUT,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ minMax.GetSampler(), minMax.GetImageMipView(mip - 1), VK_IMAGE_LAYOUT_GENERAL }});
            descriptors->WriteImageDescriptor(m_MinMaxSets[mip], CASCADE_MIN_MAX_BINDING_OUTPUT,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ minMax.GetSampler(), minMax.GetImageMipView(mip), VK_IMAGE_LAYOUT_GENERAL }});
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKScreenSpaceShadow::BindGBufferAtIdle(VansRenderPassManager& passes, VansVKImage* hzb)
    {
        if (!m_Result)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        auto& output = m_Result->GetImage();
        auto& minMax = m_CascadeMinMax->GetImage();
        auto& worldDepth = passes.GetWorldShadowImage();
        descriptors->BeginDescriptorUpdate();
        const auto sample = [&](VkDescriptorSet set, std::uint32_t binding, VansVKImage& input,
            VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        {
            descriptors->WriteImageDescriptor(set, binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ input.GetSampler(), input.GetImageView(), layout }});
        };
        for (std::uint32_t slot = 0; slot < passes.GetGBufferFrameTargetCount(); ++slot)
        {
            const auto set = m_Sets[slot];
            descriptors->WriteBufferDescriptor(set, SSS_BINDING_MATERIAL_TILES, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                {{passes.MaterialTiles(slot).GetNativeBuffer(), 0, VK_WHOLE_SIZE}});
            sample(set, SSS_BINDING_TERRAIN_HEIGHT_OFFSET, passes.GetTerrainShadowHeightOffset(slot));
            sample(set, SSS_BINDING_RECEIVER_MATERIAL, passes.GetGbuffer1(slot));
            sample(set, SSS_BINDING_NORMAL, passes.GetNormal(slot));
            sample(set, SSS_BINDING_GBUFFER2, passes.GetGbuffer2(slot));
            sample(set, SSS_BINDING_HIZ, *hzb, VK_IMAGE_LAYOUT_GENERAL);
            descriptors->WriteImageDescriptor(set, SSS_BINDING_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                {{ output.GetSampler(), output.GetImageView(), VK_IMAGE_LAYOUT_GENERAL }});
            descriptors->WriteBufferDescriptor(set, SSS_BINDING_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {ParamsBinding()});
            descriptors->WriteImageDescriptor(set, SSS_BINDING_CASCADE_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ passes.GetCascadeShadowSampler(), passes.GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
            descriptors->WriteImageDescriptor(set, SSS_BINDING_CASCADE_COMPARE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                {{ passes.GetCascadeShadowCompareSampler(), passes.GetCascadeShadowArrayView(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL }});
            sample(set, SSS_BINDING_WORLD_SHADOW, worldDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            const auto& worldParams = passes.GetWorldShadowSampleBuffer(slot);
            descriptors->WriteBufferDescriptor(set, SSS_BINDING_WORLD_SHADOW_PARAMS, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{ worldParams.GetNativeBuffer(), 0, sizeof(VansWorldShadowData) }});
            sample(set, SSS_BINDING_CASCADE_MIN_MAX, minMax, VK_IMAGE_LAYOUT_GENERAL);
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKScreenSpaceShadow::Record(VansVKCommandBuffer& commands, std::uint32_t gbufferSlot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet)
    {
        constexpr auto cascadeCount = kVansRenderBootstrapSettings.cascadeCount;
        commands.EnsureComputeShader(*m_MinMaxSeed, { m_MinMaxLayout });
        commands.DispatchCompute(*m_MinMaxSeed, (m_BaseSize + 7u) / 8u, (m_BaseSize + 7u) / 8u, cascadeCount,
            { m_MinMaxSets[0] });

        VkMemoryBarrier minMaxBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        minMaxBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        minMaxBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { minMaxBarrier });

        for (std::uint32_t mip = 1; mip < m_MipCount; ++mip)
        {
            const auto size = (std::max)(m_BaseSize >> mip, 1u);
            commands.EnsureComputeShader(*m_MinMaxReduce, { m_MinMaxLayout });
            commands.DispatchCompute(*m_MinMaxReduce, (size + 7u) / 8u, (size + 7u) / 8u, cascadeCount,
                { m_MinMaxSets[mip] });
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { minMaxBarrier });
        }

        commands.EnsureComputeShader(*m_Shader, { globalLayout, m_Layout });
        commands.DispatchCompute(*m_Shader, SurfaceTileGroups(m_Extent.width), SurfaceTileGroups(m_Extent.height), 1,
            { globalSet, m_Sets[gbufferSlot] });
        // The graphics queue reads this slot's classification in the tiled lighting vertex shader.
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, {minMaxBarrier});
    }
}
