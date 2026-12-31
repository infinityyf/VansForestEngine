#pragma once

#include "../../PhysicsCore/Cloth/VansClothPreparedMesh.h"
#include "../VansRenderRuntimeConfig.h"
#include "../VansRenderSerial.h"
#include "../VansRenderBounds.h"
#include "../VulkanCore/VansVKBuffer.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace VansGraphics
{
class VansVKCommandBuffer;
class VansClothGpuDeformer;
struct VansFrameSubmitNode;
struct VansDrawPacket;
struct VansRenderClothFrameData;
struct VansRenderClothGeometry;

class VansClothRenderBinding final
{
public:
    explicit VansClothRenderBinding(std::shared_ptr<const VansEngine::VansClothPreparedMesh> mesh);
    ~VansClothRenderBinding();
    bool IsInitialized() const { return m_Device != VK_NULL_HANDLE; }
    bool Initialize(VkDevice device, VkDescriptorSetLayout layout, VkDescriptorSet dummySet, std::string& error);
    bool BuildFrame(const std::vector<glm::vec3>& particles, const glm::mat4& model,
        float thickness, VansRenderClothFrameData& frame, std::string& error);
    bool BuildGpuFrame(const std::vector<glm::vec3>& particles, const glm::mat4& model,
        float thickness, VansRenderClothFrameData& frame, std::string& error);
    bool PrepareSlot(std::uint32_t slot, const VansRenderClothFrameData& frame, std::string& error);
    static void RecordUploads(VansVKCommandBuffer& command,const std::vector<VansClothRenderBinding*>& bindings);
    bool ApplyGeometry(VansDrawPacket& packet) const;
    const VansVKBuffer* PreparedVertices(std::uint32_t slot, bool& changed) const
    {
        changed = m_PendingGeometry != m_PreviousGeometry;
        return m_HasPending && m_ActiveSlot == slot ? &m_Slots[slot].vertices : nullptr;
    }
    void ResolveRecordedFrame(bool accepted);
    void AppendUploadResources(VansFrameSubmitNode& node) const;
    void AppendDrawResources(VansFrameSubmitNode& node) const;

private:
    void RecordCpuUploads(VansVKCommandBuffer& command);
    struct Slot
    {
        VansVKBuffer vertices;
        VansVKBuffer previousWorld;
        VansVKBuffer staging;
        std::shared_ptr<const VansRenderClothGeometry> geometry,previousGeometry;
    };
    VkDevice m_Device = VK_NULL_HANDLE;
    std::array<Slot, VansCommandRecordingConfig::MaximumFramesInFlight> m_Slots;
    std::vector<VkDescriptorSet> m_Descriptors;
    std::unique_ptr<VansClothGpuDeformer> m_Gpu;
    bool m_PendingGpu=false,m_ResetGpuHistory=true;
    std::shared_ptr<const VansEngine::VansClothPreparedMesh> m_Mesh;
    std::vector<glm::vec3> m_Local, m_Normals, m_Tangents, m_Bitangents;
    VansEngine::VansClothSurfaceScratch m_SurfaceScratch;
    std::vector<glm::vec3> m_WorldSurface;
    struct TriangleUvCoefficients { glm::vec4 coefficients;float inverseDeterminant; };
    std::vector<TriangleUvCoefficients> m_TriangleUv;
    std::vector<std::uint8_t> m_UvOrientation;
    std::vector<glm::vec3> m_CpuSourceParticles;
    float m_SourceThickness=0;
    std::shared_ptr<const VansRenderClothGeometry> m_CachedGeometry;
    std::vector<std::shared_ptr<VansRenderClothGeometry>> m_GeometryPool;
    std::shared_ptr<const VansRenderClothGeometry> m_PreviousGeometry,m_PendingGeometry,m_PendingHistoryGeometry;
    std::uint32_t m_ActiveSlot = UINT32_MAX;
    bool m_HasPending = false,m_UploadVertices=false,m_UploadHistory=false;
    VansRenderFrameId m_HistoryResetFrame, m_PendingHistoryResetFrame;
};
}
