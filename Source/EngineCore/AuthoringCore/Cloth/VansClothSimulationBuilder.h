#pragma once
#include "../../PhysicsCore/Cloth/VansClothPreparedMesh.h"

namespace Vans
{
struct VansClothSimulationBakeReport
{
    std::uint32_t sourceParticles=0,simulationParticles=0,sourceTriangles=0,simulationTriangles=0;
    float maximumSurfaceOffsetMeters=0;
    std::uint32_t mergedThicknessPairs=0,simulationSourceTriangles=0;
    bool HasReduction() const {return simulationParticles<sourceParticles || simulationTriangles<sourceTriangles;}
};

// 只在作者态运行；保留所有显式固定粒子，并沿源拓扑烘焙表面映射。
bool VansBuildClothSimulationMesh(const VansEngine::VansClothMeshInput& source,const std::string& fingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,const std::vector<std::uint32_t>& pins,
    const VansEngine::VansClothSettings& material,const VansEngine::VansClothSimulationBakeSettings& settings,
    VansEngine::VansClothSimulationMesh& output,VansClothSimulationBakeReport& report,std::string& error);
}
