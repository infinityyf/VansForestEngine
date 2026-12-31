#include "VansModelLodBuildData.h"
#include "../../AssetCore/Importers/VansAssimpFileReader.h"
#include "../../AssetCore/Importers/VansVegetationWindReader.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/Importers/VansMultiMeshSource.h"
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <functional>

namespace Vans::ModelLodBuild
{
namespace
{
bool ReadSkinnedGeometry(const std::filesystem::path& path, float scale, int section,
    const VansAssetMeta& meta, Part& part, std::string& error)
{
    using namespace VansGraphics;
    const bool tangents = meta.ReadBoolSetting("generateTangents", true);
    VansMultiMeshSource source;
    if (!source.Open(path, tangents, scale, ReadSkeletalMeshImportSettings(meta), false, error))
        return false;
    const auto& skeleton = source.Animation().skeleton;
    const auto sections = source.SectionCount();
    if (skeleton.bones.empty() || sections == 0 ||
        (section >= 0 && static_cast<std::size_t>(section) >= sections))
    {
        error = "Cannot read canonical skeletal model sections.";
        return false;
    }

    part.skin = { VansMeshLodSkin::PaletteSignature(skeleton), uint32_t(skeleton.bones.size()), tangents };
    for (std::uint32_t i = 0; i < sections; ++i)
    {
        if (section >= 0 && i != static_cast<std::uint32_t>(section))
            continue;
        VansModelSourceSection mesh;
        if (!source.ReadSection(i, mesh, error))
            return false;
        const auto& positions = mesh.geometry.positionsAndNormals;
        const auto& uv = mesh.geometry.texCoords;
        const auto& packed = mesh.geometry.packedVertices;
        const auto& weights = mesh.boneWeights;
        const auto& indices = mesh.geometry.indices;
        const auto count = static_cast<std::uint32_t>(mesh.geometry.vertexCount);
        if (positions.size()!=8ull*count || uv.size()!=2ull*count || weights.size()!=count ||
            indices.empty() || (tangents && packed.size()!=12ull*count))
        {
            error="Skeletal model has incomplete canonical geometry or weights.";
            return false;
        }
        const auto firstVertex=uint32_t(part.vertices.size());
        part.meshes.push_back({firstVertex,count,uint32_t(part.indices.size()),uint32_t(indices.size()),i});
        for (uint32_t v=0;v<count;++v)
        {
            Vertex vertex{};
            vertex.position={positions[v*8],positions[v*8+1],positions[v*8+2]};
            vertex.normal={positions[v*8+4],positions[v*8+5],positions[v*8+6]};
            vertex.uv={uv[v*2],uv[v*2+1]};
            if (tangents)
            {
                const auto* t=packed.data()+v*12+8;
                const glm::vec3 direction=glm::normalize(glm::vec3(
                    glm::unpackHalf1x16(t[0]),glm::unpackHalf1x16(t[1]),glm::unpackHalf1x16(t[2])));
                vertex.tangent={direction,glm::unpackHalf1x16(t[3])};
            }
            std::array<std::pair<int,float>,MAX_BONE_INFLUENCE> influences{};
            for (size_t j=0;j<influences.size();++j)
            {
                const auto weight=weights[v].weights[j];
                influences[j]={weight>0.f?weights[v].boneIDs[j]:0,weight};
            }
            std::sort(influences.begin(),influences.end(),[](const auto& a,const auto& b) {
                return (a.second>0)!=(b.second>0) ? a.second>0 : a<b;
            });
            for (size_t j=0;j<influences.size();++j)
            {
                vertex.skin.boneIDs[j]=influences[j].first;
                vertex.skin.weights[j]=influences[j].second;
            }
            part.vertices.push_back(vertex);
        }
        for (int index:indices) part.indices.push_back(firstVertex+uint32_t(index));
    }
    return true;
}
}

bool GeometryExternalBuffers(const std::filesystem::path& path,
    std::vector<std::filesystem::path>& files,std::string& error)
{
    files.clear();if(path.extension()!=".gltf")return true;
    try {
        std::string bytes;if(!VansFileStorage::ReadAllBytes(path,bytes,error))return false;
        const auto json=nlohmann::json::parse(bytes);
        for(const auto& buffer:json.value("buffers",nlohmann::json::array())) {
            const auto uri=buffer.value("uri",std::string{});
            if(uri.empty()||uri.rfind("data:",0)==0)continue;
            std::string decoded;
            for(size_t i=0;i<uri.size();++i) {
                if(uri[i]=='%'&&i+2<uri.size()){decoded+=char(std::stoul(uri.substr(i+1,2),nullptr,16));i+=2;}
                else decoded+=uri[i];
            }
            files.push_back(path.parent_path()/std::filesystem::u8path(decoded));
        }
        return true;
    } catch(const std::exception& exception){error=exception.what();return false;}
}
bool ReadGeometry(const std::filesystem::path& path,float scale,int submesh,bool multiMesh,Part& part,std::string& error,
    const VansAssetMeta* modelMeta)
{
    VansVegetationWindData sourceWind;
    if(!ReadVegetationWindGlb(path,sourceWind,error)) return false;
    if(!sourceWind.Empty() && scale!=1.f) {error="Wind LOD sources must use metre units";return false;}
    part.windBones=sourceWind.bones;part.maximumDisplacement=sourceWind.maximumDisplacement;
    Vans::VansAssimpFileReader importer;
    const auto* scene=importer.ReadFile(path,aiProcess_Triangulate|aiProcess_FlipUVs|aiProcess_GenSmoothNormals|
        aiProcess_JoinIdenticalVertices|aiProcess_ImproveCacheLocality|aiProcess_SortByPType|aiProcess_ValidateDataStructure);
    if(!scene || !scene->mRootNode){error=importer.GetErrorString();return false;}
    if (modelMeta && sourceWind.Empty())
        for (unsigned i=0;i<scene->mNumMeshes;++i)
            if (scene->mMeshes[i]->HasBones())
            {
                if (!multiMesh)
                {
                    error="Skeletal LOD requires a multi-mesh source import.";
                    return false;
                }
                return ReadSkinnedGeometry(path,scale,submesh,*modelMeta,part,error);
            }
    if(scene->HasAnimations()){error="Model LOD currently requires a static model without animation.";return false;}
    int ordinal=0;bool valid=true;
    std::function<void(const aiNode*,aiMatrix4x4)> visit=[&](const aiNode* node,aiMatrix4x4 parent){
        const auto transform=parent*node->mTransformation;aiMatrix3x3 normalTransform(transform);normalTransform.Inverse().Transpose();
        for(unsigned m=0;m<node->mNumMeshes;++m){
            if(multiMesh && node->mName.length==0)continue;const auto* mesh=scene->mMeshes[node->mMeshes[m]];
            const int index=ordinal++;if(submesh>=0 && submesh!=index)continue;
            if(mesh->HasBones() && sourceWind.Empty()){valid=false;error="Skinned meshes require explicit wind data for vegetation LOD construction.";return;}
            VansVegetationWindData meshWind;
            if(!RemapVegetationWindMesh(sourceWind,*mesh,meshWind,error)){valid=false;return;}
            const uint32_t base=uint32_t(part.vertices.size());
            const auto firstIndex=uint32_t(part.indices.size());
            for(unsigned i=0;i<mesh->mNumVertices;++i){
                const auto p=(transform*mesh->mVertices[i])*scale;auto n=normalTransform*(mesh->HasNormals()?mesh->mNormals[i]:aiVector3D(0,1,0));n.NormalizeSafe();
                const auto uv=mesh->HasTextureCoords(0)?mesh->mTextureCoords[0][i]:aiVector3D(0,0,0);
                Vertex vertex{{p.x,p.y,p.z},{n.x,n.y,n.z},{uv.x,uv.y},{}};
                if(!meshWind.Empty()) vertex.wind=meshWind.vertices[i];
                part.vertices.push_back(vertex);
            }
            for(unsigned f=0;f<mesh->mNumFaces;++f){const auto& face=mesh->mFaces[f];if(face.mNumIndices!=3)continue;
                for(unsigned k=0;k<3;++k)part.indices.push_back(base+face.mIndices[k]);}
            if(part.indices.size()>firstIndex)part.meshes.push_back({base,mesh->mNumVertices,firstIndex,uint32_t(part.indices.size()-firstIndex)});
        }
        for(unsigned i=0;i<node->mNumChildren;++i)visit(node->mChildren[i],transform);
    };visit(scene->mRootNode,aiMatrix4x4());
    if(!valid)return false;
    if(!multiMesh)part.meshes={{0,uint32_t(part.vertices.size()),0,uint32_t(part.indices.size())}};
    if(part.indices.empty()){error="Selected model part has no triangles.";return false;}return true;
}
}
