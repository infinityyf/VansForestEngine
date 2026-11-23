#pragma once
#include "VansPcgSplineEvaluator.h"
#include <cmath>

namespace Vans
{
// Sample indices are inclusive cross sections. Only the intervals between them are removed.
struct VansPcgRoadCut
{
    std::size_t road, first, last;
};

struct VansPcgRoadJunction
{
    glm::vec3 center{};
    std::vector<glm::vec3> boundary; // counterclockwise in XZ, star-shaped about center
    struct Entrance { std::size_t road, row, firstVertex; bool forward; };
    std::vector<Entrance> entrances;
    std::vector<float> boundaryWeights; // between successive entrance cross sections
    std::vector<VansPcgRoadCut> cuts;
    glm::vec2 minimum{}, maximum{};
    bool HeightAt(glm::vec2 world, float& height) const;
};

// Input slots refer to the caller's roads; a null slot does not participate.
std::vector<VansPcgRoadJunction> BuildPcgRoadJunctions(
    const std::vector<const VansPcgEvaluatedSpline*>& roads, float tolerance,
    std::vector<std::string>* warnings=nullptr);

inline glm::vec3 PcgRoadSide(const VansPcgSplineSample& p, bool rightSide)
{
    auto right=p.right;
    right.y=std::tan(glm::radians(p.bankAngleDegrees));
    return p.position+right*(rightSide?p.rightWidth:-p.leftWidth);
}
}
