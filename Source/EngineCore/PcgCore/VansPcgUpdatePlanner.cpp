#include "VansPcgUpdatePlanner.h"
#include "../AssetCore/VansAssetObjectRepository.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace Vans
{
namespace
{
bool AppendUpdate(const VansPcgRegion& region, VansPcgBatchUpdate update,
	VansPcgUpdatePartition partition, VansPcgUpdatePlan& plan, std::string& error)
{
	if (partition != VansPcgUpdatePartition::PerCellWhenCovered || (!update.coverage && update.cells.empty()))
	{
		plan.updates.push_back(std::move(update));
		return true;
	}
    if(!update.cells.empty())
    {
        for(const auto& key:update.cells)
        {
            VansPcgBatchUpdate cell;cell.region=update.region;cell.layer=update.layer;cell.cellSize=update.cellSize;
            cell.cells.insert(key);
            for(const auto& batch:update.batches)if(batch.first.x==key.first && batch.first.z==key.second)
                cell.batches.insert(batch);
            plan.updates.push_back(std::move(cell));
        }
        return true;
    }
	const auto& coverage = *update.coverage;
	if (!std::isfinite(region.cellSize) || region.cellSize <= 0 || !coverage.IsValid())
	{
		error = "Invalid PCG cell partition target or coverage.";
		return false;
	}
	const auto minX = static_cast<std::int64_t>(std::floor(coverage.min[0] / region.cellSize));
	const auto maxX = static_cast<std::int64_t>(std::ceil(coverage.max[0] / region.cellSize));
	const auto minZ = static_cast<std::int64_t>(std::floor(coverage.min[1] / region.cellSize));
	const auto maxZ = static_cast<std::int64_t>(std::ceil(coverage.max[1] / region.cellSize));
	for (auto z = minZ; z < maxZ; ++z)
	{
		for (auto x = minX; x < maxX; ++x)
		{
			VansPcgBatchUpdate cell;
			cell.region = update.region;
			cell.layer = update.layer;
			cell.cellSize = update.cellSize;
			cell.coverage = VansPcgBounds{
				{ static_cast<float>(x * region.cellSize), static_cast<float>(z * region.cellSize) },
				{ static_cast<float>((x + 1) * region.cellSize), static_cast<float>((z + 1) * region.cellSize) }
			};
			for (const auto& [key, batch] : update.batches)
				if (key.x == x && key.z == z) cell.batches.emplace(key, batch);
			plan.updates.push_back(std::move(cell));
		}
	}
	return true;
}
}

bool VansPcgUpdatePlanner::PlanRecipe(const VansPcgRecipeAsset& recipe,
	const VansAssetObjectRepository& repository,
	const VansPcgSurfaceResolver& resolveSurface,
	const std::optional<VansPcgBounds>& coverage,
	std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField,
	VansPcgUpdatePartition partition,
	VansPcgUpdatePlan& output,
	std::string& error)
{
    error.clear();
    if(coverage && !coverage->IsValid()){error="Invalid PCG update coverage";return false;}
    const auto executions=VansPcgExecutor::Prepare(recipe,repository,resolveSurface,splineField,error);
    if(!error.empty())return false;
    VansPcgUpdatePlan plan;
    for(const auto& execution:executions)
    {
        const auto& region=execution.Region();const auto& layer=execution.Layer();
        VansPcgBatchUpdate combined;combined.region=region.id;combined.layer=layer.id;combined.cellSize=region.cellSize;combined.coverage=coverage;
        std::vector<VansPcgBounds> cores;
        const bool tiled=ResolvePcgUpdateScope(layer)==VansPcgUpdateScope::LocalCoverage;
        if(tiled)
        {
            std::set<VansPcgInstanceTileKey> keys;
            std::set<VansPcgInstanceTileKey> editEndpoints;
            const auto appendBounds=[&](const VansPcgBounds& bounds)
            {
                const auto minX=std::int64_t(std::floor(double(bounds.min[0])/VansPcgInstanceTileSize));
                const auto minZ=std::int64_t(std::floor(double(bounds.min[1])/VansPcgInstanceTileSize));
                const auto maxX=std::int64_t(std::ceil(double(bounds.max[0])/VansPcgInstanceTileSize));
                const auto maxZ=std::int64_t(std::ceil(double(bounds.max[1])/VansPcgInstanceTileSize));
                if(maxX-minX>1048576 || maxZ-minZ>1048576 || double(maxX-minX)*double(maxZ-minZ)>1048576)return false;
                for(auto x=minX;x<maxX;++x)for(auto z=minZ;z<maxZ;++z)keys.insert({x,z});
                return true;
            };
            if(coverage || layer.source==VansPcgSourceMode::Density)
            {if(!appendBounds(coverage.value_or(region.bounds))){error="PCG update exceeds its tile work budget";return false;}}
            if(coverage)
            {
                const auto overlaps=[&](const VansPcgBounds& bounds)
                {return bounds.max[0]>coverage->min[0] && bounds.min[0]<coverage->max[0] &&
                    bounds.max[1]>coverage->min[1] && bounds.min[1]<coverage->max[1];};
                for(const auto& item:layer.instanceTiles)
                {
                    if(!item.second.editCount || !overlaps(item.second.influence))continue;
                    VansPcgInstanceTileRecords records;
                    if(!ReadPcgInstanceTile(item.first,item.second,records,error))return false;
                    for(const auto& edit:records.edits)
                    {
                        VansPcgInstanceTileKey destination;
                        if(!PcgInstanceTileKey(edit.position,destination)){error="Invalid PCG edit destination";return false;}
                        if(overlaps(PcgInstanceTileBounds(item.first)) || overlaps(PcgInstanceTileBounds(destination)))
                        {editEndpoints.insert(item.first);editEndpoints.insert(destination);}
                    }
                }
                keys.insert(editEndpoints.begin(),editEndpoints.end());
                if(keys.size()>1048576){error="PCG update exceeds its tile work budget";return false;}
                if(!editEndpoints.empty())
                {
                    const auto includeCells=[&](const VansPcgBounds& bounds)
                    {
                        const auto x0=std::int64_t(std::floor(double(bounds.min[0])/region.cellSize));
                        const auto x1=std::int64_t(std::ceil(double(bounds.max[0])/region.cellSize));
                        const auto z0=std::int64_t(std::floor(double(bounds.min[1])/region.cellSize));
                        const auto z1=std::int64_t(std::ceil(double(bounds.max[1])/region.cellSize));
                        if(double(x1-x0)*double(z1-z0)>1048576)return false;
                        for(auto x=x0;x<x1;++x)for(auto z=z0;z<z1;++z)
                            if(combined.cells.insert({x,z}).second && combined.cells.size()>1048576)return false;
                        return true;
                    };
                    if(!includeCells(*coverage)){error="PCG update exceeds its cell work budget";return false;}
                    for(const auto& key:editEndpoints)if(!includeCells(PcgInstanceTileBounds(key)))
                    {error="PCG edit endpoints exceed their cell work budget";return false;}
                    combined.coverage.reset();
                }
            }
            if(!coverage)for(const auto& item:layer.instanceTiles)
            {
                keys.insert(item.first);
                if(item.second.editCount)
                {
                    VansPcgInstanceTileRecords records;
                    if(!ReadPcgInstanceTile(item.first,item.second,records,error))return false;
                    for(const auto& edit:records.edits)
                    {
                        VansPcgInstanceTileKey destination;
                        if(!PcgInstanceTileKey(edit.position,destination)){error="Invalid PCG edit destination";return false;}
                        keys.insert(destination);
                    }
                }
                if(keys.size()>1048576){error="PCG update exceeds its tile work budget";return false;}
            }
            if(!combined.cells.empty())
            {
                for(const auto& cell:combined.cells)
                    cores.push_back({{float(double(cell.first)*region.cellSize),float(double(cell.second)*region.cellSize)},
                        {float((double(cell.first)+1)*region.cellSize),float((double(cell.second)+1)*region.cellSize)}});
            }
            else
            {
                for(const auto& key:keys)
                {
                    auto core=PcgInstanceTileBounds(key);
                    if(coverage)for(int axis=0;axis<2;++axis){core.min[axis]=std::max(core.min[axis],coverage->min[axis]);core.max[axis]=std::min(core.max[axis],coverage->max[axis]);}
                    if(core.IsValid())cores.push_back(core);
                }
            }
            // 全区的逻辑候选预算只校验一次；不能给每个 tile 复制一个全区配额。
            if(!coverage && layer.source==VansPcgSourceMode::Density)
            {
                const double candidates=(std::ceil(region.bounds.max[0])-std::floor(region.bounds.min[0]))*
                    (std::ceil(region.bounds.max[1])-std::floor(region.bounds.min[1]))*std::ceil(layer.placement.density);
                if(candidates>double(layer.budget.maxCandidates)){error="PCG layer candidate work budget exceeded";return false;}
            }
            if(layer.source==VansPcgSourceMode::Fixed && !coverage &&
                PcgAuthoredInstanceCount(layer.instanceTiles,false)+PcgAuthoredInstanceCount(layer.instanceTiles,true)>layer.budget.maxInstances)
            {error="PCG authored layer exceeds its instance budget";return false;}
        }
        else cores.push_back(coverage.value_or(region.bounds));
        if(cores.empty())cores.push_back(region.bounds);
        std::uint64_t instances=0;
        for(const auto& core:cores)
        {
            const auto generated=execution.Generate(tiled?std::optional<VansPcgBounds>(core):coverage);
            if(!generated){error=generated.error;return false;}
            for(const auto& result:generated.layers)
            {
                instances+=result.points.size();
                if(instances>layer.budget.maxInstances){error="PCG layer instance budget exceeded";return false;}
                VansPcgBatchUpdate update;
                if(!BuildPcgBatchUpdate(region,result,combined.coverage,update,error))return false;
                for(const auto& item:update.batches)
                {
                    const auto existing=combined.batches.find(item.first);
                    if(existing==combined.batches.end())combined.batches.emplace(item.first,item.second);
                    else
                    {
                        auto joined=std::make_shared<VansPcgBatchSource>(*existing->second);
                        auto points=*joined->points.Read();
                        const auto extra=item.second->points.Read();points.insert(points.end(),extra->begin(),extra->end());
                        std::sort(points.begin(),points.end(),[](const auto& x,const auto& y){return x.id<y.id;});
                        joined->points.Reset(points);
                        existing->second=std::move(joined);
                    }
                }
                plan.candidates+=result.stats.candidates;
            }
        }
        if(!AppendUpdate(region,std::move(combined),partition,plan,error))return false;
    }
	output = std::move(plan);
	return true;
}

bool VansPcgUpdatePlanner::PlanLayerCells(const std::string& recipeName,const VansPcgRegion& region,
    const VansPcgLayer& layer,const VansAssetObjectRepository& repository,const VansPcgSurfaceResolver& resolveSurface,
    const std::set<std::pair<std::int64_t,std::int64_t>>& cells,
    std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField,VansPcgUpdatePlan& output,std::string& error)
{
    if(ResolvePcgUpdateScope(layer)==VansPcgUpdateScope::WholeRegion || !region.enabled || !layer.enabled)
        return PlanLayer(recipeName,region,layer,repository,resolveSurface,std::nullopt,std::move(splineField),
            VansPcgUpdatePartition::PerLayer,true,output,error);
    if(cells.empty() || cells.size()>1048576){error="Invalid PCG cell transaction extent";return false;}
    VansPcgRecipeAsset selected;selected.name=recipeName;selected.regions={region};selected.regions.front().layers={layer};
    const auto executions=VansPcgExecutor::Prepare(selected,repository,resolveSurface,std::move(splineField),error);
    if(!error.empty())return false;
    if(executions.size()!=1){error="PCG cell transaction requires one enabled layer";return false;}
    VansPcgUpdatePlan plan;VansPcgBatchUpdate combined;
    combined.region=region.id;combined.layer=layer.id;combined.cellSize=region.cellSize;combined.cells=cells;
    std::uint64_t instances=0;
    for(const auto& key:cells)
    {
        VansPcgBounds core{{float(double(key.first)*region.cellSize),float(double(key.second)*region.cellSize)},
            {float((double(key.first)+1)*region.cellSize),float((double(key.second)+1)*region.cellSize)}};
        const auto generated=executions.front().Generate(core);
        if(!generated){error=generated.error;return false;}
        for(const auto& result:generated.layers)
        {
            instances+=result.points.size();
            if(instances>layer.budget.maxInstances){error="PCG layer instance budget exceeded";return false;}
            VansPcgBatchUpdate update;
            if(!BuildPcgBatchUpdate(region,result,core,update,error))return false;
            combined.batches.insert(update.batches.begin(),update.batches.end());
            plan.candidates+=result.stats.candidates;
        }
    }
    plan.updates.push_back(std::move(combined));output=std::move(plan);return true;
}

bool VansPcgUpdatePlanner::PlanLayer(const std::string& recipeName,
	const VansPcgRegion& region,
	const VansPcgLayer& layer,
	const VansAssetObjectRepository& repository,
	const VansPcgSurfaceResolver& resolveSurface,
	const std::optional<VansPcgBounds>& coverage,
	std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField,
	VansPcgUpdatePartition partition,
	bool clearWhenDisabled,
	VansPcgUpdatePlan& output,
	std::string& error)
{
	VansPcgRecipeAsset selected;
	selected.name = recipeName;
	selected.regions.push_back({region.id, region.name, region.enabled, region.bounds,
		region.surface, region.seed, region.cellSize, {layer}});
	VansPcgUpdatePlan plan;
	if (!PlanRecipe(selected, repository, resolveSurface, coverage, std::move(splineField), partition, plan, error))
		return false;
	if (plan.updates.empty() && clearWhenDisabled)
	{
		VansPcgLayerResult empty;
		empty.regionId = region.id;
		empty.layerId = layer.id;
		empty.plantGuid = layer.plant;
		empty.plant = repository.ResolveLatest<VansPlantTypeAsset>(layer.plant);
		if (!empty.plant)
		{
			error = "PCG layer plant asset is not available in memory.";
			return false;
		}
		VansPcgBatchUpdate update;
		if (!BuildPcgBatchUpdate(region, empty, std::nullopt, update, error) ||
			!AppendUpdate(region, std::move(update), VansPcgUpdatePartition::PerLayer, plan, error))
			return false;
	}
	output = std::move(plan);
	return true;
}
}
