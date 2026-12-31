#pragma once

#include <array>
#include <glm/glm.hpp>

namespace VansEngine::Cloth
{
enum class Pair { PointFace, EdgeEdge, PointCapsule, EdgeCapsule, FaceCapsule };
using Features=std::array<glm::dvec4,5>;
struct Distance
{
    glm::dvec3 delta{0};
    std::array<double,5> weights{};
    double gap=0;
};
enum class SweepResult { Clear, Hit, Indeterminate };
struct Impact
{
    Distance closest;
    glm::dvec3 normal{0};
    double time=0;
};
Distance Closest(Pair pair,const Features& positions,double target);
SweepResult Sweep(Pair pair,const Features& start,const Features& end,double target,Impact& impact);
}
