#include "VansWorldShadowContent.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>

using namespace VansGraphics;

void VansWorldShadowContent::Prepare(const VansRenderSceneFrameSnapshot& snapshot,
    const VansShadowCasterStore& casters,VansShadowCasterStability& stability)
{
    VANS_PROFILE_SCOPE("WorldShadow::PrepareContent",Vans::ProfileCategory::RenderPrepare);
    const bool reset=!m_HasEpoch || m_Epoch!=snapshot.sceneEpoch || m_Records.size()!=snapshot.shadowDraws.size();
    bool dirty=reset;
    m_Work.clear();
    if(reset)
    {
        m_Records.assign(snapshot.shadowDraws.size(),{});m_Pending.clear();
        m_Epoch=snapshot.sceneEpoch;m_HasEpoch=true;
        for(const auto& draw:snapshot.shadowDraws)if(draw.worldStaticEligible)m_Work.push_back(draw.proxy);
    }
    else
    {
        for(const auto index:casters.ChangedDraws())
        {
            const auto& draw=snapshot.shadowDraws[index];auto& previous=m_Records[index];
            if(previous.included && (previous.proxy!=draw.proxy || !draw.worldStaticEligible))
            { previous.included=false;dirty=true; }
            if(draw.worldStaticEligible)m_Work.push_back(draw.proxy);
        }
        for(const auto& change:casters.Changes())
        {
            if(!(change.kinds&VansCasterAdded))m_Work.push_back(change.before.proxy);
            if(!(change.kinds&VansCasterRemoved))m_Work.push_back(change.after.proxy);
        }
        m_Work.insert(m_Work.end(),m_Pending.begin(),m_Pending.end());m_Pending.clear();
    }
    std::sort(m_Work.begin(),m_Work.end(),[](auto a,auto b){return MakeRenderProxyStableId(a)<MakeRenderProxyStableId(b);});
    m_Work.erase(std::unique(m_Work.begin(),m_Work.end()),m_Work.end());
    for(const auto proxy:m_Work)
    {
        const auto& sources=casters.CascadeSources(proxy);
        const auto first=std::find_if(sources.begin(),sources.end(),
            [&](auto index){return snapshot.shadowDraws[index].worldStaticEligible;});
        if(first==sources.end())continue;
        const auto& firstDraw=snapshot.shadowDraws[*first];
        // 同一代理的一对多 draw 共用一次冻结姿态观察，settling 以帧为单位推进。
        const auto pose=stability.ObserveSettled(proxy,snapshot.transforms[firstDraw.transformIndex].modelMatrix);
        if(!pose)m_Pending.push_back(proxy);
        const auto& bounds=casters.FindCaster(proxy)->bounds.aabb;
        for(const auto index:sources)
        {
            const auto& draw=snapshot.shadowDraws[index];if(!draw.worldStaticEligible)continue;
            auto& record=m_Records[index];
            if(record.included!=pose.has_value() || (pose && (record.proxy!=proxy || record.pose!=*pose ||
                record.geometry!=draw.geometryRevision || record.bounds.min!=bounds.min || record.bounds.max!=bounds.max)))dirty=true;
            record.proxy=proxy;record.geometry=draw.geometryRevision;record.bounds=bounds;
            record.included=pose.has_value();if(pose)record.pose=*pose;
        }
    }
    if(!dirty)return;
    VANS_PROFILE_SCOPE("WorldShadow::PublishContent",Vans::ProfileCategory::RenderPrepare);
    m_Sources.clear();m_Input={};m_Input.sceneEpoch=m_Epoch;m_Input.Observe(&m_Epoch,sizeof(m_Epoch));
    for(std::uint32_t index=0;index<m_Records.size();++index)
    {
        const auto& record=m_Records[index];if(!record.included)continue;
        m_Sources.push_back(index);m_Input.Include(record.bounds);
        const auto identity=MakeRenderProxyStableId(record.proxy);
        m_Input.Observe(&identity,sizeof(identity));m_Input.Observe(&record.geometry,sizeof(record.geometry));
        m_Input.Observe(&record.pose,sizeof(record.pose));
    }
}
