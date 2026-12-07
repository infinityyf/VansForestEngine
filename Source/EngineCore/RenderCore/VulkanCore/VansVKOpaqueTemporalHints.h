#pragma once

#include "vulkan/vulkan.h"
#include <cstdint>
#include <vector>

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansVKImage;
class VansComputeShader;

class VansVKOpaqueTemporalHints
{
public:
    struct ResolveInputs
    {
        VansVKImage& hints;
        VansVKImage& reactive;
        VansVKImage* transparentReactive;
    };

    void BindPrograms();
    void Clear(VansVKCommandBuffer& commands, VansVKImage& hints, std::uint64_t frame);
    void Resolve(VansVKCommandBuffer& commands, const ResolveInputs& images,
        VkExtent2D extent, std::uint32_t slot, std::uint64_t frame);
    void ReleaseAtIdle();

private:
    VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_Sets;
    VansComputeShader* m_Resolve = nullptr;
    VansComputeShader* m_Compose = nullptr;
    std::uint64_t m_ClearedFrame = ~std::uint64_t{0};
    std::uint64_t m_ResolvedFrame = ~std::uint64_t{0};
};
}
