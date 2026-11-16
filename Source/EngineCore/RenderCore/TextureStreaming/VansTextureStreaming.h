#pragma once

#include "../../AssetCore/Importers/VansTextureMipSource.h"
#include "VansTextureStreamDemand.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <unordered_map>

namespace VansGraphics
{
struct VansTextureStreamSource
{
    Vans::VansContentLocator locator;
    std::filesystem::path diagnosticPath;
    std::uint32_t maxResidentDimension = 0;
};

struct VansTextureStreamImageDesc
{
    Vans::VansCookedTextureFormat format;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t mipLevels;
};

struct VansTextureStreamResident
{
    std::uint32_t width, height, mipLevels;
    std::optional<Vans::VansReadFileMetadata> file;
};

struct VansTextureStreamCopy
{
    Vans::VansTextureMipSlice slice;
    const char* bytes;
    std::uint32_t physicalMip;
    bool firstInMip;
    bool lastInMip;
};

enum class VansTextureStreamResult { Accepted, Retry, Budget, Failed };
enum class VansTextureStreamAllocation { Residency, Reclaim, FixedCandidate };

enum class VansTextureResidencyStatus { Preparing, Ready, BudgetDenied, Failed };
enum class VansTextureResidencyTarget { Fixed, StreamTail };

class VansTextureResidencyTicket
{
public:
    VansTextureResidencyStatus Status() const { return m_Status.load(std::memory_order_acquire); }
    VansTextureStreamHandle Handle() const { return m_Handle; }

private:
    friend class VansTextureStreaming;
    VansTextureStreamHandle m_Handle = 0;
    std::atomic<VansTextureResidencyStatus> m_Status{VansTextureResidencyStatus::Preparing};
};

class VansTextureStreamImage
{
public:
    virtual ~VansTextureStreamImage() = default;
};

class IVansTextureStreamingGpu
{
public:
    virtual ~IVansTextureStreamingGpu() = default;
    // GPU owner 在此对实际 allocation 和过渡占用做准入。
    virtual VansTextureStreamResult Allocate(VansTextureStreamHandle texture,
        const VansTextureStreamImageDesc& desc, VansTextureStreamAllocation allocation,
        std::unique_ptr<VansTextureStreamImage>& image) = 0;
    // Accepted 表示 copy 已写入本帧命令。GPU owner 保护实际提交引用直到对应的槽退役。
    virtual VansTextureStreamResult Record(VansTextureStreamImage& image, const VansTextureStreamCopy& copy) = 0;
    // 当前槽安全且整链已完成。只有成功发布才能接管候选。
    virtual VansTextureStreamResult Publish(VansTextureStreamHandle texture,
        std::uint32_t logicalTopMip, std::unique_ptr<VansTextureStreamImage>& image, bool contentChanged) = 0;
    // 在同一发布安全点改绑已就绪的语义默认图，无需创建物理图像。
    virtual VansTextureStreamResult PublishFallback(VansTextureStreamHandle texture) = 0;
};

struct VansTextureStreamingLimits
{
    std::size_t transactions = 2;
    std::size_t copyBytesPerFrame = 4 * 1024 * 1024;
    std::uint32_t tailDimension = 128;
    std::uint64_t imageAllocationPadding = 0;
};

// 一个场景的事务 owner。只在渲染线程调用，文件进度由 IOCore completion 推进。
class VansTextureStreaming
{
public:
    VansTextureStreaming(Vans::VansAsyncIO& io, const Vans::VansIOQuota& quota,
        IVansTextureStreamingGpu& gpu, VansTextureStreamingLimits limits = {});
    ~VansTextureStreaming();
    VansTextureStreaming(const VansTextureStreaming&) = delete;
    VansTextureStreaming& operator=(const VansTextureStreaming&) = delete;

    VansTextureStreamHandle Register(VansTextureStreamSource source,
        std::optional<VansTextureStreamResident> resident = std::nullopt);
    std::shared_ptr<const VansTextureResidencyTicket> PrepareResident(VansTextureStreamSource source,
        const Vans::VansReadFileMetadata& file, VansTextureResidencyTarget target);
    std::unique_ptr<VansTextureStreamImage> TakePreparedResident(const VansTextureResidencyTicket& ticket);
    bool DiscardPreparedResident(const VansTextureResidencyTicket& ticket);
    bool ReplaceSource(VansTextureStreamHandle texture, VansTextureStreamSource source, Vans::VansReadFileMetadata file);
    void Unregister(VansTextureStreamHandle texture);
    std::optional<std::uint32_t> PublishedMip(VansTextureStreamHandle texture) const;
    std::optional<Vans::VansCookedTextureFormat> PublishedResidentFormat(VansTextureStreamHandle texture,
        const Vans::VansReadFileMetadata& file, std::uint32_t maxResidentDimension) const;

    void RetireFrameSlot(std::uint32_t slot);
    void PrepareFrame(const std::vector<VansTextureStreamDemand>& observations = {}, double renderSeconds = 0.0,
        std::uint64_t residentBudgetBytes = UINT64_MAX);
    void RecordUploads(std::uint32_t slot);
    void ResolveUploads(std::uint32_t slot, bool submitted);

private:
    struct Transaction;
    struct Texture
    {
        VansTextureStreamSource source;
        std::unique_ptr<Transaction> work;
        std::optional<VansTextureStreamResident> initialResident;
        std::optional<std::uint32_t> publishedMip;
        std::optional<Vans::VansReadFileMetadata> fileMetadata;
        std::optional<Vans::VansCookedTextureFormat> sourceFormat;
        std::shared_ptr<VansTextureResidencyTicket> preparation;
        VansTextureResidencyTarget preparationTarget = VansTextureResidencyTarget::Fixed;
        std::unique_ptr<VansTextureStreamImage> preparedImage;
        std::optional<double> lastVisible;
        std::vector<std::uint64_t> mipBytes;
        std::uint32_t budgetMip = 0;
        std::uint32_t demand = 0, width = 0, height = 0, levels = 0;
        std::uint32_t observedDimension = 0;
        std::uint64_t retryAt = 0;
        std::uint64_t observedFrame = 0;
        double reduceAfter = 0.0;
        bool demandTracked = false, queued = false, removed = false, failed = false, dormant = false;
        bool refreshPending = false;
    };

    std::uint32_t TargetMip(const Texture& texture) const;
    std::uint32_t MipForDimension(const Texture& texture, std::uint32_t dimension) const;
    void UpdateDemand(const std::vector<VansTextureStreamDemand>& observations);
    bool Evict(VansTextureStreamHandle id, Texture& texture);
    void ReclaimInactive();
    void SolveBudget(std::uint64_t bytes);
    void Queue(VansTextureStreamHandle id, Texture& texture);
    bool Advance(VansTextureStreamHandle id, Texture& texture);
    void Finish(VansTextureStreamHandle id, Texture& texture, VansTextureStreamResult result);

    Vans::VansAsyncIO& m_IO;
    IVansTextureStreamingGpu& m_GPU;
    VansTextureStreamingLimits m_Limits;
    Vans::VansIOChannel m_Channel;
    std::unordered_map<VansTextureStreamHandle, Texture> m_Textures;
    std::deque<VansTextureStreamHandle> m_Queue;
    std::vector<VansTextureStreamHandle> m_Active;
    std::vector<VansTextureStreamHandle> m_Demanded;
    std::vector<VansTextureStreamHandle> m_BudgetOrder;
    VansTextureStreamHandle m_NextHandle = 1;
    std::uint64_t m_Frame = 0;
    double m_RenderSeconds = 0.0;
    double m_TailBlockedUntil = 0.0;
    double m_NextBudgetSolve = 0.0;
    std::size_t m_BudgetLimitedCount = 0;
};
}
