#pragma once

#include "../VansRenderSceneSnapshot.h"
#include "../GeometryCore/VansRenderBoundsIndex.h"
#include "../VansRenderProxyLookup.h"
#include <unordered_map>

namespace VansGraphics
{
    enum VansShadowCasterChangeKind : std::uint32_t
    {
        VansCasterAdded=1u, VansCasterRemoved=2u, VansCasterContent=4u, VansCasterBounds=8u,
        VansCasterMask=16u, VansCasterMaterial=32u, VansCasterPose=64u,
        VansCasterDynamic=128u, VansCasterSpatial=256u
    };
    struct VansShadowCasterChange final
    {
        VansRenderShadowCasterInput before,after;
        std::uint32_t kinds=0;
    };

    // 只消费已准入冻结帧；通用 caster 历史、来源关联与查询数据只有这一份。
    // 不持有 Scene、Shader、GPU 对象，也不决定灯光调度和缓存策略。
    class VansShadowCasterStore final
    {
    public:
        void Publish(const VansRenderSceneFrameSnapshot& snapshot);
        const VansRenderShadowCasterInput* FindCaster(VansRenderProxyHandle proxy) const;
        const VansRenderShadowCasterInput& CasterAt(std::uint32_t index) const { return m_PreviousCasters[index]; }
        const std::vector<VansShadowCasterChange>& Changes() const { return m_Changes; }
        const std::vector<std::uint32_t>& ChangedDraws() const { return m_ChangedDraws; }
        const std::vector<VansRenderProxyHandle>& CascadeFallbacks() const { return m_CascadeFallbacks; }
        const std::vector<std::uint32_t>& CascadeSources() const { return m_CascadeSources; }
        const std::vector<std::uint32_t>& CascadeSources(VansRenderProxyHandle proxy) const;
        const std::vector<std::uint32_t>& PunctualSources(VansRenderProxyHandle proxy) const;
        const std::vector<VansRenderProxyHandle>& MaterialCasters(std::uint64_t identity) const;
        void Query(const glm::mat4& matrix,std::uint32_t mask,std::vector<std::uint32_t>& output) const
        { m_Bounds.QueryClipFrustum(matrix,mask,output); }

    private:
        struct CasterHistory
        {
            VansRenderShadowCasterInput input;
            std::uint64_t seenGeneration=0;
            VansRenderBoundsIndex::EntryIndex boundsEntry=VansRenderBoundsIndex::InvalidIndex;
            std::uint32_t sourceIndex=UINT32_MAX;
            std::size_t materialOffset=SIZE_MAX,fallbackOffset=SIZE_MAX;
        };
        struct DrawSources { std::vector<std::uint32_t> cascade,punctual; };
        void UpdateCasters(const VansRenderPublishedArray<VansRenderShadowCasterInput>& casters);
        void UpdateDraws(const VansRenderPublishedArray<VansRenderShadowDrawInput>& draws);
        void ChangeMaterial(VansRenderProxyHandle proxy,CasterHistory& history,std::uint64_t identity);
        void ChangeFallback(VansRenderProxyHandle proxy,CasterHistory& history,bool enabled);

        VansRenderBoundsIndex m_Bounds;
        VansRenderProxyLookup<CasterHistory> m_Casters;
        VansRenderProxyLookup<DrawSources> m_Draws;
        std::unordered_map<std::uint64_t,std::vector<VansRenderProxyHandle>> m_MaterialCasters;
        std::vector<VansRenderProxyHandle> m_CascadeFallbacks;
        std::vector<std::uint32_t> m_CascadeSources,m_ChangedDraws;
        std::vector<VansShadowCasterChange> m_Changes;
        VansRenderPublishedArray<VansRenderShadowCasterInput> m_PreviousCasters;
        VansRenderPublishedArray<VansRenderShadowDrawInput> m_PreviousDraws;
        std::uint64_t m_CasterGeneration=0,m_SceneEpoch=0;
        bool m_HasSnapshot=false,m_HasSceneEpoch=false;
    };
}
