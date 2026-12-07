#include "VansVegetationConfigStorage.h"
#include "../../PcgCore/Storage/VansPcgInstanceTileStorage.h"

#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/Storage/VansJsonFileStorage.h"
#include "../../AssetCore/Storage/VansFileStorage.h"

#include <nlohmann/json.hpp>

namespace Vans
{
bool VansVegetationConfigStorage::Load(
	const std::filesystem::path& path,
	VansVegetationConfigAsset& asset,
	std::string& error)
{
	nlohmann::ordered_json root;
	if (!VansJsonFileStorage::Read(path, root, error))
	{
		error = "Cannot read vegetation configuration " + path.string() + ": " + error;
		return false;
	}
	if (!VansVegetationConfigCodec::Decode(
		DecodeSerializedValueJson(root), asset, error))
	{
		error = "Invalid vegetation configuration " + path.string() + ": " + error;
		return false;
	}
	return VansPcgInstanceTileStorage::Load(path,asset.config,error);
}

bool VansVegetationConfigStorage::SaveAtomic(
	const std::filesystem::path& path,
	const VansPcgRecipeAsset& source,
	std::string& error)
{
    auto config=source;std::vector<VansPcgTileContainer> containers;
    if(!PackPcgInstanceTiles(config,containers,true,error))return false;
	VansSerializedValue serialized;
	if (!VansVegetationConfigCodec::Encode(config, serialized, error))
		return false;
	const nlohmann::ordered_json root =
		EncodeSerializedValueJson<nlohmann::ordered_json>(serialized);
	std::vector<VansStagedFile> files;
    VansStagedFileTransaction transaction;
    const bool ready=VansPcgInstanceTileStorage::Stage(path,config,files,error);
    for(auto& file:files)transaction.Add(std::move(file));
    if(!ready)return false;
    VansStagedFile manifest;
    if(!VansFileStorage::StageWriteBytes(path,root.dump(),manifest,error))return false;
    transaction.Add(std::move(manifest));
    if(!transaction.Publish(error))return false;
    return VansPcgInstanceTileStorage::Prune(path,config,error);
}
}
