#pragma once
#include "VansShadowCasterStore.h"
#include "VansShadowCasterStability.h"
#include "VansWorldShadowCache.h"

namespace VansGraphics
{
    // World 静态内容与相机无关；只观察变化代理和等待重新稳定的代理。
    class VansWorldShadowContent final
    {
    public:
        void Prepare(const VansRenderSceneFrameSnapshot& snapshot,const VansShadowCasterStore& casters,
            VansShadowCasterStability& stability);
        const VansWorldShadowInput& Input() const { return m_Input; }
        const std::vector<std::uint32_t>& Sources() const { return m_Sources; }
    private:
        struct Source
        {
            VansRenderProxyHandle proxy;
            VansRenderAABB bounds;
            std::uint64_t geometry=0,pose=0;
            bool included=false;
        };
        std::vector<Source> m_Records;
        std::vector<std::uint32_t> m_Sources;
        std::vector<VansRenderProxyHandle> m_Pending,m_Work;
        VansWorldShadowInput m_Input;
        std::uint64_t m_Epoch=0;
        bool m_HasEpoch=false;
    };
}
