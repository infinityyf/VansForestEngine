#pragma once

#include "VansClothPreparedMesh.h"
#include "../../RuntimeCore/VansStableIdentity.h"
#include "../../WeatherCore/VansWind.h"

#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace VansEngine
{
using VansClothInstanceHandle = Vans::VansGenerationHandle;

enum class VansClothResetReason
{
    None,
    Initialized,
    Enabled,
    Teleported,
    InputChanged,
    Requested
};

enum class VansClothInstanceState { Disabled, Ready, Active, DependencyUnavailable, Failed };

// 主线程完成骨架、Transform 与天气采集，后端只消费值。
struct VansClothFrameInput
{
    VansClothInstanceHandle instance;
    bool enabled = true;
    bool dependenciesAvailable = true;
    bool reset = false;
    glm::mat4 rootWorld{1.0f};
    glm::vec3 gravityWorld{0,-9.81f,0};
    Vans::VansWindSample wind;
    std::vector<glm::vec3> pinnedWorld;
    std::vector<glm::vec4> spheresWorld;
    std::vector<std::uint32_t> capsuleSpherePairs;
};

struct VansClothDiagnostics
{
    VansClothInstanceState state = VansClothInstanceState::Disabled;
    VansClothResetReason resetReason = VansClothResetReason::None;
    std::uint32_t steps = 0;
    std::uint32_t substeps = 0;
    std::uint32_t nativeIterations = 0;
    double droppedSeconds = 0;
    std::uint32_t contacts = 0;
    std::uint32_t presentationCorrections = 0;
    float maximumPresentationCorrection = 0;
    std::string diagnostic;
};

struct VansClothWorldDiagnostics
{
    std::uint32_t activeInstances = 0;
    std::uint32_t steps = 0;
    std::uint32_t chunks = 0;
    double accumulatorSeconds = 0;
    double droppedSeconds = 0;
};

class VansClothWorld final
{
public:
    VansClothWorld();
    ~VansClothWorld();
    VansClothWorld(const VansClothWorld&) = delete;
    VansClothWorld& operator=(const VansClothWorld&) = delete;

    VansClothInstanceHandle Create(std::shared_ptr<const VansClothPreparedMesh> mesh,
        const VansClothSettings& settings, std::string& error);
    bool Destroy(VansClothInstanceHandle instance);
    bool ValidateSettings(VansClothInstanceHandle instance, const VansClothSettings& settings, std::string& error) const;
    bool ApplySettings(VansClothInstanceHandle instance, const VansClothSettings& settings, std::string& error);
    bool ValidateInput(const VansClothFrameInput& input,std::string& error) const;
    // Start independent instance jobs, then complete before consuming results.
    // Ownership/settings edits are rejected while that frame is in flight.
    bool BeginAdvance(double deltaSeconds, double fixedTimeStep, std::uint32_t maximumSteps,
        const std::vector<VansClothFrameInput>& inputs, std::string& error);
    bool CompleteAdvance(std::string& error);
    bool HasPendingAdvance() const;
    const std::vector<glm::vec3>* PresentationPositions(VansClothInstanceHandle instance) const;
    const VansClothDiagnostics* Diagnostics(VansClothInstanceHandle instance) const;
    // 显式诊断读取：只扫描最近完成的固定 tick，不进入模拟／渲染发布的每帧路径。
    std::optional<float> MeasureStretchRatio(VansClothInstanceHandle instance) const;
    const VansClothWorldDiagnostics& Diagnostics() const;
    std::size_t InstanceCount() const;
    void Clear();

private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
}
