#pragma once

#include "../VansRenderRuntimeConfig.h"
#include "VansVKImage.h"
#include <array>
#include <atomic>
#include <vector>

namespace VansGraphics
{
    class VansComputeShader;
    class VansGraphicsShader;
    class VansIESProfileManager;
    class VansRayTracing;
    class VansRenderPassManager;
    class VansScene;
    class VansTexture;
    class VansVKCommandBuffer;
    class VansVKDescriptorManager;
    struct GlobalStateData;
    struct VansFrameSubmitNode;
    struct VansTransparencyResolveParamsGPU;
    struct VansVKAmbientSkyCache;

    struct VansHairLightingBinding
    {
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool usesGI = false;

        explicit operator bool() const { return set != VK_NULL_HANDLE; }
    };

    struct VansHairRenderFrame
    {
        VansRenderPassManager& passes;
        VansScene& scene;
        VansVKCommandBuffer& command;
        GlobalStateData& state;
        std::uint32_t slot;
    };

    class VansVKHair
    {
    public:
        void Initialize(VkDevice device);
        void ShutdownAtIdle();
        void ReleaseTargetsAtIdle();
        void ReleaseLightingAtIdle();
        void PrepareLightingAtIdle(VansRenderPassManager& passes, VansIESProfileManager& ies,
            VansTexture* sky, const VansRayTracing& gi, const VansVKAmbientSkyCache& ambient);
        void RefreshLightingAtIdle(VansTexture* sky, const VansRayTracing& gi, const VansVKAmbientSkyCache& ambient);
        void PrepareCompositeAtIdle(VansRenderPassManager& passes);
        void RebindFrameTargetsAtIdle(VansRenderPassManager& passes);

        bool NeedsOpaqueDepthBinding(std::uint32_t slot, VkImageView view, std::uint64_t generation) const;
        void AppendOpaqueDepthBinding(VansVKDescriptorManager& descriptors, std::uint32_t slot,
            const VkDescriptorImageInfo& depth, std::uint64_t generation);
        bool LightingReady() const { return m_LightingReady; }
        VansHairLightingBinding LightingBindingForCapture(std::uint32_t slot) const;

        void RecordVisibility(const VansHairRenderFrame& frame);
        void RecordDepthResolve(const VansHairRenderFrame& frame, const VansTransparencyResolveParamsGPU* packedRegion);
        void RecordBaseLighting(const VansHairRenderFrame& frame, bool hasMedia, VkCommandBuffer timingCommand);
        void RecordMediaLighting(const VansHairRenderFrame& frame, const VansTransparencyResolveParamsGPU& region,
            bool packed, VkCommandBuffer timingCommand);
        void RecordComposite(const VansHairRenderFrame& frame);

        void RequestDebugPreview() { m_DebugRequested.store(true, std::memory_order_release); }
        VansVKImage* DebugPreview()
        {
            return m_DebugReady.load(std::memory_order_acquire) ? &m_DebugImage : nullptr;
        }
        bool RecordDebugPreview(const VansHairRenderFrame& frame);
        void AppendDebugWrite(VansFrameSubmitNode& node, bool written);

    private:
        void ReleaseCompositeAtIdle();
        VansHairLightingBinding LightingBinding(std::uint32_t slot) const;
        void RecordLightingDraws(const VansHairRenderFrame& frame, bool hasMedia);
        void RecordFullscreen(const VansHairRenderFrame& frame, VansGraphicsShader* shader,
            const VansTransparencyResolveParamsGPU* region);

        VkDevice m_Device = VK_NULL_HANDLE;
        VansGraphicsShader* m_DepthResolve = nullptr;
        VansGraphicsShader* m_PackedDepthResolve = nullptr;
        VansGraphicsShader* m_PackedLightingSeed = nullptr;
        VansGraphicsShader* m_CompositeShader = nullptr;
        VansComputeShader* m_DebugShader = nullptr;
        VkDescriptorSetLayout m_LightingLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_LightingSets;
        bool m_LightingReady = false;
        bool m_UsesGI = false;
        std::array<VkImageView, VansCommandRecordingConfig::MaximumFramesInFlight> m_DepthViews{};
        std::array<std::uint64_t, VansCommandRecordingConfig::MaximumFramesInFlight> m_DepthGenerations{};
        VkDescriptorSetLayout m_CompositeLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_CompositeSets;
        std::atomic<bool> m_DebugRequested{false};
        std::atomic<bool> m_DebugReady{false};
        VansVKImage m_DebugImage;
        VkDescriptorSetLayout m_DebugLayout = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> m_DebugSets;
    };
}
