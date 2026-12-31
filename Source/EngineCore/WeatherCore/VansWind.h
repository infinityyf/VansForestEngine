#pragma once

#include <array>
#include <string>

namespace Vans
{
// Direction points towards the air flow in world XZ; speed is metres/second.
// Plant response, oscillation frequencies and stiffness belong to the consumer.
struct VansWindSettings final
{
    float directionX = 1.0f;
    float directionZ = 0.0f;
    float speedMetersPerSecond = 0.0f;
    float turbulenceIntensity = 0.0f;
    float turbulenceLengthMeters = 0.5f;
};

// Scalar arrays use the same stride as the std430 compute push constants.
struct VansWindHarmonics final
{
    static constexpr unsigned Count = 6;
    float offset[Count]{};
    float gain[Count]{};
    float inverseLength = 0.f;
};
static_assert(sizeof(VansWindHarmonics) == 52);

struct VansWindSample final
{
    std::array<float, 3> direction{1.0f, 0.0f, 0.0f};
    float speedMetersPerSecond = 0.0f;
    double timeSeconds = 0.0;
    float turbulenceIntensity = 0.0f;
    float turbulenceLengthMeters = 0.5f;
    std::array<double,3> advectionMeters{};
    std::array<float, 3> VelocityMetersPerSecond() const
    {
        return {direction[0] * speedMetersPerSecond, 0.0f,
            direction[2] * speedMetersPerSecond};
    }
    VansWindHarmonics HorizontalHarmonics(float sampleInterval) const;
    // 平均风加随平均气流平移的无散度多尺度扰动；时间由消费者的物理子步提供。
    std::array<float, 3> VelocityAt(const std::array<float, 3>& position, double sampleTimeSeconds) const;
};

// Domain-only read interface, usable by vegetation, hair or cloth without a
// dependency on Scene, Vulkan or Editor. The snapshot also owns spatial wind sampling.
class IVansWindProvider
{
public:
    virtual ~IVansWindProvider() = default;
    virtual VansWindSample SampleWind() const = 0;
};

bool ValidateWindSettings(const VansWindSettings& settings, std::string& error);
bool ValidateWindSample(const VansWindSample& sample, std::string& error);

class VansWindRuntime final : public IVansWindProvider
{
public:
    bool ApplySettings(const VansWindSettings& settings, std::string& error);
    void Update(float deltaSeconds);
    const VansWindSettings& Settings() const { return m_Settings; }
    VansWindSample SampleWind() const override;
private:
    VansWindSettings m_Settings;
    double m_TimeSeconds = 0.0;
    std::array<double,3> m_AdvectionMeters{};
};
}
