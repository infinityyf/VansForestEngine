#pragma once
#include "../ShadowCore/VansShadowDrawSubmission.h"
#include "../VansRenderBootstrapSettings.h"
#include <GLM/glm.hpp>
#include <array>
#include <utility>
#include <cstdint>
#include <cstring>
#include <vector>

namespace VansGraphics
{
    struct VansVKCascadeShadowKey
    {
        std::uint64_t sceneEpoch=0,imageGeneration=0;
        glm::mat4 viewProjection{1.0f};
        std::vector<VansShadowDrawContentKey> casters;
        bool operator==(const VansVKCascadeShadowKey& other) const
        {
            return sceneEpoch==other.sceneEpoch && imageGeneration==other.imageGeneration &&
                std::memcmp(&viewProjection,&other.viewProjection,sizeof(viewProjection))==0 && casters==other.casters;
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
