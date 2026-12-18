#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Vans
{
	struct VansFileReadSnapshot;
	struct RecentProjectEntry;
	struct VansProjectConfig;

	class VansProjectConfigStorage
	{
	public:
		static bool LoadProjectConfig(
			const std::string& filePath,
			VansProjectConfig& config,
			std::string& error,
			VansFileReadSnapshot* snapshot = nullptr);

		static bool SaveProjectConfig(
			const std::string& filePath,
			const VansProjectConfig& config,
			std::string& error);

		static bool RefreshRecentProjects(
			const std::filesystem::path& file,
			std::vector<RecentProjectEntry>& entries,
			std::string& error,
			const RecentProjectEntry* opened = nullptr);
	};
}
