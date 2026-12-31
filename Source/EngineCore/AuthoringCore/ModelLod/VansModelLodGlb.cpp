#include "VansModelLodBuildData.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Vans::ModelLodBuild
{
std::string EncodeGlb(const std::vector<Vertex>& vertices,const std::vector<uint32_t>& indices,
    const std::vector<VansVegetationWindBone>& windBones,float maximumDisplacement,
    const std::vector<SubmeshRange>& sourceMeshes,SkinLayout skin)
{
    using Json=nlohmann::json;
    struct GeometryVertex {glm::vec3 position,normal;glm::vec2 uv;};
    std::vector<GeometryVertex> encoded;encoded.reserve(vertices.size());
    for(const auto& vertex:vertices)
        encoded.push_back({vertex.position,vertex.normal,skin.boneCount?glm::vec2(vertex.uv.x,1.f-vertex.uv.y):vertex.uv});
    const auto meshes=sourceMeshes.empty()?std::vector<SubmeshRange>{{0,uint32_t(vertices.size()),0,uint32_t(indices.size())}}:sourceMeshes;
    auto localIndices=indices;
    for(const auto& mesh:meshes) {
        if(!mesh.vertexCount||!mesh.indexCount||size_t(mesh.firstVertex)+mesh.vertexCount>vertices.size()||
            size_t(mesh.firstIndex)+mesh.indexCount>indices.size())throw std::runtime_error("Invalid generated submesh range.");
        for(uint32_t i=mesh.firstIndex;i<mesh.firstIndex+mesh.indexCount;++i) {
            if(indices[i]<mesh.firstVertex||indices[i]>=mesh.firstVertex+mesh.vertexCount)throw std::runtime_error("Generated submesh has a foreign vertex.");
            localIndices[i]-=mesh.firstVertex;
        }
    }
    std::string bin(reinterpret_cast<const char*>(encoded.data()),encoded.size()*sizeof(GeometryVertex));
    const auto indexOffset=bin.size();bin.append(reinterpret_cast<const char*>(localIndices.data()),localIndices.size()*sizeof(uint32_t));
    Json root={{"asset",{{"version","2.0"},{"generator","Forest Editor Model LOD"}}},{"scene",0},
        {"scenes",Json::array({{{"nodes",{0}}}})},{"nodes",Json::array({{{"name","ModelLOD"},{"mesh",0}}})},
        {"meshes",Json::array({{{"primitives",Json::array()}}})},
        {"bufferViews",Json::array({{{"buffer",0},{"byteLength",indexOffset},{"byteStride",sizeof(GeometryVertex)},{"target",34962}},
            {{"buffer",0},{"byteOffset",indexOffset},{"byteLength",indices.size()*sizeof(uint32_t)},{"target",34963}}})}};
    Json accessors=Json::array();
    const auto appendView=[&](const void* data,size_t bytes) {
        const auto view=root["bufferViews"].size();root["bufferViews"].push_back({{"buffer",0},{"byteOffset",bin.size()},{"byteLength",bytes}});
        bin.append(static_cast<const char*>(data),bytes);return view;
    };
    size_t vertexIdsView=0,tangentView=0;
    if(!windBones.empty()) {
        const auto boneView=appendView(windBones.data(),windBones.size()*sizeof(VansVegetationWindBone));
        std::vector<VansVegetationWindVertex> wind;std::vector<glm::vec2> ids;
        wind.reserve(vertices.size());ids.reserve(vertices.size());
        for(const auto& vertex:vertices){ids.emplace_back(float(wind.size()),0);wind.push_back(vertex.wind);}
        const auto vertexView=appendView(wind.data(),wind.size()*sizeof(VansVegetationWindVertex));
        vertexIdsView=appendView(ids.data(),ids.size()*sizeof(glm::vec2));
        root["extensionsUsed"]={"FOREST_vegetation_wind"};
        root["extensions"]["FOREST_vegetation_wind"]={{"boneBufferView",boneView},{"boneCount",windBones.size()},
            {"boneStride",sizeof(VansVegetationWindBone)},{"vertexBufferView",vertexView},{"vertexCount",wind.size()},
            {"vertexStride",sizeof(VansVegetationWindVertex)},{"maximumDisplacement",maximumDisplacement}};
    }
    if (skin.boneCount)
    {
        if (!windBones.empty() || vertices.size()>16000000)
            throw std::runtime_error("Invalid skeletal LOD vertex stream.");
        std::vector<VansGraphics::VertexBoneData> weights;
        std::vector<glm::vec2> ids;
        std::vector<glm::vec4> tangents;
        weights.reserve(vertices.size());ids.reserve(vertices.size());
        if (skin.tangents) tangents.reserve(vertices.size());
        for (const auto& vertex:vertices)
        {
            ids.emplace_back(float(weights.size()),0);
            weights.push_back(vertex.skin);
            if (skin.tangents) tangents.emplace_back(glm::vec3(vertex.tangent),-vertex.tangent.w);
        }
        std::vector<VansGraphics::VansSkinInfluenceRow> rows;
        if (!VansGraphics::VansSkinInfluenceRow::Pack(weights,rows))
            throw std::runtime_error("Invalid skeletal LOD influences.");
        const auto weightView=appendView(rows.data(),rows.size()*sizeof(rows.front()));
        vertexIdsView=appendView(ids.data(),ids.size()*sizeof(ids.front()));
        if (skin.tangents) tangentView=appendView(tangents.data(),tangents.size()*sizeof(tangents.front()));
        Json sections=Json::array();
        for (const auto& mesh:meshes)
            sections.push_back({{"firstVertex",mesh.firstVertex},{"sourceSection",mesh.sourceSection}});
        root["extensionsUsed"]={"FOREST_skeletal_lod"};
        root["extensions"]["FOREST_skeletal_lod"]={{"paletteSignature",skin.paletteSignature},
            {"boneCount",skin.boneCount},{"vertexBufferView",weightView},{"vertexCount",weights.size()},
            {"vertexStride",sizeof(rows.front())},{"sections",std::move(sections)}};
    }
    for(const auto& mesh:meshes) {
        const auto first=accessors.size();
        for(const auto& field:std::vector<std::pair<size_t,std::string>>{{offsetof(GeometryVertex,position),"VEC3"},
            {offsetof(GeometryVertex,normal),"VEC3"},{offsetof(GeometryVertex,uv),"VEC2"}})
            accessors.push_back({{"bufferView",0},{"byteOffset",size_t(mesh.firstVertex)*sizeof(GeometryVertex)+field.first},
                {"componentType",5126},{"count",mesh.vertexCount},{"type",field.second}});
        glm::vec3 low(std::numeric_limits<float>::max()),high(-std::numeric_limits<float>::max());
        for(uint32_t i=mesh.firstVertex;i<mesh.firstVertex+mesh.vertexCount;++i){low=glm::min(low,vertices[i].position);high=glm::max(high,vertices[i].position);}
        accessors[first]["min"]={low.x,low.y,low.z};accessors[first]["max"]={high.x,high.y,high.z};
        const auto indexAccessor=accessors.size();
        accessors.push_back({{"bufferView",1},{"byteOffset",size_t(mesh.firstIndex)*sizeof(uint32_t)},
            {"componentType",5125},{"count",mesh.indexCount},{"type","SCALAR"}});
        Json primitive={{"attributes",{{"POSITION",first},{"NORMAL",first+1},{"TEXCOORD_0",first+2}}},{"indices",indexAccessor}};
        if(!windBones.empty() || skin.boneCount) {
            primitive["attributes"]["TEXCOORD_1"]=accessors.size();
            accessors.push_back({{"bufferView",vertexIdsView},{"byteOffset",size_t(mesh.firstVertex)*sizeof(glm::vec2)},
                {"componentType",5126},{"count",mesh.vertexCount},{"type","VEC2"}});
        }
        if (skin.tangents)
        {
            primitive["attributes"]["TANGENT"]=accessors.size();
            accessors.push_back({{"bufferView",tangentView},{"byteOffset",size_t(mesh.firstVertex)*sizeof(glm::vec4)},
                {"componentType",5126},{"count",mesh.vertexCount},{"type","VEC4"}});
        }
        root["meshes"][0]["primitives"].push_back(std::move(primitive));
    }
    root["accessors"]=std::move(accessors);root["buffers"]=Json::array({{{"byteLength",bin.size()}}});
    auto json=root.dump();while(json.size()%4)json+=' ';while(bin.size()%4)bin+='\0';
    std::string output;const auto word=[&](uint32_t value){output.append(reinterpret_cast<const char*>(&value),sizeof(value));};
    word(0x46546c67);word(2);word(uint32_t(12+8+json.size()+8+bin.size()));word(uint32_t(json.size()));word(0x4e4f534a);output+=json;
    word(uint32_t(bin.size()));word(0x004e4942);output+=bin;return output;
}
}
