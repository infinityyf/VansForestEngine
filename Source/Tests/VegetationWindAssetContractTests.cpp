#include "../EngineCore/AssetCore/Importers/VansVegetationWindReader.h"
#include "../EngineCore/AssetCore/Importers/VansMeshCacheWriter.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/AuthoringCore/ModelLod/VansModelLodBuildData.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
#include <stdexcept>
#include <glm/gtc/type_ptr.hpp>

bool RunVegetationWindAssetContractTests(const std::string& directory)
{
    namespace fs=std::filesystem;
    try
    {
        const auto fixtureRoot = fs::temp_directory_path() / ("ForestWindCache_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!fs::create_directory(fixtureRoot))
            throw std::runtime_error("Could not create wind cache scratch directory");
        struct FixtureCleanup
        {
            fs::path root;
            ~FixtureCleanup() { std::error_code error; fs::remove_all(root, error); }
        } cleanup{ fixtureRoot };
        unsigned files=0;size_t totalVertices=0,totalBones=0;
        for(const auto& entry:fs::directory_iterator(directory))
        {
            if(entry.path().extension()!=".glb")continue;
            Vans::VansVegetationWindData source;std::string error;
            if(!Vans::ReadVegetationWindGlb(entry.path(),source,error)||source.Empty())throw std::runtime_error(error);
            for(size_t i=0;i<source.bones.size();++i)
            {
                const auto& bone=source.bones[i];
                const glm::mat4 bind=glm::inverse(glm::make_mat4(bone.inverseBind.data()));
                const auto parent=bone.hierarchy[0];
                const glm::mat4 expected=parent<0?bind:
                    glm::make_mat4(source.bones[parent].inverseBind.data())*bind;
                const glm::mat4 local=glm::make_mat4(bone.restLocal.data());
                for(int c=0;c<4;++c)for(int r=0;r<4;++r)
                    if(std::abs(local[c][r]-expected[c][r])>5.e-4f)throw std::runtime_error("Bone bind/local mismatch");
            }
            Assimp::Importer importer;
            const auto* imported=importer.ReadFile(entry.path().string(),aiProcess_Triangulate|aiProcess_FlipUVs|
                aiProcess_JoinIdenticalVertices|aiProcess_ImproveCacheLocality|aiProcess_CalcTangentSpace);
            if(!imported||!imported->mNumMeshes)throw std::runtime_error(importer.GetErrorString());
            if(imported->mNumAnimations)throw std::runtime_error("Unexpected exported animation");
            for(unsigned m=0;m<imported->mNumMeshes;++m) {
                Vans::VansVegetationWindData mapped;
                if(!Vans::RemapVegetationWindMesh(source,*imported->mMeshes[m],mapped,error)) throw std::runtime_error(error);
                if(mapped.vertices.size()!=imported->mMeshes[m]->mNumVertices)throw std::runtime_error("Vertex remap count mismatch");
            }
            const auto cache = fixtureRoot / (entry.path().stem().string() + ".vmesh");
            const auto status = Vans::BuildMeshCache(entry.path().string(), true, true, 1.f, {}, cache.string(), error);
            if (status != Vans::VansMeshCacheBuildStatus::Cooked)
                throw std::runtime_error("Wind cache cook: "+error);
            VkDevice device=VK_NULL_HANDLE;VkQueue queue=VK_NULL_HANDLE;
            VansGraphics::VansMesh cached(true,false);
            cached.LoadMultiMesh(device,queue,nullptr,entry.path().string(),true,false,true,1.f,{},cache.string(),true,false);
            if(cached.m_SubMeshes.size()!=imported->mNumMeshes)throw std::runtime_error("Cooked wind mesh count changed");
            for(unsigned m=0;m<cached.m_SubMeshes.size();++m) {
                const auto& wind=cached.m_SubMeshes[m]->GetVegetationWindData();
                Vans::VansVegetationWindData mapped;
                if(!Vans::RemapVegetationWindMesh(source,*imported->mMeshes[m],mapped,error)) throw std::runtime_error(error);
                // Multi-mesh loading preserves source vertex order for skin data.
                // Reimport with the same flags below before comparing exact records.
                if(wind.Empty() || wind.vertices.size()!=cached.m_SubMeshes[m]->GetMeshVertexCount() ||
                    wind.bones.size()!=source.bones.size() ||
                    std::memcmp(wind.bones.data(),source.bones.data(),wind.bones.size()*sizeof(wind.bones[0]))!=0)
                    throw std::runtime_error("Cooked wind hierarchy or stream missing");
                const auto& positions=cached.m_SubMeshes[m]->GetMeshRawPositionData();
                const auto& uv=cached.m_SubMeshes[m]->GetMeshRawTexCoordData();
                const auto& triangles=cached.m_SubMeshes[m]->GetMeshTriangleIndex();
                if(positions.size()!=wind.vertices.size()*8 || uv.size()!=wind.vertices.size()*2)
                    throw std::runtime_error("CPU mesh geometry/UV stream is incomplete");
                std::vector<Vans::ModelLodBuild::Vertex> vertices(wind.vertices.size());
                for(size_t v=0;v<vertices.size();++v) {
                    vertices[v]={{positions[v*8],positions[v*8+1],positions[v*8+2]},
                        {positions[v*8+4],positions[v*8+5],positions[v*8+6]},
                        {uv[v*2],uv[v*2+1]},wind.vertices[v]};
                }
                const std::vector<uint32_t> indices(triangles.begin(),triangles.end());
                const auto bytes=Vans::ModelLodBuild::EncodeGlb(vertices,indices,wind.bones,wind.maximumDisplacement);
                const auto roundtrip=cache.parent_path()/"Roundtrip.glb";
                {std::ofstream out(roundtrip,std::ios::binary);out.write(bytes.data(),bytes.size());}
                Vans::VansVegetationWindData lod;
                if(!Vans::ReadVegetationWindGlb(roundtrip,lod,error)||lod.vertices.size()!=wind.vertices.size()||
                    std::memcmp(lod.vertices.data(),wind.vertices.data(),wind.vertices.size()*sizeof(wind.vertices[0]))!=0)
                    throw std::runtime_error("Wind LOD encode lost vertex data: "+error);
            }
            std::cout<<"WIND_ASSET_PASS "<<entry.path().filename().string()<<" records="<<source.vertices.size()<<" bones="<<source.bones.size()<<"\n";
            totalVertices+=source.vertices.size();totalBones+=source.bones.size();++files;
        }
        if(!files)throw std::runtime_error("No wind GLB assets found");
        std::cout<<"WIND_ASSET_CONTRACT_PASS files="<<files<<" records="<<totalVertices<<" bones="<<totalBones<<"\n";
        return true;
    }
    catch(const std::exception& error) {std::cerr<<"WIND_ASSET_CONTRACT_FAIL: "<<error.what()<<"\n";return false;}
}
