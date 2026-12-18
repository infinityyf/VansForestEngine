#include "../NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "VansProjectDocumentLoader.h"

#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AudioCore/Serialization/VansAudioMixConfigJsonCodec.h"
#include "../AudioCore/VansAudioMixConfig.h"
#include "../PhysicsCore/Serialization/VansCollisionLayerJsonCodec.h"
#include "../PhysicsCore/Storage/VansCollisionLayerStorage.h"
#include "../Util/VansLog.h"
#include "Serialization/VansProjectSettingsJsonCodec.h"
#include "Storage/VansProjectSettingsStorage.h"
#include "Storage/VansProjectDocumentStorage.h"
#include "VansProjectConfig.h"

#include <nlohmann/json.hpp>
#include <utility>
#include <vector>

namespace Vans
{
VansProjectDocumentLoadResult VansProjectDocumentLoader::Load(const std::string& projectRoot,
															  const VansProjectConfig& config,
															  const std::string& engineRoot)
{
	VansProjectDocumentLoadResult result;
	result.m_Documents.m_Settings.SetDefaults();
	const auto record = [&](const std::filesystem::path& path, VansProjectDocumentDomain domain,
		VansFileReadSnapshot snapshot, bool decoded)
	{
		VansProjectDocumentStorage::RecordRead(result.m_Fingerprints, path, domain, snapshot, decoded);
	};

	if (!config.renderSettings.empty())
	{
		const std::string path = projectRoot + config.renderSettings;
		VansProjectRenderSettingsData settings;
		std::vector<std::string> warnings;
		std::string error;
		VansFileReadSnapshot snapshot;
		if (VansProjectSettingsStorage::LoadRenderSettings(path, settings, warnings, error, &snapshot))
		{
			for (const std::string& warning : warnings)
				VANS_LOG_WARN("[ProjectSettings] " << warning);
			if (!result.m_Documents.m_Settings.ApplyRenderSettingsData(settings, error))
            {
                result.m_RenderSettingsError=path+": "+error;
                VANS_LOG_ERROR("[ProjectSettings] Invalid render settings: " << result.m_RenderSettingsError);
            }
			else
			{
                result.m_RenderSettingsLoaded=true;
				VANS_LOG("[ProjectSettings] Loaded render settings: " << path);
			}
		}
        else
        {
            result.m_RenderSettingsError=path+": "+error;
            VANS_LOG_ERROR("[ProjectSettings] Cannot read render settings: " << result.m_RenderSettingsError);
        }
		record(path, VansProjectDocumentDomain::RenderSettings, snapshot, result.m_RenderSettingsLoaded);
	}

	// 每个设置域记录同一份读取快照，解码或应用失败都禁止后续覆盖。
	auto& documents = result.m_Documents;
	using Domain = VansProjectDocumentDomain;
	const auto load = [&](const std::string& relative, Domain domain, const char* label, auto read) {
		if (relative.empty()) return false;
		const auto path = projectRoot + relative;
		VansFileReadSnapshot snapshot;
		std::string error;
		const bool applied = read(path, error, snapshot);
		if (applied)
			VANS_LOG("[ProjectSettings] Loaded " << label << ": " << path);
		else
			VANS_LOG_WARN("[ProjectSettings] Cannot read " << label << ": " << path << " (" << error << ")");
		record(path, domain, snapshot, applied);
		return applied;
	};
	load(config.physicsSettings, Domain::PhysicsSettings, "physics settings", [&](const auto& path, auto& error, auto& snapshot) {
		VansProjectPhysicsSettingsData settings;
		if (!VansProjectSettingsStorage::LoadPhysicsSettings(path, settings, error, &snapshot)) return false;
		if (documents.m_Settings.ApplyPhysicsSettingsData(settings, error)) return true;
		VANS_LOG_ERROR("[ProjectSettings] Invalid physics settings: " << error);
		return false;
	});
	result.m_NavigationSettingsLoaded = load(config.navigationSettings, Domain::NavigationSettings, "navigation settings",
		[&](const auto& path, auto& error, auto& snapshot) {
			VansNavigationSettings settings;
			if (VansNavigationSettingsStorage::Load(path, settings, error, &snapshot) &&
				documents.m_Settings.SetNavigationSettings(settings, &error)) return true;
			result.m_NavigationSettingsError = error;
			return false;
		});
	documents.m_HasCollisionLayerDocument = load(config.collisionLayerSettings, Domain::CollisionLayers, "collision layers",
		[&](const auto& path, auto& error, auto& snapshot) {
			VansEngine::VansCollisionLayerConfig layers;
			if (VansEngine::VansCollisionLayerStorage::Load(path, layers, error, &snapshot) !=
				VansEngine::VansCollisionLayerLoadStatus::Loaded) return false;
			documents.m_CollisionLayerDocument = DecodeSerializedValueJson(VansEngine::VansCollisionLayerJsonCodec::Encode(layers));
			documents.m_CollisionLayers = std::move(layers);
			return true;
		});
	documents.m_HasAudioMixDocument = load(config.audioSettings, Domain::AudioMix, "audio mix",
		[&](const auto& path, auto& error, auto& snapshot) {
			VansEngine::VansAudioMixConfig mix;
			if (!VansEngine::VansAudioMixConfigStorage::Load(path, mix, error, &snapshot)) return false;
			documents.m_AudioMixDocument = DecodeSerializedValueJson(VansEngine::VansAudioMixConfigJsonCodec::Encode(mix));
			return true;
		});

	std::string gafError;
	std::array<VansFileReadSnapshot, 4> gafSnapshots;
	if (VansGAFProjectConfiguration::LoadForProject(projectRoot, engineRoot, result.m_Documents.m_GAFConfiguration,
		gafError, &gafSnapshots))
	{
		result.m_Documents.m_HasGAFConfiguration = true;
		VANS_LOG("[ProjectSettings] Loaded GAF project configuration");
	}
	else
	{
		result.m_Documents.m_GAFConfiguration = {};
		VANS_LOG_WARN("[ProjectSettings] Cannot read GAF configuration: " << gafError);
	}

	const auto gafFiles = VansGAFProjectConfiguration::DocumentFileNames();
	for (std::size_t index = 0; index < gafFiles.size(); ++index)
		record(std::filesystem::path(projectRoot) / "ProjectSettings" / gafFiles[index],
			VansProjectDocumentDomain::GAFConfiguration, gafSnapshots[index], result.m_Documents.m_HasGAFConfiguration);

	return result;
}
} // namespace Vans
