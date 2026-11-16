#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace VansGraphics
{
    struct VansSkyLightingFrame
    {
        float intensity = 1.0f;
        float radianceScale = 1.0f;
        std::uint64_t contentIdentity = 0;
    };
    inline VansSkyLightingFrame BuildSkyLightingFrame(float intensity, bool enabled)
    {
        intensity = std::isfinite(intensity) ? std::max(intensity, 0.0f) : 1.0f;
        return { intensity, enabled ? intensity : 0.0f };
    }
}
