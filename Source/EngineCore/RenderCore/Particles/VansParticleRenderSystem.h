#pragma once
#include "VansParticleSurfaceRenderer.h"
#include "VansParticleRenderHistory.h"
#include "../GeometryCore/VansPolylineMeshBuilder.h"
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace VansGraphics
{
class VansScene;
class VansVKDevice;
struct VansRenderViewSnapshot;
struct VansRenderSceneFrameSnapshot;
struct VansParticleDrawItem
{
    const VansParticleSurfaceRenderer* material = nullptr;
    glm::vec3 center{0};
    VkDeviceSize vertexOffset = 0;
    VkDeviceSize indexOffset = 0;
    VkDeviceSize instanceOffset = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t vertexCount = 0;
    VansRenderOBB ribbonCaptureBounds;
    bool ribbon = false;
    std::uint32_t motionOffsetWords=0;
    bool motionDataAvailable=false;
};
struct VansParticleRenderDiagnostics
{
    std::uint64_t uploadBytes = 0;
    std::uint64_t allocatedBytes = 0;
    std::uint32_t drawCount = 0;
    std::uint32_t droppedDraws = 0;
    std::uint32_t rejectedRibbonPoints = 0;
    std::uint32_t splitRibbonRuns = 0;
    double prepareMilliseconds = 0;
};
class VansParticleRenderSystem final
{
public:
    ~VansParticleRenderSystem();
    void Prepare(VansVKDevice& device, VansScene& scene,
        const VansRenderViewSnapshot& view, const VansRenderSceneFrameSnapshot& snapshot);
    void ResolveRecordedFrame(bool accepted) { m_History.ResolveRecordedFrame(accepted); }
    std::uint64_t MotionResourceBytesPerSlot() const;
    const std::string& HistoryPreparationError() const { return m_HistoryError; }
    void Shutdown(); // 调用方先等待 GPU；与场景既有卸载边界一致。
    const std::vector<VansParticleDrawItem>& DrawItems() const { return m_DrawItems; }
    VkBuffer UploadBuffer() const;
    VansRenderOBB QueryCaptureBounds(const VansParticleDrawItem& item, const VansRenderViewSnapshot& view,
        std::uint32_t instanceIndex) const;
    VansParticleRenderDiagnostics Diagnostics() const { std::lock_guard<std::mutex> lock(m_DiagnosticsMutex); return m_PublishedDiagnostics; }
private:
    struct FrameUpload { VansVKBuffer buffer; VkDeviceSize capacity = 0; std::uint64_t motionReservation=0; };
    struct MaterialEntry
    {
        std::shared_ptr<const VansParticleRenderAsset> asset;
        std::vector<std::unique_ptr<VansParticleSurfaceRenderer>> materials;
        bool used = false;
    };
    std::unordered_map<const VansParticleRenderAsset*, std::shared_ptr<MaterialEntry>> m_Materials;
    std::vector<std::unique_ptr<FrameUpload>> m_Uploads;
    std::vector<VansParticleDrawItem> m_DrawItems;
    std::vector<std::uint8_t> m_Staging;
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
