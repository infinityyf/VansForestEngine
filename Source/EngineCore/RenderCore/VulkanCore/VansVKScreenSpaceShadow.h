#pragma once

#include "../ShadowCore/VansScreenSpaceShadowSettings.h"
#include "VansVKBuffer.h"
#include <glm/glm.hpp>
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

    class VansVKScreenSpaceShadow
    {
    public:
        VansVKScreenSpaceShadow();
        ~VansVKScreenSpaceShadow();

        void Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
            VansRenderPassManager& passes, VansVKImage& hzb,
            const VansScreenSpacePunctualShadowSettings& settings);
        void BindGBufferAtIdle(VansRenderPassManager& passes, VansVKImage* hzb);
        void ReleaseAtIdle(VkDevice& device);
        void UploadSettingsAtIdle(const VansScreenSpacePunctualShadowSettings& settings);
        void Record(VansVKCommandBuffer& commands, std::uint32_t gbufferSlot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet);

        VansVKImage* Result() const;
        VansVKImage* CascadeMinMax() const;
        VkDescriptorBufferInfo ParamsBinding() const;

    private:
        struct alignas(16) Parameters
        {
            glm::vec4 screenSize{0.0f};
            glm::vec4 punctualRayParams{0.0f};
            glm::vec4 directionalRayParams{1.75f, 0.080f, 0.020f, 48.0f};
            glm::vec4 fadeParams{32.0f, 70.0f, 1.0f, 0.95f};
        };
        static_assert(sizeof(Parameters) == 64, "Screen-space shadow parameter layout must match GLSL");

        void BindCascadeMips(VansRenderPassManager& passes);

        std::unique_ptr<VansTexture> m_Result;
        std::unique_ptr<VansTexture> m_CascadeMinMax;
        VansVKBuffer m_ParamsBuffer;
        Parameters m_Params;
        VkExtent2D m_Extent{};
        std::uint32_t m_BaseSize = 0;
        std::uint32_t m_MipCount = 0;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_MinMaxLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
        std::vector<VkDescriptorSet> m_MinMaxSets;
        VansComputeShader* m_Shader = nullptr;
        VansComputeShader* m_MinMaxSeed = nullptr;
        VansComputeShader* m_MinMaxReduce = nullptr;
    };
}
