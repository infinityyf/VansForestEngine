#pragma once

#include "../../PhysicsCore/Cloth/VansClothPreparedMesh.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VulkanCore/VansVKBuffer.h"
#include <array>
#include <vector>

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansComputeShader;
struct VansFrameSubmitNode;
struct VansRenderClothGeometry;

// 同一 UV 岛的切线手性由映射方向决定。折叠时相邻三角形的副切线可能
// 相互抵消，不能根据接近零的合向量翻转手性。混合朝向的接缝保留几何判定。
inline void AccumulateClothUvOrientation(std::vector<std::uint8_t>& orientation,
    std::uint32_t a,std::uint32_t b,std::uint32_t c,float determinant)
{
    const std::uint8_t mask=determinant>1.e-8f?1:determinant< -1.e-8f?2:0;
    orientation[a]|=mask;orientation[b]|=mask;orientation[c]|=mask;
}

// RenderThread owns all mutable GPU state. The solver's working memory is never mapped here.
class VansClothGpuDeformer final
{
public:
    ~VansClothGpuDeformer();
    bool Initialize(VkDevice device, const VansEngine::VansClothPreparedMesh& mesh,
        const std::vector<VkBuffer>& vertices, const std::vector<VkBuffer>& history, std::string& error);
    bool Prepare(std::uint32_t slot, const VansRenderClothGeometry& geometry, std::string& error);
    void RetireSlot(std::uint32_t slot);
    struct Dispatch
    {
        VansClothGpuDeformer* deformer;
        std::uint32_t slot;
        bool generate,copyHistory,resetHistory;
    };
    static void RecordBatch(VansVKCommandBuffer& command,const std::vector<Dispatch>& jobs);
    void AppendFrameResources(VansFrameSubmitNode& node, std::uint32_t slot,
        bool generate, bool copyHistory, bool resetHistory) const;
    void ResolveFrame(bool accepted,std::uint32_t slot);
    bool HasAcceptedFrame() const {return m_AcceptedWorld!=UINT32_MAX;}

private:
    struct Slot { VansVKBuffer pose, rotations, localPositions;std::uint32_t world=0; };
    VkDevice m_Device = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
    VansVKBuffer m_Static,m_StaticUpload;
    bool m_TopologyReady=false,m_TopologyCopyRecorded=false;
    std::uint32_t m_TopologyUploadSlot=UINT32_MAX;
    std::array<Slot, VansCommandRecordingConfig::MaximumFramesInFlight> m_Slots;
    // One additional world-position cache keeps the last accepted result immutable,
    // even when a skipped/rejected frame reuses that result's retired frame slot.
    std::array<VansVKBuffer, VansCommandRecordingConfig::MaximumFramesInFlight+1> m_World;
    std::uint32_t m_AcceptedWorld=UINT32_MAX;
    std::vector<VkDescriptorSet> m_Sets;
    std::vector<VkBuffer> m_Vertices, m_History;
    std::uint32_t m_Particles = 0, m_VerticesCount = 0;
    bool m_SurfaceSkinning = false;
    VansComputeShader *m_Frames = nullptr, *m_Skin = nullptr, *m_Pack = nullptr;
};
}
