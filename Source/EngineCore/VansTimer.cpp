#include "VansTimer.h"
#include "Util/VansLog.h"

std::chrono::time_point<VansGraphics::VansTimer::Clock> VansGraphics::VansTimer::m_LastFrameTime = VansGraphics::VansTimer::Clock::now();

double VansGraphics::VansTimer::m_RealDeltaTime = 0.0;

double VansGraphics::VansTimer::m_FrameTime = 0.0;

double VansGraphics::VansTimer::m_LastFrameDelta = 0.0;

double VansGraphics::VansTimer::m_PhysicsDeltaTime = 1.0 / 60.0;

bool VansGraphics::VansTimer::m_IsInitialized = false;

// 默认冻结：场景加载完成后处于编辑模式，时间不推进
bool VansGraphics::VansTimer::m_IsPaused = true;

void VansGraphics::VansTimer::Update(double gapLimit)
{
    const auto currentTime = Clock::now();

    const std::chrono::duration<double> realDelta = currentTime - m_LastFrameTime;
    // Only the player supplies a discontinuity threshold. Never replay sleep as gameplay.
    m_RealDeltaTime = gapLimit > 0 && realDelta.count() > gapLimit ? 0.0 : realDelta.count();
    m_LastFrameTime = currentTime;

    // 时间被冻结时（编辑/暂停状态），delta 归零并刷新基准时间点
    // 刷新基准点是为了防止恢复后出现一个巨大的跳帧 delta
    m_LastFrameDelta = m_IsPaused || !m_IsInitialized ? 0.0 : m_RealDeltaTime;
    if (!m_IsPaused) m_IsInitialized = true;
    m_FrameTime += m_LastFrameDelta;
}

void VansGraphics::VansTimer::Reset()
{
    // Reset game time while keeping the wall-clock interval continuous.
    m_FrameTime = 0.0;
    m_LastFrameDelta = 0.0;
    m_IsInitialized = false;
}

double VansGraphics::VansTimer::GetDeltaTime()
{
    return m_LastFrameDelta;
}

double VansGraphics::VansTimer::GetRealDeltaTime()
{
    return m_RealDeltaTime;
}

double VansGraphics::VansTimer::GetFrameTime()
{
    return m_FrameTime;
}

double VansGraphics::VansTimer::GetPhysicsDeltaTime()
{
    return m_PhysicsDeltaTime;
}

void VansGraphics::VansTimer::SetTimePaused(bool paused)
{
    if (m_IsPaused == paused)
        return;
    m_IsPaused = paused;
    // 场景加载会阻塞主循环，暂停期间不保证调用 Update。
    // 在状态边界重建计时基准，恢复后的首帧不能包含加载/暂停耗时。
    m_LastFrameTime = Clock::now();
    m_LastFrameDelta = 0.0;
}

bool VansGraphics::VansTimer::IsTimePaused()
{
    return m_IsPaused;
}

void VansGraphics::VansTimer::SetPhysicsDeltaTime(double deltaTime)
{
    if (deltaTime <= 0.0)
    {
        VANS_LOG_WARN("[VansTimer] Ignore invalid physics delta time: " << deltaTime);
        return;
    }

    m_PhysicsDeltaTime = deltaTime;
}
