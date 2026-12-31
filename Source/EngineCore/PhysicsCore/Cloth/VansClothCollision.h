#pragma once

#include "VansClothMaterial.h"
#include "VansClothCompute.h"
#include "VansClothWorld.h"

namespace VansEngine::Cloth
{
struct Bounds {glm::vec3 low,high;};
struct GridEntry {glm::ivec3 cell; Index feature,next,dynamicNext;};
struct Contact
{
    std::array<Index,4> points{};
    glm::vec4 weights{0};
    glm::vec3 normal{0},offset{0},travel{0},tangent{0};
    float target=0,lambda=0,mass=0;
    Index next=UINT32_MAX;
    double time=0;
};
struct Collision
{
    struct Fold
    {
        std::array<Index,4> points;
        glm::vec4 weights;
        float clearance,mass;
    };
    // folds 是近静止支撑，layers 是粒子过疏区域内相对面上的单侧支撑。
    std::vector<Fold> folds,layers,pinLayers;
    void PrepareFolds(const VansClothPreparedMesh& mesh,const VansClothTopology& topology,
        const std::vector<float>& inverseMass,float distance);
    std::vector<Index> head,visited,large;
    std::vector<GridEntry> entries;
    std::vector<std::uint64_t> slabs,excluded;
    std::vector<Bounds> boxes;
    std::vector<double> shapeMargin;
    std::vector<Bounds> edgeBoxes;
    bool useSimd=GetClothComputeSelection().simd;
    std::vector<Contact> active;
    std::vector<Index> contactHead;
    std::vector<unsigned char> changed;
    std::vector<glm::vec4> from,to;
    bool Resolve(const VansClothPreparedMesh& mesh,const VansClothTopology& topology,
        const VansClothSettings& settings,const std::vector<float>& inverseMass,
        const std::vector<Index>& capsules,const Points& before,Points& x,
        float dt,VansClothDiagnostics& diagnostics,std::string& error);
    std::uint64_t Bytes() const;

private:
    bool ResolveContacts(const VansClothPreparedMesh& mesh,const VansClothTopology& topology,
        const VansClothSettings& settings,const std::vector<float>& inverseMass,
        const std::vector<Index>& capsules,const Points& before,Points& x,
        VansClothDiagnostics& diagnostics,std::string& error);
};
}
