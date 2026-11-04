#pragma once

#include "VansClothSettings.h"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace VansEngine
{
struct VansClothMeshInput
{
    const std::vector<float>* vertices = nullptr;
    const std::vector<float>* texCoords = nullptr;
    const std::vector<int>* indices = nullptr;
    std::uint32_t vertexCount = 0;
    std::uint32_t vertexStrideBytes = 0;
    glm::mat4 model{1.0f};
};

// 作者态烘焙：模拟三角形引用源渲染顶点，表面映射按同一源指纹验证。
struct VansClothSimulationMesh
{
    std::string sourceBindingFingerprint;
    struct SurfaceBinding {std::uint32_t triangle=0;glm::vec3 weights{1,0,0};};
    std::vector<std::uint32_t> triangles;
    std::vector<SurfaceBinding> surfaceBindings;
};

// 静态拓扑与粒子初始值，不持有 Mesh、Scene 或后端指针。
struct VansClothPreparedMesh
{
    struct DynamicEdge { std::uint32_t a,b; float restLength; };
    struct SurfaceEmbedding
    {
        std::array<std::uint32_t,3> particles{};
        glm::vec3 weights{1,0,0};
        glm::vec3 restOffset{0};
    };
    std::string geometryFingerprint;
    std::vector<glm::vec3> restLocalVertices;
    std::vector<glm::vec3> simulationRestLocalPositions;
    std::vector<SurfaceEmbedding> surfaceEmbeddings;
    std::vector<glm::mat3> restSurfaceFrames;
    std::vector<std::uint32_t> surfaceFrameNeighbors,surfaceFrameTriangles;
    bool hasSurfaceSkinning=false;
    float surfaceEnvelope=0;
    std::vector<glm::vec4> cookParticles;
    std::vector<glm::vec4> initialWorldParticles;
    std::vector<std::uint32_t> originalToParticle;
    std::vector<std::uint32_t> originalTriangles;
    std::vector<std::uint32_t> particleTriangles;
    std::vector<float> aerodynamicAreaScale;
    std::vector<DynamicEdge> dynamicEdges;
    std::vector<std::uint32_t> pinnedParticles;
    std::vector<glm::vec3> pinnedLocalPositions;
    std::vector<float> texCoords;
    std::vector<std::array<std::uint32_t, 4>> virtualParticles;
    std::array<glm::vec3, 4> virtualWeights{{glm::vec3(1.0f/3.0f),
        glm::vec3(0.5f,0.5f,0), glm::vec3(0,0.5f,0.5f), glm::vec3(0.5f,0,0.5f)}};
    glm::vec3 initialScale{1.0f};
    float massPerArea = 0.2f;
    float minimumEdgeLength = 0;
    std::uint32_t packedStride = 8;
    std::uint32_t removedTriangles = 0;
};

bool VansClothGeometryFingerprint(const VansClothMeshInput& source, std::string& fingerprint, std::string& error);
std::string VansClothSimulationBindingFingerprint(const std::string& geometryFingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,const std::vector<std::uint32_t>& pinnedVertices);
bool VansPrepareClothMesh(const VansClothMeshInput& source, const std::string& expectedFingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,
    const std::vector<std::uint32_t>& pinnedVertices, const VansClothSettings& settings,
    const std::optional<VansClothSimulationMesh>& simulationMesh,
    VansClothPreparedMesh& output, std::string& error);
struct VansClothSurfaceScratch
{
    std::vector<glm::vec3> normals;
    std::vector<glm::mat3> rotations;
};
void VansClothSurfacePositions(const VansClothPreparedMesh& mesh,
    const std::vector<glm::vec3>& particles,const glm::mat4& model,
    VansClothSurfaceScratch& scratch,std::vector<glm::vec3>& positions);
void VansClothRestPositions(const VansClothPreparedMesh& mesh,const glm::mat4& model,
    std::vector<glm::vec3>& positions);
}
