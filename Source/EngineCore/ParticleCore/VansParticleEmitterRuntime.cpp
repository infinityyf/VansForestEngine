#include "VansParticleEmitterRuntime.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <limits>
#include <glm/gtc/packing.hpp>

namespace VansGraphics
{
namespace
{
bool Finite(const glm::vec3& p)
{ return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
glm::mat4 SampleTransform(const glm::mat4& a, const glm::mat4& b, float t)
{
    glm::mat4 result;
    for (int column=0; column<4; ++column) result[column] = glm::mix(a[column], b[column], t);
    return result;
}
glm::vec3 UnitNormal(glm::vec3 value)
{ return Finite(value) && glm::dot(value,value)>1.0e-8f ? glm::normalize(value) : glm::vec3(0,1,0); }
glm::mat4 PointTransform(const VansParticleEmissionPoint& point)
{
    const auto up=UnitNormal(point.normal);
    const auto right=glm::normalize(glm::cross(up,std::abs(up.z)<0.9f ? glm::vec3(0,0,1) : glm::vec3(1,0,0)));
    glm::mat4 result(1);
    result[0]=glm::vec4(right,0); result[1]=glm::vec4(up,0);
    result[2]=glm::vec4(glm::cross(right,up),0); result[3]=glm::vec4(point.position,1);
    return result;
}
}
VansParticleEmitterRuntime::VansParticleEmitterRuntime(const VansParticleEmitter& definition)
    : m_Enabled(definition.m_Enabled), m_Definition(definition)
{
    InitializeBackend();
    if (!m_Gpu) m_ParticlePool.Resize(definition.m_MaxParticles);
    // Resolve attributes and shared payloads once. A material never owns a simulation.
    for (uint32_t i=0; i<definition.m_Outputs.size(); ++i)
    {
        const auto& output = definition.m_Outputs[i];
        if (!output.m_Enabled) continue;
        if (output.m_Type==VansParticleRendererType::Light)
        {
            m_LightOutputs.push_back(i);
            continue;
        }
        if (output.m_Type == VansParticleRendererType::Volume)
        {
            m_Volume = &output.m_Volumetric;
            continue;
        }
        const uint32_t own = static_cast<uint32_t>(m_Surfaces.size());
        auto& surface = m_Surfaces.emplace_back(Surface{i,own});
        if (output.m_Type == VansParticleRendererType::Trail)
        {
            m_Trail=std::make_unique<VansParticleTrailHistory>(output,m_ParticlePool);
            continue;
        }
        if (output.m_Type == VansParticleRendererType::Ribbon)
        {
            m_Ribbon = &output.m_Ribbon;
            m_ParticlePool.AllocRibbon();
            continue;
        }
        if (output.m_LightingMode == VansParticleLightingMode::SpriteCard)
        {
            if (output.m_Card.orientation != VansParticleCardOrientation::Camera)
                m_ParticlePool.m_SurfaceNormal.resize(definition.m_MaxParticles, glm::vec3(0,1,0));
            if (output.m_Card.alphaClock == VansParticleCardAlphaClock::EmissionPointSeconds)
                m_ParticlePool.m_CollectionBornTime.resize(definition.m_MaxParticles, 0.f);
        }
        else
        {
            // Unlit and SixWay both consume the unmodified billboard payload.
            for (uint32_t j=0; j<own; ++j)
            {
                const auto& prior=definition.m_Outputs[m_Surfaces[j].index];
                if ((prior.m_Type==output.m_Type || (!output.UsesViewAxis() && !prior.UsesViewAxis() && !prior.UsesPolyline())) &&
                    (!output.UsesViewAxis() || (prior.m_LengthScale==output.m_LengthScale &&
                        prior.m_VelocityScale==output.m_VelocityScale)) &&
                    prior.m_LightingMode != VansParticleLightingMode::SpriteCard &&
                    prior.m_SimulationOrder == output.m_SimulationOrder)
                { surface.payload = j; break; }
            }
        }
        if (surface.payload == own) ++m_BillboardStreams;
    }
    if (!m_Gpu && (m_BillboardStreams || m_Trail) && !IsRibbon()) m_ParticlePool.m_SpawnSequence.resize(definition.m_MaxParticles);
    ResetSimulation();
}
void VansParticleEmitterRuntime::ResetSimulation()
{
    ClearParticles();
    m_CollectionTime = 0;
    m_AnchorValid = false;
    m_RootAttached = false;
    m_RandomState = m_RandomSeed;
    m_DroppedSpawns = m_BreakCount = 0;
    ResetEmission();
}
void VansParticleEmitterRuntime::ResetEmission()
{
    DetachRoot();
    m_EmissionTime = 0;
    const auto reset=[&](EmissionState& state) {
        state={}; state.bursts.resize(m_Definition.m_SpawnConfig.m_Bursts.size());
    };
    reset(m_DefaultEmission);
    for (auto& point : m_EmissionPoints) reset(point.emission);
    ++m_RibbonId;
    m_RootAttached = IsRibbon() && m_Ribbon->rootMode == VansRibbonRootMode::FollowSource;
}
void VansParticleEmitterRuntime::SetEmissionPoints(const std::vector<VansParticleEmissionPoint>& points)
{
    std::vector<PointState> next;
    for (const auto& point : points)
    {
        if (m_Definition.m_EmissionChannel && point.channel!=m_Definition.m_EmissionChannel) continue;
        const auto previous=std::find_if(m_EmissionPoints.begin(),m_EmissionPoints.end(),
            [&](const auto& entry) { return entry.point.id==point.id; });
        PointState entry; entry.point=point;
        if (previous!=m_EmissionPoints.end()) entry.emission=std::move(previous->emission);
        else entry.emission.bursts.resize(m_Definition.m_SpawnConfig.m_Bursts.size());
        next.push_back(std::move(entry));
    }
    m_EmissionPoints=std::move(next);
    m_UsesEmissionPoints=true;
}
void VansParticleEmitterRuntime::SetRandomSeed(uint32_t seed)
{ m_RandomSeed = m_RandomState = seed ? seed : 0x9e3779b9u; }
uint32_t VansParticleEmitterRuntime::NextRandomSeed()
{
    m_RandomState ^= m_RandomState << 13;
    m_RandomState ^= m_RandomState >> 17;
    m_RandomState ^= m_RandomState << 5;
    return m_RandomState ? m_RandomState : 0x9e3779b9u;
}
void VansParticleEmitterRuntime::SetAnchor(const glm::mat4& transform)
{
    if (!m_AnchorValid && Finite(glm::vec3(transform[3])))
        ResetAnchor(transform);
}
void VansParticleEmitterRuntime::ResetAnchor(const glm::mat4& transform)
{
    m_Anchor = transform; m_RenderRootPosition = glm::vec3(transform[3]);
    m_AnchorValid = Finite(m_RenderRootPosition);
}
uint32_t VansParticleEmitterRuntime::SpawnParticles(uint32_t requested, const VansParticleBirthContext& birth,
    float scale, float collectionBorn, bool detachedRoot)
{
    if (requested == 0)
        return 0;
    const auto capacity=m_Definition.m_MaxParticles;
    if (capacity == 0)
    {
        m_Sequence += requested;
        m_DroppedSpawns += requested;
        return 0;
    }
    const auto firstSequence = m_Sequence + 1;
    m_Sequence += requested;
    const uint32_t reserve = IsRibbon() && !detachedRoot
        && m_Ribbon->rootMode == VansRibbonRootMode::FollowSource ? 1u : 0u;
    const uint32_t limit = capacity > reserve ? capacity - reserve : 0u;
    const uint32_t alive = AliveCount();
    const uint32_t count = std::min(requested, limit > alive ? limit - alive : 0u);
    m_DroppedSpawns += requested - count;
    if (!count) return 0;
    if (m_Gpu) StoreBatch(count,firstSequence,birth,scale);
    else InitializeBirthRange(m_ParticlePool,alive,count,firstSequence,birth,scale,collectionBorn);
    return count;
}

void VansParticleEmitterRuntime::InitializeBirthRange(VansParticlePool& pool, uint32_t start, uint32_t count,
    uint64_t firstSequence, const VansParticleBirthContext& birth, float scale, float collectionBorn)
{
    const auto& transform = birth.localToWorld;
    const auto normal = pool.m_SurfaceNormal.empty() ? glm::vec3(0) : UnitNormal(glm::vec3(transform[1]));
    const uint32_t end = start + count;
    for (uint32_t i=start; i<end; ++i)
    {
        pool.m_SeedRandom[i] = NextRandomSeed();
        pool.m_Position[i] = glm::vec3(transform[3]);
        if (!pool.m_SurfaceNormal.empty()) pool.m_SurfaceNormal[i] = normal;
        pool.m_Velocity[i] = glm::vec3(0);
        pool.m_Color[i] = glm::vec4(1);
        pool.m_Size[i] = pool.m_InitialSize[i] = 1;
        pool.m_Rotation[i] = pool.m_Age[i] = pool.m_NormalizedAge[i] = 0;
        pool.m_LifeTime[i] = 1;
        pool.m_StepDelta[i] = birth.At(i-start).stepDelta;
        if (!pool.m_CollectionBornTime.empty()) pool.m_CollectionBornTime[i] = collectionBorn;
        if (!pool.m_RibbonId.empty()) pool.m_RibbonId[i] = m_RibbonId;
        if (!pool.m_SpawnSequence.empty()) pool.m_SpawnSequence[i] = firstSequence + i-start;
        if (!pool.m_AngularVelocity.empty()) pool.m_AngularVelocity[i] = 0;
        if (!pool.m_FrameIndex.empty()) pool.m_FrameIndex[i] = 0;
    }
    pool.m_AliveCount = end;
    for (const auto& module : m_Definition.m_InitModules)
        if (module && module->m_Enabled) module->ExecuteInit(pool, start, end, birth);
    for (uint32_t i=start; i<end; ++i) pool.m_InitialSize[i] = (pool.m_Size[i] *= scale);
    for (const auto& module : m_Definition.m_UpdateModules)
        if (module && module->m_Enabled) module->ExecuteInit(pool, start, end, birth);
    if (m_Trail) for (uint32_t i=start;i<end;++i) m_Trail->Begin(pool,i);
}
void VansParticleEmitterRuntime::EmitBurst(uint32_t count, const glm::mat4& transform)
{
    SetAnchor(transform);
    const auto previous=m_Batches.size();
    if (!m_UsesEmissionPoints) SpawnParticles(count, {transform, {0, float(m_CollectionTime)}});
    else for (const auto& entry : m_EmissionPoints)
        if (entry.point.active && entry.point.bornTime<=m_EmissionTime)
            SpawnParticles(count,{PointTransform(entry.point),{0,std::max(0.f,float(m_CollectionTime-entry.point.bornTime))}},
                entry.point.scale,entry.point.bornTime);
    for (size_t i=previous;i<m_Batches.size();++i) m_Batches[i].firstStep=-1;
}
void VansParticleEmitterRuntime::DetachRoot()
{
    if (!m_RootAttached) return;
    m_RootAttached = false;
    auto& pool = m_ParticlePool;
    if (!m_AnchorValid || !pool.m_AliveCount) return;
    glm::vec3 velocity(0);
    uint64_t newest = 0;
    for (uint32_t i=0; i<pool.m_AliveCount; ++i)
        if (pool.m_RibbonId[i] == m_RibbonId && pool.m_SpawnSequence[i] > newest)
        { newest = pool.m_SpawnSequence[i]; velocity = pool.m_Velocity[i]; }
    if (!newest) return;
    const auto index = pool.m_AliveCount;
    auto anchor = m_Anchor; anchor[3] = glm::vec4(m_RenderRootPosition,1);
    if (SpawnParticles(1, {anchor, {0, float(m_CollectionTime)}}, 1, 0, true))
    {
        pool.m_Velocity[index] = velocity;
        pool.m_Size[index] = pool.m_InitialSize[index] = m_Ribbon->rootWidth;
        pool.m_Color[index] = m_Ribbon->rootColor;
    }
}
void VansParticleEmitterRuntime::StopEmitting(bool forceDetach)
{
    if (IsRibbon() && (forceDetach || m_Ribbon->stopAttachment == VansRibbonStopAttachment::DetachOnStop))
        DetachRoot();
}
void VansParticleEmitterRuntime::ResumeEmission()
{
    // 已脱离的旧尾不能重新接回源；仍附着时保持原来的连接身份。
    if (!IsRibbon() || m_RootAttached) return;
    ++m_RibbonId;
    m_RootAttached = m_Ribbon->rootMode == VansRibbonRootMode::FollowSource;
}
void VansParticleEmitterRuntime::Schedule(EmissionState& state, const glm::mat4& from,
    const glm::mat4& to, float seconds, float offset, float fullStep, float scale, bool drop, float collectionBorn)
{
    const auto& spawn=m_Definition.m_SpawnConfig;
    if (spawn.m_Type==VansSpawnType::RateOverTime && spawn.m_Rate>0)
    {
        const double previous=state.accum, amount=previous+spawn.m_Rate*double(seconds);
        const auto count=static_cast<uint64_t>(std::floor(amount+1.0e-7));
        state.accum=std::max(0.0,amount-count);
        const auto accepted=drop ? 0u : static_cast<uint32_t>(std::min<uint64_t>(count,m_Definition.m_MaxParticles-AliveCount()));
        const auto birthTime = [&](uint32_t index) {
            return std::clamp(float((index+1.0-previous)/spawn.m_Rate),0.0f,seconds);
        };
        const auto timing = [&](float born) {
            return VansParticleBirthTime{fullStep-offset-born,
                std::max(0.f,float(m_CollectionTime+offset+born-collectionBorn))};
        };
        if (accepted > 1 && from == to)
        {
            // Particle-local RNG and birth times preserve subframe integration. Only
            // a stationary emitter can share the module transform across the batch.
            constexpr uint32_t batchSize = 256;
            std::array<VansParticleBirthTime,batchSize> times;
            for (uint32_t first=0;first<accepted;)
            {
                const uint32_t batch = std::min(batchSize,accepted-first);
                for (uint32_t j=0;j<batch;++j) times[j] = timing(birthTime(first+j));
                SpawnParticles(batch,{from,{},times.data()},scale,collectionBorn);
                first += batch;
            }
        }
        else for (uint32_t i=0;i<accepted;++i)
        {
            const float born=birthTime(i);
            SpawnParticles(1,{SampleTransform(from,to,seconds>0 ? born/seconds : 1),timing(born)},scale,collectionBorn);
        }
        m_Sequence+=count-accepted; m_DroppedSpawns+=count-accepted;
    }
    else if (spawn.m_Type==VansSpawnType::Burst)
    {
        for (std::size_t i=0;i<spawn.m_Bursts.size();++i)
        {
            const auto& burst=spawn.m_Bursts[i]; auto& cycle=state.bursts[i];
            const double end=state.age+seconds;
            uint64_t total=burst.interval>0 && end>=burst.time
                ? uint64_t(std::floor((end-burst.time)/burst.interval+1.0e-7))+1 : (end>=burst.time ? 1u : 0u);
            if (burst.cycles) total=std::min<uint64_t>(total,burst.cycles);
            while (!drop && cycle.cyclesDone<total && AliveCount()<m_Definition.m_MaxParticles)
            {
                const float born=std::clamp(float(burst.time+cycle.cyclesDone*double(burst.interval)-state.age),0.0f,seconds);
                SpawnParticles(burst.count,{SampleTransform(from,to,seconds>0 ? born/seconds : 1),
                    {fullStep-offset-born,std::max(0.f,float(m_CollectionTime+offset+born-collectionBorn))}},scale,collectionBorn);
                ++cycle.cyclesDone;
            }
            if (total>cycle.cyclesDone)
            { m_DroppedSpawns+=(total-cycle.cyclesDone)*burst.count; cycle.cyclesDone=total; }
        }
    }
    state.age+=seconds;
}
void VansParticleEmitterRuntime::ScheduleInputs(float seconds, const glm::mat4& transform, bool drop)
{
    if (!m_UsesEmissionPoints) Schedule(m_DefaultEmission,m_Anchor,transform,seconds,0,seconds,1,drop);
    else for (auto& entry : m_EmissionPoints)
    {
        if (!entry.point.active || entry.point.bornTime>m_EmissionTime+seconds) continue;
        const float offset=std::clamp(float(entry.point.bornTime-m_EmissionTime),0.0f,seconds);
        const auto world=PointTransform(entry.point);
        Schedule(entry.emission,world,world,seconds-offset,offset,seconds,entry.point.scale,drop,entry.point.bornTime);
    }
    m_EmissionTime+=seconds;
}
void VansParticleEmitterRuntime::Skip(float seconds, const glm::mat4& transform, bool emitting)
{
    emitting = emitting && m_Enabled;
    DetachRoot();
    ++m_RibbonId;
    ++m_Sequence;
    ++m_BreakCount;
    auto& pool = m_ParticlePool;
    if (m_Gpu) AdvanceBatches(seconds,true);
    else for (uint32_t i=0; i<pool.m_AliveCount;)
    {
        pool.m_Age[i] += seconds;
        if (pool.m_Age[i] >= pool.m_LifeTime[i]) pool.SwapRemoveAt(i);
        else { pool.m_NormalizedAge[i] = pool.m_Age[i] / pool.m_LifeTime[i]; ++i; }
    }
    if (m_Trail) for (uint32_t i=0;i<pool.m_AliveCount;++i) m_Trail->Begin(pool,i);
    if (emitting) ScheduleInputs(seconds,transform,true);
    m_Anchor = transform; m_AnchorValid = Finite(glm::vec3(transform[3]));
    m_RootAttached = emitting && IsRibbon() && m_Ribbon->rootMode == VansRibbonRootMode::FollowSource;
}
void VansParticleEmitterRuntime::Update(float deltaTime, const glm::mat4& transform, bool emitting)
{
    if (!std::isfinite(deltaTime) || deltaTime < 0) return;
    emitting = emitting && m_Enabled;
    SetAnchor(transform);
    if (!Finite(glm::vec3(transform[3]))) { StopEmitting(true); emitting = false; }
    const glm::mat4 current = Finite(glm::vec3(transform[3])) ? transform : m_Anchor;
    if (IsRibbon() && glm::distance(glm::vec3(m_Anchor[3]), glm::vec3(current[3])) > m_Ribbon->maxSegmentLength)
    {
        DetachRoot(); ++m_RibbonId; ++m_Sequence; ++m_BreakCount;
        m_Anchor = current;
        m_RootAttached = emitting && m_Ribbon->rootMode == VansRibbonRootMode::FollowSource;
    }
    auto& pool = m_ParticlePool;
    if (m_Gpu)
    {
        if (emitting) ScheduleInputs(deltaTime,current,false);
        AdvanceBatches(deltaTime,false);
        m_Anchor=current;
        return;
    }
    std::fill_n(pool.m_StepDelta.begin(), pool.m_AliveCount, deltaTime);
    if (emitting) ScheduleInputs(deltaTime,current,false);
    // 年龄先求到本步结束，曲线只计算本次值，不逐帧累乘。
    for (uint32_t i=0; i<pool.m_AliveCount;)
    {
        pool.m_Age[i] += pool.m_StepDelta[i];
        if (pool.m_Age[i] >= pool.m_LifeTime[i] || !Finite(pool.m_Position[i])) pool.SwapRemoveAt(i);
        else { pool.m_NormalizedAge[i] = pool.m_Age[i]/pool.m_LifeTime[i]; ++i; }
    }
    for (const auto& module : m_Definition.m_UpdateModules)
        if (module && module->m_Enabled) module->Execute(pool, deltaTime, current);
    for (uint32_t i=0; i<pool.m_AliveCount; ++i)
        pool.m_Position[i] += pool.m_Velocity[i] * pool.m_StepDelta[i];
    if (m_Trail) m_Trail->Step(pool);
    m_Anchor = current;
}
void VansParticleEmitterRuntime::FillInstanceData(uint32_t outputIndex,
    VansParticleFrameData& frame, float effectAge, float effectSeconds) const
{
    const auto& renderer = m_Definition.m_Outputs.at(outputIndex);
    auto& out = frame.instances;
    auto& identities = frame.surfaceIdentities;
    const uint32_t count = m_ParticlePool.m_AliveCount;
    if (!count) return;
    std::vector<uint32_t> order;
    const auto orderMode = renderer.m_SimulationOrder;
    if (orderMode == VansParticleSimulationOrder::OldestFirst ||
        orderMode == VansParticleSimulationOrder::NewestFirst)
    {
        order.resize(count);
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            return orderMode == VansParticleSimulationOrder::OldestFirst
                ? m_ParticlePool.m_Age[a] > m_ParticlePool.m_Age[b]
                : m_ParticlePool.m_Age[a] < m_ParticlePool.m_Age[b];
        });
    }
    const bool isCard = renderer.m_LightingMode == VansParticleLightingMode::SpriteCard;
    const auto& card = renderer.m_Card;
    const float sizeFactor = isCard ? card.sizeOverEffect.Evaluate(effectAge) : 1.f;
    const float breakup = isCard ? card.breakupWeightOverEffect.Evaluate(effectAge) : 0.f;
    const bool perPointAlpha = card.alphaClock == VansParticleCardAlphaClock::EmissionPointSeconds;
    const float alphaFactor = isCard && !perPointAlpha ? card.alphaOverEffect.Evaluate(
        card.alphaClock == VansParticleCardAlphaClock::NormalizedEffect ? effectAge : std::max(0.f, effectSeconds)) : 1.f;
    for (uint32_t j = 0; j < count; ++j)
    {
        const uint32_t i = order.empty() ? j : order[j];
        VansParticleInstanceData instance{};
        instance.m_WorldPosition = m_ParticlePool.m_Position[i];
        instance.m_Size = m_ParticlePool.m_Size[i];
        instance.m_Color = m_ParticlePool.m_Color[i];
        instance.m_Rotation = glm::radians(m_ParticlePool.m_Rotation[i]);
        instance.m_FrameIndex = m_ParticlePool.m_FrameIndex.empty() ? 0 : m_ParticlePool.m_FrameIndex[i];
        if (isCard)
        {
            instance.m_Size *= sizeFactor;
            if (perPointAlpha)
            {
                const float born = m_ParticlePool.m_CollectionBornTime.empty() ? 0.f : m_ParticlePool.m_CollectionBornTime[i];
                instance.m_Color.a *= card.alphaOverEffect.Evaluate(std::max(0.f, effectSeconds-born));
            }
            else instance.m_Color.a *= alphaFactor;
            if (!card.sequences.empty())
            {
                const auto& sequence = card.sequences[m_ParticlePool.m_SeedRandom[i] % card.sequences.size()];
                instance.m_FrameIndex = sequence.firstFrame + std::min(float(sequence.frameCount-1),
                    m_ParticlePool.m_NormalizedAge[i] * float(sequence.frameCount));
            }
            // Preserve the 48-byte instance ABI; only SpriteCard consumes these words.
            if (!m_ParticlePool.m_SurfaceNormal.empty())
            {
                const auto n = m_ParticlePool.m_SurfaceNormal[i];
                glm::vec2 oct = glm::vec2(n) / (std::abs(n.x)+std::abs(n.y)+std::abs(n.z));
                if (n.z < 0) oct = (glm::vec2(1)-glm::abs(glm::vec2(oct.y,oct.x))) *
                    glm::vec2(oct.x >= 0 ? 1 : -1, oct.y >= 0 ? 1 : -1);
                instance.m_Padding.x = glm::packSnorm2x16(oct);
            }
            instance.m_Padding.y = glm::packHalf2x16(glm::vec2(breakup, m_ParticlePool.m_NormalizedAge[i]));
        }
        if (renderer.m_Type==VansParticleRendererType::StretchedBillboard)
            frame.axes.push_back(m_ParticlePool.m_Velocity[i]);
        else if (renderer.m_Type==VansParticleRendererType::Beam)
        {
            const auto span=instance.m_WorldPosition-m_RenderRootPosition;
            instance.m_WorldPosition=m_RenderRootPosition+span*.5f;
            frame.axes.push_back(span);
        }
        out.push_back(instance);
        identities.push_back(m_ParticlePool.m_SpawnSequence[i]);
    }
}
void VansParticleEmitterRuntime::FillRibbonData(std::vector<VansParticleRibbonStrip>& strips) const
{
    if (!IsRibbon() || !m_Enabled) return;
    const auto& pool = m_ParticlePool;
    const auto& config = *m_Ribbon;
    std::vector<uint32_t> order(pool.m_AliveCount);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return pool.m_RibbonId[a] != pool.m_RibbonId[b] ? pool.m_RibbonId[a] < pool.m_RibbonId[b]
            : pool.m_SpawnSequence[a] > pool.m_SpawnSequence[b];
    });
    VansParticleRibbonStrip strip;
    auto flush = [&] {
        if (strip.points.size() > 1)
        {
            // 按世界距离柔化自由端，长度变化不移动幸存点的 UV。
            if (config.tipFadeDistance > 0)
            {
                float distance = 0;
                for (size_t i=strip.points.size(); i-- > 0;)
                {
                    if (i+1 < strip.points.size()) distance += glm::distance(strip.points[i].position,strip.points[i+1].position);
                    strip.points[i].color.a *= std::min(distance/config.tipFadeDistance,1.0f);
                }
            }
            strips.push_back(std::move(strip));
        }
        strip = {};
    };
    for (const auto index : order)
    {
        const uint64_t id = pool.m_RibbonId[index], sequence = pool.m_SpawnSequence[index];
        const auto position = pool.m_Position[index];
        if (!Finite(position)) { flush(); continue; }
        if (!strip.points.empty() && (strip.ribbonId != id || strip.points.back().sequence != sequence+1
            || glm::distance(strip.points.back().position, position) > config.maxSegmentLength)) flush();
        if (strip.points.empty())
        {
            strip.ribbonId = id;
            if (id == m_RibbonId && m_RootAttached && sequence == m_Sequence && pool.m_AliveCount < pool.m_MaxCount
                && glm::distance(m_RenderRootPosition, position) <= config.maxSegmentLength)
            {
                strip.hasSourceRoot = true;
                strip.points.push_back({m_RenderRootPosition, config.rootWidth, config.rootColor, 0, sequence+1});
            }
        }
        strip.points.push_back({position, pool.m_Size[index], pool.m_Color[index], pool.m_Age[index]*config.uvFlowSpeed, sequence});
    }
    flush();
}
void VansParticleEmitterRuntime::FillVolumetricInstanceData(
    std::vector<VansVolumetricParticleInstanceData>& outBuffer) const
{
    if (!m_Volume) return;
    const auto& volumetric = *m_Volume;

    const glm::vec3 albedo = glm::clamp(
        volumetric.m_SingleScatteringAlbedo, glm::vec3(0.0f), glm::vec3(1.0f));
    const glm::vec3 emissive = glm::max(volumetric.m_EmissivePerMeter, glm::vec3(0.0f));
    for (uint32_t i = 0; i < m_ParticlePool.m_AliveCount; ++i)
    {
        const glm::vec4 color = m_ParticlePool.m_Color[i];
        const float radius = 0.5f * std::max(m_ParticlePool.m_Size[i], 0.0f) *
            std::max(volumetric.m_RadiusScale, 0.0f);
        const float density = std::max(color.a, 0.0f) *
            std::max(volumetric.m_DensityMultiplier, 0.0f);
        if (radius <= 1.0e-5f || density <= 1.0e-7f)
            continue;

        VansVolumetricParticleInstanceData instance{};
        instance.m_WorldPositionRadius = glm::vec4(m_ParticlePool.m_Position[i], radius);
        instance.m_ScatteringAlbedoExtinction = glm::vec4(
            albedo * glm::max(glm::vec3(color), glm::vec3(0.0f)),
            std::max(volumetric.m_ExtinctionPerMeter, 0.0f) * density);
        instance.m_EmissiveAnisotropy = glm::vec4(
            emissive * glm::max(glm::vec3(color), glm::vec3(0.0f)),
            glm::clamp(volumetric.m_Anisotropy, -0.9f, 0.9f));
        instance.m_LightingEdgeCloud = glm::vec4(
            std::max(volumetric.m_DirectLightingScale, 0.0f),
            std::max(volumetric.m_SkyLightingScale, 0.0f),
            glm::clamp(volumetric.m_EdgeSoftness, 0.001f, 1.0f),
            volumetric.m_ReceiveCloudShadows ? 1.0f : 0.0f);
        instance.m_DistanceNoiseShadow = glm::vec4(
            std::max(volumetric.m_MaxDistanceMeters, 0.01f), volumetric.m_NoiseScaleMeters,
            volumetric.m_NoiseStrength, volumetric.m_CastSmokeShadow ? 1.f : 0.f);
        instance.m_NoisePhase = glm::vec4(volumetric.m_NoiseVelocity, volumetric.m_RollSpeed) *
            m_ParticlePool.m_Age[i];
        instance.m_Metadata.x = m_ParticlePool.m_SeedRandom[i];
        instance.m_Metadata.w = volumetric.m_InjectionPriority;
        outBuffer.push_back(instance);
    }
}
}
