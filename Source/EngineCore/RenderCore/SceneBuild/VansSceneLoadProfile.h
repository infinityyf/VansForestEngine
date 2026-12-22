#pragma once

#include "../VansRenderDiagnostics.h"
#include "../../Util/VansLog.h"
#include <chrono>

namespace VansGraphics
{
    using SceneLoadTime = std::chrono::steady_clock::time_point;

    inline SceneLoadTime SceneLoadStart()
    {
        return kRenderDiagnostics ? std::chrono::steady_clock::now() : SceneLoadTime{};
    }

    inline void LogSceneLoadPhase(const char* phase, SceneLoadTime start)
    {
        if constexpr (kRenderDiagnostics)
        {
            const std::chrono::duration<double, std::milli> elapsed = SceneLoadStart() - start;
            VANS_LOG("[SceneLoadProfile] " << phase << "=" << elapsed.count() << "ms");
        }
    }
}
