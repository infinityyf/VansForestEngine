#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace VansGraphics::SmokeLod
{
// Bound screen displacement at the nearest point of the sphere. Use the
// actual projection, including off-axis and orthographic cameras.
inline float PixelsPerMeter(const glm::mat4& worldToClip,glm::vec2 viewport,glm::vec4 sphere)
{
    const auto rows=glm::transpose(worldToClip);
    const auto center=worldToClip*glm::vec4(glm::vec3(sphere),1.f);
    const auto dw=glm::vec3(rows[3]);
    const float nearest=center.w-sphere.w*glm::length(dw);
    if (!(nearest>1.e-5f && viewport.x>0 && viewport.y>0))
        return std::numeric_limits<float>::infinity();
    const auto scale=[&](int i) {
        return viewport[i]*glm::length(glm::vec3(rows[i])-dw*(center[i]/center.w));
    };
    return .5f*std::max(scale(0),scale(1))/nearest;
}

// The file's coarse level has four fine voxels per axis. Bound all diagonals,
// including non-uniform scale and shear, before using it as the display level.
inline bool SubpixelCells(const glm::mat4& transform,glm::uvec3 extent,float pixelsPerMeter,bool previous)
{
    if (glm::any(glm::equal(extent,glm::uvec3(0)))) return false;
    const auto x=glm::vec3(transform[0])*(4.f/extent.x);
    const auto y=glm::vec3(transform[1])*(4.f/extent.y);
    const auto z=glm::vec3(transform[2])*(4.f/extent.z);
    const float diagonal=std::max({glm::length(x+y+z),glm::length(x+y-z),
        glm::length(x-y+z),glm::length(x-y-z)});
    return diagonal*pixelsPerMeter < (previous ? 1.f : .75f);
}

// A subpixel cell alone does not bound transport error. The fallback stores
// spatial averages, which can erase opaque filaments and emissive hot spots.
// Bound tau even if the entire longest chord is filled with unit density.
inline bool CanAverageDensity(float diameter,float extinction,const std::array<float,3>& emission)
{
    return diameter*extinction<=.125f && emission[0]==0.f && emission[1]==0.f && emission[2]==0.f;
}

// Keep at least two shadow texels per projected pixel of the entire light
// influence. One common pitch keeps the six cube faces and atlas rows aligned.
inline uint32_t LocalResolution(uint32_t maximum,float projectedDiameter,uint32_t previous)
{
    uint32_t size=maximum;
    while (size>64 && projectedDiameter < size*(previous && previous<size ? .25f : .20f))
        size/=2;
    return size;
}
}
