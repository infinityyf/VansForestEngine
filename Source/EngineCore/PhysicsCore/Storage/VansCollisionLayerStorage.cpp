#include "VansCollisionLayerStorage.h"

#include "../Serialization/VansCollisionLayerJsonCodec.h"
#include "../VansCollisionLayerConfig.h"
#include "../../AssetCore/Storage/VansJsonFileStorage.h"

#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansFileFingerprint.h"

#include <nlohmann/json.hpp>

namespace VansEngine
{
	VansCollisionLayerLoadStatus VansCollisionLayerStorage::Load(
		const std::string& path,
		VansCollisionLayerConfig& config,
		std::string& error,
		Vans::VansFileReadSnapshot* snapshot)
	{
		if (snapshot)
			*snapshot = {};
		Vans::VansReadFileLease file;
		if (const auto open = Vans::VansOpenRead(path, file))
		{
			Vans::VansIOAudit::Record(Vans::VansIOAudit::CurrentContext(), Vans::VansIOOperation::Read, path, false);
			error = open.Message();
			if (open.code != Vans::VansIOErrorCode::NotFound)
				return VansCollisionLayerLoadStatus::ReadFailed;
			if (snapshot)
				snapshot->state = Vans::VansFileReadSnapshot::State::Missing;
			return VansCollisionLayerLoadStatus::Missing;
		}
		nlohmann::json root;
		if (!Vans::VansJsonFileStorage::Read(file, path, root, error, snapshot))
			return VansCollisionLayerLoadStatus::ReadFailed;

		if (!VansCollisionLayerJsonCodec::Decode(root, config, error))
		{
			return VansCollisionLayerLoadStatus::DecodeFailed;
		}

		return VansCollisionLayerLoadStatus::Loaded;
	}

	bool VansCollisionLayerStorage::SaveAtomic(
		const std::string& path,
		const VansCollisionLayerConfig& config,
		std::string& error)
	{
		return Vans::VansJsonFileStorage::WriteAtomic(
			path, VansCollisionLayerJsonCodec::Encode(config), error);
	}
}
