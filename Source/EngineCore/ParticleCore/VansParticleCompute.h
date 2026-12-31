#pragma once
#include "Modules/VansParticleModule.h"
#include <memory>
#include <optional>

namespace VansGraphics
{
class VansParticleEmitter;
// Optional world-space force acting on the birth trajectory. One module owns
// the integrated displacement and velocity, then expressions style the result.
class VansGpuForceField final : public VansParticleModule
{
public:
    glm::vec3 center{0},axis{0,1,0};
    float radius=4,drag=1,attraction=1,vortex=2,turbulence=0,duration=4;
    void Execute(VansParticlePool&,float,const glm::mat4&) const override {}
};
struct VansParticleProgram
{
    struct Force
    {
        glm::vec4 centerRadius,axisDrag,strength;
    };
    std::optional<Force> force;
    // One vec4 per instruction or inline curve key. Never accepts user bytecode.
    std::vector<glm::vec4> words;
    bool perPointAge=false,randomSpin=false,randomFade=false;
    // Last write to the frame register. Zero words uses the page sprite.
    uint32_t frameFirst=0,frameWords=0;
    glm::vec2 spriteClock{0}; // frame count and FPS for a per-point clock
    // Each expression is a scalar Float32 kernel invoked once per living point.
    // Derive its actual register access from the checked source to prevent stale declarations.
    struct Expression
    {
        uint32_t nodeId,first,count,reads,writes;
        static constexpr const char* scope="PerLiveParticle";
        static constexpr const char* scalarType="Float32";
    };
    std::vector<Expression> expressions;
};

class VansGpuExpression final : public VansParticleModule
{
public:
    std::string code="position.y += sin(age * 3 + seed * 6.283185) * param.x;";
    glm::vec4 param{0.1f,0,0,0};
    // Runs after integration, never mutates the emitter's simulation storage.
    void Execute(VansParticlePool&,float,const glm::mat4&) const override {}
    void Compile(VansParticleProgram& program) const;
};
std::shared_ptr<const VansParticleProgram> CompileParticleProgram(const VansParticleEmitter& emitter);
}
