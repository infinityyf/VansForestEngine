#include "VansModelLodBuilder.h"
#include "VansModelLodBuildData.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../AssetCore/Storage/VansAssetMetaStorage.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../Util/VansFileFingerprint.h"
#include <meshoptimizer.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <limits>
#include <cmath>

namespace Vans
{
namespace
{
using Json=nlohmann::ordered_json;
using namespace ModelLodBuild;
std::string Hash(const std::string& bytes)
{
    std::ostringstream stream;stream<<std::hex<<std::setw(16)<<std::setfill('0')<<ComputeMemoryFnv1a64(bytes.data(),bytes.size());return stream.str();
}
VansAssetGuid Guid(const std::string& text)
{
    VansAssetGuid id;if(!VansAssetGuid::TryParse(text,id))throw std::runtime_error("Invalid generated resource GUID.");return id;
}
Json Describe(const VansModelLodAsset& result)
{
    Json levels=Json::array();
    for(const auto& level:result.levels){Json parts=Json::array();for(const auto& p:level.parts)
        parts.push_back({{"model",p.model.ToString()},{"material",p.material.ToString()},{"submesh",p.submesh},{"sourcePart",p.sourcePart},{"triangles",p.triangleCount},{"error",p.error}});
        levels.push_back({{"parts",parts}});}
    return {{"buildKey",result.buildKey},{"centerRadius",result.centerRadius},{"sourceBounds",result.sourceBounds},{"rootRadiusXZ",result.rootRadiusXZ},{"levels",levels}};
}
VansModelLodAsset ReadResult(const Json& value)
{
    VansModelLodAsset r;r.buildKey=value.at("buildKey");r.centerRadius=value.at("centerRadius").get<std::array<float,4>>();
    r.sourceBounds=value.at("sourceBounds").get<std::array<float,6>>();r.rootRadiusXZ=value.at("rootRadiusXZ");
    for(const auto& l:value.at("levels")){VansModelLodLevel level;
        for(const auto& p:l.at("parts"))level.parts.push_back({Guid(p.at("model")),Guid(p.at("material")),p.at("submesh"),p.at("sourcePart"),p.at("triangles"),p.at("error")});
        r.levels.push_back(std::move(level));}return r;
}

}
bool VansModelLodBuilder::Build(VansAssetDatabase& database,
    const std::vector<VansModelLodSourcePart>& sources,const VansModelLodSettings& settings,
    VansModelLodBuildMode mode,VansModelLodGeometryPurpose purpose,VansModelLodAsset& result,std::string& error)
{
    error.clear();
    try {
        bool validRatios=settings.ratios.size()>=MinimumModelLodLevelCount&&settings.ratios.size()<=MaximumModelLodLevelCount;
        float previousRatio=1;
        for(float ratio:settings.ratios){
            if(!std::isfinite(ratio)||ratio<=0||ratio>=previousRatio){validRatios=false;break;}
            previousRatio=ratio;
        }
        if(sources.empty() || sources.size()>64 || !std::isfinite(settings.maximumError) || settings.maximumError<=0 || settings.maximumError>.25f || !validRatios) {error="Invalid model LOD ratios or error limit.";return false;}
        VansScopedIOContext io(VansIODomain::Authoring,"Authoring.BuildModelLod",true);
        const bool publish=mode==VansModelLodBuildMode::Publish;
        Json fingerprint={{"compiler",VANS_MODEL_LOD_COMPILER_FINGERPRINT},{"ratios",settings.ratios},{"maximumError",settings.maximumError},
            {"preserveVegetationWind",purpose==VansModelLodGeometryPurpose::VegetationWind}};
        const bool modelRenderer=purpose==VansModelLodGeometryPurpose::ModelRenderer;
        if (modelRenderer) fingerprint["modelRenderer"]=true;
        std::vector<Part> parts(sources.size());std::vector<std::filesystem::path> paths;std::vector<float> scales;std::vector<bool> multiMeshes;std::vector<int> selections;
        std::vector<VansAssetMeta> modelMetas;
        std::vector<std::pair<std::filesystem::path,uint64_t>> inputs;
        const auto fileHash=[&](const std::filesystem::path& path){VansFileFingerprint f;if(!ComputeFileFingerprint(path,f,&error))throw std::runtime_error(error);return f.contentHash;};
        for(size_t i=0;i<sources.size();++i){const auto& source=sources[i];
            const auto model=database.Find(source.model),material=database.Find(source.material);
            if(!model || model->type!=VansAssetType::Model || !material || material->type!=VansAssetType::Material || source.submesh< -1)
                throw std::runtime_error("Model LOD requires valid model and material references for every part.");
            VansAssetMeta meta;if(!VansAssetMetaStorage::Load(model->metaPath,meta,error))return false;
            const float scale=meta.ReadFloatSetting("scaleFactor",1.f);
            if(!std::isfinite(scale)||scale<=0)throw std::runtime_error("Invalid model scale.");
            paths.push_back(model->sourcePath);scales.push_back(scale);
            const bool multi=meta.ReadBoolSetting("loadMultiMesh",false);
            modelMetas.push_back(std::move(meta));
            if(!multi && source.submesh>0)throw std::runtime_error("Single-mesh import only has submesh 0.");
            multiMeshes.push_back(multi);selections.push_back(multi?source.submesh:-1);
            Json sourceHash={{"model",source.model.ToString()},{"source",fileHash(model->sourcePath)},{"meta",fileHash(model->metaPath)},
                {"material",source.material.ToString()},{"submesh",source.submesh},{"alphaTest",source.alphaTest}};
            inputs.emplace_back(model->sourcePath,sourceHash["source"].get<uint64_t>());
            inputs.emplace_back(model->metaPath,sourceHash["meta"].get<uint64_t>());
            std::vector<std::filesystem::path> externalBuffers;
            if(!GeometryExternalBuffers(model->sourcePath,externalBuffers,error))return false;
            for(const auto& file:externalBuffers) {
                const auto hash=fileHash(file);inputs.emplace_back(file,hash);
                sourceHash["buffers"].push_back({{"uri",file.lexically_relative(model->sourcePath.parent_path()).generic_string()},{"hash",hash}});
            }
            fingerprint["parts"].push_back(std::move(sourceHash));
        }
        const std::string key=Hash(fingerprint.dump());
        const auto location=VansDerivedArtifactLayout::ModelLodAuthoringAssetSet(database.AssetsRoot(),key);
        if(!location||location.artifactClass!=VansDerivedArtifactClass::AuthoringAssetSet)
            throw std::runtime_error("Invalid model LOD artifact location.");
        const auto& directory=location.path;
        const auto manifestPath=directory/"build.json";
        std::string bytes;Json manifest;bool cached=false;
        if(std::filesystem::is_regular_file(manifestPath)&&VansFileStorage::ReadAllBytes(manifestPath,bytes,error)){
            manifest=Json::parse(bytes,nullptr,false);
            cached=manifest.is_object()&&manifest.value("fingerprint",Json{})==fingerprint&&manifest.contains("files")&&manifest.contains("result");
            if(cached)for(const auto& file:manifest["files"]){const std::string name=file.at("name");
                if(std::filesystem::path(name).filename()!=std::filesystem::path(name)||!std::filesystem::is_regular_file(directory/name)||fileHash(directory/name)!=file.at("hash").get<uint64_t>()){cached=false;break;}}
        }
        error.clear();VansModelLodAsset built;
        if(cached)built=ReadResult(manifest.at("result"));
        else {
            glm::vec3 lo(std::numeric_limits<float>::max()),hi(-std::numeric_limits<float>::max());
            float maximumDisplacement=0;
            for(size_t i=0;i<parts.size();++i){if(!ReadGeometry(paths[i],scales[i],selections[i],multiMeshes[i],parts[i],error,
                modelRenderer?&modelMetas[i]:nullptr))return false;
                maximumDisplacement=std::max(maximumDisplacement,parts[i].maximumDisplacement);
                if(purpose==VansModelLodGeometryPurpose::Static){parts[i].windBones.clear();parts[i].maximumDisplacement=0;}
                for(const auto& v:parts[i].vertices){lo=glm::min(lo,v.position);hi=glm::max(hi,v.position);}}
            const glm::vec3 center=(lo+hi)*.5f;float radius=0;
            for(const auto& part:parts)for(const auto& v:part.vertices)radius=std::max(radius,glm::length(v.position-center));
            radius=(radius+maximumDisplacement)*1.04f;built.buildKey=key;built.centerRadius={center.x,center.y,center.z,radius};
            built.sourceBounds={lo.x,lo.y,lo.z,hi.x,hi.y,hi.z};
            for(const auto& part:parts)for(const auto& vertex:part.vertices)
                built.rootRadiusXZ=std::max(built.rootRadiusXZ,glm::length(glm::vec2(vertex.position.x,vertex.position.z)));
            VansStagedFileTransaction transaction;Json files=Json::array();
            const auto stage=[&](const std::string& name,const std::string& data){
                if(publish){VansStagedFile file;if(!VansFileStorage::StageWriteBytes(directory/name,data,file,error))throw std::runtime_error(error);
                    transaction.Add(std::move(file));}
                files.push_back({{"name",name},{"hash",ComputeMemoryFnv1a64(data.data(),data.size())}});
            };
            const auto resource=[&](const std::string& name,const std::string& data,VansAssetType type,Json importSettings){
                const auto id=VansAssetGuid::FromStableName("Forest.ModelLOD",key+"/"+name);stage(name,data);
                Json meta={{"guid",id.ToString()},{"importer",VansAssetDatabase::ImporterFor(type)},{"version",1},{"settings",importSettings},{"subAssets",Json::object()}};
                stage(name+".meta",meta.dump(2));return id;
            };
            const Json modelSettings={{"loadMultiMesh",true},{"scaleFactor",1},{"generateTangents",true},{"buildRayTracingData",false},{"keepCpuMeshData",false}};
            for(size_t level=0;level<settings.ratios.size();++level){VansModelLodLevel lod;
                for(size_t i=0;i<parts.size();++i) {
                    const auto& part=parts[i];std::vector<Vertex> vertices;std::vector<uint32_t> indices;
                    std::vector<SubmeshRange> meshes;float errorValue=0;
                    for(const auto& sourceMesh:part.meshes) {
                        const auto* sourceVertices=part.vertices.data()+sourceMesh.firstVertex;
                        size_t sourceVertexCount=sourceMesh.vertexCount;
                        std::vector<uint32_t> localIndices(sourceMesh.indexCount),simplified(sourceMesh.indexCount);
                        for(size_t j=0;j<localIndices.size();++j)localIndices[j]=part.indices[sourceMesh.firstIndex+j]-sourceMesh.firstVertex;
                        std::vector<Vertex> welded;
                        if (part.skin.boneCount)
                        {
                            static_assert(sizeof(Vertex)==12*sizeof(float)+sizeof(VansVegetationWindVertex)+sizeof(VansGraphics::VertexBoneData));
                            std::vector<uint32_t> remap(sourceVertexCount);
                            const auto count=meshopt_generateVertexRemap(remap.data(),localIndices.data(),localIndices.size(),
                                sourceVertices,sourceVertexCount,sizeof(Vertex));
                            welded.resize(count);
                            meshopt_remapVertexBuffer(welded.data(),sourceVertices,sourceVertexCount,sizeof(Vertex),remap.data());
                            meshopt_remapIndexBuffer(localIndices.data(),localIndices.data(),localIndices.size(),remap.data());
                            sourceVertices=welded.data();
                            sourceVertexCount=welded.size();
                        }
                        const float weights[]={.25f,.25f,.25f,.1f,.1f};std::vector<unsigned char> locks;
                        if(!part.windBones.empty()) {
                            locks.resize(sourceMesh.vertexCount);
                            for(size_t v=0;v<locks.size();++v)locks[v]=sourceVertices[v].wind.motion[2]>0.f&&sourceVertices[v].wind.mask[2]<=1.e-6f?1u:0u;
                        }
                        float meshError=0;
                        // 断开叶卡的整组裁剪可能跨过最小非空几何约束；收紧误差后重新求解，
                        // 不发布空子网格，也不把原网格作为运行时兼容表示。
                        size_t count=0;
                        for(unsigned attempt=0;attempt<=12 && count<3;++attempt) {
                            const float errorLimit=attempt==12?0.f:std::ldexp(settings.maximumError,-int(attempt));
                            count=meshopt_simplifyWithAttributes(simplified.data(),localIndices.data(),localIndices.size(),
                                &sourceVertices[0].position.x,sourceVertexCount,sizeof(Vertex),&sourceVertices[0].normal.x,sizeof(Vertex),
                                weights,5,locks.empty()?nullptr:locks.data(),std::max(size_t(3),size_t(localIndices.size()*settings.ratios[level])/3*3),
                                errorLimit,part.skin.boneCount?meshopt_SimplifyRegularize:meshopt_SimplifyPrune,&meshError);
                        }
                        if(count<3)throw std::runtime_error("Simplification removed an entire source submesh.");
                        simplified.resize(count);meshopt_optimizeVertexCache(simplified.data(),simplified.data(),count,sourceVertexCount);
                        std::vector<Vertex> compact(sourceVertexCount);
                        const auto used=meshopt_optimizeVertexFetch(compact.data(),simplified.data(),count,sourceVertices,sourceVertexCount,sizeof(Vertex));
                        const uint32_t vertexBase=uint32_t(vertices.size()),indexBase=uint32_t(indices.size());
                        vertices.insert(vertices.end(),compact.begin(),compact.begin()+used);
                        for(auto index:simplified)indices.push_back(vertexBase+index);
                        meshes.push_back({vertexBase,uint32_t(used),indexBase,uint32_t(count),sourceMesh.sourceSection});errorValue=std::max(errorValue,meshError);
                    }
                    Json partSettings=modelSettings;
                    if (part.skin.boneCount) partSettings["generateTangents"]=part.skin.tangents;
                    const auto id=resource("lod"+std::to_string(level+1)+"_part"+std::to_string(i)+".glb",
                        EncodeGlb(vertices,indices,part.windBones,part.maximumDisplacement,meshes,part.skin),VansAssetType::Model,partSettings);
                    lod.parts.push_back({id,sources[i].material,meshes.size()>1?-1:0,uint32_t(i),uint32_t(indices.size()/3),errorValue});
                }built.levels.push_back(std::move(lod));
            }
            manifest={{"fingerprint",fingerprint},{"files",files},{"result",Describe(built)}};stage("build.json",manifest.dump(2));
            for(const auto& input:inputs)if(fileHash(input.first)!=input.second)
                throw std::runtime_error("Model source changed during LOD construction; retry the build.");
            if(publish&&!transaction.Publish(error))return false;
        }
        // 先完整发布不可变产物，再注册引用；调用者最后更新自己的作者文档。
        if(publish)for(const auto& file:manifest.at("files")){
            const auto path=directory/file.at("name").get<std::string>();if(path.extension()==".meta")continue;
            if(!database.RegisterOrRefresh(path,VansAssetOperationPolicy::Cooking(),error))return false;}
        result=std::move(built);return true;
    }catch(const std::exception& exception){error=exception.what();return false;}
}
}
