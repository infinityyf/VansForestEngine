#pragma once
#include <algorithm>
#include <cmath>

namespace VansGraphics
{
    inline constexpr float kScreenProbeHardwareTraceMaxDistance = 32.0f;
    inline bool ScreenProbeHardwareTraceDistanceValid(float distance)
    {
        return std::isfinite(distance) && distance >= 0.0f && distance <= kScreenProbeHardwareTraceMaxDistance;
    }

    // Query distance and voxel precision are independent of probe placement.
    struct GIProbeTraceSettings
    {
        float maxDistance = 100.0f;
        float minVoxelSize = 0.0f;
        float scatterMinVoxelSize = 0.0f;
    };
    inline bool GIProbeTraceSettingsValid(const GIProbeTraceSettings& trace)
    {
        return std::isfinite(trace.maxDistance) && trace.maxDistance > 0.f &&
            std::isfinite(trace.minVoxelSize) && trace.minVoxelSize >= 0.f &&
            std::isfinite(trace.scatterMinVoxelSize) && trace.scatterMinVoxelSize >= 0.f;
    }
    inline void NormalizeGIProbeTraceSettings(GIProbeTraceSettings& trace)
    {
        trace.maxDistance = std::isfinite(trace.maxDistance) ? std::max(trace.maxDistance, 0.001f) : 100.0f;
        trace.minVoxelSize = std::isfinite(trace.minVoxelSize) ? std::max(trace.minVoxelSize, 0.0f) : 0.0f;
        trace.scatterMinVoxelSize = std::isfinite(trace.scatterMinVoxelSize) ? std::max(trace.scatterMinVoxelSize, 0.0f) : 0.0f;
    }
    inline bool GIProbeTraceSettingsEqual(const GIProbeTraceSettings& a, const GIProbeTraceSettings& b)
    {
        return a.maxDistance == b.maxDistance && a.minVoxelSize == b.minVoxelSize &&
            a.scatterMinVoxelSize == b.scatterMinVoxelSize;
    }
}
