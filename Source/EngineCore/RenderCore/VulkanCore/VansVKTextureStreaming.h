#pragma once

#include "../TextureStreaming/VansTextureStreaming.h"
#include "VansFrameSubmitOrchestrator.h"

#include <atomic>

namespace VansGraphics
{
class VansTexture;
class VansVKCommandBuffer;
class VansVKDevice;
class VansVKImage;
class IVansTextureViewChangeSink;

// Vulkan 只负责物理分配、已录制 copy 的提交证据及已完成图像发布。
class VansVKTextureStreaming final : private IVansTextureStreamingGpu
{
public:
    VansVKTextureStreaming(VansVKDevice& device, Vans::VansAsyncIO& io, VkDeviceSize budgetBytes = 0);

    VansTextureStreamHandle Register(VansTexture& texture, VansTextureStreamSource source,
        bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode,
        IVansTextureViewChangeSink& viewChanges);
    bool ReplaceSource(VansTextureStreamHandle texture, VansTextureStreamSource source, Vans::VansReadFileMetadata file,
        bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode);
    bool CanKeepResident(const VansTexture& texture, const Vans::VansReadFileMetadata& file,
        std::uint32_t maxResidentDimension, bool srgb, bool useCompress, int importChannels,
        VkSamplerAddressMode addressMode) const;
    std::shared_ptr<const VansTextureResidencyTicket> PrepareResident(const VansTexture* texture,
        VansTextureStreamSource source, const Vans::VansReadFileMetadata& file,
        bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode,
        VansTextureResidencyTarget target);
    void DiscardPreparedResident(const VansTextureResidencyTicket& ticket);
    void CommitPreparedResidentAtIdle(VansTexture& texture, const VansTextureResidencyTicket& ticket,
        const Vans::VansReadFileMetadata& file);
    void Unregister(VansTextureStreamHandle texture);
    bool HasBindings() const { return !m_Bindings.empty(); }
    void PrepareFrame(const std::vector<VansTextureStreamDemand>& observations, double renderSeconds);
    void RecordUploads(VansVKCommandBuffer& command, std::uint32_t slot);
    void ResolveUploads(std::uint32_t slot, bool submitted, VansQueueTimelinePoint completion);
    void RetireFrameSlot(std::uint32_t slot) { m_Transactions.RetireFrameSlot(slot); }

    VansQueueTimelinePoint PendingComputeAcquire() const;
    void ResolveComputeAcquire(bool submitted);

private:
    struct Candidate;
    struct Binding
    {
        VansTexture* texture;
        // Project unload unregisters the stream before this sink is destroyed.
        IVansTextureViewChangeSink* viewChanges;
        bool srgb;
        bool useCompress;
        int importChannels;
        std::shared_ptr<const VkSampler> sampler;
        VkDeviceSize publishedBytes;
    };
    std::shared_ptr<const VkSampler> GetSampler(VkSamplerAddressMode addressMode);
    std::shared_ptr<const VkSampler> ShareSampler(VkSampler sampler);

    VansTextureStreamResult Allocate(VansTextureStreamHandle texture, const VansTextureStreamImageDesc& desc,
        VansTextureStreamAllocation allocation,
        std::unique_ptr<VansTextureStreamImage>& image) override;
    VansTextureStreamResult Record(VansTextureStreamImage& image, const VansTextureStreamCopy& copy) override;
    VansTextureStreamResult Publish(VansTextureStreamHandle texture, std::uint32_t logicalTopMip,
        std::unique_ptr<VansTextureStreamImage>& image, bool contentChanged) override;
    void PublishImage(Binding& binding, VansVKImage& image, VkDeviceSize bytes, bool contentChanged);
    void PublishUploadPoint(const Candidate& candidate);

    VansVKDevice& m_Device;
    VkDeviceSize m_BudgetBytes;
    VkDeviceSize m_TransitionReserve;
    VkDeviceSize m_ResidentBudgetBytes;
    std::shared_ptr<std::atomic<VkDeviceSize>> m_AllocatedBytes;
    std::shared_ptr<std::atomic<VkDeviceSize>> m_AdoptedBytes;
    double m_NextHeapSample = 0.0;
    std::optional<bool> m_HeapLimited;
    bool m_PoolOverTarget = false;
    std::unordered_map<VansTextureStreamHandle, Binding> m_Bindings;
    std::unordered_map<VkSamplerAddressMode, std::shared_ptr<const VkSampler>> m_Samplers;
    VansVKCommandBuffer* m_Command = nullptr;
    std::vector<Candidate*> m_Recorded;
    std::uint32_t m_RecordedSlot = 0;
    VansQueueTimelinePoint m_PublishedPoint;
    VansQueueTimelinePoint m_ComputeAcquire;
    VansTextureStreaming m_Transactions;
};
}
