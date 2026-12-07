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

    class VansVKPunctualShadowPreview
    {
    public:
        VansVKPunctualShadowPreview();
        ~VansVKPunctualShadowPreview();

        void Initialize(VansVKCommandBuffer& maintenance);
        void ReleaseAtIdle();
        bool Record(VansVKCommandBuffer& commands, std::uint32_t slot, VansRenderPassManager& passes);

        VansVKImage* Output() const;

    private:
        std::unique_ptr<VansTexture> m_Preview;
        VansComputeShader* m_Shader = nullptr;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
    };
}
