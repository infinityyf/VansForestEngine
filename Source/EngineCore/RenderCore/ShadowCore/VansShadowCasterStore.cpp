#include "VansShadowCasterStore.h"
#include "../../Util/VansProfiler.h"
#include <algorithm>

using namespace VansGraphics;

void VansShadowCasterStore::Publish(const VansRenderSceneFrameSnapshot& snapshot)
{
    VANS_PROFILE_SCOPE("Shadow::PublishCasters",Vans::ProfileCategory::RenderPrepare);
    m_Changes.clear();m_ChangedDraws.clear();
    if(!m_HasSceneEpoch || m_SceneEpoch!=snapshot.sceneEpoch)
    {
        m_Casters.Clear();m_Draws.Clear();m_MaterialCasters.clear();m_CascadeFallbacks.clear();m_CascadeSources.clear();
        m_Bounds.Build({});m_PreviousCasters.clear();m_PreviousDraws.clear();m_HasSnapshot=false;
        m_CasterGeneration=0;m_SceneEpoch=snapshot.sceneEpoch;m_HasSceneEpoch=true;
    }
    if(!snapshot.sceneReady)return;
    UpdateCasters(snapshot.shadowCasters);UpdateDraws(snapshot.shadowDraws);
}

const VansRenderShadowCasterInput* VansShadowCasterStore::FindCaster(VansRenderProxyHandle proxy) const
{
    const auto* found=m_Casters.Find(proxy);return found?&found->input:nullptr;
}
const std::vector<std::uint32_t>& VansShadowCasterStore::CascadeSources(VansRenderProxyHandle proxy) const
{
    static const std::vector<std::uint32_t> empty;
    const auto* found=m_Draws.Find(proxy);return found?found->cascade:empty;
}
const std::vector<std::uint32_t>& VansShadowCasterStore::PunctualSources(VansRenderProxyHandle proxy) const
{
    static const std::vector<std::uint32_t> empty;
    const auto* found=m_Draws.Find(proxy);return found?found->punctual:empty;
}
const std::vector<VansRenderProxyHandle>& VansShadowCasterStore::MaterialCasters(std::uint64_t identity) const
{
    static const std::vector<VansRenderProxyHandle> empty;
    const auto found=m_MaterialCasters.find(identity);return found!=m_MaterialCasters.end()?found->second:empty;
}
void VansShadowCasterStore::ChangeFallback(VansRenderProxyHandle proxy,CasterHistory& history,bool enabled)
{
    if(enabled && history.fallbackOffset==SIZE_MAX)
    { history.fallbackOffset=m_CascadeFallbacks.size();m_CascadeFallbacks.push_back(proxy); }
    else if(!enabled && history.fallbackOffset!=SIZE_MAX)
    {
        const auto offset=history.fallbackOffset;const auto moved=m_CascadeFallbacks.back();
        m_CascadeFallbacks[offset]=moved;m_CascadeFallbacks.pop_back();
        if(moved!=proxy)m_Casters.Find(moved)->fallbackOffset=offset;
        history.fallbackOffset=SIZE_MAX;
    }
}

void VansGraphics::VansShadowCasterStore::ChangeMaterial(
    VansRenderProxyHandle proxy, CasterHistory& history, std::uint64_t materialIdentity)
{
    const auto oldIdentity = history.input.materialIdentity;
    if (oldIdentity == materialIdentity) return;
    if (oldIdentity != 0)
    {
        auto found = m_MaterialCasters.find(oldIdentity);
        auto& proxies = found->second;
        const auto offset = history.materialOffset;
        const auto moved = proxies.back();
        proxies[offset] = moved; proxies.pop_back();
        if (moved != proxy) m_Casters.Find(moved)->materialOffset = offset;
        if (proxies.empty()) m_MaterialCasters.erase(found);
    }
    history.materialOffset = SIZE_MAX;
    if (materialIdentity != 0)
    {
        auto& proxies = m_MaterialCasters[materialIdentity];
        history.materialOffset = proxies.size(); proxies.push_back(proxy);
    }
}

void VansGraphics::VansShadowCasterStore::UpdateCasters(
	const VansRenderPublishedArray<VansRenderShadowCasterInput>& casters)
{
    const bool reconcile = !m_HasSnapshot || casters.size() != m_PreviousCasters.size();
    const auto invalidateRemoved = [&](CasterHistory& previous) {
        m_Changes.push_back({previous.input,{},VansCasterRemoved});
        ChangeFallback(previous.input.proxy,previous,false);
    };
    const auto update = [&](std::uint32_t index, const VansRenderShadowCasterInput& caster) {
        auto insertion = m_Casters.TryEmplace(caster.proxy);
        auto& history = *insertion.first;
        const auto& previous = history.input;
        const bool contentChanged = !insertion.second && previous.contentRevision != caster.contentRevision;
        const bool boundsChanged = !insertion.second &&
            (previous.hasBounds != caster.hasBounds || !SameRenderQueryBounds(previous.bounds, caster.bounds));
        const bool maskChanged = !insertion.second && previous.shadowCasterMask != caster.shadowCasterMask;
        const bool materialChanged = previous.materialIdentity != caster.materialIdentity;
        const bool valueChanged = insertion.second || previous.updateRevision != caster.updateRevision ||
            contentChanged || materialChanged || boundsChanged || maskChanged || previous.dynamic != caster.dynamic || previous.cascadeSpatialIndexed != caster.cascadeSpatialIndexed;
        if (!valueChanged && history.sourceIndex == index)
        {
            history.seenGeneration = m_CasterGeneration;
            return;
        }
        if(valueChanged)
        {
            const auto kinds=(insertion.second?VansCasterAdded:0u) | (contentChanged?VansCasterContent:0u) |
                (boundsChanged?VansCasterBounds:0u) | (maskChanged?VansCasterMask:0u) |
                (materialChanged?VansCasterMaterial:0u) |
                (previous.updateRevision!=caster.updateRevision?VansCasterPose:0u) |
                (previous.dynamic!=caster.dynamic?VansCasterDynamic:0u) |
                (previous.cascadeSpatialIndexed!=caster.cascadeSpatialIndexed?VansCasterSpatial:0u);
            m_Changes.push_back({previous,caster,kinds});
        }
        ChangeFallback(caster.proxy,history,!caster.hasBounds || !caster.cascadeSpatialIndexed);
        if (!reconcile && (insertion.second || boundsChanged || maskChanged || history.sourceIndex != index))
        {
            const VansRenderBoundsIndex::Entry entry{index, caster.bounds, caster.hasBounds, caster.shadowCasterMask};
            if (insertion.second) history.boundsEntry = m_Bounds.Insert(entry);
            else m_Bounds.Replace(history.boundsEntry, entry);
        }
        ChangeMaterial(caster.proxy, history, caster.materialIdentity);
        history.input = caster;
        history.sourceIndex = index;
        history.seenGeneration = m_CasterGeneration;
    };
    if (reconcile)
    {
        if (++m_CasterGeneration == 0)
        {
            m_Casters.VisitValues([](auto& previous) { previous.seenGeneration = 0; });
            m_CasterGeneration = 1;
        }
        std::vector<VansRenderBoundsIndex::Entry> entries;
        entries.reserve(casters.size());
        for (std::uint32_t index = 0; index < casters.size(); ++index)
        {
            update(index, casters[index]);
            auto* history = m_Casters.Find(casters[index].proxy);
            history->boundsEntry = index;
            entries.push_back({index, casters[index].bounds, casters[index].hasBounds, casters[index].shadowCasterMask});
        }
        std::vector<VansRenderProxyHandle> removed;
        m_Casters.VisitValues([&](const auto& previous) {
            if (previous.seenGeneration != m_CasterGeneration) removed.push_back(previous.input.proxy);
        });
        for (const auto proxy : removed)
        {
            auto* previous = m_Casters.Find(proxy);
            invalidateRemoved(*previous); ChangeMaterial(proxy, *previous, 0);
            m_Casters.Erase(proxy);
        }
        VANS_PROFILE_SCOPE("Shadow::UpdateBoundsIndex", Vans::ProfileCategory::RenderPrepare);
        m_Bounds.Build(std::move(entries));
    }
    else
    {
        std::vector<VansRenderProxyHandle> previousHandles;
        casters.ForEachChangedPage(m_PreviousCasters, [&](std::size_t first, const auto* rows, std::size_t count) {
            for (std::size_t offset = 0; offset < count; ++offset)
            {
                const auto index = first + offset;
                const auto old = m_PreviousCasters[index].proxy;
                if (old != rows[offset].proxy) previousHandles.push_back(old);
                update(static_cast<std::uint32_t>(index), rows[offset]);
            }
        });
        // 同长度重排只合并变化页的键，保留仍存在于另一变化位置的完整 generation。
        if (!previousHandles.empty())
        {
            std::vector<std::uint64_t> currentKeys;
            casters.ForEachChangedPage(m_PreviousCasters, [&](std::size_t, const auto* rows, std::size_t count) {
                for (std::size_t offset = 0; offset < count; ++offset) currentKeys.push_back(MakeRenderProxyStableId(rows[offset].proxy));
            });
            std::sort(currentKeys.begin(), currentKeys.end());
            for (const auto handle : previousHandles)
                if (!std::binary_search(currentKeys.begin(), currentKeys.end(), MakeRenderProxyStableId(handle)))
                    if (auto* previous = m_Casters.Find(handle))
                    {
                        invalidateRemoved(*previous);
                        ChangeMaterial(handle, *previous, 0);
                        m_Bounds.Erase(previous->boundsEntry);
                        m_Casters.Erase(handle);
                    }
        }
    }
    m_PreviousCasters = casters;
    m_HasSnapshot = true;
}

void VansShadowCasterStore::UpdateDraws(const VansRenderPublishedArray<VansRenderShadowDrawInput>& draws)
{
    const auto add=[&](std::uint32_t index,const VansRenderShadowDrawInput& draw)
    {
        auto* sources=m_Draws.TryEmplace(draw.proxy).first;
        if(draw.passBinding)sources->cascade.insert(std::lower_bound(sources->cascade.begin(),sources->cascade.end(),index),index);
        if(draw.punctualPassBinding)sources->punctual.insert(std::lower_bound(sources->punctual.begin(),sources->punctual.end(),index),index);
    };
    if(draws.size()!=m_PreviousDraws.size())
    {
        m_Draws.Clear();m_CascadeSources.clear();
        for(std::uint32_t index=0;index<draws.size();++index)
        {
            add(index,draws[index]);m_ChangedDraws.push_back(index);
            if(draws[index].passBinding)m_CascadeSources.push_back(index);
        }
    }
    else
    {
        std::vector<VansRenderProxyHandle> affected;
        draws.ForEachChangedPage(m_PreviousDraws,[&](std::size_t first,const auto* rows,std::size_t count)
        {
            for(std::size_t offset=0;offset<count;++offset)
            {
                const auto index=static_cast<std::uint32_t>(first+offset);
                const auto& old=m_PreviousDraws[index];const auto& next=rows[offset];
                m_ChangedDraws.push_back(index);
                if(old.proxy==next.proxy && bool(old.passBinding)==bool(next.passBinding) &&
                    bool(old.punctualPassBinding)==bool(next.punctualPassBinding))continue;
                auto* sources=m_Draws.Find(old.proxy);
                const auto erase=[&](auto& ids){ids.erase(std::lower_bound(ids.begin(),ids.end(),index));};
                if(old.passBinding)erase(sources->cascade);
                if(old.punctualPassBinding)erase(sources->punctual);
                affected.push_back(old.proxy);add(index,next);
                if(bool(old.passBinding)!=bool(next.passBinding))
                {
                    const auto pos=std::lower_bound(m_CascadeSources.begin(),m_CascadeSources.end(),index);
                    if(next.passBinding)m_CascadeSources.insert(pos,index);else m_CascadeSources.erase(pos);
                }
            }
        });
        for(const auto proxy:affected)
            if(const auto* sources=m_Draws.Find(proxy);sources && sources->cascade.empty() && sources->punctual.empty())m_Draws.Erase(proxy);
    }
    m_PreviousDraws=draws;
}
