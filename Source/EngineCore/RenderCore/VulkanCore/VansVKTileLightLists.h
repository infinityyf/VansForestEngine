#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "VansVKBuffer.h"
#include <array>
#include <cstdint>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansVKCommandBuffer;

    class VansVKTileLightLists
    {
    public:
        struct ReadBindings
        {
            VkDescriptorBufferInfo header;
            VkDescriptorBufferInfo indices;
        };

        void Initialize(VkDevice& device, VkExtent2D extent);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute);
        ReadBindings GetReadBindings(std::uint32_t slot) const;

    private:
        struct Frame
        {
            VansVKBuffer header;
            VansVKBuffer indices;
            VansVKBuffer projectedLights;
        };

        std::array<Frame, VansCommandRecordingConfig::MaximumFramesInFlight> m_Frames;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
        VansVKBuffer m_Params;
        VansComputeShader* m_Shader = nullptr;
        std::uint32_t m_GroupsX = 0;
        std::uint32_t m_GroupsY = 0;
    };
}
