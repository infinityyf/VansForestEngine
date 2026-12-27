#pragma once
#include <chrono>

namespace VansGraphics
{
    class VansTimer
    {
    public:
        static void Update(double gapLimit = 0.0);
        static void Reset();

        // Returns the cached per-frame delta. This value is stable for the whole frame.
        static double GetDeltaTime();

        // Unscaled wall-clock delta for rendering systems. Unlike game time, this
        // keeps advancing while the editor is paused.
        static double GetRealDeltaTime();

        static double GetFrameTime();
        static double GetPhysicsDeltaTime();
        static void SetPhysicsDeltaTime(double deltaTime);

        // 编辑器运行控制：冻结/恢复逻辑时间推进
        static void SetTimePaused(bool paused);
        static bool IsTimePaused();

    private:
        // 仅供离屏回放测试给脚本、物理和渲染注入同一帧间隔。
        friend struct VansReplayTestClock;
        using Clock = std::chrono::steady_clock;

        static std::chrono::time_point<Clock> m_LastFrameTime;

        static double m_RealDeltaTime;
        static double m_FrameTime;
        static double m_LastFrameDelta;

        static double m_PhysicsDeltaTime;

        static bool m_IsInitialized;

        // 时间是否被冻结（编辑器暂停/编辑状态下为 true）
        static bool m_IsPaused;
    };
}
