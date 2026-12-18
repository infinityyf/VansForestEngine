#include "ProfilerExportContractTests.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/Util/VansLog.h"

#include <nlohmann/json.hpp>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace
{
// 在独占临时目录中验证默认相对路径，离开作用域时先恢复 cwd 再清理。
struct ExportDirectory
{
    std::filesystem::path original = std::filesystem::current_path();
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("ForestProfilerExport_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    ExportDirectory()
    {
        std::filesystem::create_directory(root);
        std::filesystem::current_path(root);
    }
    ~ExportDirectory()
    {
        std::error_code error;
        std::filesystem::current_path(original, error);
        std::filesystem::remove_all(root, error);
    }
};

void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

nlohmann::json ReadJson(const std::filesystem::path& path)
{
    std::ifstream input(path);
    nlohmann::json value;
    input >> value;
    return value;
}

#if VANS_PROFILER_ENABLED
void CheckPresentCadence()
{
    Vans::VansProfileCapture::Settings settings;
    settings.windowFrames = 2;
    settings.stableWindows = 2;
    settings.measurementFrames = 3;
    settings.minimumWindowSeconds = 0.0;
    auto frame = std::make_unique<Vans::ProfileFrame>();
    frame->gpuStatus = Vans::VansProfileGpuStatus::Complete;
    frame->mainWorkUs = 10000.0;
    frame->gpuDurationUs = 8000.0;
    frame->trackCount = frame->eventCount = 1;
    frame->tracks[0].trackId = 1;
    frame->tracks[0].type = Vans::ProfileTrackType::GpuQueue;
    frame->tracks[0].threadId = 1;
    frame->events[0].trackId = 1;
    frame->events[0].flags = Vans::ProfileEventFlagGpu;
    frame->events[0].endUs = 8000.0;
    const std::int64_t times[] = {60000000, 80000000, 100000000, 120000000, 140000000, 180000000, 240000000};
    for (int mode = 0; mode < 4; ++mode)
    {
        Vans::VansProfileCapture capture;
        capture.Start(settings, 100);
        for (unsigned i = 0; i < 7; ++i)
        {
            frame->frameIndex = 100 + i;
            frame->presentCount = (mode == 1 && i == 5) ? 0 : (mode == 2 && i == 5) ? 2 : 1;
            frame->presentQueuedNs = mode == 3 && i == 6 ? times[4] : times[i];
            capture.Observe(*frame, double(i));
        }
        const std::string directory = "present-" + std::to_string(mode);
        Check(capture.DumpJson(directory.c_str()), "present cadence report export");
        const auto report = ReadJson(directory + "/profile_capture.json");
        Check(report.at("accepted").get<bool>(), "synthetic capture should remain timing-stable");
        const auto& timing = report.at("presentQueueTiming");
        if (mode == 0)
        {
            Check(timing.at("comparable").get<bool>() && timing.at("pairCount") == 2 &&
                timing.at("intervalUs").at("mean") == 50000.0 && timing.at("renderedFramesPerSecond") == 20.0,
                "present cadence must use queue timestamps, not CPU/GPU duration or polling time");
        }
        else
            Check(!timing.at("comparable").get<bool>() && !timing.contains("renderedFramesPerSecond"),
                "missing, duplicate or nonmonotonic presents must not produce an FPS claim");
    }
    auto cpu = std::make_unique<Vans::VansCpuProfiler>();
    for (unsigned count = 0; count < 3; ++count)
    {
        const auto index = 500 + count;
        Check(cpu->BeginFrame(index, 1), "present test frame allocation");
        cpu->RecordPresentQueued(); // 没有绑定 RT 帧时不能记到 Main 的活动帧上。
        cpu->MarkFrameHasRender(index);
        cpu->BindCurrentThreadToFrame(index);
        for (unsigned i = 0; i < count; ++i) cpu->RecordPresentQueued();
        cpu->EndRenderFrame(index);
        cpu->EndFrame(index, 2);
        Check(cpu->CollectReadyFrame(index, *frame) && frame->presentCount == count &&
            (count == 0 ? frame->presentQueuedNs == 0 : frame->presentQueuedNs > 0),
            "present timestamps must follow the bound render frame and reset on slot reuse");
    }
    cpu->BeginFrame(503, 1); cpu->MarkFrameHasRender(503); cpu->BindCurrentThreadToFrame(503);
    cpu->RecordPresentQueued(); cpu->EndRenderFrame(503); cpu->EndFrame(503, 2);
    Check(cpu->CollectReadyFrame(503, *frame) && frame->presentIntervalUs == 0,
        "Frame following duplicate presents must not claim a unique cadence");
    cpu->BeginFrame(504, 1); cpu->MarkFrameHasRender(504); cpu->BindCurrentThreadToFrame(504);
    cpu->SetRecording(false); cpu->SetRecording(true); cpu->RecordPresentQueued();
    cpu->EndRenderFrame(504); cpu->EndFrame(504, 2); cpu->CollectReadyFrame(504, *frame);
    cpu->BeginFrame(505, 1); cpu->MarkFrameHasRender(505); cpu->BindCurrentThreadToFrame(505);
    cpu->RecordPresentQueued(); cpu->EndRenderFrame(505); cpu->EndFrame(505, 2);
    Check(cpu->CollectReadyFrame(505, *frame) && frame->presentIntervalUs == 0,
        "A late old-capture present created cadence across a capture boundary");
}
#endif
}

bool RunProfilerExportContractTests()
{
#if VANS_PROFILER_ENABLED
    try
    {
        auto& profiler = Vans::VansProfiler::Get();
        profiler.PrintTimeline();
        ExportDirectory directory;
        Vans::VansProfileCapture capture;
        Check(!capture.DumpJson("inactive") && !std::filesystem::exists("inactive"),
            "inactive capture must not create output");
        capture.Start({}, 50);
        Check(!capture.DumpJson(nullptr) && !capture.DumpJson(""), "capture requires an explicit directory");
        Check(capture.DumpJson("settling"), "active unsettled capture export");
        const auto settling = ReadJson("settling/profile_capture.json");
        Check(!settling.at("accepted").get<bool>() && settling.at("phase") == "settling"
            && settling.at("sampleCount") == 0 && settling.at("firstEligibleFrame") == 50,
            "unsettled report must not claim acceptance");
        std::cout << "[ProfilerExportTrace] " << settling.dump() << '\n';
        { std::ofstream blocker("blocked"); blocker << "original"; }
        Check(!capture.DumpJson("blocked"), "capture rejects a file used as directory");
        profiler.DumpFrameJson("blocked"); // 单帧导出沿用静默 open 失败，不能改成 capture 的错误合同。
        Check(std::filesystem::file_size("blocked") == 8, "failed export must retain the existing file");

        // 入口先于其余 Profiler 契约运行；空快照让默认路径与格式对照可重复。
        Check(profiler.GetTimeline().frameIndex == 0 && profiler.GetTimeline().eventCount == 0,
            "fresh profiler snapshot");
        const auto user = _wgetenv(L"LOCALAPPDATA");
        const std::wstring originalUser = user ? user : L"";
        _wputenv_s(L"LOCALAPPDATA", directory.root.c_str());
        const auto diagnostics = VansLog::Get().DiagnosticsDirectory();
        profiler.DumpFrameJson(nullptr);
        _wputenv_s(L"LOCALAPPDATA", originalUser.c_str());
        Check(diagnostics == directory.root / "ForestEngine/Tools/Diagnostics", "default diagnostics escaped local user data");
        const auto empty = ReadJson(diagnostics / "profiler_frame_000000.json");
        Check(empty.at("events").empty() && empty.at("tracks").empty(), "empty frame export");
        Check(empty.at("gpuDurationUs").is_null() && empty.at("mainWorkUs").is_null(), "Unavailable timing must not be exported as a measured zero");
        Check(empty.at("cpuTimelineOrigin") == "HostMonotonicAbsolute" &&
            empty.at("gpuTimelineOrigin") == "IndependentDeviceDomain" &&
            empty.at("cpuGpuTimelineCorrelated") == false,
            "independent CPU/GPU clock origins are explicit in frame exports");
        std::cout << "[ProfilerExportTrace] " << empty.dump() << '\n';
        profiler.DumpFrameJson("nested/output");
        Check(ReadJson("nested/output/profiler_frame_000000.json") == empty,
            "explicit directory preserves the same payload");
        profiler.PrintTimeline();

        profiler.SetPaused(false);
        profiler.SetCaptureEnabled(true);
        profiler.BeginFrame();
        {
            Vans::VansCpuScopeTimer outer("Export outer", Vans::ProfileCategory::Editor);
            Vans::VansCpuScopeTimer child("Export \"child\"\n", Vans::ProfileCategory::IO);
        }
        profiler.EndFrame();
        profiler.BeginFrame();
        profiler.EndFrame();
        const auto& frame = profiler.GetTimeline();
        Check(frame.eventCount == 2, "real CPU scope snapshot published");
        profiler.DumpFrameJson("live");
        const auto livePath = std::filesystem::directory_iterator("live")->path();
        const auto live = ReadJson(livePath);
        Check(live.at("frameIndex") == frame.frameIndex && live.at("events").size() == 2,
            "published snapshot identity and event count");
        bool escapedNameFound = false;
        for (const auto& event : live.at("events"))
            if (event.at("name") == "Export \"child\"\n")
                escapedNameFound = event.at("category") == "IO" && event.at("parentEventId") != 0;
        Check(escapedNameFound, "quoted/newline name and nested event identity retained");
        profiler.PrintTimeline();
        profiler.SetCaptureEnabled(false);
        capture.Cancel();
        Check(!capture.DumpJson("cancelled") && !std::filesystem::exists("cancelled"),
            "cancelled capture must not create output");

        // 名称按固定字节容量截断；保留现有半个 UTF-8 字符，不偷偷改成 Unicode 截断。
        const std::vector<std::string> names = {
            "", "nested \"scope\"\n", std::string(47, 'a'), std::string(48, 'b'),
            std::string(95, 'c'), std::string(96, 'd'), std::string(94, 'e') + u8"中"
        };
        const auto bytes = [](const char* value)
        {
            return std::vector<unsigned char>(value, value + std::strlen(value));
        };
        profiler.SetCaptureEnabled(true);
        for (size_t index = 0; index <= names.size(); ++index)
        {
            const char* name = index == names.size() ? nullptr : names[index].c_str();
            const std::string expected = name != nullptr ? name : "?";
            profiler.BeginFrame();
            profiler.RegisterCurrentThread(name);
            { Vans::VansCpuScopeTimer scope(name, Vans::ProfileCategory::Other); }
            profiler.EndFrame();
            profiler.BeginFrame();
            profiler.EndFrame();
            const auto& namedFrame = profiler.GetTimeline();
            Check(namedFrame.eventCount == 1, "one named scope published");
            const auto& event = namedFrame.events[0];
            const Vans::ProfileTrack* track = nullptr;
            for (uint32_t slot = 0; slot < namedFrame.trackCount; ++slot)
                if (namedFrame.tracks[slot].trackId == event.trackId) track = &namedFrame.tracks[slot];
            Check(track != nullptr && std::string(track->name) == expected.substr(0, 47)
                && std::string(event.name) == expected.substr(0, 95), "track/scope byte capacity and null name");
#ifdef _WIN32
            Check(track->threadId == GetCurrentThreadId(), "exported profiler track must use its native Windows TID");
#endif
            const nlohmann::json trace = {{"case", index}, {"track", bytes(track->name)},
                {"event", bytes(event.name)}, {"cpuSize", sizeof(Vans::VansCpuProfiler)},
                {"gpuSize", sizeof(Vans::VansGpuProfiler)}, {"frameSize", sizeof(Vans::ProfileFrame)}};
            std::cout << "[ProfilerTextTrace] " << trace.dump() << '\n';
        }
#ifdef _WIN32
        profiler.BeginFrame();
        DWORD workerId=0;
        bool workerNameMatches=false;
        std::thread worker([&]()
        {
            workerId=GetCurrentThreadId();
            profiler.RegisterCurrentThread("Profiler Worker");
            PWSTR description=nullptr;
            const auto result=GetThreadDescription(GetCurrentThread(),&description);
            workerNameMatches=SUCCEEDED(result) && description && std::wstring(description)==L"Profiler Worker";
            if(description) LocalFree(description);
            Vans::VansCpuScopeTimer scope("Profiler Native Identity",Vans::ProfileCategory::Other);
        });
        worker.join();
        profiler.EndFrame(); profiler.BeginFrame(); profiler.EndFrame();
        bool workerTrackMatches=false;
        const auto& nativeTrace=profiler.GetTrace();
        for(const auto& track : nativeTrace.tracks)
            if(std::strcmp(track.name,"Profiler Worker")==0)
                workerTrackMatches=track.threadId==workerId;
        Check(workerNameMatches && workerTrackMatches && workerId!=GetCurrentThreadId(),
            "worker profiler/native thread identity or system thread name differs");
#endif
        profiler.RegisterCurrentThread("ProfilerContract");
#ifdef _WIN32
        PWSTR description=nullptr;
        const auto descriptionResult=GetThreadDescription(GetCurrentThread(),&description);
        const bool renamed=SUCCEEDED(descriptionResult) && description && std::wstring(description)==L"ProfilerContract";
        if(description) LocalFree(description);
        Check(renamed,"re-registering a profiler thread must update its native description");
#endif
        profiler.SetCaptureEnabled(false);
        CheckPresentCadence();
        std::cout << "Profiler export contract PASS: paths, failures, empty/settling reports and live nested scopes\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "Profiler export contract failed: " << error.what() << '\n';
        return false;
    }
#endif
    return true;
}
