#pragma once
#include "../VansDrawSubmission.h"
#include "../VansRenderRuntimeConfig.h"
#include <map>

namespace VansGraphics
{
    struct VansRenderShadowDrawInput;
    // 资源准备阶段发布的内容版本。视图只收集身份/版本，不再复制几何、矩阵和描述符。
    struct VansShadowDrawContentKey
    {
        std::uint64_t stableOrder=0,revision=0;
        bool operator==(const VansShadowDrawContentKey& other) const
        { return stableOrder==other.stableOrder && revision==other.revision; }
    };

    struct VansShadowDrawSubmissionList
    {
        std::vector<VansDrawStateBatch> batches,staticBatches,dynamicBatches;
        std::vector<VansDrawInstanceDataGPU> instanceData;
        void Clear();
        bool Upload(VansVKDrawInstanceArena& arena);
    };

    // RT 资源 owner；状态组在真实输入变化时维护，视图只访问命中的组。
    // 所有借用在下一次 BeginPublish 前结束，GPU 生命周期仍由原资源 owner/slot 管理。
    class VansShadowDrawStateStore final
    {
    public:
        void BeginPublish(std::size_t sourceCount,bool reset);
        void Publish(std::uint32_t source,const VansRenderShadowDrawInput& input,
            const VansPreparedGraphicsDrawBinding& native,const std::vector<VkDescriptorSet>& sets,
            const VansGeometryKey& geometry,std::uint64_t shaderHash,std::uint32_t slot=0);
        void Remove(std::uint32_t source);
        void SetStatic(std::uint32_t source,bool isStatic);
        void EndPublish();
        bool IsStatic(std::uint32_t source) const { return m_Sources[source].isStatic; }
        VansShadowDrawContentKey Content(std::uint32_t source) const
        { const auto& entry=m_Sources[source];return {entry.stableOrder,entry.revision}; }
        void Build(const std::vector<std::uint32_t>& selected,bool dynamicOnly,std::int32_t view,
            VansShadowDrawSubmissionList& output,std::uint32_t slot=0);
        std::size_t GroupCount() const { return m_Groups.size(); }
    private:
        struct Group
        {
            const VansDrawState* state=nullptr;
            std::size_t references=0,rank=0;
            std::vector<std::uint32_t> selected;
        };
        struct Source
        {
            std::array<Group*,VansCommandRecordingConfig::MaximumFramesInFlight> groups{};
            VansDrawInstanceDataGPU instance;
            VansRenderProxyHandle proxy;
            std::uint64_t stableOrder=0,geometryRevision=0,shaderHash=0,revision=0;
            bool isStatic=false;
            std::uint32_t lastSlot=0;
        };
        void ClearSelection();
        std::map<VansDrawState,Group,VansDrawStateLess> m_Groups;
        std::vector<Source> m_Sources;
        std::vector<Group*> m_SelectedGroups;
        std::uint64_t m_NextRevision=0;
        bool m_OrderChanged=false;
    };
}
