#pragma once
#include "../../ParticleCore/VansParticleInstanceData.h"
#include "../../RuntimeCore/VansStableIdentity.h"
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace VansGraphics
{
struct VansParticleRenderAsset;
// CPU geometry from the last accepted render attempt. Simulation ticks and GPU
// frame slots do not own this history; only submission acceptance advances it.
class VansParticleRenderHistory final
{
public:
    struct Surface { std::uint64_t identity=0; VansParticleInstanceData instance{}; };
    struct RibbonPoint
    {
        std::uint64_t ribbon=0,sequence=0;
        bool sourceRoot=false;
        std::uint32_t count=0;
        glm::vec4 color{0};float u=0;
        std::array<glm::vec3,4> vertices{};
        auto Key() const { return std::make_tuple(ribbon,sequence,sourceRoot); }
    };
    struct Group
    {
        std::shared_ptr<const VansParticleRenderAsset> asset;
        std::vector<Surface> surfaces;
        std::vector<RibbonPoint> points;
        bool used=false;
        const VansParticleInstanceData* FindSurface(std::uint64_t identity) const
        {
            const auto item=std::lower_bound(surfaces.begin(),surfaces.end(),identity,
                [](const Surface& value,std::uint64_t key){ return value.identity<key; });
            return item!=surfaces.end() && item->identity==identity ? &item->instance : nullptr;
        }
        const RibbonPoint* FindPoint(const RibbonPoint& key) const
        {
            const auto item=std::lower_bound(points.begin(),points.end(),key,
                [](const RibbonPoint& a,const RibbonPoint& b){ return a.Key()<b.Key(); });
            return item!=points.end() && item->Key()==key.Key() ? &*item : nullptr;
        }
    };
    glm::vec3 PreviousCameraPosition() const { return m_DiscardPrevious ? m_PendingCamera : m_PreviousCamera; }
    void BeginFrame(const glm::vec3& camera,bool resetHistory)
    {
        for(auto& entry:m_Pending)
        { entry.second.used=false;entry.second.surfaces.clear();entry.second.points.clear(); }
        m_PendingCamera=camera;m_Prepared=true;m_DiscardPrevious=resetHistory;
    }
    const Group* Previous(Vans::VansGenerationHandle instance,std::uint32_t emitter,
        const std::shared_ptr<const VansParticleRenderAsset>& asset) const
    {
        if(m_DiscardPrevious || !instance.IsValid()) return nullptr;
        const auto found=m_Previous.find({instance.index,instance.generation,emitter});
        return found!=m_Previous.end() && found->second.asset==asset ? &found->second : nullptr;
    }
    Group& Stage(Vans::VansGenerationHandle instance,std::uint32_t emitter,
        const std::shared_ptr<const VansParticleRenderAsset>& asset)
    {
        auto& group=m_Pending[{instance.index,instance.generation,emitter}];
        group.asset=asset;group.used=true;return group;
    }
    void SealFrame()
    {
        for(auto it=m_Pending.begin();it!=m_Pending.end();)
        {
            if(!it->second.used) { it=m_Pending.erase(it);continue; }
            auto& group=it->second;
            std::sort(group.surfaces.begin(),group.surfaces.end(),[](const Surface& a,const Surface& b){return a.identity<b.identity;});
            std::sort(group.points.begin(),group.points.end(),[](const RibbonPoint& a,const RibbonPoint& b){return a.Key()<b.Key();});
            ++it;
        }
    }
    void ResolveRecordedFrame(bool accepted)
    {
        if(accepted)
        {
            if(m_Prepared) { m_Previous.swap(m_Pending);m_PreviousCamera=m_PendingCamera; }
            else m_Previous.clear(); // No prepared geometry was rendered by this frame.
        }
        m_Prepared=false;m_DiscardPrevious=false;
    }
    void Clear() { m_Previous.clear();m_Pending.clear();m_Prepared=false;m_DiscardPrevious=false; }
private:
    using Key=std::tuple<std::uint32_t,std::uint32_t,std::uint32_t>;
    std::map<Key,Group> m_Previous,m_Pending;
    glm::vec3 m_PreviousCamera{0},m_PendingCamera{0};
    bool m_Prepared=false;
    bool m_DiscardPrevious=false;
};
}
