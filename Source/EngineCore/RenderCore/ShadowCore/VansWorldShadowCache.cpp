#include "VansWorldShadowCache.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace VansGraphics
{
    namespace
    {
        bool DirectionChanged(const VansWorldShadowData& data,glm::vec3 light)
        {
            // Coarse distant shadows tolerate up to one shadow texel of angular drift.
            const float span=std::max(data.sampling.x*VansWorldShadowCache::Resolution,1.f);
            const float angle=std::min(.002f,data.sampling.x/span);
            return glm::dot(glm::vec3(data.lightDirection),light)<std::cos(angle);
        }
        VansWorldShadowData Build(const VansRenderAABB& bounds,glm::vec3 light,std::uint32_t layer)
        {
            const auto center=(bounds.min+bounds.max)*.5f;
            const float radius=std::max(glm::length(bounds.max-bounds.min)*.5f,1.f);
            const auto up=std::abs(light.y)>.98f?glm::vec3(0,0,1):glm::vec3(0,1,0);
            const auto view=glm::lookAt(center+light*(radius+16.f),center,up);
            glm::vec3 lo(1.e30f),hi(-1.e30f);
            for (unsigned i=0;i<8;++i)
            {
                const glm::vec3 corner((i&1)?bounds.max.x:bounds.min.x,
                    (i&2)?bounds.max.y:bounds.min.y,(i&4)?bounds.max.z:bounds.min.z);
                const auto v=glm::vec3(view*glm::vec4(corner,1));lo=glm::min(lo,v);hi=glm::max(hi,v);
            }
            const float texel=std::max(std::max(hi.x-lo.x,hi.y-lo.y)/float(VansWorldShadowCache::Resolution-8),.001f);
            const float half=texel*VansWorldShadowCache::Resolution*.5f;
            const glm::vec2 mid=glm::round(glm::vec2(lo+hi)*.5f/texel)*texel;
            const float nearZ=std::max(-hi.z-8.f,.01f),farZ=std::max(-lo.z+8.f,nearZ+1.f);
            auto projection=glm::ortho(mid.x-half,mid.x+half,mid.y-half,mid.y+half,nearZ,farZ);
            // Engine shadow matrices are GL [-1,1]; convert exactly once to Vulkan [0,1].
            glm::mat4 depth(1);depth[2][2]=.5f;depth[3][2]=.5f;
            VansWorldShadowData data;data.viewProjection=depth*projection*view;
            data.lightDirection=glm::vec4(light,0);data.sampling={texel,1.f/(farZ-nearZ),0,0};
            data.state={1,layer,VansWorldShadowCache::Resolution,0};return data;
        }
    }
    void VansWorldShadowCache::Reset() { *this=VansWorldShadowCache{}; }
    bool VansWorldShadowCache::Stage(const VansWorldShadowInput& input,glm::vec3 light,
        std::uint64_t generation,std::uint64_t serial)
    {
        m_StagedSerial=0;
        if (generation!=m_ImageGeneration || input.sceneEpoch!=m_SceneEpoch)
        { Reset();m_ImageGeneration=generation;m_SceneEpoch=input.sceneEpoch; }
        if (!input.bounds.IsValid() || !serial || (!std::isfinite(light.x) || !std::isfinite(light.y) || !std::isfinite(light.z)) || glm::dot(light,light)<1.e-8f)
        { m_Active.state.x=0;m_Building=false;return false; }
        light=glm::normalize(light);
        if (!m_Building && m_Active.state.x && m_ActiveContent==input.content && !DirectionChanged(m_Active,light))
            return false;
        // Always finish this light snapshot before refreshing toward the latest direction.
        // Restarting on angular drift can starve the cache during continuous sun motion.
        if (!m_Building || input.content!=m_BuildContent)
        {
            m_Build=Build(input.bounds,light,m_Active.state.x?1u-m_Active.state.y:0u);
            m_BuildContent=input.content;m_NextTile=0;m_Building=true;
        }
        m_StagedSerial=serial;return true;
    }
    VansWorldShadowData VansWorldShadowCache::SampleData() const
    {
        return HasJob() && m_NextTile+1==TileCount?m_Build:m_Active;
    }
    void VansWorldShadowCache::Commit(std::uint64_t serial)
    {
        if (!serial || serial!=m_StagedSerial) return;
        if (++m_NextTile==TileCount)
        { m_Active=m_Build;m_ActiveContent=m_BuildContent;m_Building=false; }
        m_StagedSerial=0;
    }
    glm::mat4 VansWorldShadowCache::TileViewProjection() const
    {
        const float x=float(m_NextTile%TileSide),y=float(m_NextTile/TileSide);
        glm::mat4 crop(1);crop[0][0]=crop[1][1]=float(TileSide);
        crop[3][0]=float(TileSide)-1.f-2.f*x;
        // Negative viewport height: image tile zero is positive light-space Y.
        crop[3][1]=2.f*y+1.f-float(TileSide);
        return crop*m_Build.viewProjection;
    }
}
