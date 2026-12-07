#include "VansPcgRecipeCodec.h"
#include "VansPcgConfigurationFieldCodec.h"

namespace Vans
{
namespace
{
using Value = VansSerializedValue;
using Fields = std::vector<std::pair<std::string, Value>>;

bool IsDigest(const std::string& text)
{
    std::uint64_t digest=0;
    return VansPcgPointGenerator::ReadPointIdText(text,digest) && VansPcgPointGenerator::PointIdText(digest)==text;
}

bool IsFixedGrass(const VansPcgLayer& layer,const VansPcgInstanceTile& tile)
{
    return layer.category==VansPlantCategory::Grass && tile.fixedCount && !tile.addedCount && !tile.editCount;
}

// One container digest per group, then [x,z,block,fixedCount] for each fixed grass tile.
bool DecodeFixedGrassGroup(const Value& value,VansPcgLayer& layer,std::string& error)
{
    const auto& group=value.arrayItems;
    if(layer.category!=VansPlantCategory::Grass || group.size()!=2 || group[0].kind!=Value::Kind::String ||
        !IsDigest(group[0].stringValue) || group[1].kind!=Value::Kind::Array || group[1].arrayItems.empty())
    {error="Invalid fixed grass tile group in "+layer.id;return false;}
    for(const auto& item:group[1].arrayItems)
    {
        const auto& row=item.arrayItems;
        if(item.kind!=Value::Kind::Array || row.size()!=4 || row[0].kind!=Value::Kind::Int || row[1].kind!=Value::Kind::Int ||
            row[2].kind!=Value::Kind::String || row[3].kind!=Value::Kind::Int || row[3].intValue<=0 ||
            row[3].intValue>std::numeric_limits<std::uint32_t>::max())
        {error="Invalid fixed grass tile row in "+layer.id;return false;}
        VansPcgInstanceTileKey key{row[0].intValue,row[1].intValue};
        VansPcgInstanceTile tile;
        tile.content=row[2].stringValue;
        tile.container=group[0].stringValue;
        tile.fixedCount=static_cast<std::uint32_t>(row[3].intValue);
        tile.influence=PcgInstanceTileBounds(key);
        if(!layer.instanceTiles.emplace(key,std::move(tile)).second)
        {error="Duplicate fixed grass tile in "+layer.id;return false;}
    }
    return true;
}
}

bool VansPcgRecipeCodec::Decode(const Value& root, VansPcgRecipeAsset& recipe, std::string& error)
{
	error.clear();
	VansPcgRecipeAsset decoded;
	PcgValue::Reader reader(&root, "pcg", error);
	reader.String("name", decoded.name);
	const auto* regions = reader.Array("regions");
	if (regions) for (std::size_t r = 0; r < regions->size(); ++r)
	{
		VansPcgRegion region;
		const auto regionPath = "pcg.regions[" + std::to_string(r) + "]";
		PcgValue::Reader item(&(*regions)[r], regionPath, error);
		item.String("id", region.id);
		item.String("name", region.name);
		item.Bool("enabled", region.enabled);
		item.IntegerField("seed", region.seed);
		item.Float("cellSize", region.cellSize);
		auto bounds = item.Object("bounds");
		bounds.Vector("min", region.bounds.min);
		bounds.Vector("max", region.bounds.max);
		bounds.Finish();
		auto surface = item.Object("surface");
		surface.EnumField("kind", region.surface.kind, { { "unassigned", VansPcgSurfaceKind::Unassigned },
			{ "plane", VansPcgSurfaceKind::Plane }, { "terrain", VansPcgSurfaceKind::Terrain } });
		surface.Float("planeHeight", region.surface.planeHeight);
		surface.Reference("terrain", "terrain", region.surface.terrain);
		surface.Finish();
		const auto* layers = item.Array("layers");
		if (layers) for (std::size_t l = 0; l < layers->size(); ++l)
		{
			VansPcgLayer layer;
			const auto layerPath = regionPath + ".layers[" + std::to_string(l) + "]";
			PcgValue::Reader layerReader(&(*layers)[l], layerPath, error);
			layerReader.String("id", layer.id);
			layerReader.String("name", layer.name);
			layerReader.EnumField("category", layer.category, { { "grass", VansPlantCategory::Grass }, { "tree", VansPlantCategory::Tree } });
			layerReader.Bool("enabled", layer.enabled);
			layerReader.Bool("locked", layer.locked);
			layerReader.Reference("plant", "plantType", layer.plant);
			layerReader.Reference("densityMask", "pcgMask", layer.densityMask);
			layerReader.Reference("exclusionMask", "pcgMask", layer.exclusionMask);
			layerReader.IntegerField("seed", layer.seed);
			layerReader.EnumField("source", layer.source, { { "density", VansPcgSourceMode::Density },
				{ "count", VansPcgSourceMode::Count }, { "fixed", VansPcgSourceMode::Fixed } });
            layerReader.OptionalEnumField("fixedFilter",layer.fixedFilter,{{"coverage",VansPcgFixedFilter::Coverage},{"hardExclusions",VansPcgFixedFilter::HardExclusions}});
			if (layer.category == VansPlantCategory::Tree) layerReader.IntegerField("targetCount", layer.targetCount);
			auto budget = layerReader.Object("budget");
			budget.IntegerField("maxCandidates", layer.budget.maxCandidates);
			budget.IntegerField("maxInstances", layer.budget.maxInstances);
			budget.Finish();
			auto placement = layerReader.Object("placement");
			ReadPcgConfigurationFields(placement, layer.placement, VansPcgPlacementConfigurationFields, false);
			placement.Finish();
            const auto* tiles=layerReader.Array("tiles");
            if(tiles) for(const auto& value:*tiles)
            {
                if(value.kind==Value::Kind::Array)
                {
                    if(!DecodeFixedGrassGroup(value,layer,error))return false;
                    continue;
                }
                VansPcgInstanceTileKey key;VansPcgInstanceTile tile;
                PcgValue::Reader entry(&value,layerPath+".tiles",error);
                entry.IntegerField("x",key.x);entry.IntegerField("z",key.z);
                entry.String("content",tile.content);entry.String("container",tile.container);
                if(!IsDigest(tile.container)){error="Invalid PCG tile container digest";return false;}
                entry.IntegerField("fixedCount",tile.fixedCount);entry.IntegerField("addedCount",tile.addedCount);entry.IntegerField("editCount",tile.editCount);
                auto influence=entry.Object("influence");influence.Vector("min",tile.influence.min);influence.Vector("max",tile.influence.max);influence.Finish();
                if(!entry.Finish())return false;
                if(IsFixedGrass(layer,tile)){error=layerPath+" fixed grass requires a grouped tile directory";return false;}
                if(!layer.instanceTiles.emplace(key,std::move(tile)).second){error=layerPath+" has duplicate instance tiles";return false;}
            }
			layerReader.Finish();
			region.layers.push_back(std::move(layer));
		}
		item.Finish();
		decoded.regions.push_back(std::move(region));
	}
	if (!reader.Finish()) return false;
	const auto diagnostics = ValidatePcgRecipe(decoded, false);
	if (!diagnostics.empty()) { error = diagnostics.front(); return false; }
	recipe = std::move(decoded);
	return true;
}

bool VansPcgRecipeCodec::Encode(const VansPcgRecipeAsset& source, Value& root, std::string& error)
{
	error.clear();
    auto recipe=source;std::vector<VansPcgTileContainer> containers;
    if(!PackPcgInstanceTiles(recipe,containers,false,error))return false;
	const auto diagnostics = ValidatePcgRecipe(recipe, false);
	if (!diagnostics.empty()) { error = diagnostics.front(); return false; }
	std::vector<Value> regions;
	for (const auto& region : recipe.regions)
	{
		std::vector<Value> layers;
		for (const auto& layer : region.layers)
		{
			Fields placement;
			WritePcgConfigurationFields(placement, layer.placement, VansPcgPlacementConfigurationFields, false);
            std::vector<Value> tiles;
            std::map<std::string,std::vector<Value>> grassGroups;
            for(const auto& [key,tile]:layer.instanceTiles)
            {
                if(IsFixedGrass(layer,tile))
                {
                    if(!(tile.influence==PcgInstanceTileBounds(key))){error="Invalid fixed grass tile influence";return false;}
                    grassGroups[tile.container].push_back(Value::Array({Value::Int(key.x),Value::Int(key.z),
                        Value::String(tile.content),Value::Int(tile.fixedCount)}));
                    continue;
                }
                tiles.push_back(Value::Object({{"x",Value::Int(key.x)},{"z",Value::Int(key.z)},
                    {"content",Value::String(tile.content)},{"container",Value::String(tile.container)},{"fixedCount",Value::Int(tile.fixedCount)},
                    {"addedCount",Value::Int(tile.addedCount)},{"editCount",Value::Int(tile.editCount)},
                    {"influence",Value::Object({{"min",PcgValue::Vector(tile.influence.min)},{"max",PcgValue::Vector(tile.influence.max)}})}}));
            }
            for(auto& group:grassGroups)
            {
                std::vector<Value> fields;
                fields.push_back(Value::String(group.first));
                fields.push_back(Value::Array(std::move(group.second)));
                tiles.push_back(Value::Array(std::move(fields)));
            }
			Fields layerFields{
				{ "id", Value::String(layer.id) }, { "name", Value::String(layer.name) },
				{ "category", Value::String(layer.category == VansPlantCategory::Grass ? "grass" : "tree") },
				{ "enabled", Value::Bool(layer.enabled) }, { "locked", Value::Bool(layer.locked) },
				{ "plant", PcgValue::Reference(layer.plant, "plantType") }, { "densityMask", PcgValue::Reference(layer.densityMask, "pcgMask") },
				{ "exclusionMask", PcgValue::Reference(layer.exclusionMask, "pcgMask") }, { "seed", Value::Int(layer.seed) },
				{ "source", Value::String(layer.source == VansPcgSourceMode::Density ? "density" : layer.source == VansPcgSourceMode::Count ? "count" : "fixed") },
                {"fixedFilter",Value::String(layer.fixedFilter==VansPcgFixedFilter::Coverage?"coverage":"hardExclusions")},
				{ "placement", Value::Object(std::move(placement)) },
				{ "budget", Value::Object({ { "maxCandidates", Value::Int(layer.budget.maxCandidates) }, { "maxInstances", Value::Int(layer.budget.maxInstances) } }) },
				{ "tiles", Value::Array(std::move(tiles)) }
			};
			if (layer.category == VansPlantCategory::Tree) layerFields.emplace_back("targetCount", Value::Int(layer.targetCount));
			layers.push_back(Value::Object(std::move(layerFields)));
		}
		regions.push_back(Value::Object({
			{ "id", Value::String(region.id) }, { "name", Value::String(region.name) }, { "enabled", Value::Bool(region.enabled) },
			{ "seed", Value::Int(region.seed) }, { "cellSize", Value::Float(region.cellSize) },
			{ "bounds", Value::Object({ { "min", PcgValue::Vector(region.bounds.min) }, { "max", PcgValue::Vector(region.bounds.max) } }) },
			{ "surface", Value::Object({ { "kind", Value::String(region.surface.kind == VansPcgSurfaceKind::Plane ? "plane" :
				region.surface.kind == VansPcgSurfaceKind::Terrain ? "terrain" : "unassigned") },
				{ "planeHeight", Value::Float(region.surface.planeHeight) }, { "terrain", PcgValue::Reference(region.surface.terrain, "terrain") } }) },
			{ "layers", Value::Array(std::move(layers)) }
		}));
	}
	root = Value::Object({ { "name", Value::String(recipe.name) }, { "regions", Value::Array(std::move(regions)) } });
	return true;
}
}
