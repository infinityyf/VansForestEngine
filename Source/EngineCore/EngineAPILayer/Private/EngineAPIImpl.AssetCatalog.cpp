#include "EngineAPIImpl.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace Vans::EditorAPI
{
	namespace
	{
		AssetType ToEditorAssetType(Vans::VansAssetType type)
		{
			switch (type)
			{
			case Vans::VansAssetType::Model: return AssetType::Model;
			case Vans::VansAssetType::Texture: return AssetType::Texture;
			case Vans::VansAssetType::IESProfile: return AssetType::IESProfile;
			case Vans::VansAssetType::Material: return AssetType::Material;
			case Vans::VansAssetType::Shader: return AssetType::Shader;
			case Vans::VansAssetType::Audio: return AssetType::Audio;
			case Vans::VansAssetType::Video: return AssetType::Video;
			case Vans::VansAssetType::Scene: return AssetType::Scene;
			case Vans::VansAssetType::Particle: return AssetType::Particle;
            case Vans::VansAssetType::NavigationMesh: return AssetType::NavigationMesh;
            case Vans::VansAssetType::AIBehavior: return AssetType::AIBehavior;
			case Vans::VansAssetType::AnimationClip: return AssetType::AnimationClip;
			case Vans::VansAssetType::AnimatorController: return AssetType::AnimatorController;
			case Vans::VansAssetType::AnimationRig: return AssetType::AnimationRig;
			case Vans::VansAssetType::RetargetProfile: return AssetType::RetargetProfile;
			case Vans::VansAssetType::BoneMask: return AssetType::BoneMask;
			case Vans::VansAssetType::Timeline: return AssetType::Timeline;
			case Vans::VansAssetType::ActionDefinition: return AssetType::ActionDefinition;
			case Vans::VansAssetType::ActionSet: return AssetType::ActionSet;
			case Vans::VansAssetType::GameplayEffect: return AssetType::GameplayEffect;
			case Vans::VansAssetType::GameplayCue: return AssetType::GameplayCue;
			case Vans::VansAssetType::AttributeSet: return AssetType::AttributeSet;
			case Vans::VansAssetType::TargetingPolicy: return AssetType::TargetingPolicy;
			case Vans::VansAssetType::GameplayTagTree: return AssetType::GameplayTagTree;
			case Vans::VansAssetType::PayloadSchema: return AssetType::PayloadSchema;
			case Vans::VansAssetType::ActionGraph: return AssetType::ActionGraph;
			case Vans::VansAssetType::CameraRigProfile: return AssetType::CameraRigProfile;
			case Vans::VansAssetType::CameraShakeProfile: return AssetType::CameraShakeProfile;
			case Vans::VansAssetType::DamageProfile: return AssetType::DamageProfile;
			case Vans::VansAssetType::GAFEditorLayout: return AssetType::GAFEditorLayout;
			case Vans::VansAssetType::SkinProfile: return AssetType::SkinProfile;
			case Vans::VansAssetType::PostProcessProfile: return AssetType::PostProcessProfile;
			case Vans::VansAssetType::RagdollProfile: return AssetType::RagdollProfile;
			case Vans::VansAssetType::AudioReverbPreset: return AssetType::AudioReverbPreset;
			case Vans::VansAssetType::AudioBusSnapshot: return AssetType::AudioBusSnapshot;
			case Vans::VansAssetType::AudioDuckingRules: return AssetType::AudioDuckingRules;
			case Vans::VansAssetType::UIScreen: return AssetType::UIScreen;
			case Vans::VansAssetType::UIComponent: return AssetType::UIComponent;
			case Vans::VansAssetType::UIThemeTokens: return AssetType::UIThemeTokens;
			case Vans::VansAssetType::UILocalization: return AssetType::UILocalization;
			case Vans::VansAssetType::UIXaml: return AssetType::UIXaml;
			case Vans::VansAssetType::VegetationConfig: return AssetType::VegetationConfig;
			case Vans::VansAssetType::Terrain: return AssetType::Terrain;
			case Vans::VansAssetType::PlantType: return AssetType::PlantType;
			case Vans::VansAssetType::PcgMask: return AssetType::PcgMask;
			case Vans::VansAssetType::PcgSpline: return AssetType::PcgSpline;
			case Vans::VansAssetType::Prefab: return AssetType::Prefab;
			case Vans::VansAssetType::RenderPass: return AssetType::RenderPass;
			default: return AssetType::Unknown;
			}
		}
	}

	std::vector<AssetEntry> EngineAPIImpl::QueryAssets(AssetTypeFilter filter) const
	{
		std::vector<AssetEntry> entries;
		const Vans::VansAssetDatabase* database = Vans::VansProjectManager::Get().GetAssetDatabase();
		if (!database)
			return entries;

		for (const Vans::VansAssetRecord& record : database->All())
		{
			if (record.state == Vans::VansAssetState::Missing)
				continue;

			const AssetType type = ToEditorAssetType(record.type);
			if (filter.type != AssetType::Unknown && type != filter.type)
				continue;
			if (!filter.includeUnknown && type == AssetType::Unknown)
				continue;
			if (filter.requiredCapability == AssetQueryCapability::SkeletalModel &&
				!record.hasSkeletalMesh)
			{
				continue;
			}

			AssetEntry entry;
			entry.id = 0;
			entry.guid = record.guid.ToString();
			entry.name = record.sourcePath.filename().string();
			entry.relativePath = record.sourcePath.string();
			entry.type = type;
			entries.push_back(std::move(entry));
		}

		return entries;
	}

	AssetDragPayload EngineAPIImpl::CreateAssetDragPayload(const std::string& assetPath)
	{
		AssetDragPayload payload;
		auto& projectManager = Vans::VansProjectManager::Get();
		if (!projectManager.IsProjectLoaded())
			return payload;

		Vans::VansAssetDatabase* database = projectManager.GetAssetDatabase();
		if (!database)
			return payload;

		const std::filesystem::path sourcePath(assetPath);
		std::string registrationError;
		if (!database->Find(sourcePath))
			database->RegisterOrRefresh(
				sourcePath,
				VansAssetOperationPolicy::Authoring(),
				registrationError);

		if (const auto record = database->Find(sourcePath))
		{
			payload.available = true;
			payload.guid = record->guid.ToString();
			payload.sourcePath = record->sourcePath.string();
			payload.displayName = record->sourcePath.filename().string();
			payload.assetType = ToEditorAssetType(record->type);
		}
		else
		{
			payload.error = registrationError;
		}

		return payload;
	}

	AssetGuidResolution EngineAPIImpl::ResolveAssetGuid(const std::string& assetGuid) const
	{
		AssetGuidResolution resolution;
		Vans::VansAssetGuid guid;
		if (!Vans::VansAssetGuid::TryParse(assetGuid, guid))
			return resolution;

		const Vans::VansAssetDatabase* database = Vans::VansProjectManager::Get().GetAssetDatabase();
		if (!database)
			return resolution;

		const auto record = database->Find(guid);
		if (!record || record->state == Vans::VansAssetState::Missing)
			return resolution;

		resolution.found = true;
		resolution.asset.id = 0;
		resolution.asset.guid = record->guid.ToString();
		resolution.asset.name = record->sourcePath.filename().string();
		resolution.asset.relativePath = record->sourcePath.string();
		resolution.asset.type = ToEditorAssetType(record->type);
		resolution.sourcePath = record->sourcePath.string();
		Vans::VansTextureAssetImportSettings import;
		if (record->type == Vans::VansAssetType::Texture)
		{
			const auto meta = Vans::VansProjectManager::Get().GetAssetObjectRepository()
				.ResolveLatest<Vans::VansAssetMeta>(guid);
			std::string error;
			if (meta) Vans::VansAssetDatabase::ReadTextureImportSettings(*meta, import, error);
		}
		resolution.textureImport.available = import.available;
		resolution.textureImport.linear = import.linear;
		resolution.textureImport.compressed = import.compressed;
		resolution.textureImport.mipmapped = import.mipmapped;
		resolution.textureImport.channelCount = import.channelCount;
		resolution.textureImport.precision = import.precision;
		resolution.textureImport.maxResidentDimension = import.maxResidentDimension;
		return resolution;
	}
}
