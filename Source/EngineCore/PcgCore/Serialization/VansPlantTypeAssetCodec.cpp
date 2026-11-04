#include "VansPlantTypeAssetCodec.h"
#include "VansPcgConfigurationFieldCodec.h"

namespace Vans
{
namespace
{
using Value = VansSerializedValue;
using Fields = std::vector<std::pair<std::string, Value>>;
void ReadLodResources(PcgValue::Reader& reader,const std::string& path,VansModelLodAsset& asset,std::string& error)
{
    reader.String("buildKey",asset.buildKey);reader.Vector("centerRadius",asset.centerRadius);
    reader.Vector("sourceBounds",asset.sourceBounds);reader.Float("rootRadiusXZ",asset.rootRadiusXZ);
    const auto* levels=reader.Array("levels");
    if(levels)for(const auto& value:*levels) {
        VansModelLodLevel level;PcgValue::Reader item(&value,path+".levels",error);
        const auto* parts=item.Array("parts");
        if(parts)for(const auto& source:*parts) {
            VansModelLodPart part;PcgValue::Reader p(&source,path+".levels.parts",error);
            p.Reference("model","model",part.model);p.Reference("material","material",part.material);
            p.IntegerField("submesh",part.submesh);p.IntegerField("sourcePart",part.sourcePart);
            p.IntegerField("triangles",part.triangleCount);p.Float("error",part.error);p.Finish();level.parts.push_back(part);
        }
        item.Finish();asset.levels.push_back(std::move(level));
    }
}
Fields WriteLodResources(const VansModelLodAsset& asset)
{
    std::vector<Value> levels;
    for(const auto& level:asset.levels) {
        std::vector<Value> parts;
        for(const auto& p:level.parts)parts.push_back(Value::Object({
            {"model",PcgValue::Reference(p.model,"model")},{"material",PcgValue::Reference(p.material,"material")},
            {"submesh",Value::Int(p.submesh)},{"sourcePart",Value::Int(p.sourcePart)},
            {"triangles",Value::Int(p.triangleCount)},{"error",Value::Float(p.error)}}));
        levels.push_back(Value::Object({{"parts",Value::Array(std::move(parts))}}));
    }
    return {{"buildKey",Value::String(asset.buildKey)},{"centerRadius",PcgValue::Vector(asset.centerRadius)},
        {"sourceBounds",PcgValue::Vector(asset.sourceBounds)},{"rootRadiusXZ",Value::Float(asset.rootRadiusXZ)},
        {"levels",Value::Array(std::move(levels))}};
}
}

bool VansPlantTypeAssetCodec::Decode(const Value& root, VansPlantTypeAsset& asset, std::string& error)
{
	error.clear();
	VansPlantTypeAsset decoded;
	PcgValue::Reader reader(&root, "plant", error);
	reader.String("name", decoded.name);
	reader.EnumField("category", decoded.category, { { "grass", VansPlantCategory::Grass }, { "tree", VansPlantCategory::Tree } });
	auto render = reader.Object("render");
	ReadPcgConfigurationFields(render, decoded.render, VansPlantRenderConfigurationFields,
		decoded.category == VansPlantCategory::Tree);
	render.Finish();
	if (decoded.category == VansPlantCategory::Grass)
	{
		auto grass = reader.Object("grass");
		ReadPcgConfigurationFields(grass, decoded.grass, VansPlantGrassConfigurationFields, false);
		grass.Finish();
	}
	const auto* variants = reader.Array("variants");
	if (variants) for (std::size_t index = 0; index < variants->size(); ++index)
	{
		VansPlantVariant variant;variant.lodSettings=DefaultPlantModelLodSettings(decoded.category);
		const std::string path = "plant.variants[" + std::to_string(index) + "]";
		PcgValue::Reader item(&(*variants)[index], path, error);
		item.String("id", variant.id);
		item.String("name", variant.name);
		item.EnumField("geometry", variant.geometry, { { "unassigned", VansPlantGeometry::Unassigned },
			{ "mesh", VansPlantGeometry::Mesh }, { "proceduralBlade", VansPlantGeometry::ProceduralBlade } });
		item.Float("weight", variant.weight);
		item.Float("footprintRadius", variant.footprintRadius);
		item.Float("cullingRadius", variant.cullingRadius);
		item.Float("bladeWidth", variant.bladeWidth);
		item.Vector("offset", variant.offset);
		item.Vector("rotation", variant.rotation);
		item.Vector("scale", variant.scale);
		if (const auto* value = item.OptionalField("collision"))
		{
			VansPlantCollisionPrototype collision;
			PcgValue::Reader prototype(value, path + ".collision", error);
			prototype.Reference("mesh", "model", collision.mesh);
			prototype.String("layer", collision.layer);
			prototype.Finish(); variant.collision = std::move(collision);
		}
		const auto* parts = item.Array("parts");
		if (parts) for (std::size_t partIndex = 0; partIndex < parts->size(); ++partIndex)
		{
			VansPlantPart part;
			PcgValue::Reader partReader(&(*parts)[partIndex], path + ".parts[" + std::to_string(partIndex) + "]", error);
			partReader.String("id", part.id);
			partReader.EnumField("kind", part.kind, { { "surface", VansPlantPartKind::Surface },
				{ "trunk", VansPlantPartKind::Trunk }, { "leaves", VansPlantPartKind::Leaves } });
			partReader.Reference("mesh", "model", part.mesh);
			partReader.IntegerField("submesh", part.submesh);
			partReader.Reference("material", "material", part.material);
			partReader.Finish();
			variant.parts.push_back(std::move(part));
		}

        if(decoded.category==VansPlantCategory::Tree||variant.geometry==VansPlantGeometry::Mesh) {
            auto lod=item.Object("lod");
            lod.FloatVector("ratios",variant.lodSettings.ratios,MinimumModelLodLevelCount,MaximumModelLodLevelCount);
            lod.Float("maximumError",variant.lodSettings.maximumError);
            ReadLodResources(lod,path+".lod",variant.lod,error);lod.Finish();
        }
        if(decoded.category==VansPlantCategory::Tree) {
            if(const auto* value=item.OptionalField("giProxy")) {
                PcgValue::Reader proxy(value,path+".giProxy",error);
                ReadLodResources(proxy,path+".giProxy",variant.giProxy,error);proxy.Finish();
            }
            if(const auto* value=item.OptionalField("shadowProxy")) {
                PcgValue::Reader proxy(value,path+".shadowProxy",error);
                ReadLodResources(proxy,path+".shadowProxy",variant.shadowProxy,error);proxy.Finish();
            }
            if(const auto* value=item.OptionalField("billboard")) {
                VansPlantBillboardAsset b;PcgValue::Reader billboard(value,path+".billboard",error);
                billboard.String("buildKey",b.buildKey);billboard.Reference("model","model",b.model);
                billboard.Reference("material","material",b.material);billboard.IntegerField("resolution",b.resolution);
                billboard.Reference("visibilityPositive","texture",b.visibilityPositive);
                billboard.Reference("visibilityNegative","texture",b.visibilityNegative);
                billboard.IntegerField("azimuths",b.layout[0]);billboard.IntegerField("elevations",b.layout[1]);
                billboard.IntegerField("columns",b.layout[2]);billboard.IntegerField("rows",b.layout[3]);
                billboard.Vector("anchorRadius",b.anchorRadius);billboard.Finish();variant.billboard=std::move(b);
            }
        }
		item.Finish();
		decoded.variants.push_back(std::move(variant));
	}
	if (!reader.Finish()) return false;
	const auto errors = ValidatePlantTypeAsset(decoded, false);
	if (!errors.empty()) { error = errors.front(); return false; }
	asset = std::move(decoded);
	return true;
}

bool VansPlantTypeAssetCodec::Encode(const VansPlantTypeAsset& asset, Value& root, std::string& error)
{
	error.clear();
	const auto errors = ValidatePlantTypeAsset(asset, false);
	if (!errors.empty()) { error = errors.front(); return false; }
	std::vector<Value> variants;
	for (const auto& variant : asset.variants)
	{
		std::vector<Value> parts;
		for (const auto& part : variant.parts)
			parts.push_back(Value::Object({
				{ "id", Value::String(part.id) },
				{ "kind", Value::String(part.kind == VansPlantPartKind::Trunk ? "trunk" : part.kind == VansPlantPartKind::Leaves ? "leaves" : "surface") },
				{ "mesh", PcgValue::Reference(part.mesh, "model") }, { "submesh", Value::Int(part.submesh) },
				{ "material", PcgValue::Reference(part.material, "material") }
			}));
		variants.push_back(Value::Object({
			{ "id", Value::String(variant.id) }, { "name", Value::String(variant.name) },
			{ "geometry", Value::String(variant.geometry == VansPlantGeometry::Mesh ? "mesh" :
				variant.geometry == VansPlantGeometry::ProceduralBlade ? "proceduralBlade" : "unassigned") },
			{ "weight", Value::Float(variant.weight) }, { "footprintRadius", Value::Float(variant.footprintRadius) },
			{ "cullingRadius", Value::Float(variant.cullingRadius) }, { "bladeWidth", Value::Float(variant.bladeWidth) },
			{ "offset", PcgValue::Vector(variant.offset) }, { "rotation", PcgValue::Vector(variant.rotation) },
			{ "scale", PcgValue::Vector(variant.scale) }, { "parts", Value::Array(std::move(parts)) }
		}));
        if (variant.collision) variants.back().objectFields.emplace_back("collision", Value::Object({
            {"mesh", PcgValue::Reference(variant.collision->mesh, "model")},
            {"layer", Value::String(variant.collision->layer)}}));
        if(asset.category==VansPlantCategory::Tree||variant.geometry==VansPlantGeometry::Mesh) {
            auto lod=WriteLodResources(variant.lod);
            lod.emplace_back("ratios",PcgValue::FloatVector(variant.lodSettings.ratios));
            lod.emplace_back("maximumError",Value::Float(variant.lodSettings.maximumError));
            variants.back().objectFields.emplace_back("lod",Value::Object(std::move(lod)));
        }
        if(asset.category==VansPlantCategory::Tree) {
            variants.back().objectFields.emplace_back("giProxy",Value::Object(WriteLodResources(variant.giProxy)));
            variants.back().objectFields.emplace_back("shadowProxy",Value::Object(WriteLodResources(variant.shadowProxy)));
            if(variant.billboard) {
                const auto& b=*variant.billboard;
                variants.back().objectFields.emplace_back("billboard",Value::Object({
                    {"buildKey",Value::String(b.buildKey)},{"model",PcgValue::Reference(b.model,"model")},
                    {"material",PcgValue::Reference(b.material,"material")},{"resolution",Value::Int(b.resolution)},
                    {"visibilityPositive",PcgValue::Reference(b.visibilityPositive,"texture")},
                    {"visibilityNegative",PcgValue::Reference(b.visibilityNegative,"texture")},
                    {"azimuths",Value::Int(b.layout[0])},{"elevations",Value::Int(b.layout[1])},
                    {"columns",Value::Int(b.layout[2])},{"rows",Value::Int(b.layout[3])},
                    {"anchorRadius",PcgValue::Vector(b.anchorRadius)}}));
            }
        }

	}
	Fields render;
	WritePcgConfigurationFields(render, asset.render, VansPlantRenderConfigurationFields,
		asset.category == VansPlantCategory::Tree);
	Fields fields{
		{ "name", Value::String(asset.name) }, { "category", Value::String(asset.category == VansPlantCategory::Grass ? "grass" : "tree") },
		{ "variants", Value::Array(std::move(variants)) },
		{ "render", Value::Object(std::move(render)) }
	};
	if (asset.category == VansPlantCategory::Grass)
	{
		Fields grass;
		WritePcgConfigurationFields(grass, asset.grass, VansPlantGrassConfigurationFields, false);
		fields.emplace_back("grass", Value::Object(std::move(grass)));
	}
	root = Value::Object(std::move(fields));
	return true;
}
}
