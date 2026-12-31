#include "VansParticleCompute.h"
#include <stdexcept>
#include "VansParticleEmitterRuntime.h"
#include <algorithm>

namespace VansGraphics
{
namespace
{
#include "../../../EngineAssets/Shaders/Particle/ParticleProgram.glsl"
#include "../../../EngineAssets/Shaders/Particle/ParticleForce.glsl"

ParticleFlow FieldAt(const VansParticleGpuBatch& batch,const VansParticleBirthRecord& birth)
{
    ParticleFlow flow{vec3(0),vec3(0),0};
    if (!batch.program || !batch.program->force) return flow;
    const auto& f=*batch.program->force;
    return AdvanceField(flow,vec3(birth.positionSize),vec3(birth.velocityAngle),batch.age,
        f.centerRadius,f.axisDrag,f.strength);
}

bool IsKinematic(const VansParticleModule& op)
{
    return dynamic_cast<const VansUpdateGravityModule*>(&op) ||
        dynamic_cast<const VansUpdateVelocityOverLifetime*>(&op) ||
        dynamic_cast<const VansUpdateRotationOverLifetime*>(&op);
}
// All particles in a page share the same integration steps. The allowed operators act linearly or
// affinely on birth attributes. Evaluate two basis colors and unit size with
// the existing module implementations in author order, once per page.
void EvaluatePage(const VansParticleEmitter& definition, VansParticleGpuBatch& batch,
                  float dt, float drag, const glm::vec2& fade)
{
    thread_local VansParticlePool values;
    if (!values.m_MaxCount)
    {
        values.Resize(2);
        values.m_AliveCount=2;
        values.AllocFrameIndex();
        values.AllocAlphaFade();
        values.AllocInitialAlpha();
    }
    for (uint32_t i=0;i<2;++i)
    {
        values.m_Age[i]=batch.age;
        values.m_LifeTime[i]=batch.lifetime;
        values.m_NormalizedAge[i]=batch.age/batch.lifetime;
        values.m_StepDelta[i]=dt;
        values.m_Velocity[i]=batch.velocityChange;
        values.m_InitialSize[i]=1.f;
        values.m_Size[i]=batch.sizeScale;
        values.m_Rotation[i]=batch.angleDegrees;
        values.m_FrameIndex[i]=batch.sprite;
        values.m_Color[i]=batch.colorOffset+float(i)*batch.colorScale;
        values.m_InitialAlpha[i]=float(i);
        values.m_AlphaFade[i]=glm::vec3(float(i),fade);
    }
    for (const auto& module:definition.m_UpdateModules)
        if (module && module->m_Enabled && (!batch.program->perPointAge || IsKinematic(*module))) module->Execute(values,dt,glm::mat4(1));
    batch.velocityChange=values.m_Velocity[0];
    if (drag>0) batch.velocityScale*=std::exp(-drag*dt);
    batch.sizeScale=values.m_Size[0];
    batch.angleDegrees=values.m_Rotation[0];
    batch.sprite=values.m_FrameIndex[0];
    batch.colorOffset=values.m_Color[0];
    batch.colorScale=values.m_Color[1]-batch.colorOffset;
}
}
VansParticleInstanceData VansParticleGpuBatch::Sample(size_t index) const
{
    const auto& seed=page->records[index];
    const auto flow=FieldAt(*this,seed);
    const auto position=glm::vec3(seed.positionSize)+glm::vec3(seed.velocityAngle)*integratedSeconds+displacement+DisplayField(flow,age);
    const auto velocity=glm::vec3(seed.velocityAngle)*velocityScale+velocityChange+flow.speed;
    const auto color=seed.color*colorScale+colorOffset;
    const auto style=page->styles.empty() ? glm::vec4(0) : page->styles[index];
    const float elapsed=age+seed.timing.y;
    float reg[17]={position.x,position.y,position.z,seed.positionSize.w*sizeScale,
        color.r,color.g,color.b,color.a,seed.velocityAngle.w+glm::radians(angleDegrees)+style.x*age,sprite,
        velocity.x,velocity.y,velocity.z,elapsed,seed.timing.x,elapsed/seed.timing.x,seed.timing.z};
    if (program && !program->words.empty())
        RunParticleProgram(program->words.data(),0,uint32_t(program->words.size()),reg,style);
    VansParticleInstanceData result{};
    result.m_WorldPosition={reg[0],reg[1],reg[2]};
    result.m_Size=reg[3];
    result.m_Color={reg[4],reg[5],reg[6],reg[7]*alpha};
    result.m_Rotation=reg[8];
    result.m_FrameIndex=reg[9];
    return result;
}

bool VansParticleGpuBatch::FrameRange(glm::vec2& range) const
{
    range=glm::vec2(sprite);
    if (!program) return true;
    const glm::vec2 elapsed(age,age+page->maxInitialAge);
    const auto normalized=elapsed/glm::vec2(page->longestLife,page->shortestLife);
    const auto valid=[](glm::vec2 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && v.x<=v.y &&
               std::max(std::abs(v.x),std::abs(v.y))<65536.f;
    };
    // Outward bounds cover float contractions and division near a frame seam.
    const auto widen=[](glm::vec2 v) {
        return v+glm::vec2(-1,1)*(std::max(std::abs(v.x),std::abs(v.y))+1.f)*1.e-6f;
    };
    if (!program->frameWords)
    {
        const auto clock=program->spriteClock;
        if (clock.x<=0) return valid(range);
        if (clock.y>0)
        {
            const auto f=glm::max(widen(elapsed*clock.y),glm::vec2(0));
            const float loop=std::floor(f.x/clock.x);
            if (loop!=std::floor(f.y/clock.x) || !valid(f)) return false;
            range=f-loop*clock.x;
        }
        else range=glm::min(widen(normalized*clock.x),glm::vec2(clock.x-1.f));
        return valid(range);
    }
    // Analyze just the final assignment per page, never run a point kernel on
    // the render thread. Arbitrary register reads or nonlinear ops opt out.
    if (program->frameWords>32) return false;
    glm::vec2 stack[16];
    int top=0;
    for (uint32_t i=0;i<program->frameWords;++i)
    {
        const auto word=program->words[program->frameFirst+i];
        const int op=int(word.x);
        if (op==0) stack[top++]=glm::vec2(word.z);
        else if (op==1)
        {
            switch (int(word.y))
            {
            case 13: stack[top++]=glm::max(widen(elapsed),glm::vec2(0)); break;
            case 14: stack[top++]={page->shortestLife,page->longestLife}; break;
            case 15: stack[top++]=widen(normalized); break;
            case 16: stack[top++]={0,1}; break;
            default: return false;
            }
        }
        else if (op>=3 && op<=5 && top>=2)
        {
            const auto b=stack[--top],a=stack[top-1];
            if (op==3) stack[top-1]=widen(a+b);
            else if (op==4) stack[top-1]=widen(a-glm::vec2(b.y,b.x));
            else
            {
                const auto lo=glm::min(a*b.x,a*b.y),hi=glm::max(a*b.x,a*b.y);
                stack[top-1]=widen({std::min(lo.x,lo.y),std::max(hi.x,hi.y)});
                if (a.x>=0 && b.x>=0) stack[top-1].x=std::max(0.f,stack[top-1].x);
            }
        }
        else if (op==13 && top)
        {
            auto& f=stack[top-1];
            if (std::floor(f.x)!=std::floor(f.y)) return false;
            f=glm::clamp(widen(f-std::floor(f.x)),0.f,1.f);
        }
        else return false;
        if (!valid(stack[top-1])) return false;
    }
    if (top!=1) return false;
    range=glm::max(stack[0],glm::vec2(0));
    return true;
}

std::string VansParticleEmitter::GpuRestriction() const
{
    for (const auto& module:m_UpdateModules)
    {
        if (!module || !module->m_Enabled) continue;
        auto* update=module.get();
        if (dynamic_cast<const VansGpuForceField*>(update) || dynamic_cast<const VansGpuExpression*>(update) ||
            dynamic_cast<const VansUpdateGravityModule*>(update) ||
            dynamic_cast<const VansUpdateColorOverLifetime*>(update) ||
            dynamic_cast<const VansUpdateSizeOverLifetime*>(update) ||
            dynamic_cast<const VansUpdateSpriteAnimModule*>(update)) continue;
        if (auto* velocity=dynamic_cast<const VansUpdateVelocityOverLifetime*>(update))
        {
            if (velocity->m_TurbulenceEnabled) return "GPU batches cannot share per-particle turbulence";
            continue;
        }
        if (auto* rotation=dynamic_cast<const VansUpdateRotationOverLifetime*>(update))
        {
            const auto mode=rotation->m_AngularVelocity.m_Mode;
            if (mode!=FloatCurveMode::Constant && mode!=FloatCurveMode::RandomBetween)
                return "GPU angular velocity supports constant or random speed, not time curves";
            continue;
        }
        if (dynamic_cast<const VansUpdateAlphaFadeModule*>(update)) continue;
        return "Update module has no particle batch implementation";
    }
    bool enabled=false;
    for (const auto& out:m_Outputs)
    {
        if (!out.m_Enabled) continue;
        enabled=true;
        if ((out.m_Type!=VansParticleRendererType::Billboard && out.m_Type!=VansParticleRendererType::Mesh) ||
            out.m_LightingMode==VansParticleLightingMode::SpriteCard)
            return "GPU requires a Billboard or Mesh with Unlit, SixWayLit, MeshLit or ProjectGLSL";
        if (out.m_SimulationOrder!=VansParticleSimulationOrder::Stable)
            return "GPU requires Stable simulation order";
    }
    try { CompileParticleProgram(*this); }
    catch (const std::invalid_argument& e) { return e.what(); }
    return enabled ? "" : "GPU requires an active surface";
}
bool VansParticleEmitter::UsesGpuBatches() const
{
    if (m_Backend==VansParticleBackend::CPU) return false;
    if (m_Backend==VansParticleBackend::Auto && std::none_of(m_UpdateModules.begin(),m_UpdateModules.end(),
        [](auto& node){return node && node->m_Enabled && (dynamic_cast<const VansGpuExpression*>(node.get()) ||
            dynamic_cast<const VansGpuForceField*>(node.get()));}))
    {
        const auto& spawn=m_SpawnConfig;
        if (m_MaxParticles<4096) return false;
        if (spawn.m_Type==VansSpawnType::RateOverTime ? spawn.m_Rate<4096 :
            spawn.m_Type==VansSpawnType::Event ? spawn.m_EventCount<4096 :
            std::none_of(spawn.m_Bursts.begin(),spawn.m_Bursts.end(),[](auto& b){return b.count>=4096;}))
            return false;
    }
    return GpuRestriction().empty();
}
void VansParticleEmitterRuntime::InitializeBackend()
{
    m_Gpu=m_Definition.UsesGpuBatches();
    if (!m_Gpu) return;
    m_Program=CompileParticleProgram(m_Definition);
    for (const auto& module:m_Definition.m_UpdateModules)
    {
        if (!module || !module->m_Enabled) continue;
        if (const auto* gravity=dynamic_cast<const VansUpdateGravityModule*>(module.get()))
        {
            m_Gravity+=gravity->m_Gravity;
            continue;
        }
        if (dynamic_cast<const VansGpuForceField*>(module.get()) || dynamic_cast<const VansGpuExpression*>(module.get()) ||
            (m_Program->perPointAge && !IsKinematic(*module))) continue;
        m_BatchOperators=true;
        if (const auto* fade=dynamic_cast<const VansUpdateAlphaFadeModule*>(module.get()))
            m_UniformFade={fade->m_FadeIn.durationMin,fade->m_FadeOut.durationMin};
        if (const auto* drag=dynamic_cast<const VansUpdateVelocityOverLifetime*>(module.get()))
            m_BatchDrag+=std::max(0.f,drag->m_Drag);
    }
}
void VansParticleEmitterRuntime::StoreBatch(uint32_t count,uint64_t firstSequence,
    const VansParticleBirthContext& birth,float scale)
{
    constexpr uint32_t chunk=256;
    thread_local VansParticlePool pool;
    if (!pool.m_MaxCount) pool.Resize(chunk);
    auto page=std::make_shared<VansParticleBirthPage>();
    page->firstIdentity=firstSequence;
    page->records.reserve(count);
    const bool styled=m_Program->randomSpin || m_Program->randomFade;
    if (styled) page->styles.reserve(count);
    const bool varying=m_Program->perPointAge;
    if (varying) page->expires.reserve(count);
    glm::dvec3 center(0),velocity(0);
    for (uint32_t base=0;base<count;base+=chunk)
    {
        const auto size=std::min(chunk,count-base);
        auto context=birth;
        if (context.times) context.times+=base;
        InitializeBirthRange(pool,0,size,firstSequence+base,context,scale,0.f);
        if (context.times)
        {
            // Integrate the fractional birth step once. Every later step uses the
            // shared page transform. Normalized-age operators execute per point.
            for (auto& update:m_Definition.m_UpdateModules)
                if (update && update->m_Enabled && IsKinematic(*update))
                    update->Execute(pool,std::max(0.f,context.At(0).stepDelta),context.localToWorld);
        }
        for (uint32_t i=0;i<size;++i)
        {
            const float initial=context.times ? std::max(0.f,pool.m_StepDelta[i]) : 0.f;
            const float life=pool.m_LifeTime[i];
            page->maxInitialAge=std::max(page->maxInitialAge,initial);
            page->shortestLife=std::min(page->shortestLife,life);
            page->longestLife=std::max(page->longestLife,life);
            const auto position=pool.m_Position[i]+pool.m_Velocity[i]*initial;
            page->records.push_back({{position,pool.m_Size[i]},
                {pool.m_Velocity[i],glm::radians(pool.m_Rotation[i])},pool.m_Color[i],
                {life,initial,float(pool.m_SeedRandom[i])/4294967295.f,life-initial}});
            if (styled)
            {
                const auto fade=m_Program->randomFade ? pool.m_AlphaFade[i] : glm::vec3(0);
                const auto spin=m_Program->randomSpin ? glm::radians(pool.m_AngularVelocity[i]) : 0.f;
                page->styles.emplace_back(spin,fade.y,fade.z,0.f);
            }
            if (varying) page->expires.push_back(life-initial);
            center+=glm::dvec3(position);
            velocity+=glm::dvec3(pool.m_Velocity[i]);
        }
    }
    std::sort(page->expires.begin(),page->expires.end());
    m_GpuAlive+=count;
    page->center=glm::vec3(center/double(count));
    page->meanVelocity=glm::vec3(velocity/double(count));
    auto& batch=m_Batches.emplace_back();
    batch.page=std::move(page);
    batch.program=m_Program;
    batch.alive=count;
    batch.lifetime=varying ? batch.page->expires.back() : pool.m_LifeTime[0];
    batch.firstStep=birth.times ? 0.f : birth.At(0).stepDelta;
}

static void ReclaimSparsePage(VansParticleGpuBatch& batch)
{
    // Copy on write. Previously published frames may still own the old page.
    const auto& old=*batch.page;
    auto next=std::make_shared<VansParticleBirthPage>();
    // A superset of the live interval is still safe after compaction.
    next->maxInitialAge=old.maxInitialAge;
    next->shortestLife=old.shortestLife;
    next->longestLife=old.longestLife;
    next->records.reserve(batch.alive);
    if (!old.styles.empty()) next->styles.reserve(batch.alive);
    next->identities.reserve(batch.alive);
    next->expires.assign(old.expires.end()-batch.alive,old.expires.end());
    glm::dvec3 center(0),velocity(0);
    for (size_t i=0;i<old.records.size();++i)
    {
        if (!batch.Visible(i)) continue;
        next->records.push_back(old.records[i]);
        if (!old.styles.empty()) next->styles.push_back(old.styles[i]);
        next->identities.push_back(old.Identity(i));
        center+=glm::dvec3(old.records[i].positionSize);
        velocity+=glm::dvec3(old.records[i].velocityAngle);
    }
    next->center=glm::vec3(center/double(batch.alive));
    next->meanVelocity=glm::vec3(velocity/double(batch.alive));
    batch.page=std::move(next);
}

void VansParticleEmitterRuntime::AdvanceBatches(float seconds,bool skipped)
{
    uint32_t alive=0;
    for (auto& batch:m_Batches)
    {
        const auto dt=batch.firstStep>=0 ? batch.firstStep : seconds;
        batch.firstStep=-1;
        batch.age+=dt;
        if (batch.age>=batch.lifetime) continue;
        if (!batch.page->expires.empty())
        {
            const auto& times=batch.page->expires;
            batch.alive=uint32_t(times.end()-std::upper_bound(times.begin(),times.end(),batch.age));
            if (batch.alive<=times.size()/2) ReclaimSparsePage(batch);
        }
        if (!skipped)
        {
            // Match the CPU semi-implicit step, including birth in the middle of a frame.
            if (m_BatchOperators) EvaluatePage(m_Definition,batch,dt,m_BatchDrag,m_UniformFade);
            else batch.velocityChange+=m_Gravity*dt;
            batch.integratedSeconds+=batch.velocityScale*dt;
            batch.displacement+=batch.velocityChange*dt;
        }
        alive+=batch.alive;
    }
    m_Batches.erase(std::remove_if(m_Batches.begin(),m_Batches.end(),
        [](const auto& b){return b.age>=b.lifetime;}),m_Batches.end());
    m_GpuAlive=alive;
}
bool VansParticleEmitterRuntime::SamplePoint(uint32_t index,VansParticlePointSample& sample) const
{
    const auto& p=m_ParticlePool;
    if (index>=AliveCount()) return false;
    if (!m_Gpu)
    {
        sample={p.m_Position[index],p.m_Velocity[index],p.m_Size[index],p.m_Color[index].a,p.m_Age[index],p.m_LifeTime[index]};
        return true;
    }
    for (auto& batch:m_Batches)
    {
        const uint32_t count=batch.alive;
        if (index<count)
        {
            if (count!=batch.page->records.size())
            {
                uint32_t slot=0;
                for (;slot<batch.page->records.size();++slot)
                    if (batch.Visible(slot) && index--==0) break;
                index=slot;
            }
            const auto& seed=batch.page->records[index];
            const auto point=batch.Sample(index);
            sample={point.m_WorldPosition,glm::vec3(seed.velocityAngle)*batch.velocityScale+batch.velocityChange+FieldAt(batch,seed).speed,
                point.m_Size,point.m_Color.a,batch.age+seed.timing.y,seed.timing.x};
            return true;
        }
        index-=count;
    }
    return false;
}
// Capture's CPU coverage and identity planner needs precise world-space data.
// The normal GPU path never calls this expansion or maps GPU-written records.
void VansParticleFrameData::ExpandGpuBatches(VansParticleFrameData& dst) const
{
    dst=*this;
    dst.gpuBatches.clear();
    dst.instances.reserve(SurfaceCount());
    dst.surfaceIdentities.reserve(SurfaceCount());
    std::vector<uint32_t> first;
    for (const auto& batch:gpuBatches)
    {
        first.push_back(uint32_t(dst.instances.size()));
        for (size_t i=0;i<batch.page->records.size();++i)
        {
            if (!batch.Visible(i)) continue;
            dst.instances.push_back(batch.Sample(i));
            dst.surfaceIdentities.push_back(batch.page->Identity(i));
        }
    }
    for (auto& range:dst.outputs)
        if (range.gpuBatch!=UINT32_MAX)
        {
            range.surfaceFirst=first.at(range.gpuBatch);
            range.gpuBatch=UINT32_MAX;
            range.gpuBatchCount=0;
        }
}
}
