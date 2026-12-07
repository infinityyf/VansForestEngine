#pragma once
#include "../../PcgCore/VansPcgSplineField.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace VansGraphics
{
class VansGraphicsShader;

struct VansProjectedSplineDecalPrograms
{
    const VansGraphicsShader* road;
    const VansGraphicsShader* spline;

    static VansProjectedSplineDecalPrograms ResolveBuiltIns();
};

struct VansProjectedSplineDecalSource
{
    std::shared_ptr<const Vans::VansPcgSplineSurface> spline;
    int materialIndex;
    int priority;
    float minimumDot;
};

// 每个样条带三角形向世界 -Y 挤出。一个棱柱的全部顶点携带相同
// 投影坐标基，fragment 使用接收地表位置求 UV，绝不插值代理表面的 UV。
struct VansSplineDecalVertex
{
    glm::vec3 position{};
    glm::vec4 originDepth{};
    glm::vec3 edge1{};
    glm::vec3 edge2{};
    glm::vec4 uv01{};
    glm::vec2 uv2{};
    // Starting longitudinal UV, inverse UV span, and full spline length in meters.
    glm::vec3 fadeRange{};
};

// Each vector is a std430 column. The edge w components carry the third UV.
struct alignas(16) VansSplineDecalProjection
{
    glm::vec4 originDepth;
    glm::vec4 edge1Uv2X;
    glm::vec4 edge2Uv2Y;
    glm::vec4 uv01;
};
static_assert(sizeof(VansSplineDecalProjection) == 64);

inline glm::vec3 SplineDecalFadeRange(const Vans::VansPcgSplineSurface& surface)
{
    float splineLength=0.0f;
    for (std::size_t i=2;i+1<surface.vertices.size();i+=2)
    {
        const auto previous=(surface.vertices[i-2].position+surface.vertices[i-1].position)*.5f;
        const auto current=(surface.vertices[i].position+surface.vertices[i+1].position)*.5f;
        splineLength+=glm::length(current-previous);
    }
    const float startUV=surface.vertices.empty()?0.0f:surface.vertices.front().uv.y;
    const float endUV=surface.vertices.empty()?0.0f:surface.vertices.back().uv.y;
    const float uvSpan=endUV-startUV;
    return glm::vec3(startUV,std::abs(uvSpan)>1e-6f?1.0f/uvSpan:0.0f,splineLength);
}

template <typename Visitor>
void VisitSplineDecalProjections(const Vans::VansPcgSplineSurface& surface, Visitor&& visit)
{
    const float depth=std::max(surface.projectedDepth,.05f);
    for (std::size_t i=0;i+2<surface.indices.size();i+=3)
    {
        const auto& a=surface.vertices.at(surface.indices[i]);
        const auto& b=surface.vertices.at(surface.indices[i+1]);
        const auto& c=surface.vertices.at(surface.indices[i+2]);
        const glm::vec3 e1=b.position-a.position,e2=c.position-a.position;
        const float area=e1.x*e2.z-e1.z*e2.x;
        if (std::abs(area)<1e-8f) continue;
        const VansSplineDecalProjection projection{
            glm::vec4(a.position,depth),glm::vec4(e1,c.uv.x),glm::vec4(e2,c.uv.y),glm::vec4(a.uv,b.uv)};
        visit(projection,std::array<glm::vec3,3>{a.position,b.position,c.position},area);
    }
}

inline void BuildSplineDecalGeometry(const Vans::VansPcgSplineSurface& surface,
    std::vector<VansSplineDecalVertex>& vertices, std::vector<std::uint32_t>& indices)
{
    vertices.clear();indices.clear();
    vertices.reserve(surface.indices.size()*2);
    indices.reserve(surface.indices.size()*8);
    const glm::vec3 fadeRange=SplineDecalFadeRange(surface);
    VisitSplineDecalProjections(surface,[&](const VansSplineDecalProjection& projection,
        const std::array<glm::vec3,3>& positions,float area) {
        const auto base=static_cast<std::uint32_t>(vertices.size());
        for (float offset:{0.f,-projection.originDepth.w})
            for (const auto& position:positions)
                vertices.push_back({position+glm::vec3(0,offset,0),projection.originDepth,
                    glm::vec3(projection.edge1Uv2X),glm::vec3(projection.edge2Uv2Y),projection.uv01,
                    glm::vec2(projection.edge1Uv2X.w,projection.edge2Uv2Y.w),fadeRange});
        const auto add=[&](std::uint32_t x,std::uint32_t y,std::uint32_t z) {
            // 保持所有棱柱向外绕序，包括反转点序/局部折返后的道路。
            if (area>0) std::swap(y,z);
            indices.insert(indices.end(),{base+x,base+y,base+z});
        };
        add(0,1,2);add(3,5,4);
        for (std::uint32_t j=0;j<3;++j)
        {
            const auto k=(j+1)%3;
            add(j,j+3,k+3);add(j,k+3,k);
        }
    });
}
}
