#pragma once
#include "../EngineCore/VansTimer.h"

namespace VansGraphics
{
    struct VansReplayTestClock
    {
        static void Tick(double seconds, bool advanceSimulation = true)
        {
            VansTimer::m_RealDeltaTime = seconds;
            VansTimer::m_LastFrameDelta = advanceSimulation ? seconds : 0.0;
            VansTimer::m_FrameTime += VansTimer::m_LastFrameDelta;
            VansTimer::m_IsInitialized = true;
        }
    };
}
