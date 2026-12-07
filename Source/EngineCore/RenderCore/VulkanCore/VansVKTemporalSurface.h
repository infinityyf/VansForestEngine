#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "VansVKImage.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansVKCommandBuffer;
    struct VansFrameSubmitNode;
    struct VansTransparencyResolveParamsGPU;

    class VansVKTemporalSurface
    {
    public:
        struct SlotImages
        {
            VansVKImage depth, motion, coverage, reactive;

            std::array<VansVKImage*, 4> All() { return {&depth, &motion, &coverage, &reactive}; }
        };

        bool Matches(VkExtent2D extent, std::uint32_t slots) const;
        bool ConfigureAtIdle(VkDevice& device, VkExtent2D extent, std::uint32_t slots, std::string& error);
        void ReleaseTargetsAtIdle(VkDevice& device);
        void ReleaseAtIdle(VkDevice& device);

        void BeginFrame() { m_Published = false; }
        bool Published() const { return m_Published; }
        bool HasResources() const { return m_Layout != VK_NULL_HANDLE; }
        std::uint32_t SlotCount() const { return m_SlotCount; }
        SlotImages& Images(std::uint32_t slot) const { return *m_Images.at(slot); }

        void InitializeFrame(VansVKCommandBuffer& command, std::uint32_t slot,
            VansVKImage& opaqueDepth, VansVKImage& opaqueMotion,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet);
        void RecordWindow(VansVKCommandBuffer& command, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            const VansTransparencyResolveParamsGPU& region);
        void CompleteFrame(VansVKCommandBuffer& command, std::uint32_t slot);
        void AppendFrameResources(VansFrameSubmitNode& node, std::uint32_t slot) const;

    private:
        using ImageSlots = std::array<std::unique_ptr<SlotImages>, VansCommandRecordingConfig::MaximumFramesInFlight>;

        static void DestroyImages(VkDevice& device, ImageSlots& images);
        bool PrepareProgramAndDescriptors(std::string& error);
        void Dispatch(VansVKCommandBuffer& command, std::uint32_t slot,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            const VansTransparencyResolveParamsGPU& output);

        ImageSlots m_Images;
        VkExtent2D m_Extent{};
        std::uint32_t m_SlotCount = 0;
        bool m_Published = false;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
        VansComputeShader* m_Shader = nullptr;
    };
}
