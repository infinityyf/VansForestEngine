#pragma once

#include <cstdint>

namespace VansGraphics
{
    struct VansScreenSpacePunctualShadowSettings
    {
        float maxTraceDistance = 12.0f;
        float thickness = 0.10f;
        float normalBias = 0.020f;
        std::uint32_t maxSteps = 64;
        float strength = 0.95f;
    };
}
