#include "VansPcgExecutor.h"
#include "VansPcgDeterminism.h"
#include "VansPcgRuntimePolicy.h"
#include "VansPcgSplineField.h"
#include "../AssetCore/VansAssetObjectRepository.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <iterator>
#include <cmath>

namespace Vans
{
struct VansPcgLayerExecution::State
{
    VansPcgRegion region;
    VansPcgLayer layer;
    std::shared_ptr<const VansPlantTypeAsset> plant;
    VansPcgMaskBinding masks;
    VansPcgDistributionSettings settings;
    VansPcgSurfaceSampler surface;
    std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField;
    std::vector<VansPcgInstanceTileKey> editedTiles;
};
const VansPcgRegion& VansPcgLayerExecution::Region() const {return m_State->region;}
const VansPcgLayer& VansPcgLayerExecution::Layer() const {return m_State->layer;}
std::vector<VansPcgLayerExecution> VansPcgExecutor::Prepare(const VansPcgRecipeAsset& recipe,
    const VansAssetObjectRepository& repository,const VansPcgSurfaceResolver& resolveSurface,
    std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField,std::string& error)
{
    error.clear();const auto diagnostics=ValidatePcgRecipe(recipe,true);
    if(!diagnostics.empty()){error=diagnostics.front();return {};}
    std::vector<VansPcgLayerExecution> executions;std::unordered_set<VansAssetGuid> pixelOwners;
    for(const auto& region:recipe.regions)
    {
        if(!region.enabled)continue;
        VansPcgSurfaceSampler surface;
        for(const auto& layer:region.layers)
        {
            if(!layer.enabled)continue;
            const auto fail=[&](const std::string& detail){error="PCG region '"+region.id+"', layer '"+layer.id+"': "+detail;return std::vector<VansPcgLayerExecution>{};};
            auto state=std::make_shared<VansPcgLayerExecution::State>();
            state->region={region.id,region.name,region.enabled,region.bounds,region.surface,region.seed,region.cellSize,{}};
            state->layer=layer;state->plant=repository.ResolveLatest<VansPlantTypeAsset>(layer.plant);
            if(!state->plant)return fail("plant asset is not available in memory");
            const auto plantErrors=ValidatePlantTypeAsset(*state->plant,true);
            if(!plantErrors.empty())return fail(plantErrors.front());
            if(state->plant->category!=layer.category)return fail("plant category does not match the layer panel");
            std::string detail;
            if(!ResolvePcgMaskBinding(region,layer,repository,true,pixelOwners,state->masks,detail))return fail(detail);
            if(layer.source!=VansPcgSourceMode::Fixed && !surface)
            {
                if(region.surface.kind==VansPcgSurfaceKind::Plane)
                    surface=[height=region.surface.planeHeight](float,float,VansPcgSurfacePoint& point){point.height=height;point.normal={0,1,0};return true;};
                else if(resolveSurface)surface=resolveSurface(region.surface,detail);
                if(!surface || !detail.empty())return fail(detail.empty()?"bound surface is unavailable":detail);
            }
            state->surface=surface;state->splineField=splineField;
            auto& settings=state->settings;static_cast<VansPcgPlacementSettings&>(settings)=layer.placement;
            settings.regionId=region.id;settings.layerId=layer.id;settings.bounds=region.bounds;
            settings.seed=(std::uint64_t(region.seed)<<32)|layer.seed;
            for(const auto& variant:state->plant->variants)settings.variants.push_back({variant.id,variant.weight,variant.footprintRadius});
            for(const auto& item:layer.instanceTiles)if(item.second.editCount)state->editedTiles.push_back(item.first);
            executions.push_back(VansPcgLayerExecution(std::move(state)));
        }
    }
    return executions;
}
VansPcgExecutionResult VansPcgLayerExecution::Generate(const std::optional<VansPcgBounds>& outputBounds) const
{
    VansPcgExecutionResult result;
    const auto fail=[&](const std::string& message){result.error=message;result.layers.clear();return result;};
    if(outputBounds && !outputBounds->IsValid())return fail("Invalid PCG output bounds");
    const auto& region=m_State->region;const auto& layer=m_State->layer;
    const auto& settings=m_State->settings;const auto& density=m_State->masks.density;const auto& exclusion=m_State->masks.exclusion;
    const auto& surface=m_State->surface;const auto& splineField=m_State->splineField;
    const std::string label="PCG region '"+region.id+"', layer '"+layer.id+"': ";
    VansPcgLayerResult output;output.regionId=region.id;output.layerId=layer.id;output.plantGuid=layer.plant;output.plant=m_State->plant;
    // 仅解码输出范围及跨块覆盖涉及的作者 tile；不在配方中保存整层实例数组。
    std::vector<VansPcgAuthoredInstance> fixedRecords,addedRecords;
    std::vector<VansPcgInstanceOverride> edits;
    std::set<VansPcgInstanceTileKey> selected;
    const auto overlaps=[&](const auto& tile){return !outputBounds ||
        (tile.influence.max[0]>outputBounds->min[0] && tile.influence.min[0]<outputBounds->max[0] &&
         tile.influence.max[1]>outputBounds->min[1] && tile.influence.min[1]<outputBounds->max[1]);};
    if(!outputBounds)for(const auto& item:layer.instanceTiles)selected.insert(item.first);
    else if(!layer.instanceTiles.empty())
    {
        const double minX=std::max(double(layer.instanceTiles.begin()->first.x),std::floor(double(outputBounds->min[0])/VansPcgInstanceTileSize));
        const double maxX=std::min(double(layer.instanceTiles.rbegin()->first.x)+1,std::ceil(double(outputBounds->max[0])/VansPcgInstanceTileSize));
        const double minZ=std::max(-MaximumExactPcgCellCoordinate,std::floor(double(outputBounds->min[1])/VansPcgInstanceTileSize));
        const double maxZ=std::min(MaximumExactPcgCellCoordinate+1,std::ceil(double(outputBounds->max[1])/VansPcgInstanceTileSize));
        if(maxX-minX>double(layer.instanceTiles.size())*2)
        {for(const auto& item:layer.instanceTiles)if(overlaps(item.second))selected.insert(item.first);}
        else if(minX<maxX && minZ<maxZ)
            for(auto x=std::int64_t(minX);x<std::int64_t(maxX);++x)
                for(auto it=layer.instanceTiles.lower_bound({x,std::int64_t(minZ)});
                    it!=layer.instanceTiles.end() && it->first.x==x && double(it->first.z)<maxZ;++it)selected.insert(it->first);
        for(const auto& key:m_State->editedTiles)if(overlaps(layer.instanceTiles.at(key)))selected.insert(key);
    }
    for(const auto& key:selected)
    {
        const auto& tile=layer.instanceTiles.at(key);
        VansPcgInstanceTileRecords records;std::string tileError;
        if(!ReadPcgInstanceTile(key,tile,records,tileError))return fail(label+tileError);
        fixedRecords.insert(fixedRecords.end(),std::make_move_iterator(records.fixed.begin()),std::make_move_iterator(records.fixed.end()));
        addedRecords.insert(addedRecords.end(),std::make_move_iterator(records.added.begin()),std::make_move_iterator(records.added.end()));
        edits.insert(edits.end(),std::make_move_iterator(records.edits.begin()),std::make_move_iterator(records.edits.end()));
    }
	VansPcgGenerationResult generated;
	if (layer.source == VansPcgSourceMode::Fixed)
	{
		for (const auto& variant : settings.variants) generated.variantIds.push_back(variant.id);
		std::sort(generated.variantIds.begin(), generated.variantIds.end());
	}
	else
	{

		generated = layer.source == VansPcgSourceMode::Density
			? VansPcgPointGenerator::GenerateDensity(settings, density->mask, exclusion ? &exclusion->mask : nullptr,
				outputBounds.value_or(region.bounds), surface, layer.budget)
			: VansPcgPointGenerator::GenerateCount(settings, density->mask, exclusion ? &exclusion->mask : nullptr,
				layer.targetCount, region.bounds, surface, layer.budget);
		if (!generated) return fail(label + generated.error);
	}
    if(outputBounds && layer.source==VansPcgSourceMode::Density)
    {
        std::unordered_set<std::uint64_t> known;
        for(const auto& point:generated.points)known.insert(point.id);
        std::set<VansPcgInstanceTileKey> anchors;
        for(const auto& edit:edits)if(edit.kind==VansPcgOverrideKind::Transform &&
            !outputBounds->Contains(edit.anchor[0],edit.anchor[2]))
        {VansPcgInstanceTileKey key;if(!PcgInstanceTileKey(edit.anchor,key))return fail(label+"invalid override anchor");anchors.insert(key);}
        for(const auto& key:anchors)
        {
            auto extra=VansPcgPointGenerator::GenerateDensity(settings,density->mask,exclusion?&exclusion->mask:nullptr,
                PcgInstanceTileBounds(key),surface,layer.budget);
            if(!extra)return fail(label+extra.error);
            for(const auto& point:extra.points)if(known.insert(point.id).second)generated.points.push_back(point);
        }
    }
	output.variantIds = std::move(generated.variantIds);
	output.points = std::move(generated.points);
	output.stats = generated.stats;
	const auto addAuthored = [&](const std::vector<VansPcgAuthoredInstance>& instances) {
		for (const auto& instance : instances)
		{
			const auto variant = std::lower_bound(output.variantIds.begin(), output.variantIds.end(), instance.variant);
			if (variant == output.variantIds.end() || *variant != instance.variant) { result.error = "authored instance references an unknown model variant"; return false; }
			if (output.points.size() >= layer.budget.maxInstances) { result.error = "authored instances exceed the hard instance budget"; return false; }
			VansPcgPoint point;
			point.id = VansPcgPointGenerator::AuthoredInstanceId(region.id, layer.id, instance.id);
			point.variantIndex = static_cast<std::uint32_t>(variant - output.variantIds.begin());
			point.position = instance.position;
			point.rotation = instance.rotation;
			point.scale = instance.scale;
			output.points.push_back(std::move(point));
		}
		return true;
	};
	if (layer.source == VansPcgSourceMode::Fixed && !addAuthored(fixedRecords)) return fail(label + result.error);
	const auto maskedFixedCount = layer.source == VansPcgSourceMode::Fixed
		? output.points.size() : 0;
	if (!addAuthored(addedRecords)) return fail(label + result.error);
	std::unordered_map<std::uint64_t, std::size_t> pointIndices;
	if (!edits.empty()) for (std::size_t i = 0; i < output.points.size(); ++i)
		if (!pointIndices.emplace(output.points[i].id, i).second) return fail(label + "stable point identity collision");
	std::unordered_set<std::uint64_t> removed;
	std::unordered_set<std::uint64_t> locked;
	for (const auto& edit : edits)
	{
		std::uint64_t id = 0;
		if (!VansPcgPointGenerator::ReadPointIdText(edit.target, id)) return fail(label + "invalid override identity");
		const auto found = pointIndices.find(id);
		if (edit.kind==VansPcgOverrideKind::Lock) {
			locked.insert(id);
			const auto variant=std::lower_bound(output.variantIds.begin(),output.variantIds.end(),edit.variant);
			if (variant==output.variantIds.end() || *variant!=edit.variant) return fail(label+"locked instance references an unknown variant");
			VansPcgPoint point;point.id=id;point.variantIndex=static_cast<std::uint32_t>(variant-output.variantIds.begin());
			point.position=edit.position;point.rotation=edit.rotation;point.scale=edit.scale;
			if (found!=pointIndices.end()) output.points[found->second]=point;
			else {
				if (output.points.size()>=layer.budget.maxInstances) return fail(label+"locked instances exceed the hard instance budget");
				output.points.push_back(point);
			}
			continue;
		}
		if (found == pointIndices.end()) { output.orphanOverrides.push_back(edit.target); continue; }
		if (edit.kind == VansPcgOverrideKind::Remove) removed.insert(id);
		else
		{
			auto& point = output.points[found->second];
			point.position = edit.position;
			point.rotation = edit.rotation;
			point.scale = edit.scale;
		}
	}
	// Filter the final authored roots; hard-only plans never receive a second density draw.
	// 手工新增及显式 Lock 仍遵守原有的独立编辑语义。
	for (std::size_t i = 0; i < maskedFixedCount; ++i)
	{
		const auto& point = output.points[i];
		if (removed.count(point.id) || locked.count(point.id)) continue;
		++output.stats.candidates;
		if (!VansPcgPointGenerator::PassesMask(layer.placement, density->mask,
			exclusion ? &exclusion->mask : nullptr, point.position[0], point.position[2], point.id,1,
            layer.fixedFilter==VansPcgFixedFilter::HardExclusions))
		{
			removed.insert(point.id);
			++output.stats.maskRejected;
		}
	}
    std::sort(output.points.begin(),output.points.end(),[](const auto& a,const auto& b){return a.id<b.id;});
    if (std::adjacent_find(output.points.begin(),output.points.end(),[](const auto& a,const auto& b){return a.id==b.id;})!=output.points.end())
        return fail(label+"stable point identity collision");
	output.points.erase(std::remove_if(output.points.begin(), output.points.end(), [&](const VansPcgPoint& point) {
        if (removed.count(point.id)) return true;
        // 在最终根部位置叠加派生场，包括固定/手工实例；源 Mask 和作者数据保持不变。
        // 独立稳定随机通道使保留密度为原密度*(1-exclusion)，拖动时不重新抽签。
        if (splineField && splineField->hasVegetationExclusion && region.surface.terrain==splineField->terrainGuid)
        {
            const float exclusion=splineField->SampleVegetationExclusion(point.position[0],point.position[2]);
			const auto hash=PcgMix64(point.id ^ 0x93a9dc78ab1ce745ull);
            const bool hardOnly=layer.source==VansPcgSourceMode::Fixed&&layer.fixedFilter==VansPcgFixedFilter::HardExclusions;
            if (hardOnly?exclusion>=1.f-1.e-6f:double(hash>>11)*(1.0/9007199254740992.0)<exclusion) {++output.stats.maskRejected;return true;}
        }
        return false;
	}), output.points.end());

    if(outputBounds)output.points.erase(std::remove_if(output.points.begin(),output.points.end(),
        [&](const auto& point){return !outputBounds->Contains(point.position[0],point.position[2]);}),output.points.end());
	output.stats.generatedCount = output.points.size();
	result.layers.push_back(std::move(output));
    return result;
}
VansPcgExecutionResult VansPcgExecutor::Generate(const VansPcgRecipeAsset& recipe,
    const VansAssetObjectRepository& repository,const VansPcgSurfaceResolver& resolveSurface,
    const std::optional<VansPcgBounds>& outputBounds,std::shared_ptr<const VansPcgSplineFieldSnapshot> splineField)
{
    VansPcgExecutionResult result;const auto executions=Prepare(recipe,repository,resolveSurface,std::move(splineField),result.error);
    if(!result.error.empty())return result;
    for(const auto& execution:executions)
    {
        auto generated=execution.Generate(outputBounds);
        if(!generated){result.error=std::move(generated.error);result.layers.clear();return result;}
        result.layers.insert(result.layers.end(),std::make_move_iterator(generated.layers.begin()),std::make_move_iterator(generated.layers.end()));
    }
    return result;
}
}
