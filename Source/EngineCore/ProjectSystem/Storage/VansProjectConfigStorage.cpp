#include "VansProjectConfigStorage.h"

#include "../Serialization/VansProjectConfigJsonCodec.h"
#include "../VansProjectConfig.h"
#include "../../AssetCore/Storage/VansJsonFileStorage.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>

namespace Vans
{
	bool VansProjectConfigStorage::LoadProjectConfig(
		const std::string& filePath,
		VansProjectConfig& config,
		std::string& error,
		VansFileReadSnapshot* snapshot)
	{
		nlohmann::json root;
		if (!VansJsonFileStorage::Read(filePath, root, error, snapshot))
		{
			error = "Cannot read: " + filePath + " (" + error + ")";
			return false;
		}
		return VansProjectConfigJsonCodec::DecodeProjectConfig(root, config, error);
	}

	bool VansProjectConfigStorage::SaveProjectConfig(
		const std::string& filePath,
		const VansProjectConfig& config,
		std::string& error)
	{
		const nlohmann::json root = VansProjectConfigJsonCodec::EncodeProjectConfig(config);
		if (VansJsonFileStorage::WriteAtomic(filePath, root, error))
			return true;
		error = "Cannot write: " + filePath + " (" + error + ")";
		return false;
	}

	bool VansProjectConfigStorage::RefreshRecentProjects(
		const std::filesystem::path& file,
		std::vector<RecentProjectEntry>& entries,
		std::string& error,
		const RecentProjectEntry* opened)
	{
		entries.clear();
		nlohmann::json root;
		VansFileReadSnapshot snapshot;
		if (VansJsonFileStorage::Read(file, root, error, &snapshot))
		{
			if (!VansProjectConfigJsonCodec::DecodeRecentProjects(root, entries, error))
				return false;
		}
		else
		{
			if (snapshot.state != VansFileReadSnapshot::State::Missing)
				return false;
			error.clear();
			if (!opened) return true;
		}
		const auto oldSize = entries.size();
		entries.erase(std::remove_if(entries.begin(), entries.end(),
			[opened](const RecentProjectEntry& entry)
			{
				if (entry.path.empty() || (opened && entry.path == opened->path)) return true;
				std::error_code statusError;
				const auto status = std::filesystem::status(
					std::filesystem::u8path(entry.path) / "ForestProject.json", statusError);
				// 权限/临时 I/O 失败不能当作已删除；只移除已确认不存在的项目。
				if (statusError)
					return statusError == std::errc::no_such_file_or_directory ||
						statusError == std::errc::not_a_directory;
				return !std::filesystem::is_regular_file(status);
			}), entries.end());
		if (!opened && entries.size() == oldSize)
			return true;
		if (opened)
		{
			constexpr std::size_t limit = 20;
			entries.insert(entries.begin(), *opened);
			if (entries.size() > limit) entries.resize(limit);
			root["maxRecentCount"] = limit;
		}
		root["recentProjects"] = VansProjectConfigJsonCodec::EncodeRecentProjects(entries);
		return VansJsonFileStorage::WriteAtomic(file, root, error, &snapshot);
	}
}
