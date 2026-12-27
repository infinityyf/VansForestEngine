#pragma once
#include "../EngineCore/VansTimer.h"

namespace VansGraphics
{
    struct VansReplayTestClock
    {
        static void Tick(double seconds)
        {
            VansTimer::m_RealDeltaTime = seconds;
            VansTimer::m_LastFrameDelta = seconds;
            VansTimer::m_FrameTime += seconds;
            VansTimer::m_IsInitialized = true;
        }
    };
}
