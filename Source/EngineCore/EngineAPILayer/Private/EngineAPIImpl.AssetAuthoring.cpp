#include "EngineAPIImpl.h"
#include "AnimationAuthoringBridge.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/VansShaderAuthoringAsset.h"
#include "../../AssetCore/VansSkinProfile.h"
#include "../../AssetCore/Serialization/VansAssetMetaJsonCodec.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/Storage/VansSkinProfileStorage.h"
#include "../../AudioCore/Storage/VansAudioBusSnapshotAssetStorage.h"
#include "../../AudioCore/Storage/VansAudioDuckingRulesAssetStorage.h"
#include "../../AudioCore/Storage/VansAudioReverbPresetAssetStorage.h"
#include "../../AudioCore/VansAudioBusSnapshotAsset.h"
#include "../../AudioCore/VansAudioDuckingRulesAsset.h"
#include "../../AudioCore/VansAudioReverbPresetAsset.h"
#include "../../AudioCore/VansAudioReverbPreset.h"
#include "../../AuthoringCore/VansAuthoringAssetCreationService.h"
#include "../../GameplayActionSchema/VansGAFProjectConfiguration.h"
#include "../../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../../GameplayActionSchema/VansGameplayAssetStorage.h"
#include "../../MaterialCore/VansClothMaterialParameters.h"
#include "../../PcgCore/VansPcgMaskAsset.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../../RenderCore/VulkanCore/VansTexture.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../SceneCore/Prefab/VansPrefabAsset.h"
#include "../../SceneCore/VansAssetObjectBootstrapper.h"
#include "../../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../TerrainCore/VansTerrainAsset.h"
#include "../../TimelineCore/VansTimelineTypes.h"
#include "../../TimelineCore/VansTimelineSerialization.h"
#include "../../Util/VansFileFingerprint.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace Vans::EditorAPI
{
	namespace
	{
		bool ResolveGAFCreation(
			ProjectAssetCreationKind kind,
			Vans::VansAssetType& assetType,
			const char*& baseName)
		{
			switch (kind)
			{
			case ProjectAssetCreationKind::ActionDefinition:
				assetType = Vans::VansAssetType::ActionDefinition; baseName = "New Action"; return true;
			case ProjectAssetCreationKind::ActionSet:
				assetType = Vans::VansAssetType::ActionSet; baseName = "New Action Set"; return true;
			case ProjectAssetCreationKind::GameplayEffect:
				assetType = Vans::VansAssetType::GameplayEffect; baseName = "New Effect"; return true;
			case ProjectAssetCreationKind::GameplayCue:
				assetType = Vans::VansAssetType::GameplayCue; baseName = "New Cue"; return true;
			case ProjectAssetCreationKind::AttributeSet:
				assetType = Vans::VansAssetType::AttributeSet; baseName = "New Attribute Set"; return true;
			case ProjectAssetCreationKind::TargetingPolicy:
				assetType = Vans::VansAssetType::TargetingPolicy; baseName = "New Targeting"; return true;
			case ProjectAssetCreationKind::GameplayTagTree:
				assetType = Vans::VansAssetType::GameplayTagTree; baseName = "Gameplay Tags"; return true;
			case ProjectAssetCreationKind::PayloadSchema:
				assetType = Vans::VansAssetType::PayloadSchema; baseName = "New Payload"; return true;
			case ProjectAssetCreationKind::ActionGraph:
				assetType = Vans::VansAssetType::ActionGraph; baseName = "New Action Graph"; return true;
			case ProjectAssetCreationKind::CameraRigProfile:
				assetType = Vans::VansAssetType::CameraRigProfile; baseName = "New Camera Rig"; return true;
			case ProjectAssetCreationKind::CameraShakeProfile:
				assetType = Vans::VansAssetType::CameraShakeProfile; baseName = "New Camera Shake"; return true;
			default:
				return false;
			}
		}
	}

	ProjectBrowserRootSnapshot EngineAPIImpl::GetProjectBrowserRoot() const
	{
		ProjectBrowserRootSnapshot snapshot;
		auto& projectManager = Vans::VansProjectManager::Get();
		if (projectManager.IsProjectLoaded())
		{
			snapshot.projectLoaded = true;
			snapshot.rootPath = projectManager.GetProjectRootPath();
			snapshot.rootLabel = projectManager.GetProjectName();
            if (const auto* database = projectManager.GetAssetDatabase()) snapshot.assetsRootPath = database->AssetsRoot().string();
			return snapshot;
		}

		const std::string& engineRoot = projectManager.GetPathResolver().GetEngineRoot();
		if (!engineRoot.empty())
			snapshot.rootPath = (std::filesystem::path(engineRoot) / "EngineAssets").string();
		snapshot.rootLabel = "EngineAssets";
		return snapshot;
	}

	ShaderAuthoringSchemaSnapshot EngineAPIImpl::GetShaderAuthoringSchema(
		const std::string& shaderAssetGuid) const
	{
		ShaderAuthoringSchemaSnapshot snapshot;
		Vans::VansAssetGuid guid;
		if (!Vans::VansAssetGuid::TryParse(shaderAssetGuid, guid))
		{
			snapshot.message = "Shader schema asset GUID is invalid";
			return snapshot;
		}
		Vans::VansAssetObjectHandle<Vans::VansShaderAuthoringAsset> handle;
		const auto asset = Vans::VansProjectManager::Get().GetAssetObjectRepository()
			.ResolveLatest<Vans::VansShaderAuthoringAsset>(guid, &handle);
		if (!asset)
		{
			snapshot.message = "Shader schema memory object is unavailable";
			return snapshot;
		}
		snapshot.available = true;
		snapshot.generation = handle.generation;
		snapshot.parametersCanonicalJson =
			Vans::EncodeSerializedValueJson<nlohmann::ordered_json>(asset->parameters).dump();
		return snapshot;
	}

	LocalFogFieldPreviewSnapshot EngineAPIImpl::GetLocalFogFieldPreview(
		const LocalFogFieldPreviewRequest& request) const
	{
		LocalFogFieldPreviewSnapshot snapshot;
		Vans::VansAssetGuid guid;
		if (!Vans::VansAssetGuid::TryParse(request.assetGuid, guid))
		{
			snapshot.message = "Local Fog preview asset GUID is invalid";
			return snapshot;
		}

		const Vans::VansAssetDatabase* database =
			Vans::VansProjectManager::Get().GetAssetDatabase();
		if (!database)
		{
			snapshot.message = "No project asset database is available";
			return snapshot;
		}
		const std::optional<Vans::VansAssetRecord> record = database->Find(guid);
		if (!record || record->state == Vans::VansAssetState::Missing ||
			record->type != Vans::VansAssetType::Texture)
		{
			snapshot.message = "Local Fog preview asset is not an available Texture";
			return snapshot;
		}

		Vans::VansLocalFogTextureChannel channel0{};
		Vans::VansLocalFogTextureChannel channel1{};
		const bool validChannels =
			request.kind == LocalFogFieldPreviewKind::FlowVector
			? Vans::TryParseLocalFogVector2TextureChannels(
				request.channels, channel0, channel1)
			: Vans::TryParseLocalFogScalarTextureChannels(
				request.channels, channel0);
		if (!validChannels)
		{
			snapshot.message = "Local Fog preview channel selection is invalid";
			return snapshot;
		}

		const Vans::VansLocalFogFieldTextureImportSettings importSettings{
			record->textureImport.linear,
			record->textureImport.compressed,
			record->textureImport.mipmapped,
			record->textureImport.channelCount,
			record->textureImport.precision
		};
		if (!record->textureImport.available ||
			!Vans::ValidateLocalFogFieldTextureImportSettings(
				importSettings,
				Vans::RequiredLocalFogFieldChannelCount(request.channels)))
		{
			snapshot.message =
				"Local Fog preview requires a valid linear low8 field texture import";
			return snapshot;
		}

		return m_LocalFogFieldPreviewService.Build(
			request,
			record->sourcePath.string(),
			record->sourceHash,
			record->metaHash,
			record->generation);
	}

	ProjectAssetCreateResult EngineAPIImpl::CreateProjectAsset(
		const ProjectAssetCreateRequest& request)
	{
		ProjectAssetCreateResult result;
		auto& projectManager = Vans::VansProjectManager::Get();
		if (!projectManager.IsProjectLoaded())
		{
			result.message = "Open a project before creating an asset";
			return result;
		}

		if (request.directoryPath.empty())
		{
			result.message = "Choose a valid project folder before creating an asset";
			return result;
		}

		std::error_code directoryError;
		std::error_code rootError;
		const std::filesystem::path directory =
			std::filesystem::weakly_canonical(request.directoryPath, directoryError);
		const std::filesystem::path projectRoot = std::filesystem::weakly_canonical(
			projectManager.GetProjectRootPath(), rootError);
		if (directoryError || rootError || !std::filesystem::is_directory(directory))
		{
			result.message = "Choose a valid project folder before creating an asset";
			return result;
		}

		const std::filesystem::path relative = directory.lexically_relative(projectRoot);
		bool insideProject = directory == projectRoot || (!relative.empty() && !relative.is_absolute());
		for (const std::filesystem::path& part : relative)
			if (part == "..")
				insideProject = false;
		if (!insideProject)
		{
			result.message = "Asset creation folder is outside the current project";
			return result;
		}

		if (request.kind == ProjectAssetCreationKind::AnimatorController ||
			request.kind == ProjectAssetCreationKind::BoneMask)
		{
			AnimationAuthoringAssetCreateRequest animationRequest;
			animationRequest.directoryPath = directory.string();
			animationRequest.kind = request.kind == ProjectAssetCreationKind::AnimatorController
				? AnimationAuthoringAssetKind::Animator
				: AnimationAuthoringAssetKind::BoneMask;
			const AnimationAuthoringAssetCreateResult animationResult =
				AnimationAuthoringBridge::CreateAsset(animationRequest);
			result.success = animationResult.success;
			result.message = animationResult.message;
			result.assetPath = animationResult.assetPath;
			return result;
		}

		auto makeUniquePath = [&](const std::string& baseName, const std::string& extension)
		{
			std::filesystem::path candidate = directory / (baseName + extension);
			if (!std::filesystem::exists(candidate))
				return candidate;
			for (int index = 1; index < 1000; ++index)
			{
				candidate = directory / (baseName + " " + std::to_string(index) + extension);
				if (!std::filesystem::exists(candidate))
					return candidate;
			}
			return std::filesystem::path{};
		};

		std::string error;
		std::filesystem::path createdPath;
		Vans::VansAssetType gafAssetType = Vans::VansAssetType::Unknown;
		const char* gafBaseName = nullptr;
		if (ResolveGAFCreation(request.kind, gafAssetType, gafBaseName))
		{
			const Vans::VansAssetTypeDescriptor* assetType =
				Vans::VansAssetDatabase::Describe(gafAssetType);
			createdPath = assetType && !assetType->canonicalExtension.empty()
				? makeUniquePath(request.name.empty() ? gafBaseName : request.name,
					std::string(assetType->canonicalExtension))
				: std::filesystem::path{};
			const auto* schema = Vans::VansGameplayAssetSchemaRegistry::BuiltIns().Resolve(gafAssetType);
			const Vans::VansGAFProjectConfiguration* configuration =
				projectManager.GetGAFProjectConfiguration();
			if (!schema || createdPath.empty() || !configuration)
			{
				result.message = error.empty() ? "GAF project configuration is unavailable" : error;
				return result;
			}
			const auto templateFound = configuration->templates.find(schema->assetKind);
			if (templateFound == configuration->templates.end())
			{
				result.message = "GAF template is missing for " + schema->assetKind;
				return result;
			}
			result.success = Vans::VansGameplayAssetStorage::SaveSourceAtomic(
				createdPath, templateFound->second, error);
			result.assetPath = result.success ? createdPath.string() : std::string{};
			result.message = result.success ? "Project GAF asset created" : error;
			return result;
		}
		switch (request.kind)
		{
		case ProjectAssetCreationKind::ClothMaterial:
		{
			auto* database = projectManager.GetAssetDatabase();
			const auto* descriptor = Vans::VansAssetDatabase::Describe(Vans::VansAssetType::Material);
			if (!database || !descriptor || descriptor->canonicalExtension.empty())
			{
				result.message = "Material asset creation is unavailable";
				return result;
			}
			createdPath = makeUniquePath("Cloth Material", std::string(descriptor->canonicalExtension));
			if (createdPath.empty())
			{
				result.message = "No free Cloth material filename is available";
				return result;
			}
			Vans::VansAuthoringAssetCreateItem item;
			item.sourcePath = createdPath;
			item.guid = Vans::VansAssetGuid::New();
			item.type = Vans::VansAssetType::Material;
			Vans::VansMaterialAuthoringAsset asset;
			asset.guid = item.guid.ToString();
			asset.materialType = "cloth";
			asset.parameters = Vans::WriteClothMaterialParameters({});
			asset.textures = Vans::VansSerializedValue::Object({});
			item.serializedRoot = Vans::WriteMaterialAuthoringAssetRoot(asset);
			const auto created = Vans::VansAuthoringAssetCreationService::CreateBundle(
				*database, projectManager.GetAssetObjectRepository(), directory,
				{std::move(item)}, "Material.CreateCloth", {}, false);
			result.success = created.success;
			result.assetPath = created.success ? createdPath.string() : std::string{};
			result.message = created.message;
			return result;
		}
		case ProjectAssetCreationKind::Timeline:
		{
			const std::filesystem::path namePath(request.name);
			if (request.name.empty() || namePath.is_absolute() || namePath.has_parent_path() ||
				namePath.filename() != namePath || request.name == "." || request.name == "..")
			{
				result.message = "Timeline name must be a non-empty file name";
				return result;
			}
			const Vans::VansAssetTypeDescriptor* assetType =
				Vans::VansAssetDatabase::Describe(Vans::VansAssetType::Timeline);
			if (!assetType || assetType->canonicalExtension.empty())
			{
				result.message = "Timeline asset type has no canonical extension";
				return result;
			}
			createdPath = directory /
				(request.name + std::string(assetType->canonicalExtension));
			if (std::filesystem::exists(createdPath))
			{
				result.message = "Timeline already exists";
				return result;
			}
			Vans::VansTimelineAsset asset;
			asset.metadata.displayName = request.name;
			result.success = Vans::VansTimelineSerialization::SaveAtomic(createdPath, asset, error);
			break;
		}
		case ProjectAssetCreationKind::SkinProfile:
		{
			createdPath = makeUniquePath("Neutral Skin", ".skinprofile");
			Vans::VansSkinProfile profile;
			profile.name = "Neutral Skin";
			profile.description = "Neutral skin material profile";
			profile.basePreset = "neutral";
			result.success = !createdPath.empty() &&
				Vans::VansSkinProfileStorage::SaveAtomic(createdPath, profile, error);
			break;
		}
		case ProjectAssetCreationKind::AudioReverbPreset:
		{
			createdPath = makeUniquePath("Room Reverb", ".vreverb");
			Vans::VansAudioReverbPresetAsset asset;
			asset.displayName = "Room Reverb";
			asset.parameters = VansEngine::GetAudioReverbPresetParameters(
				VansEngine::AudioReverbPreset::Room);
			result.success = !createdPath.empty() &&
				Vans::VansAudioReverbPresetAssetStorage::SaveAtomic(createdPath, asset, error);
			break;
		}
		case ProjectAssetCreationKind::AudioBusSnapshot:
		{
			createdPath = makeUniquePath("Gameplay Mix", ".vaudiosnapshot");
			Vans::VansAudioBusSnapshotAsset asset;
			asset.displayName = "Gameplay Mix";
			asset.snapshot.fadeSeconds = 0.25f;
			asset.snapshot.buses = {
				VansEngine::AudioBusSnapshotEntry{ "Music", 0.8f },
				VansEngine::AudioBusSnapshotEntry{ "SFX", 1.0f },
				VansEngine::AudioBusSnapshotEntry{ "Voice", 1.0f }
			};
			result.success = !createdPath.empty() &&
				Vans::VansAudioBusSnapshotAssetStorage::SaveAtomic(createdPath, asset, error);
			break;
		}
		case ProjectAssetCreationKind::AudioDuckingRules:
		{
			createdPath = makeUniquePath("Voice Ducking", ".vducking");
			Vans::VansAudioDuckingRulesAsset asset;
			asset.displayName = "Voice Ducking";
			asset.rules = { VansEngine::AudioDuckingRule{} };
			result.success = !createdPath.empty() &&
				Vans::VansAudioDuckingRulesAssetStorage::SaveAtomic(createdPath, asset, error);
			break;
		}
		default:
			result.message = "Unsupported project asset creation kind";
			return result;
		}

		result.assetPath = result.success ? createdPath.string() : std::string{};
		result.message = result.success
			? "Project asset created"
			: (error.empty() ? "Project asset creation failed" : error);
		return result;
	}

	Vans::VansSerializedValue EngineAPIImpl::QueryPrefabAsset(const std::string& text) const
	{
		VansAssetGuid guid;
		if (!VansAssetGuid::TryParse(text, guid)) return {};
		const auto asset = VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansPrefabAsset>(guid);
		return asset ? VansPrefabCodec::Encode(*asset) : Vans::VansSerializedValue{};
	}

	AssetRefreshResult EngineAPIImpl::RefreshProjectAsset(const std::string& assetPath, bool importIfMissing)
	{
		AssetRefreshResult result;
		Vans::VansAssetDatabase* database = Vans::VansProjectManager::Get().GetAssetDatabase();
		if (!database)
		{
			result.message = "Asset database is not available";
			return result;
		}

		std::string refreshError;
		result.success = database->RegisterOrRefresh(
			std::filesystem::path(assetPath),
			importIfMissing
				? VansAssetOperationPolicy::Authoring()
				: VansAssetOperationPolicy::ReadOnly(),
			refreshError);
		result.message = refreshError;
		if (result.success)
		{
			const std::optional<Vans::VansAssetRecord> refreshedRecord =
				database->Find(std::filesystem::path(assetPath));
			if (!refreshedRecord)
			{
				result.success = false;
				result.message = "Refreshed asset is missing from the asset database";
				return result;
			}
			if (refreshedRecord->type == Vans::VansAssetType::Terrain)
			{
				const auto terrain = Vans::VansProjectManager::Get().GetAssetObjectRepository()
					.ResolveLatest<Vans::VansTerrainAsset>(refreshedRecord->guid);
				if (terrain)
				{
					const std::array<Vans::VansAssetGuid, 3> images{
						terrain->heightmap, terrain->splatmaps[0], terrain->splatmaps[1] };
					for (const Vans::VansAssetGuid image : images)
					{
						const auto imageRecord = database->Find(image);
						if (!imageRecord || !database->RegisterOrRefresh(
							imageRecord->sourcePath,
							VansAssetOperationPolicy::ReadOnly(), refreshError))
						{
							result.success = false;
							result.message = "Terrain image refresh failed: " + refreshError;
							return result;
						}
					}
				}
			}
			std::vector<Vans::VansAssetRecord> bootstrapRecords = refreshedRecord->type == Vans::VansAssetType::Terrain
				? database->All() : std::vector<Vans::VansAssetRecord>{ *refreshedRecord };
			std::vector<Vans::VansAssetRecord> resourceRecords;
			if (refreshedRecord->type == Vans::VansAssetType::PcgMask)
			{
				const auto mask = Vans::VansProjectManager::Get().GetAssetObjectRepository()
					.ResolveLatest<Vans::VansPcgMaskAsset>(refreshedRecord->guid);
				if (mask)
				{
					const auto pixels = database->Find(mask->pixelAsset);
					if (!pixels || !database->RegisterOrRefresh(pixels->sourcePath, VansAssetOperationPolicy::ReadOnly(), refreshError))
					{
						result.success = false;
						result.message = "PCG Mask pixel refresh failed: " + refreshError;
						return result;
					}
					const auto refreshedPixels = database->Find(mask->pixelAsset);
					if (refreshedPixels) bootstrapRecords.push_back(*refreshedPixels);
				}
				resourceRecords = database->All();
			}
			const Vans::VansAssetObjectBootstrapResult bootstrap =
				Vans::VansAssetObjectBootstrapper::Publish(bootstrapRecords,
					Vans::VansProjectManager::Get().GetAssetObjectRepository(), resourceRecords,
					Vans::VansProjectManager::Get().GetProjectSettings().GetNavigationSettings());
			if (!bootstrap)
			{
				result.success = false;
				result.message = "Asset memory snapshot refresh failed: " + bootstrap.errors.front();
				return result;
			}
			std::string extension = std::filesystem::path(assetPath).extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char value) { return static_cast<char>(std::tolower(value)); });
			if (extension == ".vanimator" || extension == ".vclip"
				|| extension == ".vbonemask" || extension == ".vanimrig")
			{
				std::string reloadError;
				if (!ReloadSceneAnimationDefinitions(reloadError))
				{
					result.success = false;
					result.message = reloadError;
				}
			}
		}
		return result;
	}

	AssetRefreshResult EngineAPIImpl::ReimportStreamedTexture(const std::string& assetPath)
	{
		AssetRefreshResult result;
		auto& project = VansProjectManager::Get();
		auto* database = project.GetAssetDatabase();
		auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
		const auto indexed = database ? database->Find(std::filesystem::path(assetPath)) : std::nullopt;
		if (!scene || !indexed || indexed->type != VansAssetType::Texture)
		{
			result.message = "Select an indexed texture in the current project";
			return result;
		}

		const auto guid = indexed->guid.ToString();
		auto* texture = dynamic_cast<VansGraphics::VansTexture*>(scene->FindPlannedTextureAssetByGuid(guid));
		if (!texture || !VansGraphics::VansVKDevice::GetTextureStreamHandle(*texture))
		{
			result.message = "The current scene does not stream this texture";
			return result;
		}

		result = RefreshProjectAsset(assetPath, false);
		if (!result.success)
			return result;
		result.success = false;

		const auto meta = project.GetAssetObjectRepository().ResolveLatest<VansAssetMeta>(indexed->guid);
		VansSceneTextureResourceRequest request;
		request.assetGuid = guid;
		if (!meta || !VansSceneAssetDependencyBuilder::ApplyTextureImportSettings(request, *meta, result.message))
		{
			if (result.message.empty()) result.message = "Texture import settings are unavailable";
			return result;
		}
		if (meta->ReadStringSetting("textureStreaming", "Auto") != "Auto" || !request.needMip || request.precision != "low8")
		{
			result.message = "The current texture import settings require a scene residency change";
			return result;
		}
		if (!VansGraphics::VansSceneProjectResourceBuilder::MatchesTextureStreamSampler(*texture, request.addressMode))
		{
			result.message = "The active stream uses a different sampler address mode. Reload the scene to apply this setting.";
			return result;
		}

		const auto artifact = database->EnsureTextureArtifact(indexed->guid);
		if (!artifact.HasArtifact())
		{
			result.message = artifact.error.empty() ? "The texture could not produce a cooked mip chain" : artifact.error;
			return result;
		}
		const auto refreshed = database->Find(indexed->guid);
		if (!refreshed)
		{
			result.message = "The cooked texture is no longer indexed";
			return result;
		}

		const auto context = VansSceneResourceLoadContext::ForEditor(project.GetProjectRootPath(),
			project.GetPathResolver().GetEngineRoot(), {*refreshed}, database->ArtifactRoot());
		result.success = VansGraphics::VansSceneProjectResourceBuilder::ReplaceTextureStreamSource(
			*scene, *texture, request, context, result.message);
		return result;
	}

	AssetWorkingCopyPublishResult EngineAPIImpl::PublishAssetWorkingCopy(
		const AssetWorkingCopyPublishRequest& request)
	{
		AssetWorkingCopyPublishResult result;
		auto& projectManager = Vans::VansProjectManager::Get();
		Vans::VansAssetDatabase* database = projectManager.GetAssetDatabase();
		if (!database)
		{
			result.message = "Asset database is not available";
			return result;
		}

		const auto memoryHash = [](const std::string& bytes)
		{
			return bytes.empty()
				? std::uint64_t{ 0 }
				: Vans::ComputeMemoryFnv1a64(bytes.data(), bytes.size());
		};
		const std::filesystem::path sourcePath =
			std::filesystem::absolute(request.sourcePath).lexically_normal();
		const std::optional<Vans::VansAssetRecord> indexed = database->Find(sourcePath);
		const bool newMemoryAsset = !indexed || indexed->state == Vans::VansAssetState::Missing;
		if (newMemoryAsset && (!request.sourceLoaded || !request.metaLoaded))
		{
			result.message = "A new memory asset requires source and metadata documents";
			return result;
		}

		Vans::VansAssetRecord workingRecord;
		if (!newMemoryAsset)
			workingRecord = *indexed;
		else
		{
			workingRecord.type = Vans::VansAssetDatabase::Classify(sourcePath);
			workingRecord.sourcePath = sourcePath;
			workingRecord.metaPath = Vans::VansAssetMeta::MetaPathFor(sourcePath);
			if (workingRecord.type == Vans::VansAssetType::Unknown)
			{
				result.message = "New memory asset has an unsupported source type";
				return result;
			}
		}

		Vans::VansAssetObjectRepository& repository = projectManager.GetAssetObjectRepository();
		std::optional<Vans::VansSerializedValue> metaRoot;

		try
		{
			if (request.metaLoaded)
			{
				const nlohmann::ordered_json json =
					nlohmann::ordered_json::parse(request.metaCanonicalJson);
				const Vans::VansSerializedValue serializedMeta =
					Vans::DecodeSerializedValueJson(json);
				Vans::VansAssetMeta decodedMeta;
				if (!Vans::VansAssetMetaJsonCodec::Decode(
					serializedMeta, workingRecord.metaPath, decodedMeta, result.message) ||
					!decodedMeta.guid.IsValid() || !decodedMeta.HasObjectSettings())
				{
					if (result.message.empty())
						result.message = "Working metadata is invalid";
					return result;
				}
				if (!newMemoryAsset && decodedMeta.guid != workingRecord.guid)
				{
					result.message = "Working metadata does not match the indexed asset";
					return result;
				}
				if (newMemoryAsset)
				{
					if (decodedMeta.importer != Vans::VansAssetDatabase::ImporterFor(workingRecord.type))
					{
						result.message = "New memory asset importer does not match its source type";
						return result;
					}
					workingRecord.guid = decodedMeta.guid;
				}
				metaRoot = serializedMeta;
			}

			if (request.sourceLoaded)
				workingRecord.sourceHash = memoryHash(request.sourceCanonicalJson);
			if (request.metaLoaded)
				workingRecord.metaHash = memoryHash(request.metaCanonicalJson);
			const std::uint64_t contentHash = Vans::AssetObjectContentHash(workingRecord);

			if (request.sourceLoaded && Vans::VansAssetObjectBootstrapper::Supports(workingRecord.type) &&
				workingRecord.type != Vans::VansAssetType::NavigationMesh &&
				workingRecord.type != Vans::VansAssetType::UIXaml &&
				workingRecord.type != Vans::VansAssetType::IESProfile)
			{
				const nlohmann::ordered_json json =
					nlohmann::ordered_json::parse(request.sourceCanonicalJson);
				const Vans::VansSerializedValue sourceRoot = Vans::DecodeSerializedValueJson(json);
				if (!Vans::VansAssetObjectBootstrapper::PublishSerialized(
					workingRecord, sourceRoot, contentHash, repository, result.message))
					return result;
			}

			if (metaRoot)
			{
				if (!Vans::VansAssetObjectBootstrapper::PublishMetadataSerialized(
					workingRecord, *metaRoot, contentHash, repository, result.message))
					return result;
			}

			Vans::VansAssetObjectSnapshotInfo info;
			if (!repository.FindInfo(workingRecord.guid, info) || info.contentHash != contentHash)
			{
				result.message = "Working-copy memory snapshot was not published";
				return result;
			}
			if (newMemoryAsset && !database->RegisterMemoryAsset(workingRecord, result.message))
			{
				repository.Remove(workingRecord.guid);
				return result;
			}
			result.success = true;
			result.generation = info.generation;
		}
		catch (const std::exception& exception)
		{
			result.message = std::string("Working-copy JSON cannot be decoded: ") + exception.what();
			return result;
		}

		return result;
	}
}
