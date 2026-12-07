#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "VansVKBuffer.h"
#include <array>
#include <memory>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKImage;
    struct VansDepthOfFieldParamsGPU;

    class VansVKDepthOfField
    {
    public:
        static constexpr const char* ResultName = "Runtime.PostProcess.DOF.Result";

        VansVKDepthOfField();
        ~VansVKDepthOfField();

        void Initialize(VkDevice& device, VansVKCommandBuffer& maintenance, VkExtent2D extent,
            VansComputeShader* shader, const VansDepthOfFieldParamsGPU& initialParams);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, std::uint32_t slot, VansVKImage& sceneColor,
            VansVKImage& gbufferPosition, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            const VansDepthOfFieldParamsGPU* params);
        void ResolveInto(VansVKCommandBuffer& commands, VansVKImage& sceneColor);
        VansVKImage* Result() const;

    private:
        void UpdateBindings(std::uint32_t slot, VansVKImage& sceneColor, VansVKImage& gbufferPosition);

        std::unique_ptr<VansTexture> m_Result;
        VansComputeShader* m_Shader = nullptr;
        VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_Sets;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_Params;
        std::array<std::array<std::uint64_t, 2>, VansCommandRecordingConfig::MaximumFramesInFlight> m_BoundAllocations{};
    };
}
