#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKTextureStreaming.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include "VansTexture.h"
#include "VansVKDevice.h"
#include "VansVKMemoryAllocator.h"
#include "VansVKSampler.h"

#include <algorithm>
#include <cassert>
#include <utility>

namespace VansGraphics
{
namespace
{
constexpr std::size_t TransactionLimit = 2;
constexpr std::size_t CopyBytesPerFrame = 4 * 1024 * 1024;
constexpr VkDeviceSize DeviceHeapReserve = VansVKMemoryAllocator::StreamingHeapReserveBytes;
constexpr VkDeviceSize BudgetRecoveryMargin = 4 * 1024 * 1024;
constexpr VkDeviceSize ImageAllocationPadding = 64 * 1024;

struct ImageCharge
{
    ImageCharge(std::shared_ptr<std::atomic<VkDeviceSize>> counter, VkDeviceSize bytes)
        : counter(std::move(counter)), bytes(bytes)
    {
        this->counter->fetch_add(bytes, std::memory_order_relaxed);
    }

    ~ImageCharge() { counter->fetch_sub(bytes, std::memory_order_relaxed); }

    std::shared_ptr<std::atomic<VkDeviceSize>> counter;
    VkDeviceSize bytes;
};
}

struct VansVKTextureStreaming::Candidate final : VansTextureStreamImage
{
    explicit Candidate(VkDevice device) : device(device) {}
    ~Candidate() override
    {
        if (image.HasResources())
            image.DestroyVulkanImage(device);
    }

    VkDevice device;
    VansVKImage image;
    VansQueueTimelinePoint uploadPoint;
};

VansVKTextureStreaming::VansVKTextureStreaming(VansVKDevice& device, Vans::VansAsyncIO& io, VkDeviceSize budgetBytes)
    : m_Device(device)
    , m_BudgetBytes(budgetBytes)
    , m_TransitionReserve(budgetBytes / 8)
    , m_ResidentBudgetBytes(budgetBytes - m_TransitionReserve)
    , m_AllocatedBytes(std::make_shared<std::atomic<VkDeviceSize>>(0))
    , m_AdoptedBytes(std::make_shared<std::atomic<VkDeviceSize>>(0))
    , m_Transactions(io, io.CreateQuota({ TransactionLimit * 2, TransactionLimit, CopyBytesPerFrame }),
        *this, { TransactionLimit, CopyBytesPerFrame, 128, ImageAllocationPadding })
{
    m_Recorded.reserve(TransactionLimit);
}

std::shared_ptr<const VkSampler> VansVKTextureStreaming::GetSampler(VkSamplerAddressMode addressMode)
{
    if (const auto existing = m_Samplers.find(addressMode); existing != m_Samplers.end())
        return existing->second;

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(m_Device.GetPhysicalDevice(), &properties);
    std::uint32_t mipLevels = 1;
    for (auto extent = properties.limits.maxImageDimension2D; extent > 1; extent >>= 1)
        ++mipLevels;

    VkSampler nativeSampler = VK_NULL_HANDLE;
    if (!VansVKSampler::CreateImageSampler(m_Device.GetLogicDevice(), nativeSampler, addressMode, mipLevels))
        return {};
    auto sampler = ShareSampler(nativeSampler);
    m_Samplers.emplace(addressMode, sampler);
    return sampler;
}

std::shared_ptr<const VkSampler> VansVKTextureStreaming::ShareSampler(VkSampler sampler)
{
    return std::shared_ptr<VkSampler>(new VkSampler{sampler},
        [device = m_Device.GetLogicDevice()](VkSampler* handle) mutable
        {
            VansVKSampler::DestroySampler(device, *handle);
            delete handle;
        });
}

VansTextureStreamHandle VansVKTextureStreaming::Register(VansTexture& texture, VansTexture* fallback, VansTextureStreamSource source,
    bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode)
{
    if (texture.m_StreamingHandle || !fallback || fallback == &texture)
        return 0;
    auto& current = texture.GetImage();
    auto& defaultImage = fallback->GetImage();
    const bool resident = current.HasResources();
    if (!defaultImage.GetImageView() || defaultImage.GetImageLayout() != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
        (resident && (!current.GetImageView() || current.GetImageLayout() != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
            !current.m_Sampler || !current.m_VansVKImageAllocation)))
        return 0;

    std::optional<VansTextureStreamResident> initial;
    std::shared_ptr<const VkSampler> sampler;
    const auto residentBytes = resident ? current.GetAllocationSize() : 0;
    if (resident)
    {
        const auto extent = current.GetImageDimension();
        initial = VansTextureStreamResident{extent.width, extent.height,
            current.GetImageCreateInfo().mipLevels, texture.m_CookedImageFile};
    }
    else if (!(sampler = GetSampler(addressMode)))
        return 0;

    const auto id = m_Transactions.Register(std::move(source), initial);
    if (!id)
        return 0;

    if (resident)
    {
        if (!current.m_SharedSampler)
            current.m_SharedSampler = ShareSampler(current.m_Sampler);
        sampler = current.m_SharedSampler;
        current.m_AllocationLease = std::make_shared<ImageCharge>(m_AdoptedBytes, residentBytes);
        VANS_LOG("[TextureStreaming] Admitted resident texture=" << id
            << " extent=" << initial->width << 'x' << initial->height);
    }
    else
    {
        VansVKImage borrowed{};
        borrowed.BorrowSampledImage(defaultImage, sampler);
        texture.ExchangeStreamedImage(borrowed);
    }
    m_Bindings.emplace(id, Binding{ &texture, fallback, srgb, useCompress, importChannels, std::move(sampler), residentBytes });
    texture.m_StreamingAddressMode = addressMode;
    texture.m_StreamingHandle = id;
    return id;
}

bool VansVKTextureStreaming::ReplaceSource(VansTextureStreamHandle texture, VansTextureStreamSource source,
    Vans::VansReadFileMetadata file, bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode)
{
    const auto it = m_Bindings.find(texture);
    if (it == m_Bindings.end() || it->second.texture->m_StreamingAddressMode != addressMode ||
        !m_Transactions.ReplaceSource(texture, std::move(source), file))
        return false;
    auto& binding = it->second;
    binding.srgb = srgb;
    binding.useCompress = useCompress;
    binding.importChannels = importChannels;
    VANS_LOG("[TextureStreaming] Queued reimport texture=" << texture);
    return true;
}

bool VansVKTextureStreaming::CanKeepResident(const VansTexture& texture, const Vans::VansReadFileMetadata& file,
    std::uint32_t maxResidentDimension, bool srgb, bool useCompress, int importChannels,
    VkSamplerAddressMode addressMode) const
{
    const auto id = texture.m_StreamingHandle;
    const auto it = m_Bindings.find(id);
    if (it == m_Bindings.end() || it->second.texture != &texture || !it->second.publishedBytes ||
        texture.m_StreamingAddressMode != addressMode)
        return false;
    const auto cookedFormat = m_Transactions.PublishedResidentFormat(id, file, maxResidentDimension);
    VkFormat sampledFormat = VK_FORMAT_UNDEFINED;
    return cookedFormat && VansTexture::ResolveCookedTextureFormat(*cookedFormat, srgb, useCompress, importChannels,
        sampledFormat) && texture.m_Image.m_ImageCreateInfo.format == sampledFormat;
}

std::shared_ptr<const VansTextureResidencyTicket> VansVKTextureStreaming::PrepareResident(const VansTexture* texture,
    VansTextureStreamSource source, const Vans::VansReadFileMetadata& file,
    bool srgb, bool useCompress, int importChannels, VkSamplerAddressMode addressMode,
    VansTextureResidencyTarget target)
{
    std::shared_ptr<const VkSampler> sampler;
    if (texture)
    {
        const auto binding = m_Bindings.find(texture->m_StreamingHandle);
        if (binding == m_Bindings.end() || binding->second.texture != texture)
            return {};
        sampler = binding->second.sampler;
    }
    else
        sampler = GetSampler(addressMode);
    if (!sampler)
        return {};
    auto ticket = m_Transactions.PrepareResident(std::move(source), file, target);
    if (ticket)
    {
        m_Bindings.emplace(ticket->Handle(), Binding{nullptr, nullptr, srgb, useCompress, importChannels, sampler, 0});
        VANS_LOG("[TextureStreaming] Queued resident candidate=" << ticket->Handle()
            << " for texture=" << (texture ? texture->m_StreamingHandle : 0));
    }
    return ticket;
}

void VansVKTextureStreaming::DiscardPreparedResident(const VansTextureResidencyTicket& ticket)
{
    if (m_Transactions.DiscardPreparedResident(ticket))
        m_Bindings.erase(ticket.Handle());
}

void VansVKTextureStreaming::CommitPreparedResidentAtIdle(VansTexture& texture,
    const VansTextureResidencyTicket& ticket, const Vans::VansReadFileMetadata& file)
{
    const auto handle = texture.m_StreamingHandle;
    auto ready = m_Transactions.TakePreparedResident(ticket);
    assert(ready && "Resident texture must have completed before commit");
    auto& candidate = static_cast<Candidate&>(*ready);
    candidate.image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const auto extent = candidate.image.GetImageDimension();
    if (handle)
        m_Device.PublishStreamedTexture(texture, candidate.image, false);
    else
        texture.ExchangeStreamedImage(candidate.image);
    texture.m_CookedImageFile = file;
    texture.m_RetainedRgba8Image = {};
    PublishUploadPoint(candidate);
    DiscardPreparedResident(ticket);
    if (handle)
    {
        Unregister(handle);
        VANS_LOG("[TextureStreaming] Committed resident candidate=" << ticket.Handle()
            << " for texture=" << handle << " extent=" << extent.width << 'x' << extent.height);
    }
    else
    {
        VANS_LOG("[TextureStreaming] Ready cold resident image candidate=" << ticket.Handle()
            << " extent=" << extent.width << 'x' << extent.height);
    }
}

void VansVKTextureStreaming::PrepareFrame(const std::vector<VansTextureStreamDemand>& observations, double renderSeconds)
{
    VANS_PROFILE_SCOPE("TextureStreaming::PrepareFrame", Vans::ProfileCategory::RenderPrepare);
    if (renderSeconds >= m_NextHeapSample)
    {
        m_NextHeapSample = renderSeconds + 0.25;
        const auto heap = VansVKMemoryAllocator::Get().QueryLargestDeviceLocalHeap();
        const auto steadyLimit = m_BudgetBytes - m_TransitionReserve;
        const auto safeUsage = heap.budget - (std::min)(heap.budget, DeviceHeapReserve);
        VkDeviceSize residentLimit = steadyLimit;
        if (heap.budget && (heap.usage >= safeUsage || safeUsage - heap.usage < steadyLimit))
        {
            VkDeviceSize published = 0;
            for (const auto& [id, binding] : m_Bindings)
                published += binding.publishedBytes;
            if (safeUsage > heap.usage)
                residentLimit = (std::min)(steadyLimit, published + (safeUsage - heap.usage));
            else
                residentLimit = (std::min)(steadyLimit, published - (std::min)(published, heap.usage - safeUsage));
        }
        if (residentLimit <= m_ResidentBudgetBytes || residentLimit - m_ResidentBudgetBytes >= BudgetRecoveryMargin ||
            (residentLimit == steadyLimit && safeUsage > heap.usage && safeUsage - heap.usage >= steadyLimit + BudgetRecoveryMargin))
            m_ResidentBudgetBytes = residentLimit;

        const bool heapLimited = m_ResidentBudgetBytes < steadyLimit;
        if (m_HeapLimited != heapLimited)
        {
            VANS_LOG("[TextureStreaming] Budget residentLimit=" << m_ResidentBudgetBytes << " heapLimited=" << heapLimited
                << " heapUsage=" << heap.usage << " heapBudget=" << heap.budget
                << " heapBlockBytes=" << heap.blockBytes << " heapAllocationBytes=" << heap.allocationBytes);
            m_HeapLimited = heapLimited;
        }
        const auto streamBytes = m_AllocatedBytes->load(std::memory_order_relaxed);
        const auto adoptedBytes = m_AdoptedBytes->load(std::memory_order_relaxed);
        const bool overTarget = streamBytes + adoptedBytes > m_ResidentBudgetBytes;
        if (m_PoolOverTarget != overTarget)
        {
            VANS_LOG("[TextureStreaming] Pool overTarget=" << overTarget << " streamedBytes=" << streamBytes
                << " adoptedBytes=" << adoptedBytes << " residentLimit=" << m_ResidentBudgetBytes);
            m_PoolOverTarget = overTarget;
        }
    }
    m_Transactions.PrepareFrame(observations, renderSeconds, m_ResidentBudgetBytes);
}

void VansVKTextureStreaming::Unregister(VansTextureStreamHandle texture)
{
    m_Transactions.Unregister(texture);
    const auto binding = m_Bindings.find(texture);
    if (binding != m_Bindings.end())
    {
        if (binding->second.texture)
            binding->second.texture->m_StreamingHandle = 0;
        m_Bindings.erase(binding);
    }
}

VansTextureStreamResult VansVKTextureStreaming::Allocate(VansTextureStreamHandle texture,
    const VansTextureStreamImageDesc& desc, VansTextureStreamAllocation allocation,
    std::unique_ptr<VansTextureStreamImage>& output)
{
    const auto it = m_Bindings.find(texture);
    if (it == m_Bindings.end())
        return VansTextureStreamResult::Failed;

    auto& binding = it->second;
    VkFormat format = VK_FORMAT_UNDEFINED;
    if (!VansTexture::ResolveCookedTextureFormat(desc.format, binding.srgb, binding.useCompress,
        binding.importChannels, format))
        return VansTextureStreamResult::Failed;

    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageFormatProperties properties{};
    if (vkGetPhysicalDeviceImageFormatProperties(m_Device.GetPhysicalDevice(), format, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties) != VK_SUCCESS ||
        !desc.width || !desc.height || !desc.mipLevels ||
        desc.width > properties.maxExtent.width || desc.height > properties.maxExtent.height ||
        desc.mipLevels > properties.maxMipLevels)
        return VansTextureStreamResult::Failed;
    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(m_Device.GetPhysicalDevice(), format, &formatProperties);
    if (!(formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        return VansTextureStreamResult::Failed;

    const bool fixed = allocation == VansTextureStreamAllocation::FixedCandidate;
    const bool reclaiming = allocation == VansTextureStreamAllocation::Reclaim;
    // Reclamation may replace a formerly fixed image already present on the device.
    // Count that allocation against upgrades until its GPU readers retire.
    const auto streamBytes = m_AllocatedBytes->load(std::memory_order_relaxed);
    const auto adoptedBytes = m_AdoptedBytes->load(std::memory_order_relaxed);
    const auto limit = reclaiming ? m_BudgetBytes : m_BudgetBytes - m_TransitionReserve / 2;
    const auto used = streamBytes + (reclaiming ? 0 : adoptedBytes);
    if (!fixed && used >= limit)
        return VansTextureStreamResult::Budget;

    auto candidate = std::make_unique<Candidate>(m_Device.GetLogicDevice());
    bool budgetDenied = false;
    VansVKImageCreationOptions options;
    options.createMipViews = false;
    options.allocationLimit = fixed ? VK_WHOLE_SIZE : limit - used;
    options.heapReserveBytes = reclaiming ? DeviceHeapReserve / 2 : DeviceHeapReserve;
    options.budgetDenied = &budgetDenied;
    if (!candidate->image.CreateVulkanImage(m_Device.GetLogicDevice(), { desc.width, desc.height, 1 },
        format, desc.mipLevels, 1, VK_IMAGE_TYPE_2D, usage, VK_SAMPLE_COUNT_1_BIT,
        false, false, false, VK_SAMPLER_ADDRESS_MODE_REPEAT, false, VK_COMPARE_OP_NEVER, VK_IMAGE_VIEW_TYPE_2D, options))
        return budgetDenied ? VansTextureStreamResult::Budget : VansTextureStreamResult::Retry;

    if (!fixed)
        candidate->image.m_AllocationLease =
            std::make_shared<ImageCharge>(m_AllocatedBytes, candidate->image.GetAllocationSize());
    candidate->image.m_SharedSampler = binding.sampler;
    candidate->image.m_Sampler = *binding.sampler;
    output = std::move(candidate);
    return VansTextureStreamResult::Accepted;
}

void VansVKTextureStreaming::RecordUploads(VansVKCommandBuffer& command, std::uint32_t slot)
{
    if (!m_Recorded.empty())
        return;

    VANS_PROFILE_SCOPE("TextureStreaming::RecordUploads", Vans::ProfileCategory::CommandRecord);
    m_Command = &command;
    m_RecordedSlot = slot;
    m_Transactions.RecordUploads(slot);
    m_Command = nullptr;
}

VansTextureStreamResult VansVKTextureStreaming::Record(VansTextureStreamImage& image, const VansTextureStreamCopy& copy)
{
    auto& candidate = static_cast<Candidate&>(image);
    constexpr auto transfer = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const auto& slice = copy.slice;
    const VkBufferImageCopy region{ 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, copy.physicalMip, 0, 1 },
        { static_cast<std::int32_t>(slice.x), static_cast<std::int32_t>(slice.y), 0 },
        { slice.width, slice.height, 1 } };
    const auto before = copy.firstInMip
        ? VansVKImageUploadUse{ VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0 }
        : VansVKImageUploadUse{ transfer, VK_PIPELINE_STAGE_TRANSFER_BIT, 0 };
    const auto after = copy.lastInMip
        ? VansVKImageUploadUse{ VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT }
        : VansVKImageUploadUse{ transfer, VK_PIPELINE_STAGE_TRANSFER_BIT, 0 };
    VANS_GPU_SCOPE_LANE(m_Command->GetVKCommandBuffer(), "TextureStreaming.UploadSlice", Vans::VansGpuQueueLane::Graphics);
    if (!m_Device.RecordFrameImageUpload(candidate.image, *m_Command, copy.bytes, slice.bytes, region, before, after))
        return VansTextureStreamResult::Retry;

    m_Recorded.push_back(&candidate);
    return VansTextureStreamResult::Accepted;
}

void VansVKTextureStreaming::ResolveUploads(std::uint32_t slot, bool submitted, VansQueueTimelinePoint completion)
{
    if (slot != m_RecordedSlot || m_Recorded.empty())
        return;

    if (submitted)
        for (auto* image : m_Recorded)
            image->uploadPoint = completion;
    m_Recorded.clear();
    m_Transactions.ResolveUploads(slot, submitted);
}

VansTextureStreamResult VansVKTextureStreaming::Publish(VansTextureStreamHandle texture, std::uint32_t logicalTopMip,
    std::unique_ptr<VansTextureStreamImage>& image, bool contentChanged)
{
    const auto it = m_Bindings.find(texture);
    if (it == m_Bindings.end())
        return VansTextureStreamResult::Failed;

    auto& candidate = static_cast<Candidate&>(*image);
    if (!m_Device.CanPublishStreamedTexture())
        return VansTextureStreamResult::Retry;

    const auto extent = candidate.image.GetImageDimension();
    const auto bytes = candidate.image.GetAllocationSize();
    candidate.image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    PublishImage(it->second, candidate.image, bytes, contentChanged);
    PublishUploadPoint(candidate);
    VANS_LOG("[TextureStreaming] Published texture=" << texture << " topMip=" << logicalTopMip
        << " extent=" << extent.width << 'x' << extent.height << " bytes=" << bytes
        << " contentChanged=" << contentChanged);
    return VansTextureStreamResult::Accepted;
}

void VansVKTextureStreaming::PublishUploadPoint(const Candidate& candidate)
{
    if (candidate.uploadPoint && candidate.uploadPoint.value > m_PublishedPoint.value)
        m_PublishedPoint = candidate.uploadPoint;
}

VansTextureStreamResult VansVKTextureStreaming::PublishFallback(VansTextureStreamHandle texture)
{
    const auto it = m_Bindings.find(texture);
    if (it == m_Bindings.end())
        return VansTextureStreamResult::Failed;
    if (!m_Device.CanPublishStreamedTexture())
        return VansTextureStreamResult::Retry;

    auto& binding = it->second;
    auto& fallback = binding.fallback->GetImage();
    if (!fallback.GetImageView() || fallback.GetImageLayout() != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
        return VansTextureStreamResult::Failed;

    const auto previousBytes = binding.publishedBytes;
    const auto extent = fallback.GetImageDimension();
    Candidate replacement(m_Device.GetLogicDevice());
    replacement.image.BorrowSampledImage(fallback, binding.sampler);
    PublishImage(binding, replacement.image, 0, false);
    VANS_LOG("[TextureStreaming] Published fallback texture=" << texture << " extent="
        << extent.width << 'x' << extent.height << " retiringBytes=" << previousBytes);
    return VansTextureStreamResult::Accepted;
}

void VansVKTextureStreaming::PublishImage(Binding& binding, VansVKImage& image, VkDeviceSize bytes, bool contentChanged)
{
    m_Device.PublishStreamedTexture(*binding.texture, image, contentChanged);
    binding.publishedBytes = bytes;
    binding.texture->m_CookedImageFile.reset();
    binding.texture->m_RetainedRgba8Image = {};
}

VansQueueTimelinePoint VansVKTextureStreaming::PendingComputeAcquire() const
{
    if (m_PublishedPoint.semaphore == m_ComputeAcquire.semaphore &&
        m_PublishedPoint.value <= m_ComputeAcquire.value)
        return {};
    return m_PublishedPoint;
}

void VansVKTextureStreaming::ResolveComputeAcquire(bool submitted)
{
    if (submitted)
        m_ComputeAcquire = m_PublishedPoint;
}
}
