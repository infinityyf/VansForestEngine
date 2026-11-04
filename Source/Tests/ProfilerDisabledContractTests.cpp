#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/EditorCore/Windows/VansProfilerWindow.h"
#include <filesystem>
#include <iostream>

int main()
{
    static_assert(VANS_PROFILER_ENABLED == 0, "This target must compile the real Profiler sources with collection disabled");
    auto& profiler = Vans::VansProfiler::Get();
    VansGraphics::VansProfilerWindow window;
    profiler.SetCaptureEnabled(true); profiler.SetPaused(false);
    VANS_PROFILE_THREAD("Disabled");
    {
        Vans::VansProfilerFrameScope frame(true);
        VANS_PROFILE_SCOPE("Disabled", Vans::ProfileCategory::Physics);
        VANS_PROFILE_WAIT("Disabled wait");
        profiler.BeginRenderFrame(1); profiler.RecordPresentQueued(); profiler.EndRenderFrame(1, true);
    }
    auto& cpu = Vans::VansCpuProfiler::Get();
    auto& gpu = Vans::VansGpuProfiler::Get();
    if (profiler.IsCaptureEnabled() || profiler.GetActiveFrameIndex() != UINT64_MAX ||
        profiler.GetTimeline().eventCount || !profiler.GetTrace().events.empty() ||
        cpu.Push("Disabled", Vans::ProfileCategory::Other) || gpu.IsInitialized() ||
        gpu.Push(nullptr, "Disabled") || cpu.NowNs() != 0 || Vans::CaptureProfileTask().flowId != 0)
        return 1;
    std::cout << "Profiler disabled contract PASS: real CPU/GPU/export sources compile/link without runtime/Vulkan libraries; no collection, clock reads, query initialization or task flow\n";
    return 0;
}
