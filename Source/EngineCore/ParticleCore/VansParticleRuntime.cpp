#include "VansParticleRuntime.h"
#include <algorithm>
#include <cmath>

namespace VansGraphics
{
void VansParticleRuntime::SetAsset(std::shared_ptr<const VansParticleAsset> asset)
{
    Stop(); m_Emitters.clear(); m_GraphInstance.reset(); m_Asset = std::move(asset);
    m_HasEmissionPoints=false;
    if (m_Asset) for (const auto& definition : m_Asset->m_Emitters)
        m_Emitters.push_back(definition ? std::make_unique<VansParticleEmitterRuntime>(*definition) : nullptr);
    SetRandomSeed(m_RandomSeed);
}
void VansParticleRuntime::SetEmissionPoints(const std::vector<VansParticleEmissionPoint>& points)
{
    m_HasEmissionPoints=true;
    for (auto& emitter : m_Emitters) if (emitter) emitter->SetEmissionPoints(points);
    m_FrameDirty = true;
}
glm::mat4 VansParticleRuntime::EmitterTransform(const glm::mat4& owner) const
{
    glm::mat4 next = m_Asset && m_Asset->m_EmissionFrame == VansParticleEmissionFrame::World ? glm::mat4(1) : owner;
    next[3] = owner * glm::vec4(m_EmitterPositionLocal,1);
    return next;
}
void VansParticleRuntime::SetOwnerWorldTransform(const glm::mat4& owner)
{
    const auto next = EmitterTransform(owner);
    bool changed = !m_OwnerInitialized;
    if (m_OwnerInitialized)
    {
        for (int column=0; column<4; ++column)
            if (glm::length(next[column]-m_LocalToWorld[column]) > 1.0e-5f)
            {
                changed = true;
                m_HasMovingSource = true;
            }
    }
    else { m_PreviousOwner = next; m_OwnerInitialized = true; }
    m_LocalToWorld = next;
    for (auto& emitter : m_Emitters) if (emitter) emitter->SetAnchor(next);
    if (changed && !IsFinished()) m_FrameDirty = true;
}
void VansParticleRuntime::Play()
{
    if (!m_Asset) return;
    if (m_State == VansParticlePlaybackState::Stopped || m_State == VansParticlePlaybackState::Finished)
    {
        Stop();
        m_PreviousOwner = m_LocalToWorld;
        for (auto& emitter : m_Emitters) if (emitter) emitter->SetAnchor(m_LocalToWorld);
        m_DelayRemaining = m_Asset->m_StartDelay;
        m_State = m_DelayRemaining > 0 ? VansParticlePlaybackState::Delayed : VansParticlePlaybackState::Emitting;
        if (m_State == VansParticlePlaybackState::Emitting) BeginPrewarm();
    }
    m_Paused = false;
    m_FrameDirty = true;
}
void VansParticleRuntime::BeginPrewarm()
{
    if (m_Prewarmed) return;
    m_Prewarmed = true;
    if (!m_Asset->m_Prewarm) return;
    m_ResimulationKind = VansParticleResimulationKind::Prewarm;
    m_ResimulationRemaining = m_Asset->m_Duration;
    m_ResimulationStep = m_Asset->m_FixedStep > 0 ? m_Asset->m_FixedStep : 1.0f/60.0f;
}
void VansParticleRuntime::EmitInitialFrame()
{
    if (!m_Asset || m_State != VansParticlePlaybackState::Emitting || m_Time != 0 || HasPendingResimulation()) return;
    for (auto& emitter : m_Emitters) if (emitter) emitter->Update(0,m_LocalToWorld,true);
    Capture();
}
void VansParticleRuntime::Stop()
{
    m_State = VansParticlePlaybackState::Stopped; m_Paused = false;
    m_Time = m_CycleTime = m_Accumulator = m_DrainTime = m_DelayRemaining = 0;
    m_Prewarmed = m_DeferFirstUpdate = false;
    m_ResimulationKind = VansParticleResimulationKind::None;
    m_ResimulationRemaining = 0;
    m_HasMovingSource = false;
    for (auto& emitter : m_Emitters) if (emitter) emitter->ResetSimulation();
    m_AliveInstanceCount = 0;
    if (m_Front.use_count() != 1) m_Front = std::make_shared<VansParticleFrameData>();
    else *m_Front = {};
    m_Back.reset();
    m_FrameDirty = m_FrameReady = false;
}
void VansParticleRuntime::StopEmitting(bool detach)
{
    if (IsFinished()) return;
    if (m_State != VansParticlePlaybackState::Draining) m_DrainTime = 0;
    m_State = VansParticlePlaybackState::Draining;
    for (auto& emitter : m_Emitters) if (emitter)
    {
        emitter->m_CollectionTime = m_Time;
        emitter->StopEmitting(detach);
    }
    m_FrameDirty = true;
}
void VansParticleRuntime::Restart()
{
    // Play resets stopped and finished simulations, including their random streams.
    m_State = VansParticlePlaybackState::Stopped;
    Play();
}
bool VansParticleRuntime::RefreshEmission()
{
    if (!m_Asset || IsFinished()) return false;
    m_CycleTime = m_DrainTime = 0;
    if (m_State == VansParticlePlaybackState::Draining)
    {
        m_State = VansParticlePlaybackState::Emitting;
        for (auto& emitter : m_Emitters) if (emitter) emitter->ResumeEmission();
    }
    return true;
}
void VansParticleRuntime::SetRandomSeed(uint32_t seed)
{
    m_RandomSeed = seed ? seed : 0x9e3779b9u;
    uint32_t emitterSeed = m_RandomSeed;
    for (auto& emitter : m_Emitters)
    { if (emitter) emitter->SetRandomSeed(emitterSeed); emitterSeed = emitterSeed*1664525u+1013904223u; }
}
void VansParticleRuntime::SetSimulationRate(float rate)
{ if (std::isfinite(rate) && rate >= 0 && rate <= 16) m_SimulationRate = rate; }
void VansParticleRuntime::Burst(uint32_t count)
{
    if (!m_Asset || count == 0) return;
    count = std::min(count, 65536u);
    if (IsFinished()) { m_State = VansParticlePlaybackState::Draining; m_DrainTime = 0; }
    for (auto& emitter : m_Emitters) if (emitter && emitter->m_Enabled)
    {
        emitter->m_CollectionTime = m_Time;
        emitter->EmitBurst(count,m_LocalToWorld);
    }
    Capture();
    SwapBuffers();
}
void VansParticleRuntime::EmitEvent(std::size_t index)
{
    auto* emitter = index < m_Emitters.size() ? m_Emitters[index].get() : nullptr;
    if (!emitter || !emitter->m_Enabled) return;
    const auto& spawn = emitter->Definition().m_SpawnConfig;
    if (spawn.m_Type != VansSpawnType::Event) return;
    if (IsFinished()) { m_State = VansParticlePlaybackState::Draining; m_DrainTime = 0; }
    emitter->m_CollectionTime = m_Time;
    emitter->EmitBurst(spawn.m_EventCount,m_LocalToWorld);
    m_FrameDirty = true;
}
void VansParticleRuntime::SetEmitterEnabled(std::size_t index, bool enabled)
{
    auto* emitter = index < m_Emitters.size() ? m_Emitters[index].get() : nullptr;
    if (!emitter || emitter->m_Enabled == enabled) return;
    emitter->m_Enabled = enabled;
    m_FrameDirty = true;
}
bool VansParticleRuntime::Seek(float seconds, float step)
{
    if (!m_Asset || !CanSeek() || !std::isfinite(seconds) || seconds < 0 || seconds > 300
        || !std::isfinite(step) || step <= 0) return false;
    const bool paused = !IsPlaying();
    Stop(); m_Prewarmed = true; m_State = VansParticlePlaybackState::Emitting;
    for (auto& emitter : m_Emitters) if (emitter) emitter->SetAnchor(m_LocalToWorld);
    m_Paused = paused;
    m_ResimulationKind = VansParticleResimulationKind::Seek;
    m_ResimulationRemaining = seconds;
    m_ResimulationStep = m_Asset->m_FixedStep > 0 ? m_Asset->m_FixedStep : std::max(step,1.0f/240.0f);
    return true;
}
uint32_t VansParticleRuntime::AdvanceResimulation(uint32_t stepBudget)
{
    uint32_t used = 0;
    while (used < stepBudget && m_ResimulationRemaining > 1.0e-8 && !IsFinished())
    {
        const auto delta = float(std::min<double>(m_ResimulationStep,m_ResimulationRemaining));
        Advance(delta,m_LocalToWorld);
        m_ResimulationRemaining -= delta;
        ++used;
    }
    if (m_ResimulationRemaining <= 1.0e-8 || IsFinished())
    {
        m_ResimulationKind = VansParticleResimulationKind::None;
        m_ResimulationRemaining = 0;
        Capture();
    }
    return used;
}
void VansParticleRuntime::Finish()
{
    for (auto& emitter : m_Emitters) if (emitter) emitter->ClearParticles();
    m_State = VansParticlePlaybackState::Finished;
    m_AliveInstanceCount = 0;
}
void VansParticleRuntime::Advance(float seconds, const glm::mat4& transform, bool skip)
{
    double remaining = seconds;
    while (remaining > 1.0e-8 && !IsFinished())
    {
        double dt = remaining;
        if (m_State == VansParticlePlaybackState::Emitting)
            dt = std::min(dt, double(m_Asset->m_Duration)-m_CycleTime);
        const bool emitting = m_State == VansParticlePlaybackState::Emitting;
        for (auto& emitter : m_Emitters) if (emitter)
        {
            emitter->m_CollectionTime = m_Time;
            if (skip) emitter->Skip(float(dt),transform,emitting);
            else emitter->Update(float(dt),transform,emitting);
        }
        m_Time += dt; remaining -= dt;
        if (emitting)
        {
            m_CycleTime += dt;
            if (m_CycleTime >= m_Asset->m_Duration-1.0e-7)
            {
                m_CycleTime = 0;
                if (m_Asset->m_Loop)
                { for (auto& emitter : m_Emitters) if (emitter) emitter->ResetEmission(); }
                else StopEmitting();
            }
        }
        else if (m_State == VansParticlePlaybackState::Draining)
        {
            m_DrainTime += dt;
            uint32_t alive = 0;
            for (const auto& emitter : m_Emitters) if (emitter) alive += emitter->AliveCount();
            if (!alive || (m_Asset->m_DrainFade > 0 && m_DrainTime >= m_Asset->m_DrainFade)) Finish();
        }
    }
}
void VansParticleRuntime::Update(float deltaTime)
{
    if (!m_Asset) return;
    if (HasPendingResimulation()) return;
    if (!std::isfinite(deltaTime) || deltaTime < 0 || !m_EffectiveEnabled || !IsPlaying())
    { if (m_FrameDirty) Capture(); return; }
    if (m_DeferFirstUpdate)
    { m_DeferFirstUpdate = false; if (m_FrameDirty) Capture(); return; }
    const double scaled = std::min(double(deltaTime)*m_SimulationRate,300.0);
    double dt = scaled;
    if (dt > 0) m_FrameDirty = true;
    if (m_State == VansParticlePlaybackState::Delayed)
    {
        const double consumed = std::min(m_DelayRemaining,dt);
        m_DelayRemaining -= consumed; dt -= consumed;
        if (m_DelayRemaining > 1.0e-7)
        {
            m_PreviousOwner = m_LocalToWorld;
            for (auto& emitter : m_Emitters) if (emitter) emitter->ResetAnchor(m_LocalToWorld);
            if (m_FrameDirty) Capture(); return;
        }
        // 延迟期间的运动不是烟带历史；首个出生从延迟结束的子帧姿态开始。
        glm::mat4 start;
        const float alpha = scaled > 0 ? float(consumed/scaled) : 1.0f;
        for (int column=0; column<4; ++column) start[column] = glm::mix(m_PreviousOwner[column],m_LocalToWorld[column],alpha);
        for (auto& emitter : m_Emitters) if (emitter) emitter->ResetAnchor(start);
        m_State = VansParticlePlaybackState::Emitting; BeginPrewarm();
        if (HasPendingResimulation()) return;
    }
    const auto sample = [&](double t) {
        const float alpha = scaled > 0 ? std::clamp(float(t/scaled),0.0f,1.0f) : 1.0f;
        glm::mat4 result;
        for (int column=0; column<4; ++column) result[column] = glm::mix(m_PreviousOwner[column],m_LocalToWorld[column],alpha);
        return result;
    };
    if (m_Asset->m_FixedStep > 0)
    {
        const double step = m_Asset->m_FixedStep;
        const double oldAccumulator = m_Accumulator;
        m_Accumulator += dt;
        const auto dueSteps = static_cast<uint64_t>(std::floor((m_Accumulator+1.0e-8)/step));
        const double skipped = dueSteps > m_Asset->m_MaxSubsteps
            ? (dueSteps-m_Asset->m_MaxSubsteps)*step : 0;
        // 预算不足时先舍弃旧历史，再模拟最近的区间；否则每帧最后一次 Skip
        // 都会移除刚建立的根部，使持续低帧率下的 FollowSource 永远不可见。
        if (skipped > 0)
        {
            Advance(float(skipped),sample(scaled-dt+skipped-oldAccumulator),true);
            m_Accumulator = std::max(0.0,m_Accumulator-skipped); ++m_SubstepOverruns;
        }
        uint32_t steps = 0;
        while (m_Accumulator+1.0e-8 >= step && steps < m_Asset->m_MaxSubsteps)
        {
            ++steps;
            Advance(float(step),sample(scaled-dt+skipped+steps*step-oldAccumulator));
            m_Accumulator = std::max(0.0,m_Accumulator-step);
        }
    }
    else if (dt > 0) Advance(float(dt),m_LocalToWorld);
    const glm::vec3 root(m_LocalToWorld[3]);
    if (std::isfinite(root.x) && std::isfinite(root.y) && std::isfinite(root.z))
        for (auto& emitter : m_Emitters) if (emitter) emitter->SetRenderAnchor(root);
    m_PreviousOwner = m_LocalToWorld;
    if (m_FrameDirty) Capture();
}
void VansParticleRuntime::Capture()
{
    // 在途快照可能超过两帧。旧页仍被借用时新建空页，不复制旧粒子。
    if (m_Back.use_count() != 1) m_Back = std::make_shared<VansParticleFrameData>();
    auto& frame = *m_Back;
    frame.instances.clear(); frame.surfaceIdentities.clear(); frame.medium.clear(); frame.ribbons.clear(); frame.outputs.clear(); frame.axes.clear(); frame.gpuBatches.clear(); frame.lights.clear();
    // Reserve by live output, never by the authored capacity of dormant systems.
    size_t surfaces = 0, media = 0, ranges = 0;
    if (m_EffectiveEnabled) for (const auto& emitter : m_Emitters)
    {
        if (!emitter || !emitter->m_Enabled) continue;
        const auto count = emitter->AliveCount();
        if (!emitter->m_Gpu) surfaces += size_t(count) * emitter->m_BillboardStreams;
        ranges += emitter->m_Surfaces.size();
        if (emitter->m_Volume) media += count;
    }
    const auto grow = [](auto& items, size_t required)
    {
        if (required > items.capacity()) items.reserve(std::max(required, items.capacity() + items.capacity()/2));
    };
    grow(frame.instances, surfaces);
    grow(frame.surfaceIdentities, surfaces);
    grow(frame.medium, media);
    frame.outputs.reserve(ranges);
    uint32_t alive = 0;
    float alpha = 1;
    if (m_State == VansParticlePlaybackState::Draining && m_Asset->m_DrainFade > 0)
        alpha = std::clamp(1.0f-float(m_DrainTime/m_Asset->m_DrainFade),0.0f,1.0f);
    for (uint32_t index=0; index<m_Emitters.size(); ++index)
    {
        const auto& emitter = m_Emitters[index];
        if (!emitter) continue;
        alive += emitter->AliveCount();
        if (!m_EffectiveEnabled || !emitter->m_Enabled) continue;
        for (const auto output:emitter->m_LightOutputs)
        {
            const auto& lamp=emitter->Definition().m_Outputs[output];
            const auto& pool=emitter->m_ParticlePool;
            const auto limit=std::min(pool.m_AliveCount,lamp.m_LightLimit);
            for (uint32_t i=0;i<limit && frame.lights.size()<32;++i)
            {
                const float intensity=lamp.m_LightPower*alpha*std::clamp(pool.m_Color[i].a,0.f,1.f);
                const auto color=glm::max(glm::vec3(pool.m_Color[i]),glm::vec3(0));
                const auto position=pool.m_Position[i];
                if (std::isfinite(intensity) && intensity>0 && glm::dot(color,color)>0 &&
                    std::isfinite(glm::dot(color,color)) && std::isfinite(glm::dot(position,position)))
                    frame.lights.push_back({position,lamp.m_LightRadius,color,intensity});
            }
        }
        if (emitter->m_Gpu)
        {
            const auto slot=uint32_t(frame.gpuBatches.size());
            for (const auto& batch:emitter->m_Batches)
            {
                frame.gpuBatches.push_back(batch);
                frame.gpuBatches.back().alpha=alpha;
            }
            if (emitter->AliveCount()) for (const auto& surface:emitter->m_Surfaces)
            {
                auto& range=frame.outputs.emplace_back();
                range.emitterIndex=index;
                range.outputIndex=surface.index;
                range.gpuBatch=slot;
                range.gpuBatchCount=uint32_t(emitter->m_Batches.size());
                range.renderSortMode=emitter->Definition().m_Outputs[surface.index].m_RenderSortMode;
                range.surfaceCount=emitter->AliveCount();
            }
            continue;
        }
        const size_t firstRange = frame.outputs.size();
        for (const auto& surface : emitter->m_Surfaces)
        {
            const auto& renderer = emitter->Definition().m_Outputs[surface.index];
            const size_t payload = firstRange + surface.payload;
            VansParticleOutputRange range;
            range.emitterIndex = index;
            range.outputIndex = surface.index;
            range.renderSortMode = renderer.m_RenderSortMode;
            if (payload < frame.outputs.size())
            {
                range.surfaceFirst = frame.outputs[payload].surfaceFirst;
                range.surfaceCount = frame.outputs[payload].surfaceCount;
                range.axisFirst = frame.outputs[payload].axisFirst;
            }
            else if (!renderer.UsesPolyline())
            {
                range.surfaceFirst = uint32_t(frame.instances.size());
                range.axisFirst = uint32_t(frame.axes.size());
                emitter->FillInstanceData(surface.index,frame,
                    std::clamp(float(m_Time)/m_Asset->m_Duration,0.0f,1.0f), std::max(0.f,float(m_Time)));
                range.surfaceCount = uint32_t(frame.instances.size()) - range.surfaceFirst;
            }
            else
            {
                range.ribbonFirst = uint32_t(frame.ribbons.size());
                if (renderer.m_Type == VansParticleRendererType::Trail)
                    emitter->m_Trail->Publish(emitter->m_ParticlePool,frame.ribbons);
                else emitter->FillRibbonData(frame.ribbons);
                range.ribbonCount = uint32_t(frame.ribbons.size()) - range.ribbonFirst;
                // Distance tiling applies to both strip sources. Each break starts
                // its own phase. Zero keeps the original per-point age convention.
                const auto& stripStyle=renderer.m_Ribbon;
                if (stripStyle.uvTileLength>0.f)
                    for (size_t strip=range.ribbonFirst;strip<frame.ribbons.size();++strip)
                    {
                        auto& points=frame.ribbons[strip].points;
                        float u=float(std::fmod(-m_Time*stripStyle.uvFlowSpeed,1.0));
                        for (size_t i=0;i<points.size();++i)
                        {
                            if (i) u+=glm::distance(points[i].position,points[i-1].position)/stripStyle.uvTileLength;
                            points[i].u=u;
                        }
                    }
            }
            frame.outputs.push_back(range);
        }
        if (emitter->m_Volume) emitter->FillVolumetricInstanceData(frame.medium);
    }
    if (alpha != 1.f)
    {
        for (auto& instance : frame.instances) instance.m_Color.a *= alpha;
        for (auto& instance : frame.medium) instance.m_ScatteringAlbedoExtinction.a *= alpha;
        for (auto& strip : frame.ribbons)
            for (auto& point : strip.points) point.color.a *= alpha;
    }
    m_AliveInstanceCount.store(alive,std::memory_order_release);
    m_FrameDirty = false;
    m_FrameReady = true;
}
void VansParticleRuntime::SwapBuffers()
{
    if (!m_FrameReady) return;
    std::swap(m_Front,m_Back);
    m_FrameReady = false;
}
bool VansParticleRuntime::HasVolumetricInjectionEnabled() const
{
    return m_EffectiveEnabled && std::any_of(m_Emitters.begin(),m_Emitters.end(),[](const auto& emitter) {
        return emitter && emitter->m_Enabled && emitter->m_Volume;
    });
}
bool VansParticleRuntime::HasRibbon() const
{
    return std::any_of(m_Emitters.begin(),m_Emitters.end(),[](const auto& emitter) {
        return emitter && emitter->m_Enabled && emitter->IsRibbon();
    });
}
float VansParticleRuntime::SampleVolumetricExtinction(const glm::vec3& position) const
{
    if (!m_EffectiveEnabled || !std::isfinite(glm::length(position))) return 0;
    float extinction=0;
    for (const auto& point : GetFrameData().medium) {
        const float radius=point.m_WorldPositionRadius.w;
        if (radius<=1.e-5f) continue;
        const float normalized=glm::distance(position,glm::vec3(point.m_WorldPositionRadius))/radius;
        if (normalized>=1) continue;
        const float soft=point.m_LightingEdgeCloud.z;
        float weight=1;
        if (soft>1.e-5f) {
            const float edgeStart=std::max(1-soft,0.f);
            const float t=std::clamp((normalized-edgeStart)/(1-edgeStart),0.f,1.f);
            weight=1-t*t*(3-2*t);
        }
        extinction+=weight*std::max(0.f,point.m_ScatteringAlbedoExtinction.a);
    }
    return extinction;
}
}
