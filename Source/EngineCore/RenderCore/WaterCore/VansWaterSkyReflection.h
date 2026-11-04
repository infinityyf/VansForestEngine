#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKImage.h"
#include "VansWaterSkyReflectionHistory.h"

#include <array>
#include <glm/glm.hpp>

namespace VansGraphics
{
    class VansComputeShader;
    class VansVKCommandBuffer;
    class VansVKDevice;
    class VansVolumetricCloudSystem;

    // 水面私有环境；不发布到全局 IBL、GI 或局部反射探针。
    class VansWaterSkyReflection final
    {
    public:
        static constexpr std::uint32_t Resolution = 128;
        static constexpr std::uint32_t MipCount = 8;
        struct CapturePushConstants { glm::vec4 originRelativeToCamera; };

        bool Initialize(VansVKDevice& device);
        void Shutdown();
        bool Record(VansVKCommandBuffer& commandBuffer,
            VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
            VansVolumetricCloudSystem& clouds, const glm::vec3& originRelativeToCamera);
        void ResolveRecordedFrame(bool accepted) { m_History.Resolve(accepted); }
        VkDescriptorImageInfo SpecularDescriptor(std::uint32_t slot);
        struct ResourceImages { VkImage radiance; VkImage specular; };
        ResourceImages Images(std::uint32_t slot);

    private:
        struct FrameResources
        {
            VansVKImage radiance;
            VansVKImage specular;
            VkImageView radianceStorage = VK_NULL_HANDLE;
            VkImageView radianceCubeArray = VK_NULL_HANDLE;
            std::array<VkImageView, MipCount> specularStorage{};
            VkDescriptorSet captureSet = VK_NULL_HANDLE;
            std::array<VkDescriptorSet, MipCount> filterSets{};
        };
        std::array<FrameResources, VansCommandRecordingConfig::MaximumFramesInFlight> m_Frames;
        VansWaterSkyReflectionHistory m_History;
        VansVKDevice* m_Device = nullptr;
        VansComputeShader* m_CaptureShader = nullptr;
        VansComputeShader* m_FilterShader = nullptr;
        VkDescriptorSetLayout m_CaptureLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_FilterLayout = VK_NULL_HANDLE;
    };
}
