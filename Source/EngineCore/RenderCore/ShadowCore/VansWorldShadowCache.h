#pragma once
#include "../VansRenderBounds.h"
#include <glm/glm.hpp>
#include <cstdint>

namespace VansGraphics
{
    struct VansWorldShadowInput
    {
        VansRenderAABB bounds;
        std::uint64_t sceneEpoch = 0;
        std::uint64_t content = 1469598103934665603ull;
        void Observe(const void* data,std::size_t bytes)
        { auto* p=static_cast<const unsigned char*>(data);while(bytes--) {content^=*p++;content*=1099511628211ull;} }
        void Include(const VansRenderAABB& box)
        {if(box.IsValid()) {bounds.min=glm::min(bounds.min,box.min);bounds.max=glm::max(bounds.max,box.max);}}
    };

    struct alignas(16) VansWorldShadowData
    {
        glm::mat4 viewProjection{1}; // Vulkan depth, negative-height viewport
        glm::vec4 lightDirection{};
        glm::vec4 sampling{}; // world texel, inverse depth range, reserved
        glm::uvec4 state{}; // valid, array layer, resolution, reserved
    };
    static_assert(sizeof(VansWorldShadowData)==112);

    // Backend-owned publication state. Camera movement never invalidates it.
    class VansWorldShadowCache
    {
    public:
        static constexpr std::uint32_t Resolution=2048, TileSide=4, TileCount=TileSide*TileSide;
        bool Stage(const VansWorldShadowInput& input,glm::vec3 light,std::uint64_t imageGeneration,
            std::uint64_t serial,std::uint32_t resolution=Resolution);
        void Commit(std::uint64_t serial);
        void Reset();
        bool HasJob() const { return m_StagedSerial!=0; }
        const VansWorldShadowData& BuildData() const { return m_Build; }
        VansWorldShadowData SampleData() const;
        glm::mat4 TileViewProjection() const;
        std::uint32_t Tile() const { return m_NextTile; }
    private:
        VansWorldShadowData m_Active{},m_Build{};
        std::uint64_t m_ActiveContent=0,m_BuildContent=0,m_ImageGeneration=0,m_StagedSerial=0,m_SceneEpoch=0;
        std::uint32_t m_NextTile=0;
        bool m_Building=false;
    };
}
