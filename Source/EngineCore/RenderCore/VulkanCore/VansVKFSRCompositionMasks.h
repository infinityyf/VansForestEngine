#pragma once

#include "vulkan/vulkan.h"
#include <cstdint>
#include <vector>

namespace VansGraphics
{
class VansComputeShader;
class VansVKCommandBuffer;
class VansVKImage;

class VansVKFSRCompositionMasks
{
public:
    struct TransparentInputs
    {
        VansVKImage& reactive;
        VansVKImage& composition;
        VansVKImage& coverage;
        VansVKImage& opaqueReactive;
    };

    void BindPrograms();
    void RecordTransparent(VansVKCommandBuffer& commands, std::uint32_t slot, VkExtent2D extent,
        const TransparentInputs& images);
    void RecordOpaqueReactive(VansVKCommandBuffer& commands, std::uint32_t slot, VkExtent2D extent,
        VansVKImage& reactive, VansVKImage& opaqueReactive);
    void ReleaseTransparentDescriptorsAtIdle();
    void ReleaseAtIdle();

private:
    struct Program
    {
        bool AllocateDescriptors(const std::vector<VkDescriptorSetLayoutBinding>& bindings);
        void ReleaseDescriptors();

        VansComputeShader* shader = nullptr;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets;
    };

    Program m_Transparent;
    Program m_Opaque;
};
}
