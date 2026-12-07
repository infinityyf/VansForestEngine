#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "VansVKImage.h"
#include <array>
#include <vector>

namespace VansGraphics
{
    class VansRenderPassManager;
    class VansVKDescriptorManager;

    struct VansTransmissionGlassBinding
    {
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;

        explicit operator bool() const { return set != VK_NULL_HANDLE; }
    };

    class VansVKTransmissionGlass
    {
    public:
        void InitializeAtIdle(VansRenderPassManager& passes, VansVKImage* ssrReflection);
        void BindSharedTargetsAtIdle(VansRenderPassManager& passes, VansVKImage* ssrReflection);
        void ReleaseAtIdle();

        VansTransmissionGlassBinding Binding(std::uint32_t slot) const;
        bool NeedsOpaqueDepthBinding(std::uint32_t slot, VkImageView view, std::uint64_t generation) const;
        void AppendOpaqueDepthBinding(VansVKDescriptorManager& descriptors, std::uint32_t slot,
            const VkDescriptorImageInfo& depth, std::uint64_t generation);

    private:
        struct OpaqueDepthBinding
        {
            VkImageView view = VK_NULL_HANDLE;
            std::uint64_t generation = 0;
        };

        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
        std::array<OpaqueDepthBinding, VansCommandRecordingConfig::MaximumFramesInFlight> m_OpaqueDepthBindings{};
        bool m_Ready = false;
    };
}
