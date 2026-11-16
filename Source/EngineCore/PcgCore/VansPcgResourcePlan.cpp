#include "VansPcgResourcePlan.h"
#include "VansPcgMaskAsset.h"
#include "../AssetCore/VansAssetObjectRepository.h"
#include <algorithm>
#include <map>
#include <unordered_set>
namespace Vans {
namespace
{
template<class Add>
bool VisitPlantResources(const VansPlantTypeAsset& plant, const Add& add)
{
    const bool grass = plant.category == VansPlantCategory::Grass;
    const auto visitLods = [&](const auto& lods, bool needsCpuData, bool fixedTextures)
    {
        for (const auto& level : lods.levels)
            for (const auto& part : level.parts)
                if (!add(part.model, VansAssetType::Model, needsCpuData) ||
                    !add(part.material, VansAssetType::Material, false, false, fixedTextures))
                    return false;
        return true;
    };
    for (const auto& variant : plant.variants)
    {
        if (!visitLods(variant.lod, grass, true) || !visitLods(variant.shadowProxy, false, true) ||
            !visitLods(variant.giProxy, false, false))
            return false;
        if (variant.billboard && (!add(variant.billboard->model, VansAssetType::Model) ||
            !add(variant.billboard->material, VansAssetType::Material, false, false, true) ||
            !add(variant.billboard->visibilityPositive, VansAssetType::Texture, false, false, true) ||
            !add(variant.billboard->visibilityNegative, VansAssetType::Texture, false, false, true)))
            return false;
        if (variant.collision && !add(variant.collision->mesh, VansAssetType::Model, true))
            return false;
        for (const auto& part : variant.parts)
            if (!add(part.mesh, VansAssetType::Model, grass) ||
                !add(part.material, VansAssetType::Material, false, false, true))
                return false;
    }
    return true;
}
}

bool VansPcgResourcePlan::CoversPlantTextureUses(const VansPlantTypeAsset& plant) const
{
    return VisitPlantResources(plant, [&](VansAssetGuid guid, VansAssetType type, bool = false,
        bool = false, bool fixedTextures = false)
    {
        if (!guid.IsValid() || !fixedTextures)
            return true;
        const auto found = std::lower_bound(resources.begin(), resources.end(), guid,
            [](const VansPcgResource& resource, VansAssetGuid key) { return resource.guid < key; });
        return found != resources.end() && found->guid == guid && found->type == type && found->requiresFixedTextures;
    });
}

VansPcgResourcePlan BuildPcgResourcePlan(const VansPcgRecipeAsset& recipe,
 const VansAssetObjectRepository& repository,
 const std::function<std::optional<VansAssetRecord>(VansAssetGuid)>& findRecord)
{
 VansPcgResourcePlan result;
 const auto errors=ValidatePcgRecipe(recipe,false);
 if (!errors.empty()) { result.error=errors.front(); return result; }
 std::map<VansAssetGuid,VansPcgResource> resources;
 std::unordered_set<VansAssetGuid> pixels;
 const auto add=[&](VansAssetGuid guid,VansAssetType type,bool cpu=false,bool data=false,bool fixedTextures=false) {
  if (!guid.IsValid()) return true;
  if (findRecord) {
   const auto record=findRecord(guid);
   if (!record || record->type!=type || record->state==VansAssetState::Missing) {
    result.error="PCG dependency is missing or has the wrong asset type: "+guid.ToString(); return false;
   }
  }
  auto& resource=resources[guid];
  if (resource.guid.IsValid() && resource.type!=type) {
   result.error="PCG asset is referenced with incompatible types: "+guid.ToString(); return false;
  }
  resource.guid=guid; resource.type=type; resource.meshCpuData|=cpu; resource.maskPixels|=data;
  resource.requiresFixedTextures|=fixedTextures;
  return true;
 };
 for (const auto& region : recipe.regions) {
  if (!add(region.surface.terrain,VansAssetType::Terrain)) return result;
  for (const auto& layer : region.layers) {
   if (!add(layer.plant,VansAssetType::PlantType)) return result;
   if (layer.plant.IsValid()) {
    const auto plant=repository.ResolveLatest<VansPlantTypeAsset>(layer.plant);
    if (!plant || plant->category!=layer.category) { result.error="PCG plant snapshot/category is invalid: "+layer.plant.ToString(); return result; }
    const auto plantErrors=ValidatePlantTypeAsset(*plant,false);
    if (!plantErrors.empty()) { result.error=plantErrors.front(); return result; }
    if (!VisitPlantResources(*plant,add)) return result;
   }
   for (const auto guid : {layer.densityMask,layer.exclusionMask}) {
    if (!guid.IsValid()) continue;
    if (!add(guid,VansAssetType::PcgMask)) return result;
   }
   VansPcgMaskBinding masks;
   std::string maskError;
   if (!ResolvePcgMaskBinding(region,layer,repository,true,pixels,masks,maskError)) {
    result.error="PCG Mask binding is invalid: "+maskError; return result;
   }
   if (!add(masks.density->pixelAsset,VansAssetType::Texture,false,true) ||
       (masks.exclusion && !add(masks.exclusion->pixelAsset,VansAssetType::Texture,false,true))) return result;
  }
 }
 for (const auto& item : resources) result.resources.push_back(item.second);
 return result;
}
}
