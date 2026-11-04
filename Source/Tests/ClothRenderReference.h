#pragma once
#include "../EngineCore/RenderCore/Animation/VansClothRenderBinding.h"
#include "../EngineCore/RenderCore/VansRenderSceneSnapshot.h"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace VansTests
{
// 用户接受小幅外观近似：相对伸长界外最多增加 1 cm，且总比例不能超过 1.5。
// 连续的绝对+相对界避免长边刚越过 1.25 时反而被更严的绝对阈值拒绝。
// 物理解算约束及固定点检查独立保持，风向响应须明显高于世界坐标量化噪声。
inline constexpr float ClothMinimumWindResponseMeters=.0005f;
inline bool ClothRenderEdgeWithinVisualLimits(float displayLength,float restLength)
{
    const auto ratio=displayLength/restLength;
    return ratio<=1.5f && displayLength<=1.25f*restLength+.01f;
}
// Inspection is explicit and test-only. Normal GPU presentation never reconstructs these CPU vertices.
inline VansGraphics::VansRenderClothFrameData EvaluateClothReference(const VansGraphics::VansRenderClothFrameData& input)
{
    if(input.geometry->simulationParticles.empty())return input;
    VansGraphics::VansClothRenderBinding reference(input.geometry->mesh);
    std::vector<glm::vec3> particles;particles.reserve(input.geometry->simulationParticles.size());
    for(const auto& p:input.geometry->simulationParticles)particles.emplace_back(p);
    auto result=input;std::string error;
    if(!reference.BuildFrame(particles,input.geometry->model,0,result,error))throw std::runtime_error(error);
    result.bounds=input.bounds;
    return result;
}
inline std::vector<VansGraphics::VansRenderClothFrameData> EvaluateClothReferences(
    const std::vector<VansGraphics::VansRenderClothFrameData>& input)
{
    std::vector<VansGraphics::VansRenderClothFrameData> result;result.reserve(input.size());
    for(const auto& frame:input)result.push_back(EvaluateClothReference(frame));return result;
}
class ClothReferenceCache
{
    struct Entry
    {
        std::shared_ptr<const VansGraphics::VansRenderClothGeometry> source,reference;
    };
    std::unordered_map<std::string,Entry> m_Entries;
public:
    std::vector<VansGraphics::VansRenderClothFrameData> Evaluate(const std::vector<VansGraphics::VansRenderClothFrameData>& input)
    {
        std::vector<VansGraphics::VansRenderClothFrameData> result;result.reserve(input.size());
        for(const auto& frame:input)
        {
            auto& entry=m_Entries[frame.entityGuid];auto copy=frame;
            if(entry.source!=frame.geometry)
            {
                auto evaluated=EvaluateClothReference(frame);
                entry={frame.geometry,evaluated.geometry};
            }
            copy.geometry=entry.reference;result.push_back(std::move(copy));
        }
        return result;
    }
};
struct ClothGpuErrorMetrics {float position=0,normal=0,tangent=0,uv=0;};
inline std::vector<glm::vec4> CheckClothGpuVertices(const std::uint16_t* actual,
    const VansGraphics::VansRenderClothFrameData& frame,ClothGpuErrorMetrics* metrics=nullptr)
{
    const auto& geometry=*frame.geometry;const auto stride=geometry.mesh->packedStride;
    // CPU/GPU 的世界坐标往返运算顺序不同，局部近零坐标仍会承受世界坐标的 FP32 误差。
    // 误差界同时覆盖此舍入与半精度位置量化，不能仅按局部坐标大小设相对误差。
    const glm::mat3 inverse=glm::mat3(glm::inverse(frame.model));
    const auto rowMagnitude=[&](unsigned row){return std::abs(inverse[0][row])+std::abs(inverse[1][row])+std::abs(inverse[2][row]);};
    const float inverseScale=std::max({rowMagnitude(0),rowMagnitude(1),rowMagnitude(2)});
    float worldMagnitude=1.0f;
    for(const auto& p:geometry.currentWorldPositions)
        worldMagnitude=std::max({worldMagnitude,std::abs(p.x),std::abs(p.y),std::abs(p.z)});
    const float transformError=8.0f*std::numeric_limits<float>::epsilon()*worldMagnitude*inverseScale;
    std::vector<glm::vec4> positions(geometry.currentWorldPositions.size());
    for(std::size_t v=0;v<positions.size();++v)
    {
        const auto* expected=geometry.simulatedVertices.data()+v*stride;
        for(unsigned c=0;c<stride;++c)
        {
            const auto a=glm::unpackHalf1x16(actual[v*stride+c]),b=glm::unpackHalf1x16(expected[c]);
            const float tolerance=c<3?std::max({.0001f,std::abs(b)*.001f,transformError}):c==3 || c==4 || c==11?0.f:.01f;
            if(metrics)
            {
                auto& maximum=c<3?metrics->position:c<5?metrics->uv:c<8?metrics->normal:metrics->tangent;
                maximum=std::max(maximum,std::abs(a-b));
            }
            if(!std::isfinite(a) || std::abs(a-b)>tolerance)
            {
                const auto error="Cloth GPU vertex mismatch entity="+frame.entityGuid+" vertex="+std::to_string(v)+
                    " component="+std::to_string(c)+" actual="+std::to_string(a)+" expected="+std::to_string(b)+" tolerance="+std::to_string(tolerance);
                std::cerr<<error<<std::endl;throw std::runtime_error(error);
            }
        }
        positions[v]=frame.model*glm::vec4(glm::unpackHalf1x16(actual[v*stride]),
            glm::unpackHalf1x16(actual[v*stride+1]),glm::unpackHalf1x16(actual[v*stride+2]),1);
    }
    return positions;
}
inline void CheckClothGpuHistory(const void* data,const std::vector<glm::vec4>& expected)
{
    for(std::size_t v=0;v<expected.size();++v)
    {
        glm::vec4 actual;std::memcpy(&actual,static_cast<const std::uint8_t*>(data)+v*sizeof(actual),sizeof(actual));
        if(!std::isfinite(actual.x) || !std::isfinite(actual.y) || !std::isfinite(actual.z) ||
            glm::any(glm::greaterThan(glm::abs(actual-expected[v]),glm::vec4(.00015f))))
        {
            std::cerr<<"Cloth GPU history mismatch vertex="<<v<<" actual="<<actual.x<<','<<actual.y<<','<<actual.z
                <<" expected="<<expected[v].x<<','<<expected[v].y<<','<<expected[v].z<<std::endl;
            throw std::runtime_error("Cloth GPU history differs from the last accepted GPU vertices");
        }
    }
}
}
