#include "VansPcgRecipeAsset.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Vans
{
bool BindPcgRecipeTiles(VansPcgRecipeAsset& recipe,const VansPcgRecipeAsset& published,std::string& error)
{
    for(auto& region:recipe.regions)for(auto& layer:region.layers)
    {
        if(std::all_of(layer.instanceTiles.begin(),layer.instanceTiles.end(),[](const auto& item){return bool(item.second.payload);}))continue;
        const auto r=std::find_if(published.regions.begin(),published.regions.end(),[&](const auto& v){return v.id==region.id;});
        if(r!=published.regions.end())
        {
            const auto l=std::find_if(r->layers.begin(),r->layers.end(),[&](const auto& v){return v.id==layer.id;});
            if(l!=r->layers.end())
            {if(!BindPcgInstanceTiles(layer.instanceTiles,l->instanceTiles,error))return false;continue;}
        }
        // 复制层可共享同一数据集已发布的不可变块，不复制第二份实例权威。
        for(auto& item:layer.instanceTiles)if(!item.second.payload)
        {
            for(const auto& oldRegion:published.regions)for(const auto& oldLayer:oldRegion.layers)
            {
                const auto found=oldLayer.instanceTiles.find(item.first);
                if(found!=oldLayer.instanceTiles.end() && found->second.content==item.second.content)
                {VansPcgInstanceTiles one{{item.first,item.second}};if(!BindPcgInstanceTiles(one,oldLayer.instanceTiles,error))return false;item.second=one.begin()->second;}
            }
            if(!item.second.payload){error="PCG tile changes require the instance authoring transaction";return false;}
        }
    }
    return true;
}
std::vector<VansAssetGuid> VansPcgRecipeAsset::Dependencies() const
{
	std::vector<VansAssetGuid> result;
	for (const auto& region : regions)
	{
		if (region.surface.terrain.IsValid()) result.push_back(region.surface.terrain);
		for (const auto& layer : region.layers)
			for (const auto guid : { layer.plant, layer.densityMask, layer.exclusionMask })
				if (guid.IsValid()) result.push_back(guid);
	}
	std::sort(result.begin(), result.end());
	result.erase(std::unique(result.begin(), result.end()), result.end());
	return result;
}


std::vector<std::string> ValidatePcgRecipe(const VansPcgRecipeAsset& recipe, bool requireReady)
{
	std::vector<std::string> errors;
	std::unordered_set<std::string> regionIds;
	std::unordered_set<VansAssetGuid> maskIds;
	for (const auto& region : recipe.regions)
	{
		const auto fail = [&](const std::string& message) { errors.push_back("PCG region '" + region.id + "': " + message); };
		if (region.id.empty() || !regionIds.insert(region.id).second) fail("region IDs must be nonempty and unique");
		if (!region.bounds.IsValid()) fail("world bounds must be explicitly configured");
		for (std::size_t axis = 0; axis < 2; ++axis)
			if (std::abs(static_cast<double>(region.bounds.min[axis])) >= 1073741824.0 ||
				std::abs(static_cast<double>(region.bounds.max[axis])) >= 1073741824.0)
				fail("bounds exceed supported stable world coordinates");
		if (!std::isfinite(region.cellSize) || region.cellSize <= 0) fail("cell size must be positive");
		if (region.surface.kind < VansPcgSurfaceKind::Unassigned || region.surface.kind > VansPcgSurfaceKind::Terrain ||
			!std::isfinite(region.surface.planeHeight)) fail("surface binding is invalid");
		if (region.surface.kind != VansPcgSurfaceKind::Terrain && region.surface.terrain.IsValid())
			fail("terrain reference is only valid for a terrain surface binding");
		std::unordered_set<std::string> layerIds;
		for (const auto& layer : region.layers)
		{
			const std::string label = "layer '" + layer.id + "': ";
			if (layer.id.empty() || !layerIds.insert(layer.id).second) fail("layer IDs must be nonempty and unique within the region");
			if (layer.category != VansPlantCategory::Grass && layer.category != VansPlantCategory::Tree) fail(label + "unknown plant category");
			if (layer.source < VansPcgSourceMode::Density || layer.source > VansPcgSourceMode::Fixed) fail(label + "unknown generation source");
            if(layer.fixedFilter<VansPcgFixedFilter::Coverage||layer.fixedFilter>VansPcgFixedFilter::HardExclusions)fail(label+"unknown fixed placement filter");
			if (layer.category == VansPlantCategory::Grass && (layer.source == VansPcgSourceMode::Count || layer.targetCount != 0))
				fail(label + "grass distribution uses density, not a target count");
			for (const auto& error : ValidatePcgPlacement(layer.placement)) fail(label + error);
			for (const auto mask : { layer.densityMask, layer.exclusionMask })
				if (mask.IsValid() && !maskIds.insert(mask).second) fail(label + "writable Masks cannot be shared by different bindings");
			if (layer.budget.maxCandidates > (std::numeric_limits<std::uint32_t>::max)() ||
				layer.budget.maxInstances > (std::numeric_limits<std::uint32_t>::max)()) fail(label + "generation budget exceeds supported instance addressing");
			const bool active = requireReady && region.enabled && layer.enabled;
			if (active)
			{
				if (!layer.plant.IsValid()) fail(label + "plant asset is unassigned");
				if (!layer.densityMask.IsValid()) fail(label + "every layer requires its own density Mask");
				if (!layer.budget.maxInstances || (layer.source != VansPcgSourceMode::Fixed && !layer.budget.maxCandidates))
					fail(label + "work and instance budgets must be explicitly configured");
				if (layer.source != VansPcgSourceMode::Fixed && (region.surface.kind == VansPcgSurfaceKind::Unassigned ||
					(region.surface.kind == VansPcgSurfaceKind::Terrain && !region.surface.terrain.IsValid())))
					fail(label + "a generation surface must be explicitly bound");
			}
            for(const auto& [key,tile]:layer.instanceTiles)
            {
                std::uint64_t digest=0;
                if(!VansPcgPointGenerator::ReadPointIdText(tile.content,digest) || VansPcgPointGenerator::PointIdText(digest)!=tile.content || !tile.influence.IsValid() ||
                    std::uint64_t(tile.fixedCount)+tile.addedCount+tile.editCount==0)
                    fail(label+"invalid instance tile directory");
                if(active && !tile.payload)fail(label+"instance tile payload is not published");
            }

		}
	}
	return errors;
}
}
