#pragma once

#include "VansSceneResourcePlan.h"
#include "../IOCore/VansReadFile.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace Vans
{
struct VansAssetRecord;
struct VansPackagedAssetIndexRecord
{
	std::string guid;
	std::string type;
	std::string authoringPath;
	std::string artifactPath;
	std::string metaPath;
	std::string artifactFormat;
	std::uint64_t sourceHash = 0;
	std::uint64_t metaHash = 0;
	bool missing = false;
};

struct VansPackagedResourcePlan
{
	VansSceneResourceBuildPlan resourcePlan;
	std::map<std::string, std::string> runtimeAssetBindings;
	std::vector<VansPackagedAssetIndexRecord> assetIndex;
	VansDirectoryMount contentMount;
};

class VansPackagedResourcePlanIO
{
public:
    static bool PrepareRuntime(VansPackagedResourcePlan& plan, std::vector<VansAssetRecord>& records,
        std::string& error);
	static const char* DefaultRelativePath();

	static bool Save(
		const std::filesystem::path& path,
		const VansPackagedResourcePlan& plan,
		const std::filesystem::path& sourceContentRoot,
		std::string& error);

	static bool Load(
		const std::filesystem::path& entry,
		const VansDirectoryMount& contentMount,
		VansPackagedResourcePlan& outPlan,
		std::string& error);
};
}
