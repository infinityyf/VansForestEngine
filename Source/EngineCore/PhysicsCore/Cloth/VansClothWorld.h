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
    std::uint32_t microsteps=0,materialSweeps=0,contactIterations=0,retries=0;
    std::uint64_t candidatePairs=0,continuousTests=0,scratchBytes=0;
    float maximumStrain=0,minimumGap=0;
    double unconsumedSeconds=0;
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

namespace Cloth { struct Points; }

// 只在显式诊断回放时接收已通过碰撞复查的微步。不同实例可能并发，参数只在回调内有效。
// 记录器的生命周期覆盖本次 BeginAdvance 到 CompleteAdvance，帧输入中不保存调试资源。
struct VansClothStepObserver
{
    virtual ~VansClothStepObserver()=default;
    virtual void Accepted(VansClothInstanceHandle handle,double begin,double end,glm::dvec3 origin,
        const glm::mat4& from,const glm::mat4& to,const Cloth::Points& previous,const Cloth::Points& next)=0;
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
        const std::vector<VansClothFrameInput>& inputs, std::string& error,VansClothStepObserver* observer=nullptr);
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
