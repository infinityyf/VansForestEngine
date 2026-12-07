#pragma once

#include "../AmbientOcclusionCore/VansGTAO.h"
#include "vulkan/vulkan.h"
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansRenderPassManager;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKImage;

    class VansVKGTAO
    {
    public:
        struct Images
        {
            VansVKImage* depth;
            VansVKImage* edges;
            VansVKImage* raw;
            VansVKImage* result;
        };

        VansVKGTAO();
        ~VansVKGTAO();

        void Initialize(VkPhysicalDevice physicalDevice, bool storageImageExtendedFormats,
            VansVKCommandBuffer& maintenance, VkExtent2D extent);
        void BindGBufferAtIdle(VansRenderPassManager& gbuffer);
        void ReleaseAtIdle();

        void RecordDepth(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute);
        void RecordMain(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute);
        void RecordDenoise(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute);

        Images GetImages() const;

    private:
        struct Stage
        {
            VansComputeShader* shader = nullptr;
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            std::vector<VkDescriptorSet> sets;
        };

        std::unique_ptr<VansTexture> m_Depth;
        std::unique_ptr<VansTexture> m_Raw;
        std::unique_ptr<VansTexture> m_Edges;
        std::unique_ptr<VansTexture> m_Result;
        VkExtent2D m_Extent{};
        VkExtent2D m_SearchExtent{};
        VansGTAOParameters m_Parameters;
        Stage m_DepthStage;
        Stage m_MainStage;
        Stage m_DenoiseStage;
    };
}
