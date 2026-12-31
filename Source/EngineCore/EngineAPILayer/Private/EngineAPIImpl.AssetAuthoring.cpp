#include "EngineAPIImpl.h"
#include "AnimationAuthoringBridge.h"
#include "../../ParticleCore/Authoring/VansParticleAuthoringSchema.h"
#include "../../ParticleCore/Serialization/VansParticleAssetJsonCodec.h"
#include "../../AnimationCore/Procedural/VansAnimationRig.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/VansShaderAuthoringAsset.h"
#include "../../AssetCore/VansSkinProfile.h"
#include "../../AssetCore/Serialization/VansAssetMetaJsonCodec.h"
#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/Serialization/VansSkinProfileJsonCodec.h"
#include "../../AudioCore/VansAudioBusSnapshotAsset.h"
#include "../../AudioCore/VansAudioDuckingRulesAsset.h"
#include "../../AudioCore/VansAudioReverbPresetAsset.h"
#include "../../AudioCore/VansAudioReverbPresetAsset.h"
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
#include "../../SceneCore/VansSceneProjectContext.h"
#include "../../SceneCore/VansAssetObjectBootstrapper.h"
#include "../../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../../SceneCore/VansSceneLocalVolumetricFogComponentConfig.h"
#include "../../TerrainCore/VansTerrainAsset.h"
#include "../../TimelineCore/VansTimelineTypes.h"
#include "../../TimelineCore/VansTimelineSerialization.h"
#include "../../Util/VansFileFingerprint.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_set>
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
			case ProjectAssetCreationKind::GAFEditorLayout:
				assetType = Vans::VansAssetType::GAFEditorLayout; baseName = "New GAF Layout"; return true;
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
		auto& project = VansProjectManager::Get();
		auto* database = project.GetAssetDatabase();
		if (!project.IsProjectLoaded() || !database)
			return {false, "Open a project before creating an asset", {}, {}};

		const auto create = [&](VansAssetType type, std::string name,
			const VansAuthoringAssetCreationService::EncodeSource& encode, bool numberConflicts = true)
		{
			VansNamedAuthoringAsset input;
			input.directory = std::filesystem::u8path(request.directoryPath);
			input.allowedRoot = type == VansAssetType::Material || type == VansAssetType::Particle
				? database->AssetsRoot()
				: std::filesystem::path(project.GetProjectRootPath());
			input.name = std::move(name);
			input.type = type;
			input.numberConflicts = numberConflicts;
			const auto created = VansAuthoringAssetCreationService::CreateNamed(
				*database, project.GetAssetObjectRepository(), input, encode);
			if (!created)
				return ProjectAssetCreateResult{false, created.message, {}, {}};

			const auto& record = created.records.front();
			return ProjectAssetCreateResult{true, "Project asset created", record.sourcePath.string(),
				record.guid.ToString()};
		};

		VansAssetType gafType = VansAssetType::Unknown;
		const char* gafBaseName = nullptr;
		if (ResolveGAFCreation(request.kind, gafType, gafBaseName))
		{
			const auto* schema = VansGameplayAssetSchemaRegistry::BuiltIns().Resolve(gafType);
			const auto* configuration = project.GetGAFProjectConfiguration();
			if (!schema || !configuration)
				return {false, "GAF project configuration is unavailable", {}, {}};
			const auto definition = configuration->templates.find(schema->assetKind);
			if (definition == configuration->templates.end())
				return {false, "GAF template is missing for " + schema->assetKind, {}, {}};

			return create(gafType, request.name.empty() ? gafBaseName : request.name,
				[&](const auto&, auto, auto& source, auto& error) {
					source = definition->second;
					return VansGameplayAssetStorage::ValidateSource(gafType, source, error);
				});
		}

		switch (request.kind)
		{
		case ProjectAssetCreationKind::AnimatorController:
		{
			VansAssetGuid guid;
			if (!VansAssetGuid::TryParse(request.animationRigGuid, guid))
				return {false, "Choose an Animation Rig for the new Animator", {}, {}};
			const auto rig = database->Find(guid);
			if (!rig || rig->type != VansAssetType::AnimationRig || rig->state == VansAssetState::Missing ||
				!project.GetAssetObjectRepository().ResolveLatest<VansGraphics::VansAnimationRigAsset>(guid))
				return {false, "The selected Animation Rig is unavailable in this project", {}, {}};

			return create(VansAssetType::AnimatorController, "New Animator",
				[&](const auto& path, auto, auto& source, auto& error) {
					return AnimationAuthoringBridge::EncodeNewAnimator(path.stem().u8string(),
						request.animationRigGuid, source, error);
				});
		}
		case ProjectAssetCreationKind::BoneMask:
			return create(VansAssetType::BoneMask, "New Bone Mask",
				[](const auto& path, auto, auto& source, auto& error) {
					return AnimationAuthoringBridge::EncodeNewBoneMask(path.stem().u8string(), source, error);
				});
		case ProjectAssetCreationKind::Particle:
			return create(VansAssetType::Particle, request.name.empty() ? "New Particle Effect" : request.name,
				[](const auto& path, auto, auto& source, auto& error) {
					source = VansGraphics::VansParticleAuthoringSchema::NewEffect(path.stem().u8string());
					VansGraphics::VansParticleAsset compiled;
					return VansGraphics::VansParticleAssetJsonCodec::Decode(source, path, compiled, error);
				});
		case ProjectAssetCreationKind::ClothMaterial:
			return create(VansAssetType::Material, "Cloth Material",
				[](const auto&, VansAssetGuid guid, auto& source, auto&) {
					VansMaterialAuthoringAsset asset;
					asset.guid = guid.ToString();
					asset.materialType = "cloth";
					asset.parameters = WriteClothMaterialParameters({});
					asset.textures = VansSerializedValue::Object({});
					source = WriteMaterialAuthoringAssetRoot(asset);
					return true;
				});
		case ProjectAssetCreationKind::Timeline:
			return create(VansAssetType::Timeline, request.name,
				[&](const auto&, auto, auto& source, auto&) {
					VansTimelineAsset asset;
					asset.metadata.displayName = request.name;
					source = VansTimelineSerialization::EncodeSerialized(asset);
					return true;
				}, false);
		case ProjectAssetCreationKind::SkinProfile:
			return create(VansAssetType::SkinProfile, "Neutral Skin",
				[](const auto&, auto, auto& source, auto&) {
					VansSkinProfile profile;
					profile.name = "Neutral Skin";
					profile.description = "Neutral skin material profile";
					profile.basePreset = "neutral";
					source = DecodeSerializedValueJson(VansSkinProfileJsonCodec::Encode(profile));
					return true;
				});
		case ProjectAssetCreationKind::AudioReverbPreset:
			return create(VansAssetType::AudioReverbPreset, "Room Reverb",
				[](const auto&, auto, auto& source, auto&) {
					VansAudioReverbPresetAsset asset;
					asset.displayName = "Room Reverb";
					asset.parameters = VansEngine::GetAudioReverbPresetParameters(VansEngine::AudioReverbPreset::Room);
					source = WriteAudioReverbPresetAssetRoot(asset);
					return true;
				});
		case ProjectAssetCreationKind::AudioBusSnapshot:
			return create(VansAssetType::AudioBusSnapshot, "Gameplay Mix",
				[](const auto&, auto, auto& source, auto&) {
					VansAudioBusSnapshotAsset asset;
					asset.displayName = "Gameplay Mix";
					asset.snapshot.fadeSeconds = 0.25f;
					asset.snapshot.buses = {{"Music", 0.8f}, {"SFX", 1.0f}, {"Voice", 1.0f}};
					source = WriteAudioBusSnapshotAssetRoot(asset);
					return true;
				});
		case ProjectAssetCreationKind::AudioDuckingRules:
			return create(VansAssetType::AudioDuckingRules, "Voice Ducking",
				[](const auto&, auto, auto& source, auto&) {
					VansAudioDuckingRulesAsset asset;
					asset.displayName = "Voice Ducking";
					asset.rules.emplace_back();
					source = WriteAudioDuckingRulesAssetRoot(asset);
					return true;
				});
		default:
			return {false, "Unsupported project asset creation kind", {}, {}};
		}
	}

	std::shared_ptr<const Vans::VansPrefabAsset> EngineAPIImpl::QueryPrefabAsset(const std::string& text) const
	{
		VansAssetGuid guid;
		if (!VansAssetGuid::TryParse(text, guid)) return {};
		return VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansPrefabAsset>(guid);
	}

	VansSceneProjectIdentity EngineAPIImpl::GetSceneProjectIdentity() const
	{
		return VansProjectManager::Get().GetSceneProjectIdentity();
	}

	AssetRefreshResult EngineAPIImpl::RefreshProjectAssets(
		const std::vector<std::filesystem::path>& assetPaths, bool importIfMissing)
	{
		AssetRefreshResult result;
		auto& project = VansProjectManager::Get();
		auto* database = project.GetAssetDatabase();
		if (!database)
		{
			result.message = "Asset database is not available";
			return result;
		}

		std::vector<VansAssetRecord> records;
		std::unordered_set<VansAssetGuid> refreshedGuids;
		records.reserve(assetPaths.size());
		refreshedGuids.reserve(assetPaths.size());
		const auto policy = importIfMissing ? VansAssetOperationPolicy::Authoring() : VansAssetOperationPolicy::ReadOnly();
		bool needsImageResources = false;
		bool reloadAnimation = false;
		for (const auto& path : assetPaths)
		{
			VansAssetRecord record;
			if (!database->PrepareRefresh(path, policy, record, result.message))
				return result;
			if (!refreshedGuids.insert(record.guid).second)
			{
				result.message = "Duplicate asset identity during refresh: " + path.string();
				return result;
			}
			needsImageResources |= record.type == VansAssetType::Terrain || record.type == VansAssetType::PcgMask;
			reloadAnimation |= record.type == VansAssetType::AnimatorController ||
				record.type == VansAssetType::AnimationClip || record.type == VansAssetType::BoneMask ||
				record.type == VansAssetType::AnimationRig;
			records.push_back(std::move(record));
		}

		auto& repository = project.GetAssetObjectRepository();
		VansAssetObjectRepository candidates;
		auto generations = repository.SeedRefresh(records, candidates);
		const auto navigation = project.GetProjectSettings().GetNavigationSettings();
		const auto resources = needsImageResources ? database->All() : std::vector<VansAssetRecord>{};
		const auto decoded = VansAssetObjectBootstrapper::Publish(records, candidates, resources,
			navigation, &repository);
		if (!decoded)
		{
			result.message = decoded.errors.front();
			return result;
		}

		std::vector<VansAssetRecord> images;
		const auto prepareImage = [&](VansAssetGuid guid)
		{
			if (!refreshedGuids.insert(guid).second)
				return true;
			const auto indexed = database->Find(guid);
			VansAssetRecord image;
			if (!indexed || indexed->type != VansAssetType::Texture ||
				!database->PrepareRefresh(indexed->sourcePath, VansAssetOperationPolicy::ReadOnly(), image, result.message) ||
				image.guid != guid)
			{
				if (result.message.empty())
					result.message = "Asset image identity is missing or changed: " + guid.ToString();
				return false;
			}
			images.push_back(std::move(image));
			return true;
		};
		if (needsImageResources)
		{
			for (const auto& record : records)
			{
				if (record.type == VansAssetType::Terrain)
				{
					const auto terrain = candidates.ResolveLatest<VansTerrainAsset>(record.guid);
					if (!prepareImage(terrain->heightmap) || !prepareImage(terrain->splatmaps[0]) ||
						!prepareImage(terrain->splatmaps[1]))
						return result;
				}
				if (record.type == VansAssetType::PcgMask &&
					!prepareImage(candidates.ResolveLatest<VansPcgMaskAsset>(record.guid)->pixelAsset))
					return result;
			}
			if (!images.empty())
			{
				const auto imageGenerations = repository.SeedRefresh(images, candidates);
				const auto decodedImages = VansAssetObjectBootstrapper::Publish(images, candidates);
				if (!decodedImages)
				{
					result.message = decodedImages.errors.front();
					return result;
				}
				generations.insert(generations.end(), imageGenerations.begin(), imageGenerations.end());
				for (auto& image : images) records.push_back(std::move(image));
			}
		}

		result.success = database->PublishRefreshes(std::move(records), repository, candidates,
			generations, result.message);
		if (result.success && reloadAnimation)
			ReloadSceneAnimationDefinitions(result.previewError, nullptr,
				std::vector<VansAssetGuid>(refreshedGuids.begin(), refreshedGuids.end()));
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

		result = RefreshProjectAssets({assetPath}, false);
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
