#pragma once
#include "../EngineCore/SceneCore/Storage/VansVegetationConfigStorage.h"
#include "../EngineCore/PcgCore/Storage/VansPcgInstanceTileStorage.h"
#include "../EngineCore/PcgCore/Storage/VansPcgMaskAssetStorage.h"
#include "../EngineCore/PcgCore/Storage/VansPcgSplineFieldStorage.h"
#include "../EngineCore/PcgCore/VansPcgTerrainSurface.h"
#include <glm/gtx/quaternion.hpp>

// AssetTool authoring operation. Existing codecs own all tile encoding and publication.
inline int AdaptFixedVegetation(const std::filesystem::path& project,
    const std::filesystem::path& source,const std::filesystem::path& settings,
    Vans::VansAssetDatabase& database,bool write)
try
{
    namespace fs=std::filesystem;
    std::string error; nlohmann::ordered_json plan;
    const auto inside=[&](const fs::path& relative)
    {
        if(relative.is_absolute())throw std::runtime_error("Adaptation inputs must be project-relative");
        const auto path=fs::weakly_canonical(project/relative),root=fs::weakly_canonical(project);
        const auto rel=path.lexically_relative(root);
        if(rel.empty() || *rel.begin()=="..")throw std::runtime_error("Adaptation input escapes project");
        return path;
    };
    if(!Vans::VansJsonFileStorage::Read(inside(settings),plan,error))throw std::runtime_error(error);
    std::map<std::string,fs::path> paths;
    for(const auto& asset:database.All())paths.emplace(asset.guid.ToString(),asset.sourcePath);
    const auto resolve=[&](Vans::VansAssetGuid guid)->std::optional<fs::path>
    {const auto found=paths.find(guid.ToString());return found==paths.end()?std::nullopt:std::optional<fs::path>{found->second};};
    const auto oldPixels=inside(plan.at("previousHeightPixels").get<std::string>());
    const auto oldHeightGuid=plan.at("heightPixelGuid").get<std::string>();
    const auto oldResolve=[&](Vans::VansAssetGuid guid)->std::optional<fs::path>
    {return guid.ToString()==oldHeightGuid?std::optional<fs::path>{oldPixels}:resolve(guid);};
    auto oldTerrain=std::make_shared<Vans::VansTerrainAsset>(),terrain=std::make_shared<Vans::VansTerrainAsset>();
    if(!Vans::VansTerrainAssetStorage::Load(inside(plan.at("previousTerrain").get<std::string>()),oldResolve,*oldTerrain,error) ||
       !Vans::VansTerrainAssetStorage::Load(inside(plan.at("currentTerrain").get<std::string>()),resolve,*terrain,error))throw std::runtime_error(error);
    Vans::VansPcgSplineAsset oldSplines,splines;
    if(!Vans::VansPcgSplineAssetStorage::Load(inside(plan.at("previousSplines").get<std::string>()),oldSplines,error) ||
       !Vans::VansPcgSplineAssetStorage::Load(inside(plan.at("currentSplines").get<std::string>()),splines,error))throw std::runtime_error(error);
    const auto oldField=Vans::VansPcgSplineFieldBuilder::Build(oldSplines,oldTerrain,{},error);
    const auto field=Vans::VansPcgSplineFieldBuilder::Build(splines,terrain,{},error);
    if(!oldField || !field)throw std::runtime_error(error);
    const auto oldSurface=Vans::CreatePcgTerrainSurface(oldField->effectiveTerrain,error);
    const auto surface=Vans::CreatePcgTerrainSurface(field->effectiveTerrain,error);
    if(!oldSurface || !surface)throw std::runtime_error(error);
    const auto manifest=inside(source);
    const auto assetRelative=manifest.lexically_relative(fs::weakly_canonical(project/"Assets"));
    if(assetRelative.empty() || *assetRelative.begin()=="..")
        throw std::runtime_error("Vegetation source must be inside Assets");
    Vans::VansVegetationConfigAsset vegetation;
    if(!Vans::VansVegetationConfigStorage::Load(manifest,vegetation,error))throw std::runtime_error(error);
    std::uint64_t inspected=0,removed=0,regrounded=0,reoriented=0,changedTiles=0;
    for(auto& region:vegetation.config.regions)for(auto& layer:region.layers)
    {
        if(region.surface.kind!=Vans::VansPcgSurfaceKind::Terrain)continue;
        std::optional<Vans::VansPcgMaskAsset> exclusion;
        if(layer.exclusionMask.IsValid())
        {
            const auto path=resolve(layer.exclusionMask);if(!path)throw std::runtime_error("Missing layer exclusion mask");
            exclusion.emplace();if(!Vans::VansPcgMaskAssetStorage::Load(*path,resolve,*exclusion,error))throw std::runtime_error(error);
        }
        for(auto it=layer.instanceTiles.begin();it!=layer.instanceTiles.end();)
        {
            Vans::VansPcgInstanceTileRecords records;
            if(!Vans::ReadPcgInstanceTile(it->first,it->second,records,error))throw std::runtime_error(error);
            if(!records.edits.empty())throw std::runtime_error("Resolve authored overrides before fixed terrain adaptation");
            bool changed=false;
            for(auto* list:{&records.fixed,&records.added})
            {
                list->erase(std::remove_if(list->begin(),list->end(),[&](auto& instance)
                {
                    ++inspected;const auto x=instance.position[0],z=instance.position[2];
                    if(exclusion && exclusion->mask.Sample(x,z)>=0.5f)
                    {++removed;changed=true;return true;}
                    Vans::VansPcgSurfacePoint previous,current;
                    if(!oldSurface(x,z,previous)||!surface(x,z,current))throw std::runtime_error("Fixed instance is outside terrain");
                    const float delta=current.height-previous.height;
                    if(std::abs(delta)>0.02f){instance.position[1]+=delta;++regrounded;changed=true;}
                    const glm::vec3 before(previous.normal[0],previous.normal[1],previous.normal[2]);
                    const glm::vec3 after(current.normal[0],current.normal[1],current.normal[2]);
                    if(glm::dot(before,after)<0.999f)
                    {
                        const auto adjustment=glm::slerp(glm::quat(1,0,0,0),glm::rotation(before,after),layer.placement.normalAlignment);
                        const auto& r=instance.rotation;const auto q=glm::normalize(adjustment*glm::quat(r[3],r[0],r[1],r[2]));
                        instance.rotation={q.x,q.y,q.z,q.w};++reoriented;changed=true;
                    }
                    return false;
                }),list->end());
            }
            if(!changed){++it;continue;}++changedTiles;
            if(records.Empty()){it=layer.instanceTiles.erase(it);continue;}
            Vans::VansPcgInstanceTile rebuilt;
            if(!Vans::BuildPcgInstanceTile(layer.category,it->first,records,rebuilt,error))throw std::runtime_error(error);
            it->second=std::move(rebuilt);++it;
        }
    }
    if(write)
    {
        Vans::VansAssetGuid splineGuid;
        if(!Vans::VansAssetGuid::TryParse(plan.at("splineGuid").get<std::string>(),splineGuid))throw std::runtime_error("Invalid spline GUID");
        if(!Vans::VansPcgSplineFieldStorage::Save(Vans::VansPcgSplineFieldStorage::CachePath(project,splineGuid),*field,error) ||
           !Vans::VansVegetationConfigStorage::SaveAtomic(manifest,vegetation.config,error))throw std::runtime_error(error);
    }
    std::cout<<nlohmann::json{{"inspected",inspected},{"removed",removed},{"regrounded",regrounded},
        {"reoriented",reoriented},{"changedTiles",changedTiles},{"written",write},{"effectiveFieldTiles",field->tiles.size()}}.dump()<<'\n';
    return 0;
}
catch(const std::exception& error){std::cerr<<"Fixed vegetation adaptation failed: "<<error.what()<<'\n';return 1;}
