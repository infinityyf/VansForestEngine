#include "../AssetCore/VansShaderAuthoringAsset.h"
#include "../AssetCore/VansShaderUsage.h"
#include "VansPcgSplineField.h"
#include "VansPcgRoadJunction.h"
#include "Serialization/VansPcgSplineAssetCodec.h"
#include "../TerrainCore/VansTerrainHeightEncoding.h"
#include "../Util/VansFileFingerprint.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace Vans
{
glm::vec3 VansPcgSplineFieldSnapshot::SampleWaterBlend(glm::vec2 world) const
{
    if(resolution==0 || worldSize<=0 || !std::isfinite(world.x) || !std::isfinite(world.y))return glm::vec3(0);
    const glm::vec2 pixel=(world/worldSize+.5f)*float(resolution);
    if(glm::any(glm::lessThan(pixel,glm::vec2(0))) || glm::any(glm::greaterThanEqual(pixel,glm::vec2(resolution))))return glm::vec3(0);
    const auto index=glm::uvec2(glm::floor(pixel/float(VANS_SPLINE_TILE_SIZE)));
    const auto* tile=FindTile(index.x,index.y);if(!tile || !tile->hasRiver)return glm::vec3(0);
    const auto at=pixel-glm::vec2(index)*float(VANS_SPLINE_TILE_SIZE)+float(VANS_SPLINE_TILE_BORDER)-.5f;
    const auto origin=glm::ivec2(glm::floor(at));const auto f=glm::fract(at);
    float v[4];
    for(int z=0;z<2;++z)for(int x=0;x<2;++x)
    {
        const auto p=glm::clamp(origin+glm::ivec2(x,z),glm::ivec2(0),glm::ivec2(VANS_SPLINE_TILE_EXTENT-1));
        v[z*2+x]=tile->waterBlend[std::size_t(p.y)*VANS_SPLINE_TILE_EXTENT+p.x];
    }
    const float w=std::clamp(glm::mix(glm::mix(v[0],v[1],f.x),glm::mix(v[2],v[3],f.x),f.y),0.f,1.f);
    const auto gradient=glm::vec2(glm::mix(v[1]-v[0],v[3]-v[2],f.y),glm::mix(v[2]-v[0],v[3]-v[1],f.x))*(float(resolution)/worldSize);
    return {w*w*(3-2*w),gradient*(6*w*(1-w))};
}

bool VansPcgSplineFieldSnapshot::SampleRiver(glm::vec2 world,float& height,glm::vec2& velocity,glm::vec4& properties) const
{
    height=0;velocity=glm::vec2(0);properties=glm::vec4(0);
    if(resolution==0 || worldSize<=0)return false;
    const glm::vec2 pixel=(world/worldSize+.5f)*float(resolution);
    if(glm::any(glm::lessThan(pixel,glm::vec2(0))) || glm::any(glm::greaterThanEqual(pixel,glm::vec2(resolution))))return false;
    const auto tileIndex=glm::uvec2(glm::floor(pixel/float(VANS_SPLINE_TILE_SIZE)));
    const auto* tile=FindTile(tileIndex.x,tileIndex.y);if(!tile || !tile->hasRiver)return false;
    const auto at=pixel-glm::vec2(tileIndex)*float(VANS_SPLINE_TILE_SIZE)+float(VANS_SPLINE_TILE_BORDER)-.5f;
    const auto origin=glm::ivec2(glm::floor(at));const auto f=glm::fract(at);float sum=0,waterBlend=0;
    for(int z=0;z<2;++z)for(int x=0;x<2;++x)
    {
        const auto p=glm::clamp(origin+glm::ivec2(x,z),glm::ivec2(0),glm::ivec2(VANS_SPLINE_TILE_EXTENT-1));
        const auto i=std::size_t(p.y)*VANS_SPLINE_TILE_EXTENT+p.x;
        const float b=(x?f.x:1-f.x)*(z?f.y:1-f.y),w=b*tile->coverage[i].y;
        height+=w*tile->heights[i].y;velocity+=w*tile->velocities[i];sum+=w;
        properties+=b*tile->riverProperties[i];
        waterBlend+=b*tile->waterBlend[i];
    }
    if(sum<=0)return false;
    height/=sum;velocity/=sum;
    // 波包搬运和 GPU 流动法线使用同一水面衰减；不能仅淡出图像而保留满速河流。
    waterBlend=std::clamp(waterBlend,0.f,1.f);
    velocity*=waterBlend*waterBlend*(3-2*waterBlend);
    return true;
}
namespace
{
struct Curve
{
    const VansPcgSpline* source = nullptr;
    VansPcgEvaluatedSpline evaluated;
    std::uint64_t hash = 0;
    std::uint64_t terrainShapeHash = 0;
    std::uint64_t surfaceHash = 0;
    std::vector<VansPcgRoadCut> cuts;
    std::vector<const VansPcgRoadJunction*> junctionSurfaces;
};
struct JunctionField
{
    const VansPcgRoadJunction* shape;
    std::uint64_t hash;
    bool excludeVegetation;
};
struct Candidate
{
    std::size_t curve = 0;
    std::vector<std::size_t> segments;
    std::vector<JunctionField> junctions;
};
struct Contribution
{
    bool valid = false;
    VansPcgSplineSample sample;
    float lateral = 0;
    float edgeDistance = 0;
    float endDistance = 0;
};
glm::vec2 XZ(glm::vec3 v) { return {v.x,v.z}; }
Contribution EvaluateAt(const Curve& curve, const Candidate& candidate, glm::vec2 world)
{
    Contribution result;
    float best = std::numeric_limits<float>::max();
    std::size_t nearest=0;float nearestT=0,nearestRaw=0,nearestLength2=0;
    for (const auto segment : candidate.segments)
    {
        const auto& a=curve.evaluated.samples[segment];const auto& b=curve.evaluated.samples[segment+1];
        const float dx=b.position.x-a.position.x,dz=b.position.z-a.position.z;
        const float length2=dx*dx+dz*dz;
        if (length2<1e-10f) continue;
        const float raw=((world.x-a.position.x)*dx+(world.y-a.position.z)*dz)/length2;
        const float t=std::clamp(raw,0.f,1.f);
        const float ox=world.x-a.position.x-t*dx,oz=world.y-a.position.z-t*dz;
        const float distance2=ox*ox+oz*oz;
        if (distance2>=best) continue;
        best=distance2;result.valid=true;nearest=segment;nearestT=t;nearestRaw=raw;nearestLength2=length2;
    }
    if (result.valid)
    {
        const auto segment=nearest;const float t=nearestT,raw=nearestRaw,length2=nearestLength2;
        const auto& a=curve.evaluated.samples[segment];const auto& b=curve.evaluated.samples[segment+1];
        const auto offset=world-glm::mix(XZ(a.position),XZ(b.position),t);
        auto& p=result.sample;
        p.position=glm::mix(a.position,b.position,t);
        p.tangent=glm::normalize(glm::mix(a.tangent,b.tangent,t));
        p.right=glm::normalize(glm::cross(p.tangent,glm::vec3(0,1,0)));
        p.distance=glm::mix(a.distance,b.distance,t);
        p.leftWidth=glm::mix(a.leftWidth,b.leftWidth,t);p.rightWidth=glm::mix(a.rightWidth,b.rightWidth,t);
        p.speed=glm::mix(a.speed,b.speed,t);p.depth=glm::mix(a.depth,b.depth,t);
        p.bankSteepness=glm::mix(a.bankSteepness,b.bankSteepness,t);
        p.bankAngleDegrees=glm::mix(a.bankAngleDegrees,b.bankAngleDegrees,t);
        result.lateral=glm::dot(offset,XZ(p.right));
        result.edgeDistance=(result.lateral<0?p.leftWidth:p.rightWidth)-std::abs(result.lateral);
        result.endDistance=0;
        if (segment==0 && raw<0) result.endDistance=-raw*std::sqrt(length2);
        if (segment+2==curve.evaluated.samples.size() && raw>1) result.endDistance=(raw-1)*std::sqrt(length2);

    }
    return result;
}

float DeformationWeight(const Curve& curve, const Contribution& c)
{
    if (!c.valid) return 0;
    if (curve.source->kind==VansPcgSplineKind::River && !curve.source->carveRiverbed) return 0;
    const float outside=std::max(-c.edgeDistance,c.endDistance);
    if (outside<=0) return 1;
    return curve.source->shoulder>0?1-VansPcgSplineEvaluator::SmoothWeight(outside/curve.source->shoulder):0;
}

float RiverWetnessWeight(const Curve& curve, const Contribution& c)
{
    if (!c.valid || curve.source->kind!=VansPcgSplineKind::River) return 0;
    const float outside=std::max(-c.edgeDistance,c.endDistance);
    return curve.source->wetnessStrength*
        (1-VansPcgSplineEvaluator::SmoothWeight(outside/curve.source->wetBankWidthMeters));
}

float DeformHeight(float base, const Curve& curve, const Contribution& c)
{
    const float weight=DeformationWeight(curve,c);
    if (weight<=0) return base;
    float target=c.sample.position.y;
    if (curve.source->kind==VansPcgSplineKind::Road)
        target+=std::tan(glm::radians(c.sample.bankAngleDegrees))*c.lateral;
    else
    {
        const float half=c.lateral<0?c.sample.leftWidth:c.sample.rightWidth;
        const float ramp=std::max(half*(1-c.sample.bankSteepness),.005f);
        const float edge=VansPcgSplineEvaluator::SmoothWeight((std::abs(c.lateral)-(half-ramp))/ramp);
        float terminal=1;
        const float cap=std::max(curve.source->shoulder,.05f);
        if (!curve.source->continuation || curve.source->envelopeOffset<=0)
            terminal*=VansPcgSplineEvaluator::SmoothWeight(c.sample.distance/cap);
        if (!curve.source->continuation || curve.source->envelopeOffset+curve.evaluated.length>=curve.source->envelopeLength-.001f)
            terminal*=VansPcgSplineEvaluator::SmoothWeight((curve.evaluated.length-c.sample.distance)/cap);
        // 岸沿和开放端保持作者样条高度，实际水面下移；水线在坡面内部相交，
        // 不再在水平收坡处形成共面带。中心深度始终相对于下移后的实际水面。
        target-=(curve.source->waterSurfaceDrop+c.sample.depth)*(1-edge)*terminal;
        // 河流只挖低，路基则可以抬高或压低；始终从基础地形重放。
        target=std::min(target,base);
    }
    return glm::mix(base,target,weight);
}

void AppendJunctionSurface(VansPcgSplineSurface& mesh,const VansPcgRoadJunction& patch,
    const std::vector<Curve>& curves,float centerOffset)
{
    // Each entry chart meets the existing strip at its exact UVs. Only the
    // outside contour reaches U=0/1, including the rounded corner edges.
    const auto center=patch.center+glm::vec3(0,centerOffset,0);
    const auto count=patch.boundary.size();
    std::vector<glm::vec3> rim=patch.boundary,normals(count,glm::vec3(0));
    for (std::size_t i=0;i<patch.entrances.size();++i)
    {
        const auto& a=patch.entrances[i];const auto& b=patch.entrances[(i+1)%patch.entrances.size()];
        const auto end=b.firstVertex?b.firstVertex:count;
        for (auto j=a.firstVertex;j<end;++j)
            rim[j].y+=glm::mix(curves[a.road].source->surfaceOffset,curves[b.road].source->surfaceOffset,patch.boundaryWeights[j]);
    }
    glm::vec3 centerNormal(0);
    for (std::size_t i=0;i<count;++i)
    {
        const auto j=(i+1)%count;
        const auto n=glm::cross(rim[j]-center,rim[i]-center);
        normals[i]+=n;normals[j]+=n;centerNormal+=n;
    }
    centerNormal=glm::normalize(centerNormal);
    for (auto& n:normals) n=glm::normalize(n);
    for (std::size_t i=0;i<patch.entrances.size();++i)
    {
        const auto& a=patch.entrances[i];const auto& b=patch.entrances[(i+1)%patch.entrances.size()];
        const auto end=b.firstVertex?b.firstVertex:count;
        for (auto j=a.firstVertex;j<end;++j)
        {
            const auto k=(j+1)%count;
            const bool portal=j==a.firstVertex;
            const float nextWeight=j+1==end?1.f:patch.boundaryWeights[k];
            const bool nextArm=!portal && patch.boundaryWeights[j]+nextWeight>1;
            const auto& entry=nextArm?b:a;
            const auto& road=*curves[entry.road].source;
            const auto& station=curves[entry.road].evaluated.samples[entry.row];
            const auto along=[&](glm::vec3 p) {
                return (road.coordinateOffset+road.coordinateSign*(station.distance+
                    glm::dot(p-station.position,station.tangent)))/road.textureRepeat;
            };
            const bool positive=(entry.forward==(road.coordinateSign>0));
            const float ccwU=positive?1.f:0.f,cwU=1-ccwU;
            const float u0=(portal || nextArm)?cwU:ccwU;
            const float u1=nextArm?cwU:ccwU;
            const float v0=portal?along(station.position):along(patch.boundary[j]);
            float v1=portal?v0:along(patch.boundary[k]);
            if (!portal && std::abs(v1-v0)<.0001f)
                v1=v0+glm::distance(rim[j],rim[k])/road.textureRepeat;
            const auto add=[&](glm::vec3 position,glm::vec3 normal,float u,float v) {
                VansPcgSplineSurfaceVertex vertex;
                vertex.position=position;vertex.normal=normal;vertex.uv={u,v};
                const auto right=station.right*road.coordinateSign;
                vertex.tangent=glm::vec4(glm::normalize(right-normal*glm::dot(right,normal)),1);
                mesh.vertices.push_back(vertex);
            };
            const auto base=static_cast<std::uint32_t>(mesh.vertices.size());
            const float centerU=station.leftWidth/(station.leftWidth+station.rightWidth);
            add(center,centerNormal,.5f+road.coordinateSign*(centerU-.5f),along(patch.center));
            add(rim[k],normals[k],u1,v1);
            add(rim[j],normals[j],u0,v0);
            mesh.indices.insert(mesh.indices.end(),{base,base+1,base+2});
        }
    }
}

std::shared_ptr<VansPcgSplineSurface> BuildSurface(const Curve& curve,const std::vector<Curve>& curves)
{
    auto mesh=std::make_shared<VansPcgSplineSurface>();
    const auto& spline=*curve.source;
    mesh->splineId=spline.id;mesh->material=spline.material;mesh->roadDecalMaterial=spline.roadDecalMaterial;
    mesh->mode=spline.kind==VansPcgSplineKind::Decal?VansPcgSplineSurfaceMode::MaterialDecal:
        spline.roadRenderMode==VansPcgRoadRenderMode::ProjectedDecal?VansPcgSplineSurfaceMode::RoadDecal:
        VansPcgSplineSurfaceMode::RoadMesh;
    mesh->decalSortPriority=spline.decalSortPriority;
    mesh->projectedDepth=spline.projectedDepth;mesh->fingerprint=curve.surfaceHash;
    for (const auto& p:curve.evaluated.samples)
    {
        auto right=p.right; right.y=std::tan(glm::radians(p.bankAngleDegrees));
        const auto normal=glm::normalize(glm::cross(right,p.tangent));
        for (const float d:{-p.leftWidth,p.rightWidth})
        {
            VansPcgSplineSurfaceVertex vertex;
            vertex.position=p.position+right*d+glm::vec3(0,spline.surfaceOffset,0);
            vertex.normal=normal;
            // U 横跨整幅路面，V 沿道路里程重复，标线沿样条而不是横穿道路。
            // 切线必须随 U 方向转到横断面；双轴符号保留反转点序后的纹理朝向。
            vertex.tangent=glm::vec4(glm::normalize(right)*spline.coordinateSign,1);
            const float across=(d+p.leftWidth)/(p.leftWidth+p.rightWidth);
            vertex.uv={.5f+spline.coordinateSign*(across-.5f),
                (spline.coordinateOffset+spline.coordinateSign*p.distance)/spline.textureRepeat};
            mesh->vertices.push_back(vertex);
        }
    }
    for (std::uint32_t i=0;i+3<mesh->vertices.size();i+=2)
    {
        const auto row=i/2;
        if (std::any_of(curve.cuts.begin(),curve.cuts.end(),[row](const auto& cut){
            return row>=cut.first && row<cut.last;
        })) continue;
        mesh->indices.insert(mesh->indices.end(),{i,i+1,i+2,i+1,i+3,i+2});
    }
    for (const auto* patch:curve.junctionSurfaces)
        AppendJunctionSurface(*mesh,*patch,curves,spline.surfaceOffset);
    return mesh;
}
}

const VansPcgSplineFieldTile* VansPcgSplineFieldSnapshot::FindTile(std::uint32_t x, std::uint32_t z) const
{
    const auto found=tiles.find(TileKey(x,z)); return found==tiles.end()?nullptr:found->second.get();
}

float VansPcgSplineFieldSnapshot::SampleVegetationExclusion(float x,float z) const
{
    if (!hasVegetationExclusion || !std::isfinite(x) || !std::isfinite(z) ||
        x < -worldSize*.5f || z < -worldSize*.5f || x >= worldSize*.5f || z >= worldSize*.5f) return 0;
    const float gx=(x+worldSize*.5f)/texelSize-.5f,gz=(z+worldSize*.5f)/texelSize-.5f;
    const int ix=static_cast<int>(std::floor(gx)),iz=static_cast<int>(std::floor(gz));
    const float fx=gx-ix,fz=gz-iz;
    float value=0;
    for (int dz=0;dz<2;++dz) for (int dx=0;dx<2;++dx)
    {
        const int px=ix+dx,pz=iz+dz;
        if (px<0 || pz<0 || px>=int(resolution) || pz>=int(resolution)) continue;
        const auto* tile=FindTile(px/VANS_SPLINE_TILE_SIZE,pz/VANS_SPLINE_TILE_SIZE);
        if (!tile) continue;
        const auto pixel=std::size_t(pz%VANS_SPLINE_TILE_SIZE+VANS_SPLINE_TILE_BORDER)*VANS_SPLINE_TILE_EXTENT+px%VANS_SPLINE_TILE_SIZE+VANS_SPLINE_TILE_BORDER;
        value+=(dx?fx:1-fx)*(dz?fz:1-fz)*tile->vegetationExclusion[pixel];
    }
    return std::clamp(value,0.f,1.f);
}

std::shared_ptr<const VansPcgSplineFieldSnapshot> VansPcgSplineFieldBuilder::Build(
    const VansPcgSplineAsset& asset, std::shared_ptr<const VansTerrainAsset> terrain,
    std::shared_ptr<const VansPcgSplineFieldSnapshot> previous, std::string& error)
{
    error.clear();
    const auto errors=ValidatePcgSplineAsset(asset,true);
    if (!errors.empty()) {error=errors.front();return {};}
    if (!terrain || !terrain->HasPixelData()) {error="Spline terrain pixels are unavailable.";return {};}
    const float size=terrain->settings.terrainSize;
    if (!(size>0) || !(terrain->settings.maxHeight>0)) {error="Terrain height mapping is invalid.";return {};}
    const double resolution=std::ceil(double(size)/asset.fieldTexelSize);
    if (resolution>16384 || resolution<2) {error="Spline field resolution must be between 2 and 16384.";return {};}
    auto output=std::make_shared<VansPcgSplineFieldSnapshot>();
    output->terrainGuid=asset.terrain;output->sourceFingerprint=VansPcgSplineAssetCodec::ContentHash(asset);
    output->terrainFingerprint=HashTerrainAssetContent(*terrain);output->worldSize=size;
    output->resolution=static_cast<std::uint32_t>(resolution);output->texelSize=size/output->resolution;
    if (previous && previous->terrainGuid==asset.terrain && previous->sourceFingerprint==output->sourceFingerprint &&
        previous->terrainFingerprint==output->terrainFingerprint) return previous;
    if (previous && (previous->resolution!=output->resolution || previous->worldSize!=size || previous->terrainGuid!=asset.terrain)) previous.reset();

    output->hasVegetationExclusion=std::any_of(asset.splines.begin(),asset.splines.end(),[](const auto& s){return s.kind!=VansPcgSplineKind::Decal && s.enabled && s.points.size()>=2 && s.excludeVegetation;});
    std::vector<Curve> curves;
    for (const auto& spline:asset.splines) if (spline.enabled && spline.points.size()>=2)
    {
        if (spline.kind==VansPcgSplineKind::River &&
            spline.shoulder<MinimumPcgRiverTransitionWidth(output->texelSize))
        {error=spline.name+": bank transition must span at least four field texels to bury the water mask edge.";return {};}
        Curve curve;curve.source=&spline;
        if (!VansPcgSplineEvaluator::Evaluate(spline,asset.sampleSpacing,asset.curveTolerance,curve.evaluated,error))
        {error=spline.name+": "+error;return {};}
        auto identity=asset;identity.splines={spline};
        identity.terrainHeightOverrides.clear();
        auto& shape=identity.splines.front();
        // 道路显示方式和投影深度只影响渲染代理，不应使地形/植被控制纹理失效。
        shape.roadRenderMode=VansPcgRoadRenderMode::Mesh;shape.projectedDepth=2.0f;shape.roadDecalMaterial={};shape.decalSortPriority=0;
        curve.hash=VansPcgSplineAssetCodec::ContentHash(identity);
        shape.roadRenderMode=spline.roadRenderMode;shape.projectedDepth=spline.projectedDepth;
        shape.roadDecalMaterial=spline.roadDecalMaterial;shape.decalSortPriority=spline.decalSortPriority;
        shape.excludeVegetation=false;shape.vegetationFade=2;shape.name.clear();shape.locked=false;
        curve.surfaceHash=VansPcgSplineAssetCodec::ContentHash(identity);
        shape.excludeVegetation=false;shape.vegetationFade=2;
        shape.name.clear();shape.locked=false;shape.material={};shape.surfaceOffset=0;shape.textureRepeat=1;
        shape.roadRenderMode=VansPcgRoadRenderMode::Mesh;shape.projectedDepth=2.0f;shape.roadDecalMaterial={};shape.decalSortPriority=0;
        shape.flowSign=1;shape.fadeInDistance=shape.fadeOutDistance=0;shape.coordinateOffset=0;shape.coordinateSign=1;
        shape.continuation=false;shape.envelopeOffset=shape.envelopeLength=0;shape.normalFlowEnabled=false;
        shape.wetBankWidthMeters=3;shape.wetnessStrength=0;
        shape.waterBlendWidthMeters=2;shape.waterBlendStartMeters=shape.waterBlendEndMeters=0;
        for (auto& point:shape.points) point.speed=0;
        curve.terrainShapeHash=VansPcgSplineAssetCodec::ContentHash(identity);
        curves.push_back(std::move(curve));
    }
    std::sort(curves.begin(),curves.end(),[](const auto& a,const auto& b) {
        return a.source->priority!=b.source->priority?a.source->priority<b.source->priority:a.source->id<b.source->id;
    });

    const auto tileCount=(output->resolution+VANS_SPLINE_TILE_SIZE-1)/VANS_SPLINE_TILE_SIZE;
    const float tileMeters=output->texelSize*VANS_SPLINE_TILE_SIZE;
    std::map<std::uint64_t,std::vector<Candidate>> index;
    std::vector<const VansPcgEvaluatedSpline*> fusionRoads(curves.size(),nullptr);
    std::vector<std::uint64_t> sourceSurfaceHashes;
    for (std::size_t i=0;i<curves.size();++i)
    {
        sourceSurfaceHashes.push_back(curves[i].surfaceHash);
        if (curves[i].source->kind==VansPcgSplineKind::Road && curves[i].source->junctionFusionEnabled)
            fusionRoads[i]=&curves[i].evaluated;
    }
    const auto junctions=BuildPcgRoadJunctions(fusionRoads,asset.curveTolerance,&output->warnings);
    std::vector<std::vector<JunctionField>> roadFields(curves.size());
    for (const auto& patch:junctions)
    {
        auto shapeHash=ComputeMemoryFnv1a64(&patch.center,sizeof(patch.center));
        shapeHash=ContinueMemoryFnv1a64(shapeHash,patch.boundary.data(),patch.boundary.size()*sizeof(glm::vec3));
        auto presentation=patch.cuts.front().road;
        std::size_t terrainOwner=presentation;
        bool exclude=false;
        for (const auto cut:patch.cuts)
        {
            auto& curve=curves[cut.road];
            curve.cuts.push_back(cut);
            curve.surfaceHash=ContinueUint64LittleEndianFnv1a64(curve.surfaceHash,cut.first);
            curve.surfaceHash=ContinueUint64LittleEndianFnv1a64(curve.surfaceHash,cut.last);
            terrainOwner=std::max(terrainOwner,cut.road);
            exclude|=curve.source->excludeVegetation;
            const auto& owner=*curves[presentation].source;
            if (std::tie(curve.source->decalSortPriority,curve.source->id)>std::tie(owner.decalSortPriority,owner.id))
                presentation=cut.road;
        }
        curves[presentation].junctionSurfaces.push_back(&patch);
        curves[presentation].surfaceHash=ContinueUint64LittleEndianFnv1a64(curves[presentation].surfaceHash,shapeHash);
        for (const auto& entry:patch.entrances)
        {
            auto& hash=curves[presentation].surfaceHash;
            hash=ContinueUint64LittleEndianFnv1a64(hash,sourceSurfaceHashes[entry.road]);
            hash=ContinueUint64LittleEndianFnv1a64(hash,entry.row);
        }
        roadFields[terrainOwner].push_back({&patch,shapeHash,exclude});
    }
    for (std::size_t ci=0;ci<curves.size();++ci)
    {
        const auto& curve=curves[ci];
        if (curve.source->kind==VansPcgSplineKind::Decal)
        {
            const auto found=previous?previous->surfaces.find(curve.source->id):output->surfaces.end();
            output->surfaces.emplace(curve.source->id,
                previous && found!=previous->surfaces.end() && found->second->fingerprint==curve.surfaceHash?
                    found->second:BuildSurface(curve,curves));
            continue;
        }
        std::map<std::uint64_t,std::vector<std::size_t>> segments;
        for (std::size_t si=0;si+1<curve.evaluated.samples.size();++si)
        {
            const auto& a=curve.evaluated.samples[si];const auto& b=curve.evaluated.samples[si+1];
            const float influence=std::max({curve.source->shoulder,
                curve.source->excludeVegetation?curve.source->vegetationFade:0.f,
                curve.source->kind==VansPcgSplineKind::River?curve.source->wetBankWidthMeters:0.f});
            const float radius=std::max({a.leftWidth,a.rightWidth,b.leftWidth,b.rightWidth})+
                influence+2*output->texelSize;
            const auto minimum=glm::min(XZ(a.position),XZ(b.position))-radius;
            const auto maximum=glm::max(XZ(a.position),XZ(b.position))+radius;
            if (maximum.x < -size*.5f || maximum.y < -size*.5f || minimum.x >= size*.5f || minimum.y >= size*.5f) continue;
            const auto minTile=glm::clamp(glm::ivec2(glm::floor((minimum+size*.5f)/tileMeters)),glm::ivec2(0),glm::ivec2(tileCount-1));
            const auto maxTile=glm::clamp(glm::ivec2(glm::floor((maximum+size*.5f)/tileMeters)),glm::ivec2(0),glm::ivec2(tileCount-1));
            for (int z=minTile.y;z<=maxTile.y;++z) for (int x=minTile.x;x<=maxTile.x;++x)
                segments[VansPcgSplineFieldSnapshot::TileKey(x,z)].push_back(si);
        }
        std::map<std::uint64_t,std::vector<JunctionField>> junctionTiles;
        for (const auto field:roadFields[ci])
        {
            const auto tile=[&](glm::vec2 p) {
                return glm::clamp(glm::ivec2(glm::floor((p+size*.5f)/tileMeters)),glm::ivec2(0),glm::ivec2(tileCount-1));
            };
            const auto lo=tile(field.shape->minimum-2*output->texelSize),hi=tile(field.shape->maximum+2*output->texelSize);
            for (int z=lo.y;z<=hi.y;++z) for (int x=lo.x;x<=hi.x;++x)
            {
                const auto key=VansPcgSplineFieldSnapshot::TileKey(x,z);
                segments.try_emplace(key);
                junctionTiles[key].push_back(field);
            }
        }
        for (auto& [key,list]:segments)
        {
            Candidate candidate{ci,std::move(list),{}};
            const auto it=junctionTiles.find(key);
            if (it!=junctionTiles.end()) candidate.junctions=std::move(it->second);
            index[key].push_back(std::move(candidate));
        }
        if (curve.source->kind==VansPcgSplineKind::Road)
        {
            const auto found=previous?previous->surfaces.find(curve.source->id):output->surfaces.end();
            if (previous && found!=previous->surfaces.end() && found->second->fingerprint==curve.surfaceHash)
                output->surfaces.emplace(curve.source->id,found->second);
            else
            {
                auto surface=BuildSurface(curve,curves);
                if (!surface->indices.empty()) output->surfaces.emplace(curve.source->id,std::move(surface));
            }
        }
    }
    if (index.size()>VANS_SPLINE_MAX_ATLAS_PAGES) {error="Spline field resident tile budget exceeded (2048).";return {};}
    auto effective=std::make_shared<VansTerrainAsset>(*terrain);
    std::vector<bool> heightOverrideMask;
    std::uint64_t overrideFingerprint = 0;
    if (!asset.terrainHeightOverrides.empty())
    {
        heightOverrideMask.resize(effective->heights.size(), false);
        VansPcgSplineAsset overrideIdentity;
        overrideIdentity.terrainHeightOverrides = asset.terrainHeightOverrides;
        overrideFingerprint = VansPcgSplineAssetCodec::ContentHash(overrideIdentity);
        const auto firstSample = [size](float world, std::uint32_t count) {
            const double sample = (double(world) / size + 0.5) * count - 0.5;
            return static_cast<std::uint32_t>(std::ceil(std::clamp(sample, 0.0, double(count))));
        };
        for (const auto& bounds : asset.terrainHeightOverrides)
        {
            const auto x0 = firstSample(bounds.minimum[0], terrain->width);
            const auto x1 = firstSample(bounds.maximum[0], terrain->width);
            const auto z0 = firstSample(bounds.minimum[1], terrain->height);
            const auto z1 = firstSample(bounds.maximum[1], terrain->height);
            for (auto z = z0; z < z1; ++z)
            {
                const auto row = heightOverrideMask.begin() + std::size_t(z) * terrain->width;
                std::fill(row + x0, row + x1, true);
            }
        }
    }
    const auto terrainRegion=[&](std::uint32_t tx,std::uint32_t tz) {
        const double x0=double(tx)*VANS_SPLINE_TILE_SIZE/output->resolution;
        const double z0=double(tz)*VANS_SPLINE_TILE_SIZE/output->resolution;
        const double x1=double(tx+1)*VANS_SPLINE_TILE_SIZE/output->resolution;
        const double z1=double(tz+1)*VANS_SPLINE_TILE_SIZE/output->resolution;
        return std::array<int,4>{std::max(0,int(std::ceil(x0*terrain->width-.5))),
            std::max(0,int(std::ceil(z0*terrain->height-.5))),
            std::min(int(terrain->width),int(std::ceil(x1*terrain->width-.5))),
            std::min(int(terrain->height),int(std::ceil(z1*terrain->height-.5)))};
    };
    for (const auto& [key,candidates]:index)
    {
        const auto tx=static_cast<std::uint32_t>(key),tz=static_cast<std::uint32_t>(key>>32);
        std::uint64_t fingerprint=VANS_FNV1A64_OFFSET_BASIS;
        std::uint64_t terrainShapeFingerprint=fingerprint;
        for (const auto& c:candidates)
        {
            fingerprint=ContinueUint64LittleEndianFnv1a64(fingerprint,curves[c.curve].hash);
            terrainShapeFingerprint=ContinueUint64LittleEndianFnv1a64(
                terrainShapeFingerprint,curves[c.curve].terrainShapeHash);
            for (const auto& patch:c.junctions)
            {
                fingerprint=ContinueUint64LittleEndianFnv1a64(fingerprint,patch.hash);
                fingerprint=ContinueUint64LittleEndianFnv1a64(fingerprint,patch.excludeVegetation);
                terrainShapeFingerprint=ContinueUint64LittleEndianFnv1a64(terrainShapeFingerprint,patch.hash);
            }
        }
        if (overrideFingerprint != 0)
        {
            fingerprint = ContinueUint64LittleEndianFnv1a64(fingerprint, overrideFingerprint);
            terrainShapeFingerprint = ContinueUint64LittleEndianFnv1a64(terrainShapeFingerprint, overrideFingerprint);
        }
        const auto old=previous?previous->FindTile(tx,tz):nullptr;
        const bool reuse=old && old->fingerprint==fingerprint;
        if (reuse) output->tiles[key]=previous->tiles.at(key);
        else
        {
            auto tile=std::make_shared<VansPcgSplineFieldTile>();tile->x=tx;tile->z=tz;tile->fingerprint=fingerprint;
            tile->terrainShapeFingerprint=terrainShapeFingerprint;
            constexpr auto count=VANS_SPLINE_TILE_EXTENT*VANS_SPLINE_TILE_EXTENT;
            tile->vegetationExclusion.resize(count);
            tile->heights.resize(count);tile->velocities.resize(count);tile->coverage.resize(count);
            tile->riverProperties.resize(count);
            tile->waterBlend.resize(count);
            tile->minimumWaterHeight=std::numeric_limits<float>::max();tile->maximumWaterHeight=-tile->minimumWaterHeight;
            tile->minimumRiverWidth=std::numeric_limits<float>::max();
            for (std::uint32_t z=0;z<VANS_SPLINE_TILE_EXTENT;++z) for (std::uint32_t x=0;x<VANS_SPLINE_TILE_EXTENT;++x)
            {
                const auto pixel=std::size_t(z)*VANS_SPLINE_TILE_EXTENT+x;
                const glm::vec2 world=(glm::vec2(tx*VANS_SPLINE_TILE_SIZE,tz*VANS_SPLINE_TILE_SIZE)+
                    glm::vec2(x,z)+.5f-float(VANS_SPLINE_TILE_BORDER))*output->texelSize-size*.5f;
                float weightSum=0,flowWeightSum=0,heightSum=0,minimum=std::numeric_limits<float>::max(),maximum=-minimum;
                glm::vec2 velocitySum(0);
                glm::vec4 riverProperties(0);
                for (std::size_t ci=0;ci<candidates.size();++ci)
                {
                    const auto& candidate=candidates[ci];const auto& curve=curves[candidate.curve];
                    float junctionHeight=0;
                    const auto patch=std::find_if(candidate.junctions.begin(),candidate.junctions.end(),[&](const auto& field){
                        return field.shape->HeightAt(world,junctionHeight);
                    });
                    if (patch!=candidate.junctions.end())
                    {
                        tile->heights[pixel].x=junctionHeight;
                        tile->coverage[pixel].x=tile->coverage[pixel].w=1;
                        if (patch->excludeVegetation) tile->vegetationExclusion[pixel]=1;
                        continue;
                    }
                    const auto c=EvaluateAt(curve,candidate,world);
                    if (!c.valid) continue;
                    if (curve.source->excludeVegetation)
                    {
                        const float outside=std::max(-c.edgeDistance,c.endDistance);
                        const float exclusion=1-VansPcgSplineEvaluator::SmoothWeight(outside/curve.source->vegetationFade);
                        tile->vegetationExclusion[pixel]=std::max(tile->vegetationExclusion[pixel],exclusion);
                    }
                    const float deformation=DeformationWeight(curve,c);
                    tile->coverage[pixel].w=std::max(tile->coverage[pixel].w,deformation);
                    if (curve.source->kind==VansPcgSplineKind::Road)
                    {
                        if (c.endDistance==0 && c.edgeDistance>=0)
                        {
                            tile->heights[pixel].x=c.sample.position.y+std::tan(glm::radians(c.sample.bankAngleDegrees))*c.lateral;
                            tile->coverage[pixel].x=1;
                        }
                        continue;
                    }
                    tile->coverage[pixel].z=std::max(
                        tile->coverage[pixel].z,RiverWetnessWeight(curve,c));
                    // 汇入口的贡献本身也淡出，不能在端点突然移除一整份归一化权重。
                    const float flowWeight=c.endDistance==0?VansPcgSplineEvaluator::SmoothWeight(c.edgeDistance/curve.source->blendWidth)*
                        VansPcgSplineEvaluator::EndpointFade(*curve.source,c.sample.distance,curve.evaluated.length):0;
                    // Height coverage continues underneath the banks. The return to
                    // the original global water level must occur behind terrain.
                    const float buriedWidth=curve.source->shoulder*.5f;
                    const float surfaceBlend=std::min(curve.source->blendWidth,buriedWidth);
                    const float weight=VansPcgSplineEvaluator::SmoothWeight((c.edgeDistance+buriedWidth)/surfaceBlend)*
                        VansPcgSplineEvaluator::SmoothWeight((buriedWidth-c.endDistance)/surfaceBlend);
                    if (weight<=0) continue;
                    // 独立水面场：边界向河内过渡，首尾可延长；汇流区取并集，避免支流端点在主河上挖洞。
                    const float transitionWidth=std::max(curve.source->waterBlendWidthMeters,
                        MinimumPcgRiverTransitionWidth(output->texelSize));
                    const float sideBlend=VansPcgSplineEvaluator::SmoothWeight((c.edgeDistance+buriedWidth)/transitionWidth);
                    const float endBlend=VansPcgSplineEvaluator::SmoothWeight((buriedWidth-c.endDistance)/std::min(transitionWidth,buriedWidth));
                    const float endpointBlend=VansPcgSplineEvaluator::WaterEndpointWeight(*curve.source,
                        c.sample.distance,curve.evaluated.length,MinimumPcgRiverTransitionWidth(output->texelSize));
                    // 在整个场的外边缘也收敛到全局水面，不能在地图裁切处留下硬边。
                    const float fieldEdge=size*.5f-std::max(std::abs(world.x),std::abs(world.y));
                    const float fieldBlend=VansPcgSplineEvaluator::SmoothWeight((fieldEdge-output->texelSize)/transitionWidth);
                    // 五次平滑多项式在浮点舍入下可能略大于 1，发布/烘焙前保证场的严格范围。
                    tile->waterBlend[pixel]=std::max(tile->waterBlend[pixel],std::clamp(sideBlend*endBlend*endpointBlend*fieldBlend,0.f,1.f));
                    const float waterHeight=c.sample.position.y-curve.source->waterSurfaceDrop;
                    weightSum+=weight;heightSum+=weight*waterHeight;
                    velocitySum+=flowWeight*VansPcgSplineEvaluator::Velocity(*curve.source,c.sample,curve.evaluated.length);
                    flowWeightSum+=flowWeight;
                    riverProperties.x=std::max(riverProperties.x,flowWeight);
                    riverProperties.y+=flowWeight*(curve.source->normalFlowEnabled?1.f:0.f);
                    riverProperties.z+=weight*c.sample.depth;
                    riverProperties.w+=weight*curve.source->waterSurfaceDrop;
                    minimum=std::min(minimum,waterHeight);maximum=std::max(maximum,waterHeight);
                    tile->coverage[pixel].y=std::max(tile->coverage[pixel].y,weight);
                    tile->minimumRiverWidth=std::min(tile->minimumRiverWidth,c.sample.leftWidth+c.sample.rightWidth);
                }
                if (weightSum>0)
                {
                    tile->heights[pixel].y=heightSum/weightSum;tile->velocities[pixel]=flowWeightSum>0?velocitySum/flowWeightSum:glm::vec2(0);
                    tile->riverProperties[pixel]={riverProperties.x,flowWeightSum>0?riverProperties.y/flowWeightSum:0,riverProperties.z/weightSum,riverProperties.w/weightSum};
                    tile->hasRiver=true;tile->minimumWaterHeight=std::min(tile->minimumWaterHeight,tile->heights[pixel].y);
                    tile->maximumWaterHeight=std::max(tile->maximumWaterHeight,tile->heights[pixel].y);
                    tile->maximumHeightConflict=std::max(tile->maximumHeightConflict,maximum-minimum);
                }
            }
            if (!tile->hasRiver) tile->minimumWaterHeight=tile->maximumWaterHeight=tile->minimumRiverWidth=0;
            output->tiles[key]=std::move(tile);output->changedTiles.push_back(key);++output->rebuiltTileCount;
        }
        const auto& tile=*output->tiles.at(key);
        if (tile.maximumHeightConflict>asset.heightConflictThreshold)
            output->warnings.push_back("River height difference exceeds threshold in tile "+std::to_string(tx)+","+std::to_string(tz)+
                " ("+std::to_string(tile.maximumHeightConflict)+" m).");
        const auto region=terrainRegion(tx,tz);
        for (int z=region[1];z<region[3];++z) for (int x=region[0];x<region[2];++x)
        {
            const auto pixel=std::size_t(z)*terrain->width+x;
            if (!heightOverrideMask.empty() && heightOverrideMask[pixel]) continue;
            if (old && old->terrainShapeFingerprint==terrainShapeFingerprint && previous->terrainFingerprint==output->terrainFingerprint)
            {effective->heights[pixel]=previous->effectiveTerrain->heights[pixel];continue;}
            const glm::vec2 world((float(x)+.5f)/terrain->width*size-size*.5f,(float(z)+.5f)/terrain->height*size-size*.5f);
            float h=VansTerrainHeightEncoding::DecodeWorld(
                terrain->heights[pixel], terrain->settings.maxHeight, terrain->settings.heightOffset);
            for (const auto& candidate:candidates)
            {
                float height=0;
                if (std::any_of(candidate.junctions.begin(),candidate.junctions.end(),[&](const auto& field){
                    return field.shape->HeightAt(world,height);
                })) h=height;
                else h=DeformHeight(h,curves[candidate.curve],EvaluateAt(curves[candidate.curve],candidate,world));
            }
            const float normalized=(h-terrain->settings.heightOffset)/terrain->settings.maxHeight;
            if (normalized<0 || normalized>1) {error="Spline deformation lies outside terrain's encodable height range.";return {};}
            effective->heights[pixel]=VansTerrainHeightEncoding::EncodeNormalized(normalized);
        }
    }
    if (previous) for (const auto& [key,tile]:previous->tiles)
        if (!output->tiles.count(key)) output->changedTiles.push_back(key);
    const auto surfaceHeight=[&](glm::vec2 world) {
        const auto coordinate=(world/size+.5f)*glm::vec2(effective->width,effective->height)-.5f;
        const auto origin=glm::ivec2(glm::floor(coordinate));const auto fraction=glm::fract(coordinate);
        float height=0;
        for (int z=0;z<2;++z) for (int x=0;x<2;++x)
        {
            const auto at=glm::clamp(origin+glm::ivec2(x,z),glm::ivec2(0),glm::ivec2(effective->width-1,effective->height-1));
            height+=(x?fraction.x:1-fraction.x)*(z?fraction.y:1-fraction.y)*
                effective->heights[std::size_t(at.y)*effective->width+at.x];
        }
        return height * (effective->settings.maxHeight /
            VansTerrainHeightEncoding::kMaximumSampleFloat) + effective->settings.heightOffset;
    };
    for (const auto& [key,tile]:output->tiles) if (tile->hasRiver)
    {
        float deficit=0;glm::vec3 position{};
        for (std::uint32_t z=1;z<=VANS_SPLINE_TILE_SIZE;++z) for (std::uint32_t x=1;x<=VANS_SPLINE_TILE_SIZE;++x)
        {
            const auto pixel=std::size_t(z)*VANS_SPLINE_TILE_EXTENT+x;
            if (tile->coverage[pixel].y<=0 || tile->coverage[pixel].y>.15f) continue;
            const glm::vec2 world=(glm::vec2(tile->x*VANS_SPLINE_TILE_SIZE,tile->z*VANS_SPLINE_TILE_SIZE)+glm::vec2(x,z)-.5f)*output->texelSize-size*.5f;
            const float missing=tile->heights[pixel].y+.05f-surfaceHeight(world);
            if (missing>deficit) {deficit=missing;position={world.x,tile->heights[pixel].y+.1f,world.y};}
        }
        if (deficit>0)
        {
            output->uncoveredBankPoints.push_back(position);
            output->warnings.push_back("Bank cannot cover river water near ("+std::to_string(position.x)+", "+std::to_string(position.z)+
                "). Lower the spline water level; terrain is never raised (clearance short by "+std::to_string(deficit)+" m).");
        }
    }
    // 不改变地形形状的字段编辑复用不可变地形快照，避免重建碰撞与高度上传。
    if (previous && previous->terrainFingerprint==output->terrainFingerprint &&
        previous->effectiveTerrain->heights==effective->heights)
        output->effectiveTerrain=previous->effectiveTerrain;
    else output->effectiveTerrain=std::move(effective);
    return output;
}
}

bool Vans::ValidateSplineSurface(const VansShaderAuthoringAsset* shader, const VansAssetGuid& guid,
    VansPcgSplineSurfaceMode mode, std::string& error)
{
    namespace Use = VansGraphics::VansPass;
    const auto* usage = mode == VansPcgSplineSurfaceMode::MaterialDecal ? Use::SPLINE_DECAL_MODIFIER :
        mode == VansPcgSplineSurfaceMode::RoadDecal ? Use::ROAD_DECAL_MODIFIER : Use::GBUFFER;
    const auto* program = shader ? shader->FindProgram(usage) : nullptr;
    if (program && (mode != VansPcgSplineSurfaceMode::RoadMesh || program->instanceLayout == "MeshInstance") &&
        (mode != VansPcgSplineSurfaceMode::RoadDecal || shader->fixedSurface)) return true;
    error = "Spline material " + guid.ToString() + " cannot supply " + usage + " for the selected geometry";
    return false;
}
