#pragma once

#include <string>

namespace Vans { struct VansFileReadSnapshot; }

namespace VansEngine
{
	struct VansCollisionLayerConfig;

	enum class VansCollisionLayerLoadStatus
	{
		Loaded,
		Missing,
		ReadFailed,
		DecodeFailed
	};

	class VansCollisionLayerStorage
	{
	public:
		static VansCollisionLayerLoadStatus Load(
			const std::string& path,
			VansCollisionLayerConfig& config,
			std::string& error,
			Vans::VansFileReadSnapshot* snapshot = nullptr);
		static bool SaveAtomic(
			const std::string& path,
			const VansCollisionLayerConfig& config,
			std::string& error);
	};
}
