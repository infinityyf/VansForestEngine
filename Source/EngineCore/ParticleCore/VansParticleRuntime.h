#pragma once
#include "VansParticleAsset.h"
#include "VansParticleEmitterRuntime.h"
#include <memory>
#include <atomic>

namespace VansGraphics
{
enum class VansParticlePlaybackState { Stopped, Delayed, Emitting, Draining, Finished };
struct VansParticleGraphInstance;
class VansParticleRuntime
{
public:
    void SetAsset(std::shared_ptr<const VansParticleAsset> asset);
    const std::shared_ptr<const VansParticleAsset>& GetAsset() const { return m_Asset; }
    const VansParticleEmitterRuntime* GetEmitter(std::size_t index) const
    { return index < m_Emitters.size() ? m_Emitters[index].get() : nullptr; }
    void SetOwnerWorldTransform(const glm::mat4& ownerWorld);
    void SetEmitterPositionLocal(const glm::vec3& position) { m_EmitterPositionLocal = position; }
    const glm::mat4& OwnerWorldTransform() const { return m_LocalToWorld; }
    const glm::vec3& EmitterPositionLocal() const { return m_EmitterPositionLocal; }
    uint32_t AliveInstanceCount() const { return m_AliveInstanceCount.load(std::memory_order_acquire); }
    uint64_t SubstepOverruns() const { return m_SubstepOverruns; }
    void DeferFirstUpdate() { m_DeferFirstUpdate = true; }
    void Update(float deltaTime);
    void Play();
    // Capture time-zero bursts at birth, without consuming pre-spawn frame time.
    void EmitInitialFrame();
    void Pause() { m_Paused = true; }
    void Stop();
    void StopEmitting(bool detach = false);
    // 延后本轮发射结束时间，保留点、年龄、随机状态和累计播放时间。
    bool RefreshEmission();
    void Restart();
    bool Seek(float seconds, float step = 1.0f/60.0f);
    bool CanSeek() const { return !m_HasEmissionPoints && (!HasRibbon() || !m_HasMovingSource); }
    void SetRandomSeed(uint32_t seed);
    uint32_t GetRandomSeed() const { return m_RandomSeed; }
    void SetSimulationRate(float rate);
    float GetSimulationRate() const { return m_SimulationRate; }
    void Burst(uint32_t count = 1);
    void SetEffectiveEnabled(bool enabled)
    {
        if (m_EffectiveEnabled == enabled) return;
        m_EffectiveEnabled = enabled;
        m_FrameDirty = true;
    }
    bool IsEffectivelyEnabled() const { return m_EffectiveEnabled; }
    bool IsPlaying() const { return !m_Paused && (m_State == VansParticlePlaybackState::Delayed
        || m_State == VansParticlePlaybackState::Emitting || m_State == VansParticlePlaybackState::Draining); }
    bool IsPaused() const { return m_Paused; }
    bool IsFinished() const { return m_State == VansParticlePlaybackState::Finished || m_State == VansParticlePlaybackState::Stopped; }
    VansParticlePlaybackState GetState() const { return m_State; }
    float GetPlayTime() const { return static_cast<float>(m_Time); }
    void SwapBuffers();
    const VansParticleFrameData& GetFrameData() const { return *m_Front; }
    // 跨线程发布只读帧，渲染端持有期间模拟不能回写此页。
    std::shared_ptr<const VansParticleFrameData> ShareFrame() const { return m_Front; }
    bool HasVolumetricInjectionEnabled() const;
    // Sample the published sphere-density material before view-dependent froxel
    // integration. The owner must use the same synchronized read phase as rendering.
    float SampleVolumetricExtinction(const glm::vec3& position) const;
    bool HasRibbon() const;
private:
    friend class VansParticleManager;
    enum class VansParticleResimulationKind { None, Prewarm, Seek };
    void BeginPrewarm();
    uint32_t AdvanceResimulation(uint32_t stepBudget);
    bool HasPendingResimulation() const { return m_ResimulationKind != VansParticleResimulationKind::None; }
    bool NeedsWorkerTick() const { return m_FrameDirty || HasPendingResimulation(); }
    void EmitEvent(std::size_t index);
    void SetEmitterEnabled(std::size_t index, bool enabled);
    void SetEmissionPoints(const std::vector<VansParticleEmissionPoint>& points);
    void Advance(float seconds, const glm::mat4& transform, bool skip = false);
    void Capture();
    glm::mat4 EmitterTransform(const glm::mat4& owner) const;
    void Finish();
    std::shared_ptr<const VansParticleAsset> m_Asset;
    std::shared_ptr<const VansParticleGraphInstance> m_GraphInstance;
    std::vector<std::unique_ptr<VansParticleEmitterRuntime>> m_Emitters;
    std::shared_ptr<VansParticleFrameData> m_Front = std::make_shared<VansParticleFrameData>();
    std::shared_ptr<VansParticleFrameData> m_Back;
    VansParticlePlaybackState m_State = VansParticlePlaybackState::Stopped;
    bool m_Paused = false, m_EffectiveEnabled = true, m_DeferFirstUpdate = false, m_Prewarmed = false;
    bool m_OwnerInitialized = false, m_HasMovingSource = false;
    bool m_HasEmissionPoints = false;
    bool m_FrameDirty = false, m_FrameReady = false;
    glm::mat4 m_PreviousOwner{1.0f};
    double m_Time = 0, m_CycleTime = 0, m_Accumulator = 0, m_DrainTime = 0, m_DelayRemaining = 0;
    double m_ResimulationRemaining = 0;
    float m_ResimulationStep = 1.0f/60.0f;
    VansParticleResimulationKind m_ResimulationKind = VansParticleResimulationKind::None;
    uint32_t m_RandomSeed = 0x9e3779b9u;
    float m_SimulationRate = 1;
    glm::mat4 m_LocalToWorld{1.0f};
    glm::vec3 m_EmitterPositionLocal{0.0f};
    std::atomic<uint32_t> m_AliveInstanceCount{0};
    uint64_t m_SubstepOverruns = 0;
};
}
