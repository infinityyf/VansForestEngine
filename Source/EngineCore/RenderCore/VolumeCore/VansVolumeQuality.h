#pragma once
#include <cstdint>

namespace VansGraphics
{
enum class VansVolumeResolution : std::uint8_t { Ultra, High, Medium, Low };

struct VansSparseVolumeQuality
{
    VansVolumeResolution resolution = VansVolumeResolution::Ultra;
    bool temporalReconstruction = false;
    float historyWeight = .35f;
    float edgeThreshold = .06f;
    float shadowStepVoxels = 0.f; // Zero inherits the authored march step.
    bool adaptiveSampling = false;

    constexpr bool AllowsAdaptiveSampling() const
    {
        return !temporalReconstruction &&
            (resolution == VansVolumeResolution::High || resolution == VansVolumeResolution::Medium);
    }

    constexpr bool Valid() const
    {
        return resolution <= VansVolumeResolution::Low &&
            historyWeight >= 0.f && historyWeight <= .5f &&
            edgeThreshold >= .001f && edgeThreshold <= 1.f &&
            (shadowStepVoxels == 0.f || (shadowStepVoxels >= .25f && shadowStepVoxels <= 4.f));
    }
    constexpr std::uint32_t Scaled(std::uint32_t size) const
    {
        const auto quarters = 4u - static_cast<std::uint32_t>(resolution);
        return static_cast<std::uint32_t>((std::uint64_t(size) * quarters + 3u) / 4u);
    }
};
}
