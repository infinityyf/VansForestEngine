#include "EngineAPIImpl.h"
#include "../../AssetCore/VansAssetDatabase.h"
#include "../../AssetCore/VansAssetGuid.h"
#include "../../AssetCore/VansAssetMeta.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../GameplayActionSchema/VansGameplayAssetSchema.h"
#include "../../IOCore/VansDirectoryChangeWatch.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../SceneCore/VansSceneProjectContext.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <unordered_map>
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
			case Vans::VansAssetType::SparseVolume: return AssetType::SparseVolume;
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

		AssetEntry ToAssetEntry(const VansAssetRecord& record, AssetType type)
		{
			return {record.guid.ToString(), record.sourcePath.filename().u8string(),
				record.sourcePath.string(), type};
		}
	}

	class VansProjectDirectoryCatalog final
	{
	public:
		std::shared_ptr<const ProjectDirectorySnapshot> Read(
			const VansProjectManager& project, const std::filesystem::path& requested)
		{
			const auto identity = project.GetSceneProjectIdentity();
			if (identity != m_Project || m_Root.empty())
			{
				m_Pages.clear();
				m_Project = identity;
				const auto path = project.IsProjectLoaded()
					? std::filesystem::path(project.GetProjectRootPath())
					: std::filesystem::path(project.GetPathResolver().GetEngineRoot()) / "EngineAssets";
				std::error_code error;
				m_Root = path.is_absolute() ? std::filesystem::weakly_canonical(path, error) : std::filesystem::path{};
				if (error)
					m_Root.clear();
			}

			const auto now = Clock::now();
			if (now >= m_NextPrune)
			{
				for (auto i = m_Pages.begin(); i != m_Pages.end();)
				{
					if (now - i->second.lastRead > std::chrono::seconds(3))
						i = m_Pages.erase(i);
					else
						++i;
				}
				m_NextPrune = now + std::chrono::seconds(3);
			}

			const auto [position, inserted] = m_Pages.try_emplace(requested);
			auto& page = position->second;
			page.lastRead = now;
			const auto* database = project.GetAssetDatabase();
			const auto revision = database ? database->CatalogRevision() : 0;
			if (inserted)
			{
				std::error_code error;
				page.directory = std::filesystem::weakly_canonical(requested, error);
				if (error || !InsideRoot(page.directory))
				{
					auto unavailable = std::make_shared<ProjectDirectorySnapshot>();
					unavailable->error = "Directory is unavailable in the active asset browser.";
					page.snapshot = std::move(unavailable);
					page.directory.clear();
				}
			}
			if (page.directory.empty())
				return page.snapshot;

			const auto change = page.watch.Poll();
			bool rescan = !page.snapshot || change == VansDirectoryChange::Changed;
			if (now >= page.nextProbe)
			{
				page.nextProbe = now + std::chrono::seconds(1);
				std::error_code error;
				rescan |= change == VansDirectoryChange::Unavailable || !page.snapshot ||
					!page.snapshot->error.empty() ||
					!std::filesystem::is_directory(page.directory, error);
			}
			if (rescan)
			{
				if (change == VansDirectoryChange::Unavailable)
					page.watch.Start(page.directory);
				auto snapshot = List(page.directory);
				AttachIdentities(*snapshot, database);
				page.snapshot = std::move(snapshot);
				page.revision = revision;
			}
			else if (revision != page.revision)
			{
				auto snapshot = std::make_shared<ProjectDirectorySnapshot>(*page.snapshot);
				AttachIdentities(*snapshot, database);
				page.snapshot = std::move(snapshot);
				page.revision = revision;
			}
			return page.snapshot;
		}

	private:
		using Clock = std::chrono::steady_clock;
		struct Page
		{
			std::filesystem::path directory;
			VansDirectoryChangeWatch watch;
			std::shared_ptr<const ProjectDirectorySnapshot> snapshot;
			std::uint64_t revision = 0;
			Clock::time_point nextProbe{};
			Clock::time_point lastRead{};
		};

		bool InsideRoot(const std::filesystem::path& directory) const
		{
			if (m_Root.empty() || directory.empty())
				return false;
			const auto relative = directory.lexically_relative(m_Root);
			return directory == m_Root ||
				(!relative.empty() && !relative.is_absolute() &&
				 std::find(relative.begin(), relative.end(), std::filesystem::path("..")) == relative.end());
		}

		static std::shared_ptr<ProjectDirectorySnapshot> List(const std::filesystem::path& directory)
		{
			auto page = std::make_shared<ProjectDirectorySnapshot>();
			std::error_code error;
			const std::filesystem::directory_iterator end;
			for (std::filesystem::directory_iterator i(directory, error); !error && i != end; i.increment(error))
			{
				ProjectDirectoryEntry entry;
				entry.path = i->path();
				entry.directory = i->is_directory(error);
				if (error)
					break;
				entry.name = entry.path.filename().u8string();
				if (!entry.directory)
				{
					entry.extension = entry.path.extension().u8string();
					if (entry.extension == ".meta")
						continue;
					entry.stem = entry.path.stem().u8string();
					const auto type = VansAssetDatabase::Classify(entry.path);
					entry.type = ToEditorAssetType(type);
					entry.opensAuthoring = type == VansAssetType::AnimatorController || type == VansAssetType::BoneMask ||
						type == VansAssetType::Timeline || type == VansAssetType::Prefab || type == VansAssetType::Particle ||
						VansGameplayAssetSchemaRegistry::IsGameplayAssetType(type);
				}
				page->entries.push_back(std::move(entry));
			}
			if (error)
			{
				page->entries.clear();
				page->error = "Cannot list directory: " + error.message();
			}
			return page;
		}

		static void AttachIdentities(ProjectDirectorySnapshot& snapshot, const VansAssetDatabase* database)
		{
			if (!database)
				return;
			for (auto& entry : snapshot.entries)
			{
				entry.assetGuid.clear();
				if (entry.directory || entry.type == AssetType::Unknown)
					continue;
				const auto record = database->Find(entry.path);
				if (record && record->state != VansAssetState::Missing)
					entry.assetGuid = record->guid.ToString();
			}
		}

		VansSceneProjectIdentity m_Project;
		std::filesystem::path m_Root;
		std::unordered_map<std::filesystem::path, Page> m_Pages;
		Clock::time_point m_NextPrune{};
	};

	std::shared_ptr<const ProjectDirectorySnapshot> EngineAPIImpl::GetProjectDirectorySnapshot(
		const std::filesystem::path& directory)
	{
		if (!m_ProjectDirectoryCatalog)
			m_ProjectDirectoryCatalog = std::make_shared<VansProjectDirectoryCatalog>();
		return m_ProjectDirectoryCatalog->Read(VansProjectManager::Get(), directory);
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

			entries.push_back(ToAssetEntry(record, type));
		}

		return entries;
	}

	std::optional<AssetEntry> EngineAPIImpl::ResolveAssetPath(const std::filesystem::path& assetPath) const
	{
		const auto& project = VansProjectManager::Get();
		const auto* database = project.GetAssetDatabase();
		if (!database || assetPath.empty())
			return std::nullopt;

		const auto source = assetPath.is_absolute() ? assetPath :
			std::filesystem::path(project.GetProjectRootPath()) / assetPath;
		const auto record = database->Find(source);
		if (!record || record->state == VansAssetState::Missing)
			return std::nullopt;
		std::error_code error;
		if (!record->memoryOnly && !std::filesystem::is_regular_file(record->sourcePath, error))
			return std::nullopt;
		return ToAssetEntry(*record, ToEditorAssetType(record->type));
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
		resolution.asset = ToAssetEntry(*record, ToEditorAssetType(record->type));
		resolution.sourcePath = record->sourcePath.string();
		Vans::VansTextureAssetImportSettings import;
		if (record->type == Vans::VansAssetType::Texture)
		{
			const auto meta = Vans::VansProjectManager::Get().GetAssetObjectRepository()
				.ResolveLatest<Vans::VansAssetMeta>(guid);
			std::string error;
			if (meta) Vans::ReadTextureImportSettings(*meta, import, error);
		}
		resolution.textureImport.available = import.available;
		resolution.textureImport.linear = import.linear;
		resolution.textureImport.compressed = import.compressed;
		resolution.textureImport.mipmapped = import.mipmapped;
		resolution.textureImport.channelCount = import.channelCount;
		resolution.textureImport.usage = import.usage;
		resolution.textureImport.precision = import.precision;
		resolution.textureImport.maxResidentDimension = import.maxResidentDimension;
		return resolution;
	}
}
