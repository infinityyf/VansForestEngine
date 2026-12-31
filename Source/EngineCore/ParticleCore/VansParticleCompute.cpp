#include "VansParticleCompute.h"
#include "VansParticleEmitter.h"
#include <charconv>
#include <cctype>
#include <stdexcept>
#include <string_view>

namespace VansGraphics
{
namespace
{
class ExpressionParser
{
    std::string_view input;
    const glm::vec4& params;
    VansParticleProgram& program;
    size_t pos=0;
    int depth=0, stack=0;
    uint32_t reads=0,writes=0;
    [[noreturn]] void Error(const char* message) const
    {
        throw std::invalid_argument("GpuExpression at "+std::to_string(pos+1)+" - "+message);
    }
    void Space()
    {
        while (pos<input.size() && std::isspace(static_cast<unsigned char>(input[pos]))) ++pos;
    }
    bool Take(char token)
    {
        Space();
        if (pos>=input.size() || input[pos]!=token) return false;
        ++pos;
        return true;
    }
    void Require(char token)
    {
        if (!Take(token)) Error("unexpected token or missing punctuation");
    }
    std::string_view Name()
    {
        Space();
        size_t first=pos;
        while (pos<input.size() && (std::isalnum(static_cast<unsigned char>(input[pos])) || input[pos]=='.')) ++pos;
        if (first==pos) Error("expected a scalar name");
        return input.substr(first,pos-first);
    }
    int Field(std::string_view name)
    {
        constexpr std::string_view names[]={"position.x","position.y","position.z","size",
            "color.r","color.g","color.b","color.a","rotation","frame",
            "velocity.x","velocity.y","velocity.z","age","lifetime","t","seed",
            "param.x","param.y","param.z","param.w"};
        for (int i=0;i<21;++i) if (name==names[i]) return i;
        Error("unknown scalar");
    }
    void Emit(int op,int arg=0,float value=0)
    {
        if (op==1) reads|=1u<<arg;
        if (op==2) writes|=1u<<arg;
        if (op<2) ++stack;
        else if (op<=6 || op==14 || op==15) --stack;
        else if (op==16) stack-=2;
        if (stack<0 || stack>16 || program.words.size()>=512) Error("program exceeds 512 words or 16 stack slots");
        program.words.emplace_back(float(op),float(arg),value,0.f);
    }
    void Primary()
    {
        if (++depth>32) Error("expression nesting exceeds 32");
        if (Take('-')) { Primary(); Emit(7); }
        else if (Take('(')) { Sum(); Require(')'); }
        else if (pos<input.size() && (std::isdigit(static_cast<unsigned char>(input[pos])) || input[pos]=='.'))
        {
            float value=0;
            auto parsed=std::from_chars(input.data()+pos,input.data()+input.size(),value);
            if (parsed.ec!=std::errc{} || !std::isfinite(value)) Error("invalid number");
            pos=parsed.ptr-input.data();
            Emit(0,0,value);
        }
        else
        {
            auto name=Name();
            if (Take('('))
            {
                constexpr std::string_view functions[]={"sin","cos","abs","sqrt","saturate","frac","min","max","clamp"};
                int op=8;
                while (op<=16 && functions[op-8]!=name) ++op;
                if (op>16) Error("unknown function");
                Sum();
                if (op>=14) { Require(','); Sum(); }
                if (op==16) { Require(','); Sum(); }
                Require(')');
                Emit(op);
            }
            else
            {
                int index=Field(name);
                if (index>=17) Emit(0,0,params[index-17]);
                else Emit(1,index);
            }
        }
        --depth;
    }
    void Product()
    {
        Primary();
        for (;;) {
            if (Take('*')) { Primary(); Emit(5); }
            else if (Take('/')) { Primary(); Emit(6); }
            else return;
        }
    }
    void Sum()
    {
        Product();
        for (;;) {
            if (Take('+')) { Product(); Emit(3); }
            else if (Take('-')) { Product(); Emit(4); }
            else return;
        }
    }
public:
    ExpressionParser(const VansGpuExpression& node,VansParticleProgram& output)
        :input(node.code),params(node.param),program(output) {}
    void Parse(uint32_t nodeId)
    {
        const auto first=uint32_t(program.words.size());
        Space();
        if (pos==input.size() || input.size()>4096) Error("expected 1..4096 bytes");
        while (pos<input.size())
        {
            int field=Field(Name());
            if (field>=10) Error("assignment to read-only input");
            int op=Take('+') ? 3 : Take('-') ? 4 : Take('*') ? 5 : Take('/') ? 6 : 0;
            Require('=');
            const auto start=uint32_t(program.words.size());
            if (op) Emit(1,field);
            Sum();
            if (op) Emit(op);
            Emit(2,field);
            if (field==9)
            {
                program.frameFirst=start;
                program.frameWords=uint32_t(program.words.size())-start-1;
            }
            Require(';');
            Space();
        }
        program.expressions.push_back({nodeId,first,uint32_t(program.words.size())-first,reads,writes});
    }
};
}

void VansGpuExpression::Compile(VansParticleProgram& program) const
{
    ExpressionParser(*this,program).Parse(m_NodeId);
}

std::shared_ptr<const VansParticleProgram> CompileParticleProgram(const VansParticleEmitter& emitter)
{
    bool varying=emitter.m_SpawnConfig.m_Type==VansSpawnType::RateOverTime;
    for (const auto& module:emitter.m_InitModules)
        if (auto* life=dynamic_cast<const VansInitLifetimeModule*>(module.get()); life && life->m_Enabled)
            varying|=life->m_Lifetime.m_Mode!=FloatCurveMode::Constant ||
                life->m_CollectionAgeOperation!=VansParticleLifetimeAgeOperation::None;
    auto program=std::make_shared<VansParticleProgram>();
    for (const auto& op:emitter.m_UpdateModules)
    {
        if (!op || !op->m_Enabled) continue;
        if (const auto* spin=dynamic_cast<const VansUpdateRotationOverLifetime*>(op.get()))
            program->randomSpin|=spin->m_AngularVelocity.m_Mode==FloatCurveMode::RandomBetween;
        if (const auto* fade=dynamic_cast<const VansUpdateAlphaFadeModule*>(op.get()))
            for (const auto* part:{&fade->m_FadeIn,&fade->m_FadeOut})
                program->randomFade|=part->enabled && part->durationMin!=part->durationMax;
    }
    varying|=program->randomSpin || program->randomFade;
    program->perPointAge=varying;
    for (const auto& module:emitter.m_UpdateModules)
        if (const auto* node=dynamic_cast<const VansGpuForceField*>(module.get()); node && node->m_Enabled)
        {
            if (program->force || !(glm::length(node->axis)>1.e-5f))
                throw std::invalid_argument("GpuForceField requires one nonzero axis");
            program->force=VansParticleProgram::Force{
                {node->center,node->radius},{glm::normalize(node->axis),node->drag},
                {node->attraction,node->vortex,node->turbulence,node->duration}};
        }
    auto& words=program->words;
    if (varying) for (const auto& module:emitter.m_UpdateModules)
    {
        if (!module || !module->m_Enabled) continue;
        if (auto* size=dynamic_cast<const VansUpdateSizeOverLifetime*>(module.get()))
        {
            if (size->m_Curve.empty()) continue;
            words.emplace_back(17,3,float(size->m_Curve.size()),0);
            for (auto& key:size->m_Curve) words.emplace_back(key.t,key.value,0,0);
        }
        if (auto* color=dynamic_cast<const VansUpdateColorOverLifetime*>(module.get()))
        {
            const auto& stops=color->m_Gradient.m_Stops;
            for (int i=0;i<4;++i)
            {
                words.emplace_back(17,4+i,stops.empty() ? 1.f : float(stops.size()),i==3 && color->m_ScaleInitialAlpha ? 1 : 0);
                if (stops.empty()) words.emplace_back(0,1,0,0);
                for (auto& key:stops) words.emplace_back(key.t,key.color[i],0,0);
            }
        }
        if (auto* sprite=dynamic_cast<const VansUpdateSpriteAnimModule*>(module.get()))
        {
            program->spriteClock={sprite->m_Columns*sprite->m_Rows,sprite->m_FPS};
            words.emplace_back(18,program->spriteClock.x,program->spriteClock.y,0);
        }
        if (auto* fade=dynamic_cast<const VansUpdateAlphaFadeModule*>(module.get()))
        {
            auto emit=[&](const VansParticleAlphaFade& part,bool out)
            {
                if (!part.enabled) return;
                const int flags=(part.timeDomain==VansParticleFadeTimeDomain::Seconds ? 1 : 0) |
                    (out ? 2 : 0) | (part.easing==VansParticleFadeEasing::SmoothStep ? 4 : 0) |
                    (part.durationMin!=part.durationMax ? 8 : 0);
                words.emplace_back(19,flags,part.durationMin,fade->m_FadeInDelay);
            };
            if (fade->m_FadeInFirst) { emit(fade->m_FadeIn,false); emit(fade->m_FadeOut,true); }
            else { emit(fade->m_FadeOut,true); emit(fade->m_FadeIn,false); }
        }
        if (words.size()>512) throw std::invalid_argument("GPU particle curve program exceeds 512 words");
    }
    for (const auto& module:emitter.m_UpdateModules)
        if (auto* node=dynamic_cast<const VansGpuExpression*>(module.get()); node && node->m_Enabled)
            node->Compile(*program);
    return program;
}
}
