#include "../../NavigationCore/Serialization/VansNavigationSettingsJsonCodec.h"
#include "VansProjectDocumentStorage.h"

#include "../../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../../AssetCore/Storage/VansFileStorage.h"
#include "../../AssetCore/Storage/VansJsonFileStorage.h"
#include "../../AssetCore/Storage/VansStagedFileTransaction.h"
#include "../../GameplayActionSchema/VansGAFProjectConfiguration.h"
#include "../Serialization/VansProjectConfigJsonCodec.h"
#include "../Serialization/VansProjectSettingsJsonCodec.h"
#include "../VansProjectConfigValidator.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <utility>

namespace fs = std::filesystem;

namespace Vans
{
namespace
{
std::string NormalizeDocumentPath(std::filesystem::path path)
{
	std::error_code ec;
	std::filesystem::path normalized = std::filesystem::absolute(path, ec);
	if (ec)
		normalized = std::move(path);
	std::string value = normalized.lexically_normal().generic_string();
	std::transform(value.begin(), value.end(), value.begin(),
		[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
	return value;
}

} // namespace

void VansProjectDocumentStorage::RecordRead(VansProjectDocumentFingerprints& fingerprints,
	const fs::path& path, VansProjectDocumentDomain domain, VansFileReadSnapshot snapshot, bool decoded)
{
	if (!decoded && snapshot.state == VansFileReadSnapshot::State::Present)
		snapshot = {};
	const auto inserted = fingerprints.try_emplace(
		NormalizeDocumentPath(path), VansProjectDocumentObservation{domain, snapshot});
	if (!inserted.second)
		inserted.first->second.file = {};
}

void VansProjectDocumentStorage::RecordCreateTarget(VansProjectDocumentFingerprints& fingerprints,
	const fs::path& path, VansProjectDocumentDomain domain)
{
	// 修改设置的输出路径只授权创建。若路径已有观察记录，继续按原身份保存。
	fingerprints.try_emplace(NormalizeDocumentPath(path), VansProjectDocumentObservation{
		domain, {VansFileReadSnapshot::State::Missing, {}}});
}

bool VansProjectDocumentStorage::Save(const VansProjectDocumentSaveRequest& request,
	VansProjectDocumentSaveResult& result, std::string& error)
{
	result = {};
	const fs::path configPath = fs::path(request.m_ProjectRootPath) / "ForestProject.json";
	const fs::path renderSettingsPath = fs::path(request.m_ProjectRootPath) / request.m_Config.renderSettings;
	const fs::path physicsSettingsPath = fs::path(request.m_ProjectRootPath) / request.m_Config.physicsSettings;
	const fs::path navigationSettingsPath =
		fs::path(request.m_ProjectRootPath) / request.m_Config.navigationSettings;
	const fs::path collisionLayersPath =
		fs::path(request.m_ProjectRootPath) / request.m_Config.collisionLayerSettings;
	const fs::path audioMixPath = fs::path(request.m_ProjectRootPath) / request.m_Config.audioSettings;
	const fs::path projectSettingsDirectory = fs::path(request.m_ProjectRootPath) / "ProjectSettings";
	const auto gafFileNames = VansGAFProjectConfiguration::DocumentFileNames();
	std::array<fs::path, 4> gafPaths;
	for (std::size_t index = 0; index < gafPaths.size(); ++index)
		gafPaths[index] = projectSettingsDirectory / gafFileNames[index];

	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::ProjectConfig))
	{
		VansProjectConfigDiagnostics diagnostics;
		if (!VansProjectConfigValidator::ValidateForSave(request.m_Config, diagnostics, error))
			return false;
	}

	struct PendingDocument
	{
		fs::path path;
		nlohmann::json root;
	};
	// 按规范化目标顺序获取事务句柄，别名不能重复占用同一路径。
	std::map<std::string, PendingDocument> documents;
	const auto queueJson = [&](const fs::path& path, VansProjectDocumentDomain domain, nlohmann::json root)
	{
		const auto key = NormalizeDocumentPath(path);
		const auto expected = request.m_ExpectedFingerprints.find(key);
		if (expected == request.m_ExpectedFingerprints.end() ||
			expected->second.domain != domain ||
			expected->second.file.state == VansFileReadSnapshot::State::Unavailable)
		{
			error = "Project document was not loaded and cannot be saved: " + path.u8string();
			return false;
		}
		if (!documents.try_emplace(key, PendingDocument{path, std::move(root)}).second)
		{
			error = "Multiple project documents target the same path: " + path.u8string();
			return false;
		}
		return true;
	};
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::ProjectConfig) &&
		!queueJson(configPath, VansProjectDocumentDomain::ProjectConfig, VansProjectConfigJsonCodec::EncodeProjectConfig(request.m_Config)))
		return false;
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::RenderSettings) &&
		!queueJson(renderSettingsPath, VansProjectDocumentDomain::RenderSettings,
			VansProjectSettingsJsonCodec::EncodeRenderSettings(request.m_Documents.m_Settings.BuildRenderSettingsData())))
		return false;
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::PhysicsSettings) &&
		!queueJson(physicsSettingsPath, VansProjectDocumentDomain::PhysicsSettings,
			VansProjectSettingsJsonCodec::EncodePhysicsSettings(
				request.m_Documents.m_Settings.BuildPhysicsSettingsData())))
		return false;
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::NavigationSettings) &&
		!queueJson(navigationSettingsPath, VansProjectDocumentDomain::NavigationSettings,
			EncodeSerializedValueJson<nlohmann::json>(VansNavigationSettingsJsonCodec::Encode(
				request.m_Documents.m_Settings.GetNavigationSettings()))))
		return false;
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::CollisionLayers) &&
		(!request.m_Documents.m_HasCollisionLayerDocument ||
			!queueJson(collisionLayersPath, VansProjectDocumentDomain::CollisionLayers,
				EncodeSerializedValueJson<nlohmann::json>(request.m_Documents.m_CollisionLayerDocument))))
	{
		if (!request.m_Documents.m_HasCollisionLayerDocument)
			error = "Collision layer document is unavailable";
		return false;
	}
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::AudioMix) &&
		(!request.m_Documents.m_HasAudioMixDocument ||
			!queueJson(audioMixPath, VansProjectDocumentDomain::AudioMix,
				EncodeSerializedValueJson<nlohmann::json>(request.m_Documents.m_AudioMixDocument))))
	{
		if (!request.m_Documents.m_HasAudioMixDocument)
			error = "Audio mix document is unavailable";
		return false;
	}
	if (HasProjectDocumentDomain(request.m_DirtyMask, VansProjectDocumentDomain::GAFConfiguration))
	{
		if (!request.m_Documents.m_HasGAFConfiguration ||
			!request.m_Documents.m_GAFConfiguration.Validate(error))
		{
			if (!request.m_Documents.m_HasGAFConfiguration)
				error = "GAF project configuration is unavailable";
			return false;
		}
		const auto gafDocuments = VansGAFProjectConfiguration::EncodeDocuments(request.m_Documents.m_GAFConfiguration);
		const VansSerializedValue* roots[] = {&gafDocuments.settings, &gafDocuments.schemaRegistry,
			&gafDocuments.validationRules, &gafDocuments.templates};
		for (std::size_t index = 0; index < gafPaths.size(); ++index)
		{
			if (!queueJson(gafPaths[index], VansProjectDocumentDomain::GAFConfiguration, EncodeSerializedValueJson<nlohmann::json>(*roots[index])))
				return false;
		}
	}
	VansStagedFileTransaction transaction;
	for (const auto& [key, document] : documents)
	{
		VansStagedFile stage;
		if (!VansJsonFileStorage::StageWrite(document.path, document.root, stage, error))
			return false;
		const auto& snapshot = request.m_ExpectedFingerprints.at(key).file;
		if (snapshot.state == VansFileReadSnapshot::State::Missing)
			stage.requireAbsent = true;
		else
			stage.expectedTarget = snapshot.fingerprint;
		transaction.Add(std::move(stage));
	}
	if (!transaction.PreparePublish(error))
		return false;

	result.m_Fingerprints = request.m_ExpectedFingerprints;
	for (const auto& [key, document] : documents)
	{
		std::string bytes;
		if (!VansFileStorage::ReadAllBytes(document.path, bytes, error, UINT64_MAX,
			&result.m_Fingerprints.at(key).file))
		{
			const auto readError = "Cannot verify saved project document " + document.path.u8string() + ": " + error;
			error = readError;
			transaction.Rollback(error);
			return false;
		}
	}
	transaction.Commit();
	error.clear();
	return true;
}
} // namespace Vans
