#pragma once

// Public request/result contract shared by the Editor and command-line packager.

#include <cstdint>
#include <string>
#include <string_view>
#include <map>
#include <optional>
#include <vector>

namespace Vans
{
	enum class VansGamePackagePlatform
	{
		Unknown,
		Windows
	};

	const char* ToString(VansGamePackagePlatform platform);
	bool ParseGamePackagePlatform(std::string_view value, VansGamePackagePlatform& platform);

	struct VansGamePackageRequest
	{
		VansGamePackagePlatform platform = VansGamePackagePlatform::Windows;
		std::string projectRootPath;
		std::string engineRootPath;
		std::string scenePath;
		std::string binarySourceDirectory;
		bool includeEngineAssets = true;
		bool includeBinaries = true;
		bool overwriteExisting = true;
		bool prewarmResourceCaches = true;
		std::vector<std::string> deploymentFiles;
		std::map<std::string, std::string> scriptInputs;
	};

	struct VansGamePackageResult
	{
		bool success = false;
		std::string message;
		std::string outputPath;
		std::uint64_t copiedFileCount = 0;
		std::uint64_t missingCookedArtifactCount = 0;

		explicit operator bool() const { return success; }
	};

	class VansGamePackageBuilder
	{
	public:
		static VansGamePackageResult Build(const VansGamePackageRequest& request);
        static VansGamePackageResult Freeze(const VansGamePackageRequest& request);
        static VansGamePackageResult PackFrozen(const std::string& frozenRoot, const std::string& output,
            bool overwrite, std::optional<int> levelOverride = std::nullopt);
	};
}
