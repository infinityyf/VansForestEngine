#include "VansAsyncIO.h"
#include "VansDirectoryProvider.h"

#include <algorithm>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>
#include <utility>

namespace Vans
{
struct VansIOQuotaState
{
    VansIOQuotaState(std::uint64_t service, VansIOQuotaLimits limits) : service(service), limits(limits) {}

    const std::uint64_t service;
    const VansIOQuotaLimits limits;
    std::size_t requests = 0;
    std::atomic<std::size_t> files{0};
    std::atomic<std::size_t> bytes{0};
};

namespace
{
std::atomic<std::uint64_t> g_NextServiceId{1};

struct VansAsyncIOBudget
{
    std::atomic<std::size_t> files{0};
    std::atomic<std::size_t> bytes{0};
    std::atomic<std::size_t> bufferLeases{0};
};

struct VansAsyncReadFile : VansReadFileState
{
    VansAsyncReadFile(std::shared_ptr<VansAsyncIOBudget> budget,
        std::shared_ptr<VansAsyncIOBudget> channelBudget, std::shared_ptr<VansIOQuotaState> quota)
        : budget(std::move(budget)), channelBudget(std::move(channelBudget)), quota(std::move(quota))
    {
        ++this->budget->files;
        ++this->channelBudget->files;
        if (this->quota) ++this->quota->files;
    }

    std::shared_ptr<VansAsyncIOBudget> budget;
    std::shared_ptr<VansAsyncIOBudget> channelBudget;
    std::shared_ptr<VansIOQuotaState> quota;
    VansAsyncReadFile* next = nullptr;
    uv_fs_t closeRequest{};
};

void DeleteAsyncFile(VansAsyncReadFile* file)
{
    const auto budget = file->budget;
    const auto channelBudget = file->channelBudget;
    const auto quota = file->quota;
    delete file;
    --budget->files;
    if (quota) --quota->files;
    --channelBudget->files;
}

// 文件释放可能发生在任意消费者线程。使用文件自身预留的关闭节点。
struct VansAsyncCloseQueue
{
    void Release(VansAsyncReadFile* file)
    {
        if (file->file >= 0)
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (wake)
            {
                file->next = head;
                head = file;
                uv_async_send(wake);
                return;
            }
        }
        DeleteAsyncFile(file);
    }

    VansAsyncReadFile* Take(bool stop)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stop)
            wake = nullptr;
        return std::exchange(head, nullptr);
    }

    std::mutex mutex;
    uv_async_t* wake = nullptr;
    VansAsyncReadFile* head = nullptr;
};

enum class VansRequestStage { Free, Queued, Resolve, Open, Stat, Read, Done };
}

struct VansReadBufferState
{
    VansReadBufferState(std::size_t size, std::shared_ptr<VansAsyncIOBudget> budget,
        std::shared_ptr<VansAsyncIOBudget> channelBudget, std::shared_ptr<VansIOQuotaState> quota)
        : bytes(size), budget(std::move(budget)), channelBudget(std::move(channelBudget)), quota(std::move(quota))
    {
    }
    ~VansReadBufferState()
    {
        const auto size = bytes.size();
        std::vector<char>().swap(bytes);
        budget->bytes -= size;
        channelBudget->bytes -= size;
        if (quota) quota->bytes -= size;
        --channelBudget->bufferLeases;
    }

    std::vector<char> bytes;
    std::shared_ptr<VansAsyncIOBudget> budget;
    std::shared_ptr<VansAsyncIOBudget> channelBudget;
    std::shared_ptr<VansIOQuotaState> quota;
};

struct VansIOChannelState
{
    std::uint64_t service = 0;
    bool accepting = true;
    bool abandoned = false;
    std::size_t requests = 0;
    std::shared_ptr<VansAsyncIOBudget> budget = std::make_shared<VansAsyncIOBudget>();
    std::shared_ptr<VansIOQuotaState> quota;
};

struct VansAsyncIOState
{
    struct VansRequest
    {
        VansAsyncIOState* owner = nullptr;
        VansRequestStage stage = VansRequestStage::Free;
        std::shared_ptr<VansIOChannelState> channel;
        VansIOCompletion result;
        VansIOPriority priority = VansIOPriority::Normal;
        VansContentLocator locator;
        std::string path;
        VansIOError resolveError;
        std::uint64_t offset = 0;
        std::size_t length = 0;
        std::size_t chunk = 0;
        std::uint64_t order = 0;
        std::uint64_t queuedAt = 0;
        std::uint64_t ioStarted = 0;
        bool opening = false;
        bool cancelled = false;
        bool triedCancel = false;
        uv_fs_t fs{};
        uv_work_t work{};
    };

    explicit VansAsyncIOState(VansAsyncIOLimits limits)
        : limits(limits), requests(limits.requests)
    {
        if (!limits.requests || !limits.requestsPerChannel || !limits.inFlight ||
            !limits.openFiles || !limits.openFilesPerChannel)
            throw std::invalid_argument("Invalid IOCore queue limits");
        int status = uv_loop_init(&loop);
        if (status < 0)
            throw std::runtime_error(uv_strerror(status));
        status = uv_async_init(&loop, &wake, [](uv_async_t* signal)
        {
            static_cast<VansAsyncIOState*>(signal->data)->Pump();
        });
        if (status < 0)
        {
            uv_loop_close(&loop);
            throw std::runtime_error(uv_strerror(status));
        }
        wake.data = this;
        closes->wake = &wake;
        try
        {
            worker = std::thread([this]
            {
                uv_run(&loop, UV_RUN_DEFAULT);
                uv_loop_close(&loop);
            });
        }
        catch (...)
        {
            uv_close(reinterpret_cast<uv_handle_t*>(&wake), nullptr);
            uv_run(&loop, UV_RUN_DEFAULT);
            uv_loop_close(&loop);
            throw;
        }
    }

    void Shutdown()
    {
        std::lock_guard<std::mutex> shutdownLock(shutdownMutex);
        if (!worker.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            uv_async_send(&wake);
        }
        worker.join();
    }

    bool Owns(const VansIOChannel& channel) const
    {
        return channel.m_State && channel.m_State->service == serviceId;
    }

    VansIOError Reserve(const VansIOChannel& channel, VansIOPriority priority, VansRequest*& slot)
    {
        if (!Owns(channel))
            return {VansIOErrorCode::InvalidHandle};
        if (stopping || !channel.m_State->accepting)
            return {VansIOErrorCode::ShuttingDown};
        if (priority != VansIOPriority::Normal && priority != VansIOPriority::High)
            return {VansIOErrorCode::InvalidRange};
        const auto& quota = channel.m_State->quota;
        if (channel.m_State->requests >= limits.requestsPerChannel ||
            (quota && quota->requests >= quota->limits.requests))
            return {VansIOErrorCode::WouldBlock};
        for (auto& request : requests)
        {
            if (request.stage == VansRequestStage::Free)
            {
                slot = &request;
                return {};
            }
        }
        return {VansIOErrorCode::WouldBlock};
    }

    void Accept(VansRequest& request, const VansIOChannel& channel, VansIOPriority priority, VansIORequestId& id)
    {
        request.owner = this;
        request.channel = channel.m_State;
        ++request.channel->requests;
        if (request.channel->quota) ++request.channel->quota->requests;
        request.priority = priority;
        request.result.id = id = {serviceId, ++sequence};
        Enqueue(request);
        uv_async_send(&wake);
    }

    void ReleaseRequest(VansRequest& request)
    {
        --request.channel->requests;
        if (request.channel->quota) --request.channel->quota->requests;
        request = {};
    }

    void Enqueue(VansRequest& request)
    {
        request.stage = VansRequestStage::Queued;
        request.order = ++order;
        request.queuedAt = uv_hrtime();
        ++stats.queued;
    }

    VansIOError SubmitOpen(const VansIOChannel& channel, const VansContentLocator& locator,
        std::string path, VansIORequestId& id, VansIOPriority priority)
    {
        id = {};
        std::lock_guard<std::mutex> lock(mutex);
        VansRequest* slot = nullptr;
        if (const auto error = Reserve(channel, priority, slot))
            return error;
        if (locator && !locator.m_Mount->accepting.load())
            return {VansIOErrorCode::ShuttingDown};
        const auto& quota = channel.m_State->quota;
        if (budget->files >= limits.openFiles || channel.m_State->budget->files >= limits.openFilesPerChannel ||
            (quota && quota->files >= quota->limits.openFiles))
            return {VansIOErrorCode::WouldBlock};

        try
        {
            slot->locator = locator;
            slot->result.file.m_State = std::shared_ptr<VansAsyncReadFile>(
                new VansAsyncReadFile(budget, channel.m_State->budget, quota),
                [queue = closes](VansAsyncReadFile* file) { queue->Release(file); });
        }
        catch (const std::bad_alloc&)
        {
            *slot = {};
            return {VansIOErrorCode::WouldBlock};
        }
        slot->path = std::move(path);
        slot->opening = true;
        Accept(*slot, channel, priority, id);
        return {};
    }

    VansIOError SubmitRead(const VansIOChannel& channel, const VansReadFileLease& file,
        std::uint64_t offset, std::size_t size, VansReadBufferLease& buffer,
        VansIORequestId& id, VansIOPriority priority)
    {
        id = {};
        std::lock_guard<std::mutex> lock(mutex);
        VansRequest* slot = nullptr;
        if (const auto error = Reserve(channel, priority, slot))
            return error;
        if (const auto error = VansValidateRead(file, offset, size))
            return error;
        if (!buffer || buffer.m_State->channelBudget != channel.m_State->budget)
            return {VansIOErrorCode::InvalidHandle};
        if (size > buffer.Size())
            return {VansIOErrorCode::InvalidRange};
        slot->offset = offset;
        slot->length = size;
        slot->result.file = file;
        slot->result.buffer = std::move(buffer);
        stats.requestedBytes += size;
        Accept(*slot, channel, priority, id);
        return {};
    }

    void Complete(VansRequest& request, VansIOError error)
    {
        if (request.cancelled)
            error = {VansIOErrorCode::Cancelled};
        if (error.code == VansIOErrorCode::Cancelled)
            ++stats.cancellations;
        else if (error)
            ++stats.failures;
        if (error && request.opening)
            request.result.file = {};
        if (request.channel->abandoned)
        {
            ReleaseRequest(request);
            return;
        }
        request.result.error = error;
        request.stage = VansRequestStage::Done;
        request.order = ++order;
        ++stats.completed;
    }

    void CompleteStage(VansRequest& request)
    {
        --stats.inFlight;
        stats.ioNanoseconds += uv_hrtime() - request.ioStarted;
    }

    void Pump()
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& request : requests)
        {
            if (request.stage == VansRequestStage::Free || request.stage == VansRequestStage::Done)
                continue;
            request.cancelled |= stopping;
            if (!request.cancelled)
                continue;
            if (request.stage == VansRequestStage::Queued)
            {
                --stats.queued;
                Complete(request, {VansIOErrorCode::Cancelled});
            }
            else if (!request.triedCancel)
            {
                request.triedCancel = true;
                uv_cancel(request.stage == VansRequestStage::Resolve
                    ? reinterpret_cast<uv_req_t*>(&request.work)
                    : reinterpret_cast<uv_req_t*>(&request.fs));
            }
        }

        while (stats.inFlight < limits.inFlight && stats.queued)
        {
            VansRequest* normal = nullptr;
            VansRequest* high = nullptr;
            for (auto& request : requests)
            {
                if (request.stage != VansRequestStage::Queued)
                    continue;
                auto*& oldest = request.priority == VansIOPriority::High ? high : normal;
                if (!oldest || request.order < oldest->order)
                    oldest = &request;
            }
            // 长读让出槽位后重新排队，限制连续高优先级派发以保证普通读进展。
            constexpr unsigned maxHighBurst = 4;
            auto* next = high && (!normal || highBurst < maxHighBurst) ? high : normal;
            highBurst = next == high ? std::min(highBurst + 1, maxHighBurst) : 0;
            --stats.queued;
            stats.queueNanoseconds += uv_hrtime() - next->queuedAt;
            Dispatch(*next);
        }

        const bool stop = stopping && stats.inFlight == 0 && stats.queued == 0;
        for (auto* file = closes->Take(stop); file;)
        {
            auto* next = file->next;
            file->closeRequest.data = file;
            const int result = uv_fs_close(&loop, &file->closeRequest, file->file, [](uv_fs_t* request)
            {
                auto* closed = static_cast<VansAsyncReadFile*>(request->data);
                uv_fs_req_cleanup(request);
                // close 返回错误时文件描述符可能已经回收，不能对它重试。
                closed->file = -1;
                DeleteAsyncFile(closed);
            });
            if (result < 0)
            {
                uv_fs_req_cleanup(&file->closeRequest);
                DeleteAsyncFile(file);
            }
            file = next;
        }
        if (stop && !uv_is_closing(reinterpret_cast<uv_handle_t*>(&wake)))
            uv_close(reinterpret_cast<uv_handle_t*>(&wake), nullptr);
    }

    void FinishRead(VansRequest& request, std::size_t result)
    {
        request.result.bytesRead += result;
        stats.actualBytes += result;
        if (result < request.chunk)
            ++stats.shortReads;
        if (result == 0)
            Complete(request, {VansIOErrorCode::UnexpectedEof});
        else if (request.cancelled || request.result.bytesRead == request.length)
            Complete(request, {});
        else
            Enqueue(request);
    }

    void Dispatch(VansRequest& request)
    {
        if ((request.opening && request.locator) ||
            (!request.opening && request.length && request.result.file.m_State->packed))
        {
            request.stage = VansRequestStage::Resolve;
            request.work.data = &request;
            ++stats.inFlight;
            request.ioStarted = uv_hrtime();
            const int result = uv_queue_work(&loop, &request.work, [](uv_work_t* work)
            {
                auto& req = *static_cast<VansRequest*>(work->data);
                try
                {
                    if (!req.opening)
                    {
                        const auto done = req.result.bytesRead;
                        req.chunk = std::min(req.length - done, VansMaxReadChunk);
                        req.resolveError = VansReadAt(req.result.file, req.offset + done,
                            req.result.buffer.m_State->bytes.data() + done, req.chunk);
                        return;
                    }
                    if (VansBindPacked(*req.locator.m_Mount, req.locator.m_Entry, *req.result.file.m_State))
                        return;
                    if (req.locator.m_Mount->pak)
                    {
                        req.resolveError = {VansIOErrorCode::NotFound};
                        return;
                    }
                    std::filesystem::path path;
                    req.resolveError = VansResolveEntry(*req.locator.m_Mount, req.locator.m_Entry, path);
                    if (!req.resolveError)
                        req.resolveError = VansEncodePath(path, req.path);
                }
                catch (const std::bad_alloc&)
                {
                    req.resolveError = {VansIOErrorCode::WouldBlock};
                }
                catch (const std::filesystem::filesystem_error&)
                {
                    req.resolveError = {VansIOErrorCode::InvalidPath};
                }
            }, [](uv_work_t* work, int status)
            {
                auto& req = *static_cast<VansRequest*>(work->data);
                auto& owner = *req.owner;
                {
                    std::lock_guard<std::mutex> lock(owner.mutex);
                    owner.CompleteStage(req);
                    req.cancelled |= owner.stopping;
                    if (req.cancelled || status < 0 || req.resolveError)
                        owner.Complete(req, status < 0 ? VansMapUVError(status) : req.resolveError);
                    else if (!req.opening)
                        owner.FinishRead(req, req.chunk);
                    else if (req.result.file.m_State->packed)
                        owner.Complete(req, {});
                    else
                        owner.StartFileStage(req, VansRequestStage::Open);
                }
                owner.Pump();
            });
            if (result < 0)
            {
                CompleteStage(request);
                Complete(request, VansMapUVError(result));
            }
        }
        else if (request.opening)
            StartFileStage(request, VansRequestStage::Open);
        else if (request.length == 0)
            Complete(request, {});
        else
            StartFileStage(request, VansRequestStage::Read);
    }

    void StartFileStage(VansRequest& request, VansRequestStage stage)
    {
        request.stage = stage;
        request.fs.data = &request;
        request.ioStarted = uv_hrtime();
        ++stats.inFlight;
        const auto complete = [](uv_fs_t* fs)
        {
            auto& req = *static_cast<VansRequest*>(fs->data);
            auto& owner = *req.owner;
            {
                std::lock_guard<std::mutex> lock(owner.mutex);
                owner.OnFileStage(req);
            }
            owner.Pump();
        };

        int result = 0;
        if (stage == VansRequestStage::Open)
            result = uv_fs_open(&loop, &request.fs, request.path.c_str(),
                UV_FS_O_RDONLY | UV_FS_O_NONBLOCK, 0, complete);
        else if (stage == VansRequestStage::Stat)
            result = uv_fs_fstat(&loop, &request.fs, request.result.file.m_State->file, complete);
        else
        {
            const auto done = request.result.bytesRead;
            request.chunk = std::min(request.length - done, VansMaxReadChunk);
            auto buffer = uv_buf_init(request.result.buffer.m_State->bytes.data() + done,
                static_cast<unsigned>(request.chunk));
            result = uv_fs_read(&loop, &request.fs, request.result.file.m_State->file, &buffer, 1,
                static_cast<std::int64_t>(request.offset + done), complete);
        }
        if (result < 0)
        {
            uv_fs_req_cleanup(&request.fs);
            CompleteStage(request);
            Complete(request, VansMapUVError(result));
        }
    }

    void OnFileStage(VansRequest& request)
    {
        CompleteStage(request);
        const auto result = request.fs.result;
        const auto stat = request.fs.statbuf;
        uv_fs_req_cleanup(&request.fs);
        request.cancelled |= stopping;
        if (result < 0)
        {
            Complete(request, VansMapUVError(static_cast<int>(result)));
            return;
        }
        switch (request.stage)
        {
        case VansRequestStage::Open:
            request.result.file.m_State->file = static_cast<uv_file>(result);
            if (request.cancelled)
                Complete(request, {});
            else
                StartFileStage(request, VansRequestStage::Stat);
            break;
        case VansRequestStage::Stat:
            Complete(request, VansReadMetadata(stat, request.result.file.m_State->metadata));
            break;
        case VansRequestStage::Read:
            FinishRead(request, static_cast<std::size_t>(result));
            break;
        default:
            std::terminate();
        }
    }

    const VansAsyncIOLimits limits;
    const std::uint64_t serviceId = g_NextServiceId++;
    const std::shared_ptr<VansAsyncIOBudget> budget = std::make_shared<VansAsyncIOBudget>();
    const std::shared_ptr<VansAsyncCloseQueue> closes = std::make_shared<VansAsyncCloseQueue>();
    mutable std::mutex mutex;
    std::mutex shutdownMutex;
    std::vector<VansRequest> requests;
    VansAsyncIOStats stats;
    std::uint64_t sequence = 0;
    std::uint64_t order = 0;
    unsigned highBurst = 0;
    bool stopping = false;
    uv_loop_t loop{};
    uv_async_t wake{};
    std::thread worker;

    friend class VansAsyncIO;
};

const char* VansReadBufferLease::Data() const noexcept
{
    return m_State ? m_State->bytes.data() : nullptr;
}

std::size_t VansReadBufferLease::Size() const noexcept
{
    return m_State ? m_State->bytes.size() : 0;
}

VansAsyncIO::VansAsyncIO(VansAsyncIOLimits limits)
    : m_State(std::make_unique<VansAsyncIOState>(limits))
{
}

VansAsyncIO::~VansAsyncIO()
{
    Shutdown();
}

VansIOQuota VansAsyncIO::CreateQuota(VansIOQuotaLimits limits)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    VansIOQuota quota;
    if (!m_State->stopping && limits.requests && limits.openFiles && limits.bufferBytes)
        quota.m_State = std::make_shared<VansIOQuotaState>(m_State->serviceId, limits);
    return quota;
}

VansIOChannel VansAsyncIO::CreateChannel(const VansIOQuota& quota)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    VansIOChannel channel;
    if (!m_State->stopping && (!quota || quota.m_State->service == m_State->serviceId))
    {
        channel.m_State = std::make_shared<VansIOChannelState>();
        channel.m_State->service = m_State->serviceId;
        channel.m_State->quota = quota.m_State;
    }
    return channel;
}

void VansAsyncIO::CloseChannel(const VansIOChannel& channel)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    if (!m_State->Owns(channel))
        return;
    channel.m_State->accepting = false;
    if (m_State->stopping)
        return;
    for (auto& request : m_State->requests)
    {
        if (request.channel == channel.m_State && request.stage != VansRequestStage::Done)
            request.cancelled = true;
    }
    uv_async_send(&m_State->wake);
}

void VansAsyncIO::AbandonChannel(const VansIOChannel& channel)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    if (!m_State->Owns(channel))
        return;
    channel.m_State->accepting = false;
    channel.m_State->abandoned = true;
    for (auto& request : m_State->requests)
    {
        if (request.channel != channel.m_State)
            continue;
        if (request.stage == VansRequestStage::Done)
        {
            --m_State->stats.completed;
            m_State->ReleaseRequest(request);
        }
        else
            request.cancelled = true;
    }
    if (!m_State->stopping)
        uv_async_send(&m_State->wake);
}

bool VansAsyncIO::IsChannelDrained(const VansIOChannel& channel) const
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    return m_State->Owns(channel) && !channel.m_State->accepting &&
        channel.m_State->requests == 0 && channel.m_State->budget->files == 0 &&
        channel.m_State->budget->bufferLeases == 0;
}

VansIOError VansAsyncIO::AllocateBuffer(const VansIOChannel& channel, std::size_t size, VansReadBufferLease& buffer)
{
    std::shared_ptr<VansAsyncIOBudget> budget;
    std::shared_ptr<VansAsyncIOBudget> channelBudget;
    std::shared_ptr<VansIOQuotaState> quota;
    {
        std::lock_guard<std::mutex> lock(m_State->mutex);
        if (!m_State->Owns(channel))
            return {VansIOErrorCode::InvalidHandle};
        if (m_State->stopping || !channel.m_State->accepting)
            return {VansIOErrorCode::ShuttingDown};
        quota = channel.m_State->quota;
        if (size > m_State->limits.bufferBytes || size > m_State->limits.bufferBytesPerChannel ||
            (quota && size > quota->limits.bufferBytes) ||
            size > std::vector<char>().max_size())
            return {VansIOErrorCode::TooLarge};
        budget = m_State->budget;
        channelBudget = channel.m_State->budget;
        if (size > m_State->limits.bufferBytes - budget->bytes.load() ||
            size > m_State->limits.bufferBytesPerChannel - channelBudget->bytes.load() ||
            (quota && size > quota->limits.bufferBytes - quota->bytes.load()))
            return {VansIOErrorCode::WouldBlock};
        budget->bytes += size;
        channelBudget->bytes += size;
        if (quota) quota->bytes += size;
        ++channelBudget->bufferLeases;
        m_State->stats.peakBufferBytes = std::max(m_State->stats.peakBufferBytes,
            budget->bytes.load());
    }

    // 分配和清零可能涉及多个 MiB，保持 I/O pump 和其他 channel 的完成收割可推进。
    std::shared_ptr<VansReadBufferState> candidate;
    try
    {
        candidate = std::make_shared<VansReadBufferState>(size, budget, channelBudget, quota);
    }
    catch (const std::bad_alloc&)
    {
        budget->bytes -= size;
        channelBudget->bytes -= size;
        if (quota) quota->bytes -= size;
        --channelBudget->bufferLeases;
        return {VansIOErrorCode::WouldBlock};
    }

    {
        std::lock_guard<std::mutex> lock(m_State->mutex);
        if (m_State->stopping || !channel.m_State->accepting)
            return {VansIOErrorCode::ShuttingDown};
        buffer.m_State.swap(candidate);
    }
    return {};
}

VansIOError VansAsyncIO::OpenReadAsync(const VansIOChannel& channel, const VansContentLocator& locator,
    VansIORequestId& id, VansIOPriority priority)
{
    id = {};
    if (!locator)
        return {VansIOErrorCode::InvalidPath};
    return m_State->SubmitOpen(channel, locator, {}, id, priority);
}

VansIOError VansAsyncIO::OpenReadAsync(const VansIOChannel& channel, const std::filesystem::path& path,
    VansIORequestId& id, VansIOPriority priority)
{
    id = {};
    VansDirectoryMount mount;
    std::filesystem::path entry;
    if (VansRouteContent(path, mount, entry))
    {
        VansContentLocator locator;
        if (auto error = mount.Locate(entry, locator))
            return error;
        return OpenReadAsync(channel, locator, id, priority);
    }
    std::string utf8;
    if (const auto error = VansEncodePath(path, utf8))
        return error;
    return m_State->SubmitOpen(channel, {}, std::move(utf8), id, priority);
}

VansIOError VansAsyncIO::ReadAtAsync(const VansIOChannel& channel, const VansReadFileLease& file,
    std::uint64_t offset, std::size_t size, VansReadBufferLease& buffer,
    VansIORequestId& id, VansIOPriority priority)
{
    return m_State->SubmitRead(channel, file, offset, size, buffer, id, priority);
}

bool VansAsyncIO::Cancel(VansIORequestId id)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    if (id.service != m_State->serviceId || !id.sequence || m_State->stopping)
        return false;
    for (auto& request : m_State->requests)
    {
        if (request.result.id.sequence == id.sequence && request.stage != VansRequestStage::Done && !request.cancelled)
        {
            request.cancelled = true;
            uv_async_send(&m_State->wake);
            return true;
        }
    }
    return false;
}

std::vector<VansIOCompletion> VansAsyncIO::PollCompletions(const VansIOChannel& channel, std::size_t maxCount)
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    std::vector<VansIOCompletion> output;
    if (!m_State->Owns(channel))
        return output;
    output.reserve(std::min(maxCount, channel.m_State->requests));
    while (output.size() < maxCount)
    {
        VansAsyncIOState::VansRequest* next = nullptr;
        for (auto& request : m_State->requests)
        {
            if (request.stage == VansRequestStage::Done && request.channel == channel.m_State &&
                (!next || request.order < next->order))
                next = &request;
        }
        if (!next)
            break;
        output.push_back(std::move(next->result));
        --m_State->stats.completed;
        m_State->ReleaseRequest(*next);
    }
    return output;
}

VansAsyncIOStats VansAsyncIO::Stats() const
{
    std::lock_guard<std::mutex> lock(m_State->mutex);
    auto stats = m_State->stats;
    stats.openFiles = m_State->budget->files;
    stats.bufferBytes = m_State->budget->bytes;
    return stats;
}

void VansAsyncIO::Shutdown()
{
    m_State->Shutdown();
}
}
