#include "../../AssetCore/Storage/VansShaderAuthoringAssetStorage.h"
#include "../../AssetCore/VansBuiltInAssetCatalog.h"
#include "../../ProjectSystem/VansEnginePaths.h"
#include "VansPlantBillboardBuilder.h"
#include "../ModelLod/VansModelLodBuildData.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansDerivedArtifactLayout.h"
#include "../../AssetCore/Storage/VansAssetMetaStorage.h"
#include "../../AssetCore/Storage/VansMaterialAuthoringAssetStorage.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../MaterialCore/VansDefaultMaterialTexture.h"
#include "../../MaterialCore/VansTreeLeafMaterialParameters.h"
#include "../../Util/VansFileFingerprint.h"
#include "../../Util/VansJobSystem.h"
#include "../../RenderCore/GeometryCore/VansTriangleGeometryQuery.h"
#include <stb_image.h>
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <glm/gtc/color_space.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <unordered_map>

namespace Vans
{
namespace
{
using Json=nlohmann::ordered_json;
using namespace ModelLodBuild;
constexpr int AtlasSize=2048,TileSize=256,Samples=2,RasterSize=TileSize*Samples;
constexpr int Azimuths=8,Elevations=5,Views=Azimuths*Elevations+2,Columns=8;
constexpr int VisibilityAtlasSize=512,VisibilityTileSize=VisibilityAtlasSize/Columns;
struct Image
{
    int width=1,height=1;bool srgb=false;
    std::vector<unsigned char> pixels;
    glm::vec4 Sample(glm::vec2 uv) const
    {
        const glm::vec2 p=(uv-glm::floor(uv))*glm::vec2(width,height)-.5f;
        const glm::ivec2 base(glm::floor(p));const glm::vec2 f=glm::fract(p);
        const auto at=[&](int x,int y){
            x=(x%width+width)%width;y=(y%height+height)%height;
            const size_t i=(size_t(y)*width+x)*4;
            glm::vec4 c(pixels[i],pixels[i+1],pixels[i+2],pixels[i+3]);c/=255.f;
            if(srgb)c=glm::vec4(glm::convertSRGBToLinear(glm::vec3(c)),c.a);return c;
        };
        return glm::mix(glm::mix(at(base.x,base.y),at(base.x+1,base.y),f.x),
            glm::mix(at(base.x,base.y+1),at(base.x+1,base.y+1),f.x),f.y);
    }
};
struct Material
{
    std::array<Image,5> textures;glm::vec3 albedo{1};float roughness=1,metallic=0,ao=1;
    bool leaf=false;VansTreeLeafMaterialParameters scattering;
};
struct Surface
{
    glm::vec4 color{};glm::vec3 normal{};glm::vec4 material{};
    glm::vec3 position{};
    uint32_t occlusionSite=0;
};
struct OcclusionSample
{
    glm::vec3 position{},normal{};
    float ao=1;
    glm::vec3 positive{1},negative{1};
};

// 资产作者层拥有 Alpha 材质规则；几何层只接收三角形数据并提供只读 BVH。
class TreeOcclusionCapture
{
public:
    TreeOcclusionCapture(const std::vector<Part>& parts,const std::vector<Material>& materials,float radius)
        :m_Parts(parts),m_Materials(materials),m_Range(radius*2.1f),m_Bias(std::max(radius*0.00002f,0.0001f))
    {
        std::vector<VansGraphics::VansGeometryTriangle> triangles;
        for(uint32_t part=0;part<parts.size();++part)
        for(uint32_t face=0;face<parts[part].indices.size();face+=3)
        {
            const auto& p=parts[part];
            const glm::vec3 a=p.vertices[p.indices[face]].position;
            const glm::vec3 b=p.vertices[p.indices[face+1]].position;
            const glm::vec3 c=p.vertices[p.indices[face+2]].position;
            triangles.push_back({a,b,c,{},uint32_t(m_Faces.size()),materials[part].leaf});
            m_Faces.push_back({part,face});
        }
        std::string error;
        if(!m_Query.Build(std::move(triangles),error))throw std::runtime_error(error);
    }

    OcclusionSample Capture(glm::vec3 position,glm::vec3 normal) const
    {
        OcclusionSample result;result.position=position;result.normal=normal;
        float aoWeight=0,aoVisible=0;
        glm::vec3 positiveWeight(0),negativeWeight(0),positiveVisible(0),negativeVisible(0);
        // 固定球面求积：AO 使用余弦权重；六个正值宽瓣共享同一批真实 Alpha 射线。
        // 不是六条二值射线；每个方向瓣由球面 128 个样本共同估计。
        constexpr int RayCount=128;
        for(int ray=0;ray<RayCount;++ray)
        {
            const float y=1.f-2.f*(ray+.5f)/RayCount;
            const float r=std::sqrt(std::max(0.f,1.f-y*y)),phi=ray*2.39996323f;
            const glm::vec3 direction(r*std::cos(phi),y,r*std::sin(phi));
            const float visible=Visible(position,direction)?1.f:0.f;
            const float cosine=std::max(0.f,glm::dot(normal,direction));
            aoWeight+=cosine;aoVisible+=visible*cosine;
            auto positive=glm::max(direction,glm::vec3(0));positive*=positive;positive*=positive;
            auto negative=glm::max(-direction,glm::vec3(0));negative*=negative;negative*=negative;
            positiveWeight+=positive;negativeWeight+=negative;
            positiveVisible+=visible*positive;negativeVisible+=visible*negative;
        }
        result.ao=aoVisible/aoWeight;
        result.positive=positiveVisible/positiveWeight;result.negative=negativeVisible/negativeWeight;
        return result;
    }
private:
    bool Visible(glm::vec3 origin,glm::vec3 direction) const
    {
        VansGraphics::VansGeometryHit hit;
        float minimum=m_Bias;
        while(m_Query.Raycast(origin,direction,m_Range,hit,minimum))
        {
            const auto face=m_Faces.at(hit.owner);const auto& part=m_Parts[face.first];
            const auto& material=m_Materials[face.first];
            if(!material.leaf)return false;
            const auto& a=part.vertices[part.indices[face.second]];
            const auto& b=part.vertices[part.indices[face.second+1]];
            const auto& c=part.vertices[part.indices[face.second+2]];
            const glm::dvec3 ab=glm::dvec3(b.position)-glm::dvec3(a.position);
            const glm::dvec3 ac=glm::dvec3(c.position)-glm::dvec3(a.position);
            const glm::dvec3 ap=glm::dvec3(hit.position)-glm::dvec3(a.position);
            // 叉积形式避免细长三角形的两个近似相等点积相减，几何查询已排除退化面。
            const auto faceNormal=glm::cross(ab,ac);
            const double denominator=glm::dot(faceNormal,faceNormal);
            const float u=float(glm::dot(glm::cross(ap,ac),faceNormal)/denominator);
            const float v=float(glm::dot(glm::cross(ab,ap),faceNormal)/denominator);
            if(material.textures[0].Sample(a.uv*(1.f-u-v)+b.uv*u+c.uv*v).a>=material.scattering.alphaClip)return false;
            // 透明孔洞继续查询后面的所有部件，不能忽略整张叶片材质或整棵树。
            minimum=std::max(hit.distance+m_Bias,std::nextafter(hit.distance,std::numeric_limits<float>::infinity()));
            if(minimum>=m_Range)break;
        }
        return true;
    }
    const std::vector<Part>& m_Parts;
    const std::vector<Material>& m_Materials;
    float m_Range,m_Bias;
    std::vector<std::pair<uint32_t,uint32_t>> m_Faces;
    VansGraphics::VansTriangleGeometryQuery m_Query;
};
float Number(const VansSerializedValue& object,const char* name,float fallback)
{
    const auto* field=FindObjectField(object,name);return field?float(ReadSerializedNumber(*field,fallback)):fallback;
}
glm::vec3 ViewDirection(int view)
{
    if(view>=Azimuths*Elevations)return {0,view==Azimuths*Elevations?1.f:-1.f,0};
    const float azimuth=glm::radians(float(view%Azimuths)*360.f/Azimuths);
    const float elevation=glm::radians(-60.f+30.f*(view/Azimuths));
    return {std::sin(azimuth)*std::cos(elevation),std::sin(elevation),std::cos(azimuth)*std::cos(elevation)};
}
glm::mat3 ViewBasis(glm::vec3 direction)
{
    const glm::vec3 reference=std::abs(direction.y)>.99f?glm::vec3(0,0,1):glm::vec3(0,1,0);
    const auto right=glm::normalize(glm::cross(reference,direction));return {right,glm::cross(direction,right),direction};
}
float Edge(glm::vec2 a,glm::vec2 b,glm::vec2 p){return (b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x);}
std::string Png(const std::vector<unsigned char>& bytes,int size=AtlasSize)
{
    std::string result;
    const auto write=[](void* context,void* data,int size){static_cast<std::string*>(context)->append(static_cast<const char*>(data),size);};
    if(!stbi_write_png_to_func(write,&result,size,size,4,bytes.data(),size*4))throw std::runtime_error("Could not encode billboard atlas.");
    return result;
}
struct PreviewAO
{
    const std::vector<float>& vertices;
    std::vector<float>& pixels;
};
void Raster(const Part& geometry,const Material& material,const glm::mat3& basis,
    glm::vec3 anchor,float radius,std::vector<float>& depth,std::vector<Surface>& pixels,
    const PreviewAO* preview=nullptr)
{
    const float rasterScale=RasterSize/(2.f*radius);
    for(size_t triangle=0;triangle<geometry.indices.size();triangle+=3)
    {
        const Vertex& a=geometry.vertices[geometry.indices[triangle]],&b=geometry.vertices[geometry.indices[triangle+1]],&c=geometry.vertices[geometry.indices[triangle+2]];
        const glm::vec3 projected[]={glm::transpose(basis)*(a.position-anchor),glm::transpose(basis)*(b.position-anchor),glm::transpose(basis)*(c.position-anchor)};
        glm::vec2 screen[3];for(int i=0;i<3;++i)screen[i]=glm::vec2(projected[i].x,-projected[i].y)*rasterScale+float(RasterSize)*.5f;
        const float area=Edge(screen[0],screen[1],screen[2]);if(std::abs(area)<1.e-8f)continue;
        const auto low=glm::max(glm::ivec2(0),glm::ivec2(glm::floor(glm::min(screen[0],glm::min(screen[1],screen[2])))));
        const auto high=glm::min(glm::ivec2(RasterSize-1),glm::ivec2(glm::ceil(glm::max(screen[0],glm::max(screen[1],screen[2])))));
        const auto e1=b.position-a.position,e2=c.position-a.position;const auto t1=b.uv-a.uv,t2=c.uv-a.uv;
        const float determinant=t1.x*t2.y-t1.y*t2.x;
        const auto tangent=std::abs(determinant)>1.e-10f?(e1*t2.y-e2*t1.y)/determinant:glm::vec3(1,0,0);
        const auto bitangent=std::abs(determinant)>1.e-10f?(e2*t1.x-e1*t2.x)/determinant:glm::vec3(0,1,0);
        const bool back=glm::dot(glm::cross(e1,e2),basis[2])<0;
        for(int y=low.y;y<=high.y;++y)for(int x=low.x;x<=high.x;++x)
        {
            const glm::vec2 p(x+.5f,y+.5f);const glm::vec3 w(Edge(screen[1],screen[2],p)/area,Edge(screen[2],screen[0],p)/area,Edge(screen[0],screen[1],p)/area);
            if(glm::min(w.x,glm::min(w.y,w.z))<0)continue;
            const float z=projected[0].z*w.x+projected[1].z*w.y+projected[2].z*w.z;
            const size_t index=size_t(y)*RasterSize+x;if(z<=depth[index])continue;
            const auto uv=a.uv*w.x+b.uv*w.y+c.uv*w.z;const auto color=material.textures[0].Sample(uv);
            if(material.leaf&&color.a<material.scattering.alphaClip)continue;
            const auto rough=material.textures[3].Sample(uv),ao=material.textures[4].Sample(uv);
            const bool packed=rough.r<.02f&&ao.r<.02f&&std::max(rough.g,ao.g)>.02f;
            const auto baseNormal=glm::normalize(a.normal*w.x+b.normal*w.y+c.normal*w.z);
            auto t=tangent-baseNormal*glm::dot(tangent,baseNormal);
            if(glm::dot(t,t)<1.e-12f)t=glm::cross(std::abs(baseNormal.y)<.99f?glm::vec3(0,1,0):glm::vec3(0,0,1),baseNormal);
            t=glm::normalize(t);const auto bt=glm::cross(baseNormal,t)*(glm::dot(glm::cross(baseNormal,t),bitangent)<0?-1.f:1.f);
            auto n=glm::normalize(glm::mat3(t,bt,baseNormal)*(glm::vec3(material.textures[1].Sample(uv))*2.f-1.f));if(back)n=-n;
            pixels[index]={glm::vec4(material.albedo*glm::vec3(color),1),n,
                glm::vec4(material.roughness*(packed?1.f-rough.a:rough.r),material.leaf?0.f:material.metallic*material.textures[2].Sample(uv).r,
                    material.ao*(packed?ao.g:ao.r),material.leaf?std::clamp((ao.g>.001f?ao.g:1.f)*material.scattering.transmission,0.f,1.f):0.f),
                a.position*w.x+b.position*w.y+c.position*w.z};
            if(preview)
            {
                const auto* ids=geometry.indices.data()+triangle;
                const auto& ao=preview->vertices;
                preview->pixels[index]=ao[ids[0]]*w.x+ao[ids[1]]*w.y+ao[ids[2]]*w.z;
            }
            depth[index]=z;
        }
    }
}

// Both LODs see the same LOD0 occluders. No derived asset or mesh channel is published.
bool PreviewLevels(VansAssetDatabase& database,const VansPlantVariant& source,
    const std::vector<Part>& parts,const std::vector<Material>& materials,glm::vec3 anchor,float radius,
    const std::filesystem::path& output,float strength,std::string& error)
{
    if(source.lod.levels.empty()||source.lod.levels.front().parts.empty())
        throw std::runtime_error("Tree AO preview requires a published LOD1.");
    TreeOcclusionCapture occlusion(parts,materials,radius);
    VansJobSystem localJobs;auto* jobs=&VansJobSystem::Get();
    if(!jobs->IsRunning()){localJobs.Initialize(12);jobs=&localJobs;}
    Json report={{"variant",source.id},{"strength",strength},{"raysPerVertex",128},{"radius",radius},
        {"anchor",{anchor.x,anchor.y,anchor.z}},{"color","linear albedo * AO, encoded sRGB; ambient only"}};
    for(int lod=0;lod<2;++lod)
    {
        std::vector<Part> simplified;
        std::vector<size_t> materialIds;
        if(lod==0)for(size_t i=0;i<parts.size();++i)materialIds.push_back(i);
        else for(const auto& part:source.lod.levels.front().parts)
        {
            const auto model=database.Find(part.model);
            if(!model||part.sourcePart>=materials.size()||part.material!=source.parts[part.sourcePart].material)
                throw std::runtime_error("Invalid tree LOD1 part or material mapping.");
            VansAssetMeta meta;
            if(!VansAssetMetaStorage::Load(model->metaPath,meta,error))return false;
            const bool multi=meta.ReadBoolSetting("loadMultiMesh",false);
            if(!ReadGeometry(model->sourcePath,meta.ReadFloatSetting("scaleFactor",1),multi?part.submesh:-1,
                multi,simplified.emplace_back(),error))return false;
            materialIds.push_back(part.sourcePart);
        }
        const auto& meshes=lod?simplified:parts;
        const auto start=std::chrono::steady_clock::now();
        size_t count=0,missingNormals=0,degenerate=0;
        std::vector<std::vector<glm::vec3>> normals(meshes.size());
        std::vector<std::vector<float>> values(meshes.size());
        std::vector<VansJobSystem::Job> batch;
        for(size_t i=0;i<meshes.size();++i)
        {
            const size_t n=meshes[i].vertices.size();
            values[i].resize(n);count+=n;
            // A few imported vertices have no normal. Use the largest incident face
            // for preview sampling only. Isolated/degenerate vertices stay unoccluded.
            const auto& mesh=meshes[i];
            auto& directions=normals[i];
            directions.resize(n,glm::vec3(0));
            const auto length2=[](glm::vec3 v){return glm::dot(v,v);};
            for(size_t face=0;face<mesh.indices.size();face+=3)
            {
                const auto* ids=mesh.indices.data()+face;
                const auto a=mesh.vertices[ids[0]].position;
                const auto normal=glm::cross(mesh.vertices[ids[1]].position-a,mesh.vertices[ids[2]].position-a);
                for(int k=0;k<3;++k)
                    if(length2(normal)>length2(directions[ids[k]]))directions[ids[k]]=normal;
            }
            for(size_t j=0;j<n;++j)
            {
                const auto normal=mesh.vertices[j].normal;
                if(std::isfinite(length2(normal))&&length2(normal)>1.e-12f)directions[j]=normal;
                else
                {
                    ++missingNormals;
                    if(length2(directions[j])>0)directions[j]=glm::normalize(directions[j]);
                    else ++degenerate;
                }
            }
            for(size_t first=0;first<n;first+=128)batch.emplace_back([&,i,first,n] {
                for(size_t j=first;j<std::min(n,first+128);++j)
                {
                    const auto& v=meshes[i].vertices[j];
                    const auto normal=normals[i][j];
                    const float visibility=glm::dot(normal,normal)>0?occlusion.Capture(v.position,normal).ao:1.f;
                    if(!std::isfinite(visibility))throw std::runtime_error("Invalid vertex AO.");
                    values[i][j]=visibility;
                }
            });
        }
        auto group=jobs->QueueJobGroup(batch);group->Wait();
        if(group->HasErrors())throw std::runtime_error(group->GetError());
        const auto key="LOD"+std::to_string(lod);
        report[key]={{"vertices",count},{"sampleSeconds",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()}};
        report[key]["missingNormals"]=missingNormals;
        report[key]["degenerateVertices"]=degenerate;
        for(const int view:{16,20})
        {
            constexpr size_t size=RasterSize*RasterSize;
            std::vector<Surface> pixels(size);
            std::vector<float> depth(size,-std::numeric_limits<float>::max()),visibility(size,1.f);
            const auto basis=ViewBasis(ViewDirection(view));
            for(size_t i=0;i<meshes.size();++i)
            {
                const PreviewAO preview{values[i],visibility};
                Raster(meshes[i],materials[materialIds[i]],basis,anchor,radius,depth,pixels,&preview);
            }
            const std::string label=key+(view==16?"_front":"_back");
            constexpr const char* names[]={"material","geometry","combined","before","after"};
            std::array<std::vector<unsigned char>,5> images;
            for(auto& image:images)image.resize(size*4);
            size_t covered=0;
            for(size_t j=0;j<size;++j)
            {
                if(pixels[j].color.a==0)continue;
                ++covered;
                const float original=std::clamp(pixels[j].material.b,0.f,1.f);
                const float combined=std::min(original,1.f-strength*(1.f-visibility[j]));
                const glm::vec3 base(pixels[j].color);
                const glm::vec3 colors[]={glm::vec3(original),glm::vec3(visibility[j]),glm::vec3(combined),
                    glm::convertLinearToSRGB(base*original),glm::convertLinearToSRGB(base*combined)};
                for(size_t k=0;k<images.size();++k)
                {
                    for(int c=0;c<3;++c)images[k][j*4+c]=static_cast<unsigned char>(std::clamp(colors[k][c],0.f,1.f)*255.f+.5f);
                    images[k][j*4+3]=255;
                }
            }
            if(!covered)throw std::runtime_error("No visible tree samples.");
            report[key][view==16?"frontPixels":"backPixels"]=covered;
            for(size_t k=0;k<images.size();++k)
                if(!VansFileStorage::WriteAtomicBytes(output/(label+"_"+names[k]+".png"),Png(images[k],RasterSize),error))return false;
        }
    }
    return VansFileStorage::WriteAtomicBytes(output/"stats.json",report.dump(2),error);
}

bool CapturePlant(VansAssetDatabase& database,const VansPlantVariant& source,
    VansModelLodBuildMode mode,VansPlantBillboardAsset& result,std::string& error,
    const std::filesystem::path* preview=nullptr,float strength=0)
{
    error.clear();
    try
    {
        VansScopedIOContext io(preview?VansIODomain::SessionDiagnostics:VansIODomain::Authoring,
            preview?"Diagnostics.TreeVertexAO":"Authoring.BuildPlantBillboard",!preview);
        const auto hashFile=[&](const std::filesystem::path& path){VansFileFingerprint value;if(!ComputeFileFingerprint(path,value,&error))throw std::runtime_error(error);return value.contentHash;};
        Json fingerprint={{"compiler",VANS_PLANT_BILLBOARD_COMPILER_FINGERPRINT},{"centerRadius",source.lod.centerRadius}};
        std::vector<std::pair<std::filesystem::path,uint64_t>> inputs;
        const auto input=[&](const std::filesystem::path& path){const auto hash=hashFile(path);inputs.emplace_back(path,hash);fingerprint["inputs"].push_back({{"path",path.lexically_relative(database.AssetsRoot()).generic_string()},{"hash",hash}});};
        std::vector<Part> parts;std::vector<Material> materials;Json leafParameters;VansTreeLeafMaterialParameters leafSettings;
        for(const auto& part:source.parts)
        {
            const auto model=database.Find(part.mesh),record=database.Find(part.material);if(!model||!record)throw std::runtime_error("Billboard source model/material is unavailable.");
            input(model->sourcePath);input(model->metaPath);input(record->sourcePath);input(record->metaPath);
            fingerprint["parts"].push_back({{"model",part.mesh.ToString()},{"material",part.material.ToString()},{"submesh",part.submesh},{"kind",int(part.kind)}});
            std::vector<std::filesystem::path> externalBuffers;
            if(!GeometryExternalBuffers(model->sourcePath,externalBuffers,error))return false;
            for(const auto& file:externalBuffers)input(file);
            VansAssetMeta meta;if(!VansAssetMetaStorage::Load(model->metaPath,meta,error))return false;
            Part geometry;const bool multi=meta.ReadBoolSetting("loadMultiMesh",false);
            if(!ReadGeometry(model->sourcePath,meta.ReadFloatSetting("scaleFactor",1),multi?part.submesh:-1,multi,geometry,error))return false;parts.push_back(std::move(geometry));
            VansMaterialAuthoringAsset authored;if(!VansMaterialAuthoringAssetStorage::Load(record->sourcePath,authored,error))return false;
            std::filesystem::path definitionPath;
            if (const auto shader = database.Find(authored.ShaderGuid()))
                definitionPath = shader->sourcePath;
            else
            {
                std::string root;
                if (!VansEnginePaths::DiscoverEngineRoot(root,error)) return false;
                for (const auto& entry : VansBuiltInAssetCatalog::Entries())
                    if (entry.type == VansAssetType::Shader && entry.guid == authored.ShaderGuid().ToString())
                        definitionPath = std::filesystem::path(root) / entry.sourcePath;
            }
            if (definitionPath.empty()) throw std::runtime_error("Missing billboard Shader for " + authored.guid);
            input(definitionPath);
            input(definitionPath.u8string() + ".meta");
            VansShaderAuthoringAsset shader;
            VansMaterialValues values;
            if (!VansShaderAuthoringAssetStorage::Load(definitionPath, shader, error) ||
                !ResolveMaterialValues(shader, authored, values, error)) return false;
            if (shader.surface != "PBR" || !shader.fixedSurface)
                throw std::runtime_error("Billboard cannot encode surface of " + authored.guid);
            Material material;material.leaf=part.kind==VansPlantPartKind::Leaves;
            material.roughness=Number(values.parameters,"roughness",1);material.metallic=Number(values.parameters,"metallic",0);material.ao=Number(values.parameters,"ao",1);
            if(const auto* color=FindObjectField(values.parameters,"albedo");color&&color->arrayItems.size()==3)for(int i=0;i<3;++i)material.albedo[i]=float(ReadSerializedNumber(color->arrayItems[i],1));
            if (!ReadTreeLeafMaterialParameters(values.parameters, material.scattering, error)) return false;
            if(material.leaf){const auto value=EncodeSerializedValueJson<Json>(WriteTreeLeafMaterialParameters(material.scattering));
                if(!leafParameters.is_null()&&leafParameters!=value)throw std::runtime_error("A billboard requires one shared leaf scattering model across its leaf parts.");leafParameters=value;leafSettings=material.scattering;}
            constexpr const char* names[]={"BaseMap","NormalMap","MetalMap","RoughnessMap","AoMap"};
            constexpr const char* defaults[]={"defaultAlbedo","defaultNormal","defaultMetal","defaultRoughness","defaultAO"};
            for(int slot=0;slot<5;++slot)
            {
                auto& image=material.textures[slot];const auto pixel=DefaultMaterialTexturePixel(defaults[slot]);image.pixels.assign(pixel.begin(),pixel.end());
                const auto* binding=FindObjectField(values.textures,names[slot]);if(!binding)continue;
                const auto text=ReadSerializedStringField(*binding,"guid");VansAssetGuid guid;if(text.empty())continue;
                if(!VansAssetGuid::TryParse(text,guid))throw std::runtime_error("Invalid billboard texture reference.");
                const auto texture=database.Find(guid);if(!texture)throw std::runtime_error("Billboard source texture is unavailable.");input(texture->sourcePath);input(texture->metaPath);
                VansAssetMeta textureMeta;VansTextureAssetImportSettings settings;
                if(!VansAssetMetaStorage::Load(texture->metaPath,textureMeta,error)||!ReadTextureImportSettings(textureMeta,settings,error))return false;image.srgb=!settings.linear;
                std::string bytes;if(!VansFileStorage::ReadAllBytes(texture->sourcePath,bytes,error,(std::numeric_limits<int>::max)()))return false;
                int channels;auto* data=stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),int(bytes.size()),&image.width,&image.height,&channels,4);
                if(!data)throw std::runtime_error("Could not decode billboard source texture: "+texture->sourcePath.string());image.pixels.assign(data,data+size_t(image.width)*image.height*4);stbi_image_free(data);
            }
            materials.push_back(std::move(material));
        }
        if(parts.empty()||!std::isfinite(source.lod.centerRadius[3])||source.lod.centerRadius[3]<=0)throw std::runtime_error("Billboard capture requires published mesh LOD bounds.");
        const auto fingerprintBytes=fingerprint.dump();std::ostringstream key;key<<std::hex<<std::setw(16)<<std::setfill('0')<<ComputeMemoryFnv1a64(fingerprintBytes.data(),fingerprintBytes.size());
        VansPlantBillboardAsset built;built.buildKey=key.str();
        glm::vec3 low(std::numeric_limits<float>::max()),high(-std::numeric_limits<float>::max());
        for(const auto& part:parts)for(const auto& vertex:part.vertices){low=glm::min(low,vertex.position);high=glm::max(high,vertex.position);}
        const auto captureCenter=(low+high)*.5f;float captureRadius=0;
        for(const auto& part:parts)for(const auto& vertex:part.vertices)captureRadius=std::max(captureRadius,glm::length(vertex.position-captureCenter));
        captureRadius*=1.08f;
        if(preview)return PreviewLevels(database,source,parts,materials,captureCenter,captureRadius,*preview,strength,error);
        built.anchorRadius={captureCenter.x,captureCenter.y,captureCenter.z,captureRadius};
        const auto location=VansDerivedArtifactLayout::PlantBillboardAuthoringAssetSet(database.AssetsRoot(),built.buildKey);
        if(!location)throw std::runtime_error("Invalid billboard artifact location.");const auto& directory=location.path;
        const auto assetId=[&](const std::string& name){return VansAssetGuid::FromStableName("Forest.PlantBillboard",built.buildKey+"/"+name);};
        built.model=assetId("Billboard.glb");built.material=assetId("Billboard.mat");
        built.visibilityPositive=assetId("VisibilityPositive.png");built.visibilityNegative=assetId("VisibilityNegative.png");
        std::string manifestBytes;const auto manifestPath=directory/"build.json";
        bool cached=std::filesystem::is_regular_file(manifestPath)&&VansFileStorage::ReadAllBytes(manifestPath,manifestBytes,error);
        if(cached){const auto manifest=Json::parse(manifestBytes,nullptr,false);cached=manifest.is_object()&&manifest.value("fingerprint",Json{})==fingerprint&&manifest.contains("files");
            if(cached)for(const auto& file:manifest["files"]){const std::string name=file.at("name");if(std::filesystem::path(name).filename()!=std::filesystem::path(name)||!std::filesystem::is_regular_file(directory/name)||hashFile(directory/name)!=file.at("hash").get<uint64_t>()){cached=false;break;}}}
        error.clear();if(cached){result=std::move(built);return true;}
        const glm::vec3 anchor(built.anchorRadius[0],built.anchorRadius[1],built.anchorRadius[2]);const float radius=built.anchorRadius[3];
        std::array<std::vector<unsigned char>,3> atlases;for(auto& image:atlases)image.resize(size_t(AtlasSize)*AtlasSize*4);
        std::array<std::vector<unsigned char>,2> visibilityAtlases;
        for(auto& image:visibilityAtlases)image.resize(size_t(VisibilityAtlasSize)*VisibilityAtlasSize*4);
        std::array<std::vector<Surface>,Views> tiles;
        // 各视图并行捕获，随后跨视图共享量化表面采样点，避免对每个超采样像素重复射线。
        VansJobSystem localJobs;auto* jobs=&VansJobSystem::Get();
        if(!jobs->IsRunning()){localJobs.Initialize(8);jobs=&localJobs;}
        std::vector<VansJobSystem::Job> captureJobs;
        for(int worker=0;worker<4;++worker)captureJobs.push_back([&,worker] {
        for(int view=worker;view<Views;view+=4)
        {
            std::vector<Surface> supersamples(size_t(RasterSize)*RasterSize);std::vector<float> depth(supersamples.size(),-std::numeric_limits<float>::max());const auto basis=ViewBasis(ViewDirection(view));
            for(size_t i=0;i<parts.size();++i)Raster(parts[i],materials[i],basis,anchor,radius,depth,supersamples);
            auto& tile=tiles[view];tile.resize(size_t(TileSize)*TileSize);
            for(int y=0;y<TileSize;++y)for(int x=0;x<TileSize;++x){Surface sum;float coverage=0;glm::vec3 firstNormal(0,0,1);
                for(int sy=0;sy<Samples;++sy)for(int sx=0;sx<Samples;++sx){const auto& sample=supersamples[size_t(y*Samples+sy)*RasterSize+x*Samples+sx];if(sample.color.a==0)continue;if(coverage==0){sum.position=sample.position;firstNormal=sample.normal;}sum.color+=sample.color;sum.normal+=sample.normal;sum.material+=sample.material;++coverage;}
                if(coverage>0){sum.color/=coverage;sum.color.a=coverage/(Samples*Samples);sum.normal=glm::dot(sum.normal,sum.normal)>1.e-12f?glm::normalize(sum.normal):firstNormal;sum.material/=coverage;}tile[size_t(y)*TileSize+x]=sum;}
        }
        });
        auto group=jobs->QueueJobGroup(captureJobs);group->Wait();
        if(group->HasErrors())throw std::runtime_error(group->GetError());
        TreeOcclusionCapture occlusion(parts,materials,radius);
        std::unordered_map<uint32_t,uint32_t> siteIndices;
        std::vector<OcclusionSample> sites;
        for(auto& tile:tiles)for(auto& sample:tile)if(sample.color.a>0)
        {
            const auto cell=glm::clamp(glm::ivec3(glm::floor((sample.position-anchor+radius)*(128.f/(2.f*radius)))),glm::ivec3(0),glm::ivec3(127));
            const auto n=glm::abs(sample.normal);const int axis=n.x>n.y?(n.x>n.z?0:2):(n.y>n.z?1:2);
            const uint32_t normalBin=uint32_t(axis*2+(sample.normal[axis]<0?1:0));
            const uint32_t key=uint32_t(cell.x)|(uint32_t(cell.y)<<7)|(uint32_t(cell.z)<<14)|(normalBin<<21);
            const auto inserted=siteIndices.emplace(key,uint32_t(sites.size()));
            if(inserted.second)sites.push_back({sample.position,sample.normal});
            sample.occlusionSite=inserted.first->second;
        }
        std::vector<VansJobSystem::Job> occlusionJobs;
        for(size_t first=0;first<sites.size();first+=128)occlusionJobs.push_back([&,first]{
            for(size_t i=first;i<std::min(first+128,sites.size());++i)sites[i]=occlusion.Capture(sites[i].position,sites[i].normal);
        });
        group=jobs->QueueJobGroup(occlusionJobs);group->Wait();
        if(group->HasErrors())throw std::runtime_error(group->GetError());
        captureJobs.clear();
        for(int worker=0;worker<4;++worker)captureJobs.push_back([&,worker]{
        for(int view=worker;view<Views;view+=4)
        {
            auto& tile=tiles[view];
            for(auto& sample:tile)if(sample.color.a>0)
                sample.material.b=std::min(sample.material.b,sites[sample.occlusionSite].ao);
            // Dilate attributes, never opacity, within the tile to protect transparent mip edges.
            for(int pass=0;pass<8;++pass){auto next=tile;
                for(int y=0;y<TileSize;++y)for(int x=0;x<TileSize;++x){const auto i=size_t(y)*TileSize+x;if(glm::dot(tile[i].normal,tile[i].normal)>.1f)continue;
                    for(const auto d:std::array<glm::ivec2,4>{{{1,0},{-1,0},{0,1},{0,-1}}}){const int px=x+d.x,py=y+d.y;if(px<0||py<0||px>=TileSize||py>=TileSize)continue;
                        const auto& neighbour=tile[size_t(py)*TileSize+px];if(glm::dot(neighbour.normal,neighbour.normal)<.1f)continue;next[i]=neighbour;next[i].color.a=0;break;}}tile.swap(next);}
            for(int y=0;y<TileSize;++y)for(int x=0;x<TileSize;++x){const auto& sample=tile[size_t(y)*TileSize+x];const auto color=glm::convertLinearToSRGB(glm::vec3(sample.color));
                // Normal.A 保存未做阈值重标定的覆盖率；材质预乘该覆盖率后可正确生成箱式 mip。
                const glm::vec4 values[]={glm::vec4(color,sample.color.a),glm::vec4(sample.normal*.5f+.5f,sample.color.a),sample.material*sample.color.a};
                const size_t offset=(size_t((view/Columns)*TileSize+y)*AtlasSize+(view%Columns)*TileSize+x)*4;
                for(int map=0;map<3;++map)for(int channel=0;channel<4;++channel)atlases[map][offset+channel]=static_cast<unsigned char>(std::lround(std::clamp(values[map][channel],0.f,1.f)*255.f));}
            constexpr int Reduction=TileSize/VisibilityTileSize;
            for(int y=0;y<VisibilityTileSize;++y)for(int x=0;x<VisibilityTileSize;++x)
            {
                glm::vec3 positive(0),negative(0);float coverage=0;
                for(int sy=0;sy<Reduction;++sy)for(int sx=0;sx<Reduction;++sx)
                {
                    const auto& sample=tile[size_t(y*Reduction+sy)*TileSize+x*Reduction+sx];
                    if(sample.color.a<=0)continue;
                    const auto& value=sites[sample.occlusionSite];
                    positive+=value.positive*sample.color.a;negative+=value.negative*sample.color.a;coverage+=sample.color.a;
                }
                if(coverage>0){positive/=coverage;negative/=coverage;}else{positive=negative=glm::vec3(1);}
                const glm::vec4 values[]={glm::vec4(positive,coverage/(Reduction*Reduction)),glm::vec4(negative,coverage/(Reduction*Reduction))};
                const size_t offset=(size_t(view/Columns*VisibilityTileSize+y)*VisibilityAtlasSize+view%Columns*VisibilityTileSize+x)*4;
                for(int map=0;map<2;++map)for(int channel=0;channel<4;++channel)
                    visibilityAtlases[map][offset+channel]=static_cast<unsigned char>(std::lround(std::clamp(values[map][channel],0.f,1.f)*255.f));
            }
        }
        });
        group=jobs->QueueJobGroup(captureJobs);group->Wait();
        if(group->HasErrors())throw std::runtime_error(group->GetError());
        VansStagedFileTransaction transaction;Json files=Json::array();const bool publish=mode==VansModelLodBuildMode::Publish;
        const auto stage=[&](const std::string& name,const std::string& bytes){if(publish){VansStagedFile file;if(!VansFileStorage::StageWriteBytes(directory/name,bytes,file,error))throw std::runtime_error(error);transaction.Add(std::move(file));}files.push_back({{"name",name},{"hash",ComputeMemoryFnv1a64(bytes.data(),bytes.size())}});};
        const auto resource=[&](const std::string& name,const std::string& bytes,VansAssetType type,const Json& settings){stage(name,bytes);const auto guid=assetId(name);
            stage(name+".meta",Json{{"guid",guid.ToString()},{"importer",VansAssetDatabase::ImporterFor(type)},{"version",1},{"settings",settings},{"subAssets",Json::object()}}.dump(2));return guid;};
        std::array<VansAssetGuid,3> textures;const char* names[]={"BaseColorOpacity.png","NormalOS.png","MaterialPremultiplied.png"};
        for(int map=0;map<3;++map)textures[map]=resource(names[map],Png(atlases[map]),VansAssetType::Texture,
            Json{{"usage",map==0?"baseColorCutout":map==1?"normalCoverage":"packedMask"},
                {"needMip",true},{"useCompress",true},{"mipAtlasColumns",8},{"mipAtlasRows",8}});
        for(int map=0;map<2;++map)resource(map==0?"VisibilityPositive.png":"VisibilityNegative.png",Png(visibilityAtlases[map],VisibilityAtlasSize),VansAssetType::Texture,
            Json{{"usage","attributeCoverage"},{"needMip",true},{"useCompress",false},
                {"mipAtlasColumns",8},{"mipAtlasRows",8}});
        std::vector<Vertex> quad={{{-radius,-radius,0},{0,0,1},{0,1},{}},{{radius,-radius,0},{0,0,1},{1,1},{}},{{radius,radius,0},{0,0,1},{1,0},{}},{{-radius,radius,0},{0,0,1},{0,0},{}}};
        resource("Billboard.glb",EncodeGlb(quad,{0,1,2,0,2,3}),VansAssetType::Model,Json{{"loadMultiMesh",false},{"scaleFactor",1},{"generateTangents",true},{"buildRayTracingData",false},{"keepCpuMeshData",false}});
        VansMaterialAuthoringAsset generated;generated.guid=built.material.ToString();generated.SetShader(VansBuiltInAssetCatalog::LitShader);generated.parameters=CreatePbrMaterialAuthoringParameters(1,1,1,1,1,1);
        for (auto& [key,value] : WriteTreeLeafMaterialParameters(leafSettings).objectFields)
            SetSerializedObjectField(generated.parameters, key, std::move(value));
        generated.textures=DecodeSerializedValueJson(Json{
            {"BaseMap",{{"guid",textures[0].ToString()}}},{"NormalMap",{{"guid",textures[1].ToString()}}},
            {"MetalMap",{{"guid",textures[2].ToString()}}},{"RoughnessMap",{{"guid",textures[2].ToString()}}},
            {"AoMap",{{"guid",textures[2].ToString()}}}});
        resource("Billboard.mat",EncodeSerializedValueJson<Json>(WriteMaterialAuthoringAssetRoot(generated)).dump(2),VansAssetType::Material,Json::object());
        stage("build.json",Json{{"fingerprint",fingerprint},{"files",files},{"layout",built.layout},{"anchorRadius",built.anchorRadius},
            {"occlusion",{{"sites",sites.size()},{"raysPerSite",128},{"visibilityResolution",VisibilityAtlasSize},{"spatialResolution",128}}}}.dump(2));
        for(const auto& [path,hash]:inputs)if(hashFile(path)!=hash)throw std::runtime_error("Billboard source changed during capture; retry the build.");
        if(publish&&!transaction.Publish(error))return false;result=std::move(built);return true;
    }
    catch(const std::exception& exception){error=exception.what();return false;}
}
}
bool VansPlantBillboardBuilder::Build(VansAssetDatabase& database,const VansPlantVariant& source,
    VansModelLodBuildMode mode,VansPlantBillboardAsset& result,std::string& error)
{
    return CapturePlant(database,source,mode,result,error);
}
bool VansPlantBillboardBuilder::PreviewVertexAO(VansAssetDatabase& database,const VansPlantVariant& source,
    const std::filesystem::path& output,float strength,std::string& error)
{
    namespace fs=std::filesystem;
    if(!std::isfinite(strength)||strength<0||strength>1||!output.is_absolute()||fs::exists(output))
    {error="Expected a new absolute preview directory and strength in [0,1].";return false;}
    const auto project=database.AssetsRoot().parent_path();
    for(auto parent=fs::weakly_canonical(output).parent_path();!parent.empty();parent=parent.parent_path())
    {
        if(fs::exists(parent)&&fs::equivalent(parent,project))
        {error="Tree AO previews must be outside the project.";return false;}
        if(parent==parent.root_path())break;
    }
    VansPlantBillboardAsset unused;
    return CapturePlant(database,source,VansModelLodBuildMode::Inspect,unused,error,&output,strength);
}
}
