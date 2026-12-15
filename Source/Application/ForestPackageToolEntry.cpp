#include "../EngineCore/PackagingCore/VansGamePackageBuilder.h"

#include "../EngineCore/ProjectSystem/VansPackageSettings.h"
#include <charconv>
#include <filesystem>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace fs = std::filesystem;

namespace
{
#ifndef FOREST_ENGINE_SOURCE_ROOT
#define FOREST_ENGINE_SOURCE_ROOT ""
#endif

	struct PackageToolOptions : Vans::VansGamePackageRequest
    {
        std::string frozen, output;
        bool freezeOnly = false;
        std::optional<int> levelOverride;
		bool showHelp = false;
	};

	fs::path GetExecutableDirectory(char* argv0)
	{
#ifdef _WIN32
		char buffer[MAX_PATH]{};
		const DWORD length = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
		if (length > 0 && length < MAX_PATH)
			return fs::path(buffer).parent_path();
#endif
		return fs::absolute(argv0).parent_path();
	}

	void PrintUsage()
	{
		std::cout
			<< "ForestPackageTool\n"
			<< "Usage:\n"
			<< "  ForestPackageTool --project <projectRoot> [--scene <scenePath>] [options]\n\n"
			<< "  ForestPackageTool --pack-frozen <folder> --output <folder> [--store | --zstd-level 1..19] [--no-overwrite]\n"
            << "  --freeze-only            Publish inputs under the configured artifact root.\n"
            << "  --deploy <project-file>  Include a platform DLL or notice in the frozen set.\n"
            << "  --script <entry> <file>  Select a deployment input for an existing script.\n"
            << "Options:\n"
			<< "  --platform Windows       Target platform.\n"
			<< "  --engine-root <path>     Engine source root containing EngineAssets.\n"
			<< "  --binary-dir <path>      Directory containing ForestGameLauncher.exe and ForestRuntime.dll.\n"
			<< "  --no-engine-assets       Do not copy EngineAssets.\n"
			<< "  --no-cache-prewarm       Do not build missing cooked resource caches before packaging.\n"
			<< "  --no-binaries            Do not copy launcher/runtime binaries.\n"
			<< "  --no-overwrite           Fail if the package output already exists.\n"
			<< "  --help                   Show this help.\n";
	}

	bool ParsePlatform(const std::string& value, Vans::VansGamePackagePlatform& platform)
	{
		return Vans::ParseGamePackagePlatform(value, platform);
	}

	bool ParseOptions(int argc, char** argv, PackageToolOptions& options, std::string& error)
	{
		for (int i = 1; i < argc; ++i)
		{
			const std::string arg = argv[i];
			const auto requireValue = [&](const char* optionName) -> const char*
			{
				if (i + 1 >= argc)
				{
					error = std::string("Missing value for ") + optionName;
					return nullptr;
				}
				return argv[++i];
			};

			if (arg == "--help" || arg == "-h")
			{
				options.showHelp = true;
			}
			else if (arg == "--freeze-only")
                options.freezeOnly = true;
            else if (arg == "--store" || arg == "--zstd-level")
            {
                if (options.levelOverride)
                {
                    error = "Specify only one frozen compression override";
                    return false;
                }
                int level = 0;
                if (arg == "--zstd-level")
                {
                    const auto value = requireValue("--zstd-level");
                    if (!value) return false;
                    const std::string_view text(value);
                    const auto end = text.data() + text.size();
                    const auto parsed = std::from_chars(text.data(), end, level);
                    if (parsed.ec != std::errc{} || parsed.ptr != end || level < 1 || level > Vans::VansPackageSettings::MaxZstdLevel)
                    {
                        error = "--zstd-level requires an integer from 1 to 19";
                        return false;
                    }
                }
                options.levelOverride = level;
            }
            else if (arg == "--pack-frozen")
            {
                if (const auto value = requireValue("--pack-frozen"))
                    options.frozen = value;
            }
            else if (arg == "--output")
            {
                if (const auto value = requireValue("--output"))
                    options.output = value;
            }
            else if (arg == "--deploy")
            {
                if (const auto value = requireValue("--deploy"))
                    options.deploymentFiles.emplace_back(value);
            }
            else if (arg == "--script")
            {
                const auto entry = requireValue("--script");
                if (!entry) return false;
                const auto file = requireValue("--script");
                if (!file) return false;
                if (!options.scriptInputs.emplace(entry, file).second)
                {
                    error = "Duplicate script entry";
                    return false;
                }
            }
            else if (arg == "--project")
			{
				if (const char* value = requireValue("--project"))
					options.projectRootPath = value;
			}
			else if (arg == "--scene")
			{
				if (const char* value = requireValue("--scene"))
					options.scenePath = value;
			}
			else if (arg == "--engine-root")
			{
				if (const char* value = requireValue("--engine-root"))
					options.engineRootPath = value;
			}
			else if (arg == "--binary-dir")
			{
				if (const char* value = requireValue("--binary-dir"))
					options.binarySourceDirectory = value;
			}
			else if (arg == "--platform")
			{
				if (const char* value = requireValue("--platform"))
				{
					if (!ParsePlatform(value, options.platform))
					{
						error = std::string("Unknown platform: ") + value;
						return false;
					}
				}
			}
			else if (arg == "--no-engine-assets")
			{
				options.includeEngineAssets = false;
			}
			else if (arg == "--no-cache-prewarm")
			{
				options.prewarmResourceCaches = false;
			}
			else if (arg == "--no-binaries")
			{
				options.includeBinaries = false;
			}
			else if (arg == "--no-overwrite")
			{
				options.overwriteExisting = false;
			}
			else
			{
				error = "Unknown option: " + arg;
				return false;
			}

			if (!error.empty())
				return false;
		}
		return true;
	}


}

int main(int argc, char** argv)
{
	PackageToolOptions options;
    options.engineRootPath = FOREST_ENGINE_SOURCE_ROOT;
	options.binarySourceDirectory = GetExecutableDirectory(argc > 0 ? argv[0] : "").string();

	std::string error;
	if (!ParseOptions(argc, argv, options, error))
	{
		std::cerr << "[ForestPackageTool] " << error << std::endl;
		PrintUsage();
		return 2;
	}

	if (options.showHelp)
	{
		PrintUsage();
		return 0;
	}

	const bool pack = !options.frozen.empty();
    if (pack ? (options.output.empty() || options.freezeOnly || !options.projectRootPath.empty() ||
                !options.scenePath.empty() || !options.deploymentFiles.empty() || !options.scriptInputs.empty() ||
                !options.includeBinaries || !options.includeEngineAssets || !options.prewarmResourceCaches) :
               (options.projectRootPath.empty() || options.levelOverride || !options.output.empty()))
    {
        PrintUsage();
        return 2;
    }
    const auto result = pack ?
        Vans::VansGamePackageBuilder::PackFrozen(options.frozen, options.output, options.overwriteExisting, options.levelOverride) :
        options.freezeOnly ? Vans::VansGamePackageBuilder::Freeze(options) :
        Vans::VansGamePackageBuilder::Build(options);
    if (!result)
	{
		std::cerr << "[ForestPackageTool] Package failed: " << result.message << std::endl;
		return 4;
	}

	std::cout << result.message << std::endl;
	std::cout << "Output: " << result.outputPath << std::endl;
	std::cout << "Copied files: " << result.copiedFileCount << std::endl;
	std::cout << "Missing cooked artifacts: " << result.missingCookedArtifactCount << std::endl;
	return 0;
}
