#include "VansVegetationWindReader.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <cmath>
#include <cstring>
#include <limits>
#include <algorithm>
#include <assimp/mesh.h>

namespace Vans
{
namespace
{
bool Fail(std::string& error, const char* message) { error=message;return false; }
template<class T> bool Finite(const T& values)
{ return std::all_of(values.begin(),values.end(),[](float v){return std::isfinite(v);}); }
std::uint32_t Word(const char* p) { std::uint32_t v;std::memcpy(&v,p,4);return v; }
}
bool ValidateVegetationWindData(const VansVegetationWindData& data,std::string& error)
{
    error.clear();
    if (data.Empty()) return data.vertices.empty() || Fail(error,"Wind vertices have no bone hierarchy");
    if (data.bones.size()>4096 || data.vertices.empty() || !std::isfinite(data.maximumDisplacement) || data.maximumDisplacement<0)
        return Fail(error,"Invalid vegetation wind counts or deformation bound");
    unsigned roots=0;
    for (size_t i=0;i<data.bones.size();++i)
    {
        const auto& b=data.bones[i];const auto parent=b.hierarchy[0];
        if (!Finite(b.restLocal)||!Finite(b.inverseBind)||!Finite(b.response)||!Finite(b.traits)||
            parent < -1 || parent>=std::int64_t(i) || b.hierarchy[1]<0 || b.hierarchy[1]>3 ||
            b.response[0]<0 || b.response[1]<=0 || b.response[2]<0 || b.response[2]>1.5708f)
            return Fail(error,"Invalid wind bone topology or response");
        if (parent==-1) { ++roots;if(b.response[2]!=0) return Fail(error,"Wind root must remain fixed"); }
    }
    if (roots!=1) return Fail(error,"Wind skeleton requires one rooted hierarchy");
    for (const auto& v:data.vertices)
    {
        if (!Finite(v.mask)||!Finite(v.pivotLength)||!Finite(v.growthFrequency)||!Finite(v.rippleTilt)||
            !Finite(v.motion)||!Finite(v.weights)||!Finite(v.anchorDistance)) return Fail(error,"Non-finite wind vertex");
        float sum=0;
        for(size_t j=0;j<4;++j) {
            if(v.joints[j]>=data.bones.size() || v.weights[j]<0 || v.weights[j]>1 || v.mask[j]<0 || v.mask[j]>1)
                return Fail(error,"Wind vertex bone index, weight or mask out of range");
            sum+=v.weights[j];
        }
        if(std::abs(sum-1.f)>1.e-4f || v.pivotLength[3]<0 || v.growthFrequency[3]<0 ||
            v.rippleTilt[3]<0 || v.motion[0]<0 || v.motion[1]<0 || v.motion[2]<0 || v.motion[2]>1)
            return Fail(error,"Wind vertex normalization or response is invalid");
    }
    return true;
}
bool ReadVegetationWindGlb(const std::filesystem::path& path,VansVegetationWindData& data,std::string& error)
{
    data={};error.clear();
    if(path.extension()!=".glb") return true;
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in) return Fail(error,"Cannot read GLB wind source");
    const auto length=in.tellg();
    if(length<28 || length>std::streamoff(2ull*1024*1024*1024)) return Fail(error,"GLB length is invalid");
    std::vector<char> bytes(static_cast<size_t>(length));in.seekg(0);in.read(bytes.data(),bytes.size());
    if(!in || Word(bytes.data())!=0x46546c67 || Word(bytes.data()+4)!=2 || Word(bytes.data()+8)!=bytes.size() ||
        Word(bytes.data()+16)!=0x4e4f534a) return Fail(error,"GLB header is invalid");
    try
    {
        const auto jsonLength=Word(bytes.data()+12);
        if(jsonLength>bytes.size()-28) return Fail(error,"GLB JSON range is invalid");
        const auto root=nlohmann::json::parse(bytes.data()+20,bytes.data()+20+jsonLength);
        if(!root.contains("extensions") || !root.at("extensions").contains("FOREST_vegetation_wind")) return true;
        const auto& wind=root.at("extensions").at("FOREST_vegetation_wind");
        if(wind.at("boneStride")!=sizeof(VansVegetationWindBone) || wind.at("vertexStride")!=sizeof(VansVegetationWindVertex))
            return Fail(error,"Unsupported vegetation wind stream layout");
        const size_t binaryHeader=20+jsonLength;
        if(Word(bytes.data()+binaryHeader+4)!=0x004e4942) return Fail(error,"Wind GLB has no BIN chunk");
        const size_t binarySize=Word(bytes.data()+binaryHeader), binaryBase=binaryHeader+8;
        if(binarySize>bytes.size()-binaryBase) return Fail(error,"GLB BIN range is invalid");
        const auto copy=[&](const char* key,size_t count,void* destination,size_t stride) {
            const auto& v=root.at("bufferViews").at(wind.at(key).get<size_t>());
            const auto offset=v.value("byteOffset",size_t(0)),size=v.at("byteLength").get<size_t>();
            if(v.at("buffer")!=0 || count>std::numeric_limits<size_t>::max()/stride || count*stride!=size ||
                offset>binarySize || size>binarySize-offset) return false;
            std::memcpy(destination,bytes.data()+binaryBase+offset,size);return true;
        };
        const auto bones=wind.at("boneCount").get<size_t>(),vertices=wind.at("vertexCount").get<size_t>();
        if(bones==0 || bones>4096 || vertices==0 || vertices>16000000) return Fail(error,"Wind stream exceeds import bounds");
        VansVegetationWindData result;result.bones.resize(bones);result.vertices.resize(vertices);
        result.maximumDisplacement=wind.at("maximumDisplacement").get<float>();
        if(!copy("boneBufferView",bones,result.bones.data(),sizeof(VansVegetationWindBone)) ||
            !copy("vertexBufferView",vertices,result.vertices.data(),sizeof(VansVegetationWindVertex)))
            return Fail(error,"Wind stream range or size mismatch");
        if(!ValidateVegetationWindData(result,error))return false;
        data=std::move(result);return true;
    }
    catch(const std::exception& e) { error=std::string("Malformed vegetation wind extension: ")+e.what();return false; }
}
bool SelectVegetationWindVertices(const VansVegetationWindData& source,const std::vector<std::uint32_t>& indices,
    VansVegetationWindData& mesh,std::string& error)
{
    if(source.Empty()) { mesh={};return true; }
    VansVegetationWindData result;result.bones=source.bones;result.maximumDisplacement=source.maximumDisplacement;
    result.vertices.reserve(indices.size());
    for(const auto index:indices) {
        if(index>=source.vertices.size())return Fail(error,"Model lost its wind vertex record identity");
        result.vertices.push_back(source.vertices[index]);
    }
    if(!ValidateVegetationWindData(result,error))return false;
    mesh=std::move(result);return true;
}
bool RemapVegetationWindMesh(const VansVegetationWindData& source,const aiMesh& imported,
    VansVegetationWindData& mesh,std::string& error)
{
    if(source.Empty()) {mesh={};return true;}
    if(!imported.HasTextureCoords(1)) return Fail(error,"Wind model requires TEXCOORD_1 record identities");
    std::vector<std::uint32_t> ids;ids.reserve(imported.mNumVertices);
    for(unsigned i=0;i<imported.mNumVertices;++i) {
        const float id=imported.mTextureCoords[1][i].x;
        if(!std::isfinite(id)||id<0||id>=float(source.vertices.size())||std::floor(id)!=id)
            return Fail(error,"Wind vertex record identity is invalid after import");
        ids.push_back(static_cast<std::uint32_t>(id));
    }
    return SelectVegetationWindVertices(source,ids,mesh,error);
}
}
