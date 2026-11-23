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

	if (!config.physicsSettings.empty())
	{
		const std::string path = projectRoot + config.physicsSettings;
		VansProjectPhysicsSettingsData settings;
		std::string error;
		VansFileReadSnapshot snapshot;
		bool applied = false;
		if (VansProjectSettingsStorage::LoadPhysicsSettings(path, settings, error, &snapshot))
		{
			applied = result.m_Documents.m_Settings.ApplyPhysicsSettingsData(settings, error);
			if (applied)
				VANS_LOG("[ProjectSettings] Loaded physics settings: " << path);
			else
				VANS_LOG_ERROR("[ProjectSettings] Invalid physics settings: " << error);
		}
		else
			VANS_LOG_WARN("[ProjectSettings] Cannot read physics settings: " << path << " (" << error << ")");
		record(path, VansProjectDocumentDomain::PhysicsSettings, snapshot, applied);
	}

	if (!config.navigationSettings.empty())
	{
		const std::string path = projectRoot + config.navigationSettings;
		VansNavigationSettings settings;
		std::string error;
		VansFileReadSnapshot snapshot;
		if (VansNavigationSettingsStorage::Load(path, settings, error, &snapshot) &&
			result.m_Documents.m_Settings.SetNavigationSettings(settings, &error))
		{
			result.m_NavigationSettingsLoaded = true;
			VANS_LOG("[ProjectSettings] Loaded navigation settings: " << path);
		}
		else
		{
			result.m_NavigationSettingsError = error;
			VANS_LOG_WARN("[ProjectSettings] Cannot read navigation settings: "
				<< path << " (" << error << ")");
		}
		record(path, VansProjectDocumentDomain::NavigationSettings, snapshot, result.m_NavigationSettingsLoaded);
	}

	if (!config.collisionLayerSettings.empty())
	{
		const std::string path = projectRoot + config.collisionLayerSettings;
		VansEngine::VansCollisionLayerConfig collisionLayers;
		std::string error;
		VansFileReadSnapshot snapshot;
		const VansEngine::VansCollisionLayerLoadStatus status =
			VansEngine::VansCollisionLayerStorage::Load(path, collisionLayers, error, &snapshot);
		if (status == VansEngine::VansCollisionLayerLoadStatus::Loaded)
		{
			result.m_Documents.m_CollisionLayerDocument =
				DecodeSerializedValueJson(VansEngine::VansCollisionLayerJsonCodec::Encode(collisionLayers));
			result.m_Documents.m_CollisionLayers = std::move(collisionLayers);
			result.m_Documents.m_HasCollisionLayerDocument = true;
			VANS_LOG("[ProjectSettings] Loaded collision layers: " << path);
		}
		else
			VANS_LOG_WARN("[ProjectSettings] Cannot read collision layers: " << path << " (" << error << ")");
		record(path, VansProjectDocumentDomain::CollisionLayers, snapshot, result.m_Documents.m_HasCollisionLayerDocument);
	}

	if (!config.audioSettings.empty())
	{
		const std::string path = projectRoot + config.audioSettings;
		VansEngine::VansAudioMixConfig audioMix;
		std::string error;
		VansFileReadSnapshot snapshot;
		if (VansEngine::VansAudioMixConfigStorage::Load(path, audioMix, error, &snapshot))
		{
			result.m_Documents.m_AudioMixDocument =
				DecodeSerializedValueJson(VansEngine::VansAudioMixConfigJsonCodec::Encode(audioMix));
			result.m_Documents.m_HasAudioMixDocument = true;
			VANS_LOG("[ProjectSettings] Loaded audio mix: " << path);
		}
		else
			VANS_LOG_WARN("[ProjectSettings] Cannot read audio mix: " << path << " (" << error << ")");
		record(path, VansProjectDocumentDomain::AudioMix, snapshot, result.m_Documents.m_HasAudioMixDocument);
	}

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
