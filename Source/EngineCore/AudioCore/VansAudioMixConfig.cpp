#include "VansAudioMixConfig.h"

#include "Serialization/VansAudioMixConfigJsonCodec.h"
#include "../AssetCore/Storage/VansJsonFileStorage.h"

#include <nlohmann/json.hpp>

namespace VansEngine
{
bool VansAudioMixConfigStorage::Load(
	const std::filesystem::path& path,
	VansAudioMixConfig& config,
	std::string& error,
	Vans::VansFileReadSnapshot* snapshot)
{
	nlohmann::json root;
	if (!Vans::VansJsonFileStorage::Read(path, root, error, snapshot))
		return false;
	if (!VansAudioMixConfigJsonCodec::Decode(root, config, error))
	{
		error = "Cannot decode audio mix config '" + path.string() + "': " + error;
		return false;
	}
	return true;
}

bool VansAudioMixConfigStorage::SaveAtomic(
	const std::filesystem::path& path,
	const VansAudioMixConfig& config,
	std::string& error)
{
	return Vans::VansJsonFileStorage::WriteAtomic(
		path, VansAudioMixConfigJsonCodec::Encode(config), error);
}
}
