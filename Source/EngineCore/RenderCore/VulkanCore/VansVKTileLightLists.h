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

        void Initialize(VkDevice& device, VkExtent2D extent, std::uint32_t count, bool rect = true);
        bool GrowAtIdle(VkDevice& device, std::uint32_t count);
        void TrimAtIdle(VkDevice& device, std::uint32_t count);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet, bool asyncCompute);
        ReadBindings GetReadBindings(std::uint32_t slot) const;

    private:
        std::uint32_t m_WordsPerTile = 0;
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
        VkExtent2D m_Grid{};
    };
}
