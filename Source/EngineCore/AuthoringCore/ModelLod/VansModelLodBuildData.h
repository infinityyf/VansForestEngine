#pragma once
#include "../../AssetCore/VansModelLod.h"
#include "../../AssetCore/VansVegetationWindData.h"
#include "../../AnimationCore/VansAnimationTypes.h"
#include <glm/glm.hpp>
#include <vector>
#include <filesystem>
namespace Vans { struct VansAssetMeta; }
namespace Vans::ModelLodBuild
{
struct Vertex {
    glm::vec3 position, normal;
    glm::vec2 uv;
    VansVegetationWindVertex wind;
    glm::vec4 tangent{};
    VansGraphics::VertexBoneData skin;
};
struct SubmeshRange {uint32_t firstVertex,vertexCount,firstIndex,indexCount,sourceSection=0;};
struct SkinLayout { uint64_t paletteSignature=0; uint32_t boneCount=0; bool tangents=false; };
struct Part
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SubmeshRange> meshes;
    std::vector<VansVegetationWindBone> windBones;
    float maximumDisplacement=0;
    SkinLayout skin;
};
bool ReadGeometry(const std::filesystem::path& path,float scale,int submesh,bool multiMesh,
    Part& part,std::string& error,const VansAssetMeta* modelMeta=nullptr);
bool GeometryExternalBuffers(const std::filesystem::path& path,
    std::vector<std::filesystem::path>& files,std::string& error);
std::string EncodeGlb(const std::vector<Vertex>& vertices,const std::vector<uint32_t>& indices,
    const std::vector<VansVegetationWindBone>& windBones={},float maximumDisplacement=0,
    const std::vector<SubmeshRange>& meshes={},SkinLayout skin={});
}
