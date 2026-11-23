#pragma once

#include "../AssetCore/VansAssetDatabase.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Vans
{
class VansAssetObjectRepository;
class VansProjectSettings;
struct VansGAFProjectConfiguration;

using VansSceneAssetRecordResolver = std::function<std::optional<VansAssetRecord>(VansAssetGuid)>;

struct VansSceneProjectIdentity
{
	const VansAssetObjectRepository* repository = nullptr;
	std::uint64_t generation = 0;

	bool operator==(const VansSceneProjectIdentity& other) const
	{
		return repository == other.repository && generation == other.generation;
	}
	bool operator!=(const VansSceneProjectIdentity& other) const { return !(*this == other); }
};

// A borrowed main-thread view of the project mounted for this scene operation.
struct VansSceneProjectContext
{
	std::string root;
	std::uint64_t generation;
	const VansAssetObjectRepository& repository;
	const VansProjectSettings& settings;
	const VansGAFProjectConfiguration* gameplayConfiguration;
	VansSceneAssetRecordResolver findAssetRecord;
	std::function<std::vector<VansAssetRecord>()> enumerateAssetRecords;
	const std::uint64_t* currentGeneration = nullptr;

	bool IsCurrent() const { return !currentGeneration || *currentGeneration == generation; }
	VansSceneProjectIdentity Identity() const { return {&repository, generation}; }
};
}

