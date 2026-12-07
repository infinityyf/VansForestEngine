#pragma once

#include "vulkan/vulkan.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansRenderPassManager;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKImage;

    class VansVKHZB
    {
    public:
        VansVKHZB();
        ~VansVKHZB();

        void Initialize(VansVKCommandBuffer& maintenance, VkExtent2D extent, VansRenderPassManager& passes);
        void BindGBufferAtIdle(VansRenderPassManager& passes);
        void ReleaseAtIdle();

        void Record(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet);

        VansVKImage* SceneDepth() const;
        VansVKImage* OcclusionDepth() const;
        std::uint32_t MipCount() const { return m_MipCount; }

    private:
        struct Pyramid
        {
            std::unique_ptr<VansTexture> texture;
            VansComputeShader* seedShader = nullptr;
            VansComputeShader* reduceShader = nullptr;
            VkDescriptorSetLayout seedLayout = VK_NULL_HANDLE;
            VkDescriptorSetLayout reduceLayout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> seedSets;
            std::vector<VkDescriptorSet> reduceSets;
        };

        void BindMips();

        Pyramid m_SceneDepth;
        Pyramid m_OcclusionDepth;
        VkExtent2D m_Extent{};
        std::uint32_t m_MipCount = 0;
    };
}
