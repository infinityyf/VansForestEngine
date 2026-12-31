#pragma once
#include "../../WeatherCore/VansWind.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace VansGraphics
{
inline constexpr float TreeWindWarmupSeconds=.25f;
// 共享缓存内沿骨骼并行；超出缓存/单维调度容量时沿实例并行。
// 矩阵容量与 TreeWind.comp 的 shared 数组保持同一 GPU ABI。
inline bool TreeWindUseCooperative(std::uint32_t bones,std::uint32_t instances)
{ return bones>0 && bones<=256 && instances>0 && instances<=65535; }
inline std::uint32_t TreeWindDispatchGroups(std::uint32_t instances,bool cooperative)
{ return cooperative?instances:(instances+63u)/64u; }

// 植被响应属于渲染消费者；Weather 仍唯一提供环境风，不保存树木材质/频率策略。
struct VansVegetationWindFrame
{
    Vans::VansWindHarmonics gust{};
    glm::vec2 meanVelocity{};
    glm::vec4 directionSpeed{1.f,0.f,0.f,0.f};
    glm::vec4 phase{};      // trunk、branch、leaf rock、leaf ripple 的积分时钟。
    glm::vec4 phaseDelta{}; // 当前帧积分增量，compute 子步在同一连续区间内取样。
};

class VansVegetationWindRuntime
{
public:
    VansVegetationWindFrame Update(const Vans::VansWindSample& wind,float deltaSeconds)
    {
        const glm::dvec3 target(wind.direction[0]*wind.speedMetersPerSecond,0.,wind.direction[2]*wind.speedMetersPerSecond);
        if(!m_Initialized) {
            m_Velocity=target;
            m_Length=wind.turbulenceLengthMeters;
            m_Initialized=true;
        }
        const double dt=std::isfinite(deltaSeconds)&&deltaSeconds>0.f?deltaSeconds:0.;
        // 先平滑气流，再由平均子步速度积分频率；调速不会重算 time * frequency。
        const auto midpoint=target+(m_Velocity-target)*std::exp(-dt/.6*.5);
        m_Velocity=target+(m_Velocity-target)*std::exp(-dt/.6);
        const double speed=glm::length(midpoint),s=speed/(speed+8.);
        const glm::dvec4 rate(.07+.10*speed/(speed+10.),.35+1.10*s,.18+.70*s,.25+1.50*s);
        const auto delta=rate*dt;m_Phase+=delta;
        const auto endSpeed=glm::length(m_Velocity);
        const auto direction=endSpeed>1.e-8?m_Velocity/endSpeed:glm::dvec3(wind.direction[0],0.,wind.direction[2]);
        // Filter the sampling interval, never the accumulated weather displacement.
        if (dt > 0.)
        {
            const double sample = std::min(dt,.2);
            m_Interval = m_Interval > 0. ? m_Interval + (sample-m_Interval)*(1.-std::exp(-sample/.25)) : sample;
        }
        // Rescaling the advected coordinates would instantly move every gust.
        // Fade the perturbation through zero, then switch wavelength without a second field.
        const float step = float(dt / .10);
        if (wind.turbulenceIntensity == 0.f || wind.speedMetersPerSecond == 0.f)
            m_Length = wind.turbulenceLengthMeters;
        if (m_Length != wind.turbulenceLengthMeters)
        {
            m_GustWeight = std::max(0.f,m_GustWeight-step);
            if (m_GustWeight == 0.f) m_Length = wind.turbulenceLengthMeters;
        }
        else m_GustWeight = std::min(1.f,m_GustWeight+step);
        auto sample = wind;
        sample.turbulenceLengthMeters = m_Length;
        sample.turbulenceIntensity *= m_GustWeight;
        return {sample.HorizontalHarmonics(float(m_Interval)), glm::vec2(float(target.x), float(target.z)),
            glm::vec4(glm::vec3(direction),float(endSpeed)),glm::vec4(m_Phase),glm::vec4(delta)};
    }
private:
    glm::dvec3 m_Velocity{};
    glm::dvec4 m_Phase{};
    double m_Interval=0.;
    float m_Length=0.f, m_GustWeight=1.f;
    bool m_Initialized=false;
};
}
