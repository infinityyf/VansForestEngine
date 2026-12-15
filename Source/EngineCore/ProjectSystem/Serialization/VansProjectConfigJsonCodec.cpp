#include "VansProjectConfigJsonCodec.h"

#include "../VansProjectConfig.h"
#include "../VansProjectConfigValidator.h"
#include "../../PluginCore/VansPluginHost.h"

#include <nlohmann/json.hpp>

#include <utility>

namespace Vans
{
	bool VansProjectConfigJsonCodec::DecodeProjectConfig(
		const nlohmann::json& root,
		VansProjectConfig& config,
		std::string& error)
	{
		error.clear();
		try
		{
			config.projectName = root.value("projectName", "");
			config.engineVersion = root.value("engineVersion", "0.1.0");
			config.createdAt = root.value("createdAt", "");
			config.defaultScene = root.value("defaultScene", "Scenes/MainScene.json");

			config.assetsRoot = "Assets";
			config.importedArtifactRoot = "Library/Artifacts";
			config.packaging = {};
			if (root.contains("packaging"))
			{
				const auto& settings = root.at("packaging");
				if (!settings.is_object())
				{
					error = "/packaging must be an object";
					return false;
				}
				for (auto it = settings.begin(); it != settings.end(); ++it)
				{
					if (it.key() == "zstdLevel" && it->is_number_integer() &&
						*it >= 1 && *it <= VansPackageSettings::MaxZstdLevel)
						config.packaging.zstdLevel = it->get<int>();
					else if (it.key() == "losslessWav" && it->is_boolean())
						config.packaging.losslessWav = it->get<bool>();
					else if (it.key() == "runtimeProfile" && (*it == "full" || *it == "compact"))
						config.packaging.runtimeProfile = *it == "compact" ?
							VansRuntimeProfile::Compact : VansRuntimeProfile::Full;
					else
					{
						error = "Invalid /packaging/" + it.key() +
							" (expected zstdLevel 1..19, losslessWav boolean or runtimeProfile full/compact)";
						return false;
					}
				}
			}
			config.runtimeAssetBindings.clear();
			if (root.contains("assetDatabase") && root["assetDatabase"].is_object())
			{
				const nlohmann::json& database = root["assetDatabase"];
				if (database.contains("metaExtension"))
				{
					error = "assetDatabase.metaExtension was removed; asset metadata uses the fixed .meta suffix";
					return false;
				}
				config.assetsRoot = database.value("assetsRoot", "Assets");
				config.importedArtifactRoot = database.value("importedArtifactRoot", "Library/Artifacts");
			}

			if (root.contains("runtimeAssetBindings") && root["runtimeAssetBindings"].is_object())
			{
				for (const auto& item : root["runtimeAssetBindings"].items())
				{
					if (item.value().is_string())
						config.runtimeAssetBindings[item.key()] = item.value().get<std::string>();
				}
			}

			config.renderSettings = root.at("renderSettings").get<std::string>();
			config.physicsSettings = root.at("physicsSettings").get<std::string>();
			config.navigationSettings = root.at("navigationSettings").get<std::string>();
			config.audioSettings = root.at("audioSettings").get<std::string>();
			config.collisionLayerSettings =
				root.at("collisionLayerSettings").get<std::string>();

			config.assetDirectories.clear();
			if (root.contains("assetDirectories") && root["assetDirectories"].is_object())
			{
				for (const auto& item : root["assetDirectories"].items())
					config.assetDirectories[item.key()] = item.value().get<std::string>();
			}

			config.plugins = root.value("plugins", std::vector<std::string>{});
			if (!VansPluginHost::ValidateIds(config.plugins, error))
				return false;
			config.scriptSearchPaths.clear();
			if (root.contains("scriptSearchPaths"))
			{
				const auto& paths = root.at("scriptSearchPaths");
				if (!paths.is_array())
				{
					error = "/scriptSearchPaths must be an array";
					return false;
				}
				for (const auto& value : paths)
					config.scriptSearchPaths.push_back(value.get<std::string>());
			}
			if (!VansProjectConfigValidator::NormalizeScriptSearchPaths(config.scriptSearchPaths, error))
				return false;
		}
		catch (const nlohmann::json::exception& exception)
		{
			error = std::string("JSON parse error: ") + exception.what();
			return false;
		}

		return true;
	}

	nlohmann::json VansProjectConfigJsonCodec::EncodeProjectConfig(const VansProjectConfig& config)
	{
		nlohmann::json root;
		root["projectName"] = config.projectName;
		root["engineVersion"] = config.engineVersion;
		root["createdAt"] = config.createdAt;
		root["defaultScene"] = config.defaultScene;
		root["assetDatabase"] = {
			{ "assetsRoot", config.assetsRoot },
			{ "importedArtifactRoot", config.importedArtifactRoot }
		};
		root["packaging"] = {
			{ "zstdLevel", config.packaging.zstdLevel },
			{ "losslessWav", config.packaging.losslessWav },
			{ "runtimeProfile", config.packaging.runtimeProfile == VansRuntimeProfile::Compact ? "compact" : "full" }
		};
		root["runtimeAssetBindings"] = config.runtimeAssetBindings;
		root["renderSettings"] = config.renderSettings;
		root["physicsSettings"] = config.physicsSettings;
		root["navigationSettings"] = config.navigationSettings;
		root["audioSettings"] = config.audioSettings;
		root["collisionLayerSettings"] = config.collisionLayerSettings;

		nlohmann::json directories = nlohmann::json::object();
		for (const auto& item : config.assetDirectories)
			directories[item.first] = item.second;
		root["assetDirectories"] = directories;

		root["scriptSearchPaths"] = config.scriptSearchPaths;
		if (!config.plugins.empty()) root["plugins"] = config.plugins;
		return root;
	}

	bool VansProjectConfigJsonCodec::DecodeRecentProjects(
		const nlohmann::json& root,
		std::vector<RecentProjectEntry>& entries,
		std::string& error)
	{
		error.clear();
		entries.clear();
		try
		{
			if (root.contains("recentProjects") && root["recentProjects"].is_array())
			{
				for (const auto& item : root["recentProjects"])
				{
					RecentProjectEntry entry;
					entry.name = item.value("name", "");
					entry.path = item.value("path", "");
					entry.lastOpened = item.value("lastOpened", "");
					entry.engineVersion = item.value("engineVersion", "");
					entries.push_back(std::move(entry));
				}
			}
		}
		catch (const nlohmann::json::exception& exception)
		{
			error = std::string("JSON parse error: ") + exception.what();
			return false;
		}
		return true;
	}

	nlohmann::json VansProjectConfigJsonCodec::EncodeRecentProjects(
		const std::vector<RecentProjectEntry>& entries,
		int maxRecentCount)
	{
		nlohmann::json array = nlohmann::json::array();
		for (const RecentProjectEntry& entry : entries)
		{
			nlohmann::json item;
			item["name"] = entry.name;
			item["path"] = entry.path;
			item["lastOpened"] = entry.lastOpened;
			item["engineVersion"] = entry.engineVersion;
			array.push_back(std::move(item));
		}

		nlohmann::json root;
		root["recentProjects"] = std::move(array);
		root["maxRecentCount"] = maxRecentCount;
		return root;
	}
}
