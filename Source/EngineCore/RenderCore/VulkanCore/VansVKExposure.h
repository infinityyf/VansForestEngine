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
    struct VansExposureAdaptParamsGPU;

    struct VansVKExposureImages
    {
        VansVKImage* luminance;
        VansVKImage* currentEV;
        VansVKImage* multiplier;
    };

    // Shared log-luminance resources for histogram metering and local exposure.
    // The renderer supplies the writable frame slot and scene color.
    class VansVKExposure
    {
    public:
        VansVKExposure();
        ~VansVKExposure();

        void Initialize(VkDevice& device, VkQueue& queue, VansVKCommandBuffer& maintenance,
            VansComputeShader* luminanceShader, VansComputeShader* adaptShader,
            const VansExposureAdaptParamsGPU& initialParams, VkExtent2D renderExtent);
        void ReleaseAtIdle(VkDevice& device);
        void Record(VansVKCommandBuffer& commands, uint32_t slot, VansVKImage& sceneColor,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            bool autoExposure, const VansExposureAdaptParamsGPU* params);
        VansVKExposureImages Images() const;

    private:
        void UpdateBindings(uint32_t slot, VansVKImage& sceneColor);

        std::unique_ptr<VansTexture> m_Luminance;
        std::unique_ptr<VansTexture> m_CurrentEV;
        std::unique_ptr<VansTexture> m_Multiplier;
        VansComputeShader* m_LuminanceShader = nullptr;
        VansComputeShader* m_AdaptShader = nullptr;
        VkDescriptorSetLayout m_LuminanceLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_AdaptLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_LuminanceSets;
        std::vector<VkDescriptorSet> m_AdaptSets;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_Params;
        std::array<uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_BoundColorAllocations{};
    };
}
