#include "VansShadowDrawSubmission.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VulkanCore/VansShader.h"
#include "../VulkanCore/VansVKDrawInstanceArena.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>
#include <cstring>

namespace VansGraphics
{
    void VansShadowDrawSubmissionList::Clear()
    {
        batches.clear();staticBatches.clear();dynamicBatches.clear();instanceData.clear();
    }

    bool VansShadowDrawSubmissionList::Upload(VansVKDrawInstanceArena& arena)
    {
        if(instanceData.empty())return true;
        VANS_PROFILE_SCOPE("DrawSubmission::UploadInstances",Vans::ProfileCategory::CommandRecord);
        const auto base=arena.Upload(instanceData);
        if(base==VansVKDrawInstanceArena::InvalidRecordOffset){Clear();return false;}
        for(auto* list:{&batches,&staticBatches,&dynamicBatches})
            for(auto& batch:*list)batch.firstInstance+=base;
        return true;
    }

    void VansShadowDrawStateStore::ClearSelection()
    {
        for(auto* group:m_SelectedGroups)group->selected.clear();
        m_SelectedGroups.clear();
    }

    void VansShadowDrawStateStore::BeginPublish(std::size_t count,bool reset)
    {
        ClearSelection();
        if(reset || count!=m_Sources.size()){m_Sources.clear();m_Groups.clear();m_OrderChanged=true;}
        m_Sources.resize(count);
    }

    void VansShadowDrawStateStore::Publish(std::uint32_t index,const VansRenderShadowDrawInput& input,
        const VansPreparedGraphicsDrawBinding& native,const std::vector<VkDescriptorSet>& sets,
        const VansGeometryKey& geometry,std::uint64_t shaderHash,std::uint32_t slot)
    {
        auto& source=m_Sources[index];
        auto* old=source.groups[slot];
        const auto* previous=source.groups[source.lastSlot];
        // 内建刚体深度内容由几何、pipeline、实例身份决定；Global/Object 的 slot
        // 句柄轮转不改变内容。实际变形几何与自定义 pass 不会进入该静态缓存。
        const bool sameContent=previous && previous->state->pipeline==native.pipeline &&
            previous->state->pipelineLayout==native.pipelineLayout && previous->state->pipelineHash==native.pipelineHash &&
            previous->state->geometry==geometry;
        const bool sameState=old && old->state->pipeline==native.pipeline && old->state->pipelineLayout==native.pipelineLayout &&
            old->state->pipelineHash==native.pipelineHash && old->state->geometry==geometry && old->state->descriptorSets==sets;
        if(!sameState)
        {
            VansDrawState state;state.pipeline=native.pipeline;state.pipelineLayout=native.pipelineLayout;
            state.pipelineHash=native.pipelineHash;state.geometry=geometry;state.SetDescriptorSets(sets);
            auto [position,inserted]=m_Groups.try_emplace(std::move(state));
            auto& group=position->second;
            if(inserted){group.state=&position->first;m_OrderChanged=true;}
            ++group.references;source.groups[slot]=&group;
            if(old && --old->references==0){m_Groups.erase(*old->state);m_OrderChanged=true;}
        }
        if(!sameContent || source.proxy!=input.proxy || source.stableOrder!=input.stableOrder ||
            source.geometryRevision!=input.geometryRevision || source.shaderHash!=shaderHash ||
            std::memcmp(&source.instance,&input.instanceData,sizeof(source.instance))!=0)
            source.revision=++m_NextRevision;
        source.proxy=input.proxy;source.stableOrder=input.stableOrder;source.instance=input.instanceData;
        source.geometryRevision=input.geometryRevision;source.shaderHash=shaderHash;
        source.lastSlot=slot;
    }

    void VansShadowDrawStateStore::SetStatic(std::uint32_t index,bool isStatic)
    {
        auto& source=m_Sources[index];
        if(source.isStatic!=isStatic){source.isStatic=isStatic;source.revision=++m_NextRevision;}
    }

    void VansShadowDrawStateStore::Remove(std::uint32_t index)
    {
        auto& source=m_Sources[index];
        for(auto* old:source.groups)
            if(old && --old->references==0){m_Groups.erase(*old->state);m_OrderChanged=true;}
        source={};source.revision=++m_NextRevision;
    }

    void VansShadowDrawStateStore::EndPublish()
    {
        if(!m_OrderChanged)return;
        std::size_t rank=0;
        for(auto& [state,group]:m_Groups)group.rank=rank++;
        m_OrderChanged=false;
    }

    void VansShadowDrawStateStore::Build(const std::vector<std::uint32_t>& selected,bool dynamicOnly,
        std::int32_t view,VansShadowDrawSubmissionList& output,std::uint32_t slot)
    {
        VANS_PROFILE_SCOPE("Shadow::MaterializeSubmission",Vans::ProfileCategory::CommandRecord);
        ClearSelection();output.Clear();
        for(const auto index:selected)
        {
            auto& source=m_Sources[index];
            if(dynamicOnly && source.isStatic)continue;
            auto& group=*source.groups[slot];
            if(group.selected.empty())m_SelectedGroups.push_back(&group);
            group.selected.push_back(index);
        }
        std::sort(m_SelectedGroups.begin(),m_SelectedGroups.end(),[](const auto* a,const auto* b){return a->rank<b->rank;});
        output.instanceData.reserve(selected.size());
        for(auto* group:m_SelectedGroups)
        {
            auto& sources=group->selected;
            const auto less=[&](auto a,auto b){return m_Sources[a].stableOrder<m_Sources[b].stableOrder;};
            if(!std::is_sorted(sources.begin(),sources.end(),less))std::sort(sources.begin(),sources.end(),less);
            const auto first=static_cast<std::uint32_t>(output.instanceData.size());
            output.batches.push_back({group->state,first,static_cast<std::uint32_t>(sources.size())});
            for(const auto index:sources)
            {
                const auto& source=m_Sources[index];
                const auto offset=static_cast<std::uint32_t>(output.instanceData.size());
                auto& split=source.isStatic?output.staticBatches:output.dynamicBatches;
                if(!split.empty() && split.back().state==group->state && split.back().firstInstance+split.back().instanceCount==offset)
                    ++split.back().instanceCount;
                else split.push_back({group->state,offset,1});
                auto instance=source.instance;instance.passUser0=view;output.instanceData.push_back(instance);
            }
        }
    }
}
