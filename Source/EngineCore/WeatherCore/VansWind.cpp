#include "VansWind.h"
#include <algorithm>
#include <cmath>

namespace Vans
{
namespace
{
struct Mode { double kx,ky,kz,ax,ay,az,phase; };
constexpr Mode WindModes[] = {
#define VANS_WIND_MODE(index, ...) {__VA_ARGS__},
#include "../../../EngineAssets/Shaders/Weather/WindModes.glsl"
#undef VANS_WIND_MODE
};
static_assert(sizeof(WindModes)/sizeof(Mode) == VansWindHarmonics::Count);
}

VansWindHarmonics VansWindSample::HorizontalHarmonics(float sampleInterval) const
{
    VansWindHarmonics result{};
    if (turbulenceIntensity == 0.f || speedMetersPerSecond == 0.f) return result;
    const double length = turbulenceLengthMeters;
    const auto velocity = VelocityMetersPerSecond();
    const double amplitude = speedMetersPerSecond * turbulenceIntensity / std::sqrt(3.);
    result.inverseLength = float(1. / length);
    for (unsigned i = 0; i < VansWindHarmonics::Count; ++i)
    {
        const auto& m = WindModes[i];
        // Reduce before narrowing to float. Integrating velocity in Weather keeps turns continuous.
        const double cycles = m.phase / 6.283185307179586 -
            (m.kx*advectionMeters[0] + m.ky*advectionMeters[1] + m.kz*advectionMeters[2]) / length;
        result.offset[i] = float(cycles - std::floor(cycles));
        const double step = std::abs(m.kx*velocity[0] + m.kz*velocity[2]) * sampleInterval / length;
        const double t = std::clamp(4.*step - 1., 0., 1.);
        // Fade unresolved waves between a quarter and half a cycle per render sample.
        result.gain[i] = float(amplitude * (1. - t*t*(3.-2.*t)) /
            std::sqrt(m.ax*m.ax + m.ay*m.ay + m.az*m.az));
    }
    return result;
}

bool ValidateWindSettings(const VansWindSettings& settings, std::string& error)
{
    error.clear();
    const double length = std::hypot(double(settings.directionX), double(settings.directionZ));
    if (!std::isfinite(length) || length < 1.0e-6 ||
        !std::isfinite(settings.speedMetersPerSecond) ||
        settings.speedMetersPerSecond < 0.0f || settings.speedMetersPerSecond > 100.0f ||
        !std::isfinite(settings.turbulenceIntensity) || settings.turbulenceIntensity < 0.f || settings.turbulenceIntensity > 1.f ||
        !std::isfinite(settings.turbulenceLengthMeters) || settings.turbulenceLengthMeters < .02f || settings.turbulenceLengthMeters > 10000.f)
    {
        error = "Wind requires finite nonzero XZ direction, speed [0,100] m/s, turbulence [0,1] and length [.02,10000] m";
        return false;
    }
    return true;
}

bool ValidateWindSample(const VansWindSample& sample, std::string& error)
{
    if(!std::isfinite(sample.timeSeconds) || !std::isfinite(sample.direction[1]) || sample.direction[1]!=0.f ||
        !std::isfinite(sample.advectionMeters[0]) || !std::isfinite(sample.advectionMeters[1]) || !std::isfinite(sample.advectionMeters[2]))
    {error="Wind snapshot requires a finite clock and horizontal mean flow";return false;}
    if(std::abs(std::hypot(double(sample.direction[0]),double(sample.direction[2]))-1.)>1.e-4)
    {error="Wind snapshot mean direction must be normalized";return false;}
    return ValidateWindSettings({sample.direction[0],sample.direction[2],sample.speedMetersPerSecond,
        sample.turbulenceIntensity,sample.turbulenceLengthMeters},error);
}

std::array<float,3> VansWindSample::VelocityAt(const std::array<float,3>& position,double sampleTimeSeconds) const
{
    auto velocity=VelocityMetersPerSecond();
    if(turbulenceIntensity==0.f || speedMetersPerSecond==0.f)return velocity;
    // 冻结湍流的 Fourier 合成：每个模态的扰动方向垂直于波矢，因而散度为零。
    // 模态固定于世界空间；相邻发束采到相关气流，不按发丝 ID 随机抖动。
    const double scale=turbulenceLengthMeters,dt=sampleTimeSeconds-timeSeconds;
    const double x=(position[0]-advectionMeters[0]-velocity[0]*dt)/scale;
    const double y=(position[1]-advectionMeters[1]-velocity[1]*dt)/scale;
    const double z=(position[2]-advectionMeters[2]-velocity[2]*dt)/scale;
    double ux=0,uy=0,uz=0;
    for(const auto& m:WindModes)
    {
        const double norm=std::sqrt(m.ax*m.ax+m.ay*m.ay+m.az*m.az);
        const double wave=std::sin(std::remainder(6.283185307179586*(m.kx*x+m.ky*y+m.kz*z)+m.phase,6.283185307179586))/norm;
        ux+=m.ax*wave;uy+=m.ay*wave;uz+=m.az*wave;
    }
    const double amplitude=speedMetersPerSecond*turbulenceIntensity/std::sqrt(3.);
    velocity[0]+=float(amplitude*ux);
    velocity[1]+=float(amplitude*uy);
    velocity[2]+=float(amplitude*uz);
    return velocity;
}

bool VansWindRuntime::ApplySettings(const VansWindSettings& settings, std::string& error)
{
    if (!ValidateWindSettings(settings, error)) return false;
    const double length = std::hypot(double(settings.directionX), double(settings.directionZ));
    m_Settings = settings;
    m_Settings.directionX = float(settings.directionX / length);
    m_Settings.directionZ = float(settings.directionZ / length);
    return true;
}

VansWindSample VansWindRuntime::SampleWind() const
{
    return {{m_Settings.directionX, 0.0f, m_Settings.directionZ}, m_Settings.speedMetersPerSecond, m_TimeSeconds,
        m_Settings.turbulenceIntensity,m_Settings.turbulenceLengthMeters,m_AdvectionMeters};
}
void VansWindRuntime::Update(float deltaSeconds)
{
    if(std::isfinite(deltaSeconds) && deltaSeconds>0.f)
    {
        m_TimeSeconds+=deltaSeconds;
        m_AdvectionMeters[0]+=double(m_Settings.directionX)*m_Settings.speedMetersPerSecond*deltaSeconds;
        m_AdvectionMeters[2]+=double(m_Settings.directionZ)*m_Settings.speedMetersPerSecond*deltaSeconds;
    }
}
}
