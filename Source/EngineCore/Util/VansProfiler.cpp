#include "VansProfiler.h"

#if VANS_PROFILER_ENABLED

#include "VansProfilerInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
  #include <Windows.h>
#endif

namespace
{
    void PublishNativeThreadName(const char* name)
    {
#ifdef _WIN32
        // Match the profiler's bounded track label. A truncated UTF-8 sequence
        // must not change the existing byte-oriented profiler name contract.
        wchar_t wideName[48]{};
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1,
            wideName, static_cast<int>(std::size(wideName))) > 0)
            (void)SetThreadDescription(GetCurrentThread(), wideName);
#else
        (void)name;
#endif
    }

#ifdef _WIN32
    int64_t NowNs()
    {
        static const int64_t frequency = []
        {
            LARGE_INTEGER value{};
            QueryPerformanceFrequency(&value);
            return value.QuadPart;
        }();

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return Vans::ProfilerDetail::HostTicksToNs(now.QuadPart, frequency);
    }
#else
    int64_t NowNs()
    {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch()).count();
    }
#endif

    // 仅由 RenderThread 的成功 Present 通知写入；关闭详细 profiler 时也可采样。
    // 默认不打开文件、不读取时钟。每 128 个间隔写一次，完整保留慢帧与提交间隙。
    class VansPresentIntervalCapture final
    {
    public:
        VansPresentIntervalCapture()
        {
            const char* path = std::getenv("FORESTENGINE_PRESENT_TIMING_JSONL");
            if (path == nullptr || *path == '\0') return;
            try
            {
                m_Output.open(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
                if (!m_Output)
                {
                    std::fputs("[ERROR] [PresentTiming] Cannot open requested interval output.\n", stderr);
                    return;
                }
#ifdef _WIN32
                const uint32_t processId = GetCurrentProcessId();
#else
                const uint32_t processId = 0;
#endif
                m_Output << "{\"event\":\"begin\",\"processId\":" << processId
                    << ",\"chunkSize\":128,\"metric\":\"successful-vulkan-present-queue-interval\"}\n";
                m_Output.flush();
            }
            catch (...)
            {
                std::fputs("[ERROR] [PresentTiming] Invalid interval output path.\n", stderr);
            }
        }

        ~VansPresentIntervalCapture()
        {
            FlushPending();
        }

        void FlushPending()
        {
            if (m_Count && m_Output.is_open() && m_Output.good())
                Flush();
        }

        void Record()
        {
            if (!m_Output.is_open() || !m_Output.good()) return;
            const int64_t now = NowNs();
            if (m_LastNs == 0)
            {
                m_LastNs = m_ChunkStartNs = now;
                return;
            }
            m_Intervals[m_Count++] = now - m_LastNs;
            m_LastNs = now;
            if (m_Count != m_Intervals.size()) return;
            Flush();
        }

    private:
        void Flush()
        {
            m_Output << "{\"event\":\"intervals\",\"chunk\":" << m_Chunk++
                << ",\"startNs\":" << m_ChunkStartNs << ",\"endNs\":" << m_LastNs
                << ",\"intervalsNs\":[";
            for (size_t index = 0; index < m_Count; ++index)
            {
                if (index != 0) m_Output << ',';
                m_Output << m_Intervals[index];
            }
            m_Output << "]}\n";
            m_Output.flush();
            if (!m_Output.good())
                std::fputs("[ERROR] [PresentTiming] Interval output write failed.\n", stderr);
            m_Count = 0;
            m_ChunkStartNs = m_LastNs;
        }

    private:
        std::ofstream m_Output;
        std::array<int64_t, 128> m_Intervals{};
        size_t m_Count = 0;
        uint64_t m_Chunk = 0;
        int64_t m_LastNs = 0, m_ChunkStartNs = 0;
    };

    VansPresentIntervalCapture& PresentIntervalCapture()
    {
        static VansPresentIntervalCapture intervals;
        return intervals;
    }

    double NsToUs(int64_t nanoseconds)
    {
        return static_cast<double>(nanoseconds) * 1.0e-3;
    }

}

Vans::VansCpuProfiler& Vans::VansCpuProfiler::Get()
{
    static VansCpuProfiler profiler;
    return profiler;
}

Vans::VansCpuProfiler::ThreadContext& Vans::VansCpuProfiler::GetThreadContext()
{
    thread_local ThreadContext context;
    return context;
}

uint64_t Vans::VansCpuProfiler::GetCurrentThreadIdValue()
{
#ifdef _WIN32
    // Native IDs allow exported tracks to be joined with ETW scheduling data.
    return static_cast<uint64_t>(GetCurrentThreadId());
#else
    return static_cast<uint64_t>(
        std::hash<std::thread::id>{}(std::this_thread::get_id()));
#endif
}

uint64_t Vans::VansCpuProfiler::AllocateIdentity()
{
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

int64_t Vans::VansCpuProfiler::NowNs() { return ::NowNs(); }

std::shared_ptr<Vans::VansCpuProfiler::ThreadBuffer> Vans::VansCpuProfiler::GetThreadBuffer()
{
    auto& context = GetThreadContext();
    if (context.ownerId == m_OwnerId && context.buffer) return context.buffer;
    std::lock_guard<std::mutex> lock(m_TrackMutex);
    // 已退出的线程按实例身份退役；Windows TID 重用不能覆盖历史轨道。
    m_Threads.erase(std::remove_if(m_Threads.begin(), m_Threads.end(), [](const auto& thread)
    {
        std::lock_guard<std::mutex> guard(thread->mutex);
        return thread->exited.load(std::memory_order_acquire) && thread->events.empty() && thread->depth == 0 && thread->lost.count == 0;
    }), m_Threads.end());
    if (m_Threads.size() >= MAX_CPU_THREADS) return {};
    if (context.buffer) context.buffer->exited.store(true, std::memory_order_release);
    auto thread = std::make_shared<ThreadBuffer>();
    thread->track.trackId = m_NextTrackId++;
    thread->track.threadId = GetCurrentThreadIdValue();
    thread->track.color = 0xff62c96bu;
    ProfilerDetail::CopyText(thread->track.name, sizeof(thread->track.name), "Thread");
    m_Threads.push_back(thread);
    context.buffer = thread;
    context.ownerId = m_OwnerId;
    return thread;
}

Vans::VansCpuProfiler::FrameBuffer* Vans::VansCpuProfiler::FindFrame(uint64_t frameIndex)
{
    if (frameIndex == INVALID_FRAME_INDEX) return nullptr;
    for (auto& frame : m_FrameBuffers) if (frame.frameIndex == frameIndex) return &frame;
    return nullptr;
}

void Vans::VansCpuProfiler::SetRecording(bool enabled)
{
    if (m_Recording.load(std::memory_order_acquire) == enabled) return;
    if (enabled)
    {
        m_CaptureId.fetch_add(1, std::memory_order_acq_rel);
        std::lock_guard<std::mutex> lock(m_FrameMutex);
        m_LastFrameStartNs = m_LastPresentNs = 0; m_LastPresentFrame = INVALID_FRAME_INDEX;
        m_Recording.store(true, std::memory_order_release);
        return;
    }
    m_Recording.store(false, std::memory_order_release);
    const auto now = NowNs();
    m_ActiveFrame.store(INVALID_FRAME_INDEX, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_TrackMutex);
    for (const auto& thread : m_Threads)
    {
        std::lock_guard<std::mutex> guard(thread->mutex);
        for (uint32_t index = 0; index < thread->depth; ++index)
        {
            auto& event = thread->stack[index];
            if ((event.flags & ProfileEventFlagTruncated) != 0) continue;
            event.endUs = NsToUs(now);
            event.flags = (event.flags & ~ProfileEventFlagOpen) | ProfileEventFlagTruncated;
            AppendEvent(*thread, event);
        }
    }
}

bool Vans::VansCpuProfiler::BeginFrame(uint64_t frameIndex, int64_t frameStartNs)
{
    SetRecording(true);
    BindTraceContext(frameIndex, 0);
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    FrameBuffer* selected = nullptr;
    for (auto& frame : m_FrameBuffers)
        if (frame.frameIndex == INVALID_FRAME_INDEX) { selected = &frame; break; }
    if (!selected)
    {
        selected = &*std::min_element(m_FrameBuffers.begin(), m_FrameBuffers.end(),
            [](const auto& a, const auto& b) { return a.frameIndex < b.frameIndex; });
        if (m_Gaps.size() < 256) m_Gaps.push_back({VansProfileGapReason::CpuFrames,
            selected->info.frameStartNs, frameStartNs, selected->frameIndex, selected->frameIndex, 1});
    }
    *selected = FrameBuffer{};
    selected->frameIndex = selected->info.frameIndex = frameIndex;
    selected->info.captureId = m_CaptureId.load(std::memory_order_acquire);
    selected->info.frameStartNs = frameStartNs;
    selected->info.mainIntervalUs = m_LastFrameStartNs != 0 ? NsToUs(frameStartNs - m_LastFrameStartNs) : 0;
    m_LastFrameStartNs = frameStartNs;
    for (auto& frame : m_FrameBuffers)
        if (frame.frameIndex != INVALID_FRAME_INDEX && frame.frameIndex + 1 == frameIndex
            && frame.info.captureId == selected->info.captureId) frame.info.nextFrameStartNs = frameStartNs;
    m_ActiveFrame.store(frameIndex, std::memory_order_release);
    return true;
}

void Vans::VansCpuProfiler::EndFrame(uint64_t frameIndex, int64_t frameEndNs)
{
    if (GetBoundFrameIndex() == frameIndex && GetFlowId() == 0) BindTraceContext(INVALID_FRAME_INDEX, 0);
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex))
    {
        frame->info.frameEndNs = frameEndNs;
        frame->info.mainWorkUs = NsToUs(std::max<int64_t>(0, frameEndNs - frame->info.frameStartNs));
        frame->closed = true;
    }
    uint64_t expected = frameIndex;
    m_ActiveFrame.compare_exchange_strong(expected, INVALID_FRAME_INDEX, std::memory_order_acq_rel);
}

void Vans::VansCpuProfiler::MarkFrameHasRender(uint64_t frameIndex)
{
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex))
    {
        frame->renderPending = true;
        frame->info.gpuStatus = VansProfileGpuStatus::Pending;
    }
}

uint64_t Vans::VansCpuProfiler::GetFrameCaptureId(uint64_t frameIndex)
{
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    const auto* frame = FindFrame(frameIndex); return frame ? frame->info.captureId : 0;
}

void Vans::VansCpuProfiler::RecordInputBackendSerial(uint64_t frameIndex, uint64_t serial)
{
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex))
    {
        auto& info = frame->info;
        if (info.inputBackendAvailable && info.inputBackendSerial != serial)
            info.inputBackendConflict = true;
        else
        {
            info.inputBackendSerial = serial;
            info.inputBackendAvailable = true;
        }
    }
}

void Vans::VansCpuProfiler::BindCurrentThreadToFrame(uint64_t frameIndex)
{
    BindTraceContext(frameIndex, 0);
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex)) frame->info.renderStartNs = NowNs();
}

uint64_t Vans::VansCpuProfiler::GetBoundFrameIndex() const
{
    const auto& context = GetThreadContext();
    return context.bindingOwnerId == m_OwnerId ? context.boundFrame : INVALID_FRAME_INDEX;
}
uint64_t Vans::VansCpuProfiler::GetFlowId() const
{
    const auto& context = GetThreadContext();
    return context.bindingOwnerId == m_OwnerId ? context.flowId : 0;
}
uint64_t Vans::VansCpuProfiler::GetGroupFlowId() const
{
    const auto& context = GetThreadContext();
    return context.bindingOwnerId == m_OwnerId ? context.groupFlowId : 0;
}
void Vans::VansCpuProfiler::BindTraceContext(uint64_t frameIndex, uint64_t flowId, uint64_t groupFlowId)
{
    // 上下文属于 TLS，不依赖事件缓冲注册成功；轨道溢出也能报告真实的逻辑归属。
    auto& context = GetThreadContext();
    context.bindingOwnerId = m_OwnerId; context.boundFrame = frameIndex;
    context.flowId = flowId; context.groupFlowId = groupFlowId;
}

void Vans::VansCpuProfiler::RecordPresentQueued()
{
    const uint64_t frameIndex = GetBoundFrameIndex();
    if (frameIndex == INVALID_FRAME_INDEX) return;
    const auto now = NowNs();
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex); frame && frame->renderPending)
    {
        frame->info.presentQueuedNs = now;
        ++frame->info.presentCount;
        frame->info.presentIntervalUs = m_LastPresentFrame != INVALID_FRAME_INDEX && frameIndex == m_LastPresentFrame + 1
            && frame->info.presentCount == 1 && m_LastPresentCount == 1 && frame->info.captureId == m_LastPresentCapture ? NsToUs(now - m_LastPresentNs) : 0;
        m_LastPresentCount = frame->info.presentCount;
        m_LastPresentCapture = frame->info.captureId;
        m_LastPresentFrame = frameIndex;
        m_LastPresentNs = now;
    }
}

void Vans::VansCpuProfiler::EndRenderFrame(uint64_t frameIndex)
{
    const auto now = NowNs();
    BindTraceContext(INVALID_FRAME_INDEX, 0);
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    if (auto* frame = FindFrame(frameIndex))
    {
        frame->info.renderEndNs = now;
        frame->renderPending = false;
    }
}

bool Vans::VansCpuProfiler::PeekReadyFrame(uint64_t& frameIndex) const
{
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    frameIndex = INVALID_FRAME_INDEX;
    for (const auto& frame : m_FrameBuffers)
        if (frame.closed && !frame.renderPending) frameIndex = std::min(frameIndex, frame.frameIndex);
    return frameIndex != INVALID_FRAME_INDEX;
}

bool Vans::VansCpuProfiler::CollectReadyFrame(uint64_t frameIndex, VansProfileFrameInfo& output)
{
    std::lock_guard<std::mutex> lock(m_FrameMutex);
    auto* frame = FindFrame(frameIndex);
    if (!frame || !frame->closed || frame->renderPending) return false;
    output = frame->info;
    *frame = FrameBuffer{};
    return true;
}

uint32_t Vans::VansCpuProfiler::RegisterCurrentThread(const char* name, uint32_t color)
{
    auto thread = GetThreadBuffer();
    if (!thread) return 0;
    std::lock_guard<std::mutex> lock(thread->mutex);
    char label[sizeof(ProfileTrack::name)]{};
    ProfilerDetail::CopyText(label, sizeof(label), name);
    if (std::strcmp(label, thread->track.name) != 0) PublishNativeThreadName(label);
    ProfilerDetail::CopyText(thread->track.name, sizeof(thread->track.name), label);
    thread->track.color = color;
    return thread->track.trackId;
}

bool Vans::VansCpuProfiler::Push(const char* name, ProfileCategory category, uint16_t flags)
{
    if (!m_Recording.load(std::memory_order_acquire)) return false;
    auto thread = GetThreadBuffer();
    if (!thread)
    {
        const auto now = NowNs();
        std::lock_guard<std::mutex> lock(m_FrameMutex);
        const auto frame = GetBoundFrameIndex();
        if (m_Gaps.size() < 256) m_Gaps.push_back({VansProfileGapReason::Threads, now, now, frame, frame, 1});
        return false;
    }
    const auto captureAtStart = m_CaptureId.load(std::memory_order_acquire);
    const auto frameAtStart = GetBoundFrameIndex(), flowAtStart = GetFlowId(), groupAtStart = GetGroupFlowId();
    const auto now = NowNs();
    std::lock_guard<std::mutex> lock(thread->mutex);
    if (!m_Recording.load(std::memory_order_acquire) || m_CaptureId.load(std::memory_order_acquire) != captureAtStart) return false;
    if (thread->depth >= MAX_DEPTH)
    {
        ++thread->lost.count; thread->lost.startNs = thread->lost.startNs ? thread->lost.startNs : now;
        thread->lost.endNs = now;
        return false;
    }
    ProfileEvent event;
    event.eventId = AllocateIdentity();
    event.captureId = captureAtStart;
    event.logicalFrameIndex = frameAtStart;
    event.flowId = flowAtStart;
    event.groupFlowId = groupAtStart;
    if (thread->depth > 0)
    {
        const auto& parent = thread->stack[thread->depth - 1];
        if (parent.captureId == event.captureId && !(parent.flags & ProfileEventFlagTruncated))
        {
            event.parentEventId = parent.eventId;
            event.depth = parent.depth + 1;
            // 默认子 scope 继承父归属；显式任务/依赖 flow 可切换到提交上下文。
            if (event.flowId == parent.flowId) event.logicalFrameIndex = parent.logicalFrameIndex;
        }
    }
    event.trackId = thread->track.trackId;
    event.startUs = event.endUs = NsToUs(now);
    event.category = category;
    event.flags = flags;
    ProfilerDetail::CopyText(event.name, sizeof(event.name), name);
    thread->stack[thread->depth++] = event;
    return true;
}

void Vans::VansCpuProfiler::AppendEvent(ThreadBuffer& thread, const ProfileEvent& event)
{
    const auto noteLost = [&]
    {
        auto& gap = thread.lost;
        gap.reason = VansProfileGapReason::CpuEvents;
        if (gap.count == 0) { gap.startNs = static_cast<int64_t>(event.startUs * 1000); gap.firstFrame = event.logicalFrameIndex; }
        gap.endNs = static_cast<int64_t>(event.endUs * 1000); gap.lastFrame = event.logicalFrameIndex; ++gap.count;
    };
    const auto previous = m_PendingEvents.fetch_add(1, std::memory_order_relaxed);
    if (previous >= PENDING_EVENT_LIMIT || thread.events.size() >= ProfileFrame::MAX_EVENTS)
    {
        m_PendingEvents.fetch_sub(1, std::memory_order_relaxed); noteLost(); return;
    }
    try { thread.events.push_back(event); }
    catch (...) { m_PendingEvents.fetch_sub(1, std::memory_order_relaxed); noteLost(); }
}

void Vans::VansCpuProfiler::Pop()
{
    const auto& context = GetThreadContext();
    if (context.ownerId != m_OwnerId || !context.buffer) return;
    auto& thread = *context.buffer;
    const auto now = NowNs();
    std::lock_guard<std::mutex> lock(thread.mutex);
    if (thread.depth == 0) return;
    auto event = thread.stack[--thread.depth];
    if (event.flags & ProfileEventFlagTruncated) return;
    event.endUs = NsToUs(now);
    AppendEvent(thread, event);
}

void Vans::VansCpuProfiler::RecordFlow(const char* name, uint64_t flowId, uint64_t groupFlowId)
{
    if (!m_Recording.load(std::memory_order_acquire)) return;
    const auto previous = GetFlowId(), previousGroup = GetGroupFlowId(), previousFrame = GetBoundFrameIndex();
    const auto frame = previousFrame;
    BindTraceContext(frame, flowId, groupFlowId);
    if (Push(name, ProfileCategory::JobSystem, ProfileEventFlagFlow)) Pop();
    BindTraceContext(previousFrame, previous, previousGroup);
}

void Vans::VansCpuProfiler::DrainTrace(std::vector<ProfileEvent>& events,
    std::vector<ProfileTrack>& tracks, std::vector<VansProfileGap>& gaps)
{
    events.clear(); tracks.clear(); gaps.clear();
    std::lock_guard<std::mutex> lock(m_TrackMutex);
    for (const auto& thread : m_Threads)
    {
        std::lock_guard<std::mutex> guard(thread->mutex);
        // 持锁后取该线程的开放区间端点；等待锁期间可能刚创建了新 scope。
        const auto now = NowNs();
        tracks.push_back(thread->track);
        m_PendingEvents.fetch_sub(thread->events.size(), std::memory_order_relaxed);
        events.insert(events.end(), thread->events.begin(), thread->events.end());
        thread->events.clear();
        if (thread->lost.count) { gaps.push_back(thread->lost); thread->lost = VansProfileGap{}; }
        for (uint32_t index = 0; index < thread->depth; ++index)
        {
            auto event = thread->stack[index];
            if (event.flags & ProfileEventFlagTruncated) continue;
            event.endUs = NsToUs(now);
            event.flags |= ProfileEventFlagOpen;
            events.push_back(event);
        }
    }
    {
        std::lock_guard<std::mutex> guard(m_FrameMutex);
        gaps.insert(gaps.end(), m_Gaps.begin(), m_Gaps.end()); m_Gaps.clear();
    }
}

Vans::VansProfileTaskContext Vans::CaptureProfileTask(uint64_t groupFlowId)
{
    if (!VansProfiler::Get().IsCaptureEnabled()) return {};
    auto& cpu = VansCpuProfiler::Get();
    VansProfileTaskContext context;
    context.frameIndex = cpu.GetBoundFrameIndex();
    context.flowId = VansCpuProfiler::AllocateIdentity();
    context.groupFlowId = groupFlowId;
    cpu.RecordFlow("JobSystem::Submit", context.flowId, context.groupFlowId);
    return context;
}
Vans::VansProfileTaskScope::VansProfileTaskScope(const VansProfileTaskContext& context, const char* name, bool wait)
{
    if ((!context.flowId && !wait) || !VansProfiler::Get().IsCaptureEnabled()) return;
    auto& cpu = VansCpuProfiler::Get();
    m_PreviousFrame = cpu.GetBoundFrameIndex(); m_PreviousFlow = cpu.GetFlowId(); m_PreviousGroupFlow = cpu.GetGroupFlowId();
    cpu.BindTraceContext(context.frameIndex, context.flowId, context.groupFlowId);
    m_Bound = true;
    m_Active = cpu.Push(name, wait ? ProfileCategory::Wait : ProfileCategory::JobSystem,
        ProfileEventFlagFlow | (wait ? ProfileEventFlagWait : 0));
}
Vans::VansProfileTaskScope::~VansProfileTaskScope()
{
    auto& cpu = VansCpuProfiler::Get();
    if (m_Active) cpu.Pop();
    if (m_Bound) cpu.BindTraceContext(m_PreviousFrame, m_PreviousFlow, m_PreviousGroupFlow);
}

Vans::VansCpuScopeTimer::VansCpuScopeTimer(
    const char* name,
    ProfileCategory category,
    uint16_t flags)
{
    m_Active = VansCpuProfiler::Get().Push(name, category, flags);
}

Vans::VansCpuScopeTimer::~VansCpuScopeTimer()
{
    if (m_Active)
        VansCpuProfiler::Get().Pop();
}

Vans::VansProfiler& Vans::VansProfiler::Get()
{
    static VansProfiler profiler;
    return profiler;
}

size_t Vans::VansProfileTrace::GetStorageBytes() const
{
    return sessionId.capacity() + events.size() * (sizeof(ProfileEvent) + 256u) + frames.size() * (sizeof(VansProfileFrameInfo) + 32u)
        + tracks.capacity() * sizeof(ProfileTrack) + gaps.size() * (sizeof(VansProfileGap) + 32u);
}

const Vans::ProfileTrack* Vans::FindProfileTrack(const ProfileFrame& frame, uint32_t trackId)
{
    for (uint32_t index = 0; index < frame.trackCount; ++index)
        if (frame.tracks[index].trackId == trackId) return &frame.tracks[index];
    return nullptr;
}

std::vector<Vans::VansProfileEventStatistics> Vans::ComputeProfileStatistics(
    const ProfileEvent* events, size_t count, double beginUs, double endUs)
{
    std::vector<VansProfileEventStatistics> result(count);
    size_t lookupSize = 1;
    while (lookupSize < count * 2) lookupSize *= 2;
    std::vector<size_t> lookup(lookupSize, count);
    const auto slotFor = [&](uint64_t id)
    {
        const auto mask = lookupSize - 1;
        size_t slot = static_cast<size_t>(id ^ (id >> 32)) & mask;
        while (lookup[slot] != count && events[lookup[slot]].eventId != id) slot = (slot + 1) & mask;
        return slot;
    };
    std::vector<std::tuple<size_t, double, double>> children;
    children.reserve(count);
    for (size_t index = 0; index < count; ++index)
    {
        const auto& event = events[index];
        const double duration = std::max(0.0, std::min(event.endUs, endUs) - std::max(event.startUs, beginUs));
        const bool intersects = duration > 0 || (event.startUs == event.endUs && event.startUs >= beginUs && event.startUs < endUs);
        result[index] = {duration, duration, intersects ? 1u : 0u};
        if (event.eventId)
        {
            auto& entry = lookup[slotFor(event.eventId)];
            if (entry == count) entry = index;
        }
    }
    for (size_t index = 0; index < count; ++index)
    {
        const auto& child = events[index];
        if (!child.parentEventId) continue;
        const auto parentIndex = lookup[slotFor(child.parentEventId)];
        if (parentIndex == count || parentIndex == index) continue;
        const auto& parent = events[parentIndex];
        if (child.trackId != parent.trackId || child.clockDomain != parent.clockDomain || child.clockId != parent.clockId) continue;
        const double begin = std::max({parent.startUs, child.startUs, beginUs});
        const double end = std::min({parent.endUs, child.endUs, endUs});
        if (end > begin) children.emplace_back(parentIndex, begin, end);
    }
    std::sort(children.begin(), children.end());
    size_t lastParent = count;
    double lastEnd = -std::numeric_limits<double>::infinity();
    for (const auto& [parent, begin, end] : children)
    {
        if (lastParent != parent)
        {
            lastParent = parent;
            lastEnd = begin;
        }
        auto& self = result[parent].selfUs;
        self = std::max(0.0, self - std::max(0.0, end - std::max(lastEnd, begin)));
        lastEnd = std::max(lastEnd, end);
    }
    return result;
}

Vans::VansProfileEventProjection Vans::ProjectProfileEvent(double beginUs, double endUs,
    double viewBeginUs, double viewEndUs, double width)
{
    if (!std::isfinite(beginUs) || !std::isfinite(endUs) || endUs < beginUs ||
        !std::isfinite(viewBeginUs) || !std::isfinite(viewEndUs) || viewEndUs <= viewBeginUs || !std::isfinite(width) || width <= 0 ||
        endUs < viewBeginUs || beginUs > viewEndUs) return {};
    const double scale = width / (viewEndUs - viewBeginUs);
    return {std::max(0.0, (beginUs - viewBeginUs) * scale),
        std::min(width, (endUs - viewBeginUs) * scale), true};
}

void Vans::VansProfiler::BeginFrame()
{
    if (!IsCaptureEnabled())
    {
        if (!IsPaused() && m_HasPendingData.load(std::memory_order_acquire)
            && m_HasPendingData.exchange(false, std::memory_order_acq_rel)) ProcessCompletedFrames();
        return;
    }
    // 先取边界，收集/绘图开销也属于实际 Main 工作窗口。
    const auto now = NowNs();
    ProcessCompletedFrames();
    m_ActiveFrameIndex.store(INVALID_FRAME_INDEX, std::memory_order_release);
    if (!IsCaptureEnabled()) return;
    RegisterCurrentThread("Main Thread", 0xff62c96bu);
    const uint64_t frameIndex = m_NextFrameIndex++;
    if (m_Trace.sessionId.empty())
    {
        const auto wallNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
#ifdef _WIN32
        const auto process = GetCurrentProcessId();
#else
        const auto process = 0;
#endif
        // 会话内事件用递增身份；跨运行以 UTC 起点、PID 和单调起点组成不透明会话身份。
        m_Trace.sessionId = std::to_string(wallNs) + ":" + std::to_string(process) + ":" + std::to_string(now);
    }
    if (frameIndex != 0)
    {
        const auto previous = std::lower_bound(m_Trace.frames.begin(), m_Trace.frames.end(), frameIndex - 1,
            [](const auto& item, uint64_t index) { return item.frameIndex < index; });
        if (previous != m_Trace.frames.end() && previous->frameIndex == frameIndex - 1 && previous->frameEndNs &&
            previous->captureId == VansCpuProfiler::Get().GetCaptureId()) previous->nextFrameStartNs = now;
    }
    if (VansCpuProfiler::Get().BeginFrame(frameIndex, now))
        m_ActiveFrameIndex.store(frameIndex, std::memory_order_release);
}

void Vans::VansProfiler::EndFrame()
{
    const auto frame = m_ActiveFrameIndex.exchange(INVALID_FRAME_INDEX, std::memory_order_acq_rel);
    if (frame != INVALID_FRAME_INDEX)
    {
        VansCpuProfiler::Get().EndFrame(frame, NowNs());
        m_HasPendingData.store(true, std::memory_order_release);
    }
}
void Vans::VansProfiler::MarkCurrentFrameHasRender()
{
    const auto frame = GetActiveFrameIndex();
    if (frame != INVALID_FRAME_INDEX) VansCpuProfiler::Get().MarkFrameHasRender(frame);
}
uint64_t Vans::VansProfiler::GetActiveFrameIndex() const { return m_ActiveFrameIndex.load(std::memory_order_acquire); }
void Vans::VansProfiler::BeginRenderFrame(uint64_t frameIndex)
{
    if (frameIndex == INVALID_FRAME_INDEX) return;
    VansCpuProfiler::Get().BindCurrentThreadToFrame(frameIndex);
    VansGpuProfiler::Get().BeginFrame(frameIndex);
}
void Vans::VansProfiler::EndRenderFrame(uint64_t frameIndex, bool submitted)
{
    if (frameIndex == INVALID_FRAME_INDEX) { VansGpuProfiler::Get().EndFrame(submitted); return; }
    VansGpuProfiler::Get().EndFrame(submitted);
    VansCpuProfiler::Get().EndRenderFrame(frameIndex);
    m_HasPendingData.store(true, std::memory_order_release);
}
void Vans::VansProfiler::RecordPresentQueued()
{
    PresentIntervalCapture().Record();
    VansCpuProfiler::Get().RecordPresentQueued();
}

void Vans::VansProfiler::FlushPresentIntervals()
{
    PresentIntervalCapture().FlushPending();
}

void Vans::VansProfiler::ConfigureInputWindow(const VansProfileInputWindow& options)
{
    m_InputWindow = options;
    m_InputWindowEnabled.store(options.enabled, std::memory_order_release);
}

void Vans::VansProfiler::RecordSubmittedInput(const VansProfileSubmittedInput& input)
{
    if (!m_InputWindowEnabled.load(std::memory_order_acquire)) return;
    m_StableCapture.RecordSubmittedInput(input); // 主线程采集 owner。
}

void Vans::VansProfiler::RecordInputBackendSerial(uint64_t serial)
{
    if (!m_InputWindowEnabled.load(std::memory_order_acquire)) return;
    auto& cpu = VansCpuProfiler::Get();
    cpu.RecordInputBackendSerial(cpu.GetBoundFrameIndex(), serial);
}

void Vans::VansProfiler::SubmitGpuFrame(const VansGpuResolvedFrame& frame)
{
    if (frame.frameIndex == INVALID_FRAME_INDEX) return;
    std::lock_guard<std::mutex> lock(m_GpuResultMutex);
    if (m_GpuResultCount == GPU_RESULT_QUEUE_COUNT)
    {
        const auto& lost = m_GpuResultQueue[m_GpuResultHead];
        const auto now = NowNs();
        if (m_GpuResultGaps.size() == 256) m_GpuResultGaps.pop_front();
        m_GpuResultGaps.push_back({VansProfileGapReason::GpuResults, now, now, lost.frameIndex, lost.frameIndex, 1});
        m_GpuResultHead = (m_GpuResultHead + 1) % GPU_RESULT_QUEUE_COUNT;
        --m_GpuResultCount;
    }
    m_GpuResultQueue[(m_GpuResultHead + m_GpuResultCount) % GPU_RESULT_QUEUE_COUNT] = frame;
    ++m_GpuResultCount;
    m_HasPendingData.store(true, std::memory_order_release);
}

bool Vans::VansProfiler::TryPopGpuFrame(VansGpuResolvedFrame& frame)
{
    std::lock_guard<std::mutex> lock(m_GpuResultMutex);
    if (!m_GpuResultCount) return false;
    frame = m_GpuResultQueue[m_GpuResultHead];
    m_GpuResultHead = (m_GpuResultHead + 1) % GPU_RESULT_QUEUE_COUNT;
    --m_GpuResultCount;
    return true;
}

void Vans::VansProfiler::IngestEvent(const ProfileEvent& event)
{
    const auto found = m_OpenEvents.find(event.eventId);
    if (found == m_OpenEvents.end())
    {
        AppendHistoryEvent(event);
        return;
    }
    *found->second.event = event;
    if (event.flags & ProfileEventFlagOpen) return;
    auto& block = m_EventBlocks[found->second.block - m_FirstEvent / EventBlock::SIZE];
    --block.openCount;
    block.IncludeClosed(event);
    m_OpenEvents.erase(found);
}

void Vans::VansProfiler::EventBlock::IncludeClosed(const ProfileEvent& event)
{
    if (event.logicalFrameIndex != INVALID_FRAME_INDEX)
    {
        firstFrame = std::min(firstFrame, event.logicalFrameIndex);
        lastFrame = std::max(lastFrame, event.logicalFrameIndex);
    }
    if (event.clockDomain != VansProfileClockDomain::Host) return;
    firstHostUs = std::min(firstHostUs, event.startUs);
    lastHostUs = std::max(lastHostUs, event.endUs);
}

bool Vans::VansProfiler::EventBlock::MayContainFrame(uint64_t frameIndex) const
{
    return openCount != 0 || (firstFrame <= frameIndex && frameIndex <= lastFrame);
}

bool Vans::VansProfiler::EventBlock::MayIntersectHost(double beginUs, double endUs) const
{
    return openCount != 0 || (firstHostUs <= endUs && lastHostUs >= beginUs);
}

void Vans::VansProfiler::AppendHistoryEvent(const ProfileEvent& event)
{
    const auto ordinal = m_FirstEvent + m_Trace.events.size();
    if (m_EventBlocks.empty() || ordinal % EventBlock::SIZE == 0) m_EventBlocks.emplace_back();
    m_Trace.events.push_back(event);
    auto& block = m_EventBlocks.back();
    if (event.flags & ProfileEventFlagOpen)
    {
        ++block.openCount;
        m_OpenEvents.emplace(event.eventId, OpenTraceEvent{&m_Trace.events.back(), ordinal / EventBlock::SIZE});
    }
    else block.IncludeClosed(event);
}

void Vans::VansProfiler::PopHistoryEvent()
{
    const auto& event = m_Trace.events.front();
    if (event.flags & ProfileEventFlagOpen)
    {
        --m_EventBlocks.front().openCount;
        m_OpenEvents.erase(event.eventId);
    }
    m_Trace.events.pop_front();
    ++m_FirstEvent;
    if (m_Trace.events.empty() || m_FirstEvent % EventBlock::SIZE == 0) m_EventBlocks.pop_front();
}

template<class SelectBlock, class VisitEvent>
void Vans::VansProfiler::VisitHistory(SelectBlock selectBlock, VisitEvent visitEvent) const
{
    // Bounds are conservative for the partially evicted first block. Open
    // scopes can extend after ingestion, so their blocks always participate.
    size_t offset = 0;
    size_t available = EventBlock::SIZE - m_FirstEvent % EventBlock::SIZE;
    for (const auto& block : m_EventBlocks)
    {
        const size_t count = std::min(available, m_Trace.events.size() - offset);
        if (selectBlock(block))
        {
            auto event = m_Trace.events.begin() + offset;
            for (size_t index = 0; index < count; ++index, ++event) visitEvent(*event);
        }
        offset += count;
        available = EventBlock::SIZE;
    }
}

void Vans::VansProfiler::AddGap(const VansProfileGap& gap)
{
    if (!gap.count) return;
    if (!m_Trace.gaps.empty())
    {
        auto& last = m_Trace.gaps.back();
        if (last.reason == gap.reason && gap.startNs <= last.endNs && gap.firstFrame <= last.lastFrame + 1)
        {
            last.endNs = std::max(last.endNs, gap.endNs); last.lastFrame = std::max(last.lastFrame, gap.lastFrame);
            last.count += gap.count; return;
        }
    }
    if (m_Trace.gaps.size() == 256)
    {
        ++m_Trace.evictedGapRanges;
        m_Trace.lossMetadataBeforeNs = std::max(m_Trace.lossMetadataBeforeNs, m_Trace.gaps.front().endNs);
        m_Trace.gaps.pop_front();
    }
    m_Trace.gaps.push_back(gap);
}

void Vans::VansProfiler::TrimHistory()
{
    while (m_Trace.frames.size() > VansProfileTrace::FRAME_LIMIT) m_Trace.frames.pop_front();
    VansProfileGap evicted{VansProfileGapReason::HistoryEvicted};
    while (m_Trace.events.size() > VansProfileTrace::EVENT_LIMIT || m_Trace.GetStorageBytes() + sizeof(VansProfileGap) + 32u > VansProfileTrace::BYTE_LIMIT)
    {
        if (m_Trace.events.empty()) break;
        if (m_Trace.events.front().flags & ProfileEventFlagOpen)
        {
            const auto open = m_Trace.events.front();
            PopHistoryEvent();
            AppendHistoryEvent(open);
            continue;
        }
        const auto& event = m_Trace.events.front();
        if (!evicted.count) { evicted.startNs = static_cast<int64_t>(event.startUs * 1000); evicted.firstFrame = event.logicalFrameIndex; }
        if (event.clockDomain == VansProfileClockDomain::Host)
        {
            evicted.endNs = std::max(evicted.endNs, static_cast<int64_t>(event.endUs * 1000));
            m_Trace.retainedStartNs = std::max(m_Trace.retainedStartNs, evicted.endNs);
        }
        evicted.lastFrame = event.logicalFrameIndex; ++evicted.count; ++m_Trace.evictedEvents;
        PopHistoryEvent();
    }
    AddGap(evicted);
    // 轨道元数据也有界；只保留仍有事件的实例，活跃线程下次 Drain 会重新发布标签。
    if (m_Trace.tracks.size() > 512)
    {
        std::unordered_map<uint32_t, bool> used;
        for (const auto& event : m_Trace.events) used[event.trackId] = true;
        m_Trace.tracks.erase(std::remove_if(m_Trace.tracks.begin(), m_Trace.tracks.end(),
            [&](const auto& track) { return !used.count(track.trackId); }), m_Trace.tracks.end());
    }
}

void Vans::VansProfiler::BuildTrackEventRanges(ProfileFrame& frame)
{
    std::sort(frame.events.begin(), frame.events.begin() + frame.eventCount, [](const auto& a, const auto& b)
    {
        if (a.trackId != b.trackId) return a.trackId < b.trackId;
        if (a.startUs != b.startUs) return a.startUs < b.startUs;
        return a.depth < b.depth;
    });
    const auto eventsEnd = frame.events.begin() + frame.eventCount;
    for (uint32_t index = 0; index < frame.trackCount; ++index)
    {
        auto& track = frame.tracks[index];
        const auto first = std::lower_bound(frame.events.begin(), eventsEnd, track.trackId,
            [](const auto& event, uint32_t id) { return event.trackId < id; });
        const auto last = std::upper_bound(first, eventsEnd, track.trackId,
            [](uint32_t id, const auto& event) { return id < event.trackId; });
        track.eventCount = static_cast<uint32_t>(last - first);
        track.firstEventIndex = track.eventCount ? static_cast<uint32_t>(first - frame.events.begin()) : 0;
    }
}

void Vans::VansProfiler::BuildFrameSnapshot(uint64_t frameIndex, ProfileFrame& output) const
{
    static_cast<VansProfileFrameInfo&>(output) = VansProfileFrameInfo{};
    output.eventCount = output.trackCount = 0;
    const auto frame = std::lower_bound(m_Trace.frames.begin(), m_Trace.frames.end(), frameIndex,
        [](const auto& item, uint64_t index) { return item.frameIndex < index; });
    if (frame == m_Trace.frames.end() || frame->frameIndex != frameIndex) return;
    static_cast<VansProfileFrameInfo&>(output) = *frame;
    output.overflow = output.overflow || output.frameStartNs < std::max(m_Trace.retainedStartNs, m_Trace.lossMetadataBeforeNs);
    VisitHistory([&](const auto& block) { return block.MayContainFrame(frameIndex); }, [&](const auto& event)
    {
        if (event.logicalFrameIndex != frameIndex) return;
        if (output.eventCount == ProfileFrame::MAX_EVENTS)
        { output.overflow = true; ++output.droppedCpuEvents; return; }
        output.events[output.eventCount++] = event;
        if (!FindProfileTrack(output, event.trackId))
        {
            const auto track = std::find_if(m_Trace.tracks.begin(), m_Trace.tracks.end(),
                [&](const auto& item) { return item.trackId == event.trackId; });
            if (track != m_Trace.tracks.end() && output.trackCount < ProfileFrame::MAX_TRACKS)
                output.tracks[output.trackCount++] = *track;
            else output.overflow = true;
        }
        if (event.clockDomain == VansProfileClockDomain::Host)
            output.timelineDurationUs = std::max(output.timelineDurationUs, event.endUs - NsToUs(output.frameStartNs));
    });
    for (const auto& gap : m_Trace.gaps)
        if (gap.reason != VansProfileGapReason::HistoryEvicted && gap.reason != VansProfileGapReason::CaptureStopped && gap.firstFrame <= frameIndex && gap.lastFrame >= frameIndex)
        { output.overflow = true; if (gap.reason == VansProfileGapReason::CpuEvents) output.droppedCpuEvents += static_cast<uint32_t>(gap.count); }
    BuildTrackEventRanges(output);
}

void Vans::VansProfiler::BuildWindowSnapshot(double beginUs, double endUs, ProfileFrame& output) const
{
    static_cast<VansProfileFrameInfo&>(output) = VansProfileFrameInfo{};
    output.frameStartNs = static_cast<int64_t>(beginUs * 1000);
    output.frameEndNs = static_cast<int64_t>(endUs * 1000);
    output.timelineDurationUs = endUs - beginUs;
    output.overflow = output.frameStartNs < std::max(m_Trace.retainedStartNs, m_Trace.lossMetadataBeforeNs);
    output.eventCount = output.trackCount = 0;
    VisitHistory([&](const auto& block) { return block.MayIntersectHost(beginUs, endUs); }, [&](const auto& event)
    {
        if (event.clockDomain != VansProfileClockDomain::Host || event.endUs < beginUs || event.startUs > endUs) return;
        if (output.eventCount == output.events.size())
            output.events.resize(std::min(VansProfileTrace::EVENT_LIMIT, std::max<size_t>(output.events.size() * 2, output.eventCount + 1)));
        output.events[output.eventCount++] = event;
        if (!FindProfileTrack(output, event.trackId))
        {
            const auto track = std::find_if(m_Trace.tracks.begin(), m_Trace.tracks.end(), [&](const auto& item) { return item.trackId == event.trackId; });
            if (track != m_Trace.tracks.end())
            {
                if (output.trackCount == output.tracks.size()) output.tracks.resize(output.tracks.size() * 2);
                output.tracks[output.trackCount++] = *track;
            }
            else output.overflow = true;
        }
    });
    BuildTrackEventRanges(output);
}

void Vans::VansProfiler::BuildCaptureSnapshot(const VansProfileFrameInfo& frame, ProfileFrame& output) const
{
    static_cast<VansProfileFrameInfo&>(output) = frame;
    output.eventCount = output.trackCount = 0;
    output.overflow = output.overflow || frame.frameStartNs < std::max(m_Trace.retainedStartNs, m_Trace.lossMetadataBeforeNs);
    const double begin = NsToUs(frame.frameStartNs), end = NsToUs(frame.frameEndNs);
    uint32_t logicalEventCount = 0;
    ProfileTrack* track = nullptr;
    // A sample uses CPU intersections in the physical Main window and GPU
    // events from the corresponding logical submission. Neither needs sorting.
    VisitHistory([&](const auto& block) {
        return block.MayContainFrame(frame.frameIndex) || block.MayIntersectHost(begin, end);
    }, [&](const auto& event) {
        const bool logical = event.logicalFrameIndex == frame.frameIndex;
        if (logical)
        {
            if (++logicalEventCount > ProfileFrame::MAX_EVENTS)
            {
                output.overflow = true;
                ++output.droppedCpuEvents;
            }
            if (event.clockDomain == VansProfileClockDomain::Host)
                output.timelineDurationUs = std::max(output.timelineDurationUs, event.endUs - begin);
        }
        const bool gpu = (event.flags & ProfileEventFlagGpu) != 0;
        if (gpu ? !logical : (event.endUs <= begin || event.startUs >= end)) return;
        if (output.eventCount == ProfileFrame::MAX_EVENTS) { output.overflow = true; return; }
        output.events[output.eventCount++] = event;
        if (!track || track->trackId != event.trackId)
        {
            const auto tracksEnd = output.tracks.begin() + output.trackCount;
            const auto existing = std::find_if(output.tracks.begin(), tracksEnd,
                [&](const auto& item) { return item.trackId == event.trackId; });
            if (existing != tracksEnd) track = &*existing;
            else
            {
                const auto source = std::find_if(m_Trace.tracks.begin(), m_Trace.tracks.end(),
                    [&](const auto& item) { return item.trackId == event.trackId; });
                if (source == m_Trace.tracks.end() || output.trackCount == ProfileFrame::MAX_TRACKS)
                { output.overflow = true; return; }
                track = &output.tracks[output.trackCount++];
                *track = *source;
                track->firstEventIndex = track->eventCount = 0;
            }
        }
        ++track->eventCount;
    });
    for (const auto& gap : m_Trace.gaps)
    {
        if (gap.reason == VansProfileGapReason::HistoryEvicted || gap.reason == VansProfileGapReason::CaptureStopped) continue;
        if (gap.firstFrame <= frame.frameIndex && gap.lastFrame >= frame.frameIndex)
        {
            output.overflow = true;
            if (gap.reason == VansProfileGapReason::CpuEvents) output.droppedCpuEvents += static_cast<uint32_t>(gap.count);
        }
        if (gap.startNs <= frame.frameEndNs && gap.endNs >= frame.frameStartNs) output.overflow = true;
    }
}

void Vans::VansProfiler::StartStableCapture(const VansProfileCapture::Settings& settings)
{
    m_StableCapture.Start(settings, m_NextFrameIndex);
    if (m_InputWindow.enabled) m_StableCapture.ConfigureInputWindow(m_InputWindow);
}
void Vans::VansProfiler::CancelStableCapture() { m_StableCapture.Cancel(); }

void Vans::VansProfiler::ProcessCompletedFrames()
{
    if (IsPaused()) return;
    m_HasPendingData.store(false, std::memory_order_release);
    VANS_PROFILE_SCOPE("Profiler::Collect", ProfileCategory::Other);
    auto& cpu = VansCpuProfiler::Get();
    {
        VANS_PROFILE_SCOPE("Profiler::DrainCpu", ProfileCategory::Other);
        cpu.DrainTrace(m_DrainedEvents, m_DrainedTracks, m_DrainedGaps);
    }
    for (const auto& track : m_DrainedTracks)
    {
        const auto found = std::find_if(m_Trace.tracks.begin(), m_Trace.tracks.end(), [&](const auto& item) { return item.trackId == track.trackId; });
        if (found == m_Trace.tracks.end()) m_Trace.tracks.push_back(track); else *found = track;
    }
    {
        VANS_PROFILE_SCOPE("Profiler::IngestCpuEvents", ProfileCategory::Other);
        for (const auto& event : m_DrainedEvents) IngestEvent(event);
    }
    for (const auto& gap : m_DrainedGaps) AddGap(gap);
    const auto findFrame = [&](uint64_t index) -> VansProfileFrameInfo&
    {
        const auto position = std::lower_bound(m_Trace.frames.begin(), m_Trace.frames.end(), index,
            [](const auto& frame, uint64_t value) { return frame.frameIndex < value; });
        if (position != m_Trace.frames.end() && position->frameIndex == index) return *position;
        VansProfileFrameInfo info; info.frameIndex = index;
        return *m_Trace.frames.insert(position, info);
    };
    uint64_t index = INVALID_FRAME_INDEX;
    VansProfileFrameInfo cpuFrame;
    while (cpu.PeekReadyFrame(index))
    {
        if (!cpu.CollectReadyFrame(index, cpuFrame)) break;
        auto& frame = findFrame(index);
        // GPU 结果可先于 CPU 到达，保留已解析的 backend 元数据。
        const auto gpu = frame;
        frame = cpuFrame;
        if (gpu.gpuStatus != VansProfileGpuStatus::NotRequested)
        {
            frame.gpuStatus = gpu.gpuStatus;
            frame.gpuDurationUs = gpu.gpuDurationUs; frame.gpuTimelineOriginTicks = gpu.gpuTimelineOriginTicks;
            frame.gpuTimestampValidBits = gpu.gpuTimestampValidBits; frame.gpuTimestampPeriodUs = gpu.gpuTimestampPeriodUs;
            frame.gpuTimelineComparable = gpu.gpuTimelineComparable; frame.cpuGpuTimelineCorrelated = gpu.cpuGpuTimelineCorrelated;
            frame.gpuCalibrationMaxDeviationNs = gpu.gpuCalibrationMaxDeviationNs; frame.gpuCalibrationAgeNs = gpu.gpuCalibrationAgeNs;
            frame.gpuCalibrationDeviceTicks = gpu.gpuCalibrationDeviceTicks; frame.gpuCalibrationHostNs = gpu.gpuCalibrationHostNs;
            frame.gpuClockId = gpu.gpuClockId; frame.gpuTimelineOriginUs = gpu.gpuTimelineOriginUs;
            frame.droppedGpuEvents = gpu.droppedGpuEvents; frame.overflow = frame.overflow || gpu.overflow;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_GpuResultMutex);
        for (const auto& gap : m_GpuResultGaps) { AddGap(gap); findFrame(gap.firstFrame).gpuStatus = VansProfileGpuStatus::Lost; }
        m_GpuResultGaps.clear();
    }
    VansGpuResolvedFrame gpu;
    while (TryPopGpuFrame(gpu))
    {
        auto& frame = findFrame(gpu.frameIndex);
        if (frame.gpuStatus == VansProfileGpuStatus::Complete && gpu.status == VansProfileGpuStatus::Complete) continue;
        if (!frame.captureId) frame.captureId = gpu.captureId;
        frame.gpuStatus = gpu.overflow && gpu.status == VansProfileGpuStatus::Complete ? VansProfileGpuStatus::Lost : gpu.status;
        frame.gpuDurationUs = gpu.durationUs; frame.gpuTimelineOriginTicks = gpu.timelineOriginTicks;
        frame.gpuTimestampValidBits = gpu.timestampValidBits; frame.gpuTimestampPeriodUs = gpu.timestampPeriodUs;
        frame.gpuTimelineComparable = gpu.timelineComparable; frame.cpuGpuTimelineCorrelated = gpu.hostCorrelated;
        frame.gpuClockId = gpu.clockId ? gpu.clockId : VansCpuProfiler::AllocateIdentity(); frame.gpuCalibrationMaxDeviationNs = gpu.calibrationMaxDeviationNs;
        frame.gpuCalibrationAgeNs = gpu.calibrationAgeNs;
        frame.gpuCalibrationDeviceTicks = gpu.calibrationDeviceTicks; frame.gpuCalibrationHostNs = gpu.calibrationHostNs; frame.gpuTimelineOriginUs = gpu.timelineOriginUs;
        frame.droppedGpuEvents = gpu.droppedEvents; frame.overflow = frame.overflow || gpu.overflow;
        for (uint32_t lane = 0; lane < 2; ++lane)
        {
            const uint32_t trackId = 0xfffffff0u + lane;
            if (std::none_of(m_Trace.tracks.begin(), m_Trace.tracks.end(), [&](const auto& track) { return track.trackId == trackId; }))
            {
                ProfileTrack track; track.trackId = trackId; track.threadId = lane + 1; track.type = ProfileTrackType::GpuQueue;
                ProfilerDetail::CopyText(track.name, sizeof(track.name), lane == 0 ? "GPU Graphics Queue" : "GPU Compute Queue");
                m_Trace.tracks.push_back(track);
            }
        }
        std::unordered_map<uint64_t, uint64_t> gpuIds;
        for (uint32_t eventIndex = 0; eventIndex < gpu.eventCount; ++eventIndex)
            gpuIds[gpu.events[eventIndex].eventId] = VansCpuProfiler::AllocateIdentity();
        for (uint32_t eventIndex = 0; eventIndex < gpu.eventCount; ++eventIndex)
        {
            auto event = gpu.events[eventIndex];
            event.logicalFrameIndex = gpu.frameIndex;
            event.trackId = 0xfffffff0u + (event.trackId - 1);
            event.eventId = gpuIds[gpu.events[eventIndex].eventId];
            event.parentEventId = event.parentEventId && gpuIds.count(event.parentEventId) ? gpuIds[event.parentEventId] : 0;
            event.clockDomain = gpu.hostCorrelated ? VansProfileClockDomain::Host : VansProfileClockDomain::GpuDevice;
            if (!gpu.hostCorrelated && !event.clockId) event.clockId = frame.gpuClockId;
            if (!event.captureId) event.captureId = frame.captureId;
            IngestEvent(event);
        }
        if (gpu.overflow || gpu.status == VansProfileGpuStatus::Failed || gpu.status == VansProfileGpuStatus::Lost)
            AddGap({VansProfileGapReason::GpuQueries, frame.frameStartNs, frame.renderEndNs,
                gpu.frameIndex, gpu.frameIndex, std::max<uint32_t>(1, gpu.droppedEvents)});
    }
    for (auto& frame : m_Trace.frames)
        if (frame.gpuStatus == VansProfileGpuStatus::Pending && m_NextFrameIndex > frame.frameIndex + 8)
        {
            frame.gpuStatus = VansProfileGpuStatus::Lost;
            AddGap({VansProfileGapReason::GpuResults, frame.frameStartNs, frame.renderEndNs, frame.frameIndex, frame.frameIndex, 1});
        }
    {
        VANS_PROFILE_SCOPE("Profiler::TrimHistory", ProfileCategory::Other);
        TrimHistory();
    }
    ++m_Trace.revision;
    if (m_StableCapture.IsActive() && m_StableCapture.GetPhase() != VansProfileCapture::Phase::Complete)
    {
        if (!m_CollectionFrame) m_CollectionFrame = std::make_unique<ProfileFrame>();
        auto& sample = *m_CollectionFrame;
        const auto first = std::lower_bound(m_Trace.frames.begin(), m_Trace.frames.end(), m_StableCapture.GetNextFrameIndex(),
            [](const auto& frame, uint64_t index) { return frame.frameIndex < index; });
        for (auto current = first; current != m_Trace.frames.end(); ++current)
        {
            const auto& frame = *current;
            if (frame.frameEndNs == 0) continue;
            if (frame.gpuStatus == VansProfileGpuStatus::Pending) break;
            {
                VANS_PROFILE_SCOPE("Profiler::CaptureSnapshot", ProfileCategory::Other);
                BuildCaptureSnapshot(frame, sample);
            }
            {
                VANS_PROFILE_SCOPE("Profiler::CaptureStatistics", ProfileCategory::Other);
                m_StableCapture.Observe(sample, static_cast<double>(frame.frameEndNs) * 1e-9);
            }
            if (m_StableCapture.GetPhase() == VansProfileCapture::Phase::Complete) break;
        }
    }
}

Vans::VansProfileCapture::Statistics Vans::VansProfileCapture::Summarize(std::vector<double> values)
{
    Statistics result;
    if (values.empty())
        return result;
    std::sort(values.begin(), values.end());
    const auto percentile = [&](double fraction)
    {
        const double position = fraction * static_cast<double>(values.size() - 1);
        const size_t lower = static_cast<size_t>(position);
        const size_t upper = std::min(lower + 1, values.size() - 1);
        return values[lower] + (values[upper] - values[lower]) * (position - lower);
    };
    result.minimum = values.front();
    result.maximum = values.back();
    for (double value : values)
        result.mean += value / static_cast<double>(values.size());
    result.median = percentile(0.5);
    result.p95 = percentile(0.95);
    result.p99 = percentile(0.99);
    return result;
}

void Vans::VansProfileCapture::Start(const Settings& settings, uint64_t firstFrameIndex)
{
    *this = VansProfileCapture{};
    if (settings.windowFrames < 2 || settings.stableWindows == 1 || settings.measurementFrames < 2
        || !std::isfinite(settings.minimumWindowSeconds) || settings.minimumWindowSeconds < 0.0
        || !std::isfinite(settings.minimumMeasurementSeconds) || settings.minimumMeasurementSeconds < 0.0
        || !std::isfinite(settings.relativeDrift) || settings.relativeDrift < 0.0
        || !std::isfinite(settings.maximumP95Spread) || settings.maximumP95Spread < 0.0
        || !std::isfinite(settings.maximumSpikeRatio) || settings.maximumSpikeRatio < 1.0)
        return;
    m_Settings = settings;
    if (settings.stableWindows == 0) m_Phase = Phase::Measuring;
    m_FirstFrameIndex = firstFrameIndex;
    m_Active = true;
    m_Window.reserve(settings.windowFrames);
    m_Samples.reserve(settings.measurementFrames);
}

void Vans::VansProfileCapture::Cancel()
{
    m_Active = false;
}

void Vans::VansProfileCapture::BreakContinuity(uint64_t firstEligibleFrame)
{
    if (!m_Active || m_Phase == Phase::Complete) return;
    ++m_ContinuityBreaks;
    Restart();
    m_FirstFrameIndex = firstEligibleFrame;
    m_HasLastFrame = false;
    m_LastObservedSeconds = 0;
}

void Vans::VansProfileCapture::Restart()
{
    ++m_Restarts;
    m_DiscardedMeasurementSamples += m_Samples.size();
    m_Phase = m_Settings.stableWindows == 0 ? Phase::Measuring : Phase::Settling;
    m_StableWindows = 0;
    m_Window.clear();
    m_Samples.clear();
    m_GpuScopes.clear();
    m_CpuScopes.clear();
    m_PendingInputs.clear(); m_InputRows.clear();
    for (auto& frame : m_InputFrames) frame.reset();
    m_InputRecordConflict = false;
    m_BaselineCpu = {};
    m_BaselineGpu = {};
}

bool Vans::VansProfileCapture::WindowStable(const Statistics& cpu, const Statistics& gpu) const
{
    const auto stable = [&](const Statistics& value, const Statistics& baseline)
    {
        if (value.p95 > value.median * (1.0 + m_Settings.maximumP95Spread)
            || value.maximum > value.median * m_Settings.maximumSpikeRatio)
            return false;
        // 与本轮首个稳定窗口比较，避免每个窗口稍微变慢却不断放宽基准。
        return m_StableWindows == 0
            || (std::abs(value.median - baseline.median) <= baseline.median * m_Settings.relativeDrift
                && std::abs(value.p95 - baseline.p95) <= baseline.p95 * m_Settings.relativeDrift);
    };
    return stable(cpu, m_BaselineCpu) && stable(gpu, m_BaselineGpu);
}

void Vans::VansProfileCapture::ConfigureInputWindow(const VansProfileInputWindow& options)
{
    m_InputWindow = options;
}

void Vans::VansProfileCapture::RecordSubmittedInput(const VansProfileSubmittedInput& input)
{
    if (!m_Active || !m_InputWindow.enabled || m_Phase == Phase::Complete) return;
    if (input.profilerFrameIndex == UINT64_MAX || m_PendingInputs.size() >= 1024)
    { m_InputRecordConflict = true; return; }
    if (!m_PendingInputs.emplace(input.profilerFrameIndex, input).second)
        m_InputRecordConflict = true;
}

void Vans::VansProfileCapture::CollectInputWindow(const ProfileFrame& frame)
{
    InputWindowRow row;
    const auto found = m_PendingInputs.find(frame.frameIndex);
    if (found != m_PendingInputs.end())
    {
        row.available = true; row.input = found->second; m_PendingInputs.erase(found);
        row.backendSerial = frame.inputBackendSerial;
        row.backendAvailable = frame.inputBackendAvailable; row.backendConflict = frame.inputBackendConflict;
        row.frameStartNs = frame.frameStartNs; row.frameEndNs = frame.frameEndNs;
        row.valid = row.input.profilerFrameIndex == frame.frameIndex &&
            row.input.captureId == frame.captureId && row.input.poseMatched &&
            std::isfinite(row.input.rawSeconds) && row.input.rawSeconds >= 0.0 &&
            row.input.evaluatedAtHostNs >= frame.frameStartNs && frame.frameStartNs > 0 &&
            row.input.evaluatedAtHostNs <= frame.frameEndNs &&
            row.input.evaluatedAtHostNs <= frame.presentQueuedNs &&
            (row.input.phase != VansProfileInputPhase::Measuring || row.input.epoch != 0) &&
            frame.inputBackendAvailable &&
            !frame.inputBackendConflict && frame.gpuTimelineComparable && frame.cpuGpuTimelineCorrelated && frame.presentCount == 1 && frame.presentQueuedNs > 0;
        if (!row.valid) row.issue = "submitted-input/capture/pose/backend/present identity invalid";
    }
    else row.issue = "no actual submitted input for this profiler sample";
    const size_t sampleIndex = m_Samples.size() - 1;
    m_InputRows.push_back(row);
    if (!row.valid || row.input.phase != VansProfileInputPhase::Measuring ||
        row.input.rawSeconds < m_InputWindow.beginSeconds ||
        row.input.rawSeconds >= m_InputWindow.endSeconds) return;
    for (size_t index = 0; index < m_InputFrames.size(); ++index)
    {
        const double target = m_InputWindow.beginSeconds +
            (m_InputWindow.endSeconds - m_InputWindow.beginSeconds) * double(index + 1) / 4.0;
        if (!m_InputFrames[index] && row.input.rawSeconds >= target)
        {
            // 持有 Observe 现场投影及 CPU 开放 scope 标志，
            // 不在稍后从可能已淘汰的 trace 重建。
            m_InputFrames[index] = std::make_unique<ProfileFrame>(frame);
            m_InputFrameSamples[index] = sampleIndex;
            break; // 三个代表帧来自不同真实样本。
        }
    }
}

void Vans::VansProfileCapture::CollectGpuScopes(const ProfileFrame& frame)
{
    const size_t sampleCount = m_Samples.size();
    for (auto& scope : m_GpuScopes)
        scope.second.push_back(0.0);
    for (uint32_t index = 0; index < frame.eventCount; ++index)
    {
        const ProfileEvent& event = frame.events[index];
        if ((event.flags & ProfileEventFlagGpu) == 0)
            continue;
        const char* trackName = "GPU";
        if (const auto* track = FindProfileTrack(frame, event.trackId)) trackName = track->name;
        char key[sizeof(ProfileTrack::name) + sizeof(ProfileEvent::name)];
        const size_t trackLength = std::strlen(trackName), nameLength = std::strlen(event.name);
        std::memcpy(key, trackName, trackLength);
        key[trackLength] = '/';
        std::memcpy(key + trackLength + 1, event.name, nameLength);
        const std::string_view name(key, trackLength + 1 + nameLength);
        auto scope = m_GpuScopes.lower_bound(name);
        if (scope == m_GpuScopes.end() || scope->first != name)
            scope = m_GpuScopes.emplace_hint(scope, std::string(name), std::vector<double>(sampleCount, 0.0));
        auto& values = scope->second;
        values.back() += event.endUs - event.startUs;
    }
}

void Vans::VansProfileCapture::CollectCpuScopes(const ProfileFrame& frame)
{
    const size_t sampleCount = m_Samples.size();
    for (auto& entry : m_CpuScopes)
    {
        entry.second.inclusive.push_back(0.0);
        entry.second.exclusive.push_back(0.0);
        entry.second.calls.push_back(0.0);
    }
    const double begin = frame.frameStartNs ? static_cast<double>(frame.frameStartNs) / 1000.0 : -std::numeric_limits<double>::infinity();
    const double end = frame.frameEndNs ? static_cast<double>(frame.frameEndNs) / 1000.0 : std::numeric_limits<double>::infinity();
    const auto statistics = ComputeProfileStatistics(frame.events.data(), frame.eventCount, begin, end);
    for (uint32_t index = 0; index < frame.eventCount; ++index)
    {
        const auto& event = frame.events[index];
        if ((event.flags & ProfileEventFlagGpu) != 0 || statistics[index].calls == 0) continue;
        CpuScopeKey key;
        key.trackId = event.trackId;
        key.category = event.category;
        std::memcpy(key.name.data(), event.name, key.name.size());
        auto [scope, inserted] = m_CpuScopes.try_emplace(std::move(key));
        if (inserted)
        {
            scope->second.inclusive.resize(sampleCount, 0.0);
            scope->second.exclusive.resize(sampleCount, 0.0);
            scope->second.calls.resize(sampleCount, 0.0);
        }
        auto& samples = scope->second;
        if (samples.calls.back() == 0)
        {
            const auto* track = FindProfileTrack(frame, event.trackId);
            samples.trackName = track ? track->name : "CPU";
        }
        samples.wait = samples.wait || (event.flags & ProfileEventFlagWait) != 0;
        samples.inclusive.back() += statistics[index].inclusiveUs;
        samples.exclusive.back() += statistics[index].selfUs;
        samples.calls.back() += statistics[index].calls;
    }
}

void Vans::VansProfileCapture::Observe(const ProfileFrame& frame, double nowSeconds)
{
    if (!m_Active || m_Phase == Phase::Complete || frame.frameIndex < m_FirstFrameIndex
        || (m_HasLastFrame && frame.frameIndex <= m_LastFrameIndex))
        return;
    // 尚未完成的查询不能提前占用帧号，也不能作为零耗时样本。
    if (frame.gpuStatus == VansProfileGpuStatus::Pending)
        return;
    const uint64_t expected = m_HasLastFrame ? m_LastFrameIndex + 1 : m_FirstFrameIndex;
    if (frame.frameIndex > expected)
    {
        m_MissingFrames += frame.frameIndex - expected;
        Restart();
    }
    m_LastFrameIndex = frame.frameIndex;
    m_HasLastFrame = true;
    bool valid = frame.gpuStatus == Vans::VansProfileGpuStatus::Complete && !frame.overflow
        && frame.droppedCpuEvents == 0 && frame.droppedGpuEvents == 0
        && frame.eventCount <= ProfileFrame::MAX_EVENTS && frame.trackCount <= ProfileFrame::MAX_TRACKS
        && std::isfinite(frame.mainWorkUs) && frame.mainWorkUs > 0.0
        && std::isfinite(frame.gpuDurationUs) && frame.gpuDurationUs > 0.0
        && std::isfinite(nowSeconds) && nowSeconds >= m_LastObservedSeconds;
    bool hasGpuEvent = false;
    if (valid)
    {
        for (uint32_t index = 0; index < frame.eventCount; ++index)
        {
            const ProfileEvent& event = frame.events[index];
            hasGpuEvent = hasGpuEvent || (event.flags & ProfileEventFlagGpu) != 0;
            valid = valid && std::isfinite(event.startUs) && std::isfinite(event.endUs)
                && event.endUs >= event.startUs && (event.flags & ProfileEventFlagOverflow) == 0;
        }
    }
    if (!valid || !hasGpuEvent)
    {
        ++m_InvalidFrames;
        Restart();
        return;
    }
    m_LastObservedSeconds = nowSeconds;
    ++m_ObservedFrames;
    Sample sample{ frame.frameIndex, nowSeconds, frame.mainWorkUs, frame.gpuDurationUs,
        frame.gpuTimelineOriginTicks, frame.gpuTimestampValidBits,
        frame.gpuTimestampPeriodUs, frame.gpuTimelineComparable };
    sample.presentQueuedNs = frame.presentQueuedNs;
    sample.presentCount = frame.presentCount;
    if (m_Phase == Phase::Measuring)
    {
        for (uint32_t index = 0; index < frame.eventCount; ++index)
        {
            const ProfileEvent& event = frame.events[index];
            const auto* trackPointer = FindProfileTrack(frame, event.trackId);
            if ((event.flags & ProfileEventFlagGpu) == 0u || !trackPointer) continue;
            const ProfileTrack& track = *trackPointer;
            // ComposeAssembly 将 Graphics/Compute 队列分别编码为 threadId 1/2。
            if (track.type != ProfileTrackType::GpuQueue ||
                track.threadId == 0u || track.threadId > sample.gpuQueueSpans.size())
                continue;
            Sample::GpuQueueSpan& span = sample.gpuQueueSpans[track.threadId - 1u];
            if (!span.recorded)
            {
                span = { true, event.startUs - frame.gpuTimelineOriginUs, event.endUs - frame.gpuTimelineOriginUs };
            }
            else
            {
                span.firstUs = std::min(span.firstUs, event.startUs - frame.gpuTimelineOriginUs);
                span.lastUs = std::max(span.lastUs, event.endUs - frame.gpuTimelineOriginUs);
            }
        }
    }
    auto& batch = m_Phase == Phase::Measuring ? m_Samples : m_Window;
    batch.push_back(sample);
    if (m_Phase == Phase::Measuring)
    {
        CollectGpuScopes(frame);
        CollectCpuScopes(frame);
        if (m_InputWindow.enabled) CollectInputWindow(frame);
    }
    else if (m_InputWindow.enabled) m_PendingInputs.erase(frame.frameIndex);
    const uint32_t requiredFrames = m_Phase == Phase::Measuring
        ? m_Settings.measurementFrames : m_Settings.windowFrames;
    const double minimumSeconds=m_Phase==Phase::Measuring?
        std::max(m_Settings.minimumWindowSeconds,m_Settings.minimumMeasurementSeconds):m_Settings.minimumWindowSeconds;
    if (batch.size() < requiredFrames
        || nowSeconds - batch.front().observedSeconds < minimumSeconds)
        return;
    std::vector<double> cpu, gpu;
    cpu.reserve(batch.size());
    gpu.reserve(batch.size());
    for (const Sample& value : batch)
    {
        cpu.push_back(value.cpuUs);
        gpu.push_back(value.gpuUs);
    }
    const Statistics cpuStats = Summarize(std::move(cpu));
    const Statistics gpuStats = Summarize(std::move(gpu));
    if ((m_Phase!=Phase::Measuring || m_Settings.requireStableMeasurement) && !WindowStable(cpuStats, gpuStats))
    {
        ++m_RejectedWindows;
        Restart();
        return;
    }
    if (m_Phase == Phase::Measuring)
    {
        m_Phase = Phase::Complete;
        return;
    }
    if (m_StableWindows == 0)
    {
        m_BaselineCpu = cpuStats;
        m_BaselineGpu = gpuStats;
    }
    ++m_StableWindows;
    m_Window.clear();
    if (m_StableWindows >= m_Settings.stableWindows)
        m_Phase = Phase::Measuring;
}

void Vans::VansProfiler::SetCaptureEnabled(bool enabled)
{
    if (m_CaptureRequested.load(std::memory_order_relaxed) == enabled) return;
    const bool wasRecording = IsCaptureEnabled();
    m_CaptureRequested.store(enabled, std::memory_order_release);
    const bool recording = IsCaptureEnabled();
    if (wasRecording && !recording) { m_StableCapture.BreakContinuity(m_NextFrameIndex); m_CaptureStoppedNs = NowNs(); m_HasPendingData.store(true, std::memory_order_release); }
    if (!wasRecording && recording && m_CaptureStoppedNs)
    {
        AddGap({VansProfileGapReason::CaptureStopped, m_CaptureStoppedNs, NowNs(),
            m_NextFrameIndex ? m_NextFrameIndex - 1 : 0, m_NextFrameIndex, 1});
        m_CaptureStoppedNs = 0;
    }
    VansCpuProfiler::Get().SetRecording(recording);
}

bool Vans::VansProfiler::IsCaptureEnabled() const
{
    return m_CaptureRequested.load(std::memory_order_acquire) &&
        !m_Paused.load(std::memory_order_acquire);
}

void Vans::VansProfiler::SetPaused(bool paused)
{
    if (m_Paused.load(std::memory_order_relaxed) == paused) return;
    const bool wasRecording = IsCaptureEnabled();
    m_Paused.store(paused, std::memory_order_release);
    const bool recording = IsCaptureEnabled();
    if (wasRecording && !recording) { m_StableCapture.BreakContinuity(m_NextFrameIndex); m_CaptureStoppedNs = NowNs(); m_HasPendingData.store(true, std::memory_order_release); }
    if (!wasRecording && recording && m_CaptureStoppedNs)
    {
        AddGap({VansProfileGapReason::CaptureStopped, m_CaptureStoppedNs, NowNs(),
            m_NextFrameIndex ? m_NextFrameIndex - 1 : 0, m_NextFrameIndex, 1});
        m_CaptureStoppedNs = 0;
    }
    VansCpuProfiler::Get().SetRecording(recording);
}

bool Vans::VansProfiler::IsPaused() const
{
    return m_Paused.load(std::memory_order_acquire);
}

void Vans::VansProfiler::RegisterCurrentThread(const char* name, uint32_t color)
{
    VansCpuProfiler::Get().RegisterCurrentThread(name, color);
}

const Vans::VansProfileFrameInfo* Vans::VansProfiler::FindLatestCompletedFrame() const
{
    const auto frame = std::find_if(m_Trace.frames.rbegin(), m_Trace.frames.rend(),
        [](const auto& item) { return item.frameEndNs != 0; });
    return frame == m_Trace.frames.rend() ? nullptr : &*frame;
}

const Vans::ProfileFrame& Vans::VansProfiler::GetTimeline() const
{
    if (m_PublishedRevision != m_Trace.revision)
    {
        if (const auto* frame = FindLatestCompletedFrame()) BuildFrameSnapshot(frame->frameIndex, m_PublishedFrame);
        m_PublishedRevision = m_Trace.revision;
    }
    return m_PublishedFrame;
}

const Vans::ProfileFrame& Vans::VansProfiler::GetLatestGpuTimeline() const
{
    const auto found = std::find_if(m_Trace.frames.rbegin(), m_Trace.frames.rend(), [](const auto& frame)
    { return frame.frameEndNs != 0 && frame.gpuStatus == VansProfileGpuStatus::Complete; });
    if (found == m_Trace.frames.rend()) return GetTimeline();
    if (!m_GpuPublishedFrame) m_GpuPublishedFrame = std::make_unique<ProfileFrame>();
    if (m_GpuPublishedRevision != m_Trace.revision || m_GpuPublishedFrame->frameIndex != found->frameIndex)
    {
        BuildFrameSnapshot(found->frameIndex, *m_GpuPublishedFrame);
        m_GpuPublishedRevision = m_Trace.revision;
    }
    return *m_GpuPublishedFrame;
}

Vans::VansProfilerFrameScope::VansProfilerFrameScope(bool frameActive)
    : m_FrameActive(frameActive)
{
    if (m_FrameActive)
        VansProfiler::Get().BeginFrame();
}

Vans::VansProfilerFrameScope::~VansProfilerFrameScope()
{
    if (m_FrameActive)
        VansProfiler::Get().EndFrame();
}

#else
// 编译关闭时保留公共边界的空实现，既无时钟/线程缓冲，也无后端查询依赖。
namespace Vans
{
VansCpuProfiler& VansCpuProfiler::Get() { static VansCpuProfiler value; return value; }
uint64_t VansCpuProfiler::AllocateIdentity() { return 0; }
int64_t VansCpuProfiler::NowNs() { return 0; }
bool VansCpuProfiler::BeginFrame(uint64_t, int64_t) { return false; }
void VansCpuProfiler::EndFrame(uint64_t, int64_t) {}
void VansCpuProfiler::MarkFrameHasRender(uint64_t) {}
void VansCpuProfiler::BindCurrentThreadToFrame(uint64_t) {}
void VansCpuProfiler::EndRenderFrame(uint64_t) {}
void VansCpuProfiler::RecordPresentQueued() {}
void VansCpuProfiler::SetRecording(bool) {}
void VansCpuProfiler::DrainTrace(std::vector<ProfileEvent>& events, std::vector<ProfileTrack>& tracks, std::vector<VansProfileGap>& gaps)
{ events.clear(); tracks.clear(); gaps.clear(); }
uint64_t VansCpuProfiler::GetBoundFrameIndex() const { return INVALID_FRAME_INDEX; }
uint64_t VansCpuProfiler::GetFrameCaptureId(uint64_t) { return 0; }
void VansCpuProfiler::RecordInputBackendSerial(uint64_t, uint64_t) {}
uint64_t VansCpuProfiler::GetFlowId() const { return 0; }
uint64_t VansCpuProfiler::GetGroupFlowId() const { return 0; }
void VansCpuProfiler::BindTraceContext(uint64_t, uint64_t, uint64_t) {}
void VansCpuProfiler::RecordFlow(const char*, uint64_t, uint64_t) {}
bool VansCpuProfiler::PeekReadyFrame(uint64_t&) const { return false; }
bool VansCpuProfiler::CollectReadyFrame(uint64_t, VansProfileFrameInfo&) { return false; }
uint32_t VansCpuProfiler::RegisterCurrentThread(const char*, uint32_t) { return 0; }
bool VansCpuProfiler::Push(const char*, ProfileCategory, uint16_t) { return false; }
void VansCpuProfiler::Pop() {}
VansCpuScopeTimer::VansCpuScopeTimer(const char*, ProfileCategory, uint16_t) {}
VansCpuScopeTimer::~VansCpuScopeTimer() = default;
VansProfileTaskContext CaptureProfileTask(uint64_t) { return {}; }
VansProfileTaskScope::VansProfileTaskScope(const VansProfileTaskContext&, const char*, bool) {}
VansProfileTaskScope::~VansProfileTaskScope() = default;
size_t VansProfileTrace::GetStorageBytes() const { return 0; }
const ProfileTrack* FindProfileTrack(const ProfileFrame&, uint32_t) { return nullptr; }
std::vector<VansProfileEventStatistics> ComputeProfileStatistics(const ProfileEvent*, size_t, double, double) { return {}; }
VansProfileEventProjection ProjectProfileEvent(double, double, double, double, double) { return {}; }
VansProfiler& VansProfiler::Get() { static VansProfiler value; return value; }
void VansProfiler::BeginFrame() {}
void VansProfiler::EndFrame() {}
void VansProfiler::MarkCurrentFrameHasRender() {}
uint64_t VansProfiler::GetActiveFrameIndex() const { return INVALID_FRAME_INDEX; }
void VansProfiler::BeginRenderFrame(uint64_t) {}
void VansProfiler::EndRenderFrame(uint64_t, bool) {}
void VansProfiler::RecordPresentQueued() {}
void VansProfiler::FlushPresentIntervals() {}
void VansProfiler::ConfigureInputWindow(const VansProfileInputWindow&) {}
void VansProfiler::RecordSubmittedInput(const VansProfileSubmittedInput&) {}
void VansProfiler::RecordInputBackendSerial(uint64_t) {}
void VansProfiler::SubmitGpuFrame(const VansGpuResolvedFrame&) {}
void VansProfiler::SetCaptureEnabled(bool) {}
bool VansProfiler::IsCaptureEnabled() const { return false; }
void VansProfiler::SetPaused(bool) {}
bool VansProfiler::IsPaused() const { return false; }
void VansProfiler::RegisterCurrentThread(const char*, uint32_t) {}
const ProfileFrame& VansProfiler::GetTimeline() const { return m_PublishedFrame; }
const ProfileFrame& VansProfiler::GetLatestGpuTimeline() const { return m_PublishedFrame; }
void VansProfiler::BuildFrameSnapshot(uint64_t, ProfileFrame& output) const { output.eventCount = output.trackCount = 0; }
void VansProfiler::BuildWindowSnapshot(double, double, ProfileFrame& output) const { output.eventCount = output.trackCount = 0; }
void VansProfiler::StartStableCapture(const VansProfileCapture::Settings&) {}
void VansProfiler::CancelStableCapture() {}
void VansProfileCapture::Start(const Settings&, uint64_t) {}
void VansProfileCapture::Cancel() {}
void VansProfileCapture::BreakContinuity(uint64_t) {}
void VansProfileCapture::Observe(const ProfileFrame&, double) {}
void VansProfileCapture::ConfigureInputWindow(const VansProfileInputWindow&) {}
void VansProfileCapture::RecordSubmittedInput(const VansProfileSubmittedInput&) {}
VansProfileCapture::Statistics VansProfileCapture::Summarize(std::vector<double>) { return {}; }
VansProfilerFrameScope::VansProfilerFrameScope(bool) {}
VansProfilerFrameScope::~VansProfilerFrameScope() = default;
}

#endif
