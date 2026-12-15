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
		void AddDiagnostic(
			VansProjectConfigDiagnostics& diagnostics,
			VansProjectConfigDiagnosticSeverity severity,
			std::string propertyPointer,
			std::string message)
		{
			VansProjectConfigDiagnostic diagnostic;
			diagnostic.severity = severity;
			diagnostic.propertyPointer = std::move(propertyPointer);
			diagnostic.message = std::move(message);
			diagnostics.push_back(std::move(diagnostic));
		}

		bool IsAllowedTopLevelDirectory(const std::string& normalized)
		{
			const std::string first = normalized.substr(0, normalized.find('/'));
			return first == "Assets" ||
				first == "Library" ||
				first == "ProjectSettings" ||
				first == "Scenes" ||
				first == "Scripts";
		}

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

	void ValidateRequiredPath(
			VansProjectConfigDiagnostics& diagnostics,
			const std::string& propertyPointer,
			const std::string& value)
		{
			if (!VansProjectConfigValidator::IsSafeProjectRelativePath(value))
			{
				AddDiagnostic(
					diagnostics,
					VansProjectConfigDiagnosticSeverity::Error,
					propertyPointer,
					"Path must be project-relative and must not contain parent-directory traversal.");
			}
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
		const std::string normalized = NormalizeProjectRelativePath(relativePath);
		if (normalized.empty())
			return false;

		const fs::path path(normalized);
		if (path.is_absolute())
			return false;

		for (const fs::path& part : path)
		{
			const std::string value = part.string();
			if (value == "..")
				return false;
		}

		return IsAllowedTopLevelDirectory(normalized);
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

		if (config.projectName.empty())
		{
			AddDiagnostic(
				diagnostics,
				VansProjectConfigDiagnosticSeverity::Error,
				"/projectName",
				"Project name must not be empty.");
		}

		if (config.packaging.runtimeProfile != VansRuntimeProfile::Full &&
			config.packaging.runtimeProfile != VansRuntimeProfile::Compact)
			AddDiagnostic(diagnostics, VansProjectConfigDiagnosticSeverity::Error,
				"/packaging/runtimeProfile", "Unknown runtime profile.");
		if (config.packaging.zstdLevel < 1 || config.packaging.zstdLevel > VansPackageSettings::MaxZstdLevel)
			AddDiagnostic(diagnostics, VansProjectConfigDiagnosticSeverity::Error,
				"/packaging/zstdLevel", "Zstd level must be between 1 and 19.");
		ValidateRequiredPath(diagnostics, "/defaultScene", config.defaultScene);
		ValidateRequiredPath(diagnostics, "/assetDatabase/assetsRoot", config.assetsRoot);
		ValidateRequiredPath(diagnostics, "/assetDatabase/importedArtifactRoot", config.importedArtifactRoot);
		ValidateRequiredPath(diagnostics, "/renderSettings", config.renderSettings);
		ValidateRequiredPath(diagnostics, "/physicsSettings", config.physicsSettings);
		ValidateRequiredPath(diagnostics, "/navigationSettings", config.navigationSettings);
		ValidateRequiredPath(diagnostics, "/audioSettings", config.audioSettings);
		ValidateRequiredPath(diagnostics, "/collisionLayerSettings", config.collisionLayerSettings);

		std::unordered_set<std::string> assetDirectoryPaths;
		for (const auto& item : config.assetDirectories)
		{
			const std::string pointer = "/assetDirectories/" + item.first;
			if (item.first.empty())
			{
				AddDiagnostic(
					diagnostics,
					VansProjectConfigDiagnosticSeverity::Error,
					pointer,
					"Asset directory key must not be empty.");
			}
			ValidateRequiredPath(diagnostics, pointer, item.second);

			const std::string normalizedPath = NormalizeProjectRelativePath(item.second);
			if (!normalizedPath.empty() && !assetDirectoryPaths.insert(normalizedPath).second)
			{
				AddDiagnostic(
					diagnostics,
					VansProjectConfigDiagnosticSeverity::Warning,
					pointer,
					"Asset directory duplicates another logical directory path.");
			}
		}

		for (std::size_t index = 0; index < config.scriptSearchPaths.size(); ++index)
		{
			fs::path entry;
			if (!NormalizeScriptRoot(config.scriptSearchPaths[index], entry))
				AddDiagnostic(diagnostics, VansProjectConfigDiagnosticSeverity::Error,
					"/scriptSearchPaths/" + std::to_string(index), "Invalid project script root.");
		}

		std::string pluginError;
		if (!VansPluginHost::ValidateIds(config.plugins, pluginError))
			AddDiagnostic(diagnostics, VansProjectConfigDiagnosticSeverity::Error, "/plugins", pluginError);

		if (config.scriptSearchPaths.empty())
		{
			AddDiagnostic(
				diagnostics,
				VansProjectConfigDiagnosticSeverity::Warning,
				"/scriptSearchPaths",
				"Script search paths are empty.");
		}

		return diagnostics;
	}

	bool VansProjectConfigValidator::HasErrors(const VansProjectConfigDiagnostics& diagnostics)
	{
		return std::any_of(
			diagnostics.begin(),
			diagnostics.end(),
			[](const VansProjectConfigDiagnostic& diagnostic)
			{
				return diagnostic.severity == VansProjectConfigDiagnosticSeverity::Error;
			});
	}

	bool VansProjectConfigValidator::ValidateForSave(
		const VansProjectConfig& config,
		VansProjectConfigDiagnostics& diagnostics,
		std::string& error)
	{
		diagnostics = Validate(config);
		if (!HasErrors(diagnostics))
			return true;

		for (const VansProjectConfigDiagnostic& diagnostic : diagnostics)
		{
			if (diagnostic.severity == VansProjectConfigDiagnosticSeverity::Error)
			{
				error = diagnostic.propertyPointer + ": " + diagnostic.message;
				break;
			}
		}
		if (error.empty())
			error = "Project config validation failed.";
		return false;
	}
}
