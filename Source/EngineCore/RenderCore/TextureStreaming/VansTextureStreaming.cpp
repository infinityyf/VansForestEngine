#include "VansTextureStreaming.h"

#include "../../AssetCore/VansTextureResidentMip.h"
#include "../../Util/VansLog.h"

#include <algorithm>
#include <utility>

namespace VansGraphics
{
using SourceState = Vans::VansTextureMipSource::State;

namespace
{
constexpr double ReductionHoldSeconds = 0.75;
constexpr double IdleRetentionSeconds = 8.0;
constexpr double TailPressureWindowSeconds = 2.0;

enum class QueuedPriority { Deferred, Background, VisibleUpgrade, VisibleMiss, Reclaim, Preparation };

}

struct VansTextureStreaming::Transaction
{
    enum class State { Reading, Payload, Recorded, Submitted, Complete };
    std::unique_ptr<Vans::VansTextureMipSource> read;
    std::unique_ptr<VansTextureStreamImage> image;
    Vans::VansReadBufferLease payload;
    Vans::VansTextureMipSlice slice;
    std::uint32_t top = 0, mip = 0, slot = 0;
    std::uint64_t offset = 0;
    State state = State::Reading;
    bool cancelled = false;
};

VansTextureStreaming::VansTextureStreaming(Vans::VansAsyncIO& io, const Vans::VansIOQuota& quota,
    IVansTextureStreamingGpu& gpu, VansTextureStreamingLimits limits)
    : m_IO(io)
    , m_GPU(gpu)
    , m_Limits(limits)
    , m_Channel(io.CreateChannel(quota))
{
    m_Active.reserve(m_Limits.transactions);
}

VansTextureStreaming::~VansTextureStreaming()
{
    for (const auto& entry : m_Textures)
        if (const auto& preparation = entry.second.preparation)
            preparation->m_Status.store(VansTextureResidencyStatus::Failed, std::memory_order_release);
    m_Textures.clear();
    m_IO.AbandonChannel(m_Channel);
}

VansTextureStreamHandle VansTextureStreaming::Register(VansTextureStreamSource source,
    std::optional<VansTextureStreamResident> resident)
{
    if (!source.locator || !m_Channel || m_Limits.transactions == 0 ||
        m_Limits.copyBytesPerFrame / m_Limits.transactions < 16 || m_Limits.tailDimension == 0)
        return 0;

    const auto id = m_NextHandle++;
    auto& texture = m_Textures[id];
    texture.source = std::move(source);
    texture.initialResident = std::move(resident);
    Queue(id, texture);
    return id;
}

std::shared_ptr<const VansTextureResidencyTicket> VansTextureStreaming::PrepareResident(VansTextureStreamSource source,
    const Vans::VansReadFileMetadata& file, VansTextureResidencyTarget target)
{
    auto ticket = std::make_shared<VansTextureResidencyTicket>();
    const auto id = Register(std::move(source));
    if (!id)
        return {};
    ticket->m_Handle = id;
    auto& texture = m_Textures.at(id);
    texture.fileMetadata = file;
    texture.preparation = ticket;
    texture.preparationTarget = target;
    return ticket;
}

std::unique_ptr<VansTextureStreamImage> VansTextureStreaming::TakePreparedResident(const VansTextureResidencyTicket& ticket)
{
    const auto it = m_Textures.find(ticket.Handle());
    if (it == m_Textures.end() || it->second.preparation.get() != &ticket)
        return {};
    return std::move(it->second.preparedImage);
}

bool VansTextureStreaming::DiscardPreparedResident(const VansTextureResidencyTicket& ticket)
{
    const auto it = m_Textures.find(ticket.Handle());
    if (it == m_Textures.end() || it->second.preparation.get() != &ticket)
        return false;
    it->second.preparation->m_Status.store(VansTextureResidencyStatus::Failed, std::memory_order_release);
    Unregister(ticket.Handle());
    return true;
}

bool VansTextureStreaming::ReplaceSource(VansTextureStreamHandle id, VansTextureStreamSource source,
    Vans::VansReadFileMetadata file)
{
    const auto it = m_Textures.find(id);
    if (it == m_Textures.end() || it->second.removed || !source.locator)
        return false;

    auto& texture = it->second;
    texture.source = std::move(source);
    texture.fileMetadata = file;
    texture.sourceFormat.reset();
    texture.mipBytes.clear();
    texture.width = texture.height = texture.levels = texture.budgetMip = 0;
    texture.retryAt = 0;
    texture.failed = false;
    texture.refreshPending = true;
    if (texture.work)
        texture.work->cancelled = true;
    Queue(id, texture);
    return true;
}

void VansTextureStreaming::Unregister(VansTextureStreamHandle id)
{
    const auto it = m_Textures.find(id);
    if (it == m_Textures.end())
        return;

    if (!it->second.work)
    {
        if (it->second.queued)
            m_Queue.erase(std::find(m_Queue.begin(), m_Queue.end(), id));
        m_Textures.erase(it);
    }
    else
        it->second.removed = true;
}

std::optional<std::uint32_t> VansTextureStreaming::PublishedMip(VansTextureStreamHandle id) const
{
    const auto it = m_Textures.find(id);
    return it == m_Textures.end() || it->second.removed ? std::nullopt : it->second.publishedMip;
}

std::optional<Vans::VansCookedTextureFormat> VansTextureStreaming::PublishedResidentFormat(VansTextureStreamHandle id,
    const Vans::VansReadFileMetadata& file, std::uint32_t maxResidentDimension) const
{
    const auto it = m_Textures.find(id);
    if (it == m_Textures.end())
        return std::nullopt;
    const auto& texture = it->second;
    if (texture.removed || texture.refreshPending || !texture.fileMetadata || !texture.publishedMip ||
        !(*texture.fileMetadata == file) || *texture.publishedMip !=
        Vans::SelectTextureResidentMip(texture.width, texture.height, maxResidentDimension))
        return std::nullopt;
    return texture.sourceFormat;
}

void VansTextureStreaming::UpdateDemand(const std::vector<VansTextureStreamDemand>& observations)
{
    for (const auto& observation : observations)
    {
        if (!observation.dimension)
            continue;
        const auto it = m_Textures.find(observation.texture);
        if (it == m_Textures.end() || it->second.removed || it->second.failed)
            continue;
        auto& texture = it->second;
        texture.lastVisible = m_RenderSeconds;
        if (texture.observedFrame != m_Frame)
        {
            texture.observedFrame = m_Frame;
            texture.observedDimension = 0;
        }
        texture.observedDimension = (std::max)(texture.observedDimension, observation.dimension);
        if (texture.dormant)
        {
            texture.dormant = false;
            texture.retryAt = 0;
            Queue(observation.texture, texture);
        }
        if (observation.dimension > m_Limits.tailDimension && !texture.demandTracked)
        {
            m_Demanded.push_back(observation.texture);
            texture.demandTracked = true;
        }
    }

    m_Demanded.erase(std::remove_if(m_Demanded.begin(), m_Demanded.end(), [&](const auto id)
    {
        const auto it = m_Textures.find(id);
        if (it == m_Textures.end() || it->second.removed)
            return true;
        auto& texture = it->second;
        if (texture.failed)
        {
            texture.demandTracked = false;
            texture.demand = 0;
            texture.reduceAfter = 0.0;
            return true;
        }
        const auto observed = texture.observedFrame == m_Frame ? texture.observedDimension : 0;
        const auto quality = [&](std::uint32_t dimension)
        {
            return texture.levels ? texture.levels - MipForDimension(texture, dimension) : dimension;
        };
        const auto requested = quality(observed);
        const auto current = quality(texture.demand);
        if (requested < current)
        {
            if (texture.reduceAfter == 0.0)
                texture.reduceAfter = m_RenderSeconds + ReductionHoldSeconds;
            if (m_RenderSeconds < texture.reduceAfter)
                return false;
        }
        texture.reduceAfter = 0.0;
        if (requested != current)
        {
            texture.demand = observed;
            Queue(id, texture);
        }
        texture.demandTracked = observed > m_Limits.tailDimension;
        if (!texture.demandTracked)
            texture.demand = 0;
        return !texture.demandTracked;
    }), m_Demanded.end());
}

bool VansTextureStreaming::Evict(VansTextureStreamHandle id, Texture& texture)
{
    if (m_GPU.PublishFallback(id) != VansTextureStreamResult::Accepted)
        return false;

    texture.publishedMip.reset();
    texture.initialResident.reset();
    texture.dormant = true;
    if (texture.work)
        texture.work->cancelled = true;
    return true;
}

void VansTextureStreaming::ReclaimInactive()
{
    auto remaining = m_Limits.transactions;
    const bool tailBlocked = m_RenderSeconds < m_TailBlockedUntil;
    VansTextureStreamHandle pressureVictim = 0;
    double oldestUse = m_RenderSeconds;
    for (auto& [id, texture] : m_Textures)
    {
        if (texture.removed || texture.failed || (!texture.publishedMip && !texture.initialResident))
            continue;

        if (!texture.lastVisible)
            texture.lastVisible = m_RenderSeconds;
        const auto idleSeconds = m_RenderSeconds - *texture.lastVisible;
        if (remaining && idleSeconds >= IdleRetentionSeconds)
        {
            if (Evict(id, texture))
                --remaining;
            continue;
        }
        if (tailBlocked && idleSeconds >= ReductionHoldSeconds &&
            (*texture.lastVisible < oldestUse || (*texture.lastVisible == oldestUse && id < pressureVictim)))
        {
            pressureVictim = id;
            oldestUse = *texture.lastVisible;
        }
    }
    if (remaining == m_Limits.transactions && pressureVictim && Evict(pressureVictim, m_Textures.at(pressureVictim)))
    {
        m_TailBlockedUntil = 0.0;
        VANS_LOG("[TextureStreaming] Scheduled reclaim for a blocked tail texture=" << pressureVictim);
    }
}

std::uint32_t VansTextureStreaming::TargetMip(const Texture& texture) const
{
    if (texture.preparation)
        return texture.preparationTarget == VansTextureResidencyTarget::Fixed
            ? Vans::SelectTextureResidentMip(texture.width, texture.height, texture.source.maxResidentDimension)
            : MipForDimension(texture, 0);
    const auto dimension = texture.publishedMip || texture.initialResident ? texture.demand : 0;
    return (std::max)(texture.budgetMip, MipForDimension(texture, dimension));
}

std::uint32_t VansTextureStreaming::MipForDimension(const Texture& texture, std::uint32_t dimension) const
{
    const auto requested = (std::max)(dimension, m_Limits.tailDimension);
    const auto cap = texture.source.maxResidentDimension;
    const auto limit = cap ? (std::min)(cap, requested) : requested;
    auto mip = Vans::SelectTextureResidentMip(texture.width, texture.height, limit);
    if (dimension > m_Limits.tailDimension && mip != 0 &&
        (std::max)(texture.width >> mip, texture.height >> mip) < limit &&
        (!cap || (std::max)(texture.width >> (mip - 1), texture.height >> (mip - 1)) <= cap))
        --mip;
    return (std::min)(mip, texture.levels - 1);
}

void VansTextureStreaming::SolveBudget(std::uint64_t bytes)
{
    const auto residentLimit = bytes;
    std::size_t limited = 0;
    m_BudgetOrder.clear();
    for (const auto& [id, texture] : m_Textures)
    {
        if (texture.preparation || texture.mipBytes.empty() || texture.removed || texture.failed || texture.dormant)
            continue;
        m_BudgetOrder.push_back(id);
        const auto tail = texture.mipBytes[MipForDimension(texture, 0)];
        bytes -= (std::min)(bytes, tail);
        bytes -= (std::min)(bytes, m_Limits.imageAllocationPadding);
    }
    std::sort(m_BudgetOrder.begin(), m_BudgetOrder.end(), [this](auto a, auto b)
    {
        const auto first = m_Textures.at(a).demand;
        const auto second = m_Textures.at(b).demand;
        return first != second ? first > second : a < b;
    });
    for (const auto id : m_BudgetOrder)
    {
        auto& texture = m_Textures.at(id);
        const auto tail = MipForDimension(texture, 0);
        const auto wanted = MipForDimension(texture, texture.demand);
        auto target = tail;
        while (target > wanted && texture.mipBytes[target - 1] - texture.mipBytes[tail] <= bytes)
            --target;
        if (target > wanted)
            ++limited;
        bytes -= texture.mipBytes[target] - texture.mipBytes[tail];
        if (target == texture.budgetMip)
            continue;
        if (target > texture.budgetMip)
            texture.retryAt = 0;
        texture.budgetMip = target;
        Queue(id, texture);
    }
    if (limited != m_BudgetLimitedCount)
    {
        VANS_LOG("[TextureStreaming] Budget solve residentLimit=" << residentLimit << " limitedTextures=" << limited);
        m_BudgetLimitedCount = limited;
    }
}

void VansTextureStreaming::Queue(VansTextureStreamHandle id, Texture& texture)
{
    if (!texture.queued && !texture.work && !texture.failed && !texture.removed && !texture.dormant &&
        (!texture.publishedMip || texture.refreshPending || TargetMip(texture) != *texture.publishedMip))
    {
        m_Queue.push_back(id);
        texture.queued = true;
    }
}

void VansTextureStreaming::Finish(VansTextureStreamHandle id, Texture& texture, VansTextureStreamResult result)
{
    texture.work.reset();
    if (texture.preparation)
    {
        const auto status = texture.preparedImage ? VansTextureResidencyStatus::Ready :
            result == VansTextureStreamResult::Budget ? VansTextureResidencyStatus::BudgetDenied : VansTextureResidencyStatus::Failed;
        texture.preparation->m_Status.store(status, std::memory_order_release);
        return;
    }
    texture.failed = result == VansTextureStreamResult::Failed;
    if (result == VansTextureStreamResult::Retry)
        texture.retryAt = m_Frame + 8;
    if (result == VansTextureStreamResult::Budget)
        texture.retryAt = m_Frame + 60;
    Queue(id, texture);
}

bool VansTextureStreaming::Advance(VansTextureStreamHandle id, Texture& texture)
{
    auto& work = *texture.work;
    using State = Transaction::State;
    if (work.state == State::Recorded || work.state == State::Submitted)
        return true;
    if (texture.removed)
        return false;
    if (texture.failed)
    {
        Finish(id, texture, VansTextureStreamResult::Failed);
        return false;
    }
    if (work.cancelled)
    {
        Finish(id, texture, VansTextureStreamResult::Accepted);
        return false;
    }

    if ((texture.publishedMip || texture.initialResident) && work.image && work.top != TargetMip(texture))
    {
        Finish(id, texture, VansTextureStreamResult::Accepted);
        return false;
    }

    if (work.state == State::Complete)
    {
        if (texture.preparation)
        {
            texture.preparedImage = std::move(work.image);
            VANS_LOG("[TextureStreaming] Ready resident candidate=" << id << " topMip=" << work.top);
            Finish(id, texture, VansTextureStreamResult::Accepted);
            return false;
        }
        const auto result = m_GPU.Publish(id, work.top, work.image, texture.refreshPending);
        if (result == VansTextureStreamResult::Retry)
            return true;
        if (result == VansTextureStreamResult::Accepted)
        {
            texture.publishedMip = work.top;
            texture.initialResident.reset();
            texture.refreshPending = false;
            if (!texture.lastVisible)
                texture.lastVisible = m_RenderSeconds;
        }
        Finish(id, texture, result);
        return false;
    }
    if (work.state == State::Payload)
        return true;

    switch (work.read->GetState())
    {
    case SourceState::Failed:
        VANS_LOG_WARN("[TextureStreaming] " << work.read->Error());
        Finish(id, texture, VansTextureStreamResult::Failed);
        return false;
    case SourceState::PayloadReady:
        work.payload = work.read->TakePayload();
        work.state = State::Payload;
        return true;
    case SourceState::Ready:
        if (!work.image)
        {
            const auto file = work.read->FileMetadata();
            if (texture.fileMetadata && !(*texture.fileMetadata == file))
            {
                VANS_LOG_WARN("[TextureStreaming] Cooked texture changed before the next request: "
                    << texture.source.diagnosticPath.u8string());
                Finish(id, texture, VansTextureStreamResult::Failed);
                return false;
            }
            texture.fileMetadata = file;
            const auto& header = work.read->Header();
            texture.sourceFormat = header.format;
            texture.width = header.width;
            texture.height = header.height;
            texture.levels = header.mipCount;
            if (!texture.preparation && texture.mipBytes.empty())
            {
                texture.mipBytes.resize(texture.levels);
                std::uint64_t bytes = 0;
                for (auto mip = texture.levels; mip > 0; --mip)
                {
                    bytes += work.read->Mips()[mip - 1].size;
                    texture.mipBytes[mip - 1] = bytes;
                }
            }
            if (const auto& resident = texture.initialResident; !texture.refreshPending && resident && resident->file &&
                *resident->file == file && resident->mipLevels && resident->mipLevels <= texture.levels)
            {
                const auto top = texture.levels - resident->mipLevels;
                const auto& base = work.read->Mips()[top];
                if (base.width == resident->width && base.height == resident->height)
                {
                    texture.publishedMip = top;
                    texture.initialResident.reset();
                }
            }
            work.top = work.mip = TargetMip(texture);
            if (work.top >= texture.levels)
            {
                Finish(id, texture, VansTextureStreamResult::Failed);
                return false;
            }
            if (!texture.refreshPending && texture.publishedMip == work.top)
            {
                Finish(id, texture, VansTextureStreamResult::Accepted);
                return false;
            }

            const auto& base = work.read->Mips()[work.top];
            const bool reclaim = !texture.refreshPending && (texture.publishedMip ? work.top > *texture.publishedMip :
                texture.initialResident && (base.width < texture.initialResident->width || base.height < texture.initialResident->height));
            const bool fixed = texture.preparation && texture.preparationTarget == VansTextureResidencyTarget::Fixed;
            const auto allocationType = fixed ? VansTextureStreamAllocation::FixedCandidate :
                reclaim ? VansTextureStreamAllocation::Reclaim : VansTextureStreamAllocation::Residency;
            const auto allocation = m_GPU.Allocate(id, { header.format, base.width, base.height,
                texture.levels - work.top }, allocationType, work.image);
            if (allocation != VansTextureStreamResult::Accepted || !work.image)
            {
                if (!texture.preparation && allocation == VansTextureStreamResult::Budget && work.top == MipForDimension(texture, 0))
                {
                    if (texture.observedFrame != m_Frame && !texture.publishedMip && !texture.initialResident)
                        texture.dormant = true;
                    else
                        m_TailBlockedUntil = m_RenderSeconds + TailPressureWindowSeconds;
                }
                Finish(id, texture, allocation == VansTextureStreamResult::Accepted
                    ? VansTextureStreamResult::Failed : allocation);
                return false;
            }
        }
        if (!work.read->RequestMipSlice(work.mip, work.offset,
            m_Limits.copyBytesPerFrame / m_Limits.transactions, work.slice))
        {
            Finish(id, texture, VansTextureStreamResult::Failed);
            return false;
        }
        break;
    default:
        break;
    }

    work.read->Advance(texture.demand ? Vans::VansIOPriority::High : Vans::VansIOPriority::Normal);
    return true;
}

void VansTextureStreaming::PrepareFrame(const std::vector<VansTextureStreamDemand>& observations,
    double renderSeconds, std::uint64_t residentBudgetBytes)
{
    ++m_Frame;
    m_RenderSeconds = renderSeconds;
    UpdateDemand(observations);
    if (renderSeconds >= m_NextBudgetSolve)
    {
        ReclaimInactive();
        if (residentBudgetBytes != UINT64_MAX)
            SolveBudget(residentBudgetBytes);
        m_NextBudgetSolve = renderSeconds + 0.25;
    }
    for (auto& completion : m_IO.PollCompletions(m_Channel, m_Limits.transactions))
    {
        for (const auto id : m_Active)
            if (m_Textures.at(id).work->read->Accept(completion))
                break;
    }

    for (auto it = m_Active.begin(); it != m_Active.end();)
    {
        auto& texture = m_Textures.at(*it);
        if (Advance(*it, texture))
        {
            ++it;
            continue;
        }
        if (texture.removed)
            m_Textures.erase(*it);
        it = m_Active.erase(it);
    }

    const auto queuedPriority = [&](const Texture& texture)
    {
        if (texture.retryAt > m_Frame)
            return QueuedPriority::Deferred;
        if (texture.preparation)
            return QueuedPriority::Preparation;
        if (texture.publishedMip && !texture.refreshPending && TargetMip(texture) > *texture.publishedMip)
            return QueuedPriority::Reclaim;
        if (texture.observedFrame == m_Frame && texture.observedDimension != 0)
            return texture.publishedMip || texture.initialResident ?
                QueuedPriority::VisibleUpgrade : QueuedPriority::VisibleMiss;
        return QueuedPriority::Background;
    };

    // Rank ready work using this frame's observations only when a transaction slot opens.
    // Equal priorities keep queue order. Active transfers continue through their normal lifetime.
    for (std::size_t attempts = std::min(m_Queue.size(), m_Limits.transactions);
        attempts && m_Active.size() < m_Limits.transactions; --attempts)
    {
        auto selected = m_Queue.end();
        auto bestPriority = QueuedPriority::Deferred;
        for (auto it = m_Queue.begin(); it != m_Queue.end(); ++it)
        {
            const auto priority = queuedPriority(m_Textures.at(*it));
            if (priority <= bestPriority)
                continue;
            selected = it;
            bestPriority = priority;
            if (priority == QueuedPriority::Preparation)
                break;
        }
        if (selected == m_Queue.end())
            break;
        const auto id = *selected;
        m_Queue.erase(selected);
        auto& texture = m_Textures.at(id);
        texture.queued = false;
        if (texture.dormant)
            continue;
        if (texture.publishedMip && !texture.refreshPending && TargetMip(texture) == *texture.publishedMip)
            continue;
        texture.work = std::make_unique<Transaction>();
        texture.work->read = std::make_unique<Vans::VansTextureMipSource>(
            m_IO, m_Channel, texture.source.locator, texture.source.diagnosticPath);
        m_Active.push_back(id);
        texture.work->read->Advance(texture.demand ? Vans::VansIOPriority::High : Vans::VansIOPriority::Normal);
    }
}

void VansTextureStreaming::RecordUploads(std::uint32_t slot)
{
    using State = Transaction::State;
    for (const auto id : m_Active)
    {
        auto& texture = m_Textures.at(id);
        auto& work = *texture.work;
        if (texture.removed || texture.failed || work.cancelled || work.state != State::Payload)
            continue;

        const auto& mip = work.read->Mips()[work.mip];
        const auto result = m_GPU.Record(*work.image, { work.slice, work.payload.Data(),
            work.mip - work.top, work.offset == 0, work.offset + work.slice.bytes == mip.size });
        if (result == VansTextureStreamResult::Accepted)
        {
            work.slot = slot;
            work.state = State::Recorded;
        }
        else if (result == VansTextureStreamResult::Failed)
        {
            texture.failed = true;
        }
    }
}

void VansTextureStreaming::ResolveUploads(std::uint32_t slot, bool submitted)
{
    using State = Transaction::State;
    for (const auto id : m_Active)
    {
        auto& work = *m_Textures.at(id).work;
        if (work.state != State::Recorded || work.slot != slot)
            continue;
        work.state = submitted ? State::Submitted : State::Payload;
        if (submitted)
            work.payload = {};
    }
}

void VansTextureStreaming::RetireFrameSlot(std::uint32_t slot)
{
    using State = Transaction::State;
    for (const auto id : m_Active)
    {
        auto& work = *m_Textures.at(id).work;
        if (work.state != State::Submitted || work.slot != slot)
            continue;
        work.offset += work.slice.bytes;
        if (work.offset == work.read->Mips()[work.mip].size)
        {
            ++work.mip;
            work.offset = 0;
        }
        work.state = work.mip == work.read->Mips().size() ? State::Complete : State::Reading;
    }
}
}
