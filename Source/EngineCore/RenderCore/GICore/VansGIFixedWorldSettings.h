#pragma once
#include "VansGIProbeTraceSettings.h"
#include <cmath>
#include <cstdint>

namespace VansGraphics
{
    // 位置层级与光照驻留预算互相独立。层数包含最细层，最大间距由此唯一派生。
    struct VansGIFixedWorldSettings
    {
        float minProbeSpacing = 0.5f;
        uint32_t levelCount = 4;
        uint32_t residentPoolMiB = 512;
        GIProbeTraceSettings trace;
        float normalBias = 0.25f;
        float skyTraceMaxDistance = 0.0f;
        float MaximumProbeSpacing() const
        { return std::ldexp(minProbeSpacing, static_cast<int>(levelCount) - 1); }
        bool IsValid() const
        {
            return std::isfinite(minProbeSpacing) && minProbeSpacing >= 0.001f &&
                levelCount >= 1 && levelCount <= 8 && std::isfinite(MaximumProbeSpacing()) &&
                residentPoolMiB >= 1 && residentPoolMiB <= 16384 && GIProbeTraceSettingsValid(trace) &&
                std::isfinite(normalBias) && normalBias >= 0.f &&
                std::isfinite(skyTraceMaxDistance) && skyTraceMaxDistance >= 0.f;
        }
        bool operator==(const VansGIFixedWorldSettings& right) const
        {
            return minProbeSpacing == right.minProbeSpacing && levelCount == right.levelCount &&
                residentPoolMiB == right.residentPoolMiB && GIProbeTraceSettingsEqual(trace,right.trace) &&
                normalBias == right.normalBias && skyTraceMaxDistance == right.skyTraceMaxDistance;
        }
        bool operator!=(const VansGIFixedWorldSettings& right) const { return !(*this == right); }
    };
}
