#pragma once

#include "VansVKBuffer.h"
#include "../VansRenderRuntimeConfig.h"
#include "../SkyLightingCore/VansAmbientSkyCacheParameters.h"
#include <array>
#include <vector>
#include <memory>

namespace VansGraphics
{
    class VansComputeShader;
    class VansGIMemoryPublication;
    class VansVKDevice;
    class VansGIWorld;
    class VansTexture;
    class VansVKImage;
    struct VansAmbientSkyFrameWork;
    struct GIAmbientSkyCacheSettings;

    // 图片和采样参数由缓存拥有，生命周期沿用设备维护安全点。
    struct VansVKAmbientSkyCache
    {
        VansVKAmbientSkyCache();
        ~VansVKAmbientSkyCache();

        struct FrameInput
        {
            const GIAmbientSkyCacheSettings& settings;
            const VansGIWorld* world;
            VkDescriptorSetLayout globalLayout;
            VkDescriptorSet globalSet;
            glm::vec3 cameraPosition;
            uint32_t slot;
            uint32_t debugMode;
            bool asyncCompute;
            bool logUpdate;
        };

        void Initialize(VansVKDevice& device, VansVKCommandBuffer& command,
            const GIAmbientSkyCacheSettings& settings, const glm::vec3& cameraPosition, bool hasWorld);
        void Destroy(VkDevice device);
        void RecordUpdate(VansVKCommandBuffer& command, const FrameInput& input, VansAmbientSkyFrameWork& work);
        void ResolveRecordedFrame(bool submitted);
        void Invalidate();
        bool HasRecordedFrame() const { return m_FrameRecorded; }
        std::array<VansVKImage*, 3> GetImages() const;
        const VansVKBuffer& InfoBuffer(uint32_t slot) const { return info[slot]; }

        VansComputeShader* shader = nullptr;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> params;
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> info;
        glm::vec3 origin{0.0f};
        glm::ivec3 ringOffset{0};
        bool initialized = false;
        uint32_t frameOffset = 0u;
    private:
        void RefreshMemory() const;
        std::array<std::unique_ptr<VansTexture>, 3> m_Images;
        bool m_FrameRecorded = false;
        std::shared_ptr<VansGIMemoryPublication> m_MemoryPublication;
    };
}
