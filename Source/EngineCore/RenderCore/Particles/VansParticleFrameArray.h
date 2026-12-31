#pragma once
#include "../VulkanCore/VansVKImage.h"
#include <memory>
#include <vector>

namespace VansGraphics
{
class VansVKDevice;
class VansComputeShader;

struct VansParticleFrameRequest
{
    uint32_t layers=0; // Zero retains the full array.
    uint64_t mask=0;
};

// 缓存只持弱引用。材质与所有引用它的帧退役后，数组和对应视图一起回收。
class VansParticleFrameArray final
{
public:
    using Cache = std::vector<std::weak_ptr<VansParticleFrameArray>>;
    static std::shared_ptr<VansParticleFrameArray> Acquire(Cache& cache, VansVKDevice& device,
        VansVKImage& source, uint32_t columns, uint32_t rows, bool mesh, VansParticleFrameRequest request);
    ~VansParticleFrameArray();
    VansParticleFrameArray(const VansParticleFrameArray&) = delete;
    VansParticleFrameArray& operator=(const VansParticleFrameArray&) = delete;
    const VkDescriptorImageInfo& Descriptor() const { return m_Descriptor; }
    bool Matches(VansVKImage& source) const { return m_SourceRevision == source.GetAllocationRevision(); }
    uint64_t SourceRevision() const { return m_SourceRevision; }
    uint32_t Columns() const { return m_Columns; }
    uint32_t Rows() const { return m_Rows; }
    uint32_t Layers() const { return m_Layers; }
    // Allow the cache to shrink after a long quiet interval. A short loop
    // crossing a phase boundary must not reallocate its arrays every cycle.
    uint32_t RetainedLayers(uint32_t demand)
    {
        if (m_Mesh) return demand;
        if (demand>m_Layers/2) m_QuietFrames=0;
        else if (m_QuietFrames<240) ++m_QuietFrames;
        return m_QuietFrames<240 ? m_Layers : demand;
    }
    bool Request(VansParticleFrameRequest request);
    void Record(VansVKCommandBuffer& cmd);
    void Resolve(bool accepted);
private:
    VansParticleFrameArray() = default;
    bool Initialize(VansVKDevice& device, VansVKImage& source);
    VkDevice m_Device = VK_NULL_HANDLE;
    uint64_t m_SourceRevision = 0;
    uint32_t m_Columns = 1, m_Rows = 1, m_Layers = 1, m_QuietFrames=0;
    uint64_t m_Wanted=0, m_Resident=0, m_Pending=0;
    bool m_Mesh = false, m_Recorded = false, m_Ready = false;
    VansVKResourceLifetime::Lease m_SourceLease;
    VkDescriptorImageInfo m_Descriptor{};
    VkImageView m_SingleView = VK_NULL_HANDLE;
    VkSampler m_Clamp = VK_NULL_HANDLE;
    VansVKImage m_Array;
    VansComputeShader* m_Split = nullptr;
    VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_Sets;
};
}
