#include "VansParticleTrailHistory.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace VansGraphics
{
VansParticleTrailHistory::VansParticleTrailHistory(const VansParticleRendererConfig& output, VansParticlePool& pool)
    : m_Config(output.m_Trail)
{
    const auto n=uint64_t(pool.m_MaxCount)*m_Config.samples;
    if (m_Config.samples<2 || m_Config.samples>64 || n>VansParticleTrailConfig::MaxHistoryPoints)
        throw std::invalid_argument("Invalid Trail history budget");
    m_Rings.resize(pool.m_MaxCount);
    m_Samples.resize(size_t(n));
    pool.m_TrailSlot.resize(pool.m_MaxCount);
    std::iota(pool.m_TrailSlot.begin(),pool.m_TrailSlot.end(),0u);
}

void VansParticleTrailHistory::Begin(const VansParticlePool& pool,uint32_t i)
{
    const auto slot=pool.m_TrailSlot[i];
    m_Rings[slot]={0,1};
    m_Samples[slot*m_Config.samples]={pool.m_Position[i],pool.m_Size[i],pool.m_Color[i],pool.m_Age[i],m_NextPoint++};
}

void VansParticleTrailHistory::Step(const VansParticlePool& pool)
{
    const uint32_t capacity=m_Config.samples;
    for (uint32_t i=0;i<pool.m_AliveCount;++i)
    {
        const auto slot=pool.m_TrailSlot[i];
        auto& ring=m_Rings[slot];
        auto* samples=m_Samples.data()+slot*capacity;
        const auto now=pool.m_Age[i];
        while (ring.count && now-samples[ring.first].age>m_Config.lifetime)
        {
            ring.first=(ring.first+1)%capacity;
            --ring.count;
        }
        if (!ring.count) { Begin(pool,i); continue; }
        const auto head=(ring.first+ring.count-1)%capacity;
        const auto distance=glm::distance(samples[head].position,pool.m_Position[i]);
        if (!std::isfinite(distance) || distance>m_Config.maxDistance)
        {
            Begin(pool,i);
            continue;
        }
        // 保留一个移动端点。与上一个固定样本相隔足够远后，才将该端点固定。
        if (ring.count>1)
        {
            const auto& previous=samples[(head+capacity-1)%capacity];
            const float length=glm::distance(samples[head].position,previous.position);
            if (length<m_Config.minDistance && glm::distance(previous.position,pool.m_Position[i])<=m_Config.maxDistance)
            {
                auto& point=samples[head];
                point={pool.m_Position[i],pool.m_Size[i],pool.m_Color[i],now,point.id};
                continue;
            }
        }
        if (distance<=1.e-5f) continue;
        samples[(head+1)%capacity]={pool.m_Position[i],pool.m_Size[i],pool.m_Color[i],now,m_NextPoint++};
        if (ring.count<capacity) ++ring.count;
        else ring.first=(ring.first+1)%capacity;
    }
}

void VansParticleTrailHistory::Publish(const VansParticlePool& pool,std::vector<VansParticleRibbonStrip>& strips) const
{
    for (uint32_t i=0;i<pool.m_AliveCount;++i)
    {
        const auto slot=pool.m_TrailSlot[i];
        const auto& ring=m_Rings[slot];
        if (ring.count<2) continue;
        const auto* samples=m_Samples.data()+slot*m_Config.samples;
        auto& strip=strips.emplace_back();
        strip.ribbonId=pool.m_SpawnSequence[i];
        strip.points.reserve(ring.count);
        for (uint32_t j=0;j<ring.count;++j)
        {
            const auto& point=samples[(ring.first+ring.count-1-j)%m_Config.samples];
            float t=std::clamp((pool.m_Age[i]-point.age)/m_Config.lifetime,0.f,1.f);
            auto color=point.color;
            const float taper=m_Config.taperExponent==1.f ? t : std::pow(t,m_Config.taperExponent);
            color.a*=glm::mix(1.f,m_Config.tailAlpha,taper);
            strip.points.push_back({point.position,point.width*glm::mix(1.f,m_Config.tailWidth,taper),color,t,point.id});
        }
    }
}
}
