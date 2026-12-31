#include "../AssetCore/Storage/VansShaderAuthoringAssetStorage.h"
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
#include "../AssetCore/VansSurfaceTemplate.h"
#include "../ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../RuntimeUI/Format/VansUIAsset.h"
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
		wchar_t path[32768];
		const auto length = GetModuleFileNameW(nullptr, path, 32768);
		return length && length < 32768 ? fs::path(path).parent_path() : fs::path{};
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
		const auto now = std::time(nullptr);
		std::tm utc{};
		gmtime_s(&utc, &now);
		char buffer[32]{};
		std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
		return buffer;
	}

	void CopyFileTo(const fs::path& source, const fs::path& destination, std::uint64_t& copiedFiles,
		bool required = true)
	{
		const auto status = fs::status(source);
		if (!required && status.type() == fs::file_type::not_found)
			return;
		if (!fs::is_regular_file(status))
			throw std::runtime_error("Cannot read package input: " + NormalizeForLog(source) + " (expected a regular file)");
		fs::create_directories(destination.parent_path());
		fs::copy_file(source, destination, fs::copy_options::overwrite_existing);
		++copiedFiles;
	}

	void CopyDirectoryTo(const fs::path& source, const fs::path& target, std::uint64_t& copiedFiles,
		bool preserveStaged = false, const std::function<bool(const fs::path&)>& include = {})
	{
		if (!fs::exists(source))
			return;
		fs::create_directories(target);
		for (const auto& entry : fs::recursive_directory_iterator(source))
		{
			const auto relative = entry.path().lexically_relative(source);
			const auto destination = target / relative;
			if (GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
				throw std::runtime_error("Invalid linked package input: " + entry.path().u8string());
			if (entry.is_directory())
				fs::create_directories(destination);
			else if ((!include || include(relative)) && !(preserveStaged && fs::is_regular_file(destination)))
				CopyFileTo(entry.path(), destination, copiedFiles);
		}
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
		const Vans::VansProjectRenderSettingsData& settings,
		const std::vector<VansGraphics::VansShaderEntry>& projectShaders,
		const fs::path& packageArtifactRoot,
		std::uint64_t& copiedFiles,
		std::string& error)
	{
		std::vector<Vans::VansShaderArtifactSelection> programs;
		const auto& resources = settings.startupResources;
		if (!VansGraphics::PrepareBuiltInShaderArtifacts(engineRoot, authoringArtifactRoot,
			{resources.rayTracing, resources.rayTracing, resources.depthOfField, resources.debugPreviews, resources.features,
				resources.lightingFeatures, &settings.pathTracing},
			programs, error))
			return false;

		const auto includeRoot = engineRoot / "EngineAssets" / "Shaders";
		for (const auto& shader : projectShaders)
		{
			std::vector<fs::path> files;
			files.reserve(shader.explicitStageFiles.size());
			for (const auto& stage : shader.explicitStageFiles)
				files.emplace_back(stage.second);

			Vans::VansShaderArtifactSelection selection;
            std::vector<std::string> defines;
            if (shader.definition && !shader.definition->inactiveFields.empty())
                defines.emplace_back(Vans::OrdinaryLightingTarget);
			if (!VansGraphics::PrepareShaderProgramForCook(shader.name, shader.relativePath, files,
				includeRoot, authoringArtifactRoot, selection, error, nullptr, defines, shader.definitionPath,
                shader.kind == Vans::VansShaderProgramKind::Compute && files.empty()))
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
		std::map<std::string, std::string> generatedArtifacts;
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
		if (!Vans::VansPackagePathWithin(absolutePath, projectRoot))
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
                    !Vans::VansPackagePathWithin(ExistingCanonicalOrAbsolute(base / entry), base))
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
		nlohmann::ordered_json root;
		root["format"] = "ForestPackageResourcePlanReport";
		root["runtimeProfile"] = binaries.profile;
		if (!binaries.shippingLauncher.empty())
			root["launcherPath"] = binaries.shippingLauncher.generic_u8string();
		auto& files = root["runtimeFiles"] = nlohmann::ordered_json::array();
		for (const auto& file : binaries.files)
			if (binaries.shippingLauncher.empty() || file.destination != "ForestGameLauncher.exe")
				files.push_back(file.destination.generic_u8string());
		root["resourcePlan"] = cookedPlan.planRelativePath.generic_string();
		root["prewarmErrors"] = nlohmann::ordered_json::array();
		root["indexedInputCount"] = cookedPlan.inputs.size();
		root["sourceFormatMeshCount"] = cookedPlan.prewarmResult.sourceMeshes.size();
		root["missingCookedArtifacts"] = nlohmann::ordered_json::array();
		return Vans::VansFileStorage::WriteAtomicBytes(
			reportPath, root.dump(2) + '\n', error);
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
		VANS_LOG("[PackageResourcePlan] assetScanMilliseconds=" << elapsedMs(phaseStart));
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
			builtInErrors, renderSettings.startupResources.features.water, renderSettings.startupResources.lightingFeatures.skin, renderSettings.startupResources.features.weather))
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

		// Filter only the package copy, before dependency discovery and cooking. Never edit the authoring scene.
		const auto& features = renderSettings.startupResources.features;
		const auto& lighting = renderSettings.startupResources.lightingFeatures;
        // 依赖收集和 Cook 使用同一个目标布局，保留原作者资产及其 GUID。
        if (!lighting.skin || !lighting.cloth || !lighting.subsurface)
        {
            for (const auto& record : collectAssets())
            {
                if (record.type != Vans::VansAssetType::Shader) continue;
                const auto source = objectRepository.ResolveLatest<Vans::VansShaderAuthoringAsset>(record.guid);
                if (!source || !((source->surface == "Skin" && !lighting.skin) ||
                    (source->surface == "Cloth" && !lighting.cloth) ||
                    (source->surface == "Subsurface" && !lighting.subsurface))) continue;
                auto target = std::make_shared<Vans::VansShaderAuthoringAsset>(*source);
                std::string reason;
                // 不可降档的定义由用途检查在真正被引用时诊断。
                if (!Vans::CompileOrdinaryLighting(*target, reason)) continue;
                std::string omitted;
                for (const auto& field : target->inactiveFields) omitted += " " + field.key;
                VANS_LOG("[PackageShaderCook] " << record.guid.ToString() << " " << source->surface <<
                    " -> ordinary lighting; inactive:" << omitted);
                const auto metadata = objectRepository.ResolveLatest<Vans::VansAssetMeta>(record.guid);
                const auto targetHash = Vans::ContinueUint64LittleEndianFnv1a64(Vans::AssetObjectContentHash(record), 1);
                if (!objectRepository.Publish<Vans::VansShaderAuthoringAsset>(record.guid, record.type,
                        targetHash, target, {}, error).IsValid() ||
                    !objectRepository.PublishView<Vans::VansAssetMeta>(record.guid, record.type,
                        targetHash, metadata, error).IsValid()) return false;
            }
        }
		if (!features.terrain || !features.vegetation || !features.pcg || !features.water || !lighting.rectLight || !lighting.localReflectionProbe)
		{
			nlohmann::ordered_json staged;
			if (!Vans::VansJsonFileStorage::Read(stagedScenePath, staged, error)) return false;
			bool changed = false;
			auto settings = staged.find("settings");
			if (settings != staged.end() && settings->is_object())
			{
				const auto before = settings->size();
				if (!features.terrain) settings->erase("terrain");
				if (!features.vegetation || !features.pcg) settings->erase("vegetation");
				if (!features.pcg || !features.terrain) settings->erase("pcgSplines");
				if (!features.water) settings->erase("water");
				if (!lighting.localReflectionProbe) settings->erase("reflectionProbes");
				changed = before != settings->size();
			}
			if (!lighting.rectLight && staged.contains("entities"))
				for (auto& entity : staged.at("entities"))
					if (entity.contains("components") && entity.at("components").is_array())
					{
						auto& components = entity.at("components");
						const auto first = std::remove_if(components.begin(), components.end(),
							[](const auto& c) { return c.is_object() && c.value("type", "") == "RectLight"; });
						changed |= first != components.end();
						components.erase(first, components.end());
					}
			if (changed && !Vans::VansJsonFileStorage::WriteAtomic(stagedScenePath, staged, error)) return false;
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
				&builtInDatabase, renderSettings.projectRenderPasses, renderSettings.textureStreaming,
				nullptr, nullptr, features.water, lighting.skin, features.weather);
		VANS_LOG("[PackageResourcePlan] dependencyPlanMilliseconds=" << elapsedMs(phaseStart));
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
			VansGraphics::VansShaderTargetCapabilities target;
            target.features = features;
            target.lightingFeatures = lighting;
            if (!VansGraphics::PrepareSceneShaderPrograms(shaderRequests, context, cookedPlan.projectShaders, error, &target))
				return false;
		}

		{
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
			VANS_LOG("[PackageResourcePlan] prewarm=" << prewarmResourceCaches << " elapsedMilliseconds=" << elapsedMs(phaseStart));
		}
		// Prewarming may refresh artifact keys. Use the same post-warmup records for GAF and the index.
		auto indexedAssets = collectAssets();
		std::sort(indexedAssets.begin(), indexedAssets.end(), [](const auto& a, const auto& b) {
			return a.guid < b.guid;
		});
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
		// Lower the authored mip ceiling before initial residency and stream registration diverge.
		const auto bias = renderSettings.startupResources.textureMipBias;
		if (bias)
			for (auto& texture : cookedPlan.packagePlan.resourcePlan.textures)
				if (texture.needMip && texture.maxResidentDimension && !texture.retainRgba8Pixels)
					texture.maxResidentDimension = (std::max)(1u, texture.maxResidentDimension >> bias);
		cookedPlan.packagePlan.runtimeAssetBindings.clear();
		for (const auto& [alias, guid] : projectConfig.runtimeAssetBindings)
			cookedPlan.packagePlan.runtimeAssetBindings.emplace(alias, guid);
		const std::unordered_set<std::string> packagedGameplayGuids(
			gameplayCook.requiredAssetGuids.begin(), gameplayCook.requiredAssetGuids.end());
		indexedAssets.erase(std::remove_if(indexedAssets.begin(), indexedAssets.end(),
			[&](const Vans::VansAssetRecord& record)
			{
                // 只发布依赖闭包中的程序和共享材质。脚本项目资产和动态绑定已在场景依赖收集中展开。
                if (record.type == Vans::VansAssetType::Shader || record.type == Vans::VansAssetType::Material ||
                    record.type == Vans::VansAssetType::SkinProfile)
                    return dependencyResult.requiredAssets.count(record.guid.ToString()) == 0;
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
            if (type == Type::Shader)
            {
                const auto definition = objectRepository.ResolveLatest<Vans::VansShaderAuthoringAsset>(sourceAsset.guid);
                if (!definition) { error = "Missing shader layout: " + sourceAsset.guid.ToString(); return false; }
                record->artifactPath = Vans::VansDerivedArtifactLayout::PackagedSourceCache(
                    sourceAsset.guid, "layout.fsl", false).path.generic_u8string();
                record->artifactFormat = "shader-layout";
                cookedPlan.generatedArtifacts.emplace(record->artifactPath,
                    Vans::VansShaderAuthoringAssetStorage::EncodeLayout(*definition));
                continue;
            }
			if (type == Type::UIXaml)
			{
				const auto asset = objectRepository.ResolveLatest<VansRuntime::VansUIXamlAsset>(sourceAsset.guid);
				record->artifactPath = Vans::VansDerivedArtifactLayout::PackagedSourceCache(
					sourceAsset.guid, "document.fuib", false).path.generic_u8string();
				record->artifactFormat = "ui-cooked";
				if (!asset || !asset->Encode(cookedPlan.generatedArtifacts[record->artifactPath], error))
				{
					error = "Cannot cook UI asset " + sourceAsset.guid.ToString() + " " + error;
					return false;
				}
				continue;
			}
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
        for (const auto& volume : cookedPlan.packagePlan.resourcePlan.sparseVolumes)
            if (!registerMedia(volume, Vans::VansAssetType::SparseVolume)) return false;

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
    try
    {
		VansGamePackageResult result;

		if (request.projectRootPath.empty())
		{
			result.message = "No project is loaded";
			return result;
		}
		const fs::path projectRoot = ExistingCanonicalOrAbsolute(request.projectRootPath);
		const auto binarySourceDirectory = request.binarySourceDirectory.empty()
			? GetCurrentExecutableDirectory() : ExistingCanonicalOrAbsolute(request.binarySourceDirectory);
		if (request.includeBinaries && binarySourceDirectory.empty())
		{
			result.message = "Cannot resolve executable directory for player binaries";
			return result;
		}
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
		auto& error = result.message;
		if (!VansProjectConfigStorage::LoadProjectConfig(
			(projectRoot / "ForestProject.json").string(), projectConfig, error) ||
			!VansProjectConfigValidator::ValidateForSave(projectConfig, diagnostics, error))
			return result;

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
		if (Vans::VansPackagePathWithin(assetsRoot, configuredArtifacts))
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
		if (!Vans::VansPackagePathWithin(ExistingCanonicalOrAbsolute(platformOutputRoot), artifactRoot) ||
            !Vans::VansPackagePathWithin(ExistingCanonicalOrAbsolute(projectRoot / "Builds" / ToString(request.platform)), projectRoot))
		{
			result.message = "Package output path failed safety validation";
			return result;
		}

		auto publication = VansPackagePublication::Begin(outputDir, request.overwriteExisting, error);
		if (!publication)
			return result;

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

		if (!VansProjectConfigStorage::SaveProjectConfig(
			(contentRoot / "ForestProject.json").string(), projectConfig, error))
			return result;
		++copiedFiles;
		const auto projectSource = [&](const fs::path& entry)
		{
			fs::path source;
			if (const auto issue = projectInputs.ResolvePath(entry, source))
				throw std::runtime_error(entry.generic_u8string() + ": " + issue.Message());
			return source;
		};
		for (const auto& entry : {sceneRelativePath, fs::u8path(projectConfig.renderSettings),
			fs::u8path(projectConfig.navigationSettings)})
			CopyFileTo(projectSource(entry), contentRoot / entry, copiedFiles);
		for (const auto& name : {projectConfig.physicsSettings, projectConfig.collisionLayerSettings, projectConfig.audioSettings})
		{
			const auto entry = fs::u8path(name);
			CopyFileTo(projectSource(entry), contentRoot / entry, copiedFiles, false);
		}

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
			cookedPlan.packagePlan, request.includeBinaries ? binarySourceDirectory : fs::path{},
			projectConfig.projectName, result.message, renderSettings.pathTracing))
			return result;
		if (request.includeBinaries)
		{
			for (const auto& id : projectConfig.plugins)
			{
				const auto plugin = VansPluginHost::RelativeBinary(id);
				binaries.files.push_back({plugin, plugin});
			}
			for (const auto& file : binaries.files)
				CopyFileTo(binarySourceDirectory / file.source, binaryRoot / file.destination, copiedFiles);
		}

		const fs::path packagedShaderArtifacts = contentRoot /
			Vans::VansDerivedArtifactLayout::PackagedShaderArtifacts().path;
		const Vans::VansDerivedArtifactLocation projectShaderCache =
			Vans::VansDerivedArtifactLayout::ProjectShaderCache(projectRoot / projectConfig.importedArtifactRoot);
		if (!CookRuntimeShaders(engineRoot, projectShaderCache.path, renderSettings, cookedPlan.projectShaders,
			packagedShaderArtifacts, copiedFiles, error))
			return result;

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
		std::unordered_set<std::string> copiedScriptRoots;
		const auto copyScriptRoot = [&](const fs::path& root)
		{
			if (!copiedScriptRoots.insert(NormalizeLookupPath(root)).second)
				return;
			CopyDirectoryTo(projectSource(root), contentRoot / root, copiedFiles, true, [&](const fs::path& relativePath)
			{
				const auto file = root / relativePath;
				return !Vans::VansPackagePathWithin(file, configuredArtifacts) &&
					NormalizeLookupPath(relativePath.extension()) == ".lua";
			});
		};
		// 场景组件的项目相对路径不依赖模块搜索根。
		copyScriptRoot("Scripts");
		for (const auto& configuredRoot : projectConfig.scriptSearchPaths)
			copyScriptRoot(fs::u8path(configuredRoot));

		{
			nlohmann::ordered_json document;
			VansSceneReflectionProbeConfig reflection;
			if (!VansJsonFileStorage::Read(contentRoot / sceneRelativePath, document, error) ||
				!VansSceneReflectionProbeConfigReader::Read(DecodeSerializedValueJson(document), reflection, error))
			{
				result.message = "Cannot build reflection package dependencies: " + error;
				return result;
			}
			if (!reflection.partitions.empty())
			{
				if (!VansGraphics::VansReflectionProbePartitionStorage::CopyForPackage(
					projectInputs, contentRoot, reflection, copiedFiles, error))
					return result;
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
            const auto frozenDestination = [&](const std::string& name)
            {
                fs::path entry;
                if (VansNormalizeContentEntry(fs::u8path(name), entry))
                    throw std::runtime_error("Invalid frozen content path: " + name);
                return contentRoot / entry;
            };
            for (const auto& [name, bytes] : cookedPlan.generatedArtifacts)
            {
                const auto target = frozenDestination(name);
                if (cookedPlan.inputs.count(name) || !VansFileStorage::WriteAtomicBytes(target, bytes, error))
                {
                    result.message = "Cannot publish cooked asset " + name + " " + error;
                    return result;
                }
                ++copiedFiles;
            }
            for (const auto& [name, input] : cookedPlan.inputs)
                CopyFileTo(input, frozenDestination(name), copiedFiles);
			for (const CookedPackagePlanBuild::CacheCopy& cacheCopy : cookedPlan.cacheCopies)
			{
				const fs::path destination = contentRoot / cacheCopy.packageRelativePath;
				if (cacheCopy.directory)
					CopyDirectoryTo(cacheCopy.sourcePath, destination, copiedFiles);
				else
					CopyFileTo(cacheCopy.sourcePath, destination, copiedFiles);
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
				return result;
			++copiedFiles;
		}
		if (request.includeEngineAssets)
		{
			for (const auto* relative : EngineCommonAssetDirectories)
				CopyDirectoryTo(engineRoot / relative, contentRoot / relative, copiedFiles, true);
			for (const auto* relative : EngineCommonAssetFiles)
				CopyFileTo(engineRoot / relative, contentRoot / relative, copiedFiles);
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
            CopyFileTo(source, target, copiedFiles);
            if (module) binaries.files.push_back({name, name.filename()});
        }
        for (const auto& [name, input] : request.scriptInputs)
        {
            fs::path entry, source;
            if (VansNormalizeContentEntry(fs::u8path(name), entry) || entry.extension() != ".lua" ||
                !Vans::VansPackagePathWithin(entry, "Scripts") || !fs::is_regular_file(contentRoot / entry, ec) ||
                projectInputs.ResolvePath(fs::u8path(input), source) || source.extension() != ".lua")
            {
                result.message = "Invalid deployment script: " + name;
                return result;
            }
            CopyFileTo(source, contentRoot / entry, copiedFiles);
        }

		if (request.includeBinaries && !binaries.ValidateImports(binaryRoot, binarySourceDirectory, result.message))
			return result;
		if (!binaries.shippingLauncher.empty())
			fs::rename(binaryRoot / "ForestGameLauncher.exe", stagingDir / binaries.shippingLauncher);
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
			return result;
		++copiedFiles;

		if (!VansSealFrozenPackage(stagingDir, projectConfig.packaging.zstdLevel, error) || !publication->Publish(error))
			return result;

		result.success = true;
		result.outputPath = outputDir.generic_u8string();
		result.copiedFileCount = copiedFiles;
		result.missingCookedArtifactCount = cookedPlan.missingResources.size();
		const auto warning = std::move(result.message);
		result.message = "Frozen inputs published";
		if (!warning.empty())
		{
			result.message += "; " + warning;
			VANS_LOG_WARN("[Package] " << warning);
		}
		VANS_LOG("[Package] Frozen inputs published: " << result.outputPath
			<< " (" << copiedFiles << " files, missing cooked artifacts="
			<< result.missingCookedArtifactCount << ")");
		return result;
	}
	catch (const std::exception& ex)
	{
		return {false, ex.what()};
	}
}
