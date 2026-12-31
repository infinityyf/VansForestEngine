#pragma once
#include <glm/glm.hpp>
#include <cmath>

namespace VansEngine::Cloth
{
inline glm::mat3 SurfaceFrame(glm::vec3 normal,glm::vec3 tangent,const glm::mat3& fallback)
{
    if(glm::dot(normal,normal)<1.e-14f)normal=fallback[2];
    normal=glm::normalize(normal);tangent-=normal*glm::dot(tangent,normal);
    if(glm::dot(tangent,tangent)<1.e-14f)tangent=fallback[0]-normal*glm::dot(fallback[0],normal);
    if(glm::dot(tangent,tangent)<1.e-14f)tangent=glm::cross(normal,std::abs(normal.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0));
    tangent=glm::normalize(tangent);return {tangent,glm::cross(normal,tangent),normal};
}

inline glm::mat3 VansClothSurfaceRotation(glm::vec3 normal,glm::vec3 tangent,
    glm::vec3 edge,glm::vec3 next,const glm::mat3& root,const glm::mat3& rest)
{
    const auto fallback=SurfaceFrame(glm::cross(edge,next),edge,root*rest);
    return SurfaceFrame(normal,tangent,fallback)*glm::transpose(rest);
}
}
