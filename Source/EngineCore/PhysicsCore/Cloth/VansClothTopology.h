#pragma once

#include "VansClothPreparedMesh.h"

namespace VansEngine
{
// Values shared by matching instances. No transforms, live positions, or material multipliers.
struct VansClothTopology
{
    using Index=std::uint32_t;
    struct Edge { Index a,b; float length; };
    struct Strain
    {
        std::array<Index,3> points;
        Index face;
        // Columns of Ds * inverse(Dm) are linear functions of x1-x0 and x2-x0.
        float invU,skew,invV,area;
    };
    struct Bend
    {
        std::array<Index,4> points;
        float restAngle,scale;
    };
    struct Tether { Index point,pin; float length; };
    struct Seam { Index edge,face; };
    float membraneComplianceScale=1,bendingComplianceScale=1;
    float windExposure=1;
    // 粗代理上近似共线的固定边，作为长程弯曲的自由转轴。
    glm::vec3 suspensionAxis{0};
    float suspensionWeight=0;
    std::vector<Index> suspended;
    std::vector<Index> freePoints;
    std::vector<Edge> edges;
    std::vector<Index> component;
    std::vector<Edge> sourceLinks;
    struct Transfer
    {
        std::array<Index,6> points{};
        std::array<float,6> weights{};
        Index count=0;
        float length=0;
    };
    std::vector<Transfer> transfers;
    std::vector<Strain> strains;
    std::vector<Bend> bends;
    std::vector<Index> strainBatches,bendBatches;
    std::vector<Tether> tethers;
    std::vector<Seam> seams;
    std::vector<Index> facePatch;
};

void VansBuildClothComponents(const VansClothPreparedMesh& mesh,VansClothTopology& topology);
bool VansBuildClothTopology(const VansClothPreparedMesh& mesh,VansClothTopology& topology,std::string& error);
}
