#include "VansVKHZB.h"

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
    VansVKHZB::VansVKHZB() = default;
    VansVKHZB::~VansVKHZB() = default;

    void VansVKHZB::Initialize(VansVKCommandBuffer& maintenance, VkExtent2D extent, VansRenderPassManager& passes, bool occlusion)
    {
        auto& shaders = VansShaderManager::Get();
        m_Extent = extent;
        m_Pyramids.resize(occlusion ? 2 : 1);
        constexpr auto slotCount = VansCommandRecordingConfig::MaximumFramesInFlight;
        for (auto& pyramid : m_Pyramids)
        {
            const bool scene = &pyramid == m_Pyramids.data();
            pyramid.seedShader = shaders.FindComputeShader("HIZSeed");
            pyramid.reduceShader = shaders.FindComputeShader(scene ? "HIZ" : "OcclusionHIZ");
            if (!pyramid.seedShader || !pyramid.reduceShader)
                throw std::runtime_error("Required HZB shader is missing");
            pyramid.texture = std::make_unique<VansTexture>();
            if (!pyramid.texture->InitTextureWithoutData(maintenance, extent.width, extent.height, 1,
                VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, true, true))
                throw std::runtime_error("HZB image allocation failed");
            VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZSeed(pyramid.seedLayout, pyramid.seedSets, slotCount);
            if (pyramid.seedSets.size() != slotCount)
                throw std::runtime_error("HZB seed frame descriptor allocation failed");
        }

        // Record the same number of levels for both pyramids, bounded by the short axis.
        m_MipCount = 1 + static_cast<std::uint32_t>(std::floor(std::log2((std::min)(extent.width, extent.height))));
        if (m_MipCount > 1)
        {
            for (auto& pyramid : m_Pyramids)
            {
                VansDescriptorSetLayoutFactory::CreateAndAllocate_HIZ(
                    pyramid.reduceLayout, pyramid.reduceSets, m_MipCount - 1);
                if (pyramid.reduceSets.size() != m_MipCount - 1)
                    throw std::runtime_error("HZB reduction descriptor allocation failed");
            }
            BindMips();
        }
        BindGBufferAtIdle(passes);
    }

    void VansVKHZB::BindMips()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (auto& pyramid : m_Pyramids)
        {
            auto& image = pyramid.texture->GetImage();
            for (std::uint32_t mip = 1; mip < m_MipCount; ++mip)
            {
                const auto set = pyramid.reduceSets[mip - 1];
                descriptors->WriteImageDescriptor(set, HIZ_BINDING_SOURCE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{ image.GetSampler(), image.GetImageMipView(mip - 1), VK_IMAGE_LAYOUT_GENERAL }});
                descriptors->WriteImageDescriptor(set, HIZ_BINDING_RESULT, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{ image.GetSampler(), image.GetImageMipView(mip), VK_IMAGE_LAYOUT_GENERAL }});
            }
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKHZB::BindGBufferAtIdle(VansRenderPassManager& passes)
    {
        if (m_MipCount == 0)
            return;

        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        for (std::uint32_t slot = 0; slot < passes.GetGBufferFrameTargetCount(); ++slot)
        {
            auto& position = passes.GetGbuffer2(slot);
            for (auto& pyramid : m_Pyramids)
            {
                auto& output = pyramid.texture->GetImage();
                const auto set = pyramid.seedSets[slot];
                descriptors->WriteImageDescriptor(set, HIZ_SEED_BINDING_POSITION, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    {{ position.GetSampler(), position.GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }});
                descriptors->WriteImageDescriptor(set, HIZ_SEED_BINDING_HIZ_MIP0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    {{ output.GetSampler(), output.GetImageMipView(0), VK_IMAGE_LAYOUT_GENERAL }});
            }
        }
        descriptors->CommitDescriptorUpdates();
    }

    void VansVKHZB::ReleaseAtIdle()
    {
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        for (auto& pyramid : m_Pyramids)
        {
            descriptors->DestroyDescriptorSet(pyramid.seedSets);
            descriptors->ReleaseDescriptorSetLayout(pyramid.seedLayout);
            descriptors->DestroyDescriptorSet(pyramid.reduceSets);
            descriptors->ReleaseDescriptorSetLayout(pyramid.reduceLayout);
        }
        m_Pyramids.clear();
        m_MipCount = 0;
    }

    VansVKImage* VansVKHZB::SceneDepth() const
    {
        return m_Pyramids.empty() ? nullptr : &m_Pyramids.front().texture->GetImage();
    }

    VansVKImage* VansVKHZB::OcclusionDepth() const
    {
        return m_Pyramids.size() < 2 ? nullptr : &m_Pyramids.back().texture->GetImage();
    }

    void VansVKHZB::Record(VansVKCommandBuffer& commands, std::uint32_t slot,
        VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet)
    {
        const auto seedGroupsX = static_cast<std::uint32_t>(std::ceilf(m_Extent.width / 16.0f));
        const auto seedGroupsY = static_cast<std::uint32_t>(std::ceilf(m_Extent.height / 16.0f));
        for (auto& pyramid : m_Pyramids)
        {
            commands.EnsureComputeShader(*pyramid.seedShader, { globalLayout, pyramid.seedLayout });
            commands.DispatchCompute(*pyramid.seedShader, seedGroupsX, seedGroupsY, 1,
                { globalSet, pyramid.seedSets[slot] });
        }

        VkMemoryBarrier writeToRead{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        writeToRead.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        writeToRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { writeToRead });

        for (std::uint32_t mip = 1; mip < m_MipCount; ++mip)
        {
            const auto width = (std::max)(1u, m_Extent.width >> mip);
            const auto height = (std::max)(1u, m_Extent.height >> mip);
            const auto groupsX = static_cast<std::uint32_t>(std::ceilf(width / 16.0f));
            const auto groupsY = static_cast<std::uint32_t>(std::ceilf(height / 16.0f));
            for (auto& pyramid : m_Pyramids)
            {
                commands.EnsureComputeShader(*pyramid.reduceShader, { globalLayout, pyramid.reduceLayout });
                commands.DispatchCompute(*pyramid.reduceShader, groupsX, groupsY, 1,
                    { globalSet, pyramid.reduceSets[mip - 1] });
            }
            commands.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, { writeToRead });
        }
    }
}
