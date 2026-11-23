#pragma once
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansVKBuffer.h"
#include "../VansRenderRuntimeConfig.h"
#include <array>
#include <chrono>
#include <memory>
#include "VansSkyLightingTypes.h"

namespace Vans { struct VansSceneSkyLightingSettingsConfig; }

namespace VansGraphics
{
    class VansVKDevice;
    class VansAtmosphereSystem;
    struct VansAtmosphereLightingFrame;
    class VansVolumetricCloudSystem;
    class VansQueueTimelines;
    class VansCrossFrameResourceLedger;
    struct VansQueueTimelinePoint;
    // 世界天空照明源的唯一 GPU 资源所有者。
    class VansSkyLighting
    {
    public:
        VansSkyLighting();
        ~VansSkyLighting();
        struct CapturePushConstants { std::array<float, 4> groundRadianceLimit; };
        struct CaptureInfo
        {
            bool enabled = false;
            std::array<float, 3> groundRadianceLimit{};
            std::array<float, 3> planetCenterRelativeToCaptureMeters{};
            float planetBottomRadiusMeters = 0.0f;
        };
        bool Initialize(VansVKDevice& device, VansVKCommandBuffer& commandBuffer,
            VansAtmosphereSystem& atmosphere, VansVolumetricCloudSystem& clouds,
            const Vans::VansSceneSkyLightingSettingsConfig& settings,
            const VansAtmosphereLightingFrame& lighting);
        enum class RebuildResult { Unchanged, Submitted, Failed };
        RebuildResult BeginRebuild(VansVKDevice& device, VansAtmosphereSystem& atmosphere,
            VansVolumetricCloudSystem& clouds, const Vans::VansSceneSkyLightingSettingsConfig& settings,
            VansQueueTimelines& timelines, VansCrossFrameResourceLedger* ledger,
            const VansQueueTimelinePoint& inputsReady, bool force,
            const VansAtmosphereLightingFrame& lighting);
        bool HasPendingRebuild() const { return bool(m_Pending); }
        VansQueueTimelinePoint RebuildCompletion() const;
        VkResult PollRebuild();
        // 只在旧消费者已完成且候选已就绪的发布边界调用。
        VansQueueTimelinePoint PublishRebuild(float intensity);
        void DiscardRebuild();
        void Destroy(VkDevice device);
        bool UploadFrame(const VansSkyLightingFrame& frame, std::uint32_t slot);
        VansSkyLightingFrame ResolveFrame(float intensity) const;
        uint64_t ContentIdentity() const { return m_Resources ? m_Resources->sourceHash : 0; }
        std::string CaptureSourceKey(float authoredIntensity) const;
        VansTexture* Radiance() const { return m_Resources ? m_Resources->radiance.get() : nullptr; }
        VansTexture* DiffuseIrradiance() const { return m_Resources ? m_Resources->diffuse.get() : nullptr; }
        VansTexture* SpecularRadiance() const { return m_Resources ? m_Resources->specular.get() : nullptr; }
        const VansVKBuffer& SH() const { return m_Resources->sh; }
        const CaptureInfo& GetCaptureInfo() const { return m_Resources->captureInfo; }
        const VansVKBuffer& Parameters(std::uint32_t slot) const { return m_Parameters.at(slot); }
    private:
        struct CaptureInputs;
        struct CaptureWork;
        struct Resources
        {
            VkDevice device = VK_NULL_HANDLE;
            std::unique_ptr<VansTexture> radiance, diffuse, specular;
            VansVKBuffer sh;
            CaptureInfo captureInfo;
            uint64_t sourceHash = 0;
            ~Resources();
        };
        bool PrepareCaptureInputs(VansVKDevice& device,
            VansAtmosphereSystem& atmosphere, VansVolumetricCloudSystem& clouds,
            const Vans::VansSceneSkyLightingSettingsConfig& settings,
            const VansAtmosphereLightingFrame& lighting, CaptureInputs& inputs) const;
        bool RecordCapture(VansVKCommandBuffer& command, const CaptureInputs& inputs,
            const Vans::VansSceneSkyLightingSettingsConfig& settings, CaptureWork& work);
        void LogPublication(float intensity) const;
        std::unique_ptr<Resources> m_Resources;
        std::unique_ptr<CaptureWork> m_Pending;
        std::chrono::steady_clock::time_point m_NextAutomaticCheck{};
        std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight> m_Parameters;
    };
}
