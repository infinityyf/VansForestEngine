#include "ProfilerTraceContractTests.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/Util/VansProfilerInternal.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>

namespace
{
void Require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
#if VANS_PROFILER_ENABLED
using namespace Vans;

void CheckIntervalOracle()
{
    // 独立参考：按所有端点分割，逐小段判断父事件与直接子事件的覆盖。
    // 不复刻生产实现的排序合并算法。
    std::vector<ProfileEvent> events(8);
    const double intervals[][2] = {{0, 100}, {10, 50}, {30, 70}, {20, 40}, {0, 100}, {5, 95}, {45, 55}, {22, 22}};
    const uint64_t parents[] = {0, 1, 1, 2, 1, 1, 6, 1};
    for (size_t i = 0; i < events.size(); ++i)
    {
        events[i].eventId = i + 1; events[i].parentEventId = parents[i];
        events[i].trackId = i == 4 ? 2 : 1;
        events[i].clockId = i == 5 || i == 6 ? 99 : 0;
        events[i].startUs = intervals[i][0]; events[i].endUs = intervals[i][1];
    }
    for (int begin = -10; begin < 110; begin += 7)
        for (int end = begin + 1; end < 120; end += 9)
        {
            const auto stats = ComputeProfileStatistics(events.data(), events.size(), begin, end);
            std::set<double> points{double(begin), double(end)};
            for (const auto& event : events)
            {
                if (event.startUs > begin && event.startUs < end) points.insert(event.startUs);
                if (event.endUs > begin && event.endUs < end) points.insert(event.endUs);
            }
            for (size_t i = 0; i < events.size(); ++i)
            {
                double inclusive = 0, self = 0;
                for (auto left = points.begin(), right = std::next(left); right != points.end(); ++left, ++right)
                {
                    const double middle = (*left + *right) / 2;
                    if (middle < events[i].startUs || middle >= events[i].endUs) continue;
                    inclusive += *right - *left;
                    const bool child = std::any_of(events.begin(), events.end(), [&](const auto& candidate)
                    {
                        return candidate.parentEventId == events[i].eventId && candidate.trackId == events[i].trackId
                            && candidate.clockId == events[i].clockId && middle >= candidate.startUs && middle < candidate.endUs;
                    });
                    if (!child) self += *right - *left;
                }
                const unsigned calls = inclusive > 0 || (events[i].startUs == events[i].endUs && events[i].startUs >= begin && events[i].startUs < end) ? 1 : 0;
                Require(stats[i].inclusiveUs == inclusive && stats[i].selfUs == self && stats[i].calls == calls, "Interval/Self differs from independent coverage oracle");
            }
        }
    auto projection = ProjectProfileEvent(-10, 30, 0, 100, 1000);
    Require(projection.visible && projection.begin == 0 && projection.end == 300, "Viewport clipping changed true duration");
    projection = ProjectProfileEvent(10, 10.01, 0, 100, 1000);
    Require(projection.visible && std::abs(projection.end - projection.begin - .1) < 1e-10,
        "Short event expanded into a neighbouring interval");
    Require(!ProjectProfileEvent(100, 110, 0, 50, 1000).visible, "Offscreen event projected into viewport");
    Require(!ProjectProfileEvent(10, 9, 0, 50, 1000).visible, "Reversed interval accepted");
    Require(ProfilerDetail::GpuTimestampDelta(3, 253, 8) == 6 && ProfilerDetail::GpuTimestampDelta(253, 3, 8) == -6,
        "Timestamp wrap changed integer delta");
    Require(ProfilerDetail::GpuTimestampDelta(9007199254740995ull, 9007199254740993ull, 64) == 2,
        "Timestamp subtraction lost precision above 2^53");
    Require(ProfilerDetail::GpuTimestampHostUs(3, 253, 8, .5, 1000000) == 1003.0, "Calibrated wrap mapping differs from known Host clock pair");
    Require(ProfilerDetail::CanCorrelateGpu(64, 1, 10000000, 1000) &&
        !ProfilerDetail::CanCorrelateGpu(64, 1, 10000000, 2000000) &&
        !ProfilerDetail::CanCorrelateGpu(64, 1, 2000000000, 1000) &&
        !ProfilerDetail::CanCorrelateGpu(8, 1, 1000, 1) &&
        !ProfilerDetail::CanCorrelateGpu(64, std::nan(""), 1, 1), "Calibration validity/uncertainty/half-period gate failed");
}

void CheckLongScopesAndPause()
{
    auto cpu = std::make_unique<VansCpuProfiler>();
    auto frame = std::make_unique<ProfileFrame>();
    cpu->RegisterCurrentThread("Trace Long Scope");
    cpu->BeginFrame(100, VansCpuProfiler::NowNs());
    Require(cpu->Push("Long", ProfileCategory::Physics), "Long scope did not start");
    cpu->EndFrame(100, VansCpuProfiler::NowNs());
    std::vector<ProfileEvent> events; std::vector<ProfileTrack> tracks; std::vector<VansProfileGap> gaps;
    cpu->DrainTrace(events, tracks, gaps);
    Require(events.size() == 1 && (events[0].flags & ProfileEventFlagOpen), "Open interval is missing");
    const auto longId = events[0].eventId;
    Require(cpu->CollectReadyFrame(100, *frame), "Long scope still pins an old frame slot");
    for (uint64_t index = 101; index <= 120; ++index)
    {
        cpu->BeginFrame(index, VansCpuProfiler::NowNs());
        if (index == 115) { Require(cpu->Push("Cross-frame child", ProfileCategory::Physics), "Child missing"); cpu->Pop(); }
        cpu->EndFrame(index, VansCpuProfiler::NowNs());
        Require(cpu->CollectReadyFrame(index, *frame), "Multi-frame scope prevented bounded metadata reuse");
    }
    cpu->Pop(); cpu->DrainTrace(events, tracks, gaps);
    const auto child = std::find_if(events.begin(), events.end(), [](const auto& event) { return std::strcmp(event.name, "Cross-frame child") == 0; });
    const auto parent = std::find_if(events.begin(), events.end(), [&](const auto& event) { return event.eventId == longId; });
    Require(child != events.end() && parent != events.end() && child->parentEventId == longId &&
        child->logicalFrameIndex == 100 && parent->endUs >= child->endUs, "Cross-frame parent/context was reassigned to execution frame");
    Require(cpu->Push("Pause ancestor", ProfileCategory::Other), "Pause scope missing");
    cpu->SetRecording(false); cpu->DrainTrace(events, tracks, gaps);
    const auto stopped = events.back();
    Require((stopped.flags & ProfileEventFlagTruncated) != 0, "Capture stop did not truncate open scope");
    cpu->SetRecording(true);
    Require(cpu->Push("Resume root", ProfileCategory::Other), "Resume scope missing");
    cpu->Pop(); cpu->Pop(); cpu->DrainTrace(events, tracks, gaps);
    Require(events.size() == 1 && events[0].parentEventId == 0 && events[0].captureId != stopped.captureId,
        "Resume created a false parent or bridged the pause interval");
    for (unsigned depth = 0; depth < 64; ++depth) Require(cpu->Push("Recursive", ProfileCategory::Other), "Recursion lost an in-budget scope");
    Require(!cpu->Push("Over depth", ProfileCategory::Other), "Depth cap is not enforced");
    for (unsigned depth = 0; depth < 64; ++depth) cpu->Pop();
    cpu->DrainTrace(events, tracks, gaps);
    Require(events.size() == 64 && gaps.size() == 1 && gaps[0].count == 1, "Recursion/depth loss marker mismatch");
    std::set<uint64_t> parentIds;
    for (const auto& event : events) parentIds.insert(event.eventId);
    for (const auto& event : events) if (event.depth) Require(parentIds.count(event.parentEventId) != 0, "Recursive parent identity missing");
    cpu->SetRecording(false);
}

void CheckConcurrentCaptureEpochs()
{
    auto cpu = std::make_unique<VansCpuProfiler>();
    struct VansCaptureInterval { uint64_t id; double beginUs, endUs; };
    std::vector<VansCaptureInterval> intervals;
    std::atomic_bool run{true};
    std::promise<void> registered;
    std::thread worker([&]
    {
        cpu->RegisterCurrentThread("Epoch stress"); registered.set_value();
        while (run.load(std::memory_order_acquire))
            if (cpu->Push("Epoch scope", ProfileCategory::Other)) cpu->Pop();
    });
    registered.get_future().wait();
    for (unsigned index = 0; index < 128; ++index)
    {
        const double begin = VansCpuProfiler::NowNs() / 1000.0;
        cpu->SetRecording(true); const auto id = cpu->GetCaptureId();
        if (index == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::yield();
        for (unsigned spin = 0; spin < 500; ++spin) std::atomic_signal_fence(std::memory_order_seq_cst);
        cpu->SetRecording(false);
        intervals.push_back({id, begin, VansCpuProfiler::NowNs() / 1000.0});
        std::this_thread::yield();
    }
    run.store(false, std::memory_order_release); worker.join();
    std::vector<ProfileEvent> events; std::vector<ProfileTrack> tracks; std::vector<VansProfileGap> gaps;
    cpu->DrainTrace(events, tracks, gaps);
    Require(!events.empty(), "Capture epoch stress observed no real scopes");
    for (const auto& event : events)
    {
        const auto interval = std::find_if(intervals.begin(), intervals.end(), [&](const auto& value) { return value.id == event.captureId; });
        Require(interval != intervals.end() && event.startUs >= interval->beginUs && event.endUs <= interval->endUs,
            "A scope crossed a pause and was assigned to the resumed capture epoch");
    }
}

void CheckConcurrentTraceSnapshots()
{
    auto cpu = std::make_unique<VansCpuProfiler>();
    cpu->SetRecording(true);
    std::atomic_bool running{true};
    std::atomic_bool releaseInitial{false};
    std::atomic_uint ready{0};
    std::vector<std::thread> workers;
    for (unsigned index = 0; index < 4; ++index) workers.emplace_back([&]
    {
        cpu->RegisterCurrentThread("Snapshot stress");
        const bool initial = cpu->Push("Initial open snapshot", ProfileCategory::Other);
        ready.fetch_add(1, std::memory_order_release);
        while (!releaseInitial.load(std::memory_order_acquire)) std::this_thread::yield();
        if (initial) cpu->Pop();
        while (running.load(std::memory_order_acquire))
        {
            if (cpu->Push("Open snapshot parent", ProfileCategory::Other))
            {
                std::this_thread::yield();
                if (cpu->Push("Open snapshot child", ProfileCategory::Other))
                { std::this_thread::yield(); cpu->Pop(); }
                cpu->Pop();
            }
        }
    });
    std::vector<ProfileEvent> events; std::vector<ProfileTrack> tracks; std::vector<VansProfileGap> gaps;
    bool valid = true, observedOpen = false;
    while (ready.load(std::memory_order_acquire) != 4) std::this_thread::yield();
    for (unsigned iteration = 0; iteration < 512; ++iteration)
    {
        cpu->DrainTrace(events, tracks, gaps);
        releaseInitial.store(true, std::memory_order_release);
        for (const auto& event : events)
        {
            valid = valid && event.startUs <= event.endUs;
            observedOpen = observedOpen || (event.flags & ProfileEventFlagOpen) != 0;
        }
        std::this_thread::yield();
    }
    running.store(false, std::memory_order_release);
    for (auto& worker : workers) worker.join();
    cpu->SetRecording(false);
    Require(observedOpen, "Concurrent snapshot test observed no live scopes");
    Require(valid, "Concurrent collection ended an open scope before its start");
}

void CheckParallelAndThreadLifetime()
{
    auto& profiler = VansProfiler::Get();
    profiler.SetPaused(false); profiler.SetCaptureEnabled(true); profiler.BeginFrame();
    const auto frameIndex = profiler.GetActiveFrameIndex();
    std::promise<void> enteredA, enteredB, release;
    auto gate = release.get_future().share();
    auto run = [&](std::promise<void>& entered, const char* name)
    {
        profiler.RegisterCurrentThread(name);
        VansCpuProfiler::Get().BindTraceContext(frameIndex, 0);
        { VansCpuScopeTimer scope(name, ProfileCategory::Other); entered.set_value(); gate.wait(); }
        VansCpuProfiler::Get().BindTraceContext(UINT64_MAX, 0);
        { VansCpuScopeTimer background("Independent background", ProfileCategory::Other); }
    };
    std::thread a(run, std::ref(enteredA), "Parallel A");
    std::thread b(run, std::ref(enteredB), "Parallel B");
    enteredA.get_future().wait(); enteredB.get_future().wait();
    { VansCpuScopeTimer main("Main overlap", ProfileCategory::Other); }
    release.set_value(); a.join(); b.join();
    { VansCpuScopeTimer serial("Serial A", ProfileCategory::Other); }
    { VansCpuScopeTimer serial("Serial B", ProfileCategory::Other); }
    { VansCpuScopeTimer sleep("Annotated sleep", ProfileCategory::Wait, ProfileEventFlagWait); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    profiler.EndFrame(); profiler.BeginFrame();
    auto frame = std::make_unique<ProfileFrame>(); profiler.BuildFrameSnapshot(frameIndex, *frame);
    const auto find = [&](const char* name) -> const ProfileEvent&
    {
        for (uint32_t i = 0; i < frame->eventCount; ++i) if (std::strcmp(frame->events[i].name, name) == 0) return frame->events[i];
        throw std::runtime_error("Missing barrier-controlled overlap event");
    };
    const auto first = find("Parallel A"), second = find("Parallel B"), main = find("Main overlap");
    Require(find("Serial A").endUs <= find("Serial B").startUs, "Known serial scopes overlap");
    Require((find("Annotated sleep").flags & ProfileEventFlagWait) && find("Annotated sleep").endUs - find("Annotated sleep").startUs >= 500, "Annotated sleep became compute or lost elapsed time");
    Require(first.startUs <= main.startUs && first.endUs >= main.endUs && second.startUs <= main.startUs && second.endUs >= main.endUs,
        "Known parallel intervals lost absolute overlap");
    for (const auto& event : profiler.GetTrace().events)
        if (std::strcmp(event.name, "Independent background") == 0) Require(event.logicalFrameIndex == UINT64_MAX, "Unbound background scope guessed the current Main frame");
    Require(first.trackId != second.trackId && first.eventId != second.eventId && first.logicalFrameIndex == frameIndex,
        "Thread/event identity collision");
    std::set<uint32_t> identities{first.trackId, second.trackId};
    // Windows 可重用 TID；同名线程实例始终具有不同 track 身份。
    for (int i = 0; i < 80; ++i)
    {
        std::thread worker([&] { profiler.RegisterCurrentThread("Reused name"); VansCpuScopeTimer scope("Reused thread", ProfileCategory::Other); });
        worker.join(); profiler.EndFrame(); profiler.BeginFrame();
        const auto& trace = profiler.GetTrace();
        const auto latest = std::find_if(trace.events.rbegin(), trace.events.rend(), [](const auto& event) { return std::strcmp(event.name, "Reused thread") == 0; });
        Require(latest != trace.events.rend() && identities.insert(latest->trackId).second, "Exited/TID-reused thread overwrote an existing track");
    }
    Require(identities.size() == 82, "Thread lifetime capture exhausted old track slots");
    profiler.EndFrame(); profiler.SetCaptureEnabled(false);
}

void CheckPipelineGpuAndFlow()
{
    auto& profiler = VansProfiler::Get();
    profiler.SetPaused(false); profiler.SetCaptureEnabled(true); profiler.BeginFrame();
    const auto renderFrame = profiler.GetActiveFrameIndex();
    profiler.MarkCurrentFrameHasRender();
    std::promise<void> rtEntered, release;
    auto gate = release.get_future().share();
    std::thread rt([&]
    {
        profiler.RegisterCurrentThread("Trace Render");
        VansCpuProfiler::Get().BindCurrentThreadToFrame(renderFrame);
        { VansCpuScopeTimer work("Render N", ProfileCategory::Frame); rtEntered.set_value(); gate.wait(); }
        VansCpuProfiler::Get().EndRenderFrame(renderFrame);
    });
    rtEntered.get_future().wait(); profiler.EndFrame(); profiler.BeginFrame();
    const auto mainFrame = profiler.GetActiveFrameIndex();
    { VansCpuScopeTimer work("Main N+1", ProfileCategory::Frame); }
    release.set_value(); rt.join(); profiler.EndFrame(); profiler.BeginFrame();
    auto snapshot = std::make_unique<ProfileFrame>(); profiler.BuildFrameSnapshot(renderFrame, *snapshot);
    Require(snapshot->frameIndex == renderFrame && snapshot->gpuStatus == VansProfileGpuStatus::Pending && snapshot->eventCount != 0,
        "CPU frame publication still waits for GPU");
    ProfileEvent render, main;
    for (const auto& event : profiler.GetTrace().events)
    { if (std::strcmp(event.name, "Render N") == 0) render = event; if (std::strcmp(event.name, "Main N+1") == 0) main = event; }
    Require(render.logicalFrameIndex == renderFrame && main.logicalFrameIndex == mainFrame && render.startUs <= main.startUs && render.endUs >= main.endUs,
        "Main N+1 / Render N overlap lost logical or physical identity");
    VansGpuResolvedFrame gpu; gpu.frameIndex = renderFrame; gpu.status = VansProfileGpuStatus::Complete;
    gpu.eventCount = gpu.laneEventCount[0] = 1; gpu.durationUs = 10;
    gpu.events[0].eventId = 1; gpu.events[0].trackId = 1; gpu.events[0].endUs = 10;
    gpu.events[0].flags = ProfileEventFlagGpu; std::strcpy(gpu.events[0].name, "Independent GPU");
    profiler.SubmitGpuFrame(gpu); profiler.EndFrame(); profiler.BeginFrame();
    profiler.BuildFrameSnapshot(renderFrame, *snapshot);
    Require(snapshot->gpuStatus == VansProfileGpuStatus::Complete && !snapshot->cpuGpuTimelineCorrelated, "Late GPU did not update retained logical frame");
    bool independent = false;
    for (uint32_t i = 0; i < snapshot->eventCount; ++i) if (snapshot->events[i].flags & ProfileEventFlagGpu)
        independent = snapshot->events[i].clockDomain == VansProfileClockDomain::GpuDevice && snapshot->events[i].clockId != 0;
    Require(independent, "Uncalibrated GPU was fabricated on Host timeline");
    const auto firstGpuCount = snapshot->eventCount;
    profiler.SubmitGpuFrame(gpu); profiler.EndFrame(); profiler.BeginFrame(); profiler.BuildFrameSnapshot(renderFrame, *snapshot);
    Require(snapshot->eventCount == firstGpuCount, "Duplicate GPU delivery changed stable event identity/population");
    // Query 不可用和失败均要明确终态。
    profiler.EndFrame(); profiler.BeginFrame(); const auto unavailable = profiler.GetActiveFrameIndex();
    profiler.MarkCurrentFrameHasRender(); profiler.BeginRenderFrame(unavailable); profiler.EndRenderFrame(unavailable, false);
    profiler.EndFrame(); profiler.BeginFrame(); profiler.BuildFrameSnapshot(unavailable, *snapshot);
    Require(snapshot->gpuStatus == VansProfileGpuStatus::Unavailable, "Uninitialized GPU leaves CPU frame pending forever");
    VansGpuResolvedFrame failed; failed.frameIndex = unavailable; failed.status = VansProfileGpuStatus::Failed;
    failed.overflow = true; failed.droppedEvents = 3; profiler.SubmitGpuFrame(failed);
    profiler.EndFrame(); profiler.BeginFrame(); profiler.BuildFrameSnapshot(unavailable, *snapshot);
    Require(snapshot->gpuStatus == VansProfileGpuStatus::Failed && snapshot->droppedGpuEvents == 3,
        "Failed GPU was reported as complete/zero or lost its distinct reason");
    VansJobSystem jobs; jobs.Initialize(2);
    std::promise<void> jobStarted, jobRelease; auto jobGate = jobRelease.get_future().share();
    const auto submitFrame = profiler.GetActiveFrameIndex();
    const auto group = jobs.QueueJobGroup({[&] { jobStarted.set_value(); jobGate.wait(); }});
    jobStarted.get_future().wait(); profiler.EndFrame(); profiler.BeginFrame(); jobRelease.set_value(); group->Wait();
    std::promise<void> outerEntered, outerRelease;
    auto outerGate = outerRelease.get_future().share(); std::atomic<uint64_t> childFlow{0};
    const auto nestedSubmitFrame = profiler.GetActiveFrameIndex();
    const auto outerGroup = jobs.QueueJobGroup({[&]
    {
        outerEntered.set_value(); outerGate.wait();
        const auto child = jobs.QueueJobGroup({[] {}}); childFlow.store(child->GetProfileFlowId()); child->Wait();
    }});
    outerEntered.get_future().wait(); profiler.EndFrame(); profiler.BeginFrame(); outerRelease.set_value(); outerGroup->Wait();
    jobs.Shutdown(); profiler.EndFrame(); profiler.BeginFrame();
    bool nestedWait = false;
    for (const auto& event : profiler.GetTrace().events)
        if (event.flowId == childFlow.load() && std::strcmp(event.name, "JobSystem::GroupWait") == 0)
            nestedWait = event.logicalFrameIndex == nestedSubmitFrame;
    Require(nestedWait, "Worker dependency wait inherited the unrelated current Main frame");
    unsigned submit = 0, execute = 0, wait = 0;
    for (const auto& event : profiler.GetTrace().events)
        if (event.flowId == group->GetProfileFlowId() || event.groupFlowId == group->GetProfileFlowId())
        {
            if (std::strcmp(event.name, "JobSystem::Submit") == 0) { ++submit; Require(event.logicalFrameIndex == submitFrame, "Submit frame lost"); }
            if (std::strcmp(event.name, "JobSystem::Execute") == 0) { ++execute; Require(event.logicalFrameIndex == submitFrame, "Execution inherited current Main frame instead of submit context"); }
            if (std::strcmp(event.name, "JobSystem::GroupWait") == 0) { ++wait; Require(event.flags & ProfileEventFlagWait, "Group wait marked as compute"); }
        }
    Require(submit == 1 && execute == 1 && wait == 1, "Submit/execute/dependency flow missing");
    profiler.EndFrame(); profiler.SetCaptureEnabled(false);
}

void CheckStableCaptureDiscontinuity()
{
    VansProfileCapture capture;
    VansProfileCapture::Settings settings; settings.windowFrames = 2; settings.stableWindows = 2;
    settings.measurementFrames = 3; settings.minimumWindowSeconds = 0;
    capture.Start(settings, 10);
    auto frame = std::make_unique<ProfileFrame>(); frame->gpuStatus = VansProfileGpuStatus::Complete;
    frame->mainWorkUs = 1000; frame->gpuDurationUs = 800;
    frame->eventCount = 1; frame->events[0].flags = ProfileEventFlagGpu; frame->events[0].endUs = 800;
    for (uint64_t index = 10; index <= 14; ++index) { frame->frameIndex = index; capture.Observe(*frame, double(index)); }
    Require(capture.GetPhase() == VansProfileCapture::Phase::Measuring && capture.GetSamples().size() == 1,
        "Synthetic stability setup failed");
    capture.BreakContinuity(20);
    Require(capture.GetPhase() == VansProfileCapture::Phase::Settling && capture.GetSamples().empty() &&
        capture.GetDiscardedMeasurementSamples() == 1 && capture.GetNextFrameIndex() == 20,
        "Pause/disable retained an invalid stable measurement across a capture gap");
    frame->frameIndex = 15; capture.Observe(*frame, 15);
    Require(capture.GetNextFrameIndex() == 20, "Old in-flight results entered a resumed stable capture");

    settings.stableWindows = 0;
    settings.requireStableMeasurement = false;
    capture.Start(settings, 30);
    frame->frameIndex = 30;
    capture.Observe(*frame, 30);
    capture.BreakContinuity(32);
    Require(capture.GetPhase() == VansProfileCapture::Phase::Measuring && capture.GetSamples().empty(),
        "Fixed-window capture must restart measuring after a discontinuity");
    for (uint64_t index = 32; index <= 34; ++index)
    {
        frame->frameIndex = index;
        frame->mainWorkUs = index == 33 ? 4000 : 1000;
        capture.Observe(*frame, double(index));
    }
    Require(capture.GetPhase() == VansProfileCapture::Phase::Complete && capture.GetStableWindows() == 0 &&
        capture.GetSamples().size() == 3 && capture.GetSamples()[1].cpuUs == 4000,
        "Fixed-window capture discarded a valid frame-time spike");
}

void CheckCollectionOverhead()
{
    auto& profiler = VansProfiler::Get(); profiler.SetCaptureEnabled(false);
    constexpr unsigned count = 50000;
    const auto disabledStart = std::chrono::steady_clock::now();
    for (unsigned index = 0; index < count; ++index) { VansCpuScopeTimer scope("Closed collector", ProfileCategory::Other); }
    const double disabledNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - disabledStart).count() / count;
    auto cpu = std::make_unique<VansCpuProfiler>(); cpu->SetRecording(true); cpu->RegisterCurrentThread("Collection benchmark");
    std::vector<ProfileEvent> events; std::vector<ProfileTrack> tracks; std::vector<VansProfileGap> gaps;
    uint64_t drained = 0; double drainUs = 0; unsigned drains = 0;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned index = 0; index < count; ++index)
    {
        Require(cpu->Push("Enabled collector", ProfileCategory::Other), "Enabled benchmark scope missing"); cpu->Pop();
        if (index % 512 == 511 || index + 1 == count)
        {
            const auto before = std::chrono::steady_clock::now(); cpu->DrainTrace(events, tracks, gaps);
            drainUs += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - before).count(); ++drains;
            Require(gaps.empty(), "Collection benchmark lost events"); drained += events.size();
        }
    }
    const double enabledNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / count;
    Require(drained == count, "Collection benchmark timed an inactive/missing path"); cpu->SetRecording(false);
    std::cout << "[ProfilerCollectionBenchmark] " << nlohmann::json{{"scopeCount", count}, {"disabledRaiiNs", disabledNs},
        {"enabledPushPopAndAmortizedDrainNs", enabledNs}, {"drainBatchSize", 512}, {"drainMeanUs", drainUs / drains},
        {"scope", "CPU collector only; coordinator and ImGui costs are measured separately in the normal Editor trace"}}.dump() << '\n';
}

void CheckCapacityAndExport()
{
    auto local = std::make_unique<VansCpuProfiler>();
    local->RegisterCurrentThread("Overflow"); local->BeginFrame(1000, VansCpuProfiler::NowNs());
    for (unsigned i = 0; i < ProfileFrame::MAX_EVENTS + 17; ++i)
    { Require(local->Push("Overflow", ProfileCategory::Other), "Unexpected scope stack rejection"); local->Pop(); }
    local->EndFrame(1000, VansCpuProfiler::NowNs());
    std::vector<ProfileEvent> events; std::vector<ProfileTrack> tracks; std::vector<VansProfileGap> gaps;
    local->DrainTrace(events, tracks, gaps);
    Require(events.size() == ProfileFrame::MAX_EVENTS && gaps.size() == 1 && gaps[0].count == 17,
        "CPU overflow silently lost its range/count");
    for (uint64_t i = 1001; i < 1010; ++i)
    { local->BeginFrame(i, VansCpuProfiler::NowNs()); local->MarkFrameHasRender(i); local->EndFrame(i, VansCpuProfiler::NowNs()); }
    local->DrainTrace(events, tracks, gaps);
    Require(!gaps.empty() && gaps[0].reason == VansProfileGapReason::CpuFrames, "Frame metadata overflow silently replaced a slot");
    local->SetRecording(false);
    auto& profiler = VansProfiler::Get(); profiler.SetPaused(false); profiler.SetCaptureEnabled(true);
    profiler.BeginFrame();
    const auto longFrame = profiler.GetActiveFrameIndex();
    std::promise<void> entered, release;
    auto gate = release.get_future();
    std::thread worker([&]
    {
        VansCpuProfiler::Get().BindTraceContext(longFrame, 0);
        VansCpuScopeTimer scope("Survives history eviction", ProfileCategory::Other);
        entered.set_value();
        gate.wait();
    });
    entered.get_future().wait();
    profiler.EndFrame();
    for (unsigned frame = 0; frame < 140; ++frame)
    {
        profiler.BeginFrame();
        for (unsigned event = 0; event < 1100; ++event) { VansCpuScopeTimer scope("History bound", ProfileCategory::Other); }
        profiler.EndFrame();
    }
    profiler.BeginFrame(); profiler.EndFrame();
    const auto& trace = profiler.GetTrace();
    auto window = std::make_unique<ProfileFrame>();
    double end = 0; for (const auto& event : trace.events) if (event.clockDomain == VansProfileClockDomain::Host) end = std::max(end, event.endUs);
    profiler.BuildWindowSnapshot(trace.retainedStartNs / 1000.0 + 1.0, end + 1, *window);
    const bool validWindow = window->eventCount > ProfileFrame::MAX_EVENTS && !window->overflow;
    const auto findLong = [](const ProfileFrame& frame) {
        return std::find_if(frame.events.begin(), frame.events.begin() + frame.eventCount,
            [](const auto& event) { return std::strcmp(event.name, "Survives history eviction") == 0; });
    };
    const auto open = findLong(*window);
    const bool foundOpen = open != window->events.begin() + window->eventCount && (open->flags & ProfileEventFlagOpen);
    const auto longId = foundOpen ? open->eventId : 0;
    const auto openEnd = foundOpen ? open->endUs : end;
    release.set_value();
    worker.join();
    Require(trace.evictedEvents > 0 && trace.GetStorageBytes() <= VansProfileTrace::BYTE_LIMIT && trace.events.size() <= VansProfileTrace::EVENT_LIMIT,
        "Continuous trace exceeded byte/event cap or hid eviction");
    Require(validWindow, "Multi-frame UI projection still uses a single-frame event cap");
    Require(foundOpen, "History eviction hid a live interval from the host projection");
    profiler.BeginFrame(); profiler.EndFrame();
    const auto closedEnd = VansCpuProfiler::NowNs() / 1000.0;
    profiler.BuildWindowSnapshot(openEnd, closedEnd, *window);
    const auto closed = findLong(*window);
    Require(closed != window->events.begin() + window->eventCount && closed->eventId == longId &&
        !(closed->flags & ProfileEventFlagOpen) && closed->endUs >= openEnd,
        "Closing a retained scope lost its identity or its updated host interval");
    profiler.BuildFrameSnapshot(longFrame, *window);
    Require(findLong(*window) != window->events.begin() + window->eventCount,
        "Closing a retained scope lost its original logical frame");
    for (uint64_t i = 0; i < 20; ++i)
    { VansGpuResolvedFrame gpu; gpu.frameIndex = 90000 + i; gpu.status = VansProfileGpuStatus::Failed; profiler.SubmitGpuFrame(gpu); }
    profiler.BeginFrame(); profiler.EndFrame();
    Require(std::any_of(trace.gaps.begin(), trace.gaps.end(), [](const auto& gap) { return gap.reason == VansProfileGapReason::GpuResults; }),
        "GPU result queue overwrite is invisible");
    const auto directory = std::filesystem::temp_directory_path() / ("ForestTrace_" + std::to_string(VansCpuProfiler::NowNs()));
    profiler.DumpTraceJson(directory.string().c_str());
    nlohmann::json exported; { std::ifstream input(directory / "profiler_trace.json"); input >> exported; }
    std::filesystem::remove_all(directory);
    Require(exported.at("events").size() == trace.events.size() && exported.at("frames").size() == trace.frames.size(),
        "Export and UI history have different event/frame populations");
    std::set<uint64_t> unique;
    for (size_t i = 0; i < trace.events.size(); ++i)
    {
        const auto& event = trace.events[i]; const auto& json = exported.at("events").at(i);
        Require(unique.insert(event.eventId).second && json.at("eventId") == event.eventId &&
            json.at("parentEventId") == event.parentEventId && (event.logicalFrameIndex == UINT64_MAX ? json.at("logicalFrameIndex").is_null() : json.at("logicalFrameIndex") == event.logicalFrameIndex) &&
            json.at("startUs").get<double>() == event.startUs && json.at("endUs").get<double>() == event.endUs,
            "Export changed canonical interval or stable identity");
    }
    profiler.SetCaptureEnabled(false);
}
#endif
}

bool RunProfilerTraceContractTests()
{
#if VANS_PROFILER_ENABLED
    try
    {
        CheckIntervalOracle(); CheckLongScopesAndPause(); CheckConcurrentCaptureEpochs(); CheckConcurrentTraceSnapshots(); CheckParallelAndThreadLifetime();
        CheckPipelineGpuAndFlow(); CheckStableCaptureDiscontinuity(); CheckCollectionOverhead(); CheckCapacityAndExport();
        std::cout << "Profiler trace contract PASS: independent interval oracle, exact projection, long scopes, pause, parallel barriers, thread lifetime, pipeline, GPU states, flow, bounds and canonical export\n";
    }
    catch (const std::exception& error) { std::cerr << "Profiler trace contract failed: " << error.what() << '\n'; return false; }
#endif
    return true;
}
