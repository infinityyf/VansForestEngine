#pragma once
#include "VansParticleEmitter.h"
#include "VansParticleFrameData.h"

namespace VansGraphics
{
// 一个存活粒子占用一个固定长度的环。粒子池紧凑化仅交换槽号。
class VansParticleTrailHistory
{
public:
    VansParticleTrailHistory(const VansParticleRendererConfig& config, VansParticlePool& pool);
    void Begin(const VansParticlePool& pool, uint32_t index);
    void Step(const VansParticlePool& pool);
    void Publish(const VansParticlePool& pool, std::vector<VansParticleRibbonStrip>& strips) const;
private:
    struct Ring { uint32_t first = 0, count = 0; };
    struct Sample
    {
        glm::vec3 position;
        float width;
        glm::vec4 color;
        float age;
        uint64_t id;
    };
    const VansParticleTrailConfig& m_Config;
    std::vector<Ring> m_Rings;
    std::vector<Sample> m_Samples;
    uint64_t m_NextPoint=1;
};
}
