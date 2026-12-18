#include "VansProjectConfigValidator.h"

#include "VansProjectConfig.h"
#include "../PluginCore/VansPluginHost.h"

#include "../IOCore/VansReadFile.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_set>
#include <utility>

namespace fs = std::filesystem;

namespace Vans
{
	namespace
	{
		using Severity = VansProjectConfigDiagnosticSeverity;

		bool NormalizeScriptRoot(const std::string& input, fs::path& entry)
		{
			std::string path = input;
			std::replace(path.begin(), path.end(), '\\', '/');
			while (path.size() > 1 && path.back() == '/')
				path.pop_back();
			return path.find_first_of(";?") == std::string::npos &&
				!VansNormalizeContentEntry(fs::u8path(path), entry) &&
				VansProjectConfigValidator::IsSafeProjectRelativePath(entry.generic_u8string());
		}
	}

	std::string VansProjectConfigValidator::NormalizeProjectRelativePath(const std::string& relativePath)
	{
		std::string normalized = relativePath;
		std::replace(normalized.begin(), normalized.end(), '\\', '/');
		while (!normalized.empty() && normalized.front() == '/')
			normalized.erase(normalized.begin());
		while (normalized.size() > 1 && normalized.back() == '/')
			normalized.pop_back();
		return normalized;
	}

	bool VansProjectConfigValidator::IsSafeProjectRelativePath(const std::string& relativePath)
	{
		if (relativePath.empty() || relativePath.front() == '/' || relativePath.front() == '\\' ||
			relativePath.find('\0') != std::string::npos)
			return false;
		const std::string normalized = NormalizeProjectRelativePath(relativePath);
		const auto first = normalized.substr(0, normalized.find('/'));
		if (first != "Assets" && first != "Library" && first != "ProjectSettings" &&
			first != "Scenes" && first != "Scripts")
			return false;
		const auto path = fs::u8path(normalized);
		return std::find(path.begin(), path.end(), "..") == path.end();
	}

	bool VansProjectConfigValidator::NormalizeScriptSearchPaths(
		std::vector<std::string>& paths,
		std::string& error)
	{
		std::vector<std::string> normalized;
		std::unordered_set<std::string> seen;
		for (std::size_t index = 0; index < paths.size(); ++index)
		{
			fs::path entry;
			if (!NormalizeScriptRoot(paths[index], entry))
			{
				error = "/scriptSearchPaths/" + std::to_string(index) + ": Invalid project script root: " + paths[index];
				return false;
			}
			auto path = entry.generic_u8string();
			auto key = path;
#ifdef _WIN32
			std::transform(key.begin(), key.end(), key.begin(),
				[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
#endif
			if (seen.insert(std::move(key)).second)
				normalized.push_back(std::move(path));
		}
		paths = std::move(normalized);
		error.clear();
		return true;
	}

	VansProjectConfigDiagnostics VansProjectConfigValidator::Validate(const VansProjectConfig& config)
	{
		VansProjectConfigDiagnostics diagnostics;

		const auto requirePath = [&](const std::string& pointer, const std::string& value)
		{
			if (!IsSafeProjectRelativePath(value))
				diagnostics.push_back({Severity::Error, pointer,
					"Path must be project-relative and must not contain parent-directory traversal."});
		};
		if (config.projectName.empty())
			diagnostics.push_back({Severity::Error, "/projectName", "Project name must not be empty."});

		if (config.packaging.runtimeProfile != VansRuntimeProfile::Full &&
			config.packaging.runtimeProfile != VansRuntimeProfile::Compact)
			diagnostics.push_back({Severity::Error, "/packaging/runtimeProfile", "Unknown runtime profile."});
		if (config.packaging.zstdLevel < 1 || config.packaging.zstdLevel > VansPackageSettings::MaxZstdLevel)
			diagnostics.push_back({Severity::Error, "/packaging/zstdLevel", "Zstd level must be between 1 and 19."});
		requirePath("/defaultScene", config.defaultScene);
		requirePath("/assetDatabase/assetsRoot", config.assetsRoot);
		requirePath("/assetDatabase/importedArtifactRoot", config.importedArtifactRoot);
		requirePath("/renderSettings", config.renderSettings);
		requirePath("/physicsSettings", config.physicsSettings);
		requirePath("/navigationSettings", config.navigationSettings);
		requirePath("/audioSettings", config.audioSettings);
		requirePath("/collisionLayerSettings", config.collisionLayerSettings);

		std::unordered_set<std::string> assetDirectoryPaths;
		for (const auto& item : config.assetDirectories)
		{
			const std::string pointer = "/assetDirectories/" + item.first;
			if (item.first.empty())
			{
				diagnostics.push_back({Severity::Error, pointer, "Asset directory key must not be empty."});
			}
			requirePath(pointer, item.second);

			const std::string normalizedPath = NormalizeProjectRelativePath(item.second);
			if (!normalizedPath.empty() && !assetDirectoryPaths.insert(normalizedPath).second)
			{
				diagnostics.push_back({Severity::Warning, pointer,
					"Asset directory duplicates another logical directory path."});
			}
		}

		for (std::size_t index = 0; index < config.scriptSearchPaths.size(); ++index)
		{
			fs::path entry;
			if (!NormalizeScriptRoot(config.scriptSearchPaths[index], entry))
				diagnostics.push_back({Severity::Error, "/scriptSearchPaths/" + std::to_string(index), "Invalid project script root."});
		}

		std::string pluginError;
		if (!VansPluginHost::ValidateIds(config.plugins, pluginError))
			diagnostics.push_back({Severity::Error, "/plugins", pluginError});

		if (config.scriptSearchPaths.empty())
		{
			diagnostics.push_back({Severity::Warning, "/scriptSearchPaths", "Script search paths are empty."});
		}

		return diagnostics;
	}

	bool VansProjectConfigValidator::HasErrors(const VansProjectConfigDiagnostics& diagnostics)
	{
		return std::any_of(diagnostics.begin(), diagnostics.end(),
			[](const auto& issue) { return issue.severity == Severity::Error; });
	}

	bool VansProjectConfigValidator::ValidateForSave(
		const VansProjectConfig& config,
		VansProjectConfigDiagnostics& diagnostics,
		std::string& error)
	{
		diagnostics = Validate(config);
		for (const auto& issue : diagnostics)
		{
			if (issue.severity != Severity::Error)
				continue;
			error = issue.propertyPointer + ": " + issue.message;
			return false;
		}
		return true;
	}
}
