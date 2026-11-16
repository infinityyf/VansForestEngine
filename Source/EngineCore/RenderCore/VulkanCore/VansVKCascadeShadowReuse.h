#pragma once
#include "../VansDrawSubmission.h"
#include "../VansRenderBootstrapSettings.h"
#include <GLM/glm.hpp>
#include <array>
#include <algorithm>
#include <utility>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace VansGraphics
{
    struct VansVKCascadeShadowCasterKey
    {
        std::uint64_t identity=0,geometryRevision=0,shaderHash=0,pipelineHash=0;
        VansGeometryKey geometry;
        glm::mat4 model{1.0f};
        bool operator==(const VansVKCascadeShadowCasterKey& other) const
        {
            return identity==other.identity && geometryRevision==other.geometryRevision && shaderHash==other.shaderHash &&
                pipelineHash==other.pipelineHash && geometry==other.geometry && std::memcmp(&model,&other.model,sizeof(model))==0;
        }
    };
    struct VansVKCascadeShadowKey
    {
        std::uint64_t sceneEpoch=0,imageGeneration=0;
        glm::mat4 viewProjection{1.0f};
        std::vector<VansVKCascadeShadowCasterKey> casters;
        bool operator==(const VansVKCascadeShadowKey& other) const
        {
            return sceneEpoch==other.sceneEpoch && imageGeneration==other.imageGeneration &&
                std::memcmp(&viewProjection,&other.viewProjection,sizeof(viewProjection))==0 && casters==other.casters;
        }
    };
    // 只复用同一冻结录制帧的源状态；每个视图仍采用当前 packet 的 pipeline/geometry。
    class VansVKCascadeShadowFrameKeys final
    {
    public:
        void Begin(std::uint64_t epoch,std::uint64_t serial,std::size_t sources)
        {
            if (epoch!=m_Epoch || serial!=m_Serial || serial==0)
            {
                m_Epoch=epoch;m_Serial=serial;
                if (++m_FrameGeneration==0) { m_Entries.clear();m_FrameGeneration=1; }
            }
            m_Entries.resize(sources);
            m_ViewMembers.assign(sources/64+(sources%64!=0),0);
        }
        template<class BuildKey>
        bool Observe(std::size_t source,const void* identity,const VansDrawPacket& packet,BuildKey&& build)
        {
            if (source>=m_Entries.size()) return false;
            auto& members=m_ViewMembers[source/64];
            const auto bit=std::uint64_t(1)<<(source%64);
            members&=~bit;
            auto& entry=m_Entries[source];
            if (!identity) return false;
            if (entry.frameGeneration!=m_FrameGeneration || entry.identity!=identity || m_Serial==0)
            {
                entry.frameGeneration=0;
                if (!std::forward<BuildKey>(build)(entry.key)) return false;
                entry.identity=identity;entry.frameGeneration=m_FrameGeneration;
            }
            entry.key.pipelineHash=packet.pipelineHash;
            entry.key.geometry=packet.geometry;
            members|=bit;
            return true;
        }
        void AppendCurrentView(std::vector<VansVKCascadeShadowCasterKey>& output)
        {
            output.clear();
            // Ascending set bits give the same canonical source order without
            // sorting indices or scanning every source in a sparse view.
            for (std::size_t word=0;word<m_ViewMembers.size();++word)
            {
                auto bits=m_ViewMembers[word];
                while (bits)
                {
#if defined(_MSC_VER)
                    unsigned long bit=0;
                    _BitScanForward64(&bit,bits);
#else
                    const auto bit=__builtin_ctzll(bits);
#endif
                    output.push_back(m_Entries[word*64+bit].key);
                    bits&=bits-1;
                }
            }
        }
    private:
        struct Entry
        {
            VansVKCascadeShadowCasterKey key;
            const void* identity=nullptr;
            std::uint64_t frameGeneration=0;
        };
        std::uint64_t m_Epoch=0,m_Serial=0,m_FrameGeneration=1;
        std::vector<Entry> m_Entries;
        std::vector<std::uint64_t> m_ViewMembers;
    };
    struct VansVKCascadeShadowInput
    {
        VansVKCascadeShadowKey key;
        VansVKCascadeShadowFrameKeys sourceKeys;
        std::vector<std::uint8_t> isStatic;
        std::vector<VansDrawBatch> staticBatches,dynamicBatches;
        std::uint64_t staticIndices=0;
        // 严格分割原实例区间，沿用既有 GPU 上传基址，不重排或重复上传实例。
        bool Partition(const std::vector<VansDrawBatch>& batches)
        {
            staticBatches.clear();dynamicBatches.clear();
            for (const auto& batch:batches)
            {
                if (batch.packetIndex>isStatic.size() || batch.instanceCount>isStatic.size()-batch.packetIndex ||
                    batch.instanceCount>std::numeric_limits<std::uint32_t>::max()-batch.firstInstance)
                    return false;
                std::uint32_t offset=0;
                while (offset<batch.instanceCount)
                {
                    const auto start=offset;const bool selected=isStatic[batch.packetIndex+offset]!=0;
                    while (++offset<batch.instanceCount && (isStatic[batch.packetIndex+offset]!=0)==selected) {}
                    (selected?staticBatches:dynamicBatches).push_back({batch.packetIndex+start,batch.firstInstance+start,offset-start});
                }
            }
            return true;
        }
    };
    class VansVKCascadeShadowReuse
    {
    public:
        // 录制并不发布有效内容；部分失败必须丢弃所有可能被覆盖的旧结果。
        bool Stage(std::size_t view,const VansVKCascadeShadowKey& key,std::uint64_t serial)
        {
            auto& state=m_Views[view];
            if (state.valid && state.published==key) return false;
            state.valid=false;state.pending=key;state.pendingSerial=serial;state.pendingWrite=true;
            return true;
        }
        void Commit(std::uint64_t serial)
        {
            for (auto& state:m_Views)
                if (state.pendingWrite && state.pendingSerial==serial)
                { state.published=std::move(state.pending);state.valid=true;state.pendingWrite=false; }
        }
        void Invalidate()
        { for (auto& state:m_Views) {state.valid=false;state.pendingWrite=false;} }
        void InvalidateView(std::size_t view)
        { m_Views[view].valid=false;m_Views[view].pendingWrite=false; }
    private:
        struct View
        {
            VansVKCascadeShadowKey published,pending;
            std::uint64_t pendingSerial=0;
            bool valid=false,pendingWrite=false;
        };
        std::array<View, LIGHT_CASCADE_COUNT> m_Views;
    };
}
