#pragma once
#include "VansParticleSurfaceRenderer.h"
#include "VansParticleGpuDispatch.h"
#include "VansParticleRenderHistory.h"
#include "../GeometryCore/VansPolylineMeshBuilder.h"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace VansGraphics
{
class VansVKDevice;
struct VansRenderViewSnapshot;
struct VansRenderParticleFrameData;
struct VansParticleDrawItem
{
    const VansParticleSurfaceRenderer* material = nullptr;
    glm::vec3 center{0};
    VkDeviceSize vertexOffset = 0;
    VkDeviceSize indexOffset = 0;
    VkDeviceSize instanceOffset = 0;
    // 视锥剔除前的 GPU 实例流；CPU 直接使用 instanceOffset。
    VkDeviceSize casterOffset = 0;
    float casterRadius = 0;
    VkBuffer instanceBuffer=VK_NULL_HANDLE;
    VkBuffer indirectBuffer=VK_NULL_HANDLE;
    VkDeviceSize indirectOffset=0;
    std::uint32_t indexCount = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t vertexCount = 0;
    VansRenderOBB ribbonCaptureBounds;
    bool ribbon = false;
    std::uint32_t sortKeyOffsetWords=0; // Final (depth key, birth slot) pairs in indirectBuffer.
    std::uint32_t motionOffsetWords=0;
    bool motionDataAvailable=false;
};
struct VansParticleRenderDiagnostics
{
    std::uint64_t uploadBytes = 0;
    std::uint64_t birthUploadBytes=0;
    std::uint32_t fieldSlots=0,residentFieldSlots=0;
    std::uint32_t simulationDispatches=0,compactionDispatches=0,savedDispatches=0;
    std::uint32_t gpuBatches=0,gpuPoints=0,cpuExpandedPoints=0;
    std::uint32_t poolSlots=0,sortedPoints=0,indirectDraws=0,programPoints=0;
    std::uint64_t allocatedBytes = 0;
    std::uint32_t drawCount = 0;
    std::uint32_t droppedDraws = 0;
    std::uint32_t rejectedRibbonPoints = 0;
    std::uint32_t splitRibbonRuns = 0;
    uint32_t unsupportedOutputs=0;
    bool probes=false;
    double prepareMilliseconds = 0;
};
class VansParticleRenderSystem final
{
public:
    ~VansParticleRenderSystem();
    void Prepare(VansVKDevice& device, VkDescriptorSetLayout globalLayout, VkDescriptorSet globalSet,
        const VansRenderViewSnapshot& view, const std::vector<VansRenderParticleFrameData>& particles);
    // Editor writes only the request. Prepare latches it once for every pass of this frame.
    void RequestLightingView(uint32_t mode) const
    { m_LightingView.store(mode<=13 || (mode>=1000 && mode<=1360) ? mode : 0,std::memory_order_relaxed); }
    void RecordGpuBatches(VansVKCommandBuffer& cmd,uint32_t slot);
    void ResolveRecordedFrame(bool accepted)
    {
        m_History.ResolveRecordedFrame(accepted);
        m_Gpu.ResolveRecordedFrame(accepted);
        for (auto& weak : m_FrameArrays)
            if (auto frames = weak.lock()) frames->Resolve(accepted);
    }
    std::uint64_t MotionResourceBytesPerSlot() const;
    const std::string& HistoryPreparationError() const { return m_HistoryError; }
    void Shutdown(); // 调用方先等待 GPU；与场景既有卸载边界一致。
    const std::vector<VansParticleDrawItem>& DrawItems() const { return m_DrawItems; }
    VkBuffer UploadBuffer() const;
    bool UsesProbeLighting() const { return m_UsesProbeLighting && !m_DrawItems.empty(); }
    VansRenderOBB QueryCaptureBounds(const VansParticleDrawItem& item, const VansRenderViewSnapshot& view,
        std::uint32_t instanceIndex) const;
    VansParticleRenderDiagnostics Diagnostics() const { std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); return m_PublishedDiagnostics; }
private:
    mutable std::atomic<uint32_t> m_LightingView{0};
    VansParticleGpuDispatch m_Gpu;
    VansParticleFrameArray::Cache m_FrameArrays;
    bool BindProbeLighting(VansVKDevice& device);
    VkDescriptorSetLayout m_ProbeLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_ProbeSets;
    bool m_UsesProbeLighting = false;
    struct FrameUpload
    {
        VansVKBuffer buffer;
        VkDeviceSize capacity = 0;
        std::uint64_t motionReservation = 0;
        bool idle = false;
    };
    struct MaterialEntry
    {
        std::shared_ptr<const VansParticleRenderAsset> asset;
        struct Surface
        {
            std::unique_ptr<VansParticleSurfaceRenderer> renderer;
            uint32_t idleFrames = 0;
            bool bound = false;
            VkBuffer gpuHistory = VK_NULL_HANDLE;
        };
        std::vector<Surface> materials;
        bool used = false;
    };
    std::unordered_map<const VansParticleRenderAsset*, std::shared_ptr<MaterialEntry>> m_Materials;
    std::vector<std::unique_ptr<FrameUpload>> m_Uploads;
    std::vector<VansParticleDrawItem> m_DrawItems;
    std::vector<std::uint8_t> m_Staging;
    std::vector<std::uint8_t> m_HistoryStaging;
    struct DepthKey { float depth; std::uint32_t source; };
    std::vector<DepthKey> m_DepthOrder;
    VansParticleRenderHistory m_History;
    bool m_MotionEnabled=false;
    std::string m_HistoryError;
    std::uint64_t m_HistoryAlignment=16;
    std::uint32_t m_FrameSlot = 0;
    VkDevice m_Device = VK_NULL_HANDLE;
	std::uint64_t m_GBufferTargetGeneration = 0;
    VansParticleRenderDiagnostics m_Diagnostics, m_PublishedDiagnostics;
    mutable std::mutex m_DiagnosticsMutex;
};
}
