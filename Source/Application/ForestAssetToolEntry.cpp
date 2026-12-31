#include "../EngineCore/AuthoringCore/Navigation/VansNavigationBakePublication.h"
#include "../EngineCore/NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "../EngineCore/AuthoringCore/Pcg/VansPlantLodOrchestrator.h"
#include "../EngineCore/AuthoringCore/Pcg/VansPlantBillboardBuilder.h"
#include "../EngineCore/AuthoringCore/ModelLod/VansModelLodBuilder.h"
#include "../EngineCore/PcgCore/Storage/VansPlantTypeAssetStorage.h"
#include "../EngineCore/AnimationCore/VansAnimatorIO.h"
#include "../EngineCore/AnimationCore/VansAnimationClip.h"
#include "../EngineCore/AnimationCore/VansAnimationClipLoader.h"
#include "../EngineCore/AnimationCore/Storage/VansBoneMaskStorage.h"
#include "../EngineCore/AnimationCore/VansSkinnedMeshLoader.h"
#include "../EngineCore/AnimationCore/Storage/VansAnimationRigStorage.h"
#include "../EngineCore/AnimationCore/Storage/VansBoneMaskStorage.h"
#include "../EngineCore/AnimationCore/Storage/VansRetargetProfileStorage.h"
#include "../EngineCore/AnimationCore/Serialization/VansRetargetProfileJsonCodec.h"
#include "../EngineCore/AnimationCore/Retargeting/VansAnimationRetargetBaker.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/AssetCore/VansAssetDatabase.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Importers/VansModelImporter.h"
#include "../EngineCore/AssetCore/Importers/VansMultiMeshSource.h"
#include "../EngineCore/AssetCore/Importers/VansStaticMeshSource.h"
#include "../EngineCore/AssetCore/Importers/VansAssimpFileReader.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/AssetCore/Storage/VansStagedFileTransaction.h"
#include "../EngineCore/AssetCore/Storage/VansJsonFileStorage.h"
#include "../EngineCore/NavigationCore/VansNavigationBuilder.h"
#include "../EngineCore/NavigationCore/Storage/VansNavigationMeshStorage.h"
#include "../EngineCore/NavigationCore/VansNavigationSource.h"
#include "../EngineCore/SceneCore/VansSceneNavigationGeometry.h"
#include "../EngineCore/NavigationCore/VansNavigationSourceCollector.h"
#include "../EngineCore/PhysicsCore/VansPhysics.h"
#include "../EngineCore/PhysicsCore/VansCollisionLayerManager.h"
#include "../EngineCore/RuntimeCore/VansRuntimePhaseGuard.h"
#include "../EngineCore/SceneCore/VansSceneEnvironmentNodeConfigReader.h"
#include "../EngineCore/TerrainCore/Storage/VansTerrainAssetStorage.h"
#include "../EngineCore/PcgCore/Storage/VansPcgSplineAssetStorage.h"
#include "../EngineCore/PcgCore/VansPcgSplineField.h"
#include "../EngineCore/ProjectSystem/Storage/VansProjectSettingsStorage.h"
#include "../EngineCore/ProjectSystem/VansEnginePaths.h"
#include "../EngineCore/ProjectSystem/VansProjectConfig.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/SceneCore/VansSceneContentBuildPlan.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../EngineCore/SceneCore/Prefab/VansPrefabAsset.h"
#include "../EngineCore/SceneCore/VansSceneRuntimeProjection.h"
#include "../EngineCore/ScriptCore/VansLuaScriptInspectorService.h"
#include "../EngineCore/Util/VansFileFingerprint.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtx/matrix_decompose.hpp>
#include <string>
#include <unordered_map>
#include <vector>
#include "ForestPcgTerrainAdaptation.h"

namespace fs = std::filesystem;

namespace
{
	bool LoadToolSkeletonFromModel(
		const fs::path& modelPath,
		VansGraphics::Skeleton& skeleton,
		std::string& error)
	{
		Vans::VansAssetMeta meta;
		if (!Vans::VansAssetMetaStorage::Load(
			Vans::VansAssetMeta::MetaPathFor(modelPath), meta, error))
		{
			error = "Skeleton model metadata is required: " + error;
			return false;
		}
		return VansGraphics::VansSkinnedMeshLoader::LoadSkeletonFromModelAsset(
			modelPath.string(), Vans::ReadSkeletalMeshImportSettings(meta), skeleton, error);
	}

	enum class Command
	{
		Invalid,
		CookTextures,
		Rewrite,
		Validate,
		ImportAnimationFbx,
		BakeRetargetClips,
		ImportAnimationPoses,
		RebuildAnimationClips,
		RefreshSkeletonSubAssets,
		InspectSkeleton,
		ValidateLuaScript,
		BakeNavigation,
		BuildPcgLods,
		PreviewTreeAO,
		AdaptFixedVegetation,
		BuildModelLods
	};

	struct Options
	{
		Command command = Command::Invalid;
		fs::path projectRoot;
		fs::path engineRoot;
		fs::path sourcePath;
		fs::path localMaskPath;
		fs::path skeletonClipPath;
		fs::path destinationRoot;
		fs::path outputPath;
		fs::path navigationSettingsPath;
        std::string navigationMapId;
		std::vector<fs::path> sourceRoots;
		fs::path scriptPath;
		std::string entryName;
		Vans::VansAssetGuid modelLodMaterial;
		std::vector<float> modelLodRatios;
		float modelLodError = Vans::VansModelLodSettings{}.maximumError;
		float treeAoStrength = 0.7f;
		std::vector<std::string> boneNames;
		bool write = false;
		bool showHelp = false;
	};

	void PrintUsage()
	{
		std::cout
			<< "ForestAssetTool\n"
			<< "Usage:\n"
            << "  ForestAssetTool cook-textures --project <path> (--dry-run|--write)\n"
            << "  ForestAssetTool build-pcg-lods --project <path> --source <asset-relative-vplant> (--dry-run|--write)\n"
            << "  ForestAssetTool preview-tree-ao --project <path> --source <asset-relative-vplant> --output <new-directory> [--strength 0..1] (first variant, LOD0/1)\n"
            << "  ForestAssetTool adapt-fixed-vegetation --project <path> --source <asset-relative-recipe> --settings <project-relative-plan> (--dry-run|--write)\n"
			<< "  ForestAssetTool build-model-lods --project <path> --source <asset-relative-model> --material <guid>"
				" [--ratio <number>]... [--max-error <number>] (--dry-run|--write)\n"
			<< "  ForestAssetTool rewrite-animation-assets --project <path> --dry-run\n"
			<< "  ForestAssetTool rewrite-animation-assets --project <path> --write\n"
			<< "  ForestAssetTool validate-animation-assets --project <path>\n"
			<< "  ForestAssetTool import-animation-fbx --project <path> --source <asset-relative-fbx|gltf|glb>"
				" --skeleton <asset-relative-vclip|model> [--local-mask <asset-relative-vbonemask>]\n"
			<< "  ForestAssetTool rebuild-animation-clips --project <path>"
				" --source-root <path>... --destination-root <asset-relative-directory>"
				" --skeleton <asset-relative-model|none> (--dry-run|--write)\n"
			<< "  ForestAssetTool refresh-skeleton-subassets --project <path>"
				" (--dry-run|--write)\n"
			<< "  ForestAssetTool inspect-skeleton --project <path> --source <asset-relative-model>"
				" [--bone <name>]...\n"
			<< "  ForestAssetTool bake-retarget-clips --project <path> --source <project-relative-manifest> (--dry-run|--write)\n"
			<< "  ForestAssetTool import-animation-poses --project <path> --source <project-relative-json> --skeleton <project-relative-model> --destination-root <asset-relative-directory> (--dry-run|--write)\n"
			<< "  ForestAssetTool validate-lua-script --project <path> --script <project-relative-lua>"
				" --entry <table-name>\n"
			<< "  ForestAssetTool bake-navigation --project <path> --source <project-relative-scene>"
				" --map <map-id> --output <asset-relative-vnavmesh> [--settings <project-relative-json>]"
				" [--engine-root <path>] --write\n";
	}

	bool ParseOptions(int argc, char** argv, Options& options, std::string& error)
	{
		if (argc < 2)
		{
			error = "Missing command.";
			return false;
		}
		const std::string command = argv[1];
		if (command == "cook-textures") options.command = Command::CookTextures;
		else if (command == "rewrite-animation-assets") options.command = Command::Rewrite;
		else if (command == "validate-animation-assets") options.command = Command::Validate;
		else if (command == "import-animation-fbx") options.command = Command::ImportAnimationFbx;
		else if (command == "bake-retarget-clips") options.command = Command::BakeRetargetClips;
		else if (command == "import-animation-poses") options.command = Command::ImportAnimationPoses;
		else if (command == "rebuild-animation-clips") options.command = Command::RebuildAnimationClips;
		else if (command == "refresh-skeleton-subassets") options.command = Command::RefreshSkeletonSubAssets;
		else if (command == "inspect-skeleton") options.command = Command::InspectSkeleton;
		else if (command == "validate-lua-script") options.command = Command::ValidateLuaScript;
		else if (command == "build-pcg-lods") options.command = Command::BuildPcgLods;
		else if (command == "preview-tree-ao") options.command = Command::PreviewTreeAO;
		else if (command == "adapt-fixed-vegetation") options.command = Command::AdaptFixedVegetation;
		else if (command == "build-model-lods") options.command = Command::BuildModelLods;
		else if (command == "bake-navigation") options.command = Command::BakeNavigation;
		else if (command == "--help" || command == "-h") options.showHelp = true;
		else
		{
			error = "Unknown command: " + command;
			return false;
		}

		int modeCount = 0;
		for (int index = 2; index < argc; ++index)
		{
			const std::string argument = argv[index];
			if (argument == "--project")
			{
				if (++index >= argc)
				{
					error = "Missing value for --project.";
					return false;
				}
				options.projectRoot = argv[index];
			}
			else if (argument == "--engine-root")
			{
				if (++index >= argc)
				{
					error = "Missing value for --engine-root.";
					return false;
				}
				options.engineRoot = argv[index];
			}
			else if (argument == "--source")
			{
				if (++index >= argc)
				{
					error = "Missing value for --source.";
					return false;
				}
				options.sourcePath = argv[index];
			}
			else if (options.command == Command::ImportAnimationFbx && argument == "--local-mask")
			{
				if (++index >= argc) { error = "Missing value for --local-mask."; return false; }
				options.localMaskPath = argv[index];
			}
			else if (options.command == Command::BuildModelLods && argument == "--material")
			{
				if (++index >= argc || !Vans::VansAssetGuid::TryParse(argv[index],options.modelLodMaterial))
				{
					error = "Model LOD requires a material GUID.";
					return false;
				}
			}
			else if ((options.command == Command::BuildModelLods && (argument == "--ratio" || argument == "--max-error"))
				|| (options.command == Command::PreviewTreeAO && argument == "--strength"))
			{
				if (++index >= argc)
				{
					error = "Missing value for " + argument;
					return false;
				}
				const std::string_view value=argv[index];
				float number=0.f;
				const auto end=value.data()+value.size();
				const auto parsed=std::from_chars(value.data(),end,number);
				if (parsed.ec!=std::errc{} || parsed.ptr!=end || !std::isfinite(number))
				{
					error = "Invalid value for " + argument;
					return false;
				}
				if (argument=="--ratio") options.modelLodRatios.push_back(number);
				else if (argument=="--strength") options.treeAoStrength=number;
				else options.modelLodError=number;
			}
			else if (argument == "--skeleton")
			{
				if (++index >= argc)
				{
					error = "Missing value for --skeleton.";
					return false;
				}
				options.skeletonClipPath = argv[index];
			}
			else if (argument == "--source-root")
			{
				if (++index >= argc)
				{
					error = "Missing value for --source-root.";
					return false;
				}
				options.sourceRoots.emplace_back(argv[index]);
			}
			else if (argument == "--destination-root")
			{
				if (++index >= argc)
				{
					error = "Missing value for --destination-root.";
					return false;
				}
				options.destinationRoot = argv[index];
			}
			else if (argument == "--output")
			{
				if (++index >= argc)
				{
					error = "Missing value for --output.";
					return false;
				}
				options.outputPath = argv[index];
			}
            else if (argument == "--map")
            {
                if (++index >= argc) { error = "Missing value for --map."; return false; }
                options.navigationMapId = argv[index];
            }
			else if (argument == "--settings")
			{
				if (++index >= argc)
				{
					error = "Missing value for --settings.";
					return false;
				}
				options.navigationSettingsPath = argv[index];
			}
			else if (argument == "--script")
			{
				if (++index >= argc)
				{
					error = "Missing value for --script.";
					return false;
				}
				options.scriptPath = argv[index];
			}
			else if (argument == "--entry")
			{
				if (++index >= argc)
				{
					error = "Missing value for --entry.";
					return false;
				}
				options.entryName = argv[index];
			}
			else if (argument == "--bone")
			{
				if (++index >= argc)
				{
					error = "Missing value for --bone.";
					return false;
				}
				options.boneNames.emplace_back(argv[index]);
			}
			else if (argument == "--dry-run")
			{
				options.write = false;
				++modeCount;
			}
			else if (argument == "--write")
			{
				options.write = true;
				++modeCount;
			}
			else if (argument == "--help" || argument == "-h")
				options.showHelp = true;
			else
			{
				error = "Unknown option: " + argument;
				return false;
			}
		}
		if (options.showHelp) return true;
		if (options.projectRoot.empty())
		{
			error = "--project is required.";
			return false;
		}
		if (options.command == Command::CookTextures && (modeCount != 1 || !options.sourcePath.empty()))
		{
			error = "cook-textures processes the project catalog and requires --dry-run or --write.";
			return false;
		}
		if (options.command == Command::Rewrite && modeCount != 1)
		{
			error = "Rewrite requires exactly one of --dry-run or --write.";
			return false;
		}
		if (options.command == Command::Validate && modeCount != 0)
		{
			error = "Validate does not accept --dry-run or --write.";
			return false;
		}
		if (options.command == Command::ImportAnimationFbx
			&& (modeCount != 0 || options.sourcePath.empty() || options.skeletonClipPath.empty()))
		{
			error = "Import requires --source and --skeleton and does not accept a rewrite mode.";
			return false;
		}
		if (options.command == Command::RebuildAnimationClips
			&& (modeCount != 1 || options.sourceRoots.empty()
				|| options.destinationRoot.empty() || options.skeletonClipPath.empty()))
		{
			error = "Clip rebuild requires --source-root, --destination-root, --skeleton,"
				" and exactly one of --dry-run or --write.";
			return false;
		}
		if (options.command == Command::RefreshSkeletonSubAssets && modeCount != 1)
		{
			error = "Skeleton sub-asset refresh requires exactly one of --dry-run or --write.";
			return false;
		}
		if (options.command == Command::BakeRetargetClips && (modeCount != 1 || options.sourcePath.empty()))
		{ error = "Retarget bake requires --source and exactly one of --dry-run or --write."; return false; }
		if (options.command == Command::ImportAnimationPoses && (modeCount != 1 || options.sourcePath.empty()
			|| options.skeletonClipPath.empty() || options.destinationRoot.empty()))
		{ error = "Pose import requires --source, --skeleton, --destination-root and one write mode."; return false; }
		if (options.command == Command::InspectSkeleton
			&& (modeCount != 0 || options.sourcePath.empty()))
		{
			error = "Skeleton inspection requires --source and does not accept a rewrite mode.";
			return false;
		}
		if (options.command == Command::ValidateLuaScript
			&& (modeCount != 0 || options.scriptPath.empty() || options.entryName.empty()))
		{
			error = "Lua validation requires --script and --entry and does not accept a rewrite mode.";
			return false;
		}
        if (options.command == Command::PreviewTreeAO && (modeCount || options.sourcePath.empty()
            || options.outputPath.empty() || options.treeAoStrength<0 || options.treeAoStrength>1))
        { error="Tree AO preview requires --source, --output, optional --strength in [0,1] and no write mode."; return false; }
        if (options.command == Command::BuildPcgLods && (modeCount != 1 || options.sourcePath.empty()))
        { error = "LOD build requires --source and exactly one of --dry-run or --write."; return false; }
        if(options.command==Command::AdaptFixedVegetation && (modeCount!=1 || options.sourcePath.empty() || options.navigationSettingsPath.empty()))
        {error="Fixed vegetation adaptation requires --source, --settings and one write mode.";return false;}
		if (options.command == Command::BuildModelLods && (modeCount!=1 || options.sourcePath.empty() || !options.modelLodMaterial.IsValid()))
		{ error = "Model LOD build requires --source, --material and exactly one of --dry-run or --write."; return false; }
		if (options.command == Command::BakeNavigation
			&& (modeCount != 1 || !options.write || options.sourcePath.empty()
				|| options.outputPath.empty() || options.navigationMapId.empty()))
		{
			error = "Navigation bake requires --source, --map, --output, and --write.";
			return false;
		}
		if (options.command != Command::BakeNavigation && options.command != Command::AdaptFixedVegetation &&
			(!options.navigationSettingsPath.empty() || !options.navigationMapId.empty()))
		{
			error = "--settings is only valid for bake-navigation or adapt-fixed-vegetation.";
			return false;
		}
		if (options.command != Command::BakeNavigation && !options.engineRoot.empty())
		{
			error = "--engine-root is only valid for bake-navigation.";
			return false;
		}
		return true;
	}

	bool IsWithin(const fs::path& path, const fs::path& root);

	int RefreshSkeletonSubAssets(const fs::path& projectRoot,
		const fs::path& assetsRoot,
		const Options& options)
	{
		Vans::VansAssetDatabase database(assetsRoot);
		const Vans::VansAssetScanResult scan = database.Scan(
			Vans::VansAssetOperationPolicy::ReadOnly());
		if (!scan)
		{
			std::cerr << "Asset database scan failed:";
			for (const std::string& scanError : scan.errors)
				std::cerr << "\n  " << scanError;
			std::cerr << '\n';
			return 2;
		}

		std::vector<Vans::VansAssetRecord> models;
		for (const Vans::VansAssetRecord& record : database.All())
			if (record.type == Vans::VansAssetType::Model)
				models.push_back(record);
		std::sort(models.begin(), models.end(), [](const auto& left, const auto& right) {
			return left.sourcePath.generic_string() < right.sourcePath.generic_string();
		});

		Vans::VansModelImporter importer;
		std::size_t skeletalModels = 0;
		std::size_t changed = 0;
		std::size_t failed = 0;
		std::size_t boneSubAssets = 0;
		for (const Vans::VansAssetRecord& model : models)
		{
			Vans::VansAssetMeta meta;
			std::string error;
			if (!Vans::VansAssetMetaStorage::Load(model.metaPath, meta, error))
			{
				++failed;
				std::cerr << fs::relative(model.sourcePath, projectRoot).generic_string()
					<< ": " << error << '\n';
				continue;
			}
			const auto originalSubAssets = meta.subAssets;
			const Vans::VansSkeletonSubAssetRefreshResult refresh =
				importer.RefreshSkeletonSubAssets(model.sourcePath, meta);
			if (!refresh.succeeded)
			{
				++failed;
				std::cerr << fs::relative(model.sourcePath, projectRoot).generic_string()
					<< ": " << refresh.error << '\n';
				continue;
			}
			if (refresh.hasSkeleton)
				++skeletalModels;
			boneSubAssets += refresh.boneSubAssetCount;
			if (meta.subAssets == originalSubAssets)
				continue;
			++changed;
			if (options.write && !Vans::VansAssetMetaStorage::SaveAtomic(
				model.metaPath, meta, error))
			{
				++failed;
				std::cerr << fs::relative(model.metaPath, projectRoot).generic_string()
					<< ": " << error << '\n';
				continue;
			}
			std::cout << (options.write ? "Refreshed " : "Would refresh ")
				<< fs::relative(model.metaPath, projectRoot).generic_string()
				<< " bones=" << refresh.boneSubAssetCount << '\n';
		}

		std::cout << "Model assets: " << models.size()
			<< ", skeletal models: " << skeletalModels
			<< ", bone sub-assets: " << boneSubAssets
			<< ", metadata changes: " << changed
			<< ", failures: " << failed << '\n';
		if (!options.write && changed > 0)
			std::cout << "Dry run only; rerun with --write to publish atomic metadata updates.\n";
		return failed == 0 ? 0 : 1;
	}

	int InspectSkeleton(const fs::path& projectRoot, const fs::path& assetsRoot,
		const Options& options)
	{
		std::error_code fileError;
		const fs::path sourcePath = fs::weakly_canonical(projectRoot / options.sourcePath, fileError);
		if (fileError || !fs::is_regular_file(sourcePath) || !IsWithin(sourcePath, assetsRoot))
		{
			std::cerr << "Invalid project model source: " << options.sourcePath << '\n';
			return 2;
		}
		VansGraphics::Skeleton skeleton;
		std::string skeletonError;
		if (!LoadToolSkeletonFromModel(sourcePath, skeleton, skeletonError))
		{
			std::cerr << skeletonError << ": " << sourcePath << '\n';
			return 1;
		}
		std::vector<glm::mat4> model(skeleton.bones.size(), glm::mat4(1.0f));
		std::vector<bool> resolved(skeleton.bones.size(), false);
		std::function<const glm::mat4&(int)> resolveModel = [&](int index) -> const glm::mat4&
		{
			if (resolved[static_cast<std::size_t>(index)])
				return model[static_cast<std::size_t>(index)];
			const auto& bone = skeleton.bones[static_cast<std::size_t>(index)];
			model[static_cast<std::size_t>(index)] = bone.parentIndex >= 0
				? resolveModel(bone.parentIndex) * bone.localTransform : bone.localTransform;
			resolved[static_cast<std::size_t>(index)] = true;
			return model[static_cast<std::size_t>(index)];
		};
		nlohmann::json output = {
			{ "source", fs::relative(sourcePath, projectRoot).generic_string() },
			{ "boneCount", skeleton.bones.size() },
			{ "bones", nlohmann::json::array() }
		};
		for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
		{
			const auto& bone = skeleton.bones[index];
			if (!options.boneNames.empty()
				&& std::find(options.boneNames.begin(), options.boneNames.end(), bone.name)
					== options.boneNames.end())
				continue;
			glm::vec3 localScale(1.0f), localTranslation(0.0f), localSkew(0.0f);
			glm::quat localRotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec4 localPerspective(0.0f);
			glm::decompose(bone.localTransform, localScale, localRotation,
				localTranslation, localSkew, localPerspective);
			glm::vec3 modelScale(1.0f), modelTranslation(0.0f), modelSkew(0.0f);
			glm::quat modelRotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec4 modelPerspective(0.0f);
			glm::decompose(resolveModel(static_cast<int>(index)), modelScale, modelRotation,
				modelTranslation, modelSkew, modelPerspective);
			output["bones"].push_back({
				{ "name", bone.name },
				{ "canonicalPath", bone.canonicalPath },
				{ "parent", bone.parentIndex >= 0
					? skeleton.bones[static_cast<std::size_t>(bone.parentIndex)].name : "" },
				{ "localTranslation", { localTranslation.x, localTranslation.y, localTranslation.z } },
				{ "localRotation", { localRotation.w, localRotation.x, localRotation.y, localRotation.z } },
				{ "modelTranslation", { modelTranslation.x, modelTranslation.y, modelTranslation.z } },
				{ "modelRotation", { modelRotation.w, modelRotation.x, modelRotation.y, modelRotation.z } }
			});
		}
		std::cout << output.dump(2) << '\n';
		return 0;
	}

	bool IsWithin(const fs::path& path, const fs::path& root)
	{
		auto pathIt = path.begin();
		auto rootIt = root.begin();
		for (; rootIt != root.end(); ++rootIt, ++pathIt)
			if (pathIt == path.end() || *pathIt != *rootIt)
				return false;
		return true;
	}

	int BakeNavigation(const fs::path& projectRoot, const fs::path& assetsRoot,
		Vans::VansAssetDatabase& database, const Options& options)
	{
		std::error_code fileError;
		const fs::path scenePath = fs::weakly_canonical(
			projectRoot / options.sourcePath, fileError);
		if (fileError || !fs::is_regular_file(scenePath) || !IsWithin(scenePath, projectRoot))
		{
			std::cerr << "Invalid project Scene source: " << options.sourcePath << '\n';
			return 2;
		}

		const fs::path requestedOutput = (projectRoot / options.outputPath).lexically_normal();
		const fs::path outputParent = fs::weakly_canonical(
			requestedOutput.parent_path(), fileError);
		const fs::path outputPath = (outputParent / requestedOutput.filename()).lexically_normal();
		if (fileError || outputPath.extension() != ".vnavmesh" ||
			!IsWithin(outputPath, assetsRoot))
		{
			std::cerr << "Navigation output must be a .vnavmesh file inside Assets: "
				<< options.outputPath << '\n';
			return 2;
		}

		Vans::VansProjectConfig projectConfig;
		if (!projectConfig.LoadFromFile((projectRoot / "ForestProject.json").string()))
		{
			std::cerr << "Could not load ForestProject.json for navigation settings.\n";
			return 1;
		}
		const fs::path requestedSettings = options.navigationSettingsPath.empty()
			? fs::path(projectConfig.navigationSettings)
			: options.navigationSettingsPath;
		const fs::path settingsPath = fs::weakly_canonical(
			projectRoot / requestedSettings, fileError);
		if (fileError || !fs::is_regular_file(settingsPath) ||
			!IsWithin(settingsPath, projectRoot))
		{
			std::cerr << "Invalid project navigation settings: "
				<< requestedSettings << '\n';
			return 2;
		}
		Vans::VansNavigationSettings navigationSettings;
		std::string error;
		if (!Vans::VansNavigationSettingsStorage::Load(
			settingsPath.string(), navigationSettings, error))
		{
			std::cerr << "Could not load navigation settings: " << error << '\n';
			return 1;
		}

		const auto sourceRecords = database.All();
		std::vector<Vans::VansAssetRecord> prefabRecords;
		for (const auto& record : sourceRecords)
			if (record.type == Vans::VansAssetType::Prefab) prefabRecords.push_back(record);
		auto& sourceRepository = Vans::VansProjectManager::Get().GetAssetObjectRepository();
		const auto prefabPublication = Vans::VansAssetObjectBootstrapper::Publish(
			prefabRecords, sourceRepository, sourceRecords);
		if (!prefabPublication)
		{
			for (const auto& prefabError : prefabPublication.errors) std::cerr << prefabError << '\n';
			return 1;
		}
		Vans::SceneDocumentLoadResult loaded = Vans::VansSceneDocumentLoader::Load(
			scenePath, Vans::VansPrefabResolver::FromRepository(sourceRepository));
		if (!loaded)
		{
			std::cerr << "Could not load Scene document: " << scenePath << '\n';
			for (const auto& diagnostic : loaded.diagnostics)
				std::cerr << diagnostic.propertyPointer << ": " << diagnostic.message << '\n';
			return 1;
		}
		const Vans::VansSerializedValue sceneRoot =
			loaded.document->SerializedRootSnapshot();
		const Vans::VansSerializedValue* entities =
			Vans::FindObjectField(sceneRoot, "entities");
		if (entities == nullptr)
		{
			std::cerr << "Could not project Scene for navigation: Scene has no entities.\n";
			return 1;
		}
		Vans::VansSceneContentBuildPlan contentPlan;
		if (!Vans::VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(
			*entities,
			[&database](Vans::VansAssetGuid guid) { return database.Find(guid); },
			contentPlan, error))
		{
			std::cerr << "Could not project Scene for navigation: " << error << '\n';
			return 1;
		}
        const auto* sceneSettings=Vans::FindObjectField(sceneRoot,"settings");
        const auto* terrainValue=sceneSettings?Vans::FindObjectField(*sceneSettings,"terrain"):nullptr;
        if(terrainValue)
        {
            auto terrain=Vans::VansSceneEnvironmentNodeConfigReader::ReadTerrain(*terrainValue);
            Vans::VansAssetGuid guid;
            const auto record=Vans::VansAssetGuid::TryParse(terrain.assetGuid,guid)?database.Find(guid):std::nullopt;
            auto asset=std::make_shared<Vans::VansTerrainAsset>();
            if(!terrain.valid || !record || record->type!=Vans::VansAssetType::Terrain ||
                !Vans::VansTerrainAssetStorage::Load(record->sourcePath,[&](Vans::VansAssetGuid texture)->std::optional<fs::path>
                { const auto source=database.Find(texture); return source?std::optional<fs::path>(source->sourcePath):std::nullopt; },*asset,error))
            { std::cerr<<"Could not resolve navigation Terrain collision: "<<error<<'\n'; return 1; }
            const auto* splines=Vans::FindObjectField(*sceneSettings,"pcgSplines");
            if(splines)
            {
                const auto* id=Vans::FindObjectField(*splines,"guid");
                Vans::VansAssetGuid splineGuid;
                const auto source=id && id->kind==Vans::VansSerializedValue::Kind::String && Vans::VansAssetGuid::TryParse(id->stringValue,splineGuid)?database.Find(splineGuid):std::nullopt;
                Vans::VansPcgSplineAsset spline;
                if(!source || source->type!=Vans::VansAssetType::PcgSpline || !Vans::VansPcgSplineAssetStorage::Load(source->sourcePath,spline,error))
                { std::cerr<<"Could not resolve navigation spline Terrain input: "<<error<<'\n'; return 1; }
                const auto field=Vans::VansPcgSplineFieldBuilder::Build(spline,asset,{},error);
                if(!field) { std::cerr<<"Could not resolve effective navigation Terrain: "<<error<<'\n'; return 1; }
                terrain.asset=field->effectiveTerrain;
            }
            else terrain.asset=std::move(asset);
            contentPlan.terrain=std::move(terrain);
        }
        auto& physics=VansEngine::VansPhysicsSystem::GetInstance();
        if(!physics.Initialize()) { std::cerr<<"Could not initialize CPU collision cooking for navigation\n"; return 1; }
        Vans::VansRuntimePhaseGuard physicsCleanup([&](){physics.Shutdown();});
		std::unordered_map<std::string, Vans::VansTriangleMeshData> meshes;
		const Vans::VansNavigationMeshResolver resolveMesh =
			[&](const std::string& guidText,
				Vans::VansTriangleMeshData& data,
				std::string& resolveError) -> bool
		{
			const auto cached = meshes.find(guidText);
			if (cached != meshes.end())
			{
				data = cached->second;
				resolveError.clear();
				return true;
			}

			Vans::VansAssetGuid guid;
			if (!Vans::VansAssetGuid::TryParse(guidText, guid))
			{
				resolveError = "Navigation collider has an invalid Model GUID: " + guidText;
				return false;
			}
			const auto record = database.Find(guid);
			if (!record || record->type != Vans::VansAssetType::Model ||
				record->state == Vans::VansAssetState::Missing)
			{
				resolveError = "Navigation collider Model is missing: " + guidText;
				return false;
			}
			Vans::VansAssetMeta meta;
			if (!Vans::VansAssetMetaStorage::Load(record->metaPath, meta, resolveError))
				return false;
			const bool isFbx = record->sourcePath.extension() == ".fbx" ||
				record->sourcePath.extension() == ".FBX";
			const bool loadMultiMesh = meta.ReadBoolSetting("loadMultiMesh", isFbx);
			const bool importTangents = meta.ReadBoolSetting("generateTangents", true);
			const float scaleFactor = meta.ReadFloatSetting("scaleFactor", 1.0f);
			if (loadMultiMesh)
			{
				if (!Vans::ReadMultiMeshTriangles(record->sourcePath, importTangents, scaleFactor,
					Vans::ReadSkeletalMeshImportSettings(meta), data, resolveError))
					return false;
			}
			else if (!Vans::ReadStaticMeshTriangles(record->sourcePath, importTangents, scaleFactor, data, resolveError))
				return false;

			meshes.emplace(guidText, data);
			return true;
		};
        std::vector<std::string> collisionLayers;
        const auto& layers=VansEngine::VansCollisionLayerManager::Get();
        for(int i=0;i<layers.GetLayerCount();++i) collisionLayers.push_back(layers.GetLayerName(i));
        Vans::VansNavigationSourceSnapshot snapshot;
        Vans::VansNavigationBuildInput input;
        if(!Vans::VansSceneNavigationGeometry::CaptureSnapshot(contentPlan,Vans::VansProjectManager::Get().GetAssetObjectRepository(),navigationSettings,collisionLayers,resolveMesh,snapshot,error) ||
            !Vans::VansNavigationSourceCollector::Collect(snapshot,navigationSettings,options.navigationMapId,input,error))
        { std::cerr<<"Could not collect Scene navigation sources: "<<error<<'\n'; return 1; }
        for(const auto& excluded:snapshot.exclusions)
            std::cout<<"Excluded PCG source '"<<excluded.id<<"': "<<excluded.reason<<"; instances="<<excluded.instanceCount<<'\n';
        const std::string sourceScene=fs::relative(scenePath,projectRoot).generic_string();
        std::shared_ptr<const Vans::VansNavigationMeshAsset> navigationMesh;
        if(!Vans::VansNavigationBuilder::Build(input,navigationSettings,sourceScene,nullptr,navigationMesh,error))
        { std::cerr<<"Navigation bake failed: "<<error<<'\n'; return 1; }
        const auto& geometry=*input.profiles.front().geometry;

        auto publication=Vans::VansNavigationBakePublication::Prepare(database,
            Vans::VansProjectManager::Get().GetAssetObjectRepository(),navigationMesh,outputPath,error);
        if(!publication || !publication->Commit(error))
        { std::cerr<<"Navigation publication failed: "<<error<<'\n'; return 1; }
        const auto record=publication->Record();
		std::cout << "Navigation bake complete: vertices=" << geometry.VertexCount()
			<< " triangles=" << geometry.TriangleCount()
			<< " skippedZeroAreaTriangles=" << input.profiles.front().skippedZeroAreaTriangles
			<< " tiles=" << navigationMesh->GetTileCount()
			<< " payloadBytes=" << navigationMesh->GetPayloadBytes()
			<< " settings=" << fs::relative(settingsPath, projectRoot).generic_string()
			<< " output=" << fs::relative(outputPath, projectRoot).generic_string();
		std::cout << " guid=" << record.guid.ToString();
		std::cout << '\n';
		return 0;
	}

	int BakeRetargetClips(const fs::path& projectRoot, const fs::path& assetsRoot, const Options& options)
	{
		using namespace VansGraphics;
		std::string error;
		const fs::path manifestPath = fs::weakly_canonical(projectRoot / options.sourcePath);
		if (!IsWithin(manifestPath, projectRoot)) { std::cerr << "Bake manifest must be inside project.\n"; return 2; }
		nlohmann::json manifest;
		if (!Vans::VansJsonFileStorage::Read(manifestPath, manifest, error)) { std::cerr << error << '\n'; return 1; }
		const auto fields = [&](const nlohmann::json& value, std::initializer_list<const char*> names) {
			if (!value.is_object() || value.size() != names.size()) return false;
			for (auto name : names) if (!value.contains(name)) return false;
			return true;
		};
		if (!fields(manifest, {"sourceModel", "targetModel", "targetRig", "profile", "motionRoot", "clips"})
			|| !manifest["clips"].is_array() || manifest["clips"].empty())
		{ std::cerr << "Invalid retarget bake manifest fields.\n"; return 2; }
		const auto resolveInput = [&](const nlohmann::json& value, fs::path& result) {
			if (!value.is_string() || value.get<std::string>().empty()) return false;
			result = fs::weakly_canonical(projectRoot / fs::u8path(value.get<std::string>()));
			return IsWithin(result, projectRoot) && fs::is_regular_file(result);
		};
		fs::path sourceModel, targetModel, rigPath, profilePath;
		if (!resolveInput(manifest["sourceModel"], sourceModel) || !resolveInput(manifest["targetModel"], targetModel)
			|| !resolveInput(manifest["targetRig"], rigPath) || !resolveInput(manifest["profile"], profilePath))
		{ std::cerr << "Bake input must be an existing project file.\n"; return 2; }
		Skeleton sourceSkeleton, importedTarget, targetSkeleton;
		VansAnimationRigAsset rigAsset; VansCompiledAnimationRig rig;
		VansRetargetProfileAsset profile;
		if (!LoadToolSkeletonFromModel(sourceModel, sourceSkeleton, error)
			|| !LoadToolSkeletonFromModel(targetModel, importedTarget, error)
			|| !VansAnimationRigStorage::Load(rigPath, rigAsset, error)
			|| !VansAnimationRigCompiler::BuildRuntimeSkeleton(rigAsset, importedTarget, targetSkeleton, error)
			|| !VansAnimationRigCompiler::Compile(rigAsset, targetSkeleton, rig, error)
			|| !VansRetargetProfileStorage::Load(profilePath, profile, error))
		{ std::cerr << error << '\n'; return 1; }
		VansRetargetRuntimeDesc desc;
		desc.translationScaleMode = profile.translationScaleMode; desc.translationScale = profile.explicitTranslationScale;
		desc.rootAlignment = profile.rootAlignment; desc.targetModelSpaceAlignment = profile.targetModelSpaceAlignment;
		desc.limbChains = profile.limbChains; desc.controlBones = profile.controlBones; desc.boneMappings = profile.boneMappings;
		desc.outputModelRotation = profile.outputModelRotation;
		VansRetargetProcessor audit;
		if (!audit.Build(sourceSkeleton, targetSkeleton, rig, desc)) { std::cerr << "Invalid retarget mapping.\n"; return 1; }
		if (!manifest["motionRoot"].is_string() || sourceSkeleton.FindBoneIndex(manifest["motionRoot"].get<std::string>()) < 0)
		{ std::cerr << "Bake requires an explicit source motionRoot.\n"; return 2; }
		const auto stats = audit.GetStats();
		std::cout << "Retarget source=" << stats.sourceBoneCount << " target=" << stats.targetBoneCount
			<< " mapped=" << stats.mappedBoneCount << " limbs=" << stats.limbChainCount << " scale=" << stats.translationScale << '\n';
		std::unordered_map<std::string, std::vector<VansAnimationClip>> loaded;
		std::unordered_set<std::string> outputs;
		std::vector<fs::path> outputPaths;
		Vans::VansStagedFileTransaction transaction;
		for (const auto& item : manifest["clips"])
		{
			if (!fields(item, {"source", "take", "output", "delta"}) || !item["take"].is_string() || !item["output"].is_string())
			{ std::cerr << "Invalid retarget clip fields.\n"; return 2; }
			fs::path sourcePath;
			if (!resolveInput(item["source"], sourcePath)) { std::cerr << "Missing retarget source.\n"; return 2; }
			const fs::path output = fs::weakly_canonical(projectRoot / fs::u8path(item["output"].get<std::string>()));
			if (!IsWithin(output, assetsRoot) || output.extension() != ".vclip" || !outputs.insert(output.generic_string()).second)
			{ std::cerr << "Retarget outputs must be unique .vclip paths inside Assets.\n"; return 2; }
			const auto key = sourcePath.generic_string();
			if (loaded.find(key) == loaded.end())
			{
				std::vector<VansAnimationClip> clips;
				if (sourcePath.extension() == ".vclip")
				{
					VansAnimationClip clip; Skeleton embedded;
					if (!VansAnimationClipIO::Load(sourcePath.string(), clip, embedded)
						|| embedded.ComputeSignature() != sourceSkeleton.ComputeSignature())
					{ std::cerr << "Source clip does not match the source model Skeleton.\n"; return 1; }
					clips.push_back(std::move(clip));
				}
				else if (!VansSkinnedMeshLoader::ExtractExternAnimationClips(sourcePath.string(), sourceSkeleton, clips))
				{ std::cerr << "Could not extract source animation.\n"; return 1; }
				loaded.emplace(key, std::move(clips));
			}
			const auto& clips = loaded.at(key);
			const std::string take = item["take"].get<std::string>();
			const VansAnimationClip* selected = nullptr;
			for (const auto& clip : clips) if (clip.clipName == take)
			{
				if (selected) { std::cerr << "Ambiguous source take: " << take << '\n'; return 1; }
				selected = &clip;
			}
			if (!selected) { std::cerr << "Missing source take: " << take << '\n'; return 1; }
			VansRetargetBakeSettings bakeSettings;
			if (!item["delta"].is_null())
			{
				const auto& delta = item["delta"];
				if (!fields(delta, {"source", "take", "time", "channels", "weights"}) || !delta["take"].is_string()
					|| !delta["time"].is_number() || !delta["channels"].is_object() || !delta["weights"].is_object())
				{ std::cerr << "Invalid native delta reference or channel mask.\n"; return 2; }
				fs::path referencePath;
				if (!resolveInput(delta["source"], referencePath)) { std::cerr << "Missing native delta reference.\n"; return 2; }
				const auto referenceKey = referencePath.generic_string();
				if (loaded.find(referenceKey) == loaded.end())
				{
					std::vector<VansAnimationClip> references;
					if (!VansSkinnedMeshLoader::ExtractExternAnimationClips(referencePath.string(), sourceSkeleton, references))
					{ std::cerr << "Could not extract delta reference source.\n"; return 1; }
					loaded.emplace(referenceKey, std::move(references));
				}
				for (const auto& reference : loaded.at(referenceKey)) if (reference.clipName == delta["take"].get<std::string>())
				{
					if (bakeSettings.referenceClip) { std::cerr << "Ambiguous native delta reference.\n"; return 1; }
					bakeSettings.referenceClip = &reference;
				}
				if (!bakeSettings.referenceClip) { std::cerr << "Missing native delta reference take.\n"; return 1; }
				bakeSettings.referenceTime = delta["time"].get<float>();
				bakeSettings.nativeDeltaChannels.assign(sourceSkeleton.bones.size(), 0);
				bakeSettings.nativeDeltaWeights.assign(sourceSkeleton.bones.size(), 0);
				if (delta["channels"].size() != delta["weights"].size()) { std::cerr << "Delta channels/weights differ.\n"; return 2; }
				for (const auto& channel : delta["channels"].items())
				{
					const int bone = sourceSkeleton.FindBoneIndex(channel.key());
					if (bone < 0 || !channel.value().is_number_integer() || !delta["weights"].contains(channel.key())
						|| !delta["weights"][channel.key()].is_number()) { std::cerr << "Invalid delta bone channel.\n"; return 2; }
					const int flags = channel.value().get<int>();
					if (flags < 0 || flags > 7) { std::cerr << "Invalid delta TRS flags.\n"; return 2; }
					bakeSettings.nativeDeltaChannels[bone] = static_cast<std::uint8_t>(flags);
					bakeSettings.nativeDeltaWeights[bone] = delta["weights"][channel.key()].get<float>();
				}
			}
			VansAnimationClip sourceClip = *selected;
			if (sourceClip.rootMotion.boneName.empty()) sourceClip.rootMotion.boneName = manifest["motionRoot"].get<std::string>();
			VansAnimationClip baked;
			if (!VansAnimationRetargetBaker::Bake(sourceClip, sourceSkeleton, targetSkeleton, rig, desc, baked, error, bakeSettings))
			{ std::cerr << take << ": " << error << '\n'; return 1; }
			std::string bytes;
			if (!VansAnimationClipBinaryCodec::Encode(baked, targetSkeleton, bytes, error)) { std::cerr << error << '\n'; return 1; }
			if (options.write)
			{
				Vans::VansStagedFile stage;
				if (!Vans::VansFileStorage::StageWriteBytes(output, bytes, stage, error)) { std::cerr << error << '\n'; return 1; }
				transaction.Add(std::move(stage)); outputPaths.push_back(output);
			}
			std::cout << (options.write ? "Staged " : "Inspected ") << output.filename().string()
				<< " duration=" << baked.duration << " bytes=" << bytes.size() << '\n';
		}
		if (options.write)
		{
			if (!transaction.Publish(error)) { std::cerr << error << '\n'; return 1; }
			Vans::VansAssetDatabase database(assetsRoot);
			for (const auto& path : outputPaths)
				if (!database.RegisterOrRefresh(path, Vans::VansAssetOperationPolicy::Authoring(), error))
				{ std::cerr << error << '\n'; return 1; }
		}
		std::cout << "Retarget bake passed clips=" << manifest["clips"].size() << " write=" << options.write << '\n';
		return 0;
	}

	int ImportAnimationPoses(const fs::path& projectRoot, const fs::path& assetsRoot, const Options& options)
	{
		using namespace VansGraphics;
		const auto inputPath=fs::weakly_canonical(projectRoot/options.sourcePath);
		const auto modelPath=fs::weakly_canonical(projectRoot/options.skeletonClipPath);
		const auto destination=fs::weakly_canonical(projectRoot/options.destinationRoot);
		if(!IsWithin(inputPath,projectRoot) || !fs::is_regular_file(inputPath)
			|| !IsWithin(modelPath,projectRoot) || !fs::is_regular_file(modelPath) || !IsWithin(destination,assetsRoot))
		{ std::cerr<<"Pose input/model must be inside project and outputs inside Assets.\n";return 2; }
		std::string error;Skeleton skeleton;
		if(!LoadToolSkeletonFromModel(modelPath,skeleton,error)){std::cerr<<error<<'\n';return 1;}
		nlohmann::json input;
		if(!Vans::VansJsonFileStorage::Read(inputPath,input,error)){std::cerr<<error<<'\n';return 1;}
		auto fields=[](const nlohmann::json& value,std::initializer_list<const char*> names){
			if(!value.is_object() || value.size()!=names.size())return false;
			for(const char* name:names)if(!value.contains(name))return false;return true;};
		if(!fields(input,{"producer","sampleRate","requiredBones","clips"}) || !input["producer"].is_string()
			|| !input["sampleRate"].is_number() || !input["requiredBones"].is_array() || !input["clips"].is_array() || input["clips"].empty())
		{std::cerr<<"Invalid pose exchange fields.\n";return 2;}
		const float sampleRate=input["sampleRate"].get<float>();
		if(!std::isfinite(sampleRate) || sampleRate<=0){std::cerr<<"Invalid pose sampling rate.\n";return 2;}
		std::unordered_set<std::string> required,outputs;
		for(const auto& name:input["requiredBones"])
			if(!name.is_string() || skeleton.FindBoneIndex(name.get<std::string>())<0 || !required.insert(name.get<std::string>()).second)
			{std::cerr<<"Invalid or duplicate required pose bone.\n";return 2;}
		Vans::VansStagedFileTransaction transaction;std::vector<fs::path> published;
		try
		{
			for(const auto& row:input["clips"])
			{
				if(!fields(row,{"alias","asset","duration","delta","tracks","motionSource","motionTake","rootMotionTrack"})
					|| !row["alias"].is_string() || !row["asset"].is_string() || !row["delta"].is_boolean()
					|| !row["duration"].is_number() || !row["tracks"].is_object() || row["tracks"].size()!=required.size()
					|| !row["motionSource"].is_string() || !row["motionTake"].is_string() || !row["rootMotionTrack"].is_array())
				{std::cerr<<"Invalid pose clip fields.\n";return 2;}
				VansAnimationClip clip;clip.clipName=row["alias"].get<std::string>();clip.duration=row["duration"].get<float>();clip.ticksPerSecond=sampleRate;
				if(clip.clipName.empty() || !std::all_of(clip.clipName.begin(),clip.clipName.end(),[](unsigned char c){return std::isalnum(c)||c=='_';})
					|| !outputs.insert(clip.clipName).second || !std::isfinite(clip.duration) || clip.duration<=0)
				{std::cerr<<"Invalid pose clip name/duration.\n";return 2;}
				const bool delta=row["delta"].get<bool>();clip.boneKeyframes.resize(skeleton.bones.size());
				if(delta!=row["rootMotionTrack"].empty()){std::cerr<<"Absolute clips require explicit root travel; delta clips must omit travel.\n";return 2;}
				if(delta)for(auto& track:clip.boneKeyframes)track.push_back({0,glm::vec3(0),glm::quat(1,0,0,0),glm::vec3(1)});
				auto tracks=row["tracks"];if(!delta)tracks["root"]=row["rootMotionTrack"];
				for(const auto& item:tracks.items())
				{
					const int bone=skeleton.FindBoneIndex(item.key());
					if(!required.count(item.key()) || bone<0 || !item.value().is_array() || item.value().empty())
					{std::cerr<<"Invalid pose track bone or key list.\n";return 2;}
					auto& track=clip.boneKeyframes[bone];track.clear();float previous=-1;
					for(const auto& values:item.value())
					{
						if(!values.is_array() || values.size()!=11){std::cerr<<"Pose keys require time+TRS.\n";return 2;}
						std::array<float,11> key{};
						for(std::size_t index=0;index<key.size();++index)
						{if(!values[index].is_number()){std::cerr<<"Pose keys must be numeric.\n";return 2;}key[index]=values[index].get<float>();if(!std::isfinite(key[index]))return 2;}
						const glm::quat rotation(key[7],key[4],key[5],key[6]);
						if(key[0]<0 || key[0]<=previous || key[0]>clip.duration+.0001f || std::abs(glm::dot(rotation,rotation)-1)>1.e-3f
							|| key[8]<=0 || key[9]<=0 || key[10]<=0){std::cerr<<"Invalid pose key ordering, rotation or scale.\n";return 2;}
						track.push_back({key[0],glm::vec3(key[1],key[2],key[3]),glm::normalize(rotation),glm::vec3(key[8],key[9],key[10])});previous=key[0];
					}
					if(track.front().time!=0){std::cerr<<"Pose tracks must begin at zero.\n";return 2;}
				}
				clip.rootMotion.enabled=!delta;clip.rootMotion.boneName="root";clip.rootMotion.forceLock=!delta;clip.rootMotion.lockMode=delta?AnimationRootLockMode::None:AnimationRootLockMode::ReferencePose;
				std::string bytes;if(!VansAnimationClipBinaryCodec::Encode(clip,skeleton,bytes,error)){std::cerr<<error<<'\n';return 1;}
				const auto output=destination/fs::u8path(clip.clipName+".vclip");
				if(options.write){Vans::VansStagedFile staged;if(!Vans::VansFileStorage::StageWriteBytes(output,bytes,staged,error)){std::cerr<<error<<'\n';return 1;}transaction.Add(std::move(staged));published.push_back(output);}
				std::cout<<(options.write?"Staged ":"Inspected ")<<clip.clipName<<" bones="<<skeleton.bones.size()<<" bytes="<<bytes.size()<<'\n';
			}
		}
		catch(const std::exception& exception){std::cerr<<"Pose import rejected: "<<exception.what()<<'\n';return 2;}
		if(options.write)
		{
			if(!transaction.Publish(error)){std::cerr<<error<<'\n';return 1;}
			Vans::VansAssetDatabase database(assetsRoot);
			for(const auto& path:published)if(!database.RegisterOrRefresh(path,Vans::VansAssetOperationPolicy::Authoring(),error)){std::cerr<<error<<'\n';return 1;}
		}
		std::cout<<"Pose import passed clips="<<input["clips"].size()<<" write="<<options.write<<'\n';return 0;
	}

	int ImportAnimationFbx(const fs::path& projectRoot, const fs::path& assetsRoot,
		const Options& options)
	{
		std::error_code fileError;
		const fs::path sourcePath = fs::weakly_canonical(projectRoot / options.sourcePath, fileError);
		std::string sourceExtension = sourcePath.extension().string();
		std::transform(sourceExtension.begin(), sourceExtension.end(), sourceExtension.begin(),
			[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		const bool supportedAnimationSource = sourceExtension == ".fbx"
			|| sourceExtension == ".gltf" || sourceExtension == ".glb";
		if (fileError || !fs::is_regular_file(sourcePath) || !supportedAnimationSource
			|| !IsWithin(sourcePath, assetsRoot))
		{
			std::cerr << "Invalid project animation source: " << options.sourcePath << '\n';
			return 2;
		}

		const fs::path skeletonPath = fs::weakly_canonical(projectRoot / options.skeletonClipPath, fileError);
		if (fileError || !fs::is_regular_file(skeletonPath)
			|| !IsWithin(skeletonPath, assetsRoot))
		{
			std::cerr << "Invalid project skeleton asset: " << options.skeletonClipPath << '\n';
			return 2;
		}

		VansGraphics::VansAnimationClip referenceClip;
		VansGraphics::Skeleton skeleton;
		std::string skeletonExtension = skeletonPath.extension().string();
		std::transform(skeletonExtension.begin(), skeletonExtension.end(), skeletonExtension.begin(),
			[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		bool skeletonLoaded = false;
		if (skeletonExtension == ".vclip")
			skeletonLoaded = VansGraphics::VansAnimationClipIO::Load(
				skeletonPath.string(), referenceClip, skeleton);
		else if (skeletonExtension == ".fbx" || skeletonExtension == ".gltf"
			|| skeletonExtension == ".glb")
		{
			std::string skeletonError;
			skeletonLoaded = LoadToolSkeletonFromModel(
				skeletonPath, skeleton, skeletonError);
			if (!skeletonLoaded && !skeletonError.empty())
				std::cerr << skeletonError << '\n';
		}
		if (!skeletonLoaded || skeleton.bones.empty())
		{
			std::cerr << "Failed to load skeleton asset from: " << skeletonPath << '\n';
			return 1;
		}

		std::vector<VansGraphics::VansAnimationClip> clips;
		if (!VansGraphics::VansSkinnedMeshLoader::ExtractExternAnimationClips(
			sourcePath.string(), skeleton, clips) || clips.empty())
		{
			std::cerr << "Failed to extract animation clips from: " << sourcePath << '\n';
			return 1;
		}

		Vans::VansAssetDatabase database(assetsRoot);
		std::string error;
		if (!database.RegisterOrRefresh(sourcePath, Vans::VansAssetOperationPolicy::Authoring(), error))
		{
			std::cerr << error << '\n';
			return 1;
		}

		const std::string baseName = sourcePath.stem().string();
		for (auto& clip : clips)
		{
			std::string clipName = clip.clipName;
			for (char& character : clipName)
				if (character == ' ' || character == '/' || character == '\\' || character == ':' ||
					character == '|' || character == '?' || character == '*' || character == '"' ||
					character == '<' || character == '>')
					character = '_';
			const fs::path clipPath = sourcePath.parent_path() / (baseName + "_" + clipName + ".vclip");

			int rootIndex = -1;
			for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
				if (skeleton.bones[index].name == "root")
				{
					rootIndex = static_cast<int>(index);
					break;
				}
			if (rootIndex < 0)
				for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
					if (skeleton.bones[index].parentIndex < 0)
					{
						rootIndex = static_cast<int>(index);
						break;
					}
			clip.rootMotion.enabled = true;
			clip.rootMotion.boneName = rootIndex >= 0 ? skeleton.bones[rootIndex].name : "";
			clip.rootMotion.extractTranslation = true;
			clip.rootMotion.extractRotation = true;
			clip.rootMotion.extractScale = false;
			if (!options.localMaskPath.empty())
			{
				VansGraphics::VansBoneMaskAsset mask;
				if (!VansGraphics::VansBoneMaskStorage::Load(options.projectRoot / options.localMaskPath, mask, error) ||
					!VansGraphics::VansAnimationClipLoader::PrepareLocalClip(clip, skeleton,
						VansGraphics::VansBoneMaskCompiler::Compile(mask, skeleton), error))
				{ std::cerr << error << '\n'; return 1; }
			}
			if (!VansGraphics::VansAnimationClipIO::Save(clipPath.string(), clip, skeleton))
			{
				std::cerr << "Failed to publish root-motion clip: " << clipPath << '\n';
				return 1;
			}

			if (!fs::is_regular_file(clipPath)
				|| !database.RegisterOrRefresh(clipPath, Vans::VansAssetOperationPolicy::Authoring(), error))
			{
				std::cerr << (error.empty() ? "Animation clip was not created: " + clipPath.string() : error) << '\n';
				return 1;
			}

			std::cout << "Imported " << fs::relative(clipPath, projectRoot).generic_string()
				<< " clip=\"" << clip.clipName << "\" duration=" << clip.duration
				<< " bones=" << skeleton.bones.size();
			if (rootIndex >= 0 && rootIndex < static_cast<int>(clip.boneKeyframes.size())
				&& !clip.boneKeyframes[rootIndex].empty())
			{
				const auto& keys = clip.boneKeyframes[rootIndex];
				const auto delta = keys.back().position - keys.front().position;
				float maxRootTravel = 0.0f;
				float maxRootRotation = 0.0f;
				for (const auto& key : keys)
				{
					maxRootTravel = std::max(maxRootTravel, glm::length(key.position - keys.front().position));
					const float quaternionDot = std::clamp(
						std::abs(glm::dot(key.rotation, keys.front().rotation)), 0.0f, 1.0f);
					maxRootRotation = std::max(maxRootRotation, 2.0f * std::acos(quaternionDot));
				}
				std::cout << " root=\"" << skeleton.bones[rootIndex].name << "\""
					<< " rootKeys=" << keys.size()
					<< " rootDelta=(" << delta.x << ',' << delta.y << ',' << delta.z << ')'
					<< " maxRootTravel=" << maxRootTravel
					<< " maxRootRotationDegrees=" << maxRootRotation * 57.2957795f;
			}
			std::cout << '\n';
		}
		return 0;
	}

	std::string SanitizeAnimationName(std::string name)
	{
		for (char& character : name)
			if (character == ' ' || character == '/' || character == '\\' || character == ':' ||
				character == '|' || character == '?' || character == '*' || character == '"' ||
				character == '<' || character == '>')
				character = '_';
		return name;
	}

	bool SameRelativeDirectory(const fs::path& sourcePath,
		const fs::path& sourceRoot,
		const fs::path& clipPath,
		const fs::path& destinationRoot)
	{
		std::error_code error;
		const fs::path sourceRelative = fs::relative(sourcePath.parent_path(), sourceRoot, error);
		if (error) return false;
		const fs::path destinationRelative = fs::relative(
			clipPath.parent_path(), destinationRoot, error);
		return !error && sourceRelative.lexically_normal() == destinationRelative.lexically_normal();
	}

	int RebuildAnimationClips(const fs::path& projectRoot,
		const fs::path& assetsRoot,
		const Options& options)
	{
		std::error_code fileError;
		const fs::path destinationRoot = fs::weakly_canonical(
			projectRoot / options.destinationRoot, fileError);
		if (fileError || !fs::is_directory(destinationRoot)
			|| !IsWithin(destinationRoot, assetsRoot))
		{
			std::cerr << "Invalid Animation Clip destination root: "
				<< options.destinationRoot << '\n';
			return 2;
		}

		VansGraphics::Skeleton skeleton;
		const bool skeletal = options.skeletonClipPath != "none";
		if (skeletal)
		{
			const fs::path skeletonPath = fs::weakly_canonical(
				projectRoot / options.skeletonClipPath, fileError);
			if (fileError || !fs::is_regular_file(skeletonPath)
				|| !IsWithin(skeletonPath, assetsRoot))
			{
				std::cerr << "Invalid Skeleton model asset: " << options.skeletonClipPath << '\n';
				return 2;
			}
			std::string skeletonError;
			if (!LoadToolSkeletonFromModel(skeletonPath, skeleton, skeletonError))
			{
				std::cerr << skeletonError << '\n';
				return 1;
			}
		}

		std::vector<fs::path> sourceRoots;
		std::vector<fs::path> sourceFiles;
		for (const fs::path& configuredRoot : options.sourceRoots)
		{
			fs::path root = configuredRoot.is_absolute()
				? configuredRoot : projectRoot / configuredRoot;
			root = fs::weakly_canonical(root, fileError);
			if (fileError || !fs::is_directory(root))
			{
				std::cerr << "Invalid animation source root: " << configuredRoot << '\n';
				return 2;
			}
			sourceRoots.push_back(root);
			for (fs::recursive_directory_iterator iterator(root,
				fs::directory_options::skip_permission_denied, fileError), end;
				iterator != end; iterator.increment(fileError))
			{
				if (fileError)
				{
					std::cerr << "Animation source scan failed: " << fileError.message() << '\n';
					return 2;
				}
				if (!iterator->is_regular_file()) continue;
				std::string extension = iterator->path().extension().string();
				std::transform(extension.begin(), extension.end(), extension.begin(),
					[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
				if (extension == ".fbx")
					sourceFiles.push_back(iterator->path());
			}
		}
		std::sort(sourceFiles.begin(), sourceFiles.end());
		sourceFiles.erase(std::unique(sourceFiles.begin(), sourceFiles.end()), sourceFiles.end());

		std::vector<fs::path> clipFiles;
		for (fs::recursive_directory_iterator iterator(destinationRoot,
			fs::directory_options::skip_permission_denied, fileError), end;
			iterator != end; iterator.increment(fileError))
		{
			if (fileError)
			{
				std::cerr << "Animation Clip scan failed: " << fileError.message() << '\n';
				return 2;
			}
			if (iterator->is_regular_file() && iterator->path().extension() == ".vclip")
				clipFiles.push_back(iterator->path());
		}
		std::sort(clipFiles.begin(), clipFiles.end());

		std::size_t rebuilt = 0;
		std::size_t failed = 0;
		for (const fs::path& clipPath : clipFiles)
		{
			const std::string clipStem = clipPath.stem().string();
			const fs::path* matchedSource = nullptr;
			std::size_t bestScore = 0;
			bool ambiguous = false;
			for (const fs::path& sourcePath : sourceFiles)
			{
				const std::string sourceStem = sourcePath.stem().string();
				if (clipStem.size() <= sourceStem.size()
					|| clipStem.compare(0, sourceStem.size(), sourceStem) != 0
					|| clipStem[sourceStem.size()] != '_')
					continue;
				std::size_t score = sourceStem.size();
				for (const fs::path& sourceRoot : sourceRoots)
					if (IsWithin(sourcePath, sourceRoot)
						&& SameRelativeDirectory(sourcePath, sourceRoot,
							clipPath, destinationRoot))
					{
						score += 1000000;
						break;
					}
				if (score > bestScore)
				{
					matchedSource = &sourcePath;
					bestScore = score;
					ambiguous = false;
				}
				else if (score == bestScore && matchedSource && *matchedSource != sourcePath)
					ambiguous = true;
			}

			const std::string relativeClip = fs::relative(
				clipPath, projectRoot).generic_string();
			if (!matchedSource || ambiguous)
			{
				++failed;
				std::cerr << relativeClip << ": "
					<< (!matchedSource ? "no matching source FBX" : "ambiguous source FBX") << '\n';
				continue;
			}

			const std::string desiredAnimationName = clipStem.substr(
				matchedSource->stem().string().size() + 1);
			Vans::VansAssimpFileReader importer;
			const aiScene* scene = importer.ReadFile(*matchedSource,
				aiProcess_Triangulate | aiProcess_FlipUVs);
			if (!scene || !scene->HasAnimations())
			{
				++failed;
				std::cerr << relativeClip << ": source FBX has no readable animation ("
					<< importer.GetErrorString() << ")\n";
				continue;
			}

			const aiAnimation* matchedAnimation = nullptr;
			for (unsigned int index = 0; index < scene->mNumAnimations; ++index)
			{
				std::string animationName = scene->mAnimations[index]->mName.C_Str();
				if (animationName.empty())
					animationName = matchedSource->stem().string() + "_clip" + std::to_string(index);
				if (SanitizeAnimationName(std::move(animationName)) == desiredAnimationName)
				{
					matchedAnimation = scene->mAnimations[index];
					break;
				}
			}
			if (!matchedAnimation)
			{
				++failed;
				std::cerr << relativeClip << ": animation '" << desiredAnimationName
					<< "' does not exist in " << matchedSource->string() << '\n';
				continue;
			}

			if (options.write)
			{
				VansGraphics::VansAnimationClip clip;
				VansGraphics::VansSkinnedMeshLoader::ExtractClipFromAssimp(
					matchedAnimation, skeleton, clip, scene);
				clip.clipName = desiredAnimationName;
				int rootIndex = -1;
				const auto namedRoot = skeleton.boneNameToIndex.find("root");
				if (namedRoot != skeleton.boneNameToIndex.end())
					rootIndex = namedRoot->second;
				else
					for (std::size_t index = 0; index < skeleton.bones.size(); ++index)
						if (skeleton.bones[index].parentIndex < 0)
						{
							rootIndex = static_cast<int>(index);
							break;
						}
				clip.rootMotion.enabled = skeletal;
				clip.rootMotion.boneName = rootIndex >= 0
					? skeleton.bones[static_cast<std::size_t>(rootIndex)].name : "";
				clip.rootMotion.extractTranslation = true;
				clip.rootMotion.extractRotation = true;
				clip.rootMotion.extractScale = false;
				if (!VansGraphics::VansAnimationClipIO::Save(
					clipPath.string(), clip, skeleton))
				{
					++failed;
					std::cerr << relativeClip << ": failed to publish rebuilt clip\n";
					continue;
				}
			}
			++rebuilt;
			std::cout << (options.write ? "Rebuilt " : "Would rebuild ")
				<< relativeClip << " <- " << matchedSource->string() << '\n';
		}

		std::cout << "Animation Clips: " << clipFiles.size()
			<< ", rebuilt: " << rebuilt << ", failures: " << failed << '\n';
		return failed == 0 ? 0 : 1;
	}

	bool ContainsForbiddenGenerationField(const nlohmann::json& value, std::string& field)
	{
		if (value.is_object())
		{
			for (auto member = value.begin(); member != value.end(); ++member)
			{
				if (member.key() == "version" || member.key() == "schemaVersion"
					|| member.key() == "formatVersion")
				{
					field = member.key();
					return true;
				}
				if (ContainsForbiddenGenerationField(member.value(), field)) return true;
			}
		}
		else if (value.is_array())
			for (const auto& item : value)
				if (ContainsForbiddenGenerationField(item, field)) return true;
		return false;
	}

	bool ProcessAnimator(const fs::path& path, bool write, bool requireCanonical,
		std::size_t& changed, std::string& error)
	{
		nlohmann::json source;
		if (!Vans::VansJsonFileStorage::Read(path, source, error)) return false;
		std::string forbiddenField;
		if (ContainsForbiddenGenerationField(source, forbiddenField))
		{
			error = "Forbidden generation field '" + forbiddenField + "'.";
			return false;
		}
		VansGraphics::AnimatorAssetData asset;
		if (!VansGraphics::VansAnimatorIO::DeserializeFromJsonObject(source, asset, error)) return false;
		nlohmann::json canonical;
		if (!VansGraphics::VansAnimatorIO::SerializeToJsonObject(asset, canonical, error)) return false;
		if (source == canonical) return true;
		++changed;
		if (requireCanonical && !write)
		{
			error = "Asset is valid but is not in canonical form.";
			return false;
		}
		if (write && !VansGraphics::VansAnimatorIO::Save(path.string(), asset, error)) return false;
		return true;
	}

	bool ProcessBoneMask(const fs::path& path, bool write, bool requireCanonical,
		std::size_t& changed, std::string& error)
	{
		nlohmann::json source;
		if (!Vans::VansJsonFileStorage::Read(path, source, error)) return false;
		std::string forbiddenField;
		if (ContainsForbiddenGenerationField(source, forbiddenField))
		{
			error = "Forbidden generation field '" + forbiddenField + "'.";
			return false;
		}
		VansGraphics::VansBoneMaskAsset asset;
		if (!VansGraphics::VansBoneMaskStorage::DeserializeFromJsonObject(source, asset, error)) return false;
		nlohmann::json canonical;
		if (!VansGraphics::VansBoneMaskStorage::SerializeToJsonObject(asset, canonical, error)) return false;
		if (source == canonical) return true;
		++changed;
		if (requireCanonical && !write)
		{
			error = "Asset is valid but is not in canonical form.";
			return false;
		}
		if (write && !VansGraphics::VansBoneMaskStorage::SaveAtomic(path, asset, error)) return false;
		return true;
	}

	bool ProcessAnimationClip(const fs::path& path, bool write, bool requireCanonical,
		std::size_t& changed, std::string& error)
	{
		VansGraphics::VansAnimationClip clip;
		VansGraphics::Skeleton skeleton;
		if (!VansGraphics::VansAnimationClipIO::Load(path.string(), clip, skeleton))
		{
			error = "Animation Clip cannot be loaded by the current binary envelope.";
			return false;
		}

		VansGraphics::VansAnimationClipInfo info;
		if (VansGraphics::VansAnimationClipIO::Peek(path.string(), info))
			return true;

		++changed;
		if (requireCanonical && !write)
		{
			error = "Animation Clip is valid but is not self-contained canonical form.";
			return false;
		}
		if (write && !VansGraphics::VansAnimationClipIO::Save(path.string(), clip, skeleton))
		{
			error = "Failed to publish the canonical Animation Clip atomically.";
			return false;
		}
		return true;
	}

	bool ProcessAnimationRig(const fs::path& path,
		bool write,
		bool requireCanonical,
		Vans::VansAssetDatabase& database,
		std::unordered_map<std::string, VansGraphics::Skeleton>& skeletonCache,
		std::size_t& changed,
		std::string& error)
	{
		nlohmann::json source;
		if (!Vans::VansJsonFileStorage::Read(path, source, error))
			return false;
		std::string forbiddenField;
		if (ContainsForbiddenGenerationField(source, forbiddenField))
		{
			error = "Forbidden generation field '" + forbiddenField + "'.";
			return false;
		}

		VansGraphics::VansAnimationRigAsset asset;
		if (!VansGraphics::VansAnimationRigStorage::DeserializeFromJsonObject(source, asset, error))
			return false;
		nlohmann::json canonical;
		if (!VansGraphics::VansAnimationRigStorage::SerializeToJsonObject(asset, canonical, error))
			return false;

		Vans::VansAssetGuid skeletonGuid;
		if (!Vans::VansAssetGuid::TryParse(asset.skeletonGuid, skeletonGuid))
		{
			error = "Animation Rig skeletonGuid is invalid.";
			return false;
		}
		const auto skeletonRecord = database.Find(skeletonGuid);
		if (!skeletonRecord || skeletonRecord->type != Vans::VansAssetType::Model)
		{
			error = "Animation Rig skeletonGuid does not resolve to a Model asset.";
			return false;
		}

		auto skeletonIt = skeletonCache.find(asset.skeletonGuid);
		if (skeletonIt == skeletonCache.end())
		{
			VansGraphics::Skeleton skeleton;
			if (!LoadToolSkeletonFromModel(skeletonRecord->sourcePath, skeleton, error))
				return false;
			skeletonIt = skeletonCache.emplace(asset.skeletonGuid, std::move(skeleton)).first;
		}

		VansGraphics::VansCompiledAnimationRig compiledRig;
		if (!VansGraphics::VansAnimationRigCompiler::Compile(
			asset, skeletonIt->second, compiledRig, error))
			return false;

		if (source == canonical)
			return true;
		++changed;
		if (requireCanonical && !write)
		{
			error = "Asset is valid but is not in canonical form.";
			return false;
		}
		if (write && !VansGraphics::VansAnimationRigStorage::SaveAtomic(path, asset, error))
			return false;
		return true;
	}

	bool ProcessRetargetProfile(const fs::path& path,
		bool write,
		bool requireCanonical,
		std::size_t& changed,
		std::string& error)
	{
		nlohmann::json source;
		if (!Vans::VansJsonFileStorage::Read(path, source, error))
			return false;
		VansGraphics::VansRetargetProfileAsset asset;
		if (!VansGraphics::VansRetargetProfileJsonCodec::Decode(
			source, asset, error))
			return false;
		nlohmann::json canonical;
		if (!VansGraphics::VansRetargetProfileJsonCodec::Encode(
			asset, canonical, error))
			return false;
		if (source == canonical)
			return true;
		++changed;
		if (requireCanonical && !write)
		{
			error = "Asset is valid but is not in canonical form.";
			return false;
		}
		return !write || VansGraphics::VansRetargetProfileStorage::SaveAtomic(path, asset, error);
	}

    int BuildPcgLods(const fs::path& assetsRoot, const Options& options)
    {
        const auto path=fs::weakly_canonical(assetsRoot/options.sourcePath);
        if (!IsWithin(path,assetsRoot)) { std::cerr<<"Plant must be inside project Assets.\n";return 2; }
        Vans::VansAssetDatabase database(assetsRoot);
        const auto scan=database.Scan(Vans::VansAssetOperationPolicy::ReadOnly());
        if(!scan){for(const auto& error:scan.errors)std::cerr<<error<<'\n';return 2;}
        Vans::VansPlantTypeAsset plant;std::string error;
        if(!Vans::VansPlantTypeAssetStorage::Load(path,plant,error)){std::cerr<<error<<'\n';return 1;}
        if(options.command==Command::PreviewTreeAO)
        {
            if(plant.category!=Vans::VansPlantCategory::Tree || plant.variants.empty())
            {std::cerr<<"Preview needs a tree variant.\n";return 2;}
            const auto output=fs::weakly_canonical(fs::absolute(options.outputPath));
            if(!Vans::VansPlantBillboardBuilder::PreviewVertexAO(database,plant.variants.front(),output,options.treeAoStrength,error))
            {std::cerr<<error<<'\n';return 1;}
            std::cout<<"Tree AO preview: "<<plant.variants.front().id<<" -> "<<output<<'\n';
            return 0;
        }
        Vans::VansPlantTypeAsset built;
        std::vector<Vans::VansPlantLodVariantSummary> summaries;
        const auto mode=options.write?Vans::VansModelLodBuildMode::Publish:Vans::VansModelLodBuildMode::Inspect;
        if(!Vans::VansPlantLodOrchestrator::Build(database,plant,mode,built,summaries,error))
        {std::cerr<<error<<'\n';return 1;}
        for(const auto& summary:summaries){
            std::cout<<summary.variantId<<" key="<<summary.buildKey;
            for(size_t l=0;l<summary.triangleCounts.size();++l)
                std::cout<<" LOD"<<l+1<<"="<<summary.triangleCounts[l];
            std::cout<<'\n';
        }
        if(options.write&&!Vans::VansPlantTypeAssetStorage::SaveAtomic(path,built,error))
        {std::cerr<<error<<'\n';return 1;}
        return 0;
    }

	int BuildModelLods(const fs::path& assetsRoot,const Options& options)
	{
		const auto path=fs::weakly_canonical(assetsRoot/options.sourcePath);
		if (!IsWithin(path,assetsRoot)) { std::cerr<<"Model must be inside project Assets.\n";return 2; }
		Vans::VansAssetDatabase database(assetsRoot);
		const auto scan=database.Scan(Vans::VansAssetOperationPolicy::ReadOnly());
		if (!scan) { for (const auto& issue:scan.errors) std::cerr<<issue<<'\n';return 2; }
		Vans::VansAssetMeta meta;
		std::string error;
		if (!Vans::VansAssetMetaStorage::Load(Vans::VansAssetMeta::MetaPathFor(path),meta,error))
		{ std::cerr<<error<<'\n';return 1; }
		Vans::VansModelLodSettings settings;
		if (!options.modelLodRatios.empty()) settings.ratios=options.modelLodRatios;
		settings.maximumError=options.modelLodError;
		Vans::VansModelLodAsset result;
		const auto mode=options.write?Vans::VansModelLodBuildMode::Publish:Vans::VansModelLodBuildMode::Inspect;
		if (!Vans::VansModelLodBuilder::Build(database,{{meta.guid,options.modelLodMaterial}},settings,mode,
			Vans::VansModelLodGeometryPurpose::ModelRenderer,result,error))
		{ std::cerr<<error<<'\n';return 1; }
		std::cout<<"Model LOD key="<<result.buildKey<<'\n';
		for (size_t level=0;level<result.levels.size();++level)
			for (const auto& part:result.levels[level].parts)
				std::cout<<"LOD"<<level+1<<" model="<<part.model.ToString()<<" triangles="<<part.triangleCount
					<<" error="<<part.error<<'\n';
		return 0;
	}

	int Run(const Options& options)
	{
		std::error_code fileError;
		const fs::path projectRoot = fs::weakly_canonical(options.projectRoot, fileError);
		if (fileError || !fs::is_directory(projectRoot))
		{
			std::cerr << "Invalid project root: " << options.projectRoot << '\n';
			return 2;
		}
		if (options.command == Command::CookTextures)
		{
			Vans::VansProjectConfig config;
			if (!config.LoadFromFile((projectRoot / "ForestProject.json").string()))
				return 1;
			Vans::VansAssetDatabase catalog(projectRoot / config.assetsRoot, projectRoot / config.importedArtifactRoot);
			const auto scan = catalog.Scan(Vans::VansAssetOperationPolicy::ReadOnly(), options.write);
			for (const auto& error : scan.errors)
				std::cerr << error << '\n';
			if (!scan) return 2;

			std::size_t current = 0, pending = 0, failed = 0, source = 0;
			for (const auto& record : catalog.All())
			{
				if (record.type != Vans::VansAssetType::Texture || record.state == Vans::VansAssetState::Missing)
					continue;
				if (!record.textureInputKey) { ++source; continue; }
				if (!record.artifactPath.empty()) { ++current; continue; }
				++pending;
				if (!options.write)
				{
					std::cout << record.sourcePath.u8string() << '\n';
					continue;
				}
				const auto result = catalog.EnsureTextureArtifact(record.guid);
				if (!result.HasArtifact())
				{
					++failed;
					std::cerr << record.sourcePath.u8string() << " " << result.error << '\n';
				}
			}
			std::cout << "Textures current=" << current << " source=" << source
				<< (options.write ? " prepared=" : " pending=") << pending - failed << " failed=" << failed << '\n';
			return failed ? 1 : 0;
		}
		if (options.command == Command::ValidateLuaScript)
		{
			Vans::VansProjectConfig config;
			if (!config.LoadFromFile((projectRoot / "ForestProject.json").string()))
				return 1;
			const auto result = Vans::VansLuaScriptInspectorService::BuildDefaultFieldData(
				projectRoot, config.scriptSearchPaths, options.scriptPath.generic_string(), options.entryName);
			if (!result)
			{
				std::cerr << result.message << '\n';
				return 1;
			}
			std::cout << "Lua script valid: " << options.scriptPath.generic_string()
				<< " entry=\"" << options.entryName << "\" fields=" << result.fields.size() << '\n';
			return 0;
		}
		const fs::path assetsRoot = projectRoot / "Assets";
		if (!fs::is_directory(assetsRoot))
		{
			std::cerr << "Project has no Assets directory: " << assetsRoot << '\n';
			return 2;
		}
		if (options.command == Command::BuildPcgLods || options.command == Command::PreviewTreeAO)
            return BuildPcgLods(fs::weakly_canonical(assetsRoot),options);
		if (options.command == Command::BuildModelLods)
			return BuildModelLods(fs::weakly_canonical(assetsRoot),options);
		if (options.command == Command::ImportAnimationFbx)
			return ImportAnimationFbx(projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::BakeRetargetClips)
			return BakeRetargetClips(projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::ImportAnimationPoses)
			return ImportAnimationPoses(projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::RebuildAnimationClips)
			return RebuildAnimationClips(
				projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::RefreshSkeletonSubAssets)
			return RefreshSkeletonSubAssets(
				projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::InspectSkeleton)
			return InspectSkeleton(projectRoot, fs::weakly_canonical(assetsRoot), options);
		if (options.command == Command::BakeNavigation)
		{
			std::string engineRoot;
			std::string projectError;
			if (!options.engineRoot.empty())
			{
				engineRoot = options.engineRoot.generic_string();
			}
			else if (!Vans::VansEnginePaths::DiscoverEngineRoot(engineRoot, projectError))
			{
				const std::string executableDiscoveryError = projectError;
				if (!Vans::VansEnginePaths::FindEngineRoot(
						fs::current_path(), engineRoot, projectError))
				{
					std::cerr << "Could not resolve the engine root for navigation projection. "
						<< executableDiscoveryError << ' ' << projectError
						<< " Pass --engine-root <path>.\n";
					return 2;
				}
			}

			Vans::VansProjectManager& projectManager = Vans::VansProjectManager::Get();
			if (!projectManager.ConfigureEngineRoot(engineRoot, projectError))
			{
				std::cerr << "Could not configure the engine root for navigation projection: "
					<< projectError << '\n';
				return 2;
			}
			Vans::VansProjectOpenRequest openRequest;
			openRequest.m_ProjectRootPath = projectRoot.generic_string();
			openRequest.m_Options.m_UpdateRecentProjects = false;
			openRequest.m_Options.m_LoadProjectSettings = true;
			// 烘焙只要求作者设置和源资产目录；失效导航资产不能成为修复自身的前置依赖。
			openRequest.m_Options.m_AssetLoadMode = Vans::VansProjectAssetLoadMode::Catalog;
			openRequest.m_Options.m_AssetPolicy =
				Vans::VansAssetOperationPolicy::ReadOnly();
			const Vans::VansProjectOpenResult openResult =
				projectManager.OpenProject(openRequest);
			if (!openResult.m_Opened)
			{
				std::cerr << "Could not open the project for navigation projection: "
					<< openResult.m_Message << '\n';
				return 1;
			}

			auto* sourceDatabase = projectManager.GetAssetDatabase();
			if (!sourceDatabase)
			{
				std::cerr << "Navigation project asset catalog is unavailable.\n";
				projectManager.CloseProject();
				return 1;
			}
			const int result = BakeNavigation(
				projectRoot, fs::weakly_canonical(assetsRoot), *sourceDatabase, options);
			projectManager.CloseProject();
			return result;
		}

		Vans::VansAssetDatabase database(assetsRoot);
		const Vans::VansAssetScanResult scanResult = database.Scan(
			Vans::VansAssetOperationPolicy::ReadOnly());
		if (!scanResult)
		{
			std::cerr << "Asset database scan failed:";
			for (const std::string& scanError : scanResult.errors)
				std::cerr << "\n  " << scanError;
			std::cerr << '\n';
			return 2;
		}

		std::vector<fs::path> assets;
        if(options.command==Command::AdaptFixedVegetation)
            return AdaptFixedVegetation(projectRoot,options.sourcePath,options.navigationSettingsPath,database,options.write);
		const fs::path selectedRoot = options.sourcePath.empty() ? fs::weakly_canonical(assetsRoot)
			: fs::weakly_canonical(projectRoot / options.sourcePath);
		if (!IsWithin(selectedRoot, fs::weakly_canonical(assetsRoot)) || !fs::exists(selectedRoot))
		{ std::cerr << "Animation audit source must exist inside Assets.\n"; return 2; }
		for (fs::recursive_directory_iterator iterator(assetsRoot,
			fs::directory_options::skip_permission_denied, fileError), end;
			iterator != end; iterator.increment(fileError))
		{
			if (fileError)
			{
				std::cerr << "Asset scan failed: " << fileError.message() << '\n';
				return 2;
			}
			if (!iterator->is_regular_file()) continue;
			if (!IsWithin(fs::weakly_canonical(iterator->path()), selectedRoot)) continue;
			const std::string extension = iterator->path().extension().string();
			if (extension == ".vanimator" || extension == ".vanimrig"
				|| extension == ".vretarget"
				|| extension == ".vbonemask" || extension == ".vclip")
				assets.push_back(iterator->path());
		}
		std::sort(assets.begin(), assets.end());

		std::size_t changed = 0;
		std::size_t failed = 0;
		const bool write = options.command == Command::Rewrite && options.write;
		const bool requireCanonical = options.command == Command::Validate;
		std::unordered_map<std::string, VansGraphics::Skeleton> skeletonCache;
		for (const fs::path& assetPath : assets)
		{
			std::string error;
			const std::size_t changedBefore = changed;
			const std::string extension = assetPath.extension().string();
			const bool ok = extension == ".vanimator"
				? ProcessAnimator(assetPath, write, requireCanonical, changed, error)
				: extension == ".vanimrig"
					? ProcessAnimationRig(assetPath, write, requireCanonical,
						database, skeletonCache, changed, error)
				: extension == ".vretarget"
					? ProcessRetargetProfile(assetPath, write, requireCanonical, changed, error)
				: extension == ".vbonemask"
					? ProcessBoneMask(assetPath, write, requireCanonical, changed, error)
					: ProcessAnimationClip(assetPath, write, requireCanonical, changed, error);
			if (!ok)
			{
				++failed;
				std::cerr << fs::relative(assetPath, projectRoot).generic_string()
					<< ": " << error << '\n';
			}
			else if (!write && !requireCanonical && changed > changedBefore)
			{
				std::cout << fs::relative(assetPath, projectRoot).generic_string()
					<< ": would rewrite to canonical form.\n";
			}
		}

		std::cout << "Animation assets: " << assets.size()
			<< ", canonical changes: " << changed
			<< ", failures: " << failed << '\n';
		if (options.command == Command::Rewrite && !write && changed > 0)
			std::cout << "Dry run only; rerun with --write to publish atomic canonical rewrites.\n";
		return failed == 0 ? 0 : 1;
	}
}

#include "../EngineCore/UICompiler/VansUIAuthoring.h"

int main(int argc, char** argv)
{
    VansRuntime::InstallVansUIAuthoring();
	Options options;
	std::string error;
	if (!ParseOptions(argc, argv, options, error))
	{
		std::cerr << error << '\n';
		PrintUsage();
		return 2;
	}
	if (options.showHelp)
	{
		PrintUsage();
		return 0;
	}
	return Run(options);
}
