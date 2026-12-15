#include "../NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "VansGamePackageBuilder.h"
#include "VansAudioCooker.h"
#include "VansFrozenPackage.h"
#include "VansRuntimePackagePlan.h"
#include <map>
#include "VansPackagePublication.h"
#include "../RenderCore/SceneBuild/VansSceneResourceArtifactPrewarmer.h"
#include "VansGameplayAssetPackageCooker.h"
#include "ForestEngineRuntimeAssets.h"

#include "../AssetCore/VansAssetDatabase.h"
#include "../AssetCore/VansBuiltInAssetCatalog.h"
#include "../AssetCore/VansDerivedArtifactLayout.h"
#include "../AssetCore/Importers/Shader/VansShaderArtifactCache.h"
#include "../AssetCore/Importers/VansTextureCooker.h"
#include "../Util/VansFileFingerprint.h"
#include "../GameplayActionSchema/VansGAFProjectConfiguration.h"
#include "../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../ProjectSystem/VansProjectConfig.h"
#include "../PluginCore/VansPluginHost.h"
#include "../ProjectSystem/VansProjectConfigValidator.h"
#include "../ProjectSystem/Storage/VansProjectConfigStorage.h"
#include "../AssetCore/Storage/VansJsonFileStorage.h"
#include "../ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../AssetCore/Serialization/VansJsonDocumentCodec.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../ProjectSystem/VansProjectSettingsData.h"
#include "../RenderCore/ReflectionProbeCore/VansReflectionProbePartitionStorage.h"
#include "../RenderCore/SceneBuild/VansSceneShaderPrograms.h"
#include "../RenderCore/VansShaderManager.h"
#include "../RenderCore/VansShaderPrograms.h"
#include "../RuntimeCore/VansPackageManifest.h"
#include "../AssetCore/VansAssetObjectRepository.h"
#include "../PcgCore/Storage/VansPcgSplineFieldStorage.h"
#include "../PcgCore/Storage/VansPcgInstanceTileStorage.h"
#include "../SceneCore/Serialization/VansVegetationConfigCodec.h"
#include "../PcgCore/VansPcgMaskAsset.h"
#include "../TerrainCore/VansTerrainAsset.h"
#include "../SceneCore/VansPackagedResourcePlan.h"
#include "../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../SceneCore/VansAssetObjectBootstrapper.h"
#include "../SceneCore/VansSceneDocumentLoader.h"
#include "../SceneCore/VansSceneResourceLoadContext.h"
#include "../SceneCore/VansSceneReflectionProbeConfigReader.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace fs = std::filesystem;

namespace
{
	std::string NormalizeForLog(fs::path path)
	{
		return path.lexically_normal().generic_string();
	}

	fs::path ExistingCanonicalOrAbsolute(const fs::path& path)
	{
		std::error_code ec;
		fs::path canonical = fs::weakly_canonical(path, ec);
		if (!ec)
			return canonical;
		return fs::absolute(path).lexically_normal();
	}

	fs::path GetCurrentExecutableDirectory()
	{
#ifdef _WIN32
		char buffer[MAX_PATH]{};
		const DWORD length = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
		if (length > 0 && length < MAX_PATH)
			return fs::path(buffer).parent_path();
#endif
		return fs::current_path();
	}

	bool SamePathPrefix(const fs::path& childPath, const fs::path& parentPath)
	{
		const fs::path child = childPath.lexically_normal();
		const fs::path parent = parentPath.lexically_normal();

		auto childIt = child.begin();
		auto parentIt = parent.begin();
		for (; parentIt != parent.end(); ++parentIt, ++childIt)
		{
			if (childIt == child.end())
				return false;

			std::string childPart = childIt->string();
			std::string parentPart = parentIt->string();
			std::transform(childPart.begin(), childPart.end(), childPart.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			std::transform(parentPart.begin(), parentPart.end(), parentPart.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (childPart != parentPart)
				return false;
		}
		return true;
	}

	std::string SanitizeName(std::string value)
	{
		if (value.empty())
			value = "Package";
		for (char& c : value)
		{
			const unsigned char uc = static_cast<unsigned char>(c);
			if (!std::isalnum(uc) && c != '_' && c != '-')
				c = '_';
		}
		while (!value.empty() && value.front() == '_') value.erase(value.begin());
		while (!value.empty() && value.back() == '_') value.pop_back();
		if (value.empty())
			value = "Package";
		if (value.size() > 96)
			value.resize(96);
		return value;
	}

	std::string UtcTimestamp()
	{
		const auto now = std::chrono::system_clock::now();
		const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
		std::tm utcTime{};
#ifdef _WIN32
		gmtime_s(&utcTime, &nowTime);
#else
		gmtime_r(&nowTime, &utcTime);
#endif
		char buffer[32]{};
		std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utcTime);
		return buffer;
	}

	bool CopyFileTo(const fs::path& source, const fs::path& destination, std::uint64_t& copiedFiles,
		std::string& error, bool required = false)
	{
		std::error_code ec;
		if (!fs::is_regular_file(source, ec))
		{
			if (!required && (!ec || ec == std::errc::no_such_file_or_directory))
				return true;
			error = "Cannot read package input: " + NormalizeForLog(source) + " " + ec.message();
			return false;
		}

		fs::create_directories(destination.parent_path(), ec);
		if (ec)
		{
			error = "Cannot create directory: " + NormalizeForLog(destination.parent_path());
			return false;
		}

		fs::copy_file(source, destination, fs::copy_options::overwrite_existing, ec);
		if (ec)
		{
			error = "Cannot copy file: " + NormalizeForLog(source) + " -> " + NormalizeForLog(destination);
			return false;
		}

		++copiedFiles;
		return true;
	}

	bool CopyDirectoryTo(
		const fs::path& sourceDir,
		const fs::path& destinationDir,
		const std::function<bool(const fs::path&)>& shouldCopyRelativePath,
		std::uint64_t& copiedFiles,
		std::string& error,
		bool preserveStagedInputs = false)
	{
		std::error_code ec;
		if (!fs::exists(sourceDir, ec))
			return true;
		if (!fs::is_directory(sourceDir, ec))
		{
			error = "Expected directory: " + NormalizeForLog(sourceDir);
			return false;
		}

		fs::create_directories(destinationDir, ec);
		if (ec)
		{
			error = "Cannot create directory: " + NormalizeForLog(destinationDir);
			return false;
		}

		for (const fs::directory_entry& entry : fs::recursive_directory_iterator(sourceDir, ec))
		{
			if (ec)
			{
				error = "Cannot enumerate directory: " + NormalizeForLog(sourceDir);
				return false;
			}

			const fs::path relativePath = entry.path().lexically_relative(sourceDir);
			if (relativePath.empty())
			{
				error = "Cannot calculate relative path for: " + NormalizeForLog(entry.path());
				return false;
			}

			const fs::path destination = destinationDir / relativePath;
			if (entry.is_directory(ec))
			{
				fs::create_directories(destination, ec);
				if (ec)
				{
					error = "Cannot create directory: " + NormalizeForLog(destination);
					return false;
				}
			}
			else if (entry.is_regular_file(ec))
			{
				if (shouldCopyRelativePath && !shouldCopyRelativePath(relativePath))
					continue;
				if (preserveStagedInputs)
				{
					const bool staged = fs::is_regular_file(destination, ec);
					if (staged)
						continue;
					if (ec && ec != std::errc::no_such_file_or_directory)
					{
						error = "Cannot inspect staged package input: " + NormalizeForLog(destination);
						return false;
					}
					if (entry.is_symlink(ec) && !SamePathPrefix(ExistingCanonicalOrAbsolute(entry.path()), sourceDir))
					{
						error = "Package authoring input escapes its directory: " + NormalizeForLog(entry.path());
						return false;
					}
				}
				if (!CopyFileTo(entry.path(), destination, copiedFiles, error, true))
					return false;
			}
		}

		return true;
	}

	std::string NormalizeLookupPath(fs::path path)
	{
		std::string value = path.lexically_normal().generic_string();
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	bool CookRuntimeShaders(
		const fs::path& engineRoot,
		const fs::path& authoringArtifactRoot,
		const std::vector<VansGraphics::VansShaderEntry>& projectShaders,
		const fs::path& packageArtifactRoot,
		std::uint64_t& copiedFiles,
		std::string& error)
	{
		std::vector<Vans::VansShaderArtifactSelection> programs;
		if (!VansGraphics::PrepareBuiltInShaderArtifacts(engineRoot, authoringArtifactRoot,
			VansGraphics::VansWindowsShaderTarget, programs, error))
			return false;

		const auto includeRoot = engineRoot / "EngineAssets" / "Shaders";
		for (const auto& shader : projectShaders)
		{
			std::vector<fs::path> files;
			files.reserve(shader.explicitStageFiles.size());
			for (const auto& stage : shader.explicitStageFiles)
				files.emplace_back(stage.second);

			Vans::VansShaderArtifactSelection selection;
			if (!VansGraphics::PrepareShaderProgramForCook(shader.name, shader.relativePath, files,
				includeRoot, authoringArtifactRoot, selection, error))
				return false;

			programs.push_back(std::move(selection));
		}
		if (!Vans::VansShaderArtifactCache::Get().ExportCookedArtifacts(programs, packageArtifactRoot, error))
			return false;

		std::error_code countError;
		for (const fs::directory_entry& entry : fs::recursive_directory_iterator(packageArtifactRoot, countError))
			if (!countError && entry.is_regular_file())
				++copiedFiles;
		if (countError)
		{
			error = "Cannot count packaged shader artifacts: " + countError.message();
			return false;
		}
		VANS_LOG("[PackageShaderCook] Published " << programs.size()
			<< " registered/project shader programs to " << NormalizeForLog(packageArtifactRoot));
		return true;
	}

	bool TextureUsesSourceFormat(const std::string& sourcePath)
	{
		const std::string normalized = NormalizeLookupPath(sourcePath);
		return normalized.find("assets/pcg/") != std::string::npos ||
			normalized.find("assets/textures/terrain/") != std::string::npos;
	}

	struct MissingCookedResource
	{
		std::string type;
		std::string name;
		std::string sourcePath;
		std::string artifactPath;
	};

	struct CookedPackagePlanBuild
	{
		struct CacheCopy
		{
			fs::path sourcePath;
			fs::path packageRelativePath;
			bool directory = false;
			std::optional<std::uint64_t> expectedHash;
		};

		struct ArtifactCopy
		{
			fs::path sourcePath;
			std::uint64_t textureInputKey = 0;
		};

		std::map<std::string, fs::path> inputs;
		bool prewarmEnabled = false;
		double prewarmMilliseconds = 0;
		double assetScanMilliseconds = 0;
		double dependencyPlanMilliseconds = 0;
		VansGraphics::VansSceneResourceArtifactPrewarmResult prewarmResult;
		Vans::VansPackagedResourcePlan packagePlan;
		std::vector<VansGraphics::VansShaderEntry> projectShaders;
		std::vector<ArtifactCopy> artifactCopies;
		std::vector<CacheCopy> cacheCopies;
		std::vector<MissingCookedResource> missingResources;
		fs::path planRelativePath = Vans::VansPackagedResourcePlanIO::DefaultRelativePath();
		fs::path reportRelativePath =
			Vans::VansDerivedArtifactLayout::PackagedResourcePlanReport().path;
	};

	fs::path RegisterSourceFormatCache(
		const std::string& guid,
		const fs::path& sourcePath,
		bool directory,
		CookedPackagePlanBuild& cookedPlan,
		std::optional<std::uint64_t> expectedHash = std::nullopt)
	{
		Vans::VansAssetGuid assetGuid;
		if (!Vans::VansAssetGuid::TryParse(guid, assetGuid)) return {};
		const fs::path relativePath = Vans::VansDerivedArtifactLayout::PackagedSourceCache(
			assetGuid, sourcePath.filename(), directory).path;
		cookedPlan.cacheCopies.push_back({ sourcePath, relativePath, directory, expectedHash });
		return relativePath;
	}

	bool MakeProjectRelative(const fs::path& projectRoot, const fs::path& path, fs::path& outRelativePath)
	{
		std::error_code ec;
		const fs::path absolutePath = path.is_absolute()
			? path.lexically_normal()
			: (projectRoot / path).lexically_normal();
		if (!SamePathPrefix(absolutePath, projectRoot))
			return false;
		outRelativePath = fs::relative(absolutePath, projectRoot, ec);
		return !ec;
	}

    // A non-static glTF may reference external buffers and images. Keep the relative
    // tree inside its GUID namespace. Never copy an entire authoring directory.
    bool RegisterGltfInputs(const fs::path& assets, const fs::path& source, fs::path& target,
        CookedPackagePlanBuild& plan, std::string& error)
    {
        nlohmann::json document;
        if (!Vans::VansJsonFileStorage::Read(source, document, error))
            return false;
        const auto base = ExistingCanonicalOrAbsolute(assets);
        fs::path model;
        if (!MakeProjectRelative(base, ExistingCanonicalOrAbsolute(source), model))
        {
            error = "glTF is outside the asset directory: " + source.generic_u8string();
            return false;
        }
        const auto prefix = target.parent_path();
        target = prefix / model;
        for (const auto* group : {"buffers", "images"})
        {
            const auto items = document.find(group);
            if (items == document.end())
                continue;
            if (!items->is_array())
            {
                error = std::string("Invalid glTF ") + group;
                return false;
            }
            for (const auto& item : *items)
            {
                if (!item.contains("uri"))
                    continue;
                const auto& uri = item.at("uri");
                if (!uri.is_string())
                {
                    error = "Invalid glTF companion URI";
                    return false;
                }
                const auto text = uri.get<std::string>();
                if (text.rfind("data:", 0) == 0)
                    continue;
                const auto file = fs::u8path(text);
                fs::path entry;
                if (text.empty() || file.has_root_path() || Vans::VansNormalizeContentEntry(
                        (model.parent_path() / file).lexically_normal(), entry) ||
                    !SamePathPrefix(ExistingCanonicalOrAbsolute(base / entry), base))
                {
                    error = "Invalid glTF companion path: " + text;
                    return false;
                }
                plan.inputs.emplace((prefix / entry).generic_u8string(), base / entry);
            }
        }
        return true;
    }

	void WriteMissingCookedResourceLog(const std::vector<MissingCookedResource>& missingResources)
	{
		for (const MissingCookedResource& missing : missingResources)
		{
			VANS_LOG_ERROR("[PackageResourcePlan] Missing required " << missing.type
				<< " '" << missing.name << "' source=" << missing.sourcePath
				<< " artifact=" << missing.artifactPath);
		}
	}

	bool WriteCookedResourcePlanReport(
		const fs::path& reportPath,
		const CookedPackagePlanBuild& cookedPlan,
		const Vans::VansRuntimePackagePlan& binaries,
		std::string& error)
	{
		try
		{
			nlohmann::ordered_json root;
			root["format"] = "ForestPackageResourcePlanReport";
			root["runtimeProfile"] = binaries.profile;
			auto& files = root["runtimeFiles"] = nlohmann::ordered_json::array();
			for (const auto& file : binaries.files)
				files.push_back(file.destination.generic_u8string());
			root["resourcePlan"] = cookedPlan.planRelativePath.generic_string();
			root["assetScanMilliseconds"] = cookedPlan.assetScanMilliseconds;
			root["dependencyPlanMilliseconds"] = cookedPlan.dependencyPlanMilliseconds;
			root["prewarm"] = {
				{ "enabled", cookedPlan.prewarmEnabled },
				{ "elapsedMilliseconds", cookedPlan.prewarmMilliseconds },
				{ "meshChecked", cookedPlan.prewarmResult.meshChecked },
				{ "meshCooked", cookedPlan.prewarmResult.meshCooked },
				{ "meshUpToDate", cookedPlan.prewarmResult.meshUpToDate },
				{ "meshNotEligible", cookedPlan.prewarmResult.meshNotEligible },
				{ "meshFailed", cookedPlan.prewarmResult.meshFailed },
				{ "textureChecked", cookedPlan.prewarmResult.textureChecked },
				{ "textureCooked", cookedPlan.prewarmResult.textureCooked },
				{ "textureUpToDate", cookedPlan.prewarmResult.textureUpToDate },
				{ "textureNotEligible", cookedPlan.prewarmResult.textureNotEligible },
				{ "textureFailed", cookedPlan.prewarmResult.textureFailed }
			};
			root["prewarmErrors"] = nlohmann::ordered_json::array();
			for (const std::string& prewarmError : cookedPlan.prewarmResult.errors)
				root["prewarmErrors"].push_back(prewarmError);
            root["indexedInputCount"] = cookedPlan.inputs.size();
            root["sourceFormatMeshCount"] = cookedPlan.prewarmResult.sourceMeshes.size();
			root["missingCookedArtifacts"] = nlohmann::ordered_json::array();
			for (const MissingCookedResource& missing : cookedPlan.missingResources)
			{
				nlohmann::ordered_json entry;
				entry["type"] = missing.type;
				entry["name"] = missing.name;
				entry["sourcePath"] = missing.sourcePath;
				entry["artifactPath"] = missing.artifactPath;
				root["missingCookedArtifacts"].push_back(std::move(entry));
			}

			std::error_code ec;
			fs::create_directories(reportPath.parent_path(), ec);
			if (ec)
			{
				error = "Cannot create package report directory: " + NormalizeForLog(reportPath.parent_path());
				return false;
			}

			std::ofstream file(reportPath, std::ios::binary | std::ios::trunc);
			if (!file)
			{
				error = "Cannot write package resource report: " + NormalizeForLog(reportPath);
				return false;
			}
			file << root.dump(2) << '\n';
			return true;
		}
		catch (const std::exception& exception)
		{
			error = exception.what();
			return false;
		}
	}

	bool BuildCookedPackagePlan(
		const fs::path& projectRoot,
		const fs::path& engineRoot,
		const fs::path& scenePath,
		const fs::path& stagedScenePath,
		const Vans::VansProjectConfig& projectConfig,
		const Vans::VansProjectRenderSettingsData& renderSettings,
		const Vans::VansNavigationSettings& navigationSettings,
		const Vans::VansGAFProjectConfiguration& gafConfiguration,
		bool prewarmResourceCaches,
		CookedPackagePlanBuild& cookedPlan,
		std::string& error)
	{
		Vans::VansAssetDatabase database(
			projectRoot / projectConfig.assetsRoot,
			projectRoot / projectConfig.importedArtifactRoot);
		Vans::VansAssetDatabase builtInDatabase(
			engineRoot / "EngineAssets",
			Vans::VansDerivedArtifactLayout::ProjectBuiltInArtifactRoot(
				database.ArtifactRoot()).path);
		using Clock = std::chrono::steady_clock;
		const auto elapsedMs = [](Clock::time_point start)
		{
			return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
		};
		auto phaseStart = Clock::now();
		const Vans::VansAssetScanResult scanResult = database.Scan(Vans::VansAssetOperationPolicy::ReadOnly());
		cookedPlan.assetScanMilliseconds = elapsedMs(phaseStart);
		for (const std::string& scanError : scanResult.errors)
			VANS_LOG_ERROR("[PackageResourcePlan] " << scanError);
		if (!scanResult)
		{
			error = "Asset scan failed while building cooked resource plan";
			return false;
		}
		std::vector<std::string> builtInErrors;
		if (!Vans::VansBuiltInAssetCatalog::RegisterAssets(
			builtInDatabase,
			engineRoot,
			Vans::VansAssetOperationPolicy::ReadOnly(),
			builtInErrors))
		{
			for (const std::string& builtInError : builtInErrors)
				VANS_LOG_ERROR("[PackageResourcePlan] " << builtInError);
			error = "Built-in asset scan failed while building cooked resource plan";
			return false;
		}
		Vans::VansAssetObjectRepository objectRepository;
		const auto collectAssets = [&]()
		{
			auto records = database.All();
			const auto builtIns = builtInDatabase.All();
			records.insert(records.end(), builtIns.begin(), builtIns.end());
			return records;
		};
		const Vans::VansAssetObjectBootstrapResult memoryBootstrap =
			Vans::VansAssetObjectBootstrapper::Publish(collectAssets(), objectRepository, {}, navigationSettings);
		if (!memoryBootstrap)
		{
			for (const std::string& bootstrapError : memoryBootstrap.errors)
				VANS_LOG_ERROR("[PackageResourcePlan] " << bootstrapError);
			error = "Cannot build the in-memory authoring asset repository for package planning";
			return false;
		}

		Vans::SceneDocumentLoadResult sceneDocumentLoad =
			Vans::VansSceneDocumentLoader::Load(stagedScenePath, Vans::VansPrefabResolver::FromRepository(objectRepository));
		if (!sceneDocumentLoad)
		{
			error = "Cannot load scene document for cooked resource plan";
			if (!sceneDocumentLoad.diagnostics.empty() &&
				!sceneDocumentLoad.diagnostics.front().message.empty())
				error += ": " + sceneDocumentLoad.diagnostics.front().message;
			return false;
		}
		const Vans::VansSerializedValue sceneDocument =
			sceneDocumentLoad.document->SerializedRootSnapshot();

		phaseStart = Clock::now();
		Vans::VansSceneAssetDependencyBuildResult dependencyResult =
			Vans::VansSceneAssetDependencyBuilder::BuildResourcePlan(
				database,
				sceneDocument,
				scenePath,
				projectConfig.runtimeAssetBindings,
				objectRepository,
				&builtInDatabase, renderSettings.projectRenderPasses, renderSettings.textureStreaming);
		cookedPlan.dependencyPlanMilliseconds = elapsedMs(phaseStart);
		if (!dependencyResult.success)
		{
			error = "Cannot build scene dependency plan for package";
			return false;
		}

		const auto findAsset = [&](const std::string& text) -> std::optional<Vans::VansAssetRecord>
		{
			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(text, guid))
				return std::nullopt;
			if (auto record = database.Find(guid))
				return record;
			return builtInDatabase.Find(guid);
		};
		// Shader definitions and resource dependencies come from the initial indexed snapshot.
		const auto& shaderRequests = dependencyResult.resourcePlan.shaders;
		if (!shaderRequests.empty())
		{
			std::vector<Vans::VansAssetRecord> shaderRecords;
			shaderRecords.reserve(shaderRequests.size());
			for (const auto& request : shaderRequests)
			{
				if (auto record = findAsset(request.assetGuid))
					shaderRecords.push_back(std::move(*record));
			}
			const auto context = Vans::VansSceneResourceLoadContext::ForEditor(projectRoot, engineRoot,
				shaderRecords, database.ArtifactRoot(), builtInDatabase.ArtifactRoot());
			if (!VansGraphics::PrepareSceneShaderPrograms(shaderRequests, context, cookedPlan.projectShaders, error))
				return false;
		}

		{
			cookedPlan.prewarmEnabled = prewarmResourceCaches;
			phaseStart = Clock::now();
			cookedPlan.prewarmResult = VansGraphics::VansSceneResourceArtifactPrewarmer::Prewarm(
				projectRoot,
				database,
				builtInDatabase,
				dependencyResult.resourcePlan, prewarmResourceCaches);
            if (!cookedPlan.prewarmResult.Succeeded())
            {
                error = "Failed to prepare required artifacts";
                for (const auto& issue : cookedPlan.prewarmResult.errors)
                    error += "\n" + issue;
                return false;
            }
			cookedPlan.prewarmMilliseconds = elapsedMs(phaseStart);
		}
		// Prewarming may refresh artifact keys. Use the same post-warmup records for GAF and the index.
		auto indexedAssets = collectAssets();
		std::vector<std::string> gafSeeds(
			dependencyResult.requiredAssets.begin(), dependencyResult.requiredAssets.end());
		// GAF 中的 Tag、Attribute、Payload 等运行时注册项允许按稳定名称引用，
		// 不能只依赖场景里的 GUID 字段推导闭包；打包时必须保留全部运行时 GAF 资产。
		for (const auto& record : indexedAssets)
			if (Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(record.type) &&
				record.type != Vans::VansAssetType::GAFEditorLayout &&
				record.state != Vans::VansAssetState::Missing)
				gafSeeds.push_back(record.guid.ToString());
		const Vans::VansGameplayPackageCookResult gameplayCook =
			Vans::VansGameplayAssetPackageCooker::CookClosure(
				database, &builtInDatabase, gafSeeds, &gafConfiguration);
		if (!gameplayCook)
		{
			for (const std::string& cookError : gameplayCook.errors)
				VANS_LOG_ERROR("[PackageGAF] " << cookError);
			error = "Cannot build cooked GAF asset closure";
			return false;
		}
		for (const std::string& guid : gameplayCook.requiredAssetGuids)
			dependencyResult.requiredAssets.insert(guid);

		cookedPlan.packagePlan.resourcePlan = dependencyResult.resourcePlan;
		cookedPlan.packagePlan.runtimeAssetBindings.clear();
		for (const auto& [alias, guid] : projectConfig.runtimeAssetBindings)
			cookedPlan.packagePlan.runtimeAssetBindings.emplace(alias, guid);
		const std::unordered_set<std::string> packagedGameplayGuids(
			gameplayCook.requiredAssetGuids.begin(), gameplayCook.requiredAssetGuids.end());
		indexedAssets.erase(std::remove_if(indexedAssets.begin(), indexedAssets.end(),
			[&](const Vans::VansAssetRecord& record)
			{
				return Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(record.type) &&
					packagedGameplayGuids.find(record.guid.ToString()) == packagedGameplayGuids.end();
			}), indexedAssets.end());
		const Vans::VansSceneResourceLoadContext packageBuildContext =
			Vans::VansSceneResourceLoadContext::ForEditor(projectRoot, engineRoot, indexedAssets,
				database.ArtifactRoot(), builtInDatabase.ArtifactRoot());

		std::unordered_map<std::string, std::size_t> assetIndexByGuid;
		for (const Vans::VansAssetRecord& record : indexedAssets)
		{
			Vans::VansPackagedAssetIndexRecord indexRecord;
			indexRecord.guid = record.guid.ToString();
			indexRecord.type = Vans::VansAssetDatabase::SerializedTypeName(record.type);
			// 包运行时不保留源文件读取路径，所有读取必须落到下面的缓存索引。
			indexRecord.authoringPath.clear();
			indexRecord.artifactFormat = "none";
			indexRecord.missing = record.state == Vans::VansAssetState::Missing;
			if (!indexRecord.missing)
			{
				std::error_code metaError;
				if (fs::is_regular_file(record.metaPath, metaError))
				{
                    indexRecord.metaPath = Vans::VansDerivedArtifactLayout::PackagedMetadata(record.guid).path.generic_u8string();
                    cookedPlan.inputs.emplace(indexRecord.metaPath, record.metaPath);

				}
				else
					cookedPlan.missingResources.push_back({
						"asset metadata", indexRecord.guid, record.metaPath.string(), {}
					});
			}
			indexRecord.sourceHash = record.sourceHash;
			indexRecord.metaHash = record.metaHash;
			assetIndexByGuid[indexRecord.guid] = cookedPlan.packagePlan.assetIndex.size();
			cookedPlan.packagePlan.assetIndex.push_back(std::move(indexRecord));
		}
		auto indexedRecord = [&](const std::string& guid) -> Vans::VansPackagedAssetIndexRecord*
		{
			const auto found = assetIndexByGuid.find(guid);
			return found == assetIndexByGuid.end()
				? nullptr
				: &cookedPlan.packagePlan.assetIndex[found->second];
		};
		for (const auto& sourceAsset : indexedAssets)
		{
			if (sourceAsset.type != Vans::VansAssetType::PcgSpline ||
				dependencyResult.requiredAssets.count(sourceAsset.guid.ToString()) == 0) continue;
			const auto splines=objectRepository.ResolveLatest<Vans::VansPcgSplineAsset>(sourceAsset.guid);
			const auto terrain=splines?objectRepository.ResolveLatest<Vans::VansTerrainAsset>(splines->terrain):nullptr;
			if (!splines || !terrain) { error="Package spline terrain is unavailable.";return false; }
			const auto cache=Vans::VansPcgSplineFieldStorage::CachePath(projectRoot,sourceAsset.guid);
			auto field=Vans::VansPcgSplineFieldStorage::Load(cache,*splines,terrain,error);
			if (!field)
			{
				field=Vans::VansPcgSplineFieldBuilder::Build(*splines,terrain,{},error);
				if (!field || !Vans::VansPcgSplineFieldStorage::Save(cache,*field,error)) return false;
			}
			cookedPlan.cacheCopies.push_back({cache,fs::relative(cache,projectRoot),false});
		}
		// CPU 作者数据保留原始量化像素，不能仅复制 PNG 后留下空的运行时索引，
		// 也不能被后续 GPU 纹理烘焙覆盖成内存资产加载器无法读取的格式。
		std::unordered_set<std::string> dataPixelGuids;
		for (const auto& sourceAsset : indexedAssets)
		{
			if (sourceAsset.type == Vans::VansAssetType::PcgMask)
			{
				const auto mask = objectRepository.ResolveLatest<Vans::VansPcgMaskAsset>(sourceAsset.guid);
				if (mask) dataPixelGuids.insert(mask->pixelAsset.ToString());
			}
			else if (sourceAsset.type == Vans::VansAssetType::Terrain)
			{
				const auto terrain = objectRepository.ResolveLatest<Vans::VansTerrainAsset>(sourceAsset.guid);
				if (!terrain) continue;
				dataPixelGuids.insert(terrain->heightmap.ToString());
				for (auto guid : terrain->splatmaps)
					if (guid.IsValid()) dataPixelGuids.insert(guid.ToString());
			}
		}
		for (const Vans::VansAssetRecord& sourceAsset : indexedAssets)
		{
			if ((!Vans::VansAssetObjectBootstrapper::Supports(sourceAsset.type) &&
				dataPixelGuids.count(sourceAsset.guid.ToString()) == 0) ||
				Vans::VansGameplayAssetSchemaRegistry::IsGameplayAssetType(sourceAsset.type))
				continue;
			using Type = Vans::VansAssetType;
			const auto type = sourceAsset.type;
			const bool projectAuthoring = (type == Type::Material || type == Type::Shader ||
				type == Type::RenderPass || type == Type::SkinProfile || type == Type::AudioReverbPreset ||
				type == Type::AudioBusSnapshot || type == Type::AudioDuckingRules) &&
				database.Find(sourceAsset.guid).has_value();
			if (sourceAsset.state == Vans::VansAssetState::Missing && !projectAuthoring)
				continue;
			std::error_code sourceError;
			if (!fs::is_regular_file(sourceAsset.sourcePath, sourceError))
			{
				cookedPlan.missingResources.push_back({
					"memory asset source",
					sourceAsset.guid.ToString(),
					sourceAsset.sourcePath.string(),
					{}
				});
				continue;
			}
			Vans::VansPackagedAssetIndexRecord* record = indexedRecord(sourceAsset.guid.ToString());
			if (!record)
			{
				cookedPlan.missingResources.push_back({
					"memory asset index",
					sourceAsset.guid.ToString(),
					sourceAsset.sourcePath.string(),
					{}
				});
				continue;
			}
			const auto ui = projectConfig.assetDirectories.find("ui");
            fs::path uiEntry;
            if (type == Type::UIXaml && ui != projectConfig.assetDirectories.end() &&
                MakeProjectRelative(projectRoot, sourceAsset.sourcePath, uiEntry) &&
                SamePathPrefix(uiEntry, fs::u8path(ui->second)))
            {
                // XAML resolves relative URIs against its owner, including nested dictionaries.
                record->artifactPath = uiEntry.generic_u8string();
                cookedPlan.inputs.emplace(record->artifactPath, sourceAsset.sourcePath);
            }
            else
                record->artifactPath = RegisterSourceFormatCache(
                    sourceAsset.guid.ToString(), sourceAsset.sourcePath, false, cookedPlan).generic_u8string();
			record->artifactFormat = "source";
			if (projectAuthoring)
				record->authoringPath = record->artifactPath;
            if(sourceAsset.type==Vans::VansAssetType::VegetationConfig)
            {
                const auto vegetation=objectRepository.ResolveLatest<Vans::VansVegetationConfigAsset>(sourceAsset.guid);
                if(!vegetation){error="Vegetation tile manifest is unavailable during packaging";return false;}
                std::set<std::string> containers;
                for(const auto& region:vegetation->config.regions)for(const auto& layer:region.layers)
                    for(const auto& tile:layer.instanceTiles)containers.insert(tile.second.container);
                for(const auto& container:containers)
                {
                    std::uint64_t digest=0;
                    if(!Vans::VansPcgPointGenerator::ReadPointIdText(container,digest))
                    {error="Invalid vegetation tile container digest during packaging";return false;}
                    cookedPlan.cacheCopies.push_back({Vans::VansPcgInstanceTileStorage::Path(sourceAsset.sourcePath,container),
                        Vans::VansPcgInstanceTileStorage::Path(record->artifactPath,container),false,digest});
                }
            }
		}
		for (const Vans::VansGameplayPackagedAssetRecord& gameplayAsset : gameplayCook.assets)
		{
			Vans::VansPackagedAssetIndexRecord* record = indexedRecord(gameplayAsset.guid);
			if (!record)
			{
				cookedPlan.missingResources.push_back({ "GAF dependency index",
					gameplayAsset.guid, gameplayAsset.sourcePath.string(),
					gameplayAsset.artifactPath.string() });
				continue;
			}
			fs::path relative;
            if (!MakeProjectRelative(projectRoot, gameplayAsset.artifactPath, relative))
            {
                error = "Invalid gameplay artifact path: " + gameplayAsset.artifactPath.string();
                return false;
            }
            record->artifactPath = relative.generic_string();
            record->artifactFormat = "gaf-cooked";
            record->authoringPath.clear();
            cookedPlan.cacheCopies.push_back({gameplayAsset.artifactPath, relative});
		}

		for (const std::string& guidText : dependencyResult.requiredAssets)
		{
			const auto sourceRecord = findAsset(guidText);
			if (!sourceRecord || sourceRecord->state == Vans::VansAssetState::Missing)
				cookedPlan.missingResources.push_back({ "asset dependency", guidText, {}, {} });
		}

		std::error_code ec;
		for (const auto& mesh : cookedPlan.packagePlan.resourcePlan.meshes)
		{
			const Vans::VansResolvedSceneResourcePath resolved = packageBuildContext.ResolveMesh(mesh);
			const auto sourceRecord = findAsset(mesh.assetGuid);

            const bool sourceMesh = cookedPlan.prewarmResult.sourceMeshes.count(mesh.assetGuid) != 0;
            const bool hasCompatibleArtifact = !sourceMesh && resolved.artifactAvailable && sourceRecord;
			if (hasCompatibleArtifact)
			{
				cookedPlan.artifactCopies.push_back({resolved.artifactPath});
				if (auto* record = indexedRecord(mesh.assetGuid))
				{
					record->artifactPath = resolved.artifactPath.string();
					record->artifactFormat = "imported";
				}
			}
			else
			{
				if (!sourceMesh || !sourceRecord || !fs::is_regular_file(sourceRecord->sourcePath, ec))
				{
					cookedPlan.missingResources.push_back({ "mesh", mesh.name, mesh.path, mesh.artifactPath });
				}
				else if (auto* record = indexedRecord(mesh.assetGuid))
				{
					auto target = Vans::VansDerivedArtifactLayout::PackagedSourceCache(
                        sourceRecord->guid, sourceRecord->sourcePath.filename(), false).path;
                    if (NormalizeLookupPath(sourceRecord->sourcePath.extension()) == ".gltf" &&
                        !RegisterGltfInputs(projectRoot / projectConfig.assetsRoot, sourceRecord->sourcePath,
                            target, cookedPlan, error))
                        return false;
                    cookedPlan.cacheCopies.push_back({sourceRecord->sourcePath, target, false, sourceRecord->sourceHash});
                    record->artifactPath = target.generic_u8string();
					record->artifactFormat = "source";
				}
			}
			ec.clear();
		}

		for (const auto& texture : cookedPlan.packagePlan.resourcePlan.textures)
		{
			const Vans::VansResolvedSceneResourcePath resolved = packageBuildContext.ResolveTexture(texture);
			const bool hasArtifact = resolved.artifactAvailable;
			const bool usesSourceFormat = texture.textureType != 0 ||
				TextureUsesSourceFormat(texture.path) || dataPixelGuids.count(texture.assetGuid) != 0;
			const auto sourceRecord = findAsset(texture.assetGuid);
			if (hasArtifact && sourceRecord && sourceRecord->textureInputKey && !usesSourceFormat)
			{
				cookedPlan.artifactCopies.push_back({resolved.artifactPath, sourceRecord->textureInputKey});
				if (auto* record = indexedRecord(texture.assetGuid))
				{
					record->artifactPath = resolved.artifactPath.string();
					record->artifactFormat = "imported";
				}
			}
			else
			{
				const fs::path sourceFormatPath = texture.textureType == 2
					? (fs::path(texture.path).is_absolute()
						? fs::path(texture.path)
						: projectRoot / texture.path)
					: (sourceRecord ? sourceRecord->sourcePath : fs::path{});
				const bool sourceIsDirectory = fs::is_directory(sourceFormatPath, ec);
				ec.clear();
				if ((!usesSourceFormat && !cookedPlan.prewarmResult.sourceTextures.count(texture.assetGuid)) ||
                    !sourceRecord || (!sourceIsDirectory && !fs::is_regular_file(sourceFormatPath, ec)))
				{
					cookedPlan.missingResources.push_back({ "texture", texture.name, texture.path, texture.artifactPath });
				}
				else if (auto* record = indexedRecord(texture.assetGuid))
				{
					const auto sourceHash = !sourceIsDirectory &&
						sourceFormatPath.lexically_normal() == sourceRecord->sourcePath.lexically_normal()
						? std::optional<std::uint64_t>{sourceRecord->sourceHash} : std::nullopt;
					record->artifactPath = RegisterSourceFormatCache(
						texture.assetGuid, sourceFormatPath, sourceIsDirectory, cookedPlan, sourceHash).generic_string();
					record->artifactFormat = "source";
				}
			}
			ec.clear();
		}

        const auto registerMedia = [&](const auto& media, Vans::VansAssetType type) -> bool
        {
            const auto source = findAsset(media.assetGuid);
            auto* record = indexedRecord(media.assetGuid);
            if (!source || source->type != type || !record || !fs::is_regular_file(source->sourcePath, ec))
            {
                cookedPlan.missingResources.push_back({
                    std::string(Vans::VansAssetDatabase::SerializedTypeName(type)), media.name, media.path, {} });
                return true;
            }
            if (!record->artifactPath.empty())
                return true;
            if (type == Vans::VansAssetType::Audio && projectConfig.packaging.losslessWav)
            {
                Vans::VansCookedAudio audio;
                if (!Vans::CookLosslessWave(*source, database.ArtifactRoot(), prewarmResourceCaches, audio, error))
                {
                    error = "Cannot prepare audio " + media.assetGuid + ": " + error;
                    return false;
                }
                if (!audio.path.empty())
                {
                    fs::path relative;
                    if (!MakeProjectRelative(projectRoot, audio.path, relative))
                    {
                        error = "Audio cache outside project: " + audio.path.u8string();
                        return false;
                    }
                    cookedPlan.cacheCopies.push_back({audio.path, relative, false, audio.hash});
                    record->artifactPath = relative.generic_u8string();
                    record->artifactFormat = "imported";
                    return true;
                }
            }
            const auto relative = Vans::VansDerivedArtifactLayout::PackagedSourceCache(
                source->guid, source->sourcePath.filename(), false).path;
            cookedPlan.cacheCopies.push_back({source->sourcePath, relative, false, source->sourceHash});
            record->artifactPath = relative.generic_u8string();
            record->artifactFormat = "source";
            return true;
        };
        for (const auto& audio : cookedPlan.packagePlan.resourcePlan.audios)
            if (!registerMedia(audio, Vans::VansAssetType::Audio)) return false;
        for (const auto& video : cookedPlan.packagePlan.resourcePlan.videos)
            if (!registerMedia(video, Vans::VansAssetType::Video)) return false;

        // Project shader descriptors are indexed memory assets. The renderer selects
        // compiled stages by program ID and never needs a copy of a GLSL directory.
        for (const auto& shader : cookedPlan.projectShaders)
        {
            const auto* record = indexedRecord(shader.assetGuid);
            if (!record || record->artifactPath.empty())
                cookedPlan.missingResources.push_back({ "shader descriptor", shader.name, {}, {} });
        }

		WriteMissingCookedResourceLog(cookedPlan.missingResources);
		if (!cookedPlan.missingResources.empty())
		{
			error = "Package resource cache closure is incomplete";
			return false;
		}
		VANS_LOG("[PackageResourcePlan] Built plan: "
			<< cookedPlan.packagePlan.resourcePlan.meshes.size() << " meshes, "
			<< cookedPlan.packagePlan.resourcePlan.textures.size() << " textures, "
			<< cookedPlan.missingResources.size() << " missing cooked artifacts");
		return true;
	}


}

namespace Vans
{
	const char* ToString(VansGamePackagePlatform platform)
	{
		switch (platform)
		{
		case VansGamePackagePlatform::Windows: return "Windows";
		default: return "Unknown";
		}
	}

	bool ParseGamePackagePlatform(std::string_view value, VansGamePackagePlatform& platform)
	{
		if (value == "Windows" || value == "windows" || value == "Win64" || value == "win64")
		{
			platform = VansGamePackagePlatform::Windows;
			return true;
		}
		return false;
	}

	VansGamePackageResult VansGamePackageBuilder::Build(const VansGamePackageRequest& request)
    {
        auto frozen = Freeze(request);
        if (!frozen)
            return frozen;
        const auto output = ExistingCanonicalOrAbsolute(request.projectRootPath) / "Builds" /
            ToString(request.platform) / fs::u8path(frozen.outputPath).filename();
        return PackFrozen(frozen.outputPath, output.generic_u8string(), request.overwriteExisting);
    }

    VansGamePackageResult VansGamePackageBuilder::Freeze(const VansGamePackageRequest& request)
    {
		VansGamePackageResult result;

		if (request.projectRootPath.empty())
		{
			result.message = "No project is loaded";
			return result;
		}
		const fs::path projectRoot = ExistingCanonicalOrAbsolute(request.projectRootPath);
		const fs::path binarySourceDirectory = ExistingCanonicalOrAbsolute(
			request.binarySourceDirectory.empty()
				? GetCurrentExecutableDirectory()
				: fs::path(request.binarySourceDirectory));
		fs::path engineRoot = request.engineRootPath.empty()
			? fs::current_path()
			: ExistingCanonicalOrAbsolute(request.engineRootPath);

		std::error_code ec;
		if (!fs::exists(projectRoot, ec) || !fs::is_directory(projectRoot, ec))
		{
			result.message = "Project root does not exist: " + NormalizeForLog(projectRoot);
			return result;
		}
		VansProjectConfig projectConfig;
		VansProjectConfigDiagnostics diagnostics;
		std::string error;
		if (!VansProjectConfigStorage::LoadProjectConfig(
			(projectRoot / "ForestProject.json").string(), projectConfig, error) ||
			!VansProjectConfigValidator::ValidateForSave(projectConfig, diagnostics, error))
		{
			result.message = error;
			return result;
		}

		VansDirectoryMount projectInputs;
		if (const auto mountError = VansMountDirectory(projectRoot, projectInputs))
		{
			result.message = "Cannot mount project package inputs: " + mountError.Message();
			return result;
		}
		const auto normalizeEntry = [&](std::string& value)
		{
			fs::path entry;
			if (const auto invalid = VansNormalizeContentEntry(fs::u8path(value), entry))
			{
				result.message = "Invalid package project path " + value + ": " + invalid.Message();
				return false;
			}
			value = entry.generic_u8string();
			return true;
		};
		for (std::string* value : {&projectConfig.defaultScene, &projectConfig.assetsRoot,
			&projectConfig.importedArtifactRoot, &projectConfig.renderSettings, &projectConfig.navigationSettings,
			&projectConfig.physicsSettings, &projectConfig.collisionLayerSettings, &projectConfig.audioSettings})
			if (!normalizeEntry(*value))
				return result;

		const auto requestedScene = fs::u8path(request.scenePath.empty() ? projectConfig.defaultScene : request.scenePath);
		const auto selectedEntry = requestedScene.is_absolute()
			? ExistingCanonicalOrAbsolute(requestedScene).lexically_relative(projectRoot) : requestedScene;
		fs::path sceneRelativePath;
		fs::path scenePath;
		if (const auto entryError = VansNormalizeContentEntry(selectedEntry, sceneRelativePath))
		{
			result.message = "Scene must be inside the project root: " + entryError.Message();
			return result;
		}
		if (!VansProjectConfigValidator::IsSafeProjectRelativePath(sceneRelativePath.generic_u8string()))
		{
			result.message = "Selected scene is outside the supported project directories";
			return result;
		}
		if (const auto resolveError = projectInputs.ResolvePath(sceneRelativePath, scenePath))
		{
			result.message = "Cannot resolve selected scene: " + resolveError.Message();
			return result;
		}
		projectConfig.defaultScene = sceneRelativePath.generic_u8string();
		const auto assetsRoot = fs::u8path(projectConfig.assetsRoot);
		const auto configuredArtifacts = fs::u8path(projectConfig.importedArtifactRoot);
		for (const auto& entry : {assetsRoot, configuredArtifacts})
		{
			fs::path resolved;
			if (const auto resolve = projectInputs.ResolvePath(entry, resolved))
			{
				result.message = "Cannot resolve project package root " + entry.generic_u8string() + ": " + resolve.Message();
				return result;
			}
		}
		if (SamePathPrefix(assetsRoot, configuredArtifacts))
		{
			result.message = "Project assets root cannot be inside the imported artifact root";
			return result;
		}

		const std::string projectName = SanitizeName(projectRoot.filename().string());
		const std::string sceneName = SanitizeName(scenePath.stem().string());
		const auto artifactRoot = projectRoot / configuredArtifacts;
        const auto platformOutputRoot = VansDerivedArtifactLayout::FrozenPackages(artifactRoot).path /
            ToString(request.platform);
		const std::string packageDirectoryName = projectName + "_" + sceneName;
		const fs::path outputDir = platformOutputRoot / packageDirectoryName;
		if (!SamePathPrefix(ExistingCanonicalOrAbsolute(platformOutputRoot), artifactRoot) ||
            !SamePathPrefix(ExistingCanonicalOrAbsolute(projectRoot / "Builds" / ToString(request.platform)), projectRoot))
		{
			result.message = "Package output path failed safety validation";
			return result;
		}

		auto publication = VansPackagePublication::Begin(outputDir, request.overwriteExisting, error);
		if (!publication)
		{
			result.message = error;
			return result;
		}

		if (!publication->CreateStage(error))
		{
			result.message = error;
			return result;
		}
		const auto& stagingDir = publication->StagePath();
		const fs::path binaryRoot = stagingDir / "Binaries" / ToString(request.platform);
		const fs::path contentRoot = stagingDir / "Content";
		result.outputPath = NormalizeForLog(stagingDir);
		std::uint64_t copiedFiles = 0;
		fs::create_directories(contentRoot / "EngineAssets", ec);
		if (ec)
		{
			result.message = "Cannot create engine content mount: " + ec.message();
			return result;
		}

		const auto copyProjectFile = [&](const fs::path& entry, bool required)
		{
			fs::path source;
			if (const auto resolve = projectInputs.ResolvePath(entry, source))
			{
				error = entry.generic_u8string() + ": " + resolve.Message();
				return false;
			}
			std::error_code statusError;
			const auto status = fs::status(source, statusError);
			if (!required && (!statusError || statusError == std::errc::no_such_file_or_directory)
				&& status.type() == fs::file_type::not_found)
				return true;
			if (statusError || !fs::is_regular_file(status))
			{
				error = "Missing or invalid project package input: " + entry.generic_u8string();
				return false;
			}
			return CopyFileTo(source, contentRoot / entry, copiedFiles, error, true);
		};

		if (!VansProjectConfigStorage::SaveProjectConfig(
			(contentRoot / "ForestProject.json").string(), projectConfig, error) ||
			!copyProjectFile(sceneRelativePath, true) ||
			!copyProjectFile(fs::u8path(projectConfig.renderSettings), true) ||
			!copyProjectFile(fs::u8path(projectConfig.navigationSettings), true) ||
			!copyProjectFile(fs::u8path(projectConfig.physicsSettings), false) ||
			!copyProjectFile(fs::u8path(projectConfig.collisionLayerSettings), false) ||
			!copyProjectFile(fs::u8path(projectConfig.audioSettings), false))
		{
			result.message = error;
			return result;
		}
		++copiedFiles;

		VansProjectRenderSettingsData renderSettings;
		VansNavigationSettings navigationSettings;
		VansGAFProjectConfiguration gafConfiguration;
		std::vector<std::string> renderWarnings;
		if (!VansProjectSettingsStorage::LoadRenderSettings(
			(contentRoot / projectConfig.renderSettings).string(), renderSettings, renderWarnings, error) ||
			!VansNavigationSettingsStorage::Load(
				contentRoot / projectConfig.navigationSettings, navigationSettings, error) ||
			!VansGAFProjectConfiguration::LoadForProject(projectRoot, engineRoot, gafConfiguration, error))
		{
			result.message = "Invalid project package settings: " + error;
			return result;
		}

		VansPackageManifest manifest;
		CookedPackagePlanBuild cookedPlan;
		{
			if (!BuildCookedPackagePlan(projectRoot, engineRoot, scenePath, contentRoot / sceneRelativePath,
				projectConfig, renderSettings, navigationSettings, gafConfiguration,
				request.prewarmResourceCaches, cookedPlan, result.message))
				return result;
			result.missingCookedArtifactCount = cookedPlan.missingResources.size();
		}

		VansRuntimePackagePlan binaries;
		if (!binaries.Resolve(projectConfig.packaging.runtimeProfile, renderSettings.upscalerSettings.backend,
			cookedPlan.packagePlan, request.includeBinaries ? binarySourceDirectory : fs::path{}, result.message))
			return result;
		if (request.includeBinaries)
		{
			for (const auto& id : projectConfig.plugins)
			{
				const auto plugin = VansPluginHost::RelativeBinary(id);
				binaries.files.push_back({plugin, plugin});
			}
			for (const auto& file : binaries.files)
			{
				if (!CopyFileTo(binarySourceDirectory / file.source, binaryRoot / file.destination,
					copiedFiles, result.message, true))
					return result;
			}
		}

		const fs::path packagedShaderArtifacts = contentRoot /
			Vans::VansDerivedArtifactLayout::PackagedShaderArtifacts().path;
		const Vans::VansDerivedArtifactLocation projectShaderCache =
			Vans::VansDerivedArtifactLayout::ProjectShaderCache(projectRoot / projectConfig.importedArtifactRoot);
		if (!CookRuntimeShaders(engineRoot, projectShaderCache.path, cookedPlan.projectShaders,
			packagedShaderArtifacts, copiedFiles, error))
		{
			result.message = error;
			return result;
		}

		// 外部 GAF 模板已由配置加载器并入文档，不随包重复复制作者目录。
		gafConfiguration.settings.templateDirectory = "ProjectSettings/GAFTemplates";
		const auto gafDocuments = VansGAFProjectConfiguration::EncodeDocuments(gafConfiguration);
		const VansSerializedValue* gafRoots[] = {&gafDocuments.settings, &gafDocuments.schemaRegistry,
			&gafDocuments.validationRules, &gafDocuments.templates};
		const auto gafFiles = VansGAFProjectConfiguration::DocumentFileNames();
		for (std::size_t index = 0; index < gafFiles.size(); ++index)
		{
			const auto target = contentRoot / "ProjectSettings" / gafFiles[index];
			if (fs::exists(target, ec) || ec || !VansJsonFileStorage::WriteAtomic(target,
				EncodeSerializedValueJson<nlohmann::json>(*gafRoots[index]), error))
			{
				result.message = "Cannot publish package GAF document " + target.generic_u8string() + " " + error;
				return result;
			}
			++copiedFiles;
		}
		const auto copyProjectDirectory = [&](const fs::path& entry, const auto& filter)
		{
			fs::path source;
			if (const auto resolve = projectInputs.ResolvePath(entry, source))
			{
				error = entry.generic_u8string() + ": " + resolve.Message();
				return false;
			}
			return CopyDirectoryTo(source, contentRoot / entry, filter, copiedFiles, error, true);
		};
        const auto ui = projectConfig.assetDirectories.find("ui");
        if (ui != projectConfig.assetDirectories.end())
        {
            fs::path entry;
            if (VansNormalizeContentEntry(fs::u8path(ui->second), entry) || SamePathPrefix(entry, configuredArtifacts))
            {
                result.message = "Invalid UI content root: " + ui->second;
                return result;
            }
            if (!copyProjectDirectory(entry, [&](const fs::path& relative)
            {
                static const std::unordered_set<std::string> types{
                    ".xaml", ".ttf", ".otf", ".ttc", ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif"};
                return !SamePathPrefix(entry / relative, configuredArtifacts) &&
                    types.count(NormalizeLookupPath(relative.extension())) != 0;
            }))
            {
                result.message = error;
                return result;
            }
        }
		std::unordered_set<std::string> copiedScriptRoots;
		const auto copyScriptRoot = [&](const fs::path& root)
		{
			if (!copiedScriptRoots.insert(NormalizeLookupPath(root)).second)
				return true;
			return copyProjectDirectory(root, [&](const fs::path& relativePath)
			{
				const auto file = root / relativePath;
				return !SamePathPrefix(file, configuredArtifacts) &&
					NormalizeLookupPath(relativePath.extension()) == ".lua";
			});
		};
		// 场景组件的项目相对路径不依赖模块搜索根。
		if (!copyScriptRoot("Scripts"))
		{
			result.message = error;
			return result;
		}
		for (const auto& configuredRoot : projectConfig.scriptSearchPaths)
		{
			if (!copyScriptRoot(fs::u8path(configuredRoot)))
			{
				result.message = error;
				return result;
			}
		}

		{
			std::string bytes;
			nlohmann::ordered_json document;
			VansSceneReflectionProbeConfig reflection;
			if (!VansFileStorage::ReadAllBytes(contentRoot / sceneRelativePath, bytes, error) ||
				!VansJsonDocumentCodec::Parse(bytes, document, error) ||
				!VansSceneReflectionProbeConfigReader::Read(DecodeSerializedValueJson(document), reflection, error))
			{
				result.message = "Cannot build reflection package dependencies: " + error;
				return result;
			}
			if (!reflection.partitions.empty())
			{
				VansDirectoryMount source;
				if (const auto mountError = VansMountDirectory(projectRoot, source))
				{
					result.message = "Cannot mount reflection package source: " + mountError.Message();
					return result;
				}
				if (!VansGraphics::VansReflectionProbePartitionStorage::CopyForPackage(
					source, contentRoot, reflection, copiedFiles, error))
				{
					result.message = error;
					return result;
				}
			}
		}

		{
            for (const auto& artifact : cookedPlan.artifactCopies)
            {
                const auto source = ExistingCanonicalOrAbsolute(artifact.sourcePath);
                fs::path relative;
                if (!MakeProjectRelative(projectRoot, source, relative) ||
                    (artifact.textureInputKey && !VansTextureCooker::IsArtifactCurrent(source, artifact.textureInputKey)))
                {
                    result.message = "Invalid or stale imported artifact: " + NormalizeForLog(source);
                    return result;
                }
                const auto inserted = cookedPlan.inputs.emplace(relative.generic_u8string(), source);
                if (!inserted.second && inserted.first->second != source)
                {
                    result.message = "Conflicting package entry: " + relative.generic_u8string();
                    return result;
                }
            }
            for (const auto& [name, input] : cookedPlan.inputs)
            {
                fs::path entry;
                if (VansNormalizeContentEntry(fs::u8path(name), entry))
                {
                    result.message = "Invalid frozen content path: " + name;
                    return result;
                }
                if (!CopyFileTo(input, contentRoot / entry, copiedFiles, result.message, true))
                    return result;
            }
			for (const CookedPackagePlanBuild::CacheCopy& cacheCopy : cookedPlan.cacheCopies)
			{
				const fs::path destination = contentRoot / cacheCopy.packageRelativePath;
				const bool copied = cacheCopy.directory
					? CopyDirectoryTo(cacheCopy.sourcePath, destination, {}, copiedFiles, error)
                    : CopyFileTo(cacheCopy.sourcePath, destination, copiedFiles, error, true);
				if (!copied)
				{
					result.message = error;
					return result;
				}
				if (cacheCopy.expectedHash)
				{
					Vans::VansFileFingerprint staged;
					if (!Vans::ComputeFileFingerprint(destination, staged, &error) ||
						staged.contentHash != *cacheCopy.expectedHash)
					{
						result.message = "Source input changed before package publication: " +
							NormalizeForLog(cacheCopy.sourcePath);
						return result;
					}
				}
			}

			if (!VansPackagedResourcePlanIO::Save(
				contentRoot / cookedPlan.planRelativePath,
				cookedPlan.packagePlan,
				projectRoot,
				error))
			{
				result.message = error;
				return result;
			}
			++copiedFiles;
		}
		if (request.includeEngineAssets)
		{
			for (const auto* relative : EngineCommonAssetDirectories)
			{
				if (!CopyDirectoryTo(engineRoot / relative, contentRoot / relative, {}, copiedFiles, error, true))
				{
					result.message = error;
					return result;
				}
			}
			for (const auto* relative : EngineCommonAssetFiles)
			{
				if (!CopyFileTo(engineRoot / relative, contentRoot / relative, copiedFiles, error, true))
				{
					result.message = error;
					return result;
				}
			}
		}
        for (const auto& file : request.deploymentFiles)
        {
            fs::path source;
            const auto name = fs::u8path(file);
            const bool module = name.parent_path() == fs::path("Binaries") / ToString(request.platform) &&
                name.extension() == ".dll" && request.includeBinaries;
            const auto target = (module ? binaryRoot : stagingDir) / name.filename();
            if ((!module && name.extension() != ".txt") || projectInputs.ResolvePath(name, source) ||
                fs::exists(target, ec) || ec)
            {
                result.message = "Invalid or conflicting deployment input: " + file;
                return result;
            }
            if (!CopyFileTo(source, target, copiedFiles, result.message, true))
                return result;
            if (module) binaries.files.push_back({name, name.filename()});
        }
        for (const auto& [name, input] : request.scriptInputs)
        {
            fs::path entry, source;
            if (VansNormalizeContentEntry(fs::u8path(name), entry) || entry.extension() != ".lua" ||
                !SamePathPrefix(entry, "Scripts") || !fs::is_regular_file(contentRoot / entry, ec) ||
                projectInputs.ResolvePath(fs::u8path(input), source) || source.extension() != ".lua")
            {
                result.message = "Invalid deployment script: " + name;
                return result;
            }
            if (!CopyFileTo(source, contentRoot / entry, copiedFiles, result.message, true))
                return result;
        }

		if (request.includeBinaries && !binaries.ValidateImports(binaryRoot, result.message))
			return result;
		if (!WriteCookedResourcePlanReport(contentRoot / cookedPlan.reportRelativePath,
			cookedPlan, binaries, result.message))
			return result;
		++copiedFiles;

		manifest.platform = ToString(request.platform);
		manifest.generatedAt = UtcTimestamp();
		manifest.binaryRoot = (fs::path("Binaries") / ToString(request.platform)).generic_string();
		manifest.scene = sceneRelativePath.generic_string();
		manifest.resourcePlan = cookedPlan.planRelativePath.generic_string();
		manifest.resourcePlanReport = cookedPlan.reportRelativePath.generic_string();
		manifest.shaderArtifacts = fs::relative(packagedShaderArtifacts, contentRoot).generic_string();
		manifest.copiedFileCount = copiedFiles + 1;
		if (!VansPackageManifestIO::Save(contentRoot / "ForestPackage.json", manifest, error))
		{
			result.message = error;
			return result;
		}
		++copiedFiles;

		if (!VansSealFrozenPackage(stagingDir, projectConfig.packaging.zstdLevel, error) || !publication->Publish(error))
		{
			result.message = error;
			return result;
		}

		result.success = true;
		result.outputPath = outputDir.generic_u8string();
		result.copiedFileCount = copiedFiles;
		result.missingCookedArtifactCount = cookedPlan.missingResources.size();
		result.message = "Frozen inputs published";
		if (!error.empty())
		{
			result.message += "; " + error;
			VANS_LOG_WARN("[Package] " << error);
		}
		VANS_LOG("[Package] Frozen inputs published: " << result.outputPath
			<< " (" << copiedFiles << " files, missing cooked artifacts="
			<< result.missingCookedArtifactCount << ")");
		return result;
	}
}
