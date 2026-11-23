#include "VansAssetDatabase.h"
#include "VansAssetObjectRepository.h"
#include "VansTextureResidentMip.h"
#include "VansDerivedArtifactLayout.h"
#include "Importers/VansTextureCooker.h"
#include "Storage/VansAssetMetaStorage.h"
#include "Storage/VansFileStorage.h"

#include <nlohmann/json.hpp>
#include "../Util/VansFileFingerprint.h"
#include "../Util/VansLog.h"

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <utility>

namespace Vans
{
namespace
{
constexpr VansAssetTypeDescriptor AssetTypes[] =
{
	{ VansAssetType::Model, "model", ".fbx", "ModelImporter" },
	{ VansAssetType::Texture, "texture", ".png", "TextureImporter" },
	{ VansAssetType::IESProfile, "iesProfile", ".ies", "IESProfileImporter" },
	{ VansAssetType::Material, "material", ".mat", "MaterialImporter" },
	{ VansAssetType::Shader, "shader", ".vshader", "ShaderImporter" },
	{ VansAssetType::RenderPass, "renderPass", ".vrenderpass", "RenderPassImporter" },
	{ VansAssetType::Audio, "audio", ".wav", "AudioImporter" },
	{ VansAssetType::Video, "video", ".mp4", "VideoImporter" },
	{ VansAssetType::Scene, "scene", ".vscene", "SceneImporter" },
	{ VansAssetType::Particle, "particle", ".particle", "ParticleImporter" },
	{ VansAssetType::AnimationClip, "animationClip", ".vclip", "AnimationClipImporter" },
	{ VansAssetType::AnimatorController, "animatorController", ".vanimator", "AnimatorControllerImporter" },
	{ VansAssetType::AnimationRig, "animationRig", ".vanimrig", "AnimationRigImporter" },
	{ VansAssetType::RetargetProfile, "retargetProfile", ".vretarget", "RetargetProfileImporter" },
	{ VansAssetType::BoneMask, "boneMask", ".vbonemask", "BoneMaskImporter" },
	{ VansAssetType::Timeline, "timeline", ".vtimeline", "TimelineImporter" },
	{ VansAssetType::NavigationMesh, "navigationMesh", ".vnavmesh", "NavigationMeshImporter" },
	{ VansAssetType::AIBehavior, "aiBehavior", ".vaibehavior", "AIBehaviorImporter" },
	{ VansAssetType::ActionDefinition, "actionDefinition", ".vaction", "GameplayActionImporter" },
	{ VansAssetType::ActionSet, "actionSet", ".vactionset", "GameplayActionSetImporter" },
	{ VansAssetType::GameplayEffect, "gameplayEffect", ".veffect", "GameplayEffectImporter" },
	{ VansAssetType::GameplayCue, "gameplayCue", ".vcue", "GameplayCueImporter" },
	{ VansAssetType::AttributeSet, "attributeSet", ".vattributeset", "GameplayAttributeSetImporter" },
	{ VansAssetType::TargetingPolicy, "targetingPolicy", ".vtargeting", "GameplayTargetingImporter" },
	{ VansAssetType::GameplayTagTree, "gameplayTagTree", ".vtagtree", "GameplayTagTreeImporter" },
	{ VansAssetType::PayloadSchema, "payloadSchema", ".vpayloadschema", "GameplayPayloadSchemaImporter" },
	{ VansAssetType::ActionGraph, "actionGraph", ".vactiongraph", "GameplayActionGraphImporter" },
	{ VansAssetType::CameraRigProfile, "cameraRigProfile", ".vcamerarig", "CameraRigProfileImporter" },
	{ VansAssetType::CameraShakeProfile, "cameraShakeProfile", ".vcamerashake", "CameraShakeProfileImporter" },
	{ VansAssetType::GAFEditorLayout, "gafEditorLayout", ".gafeditorlayout", "GAFEditorLayoutImporter" },
	{ VansAssetType::SkinProfile, "skinProfile", ".skinprofile", "SkinProfileImporter" },
	{ VansAssetType::PostProcessProfile, "postProcessProfile", ".pprofile", "PostProcessProfileImporter" },
	{ VansAssetType::RagdollProfile, "ragdollProfile", ".vragdoll", "RagdollProfileImporter" },
	{ VansAssetType::AudioReverbPreset, "audioReverbPreset", ".vreverb", "AudioReverbPresetImporter" },
	{ VansAssetType::AudioBusSnapshot, "audioBusSnapshot", ".vaudiosnapshot", "AudioBusSnapshotImporter" },
	{ VansAssetType::AudioDuckingRules, "audioDuckingRules", ".vducking", "AudioDuckingRulesImporter" },
	{ VansAssetType::UIScreen, "uiScreen", ".vui.json", "UIScreenImporter" },
	{ VansAssetType::UIComponent, "uiComponent", ".vcomp.json", "UIComponentImporter" },
	{ VansAssetType::UIThemeTokens, "uiThemeTokens", ".tokens.json", "UIThemeTokensImporter" },
	{ VansAssetType::UILocalization, "uiLocalization", ".loc.json", "UILocalizationImporter" },
	{ VansAssetType::UIXaml, "uiXaml", ".xaml", "UIXamlImporter" },
	{ VansAssetType::VegetationConfig, "vegetationConfig", {}, "VegetationConfigImporter" },
	{ VansAssetType::Terrain, "terrain", ".vterrain", "TerrainImporter" },
	{ VansAssetType::PlantType, "plantType", ".vplant", "PlantTypeImporter" },
	{ VansAssetType::PcgMask, "pcgMask", ".vpcgmask", "PcgMaskImporter" },
	{ VansAssetType::PcgSpline, "pcgSpline", ".vpcgspline", "PcgSplineImporter" },
	{ VansAssetType::DamageProfile, "damageProfile", ".vdamage", "DamageProfileImporter" },
	{ VansAssetType::Prefab, "prefab", ".vprefab", "PrefabImporter" }
};

struct VansAssetExtensionAlias
{
	VansAssetType type;
	std::string_view extension;
};

constexpr VansAssetExtensionAlias AssetExtensionAliases[] =
{
	{ VansAssetType::Model, ".obj" },
	{ VansAssetType::Model, ".gltf" },
	{ VansAssetType::Model, ".glb" },
	{ VansAssetType::Texture, ".jpg" },
	{ VansAssetType::Texture, ".jpeg" },
	{ VansAssetType::Texture, ".tga" },
	{ VansAssetType::Texture, ".hdr" },
	{ VansAssetType::Texture, ".exr" },
	{ VansAssetType::Texture, ".cubemap" },
	{ VansAssetType::Shader, ".vshader.json" },
	{ VansAssetType::Audio, ".mp3" },
	{ VansAssetType::Audio, ".ogg" },
	{ VansAssetType::Audio, ".flac" },
	{ VansAssetType::Video, ".mkv" },
	{ VansAssetType::Video, ".avi" },
	{ VansAssetType::Video, ".mov" },
	{ VansAssetType::Video, ".webm" },
	{ VansAssetType::Scene, ".scene" },
};

std::wstring LowerFileName(const std::filesystem::path& path)
{
	std::wstring value = path.filename().wstring();
	std::transform(value.begin(), value.end(), value.begin(), [](wchar_t character)
	{
		return static_cast<wchar_t>(std::towlower(character));
	});
	return value;
}

bool EndsWith(std::wstring_view value, std::string_view asciiSuffix)
{
	if (value.size() < asciiSuffix.size()) return false;
	const std::size_t offset = value.size() - asciiSuffix.size();
	for (std::size_t index = 0; index < asciiSuffix.size(); ++index)
		if (value[offset + index] != static_cast<wchar_t>(asciiSuffix[index])) return false;
	return true;
}

bool HasPathComponent(const std::filesystem::path& path, const std::wstring& expected)
{
	for (const std::filesystem::path& component : path)
	{
		std::wstring value = component.wstring();
		std::transform(value.begin(), value.end(), value.begin(),
			[](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
		if (value == expected)
			return true;
	}
	return false;
}
}

VansAssetOperationPolicy VansAssetOperationPolicy::ReadOnly()
{
    return {};
}

VansAssetOperationPolicy VansAssetOperationPolicy::Authoring()
{
    VansAssetOperationPolicy policy;
    policy.meta = VansAssetMetaPolicy::CreateMissing;
    return policy;
}

VansAssetOperationPolicy VansAssetOperationPolicy::Cooking()
{
    VansAssetOperationPolicy policy = Authoring();
    policy.artifact = VansAssetArtifactPolicy::CookIfNeeded;
    return policy;
}

VansAssetDatabase::VansAssetDatabase(
    std::filesystem::path assetsRoot,
    std::filesystem::path artifactRoot)
    : m_AssetsRoot(std::filesystem::absolute(std::move(assetsRoot)).lexically_normal())
    , m_ArtifactRoot(artifactRoot.empty()
        ? std::filesystem::path{}
        : std::filesystem::absolute(std::move(artifactRoot)).lexically_normal())
{
}

struct VansAssetDatabase::ScanFingerprints
{
    using Json = nlohmann::json;
    static constexpr std::uint64_t MaxBytes = 32 * 1024 * 1024;

    explicit ScanFingerprints(const std::filesystem::path& path)
    {
        VansScopedIOContext io(VansIODomain::Derived, "AssetDatabase.ScanFingerprints");
        std::string bytes, error;
        if (!VansFileStorage::ReadAllBytes(path, bytes, error, MaxBytes))
            return;
        auto document = Json::parse(bytes, nullptr, false);
        if (document.is_object() && document.contains("version") && document["version"] == 1 &&
            document.contains("files") && document["files"].is_object())
            previous = std::move(document["files"]);
    }

    bool Resolve(const std::filesystem::path& root, const std::filesystem::path& path,
        VansFileFingerprint& fingerprint, std::string& error)
    {
        const auto key = path.lexically_relative(root).generic_u8string();
        std::optional<VansFileFingerprint> verified;
        const auto found = previous.find(key);
        if (found != previous.end() && found->is_array() && found->size() == 8 &&
            std::all_of(found->begin(), found->end(), [](const auto& value) { return value.is_number_integer(); }))
        {
            const auto& entry = *found;
            const VansReadFileMetadata metadata{entry[0].get<std::uint64_t>(), entry[1].get<std::uint64_t>(),
                entry[2].get<std::uint64_t>(), entry[3].get<std::int64_t>(), entry[4].get<std::int64_t>(),
                entry[5].get<std::int64_t>(), entry[6].get<std::int64_t>()};
            verified = VansFileFingerprint{metadata.size, FileWriteTimeTicks(metadata),
                entry[7].get<std::uint64_t>(), metadata};
        }

        bool hit = false;
        if (!ComputeFileFingerprint(path, fingerprint, &error, verified ? &*verified : nullptr, &hit))
            return false;
        const auto& metadata = fingerprint.metadata;
        if (hit)
            ++reused;
        else
            hashedBytes += metadata.size;
        current[key] = Json::array({metadata.size, metadata.device, metadata.inode,
            metadata.modifiedSeconds, metadata.modifiedNanoseconds, metadata.changedSeconds,
            metadata.changedNanoseconds, fingerprint.contentHash});
        return true;
    }

    void Publish(const std::filesystem::path& path)
    {
        VANS_LOG("[AssetDatabase] Fingerprints reused=" << reused << " hashedBytes=" << hashedBytes);
        if (current == previous)
            return;
        VansScopedIOContext io(VansIODomain::Derived, "AssetDatabase.ScanFingerprints");
        const auto bytes = Json{{"version", 1}, {"files", std::move(current)}}.dump();
        std::string error;
        if (bytes.size() <= MaxBytes && !VansFileStorage::WriteAtomicBytes(path, bytes, error))
            VANS_LOG_WARN("[AssetDatabase] Cannot publish file fingerprint cache: " << error);
    }

    Json previous = Json::object();
    Json current = Json::object();
    std::size_t reused = 0;
    std::uint64_t hashedBytes = 0;
};

VansAssetScanResult VansAssetDatabase::Scan(const VansAssetOperationPolicy& policy, bool useFingerprintCache)
{
    VansAssetScanResult result;
    std::error_code ec;
    if (!std::filesystem::is_directory(m_AssetsRoot, ec))
    {
        result.errors.push_back("Assets root is not a directory: " + m_AssetsRoot.string());
        return result;
    }

    const auto fingerprintCache = VansDerivedArtifactLayout::ProjectFileFingerprints(m_ArtifactRoot);
    std::optional<ScanFingerprints> fingerprints;
    if (useFingerprintCache && fingerprintCache)
        fingerprints.emplace(fingerprintCache.path);

    {
        std::unique_lock lock(m_Mutex);
        m_ByPath.clear();
        for (auto& [guid, record] : m_ByGuid)
		{
			if (record.memoryOnly)
				m_ByPath[PathKey(record.sourcePath)] = guid;
			else
				record.state = VansAssetState::Missing;
		}
    }

    for (std::filesystem::recursive_directory_iterator it(m_AssetsRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec))
    {
        if (ec)
        {
            result.errors.push_back(ec.message());
            ec.clear();
            continue;
        }
        if (!it->is_regular_file(ec) || EndsWith(LowerFileName(it->path()), ".meta"))
            continue;
        if (Classify(it->path()) == VansAssetType::Unknown)
            continue;
        const bool hadMeta = std::filesystem::exists(VansAssetMeta::MetaPathFor(it->path()));
        std::string error;
        bool artifactCooked = false;
        if (RegisterOrRefresh(it->path(), policy, error, &artifactCooked, fingerprints ? &*fingerprints : nullptr))
        {
            ++result.registered;
            if (!hadMeta)
                ++result.generatedMeta;
            if (artifactCooked)
                ++result.cookedArtifacts;
        }
        else
            result.errors.push_back(std::move(error));
    }
    if (fingerprints)
        fingerprints->Publish(fingerprintCache.path);
    return result;
}

bool VansAssetDatabase::RegisterOrRefresh(const std::filesystem::path& sourcePath,
    const VansAssetOperationPolicy& policy, std::string& error, bool* artifactCooked)
{
    return RegisterOrRefresh(sourcePath, policy, error, artifactCooked, nullptr);
}

bool VansAssetDatabase::RegisterNew(const std::filesystem::path& sourcePath,
    VansAssetGuid expectedGuid, VansAssetRecord& registered, std::string& error)
{
    return RegisterOrRefresh(sourcePath, VansAssetOperationPolicy::ReadOnly(),
        error, nullptr, nullptr, &expectedGuid, &registered);
}

bool VansAssetDatabase::UndoNewRegistration(const VansAssetRecord& registered)
{
    std::unique_lock lock(m_Mutex);
    const auto path = m_ByPath.find(PathKey(registered.sourcePath));
    const auto record = m_ByGuid.find(registered.guid);
    if (path == m_ByPath.end() || path->second != registered.guid ||
        record == m_ByGuid.end() || record->second.generation != registered.generation)
        return false;

    m_ByPath.erase(path);
    m_ByGuid.erase(record);
    m_CatalogRevision.fetch_add(1, std::memory_order_release);
    return true;
}

bool VansAssetDatabase::RegisterOrRefresh(const std::filesystem::path& sourcePath,
    const VansAssetOperationPolicy& policy, std::string& error, bool* artifactCooked,
    ScanFingerprints* fingerprints, const VansAssetGuid* expectedNewGuid, VansAssetRecord* registered)
{
    VansAssetRecord record;
    if (!ReadRecord(sourcePath, policy, record, error, artifactCooked, fingerprints))
        return false;

    const auto key = PathKey(record.sourcePath);
    std::unique_lock lock(m_Mutex);
    if (expectedNewGuid && (record.guid != *expectedNewGuid || m_ByPath.count(key) || m_ByGuid.count(record.guid)))
    {
        error = "New asset path or GUID is no longer available: " + record.sourcePath.u8string();
        return false;
    }
    if (!ValidateRegistration(record, key, error))
        return false;

    auto& live = m_ByGuid[record.guid];
    record.generation = live.generation + 1;
    const bool newPath = m_ByPath.insert_or_assign(key, record.guid).second;
    live = std::move(record);
    if (newPath)
        m_CatalogRevision.fetch_add(1, std::memory_order_release);
    if (registered)
        *registered = live;
    return true;
}

bool VansAssetDatabase::PrepareRefresh(const std::filesystem::path& sourcePath,
    const VansAssetOperationPolicy& policy, VansAssetRecord& record, std::string& error) const
{
    if (!ReadRecord(sourcePath, policy, record, error, nullptr, nullptr))
        return false;
    std::shared_lock lock(m_Mutex);
    if (!ValidateRegistration(record, PathKey(record.sourcePath), error))
        return false;
    const auto live = m_ByGuid.find(record.guid);
    record.generation = live == m_ByGuid.end() ? 0 : live->second.generation;
    return true;
}

bool VansAssetDatabase::ReadRecord(const std::filesystem::path& sourcePath,
    const VansAssetOperationPolicy& policy, VansAssetRecord& record, std::string& error,
    bool* artifactCooked, ScanFingerprints* fingerprints) const
{
    if (artifactCooked)
        *artifactCooked = false;
    const std::filesystem::path normalized = Normalize(sourcePath);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(normalized, ec))
    {
        error = "Asset source does not exist: " + normalized.string();
        return false;
    }
    const VansAssetType type = Classify(normalized);
    if (type == VansAssetType::Unknown)
    {
        error = "Unsupported asset type: " + normalized.string();
        return false;
    }

    const std::filesystem::path metaPath = VansAssetMeta::MetaPathFor(normalized);
    VansAssetMeta meta;
    VansFileReadSnapshot metaSnapshot;
    if (!std::filesystem::exists(metaPath, ec))
    {
        if (policy.meta != VansAssetMetaPolicy::CreateMissing)
        {
            error = "Asset has no meta: " + normalized.string();
            return false;
        }
        meta.guid = VansAssetGuid::New();
        meta.importer = ImporterFor(type);
        if (!VansAssetMetaStorage::SaveAtomic(metaPath, meta, error))
            return false;
    }
    if (!VansAssetMetaStorage::Load(metaPath, meta, error, &metaSnapshot))
        return false;
    if (meta.importer != ImporterFor(type))
    {
        error = "Asset importer does not match source extension: " + normalized.string();
        return false;
    }
	VansTextureAssetImportSettings textureImport;
	if (type == VansAssetType::Texture &&
		!ReadTextureImportSettings(meta, textureImport, error))
		return false;

    const auto fingerprint = [&](const std::filesystem::path& path, VansFileFingerprint& out)
    {
        return fingerprints ? fingerprints->Resolve(m_AssetsRoot, path, out, error) :
            ComputeFileFingerprint(path, out, &error);
    };
    VansFileFingerprint sourceFingerprint;
    if (!fingerprint(normalized, sourceFingerprint))
        return false;
    const auto textureInputKey = type == VansAssetType::Texture
        ? VansTextureCooker::InputKey(normalized, meta, sourceFingerprint.contentHash)
        : 0;

    std::filesystem::path cookedArtifactPath;
    std::string textureCookError;
    if (type == VansAssetType::Texture && policy.artifact == VansAssetArtifactPolicy::CookIfNeeded)
    {
        const VansTextureCookResult textureCook = VansTextureCooker::CookIfNeeded(
            normalized, meta, m_ArtifactRoot, sourceFingerprint);
        cookedArtifactPath = textureCook.artifactPath;
        textureCookError = textureCook.error;
        if (textureCook.status == VansTextureCookStatus::Cooked)
        {
            if (artifactCooked)
                *artifactCooked = true;
            VANS_LOG("[TextureCooker] Cooked " << normalized.string()
                << " -> " << textureCook.artifactPath.string());
        }
        else if (textureCook.status == VansTextureCookStatus::Failed)
        {
            VANS_LOG_WARN("[TextureCooker] " << textureCook.error
                << "; runtime source fallback remains enabled");
        }
    }
	else if (type == VansAssetType::Texture && !m_ArtifactRoot.empty())
	{
		const VansDerivedArtifactLocation artifact =
			VansDerivedArtifactLayout::ImportedRuntimeCache(m_ArtifactRoot, type, meta.guid);
		if (artifact && VansTextureCooker::IsArtifactCurrent(artifact.path, textureInputKey))
			cookedArtifactPath = artifact.path;
	}
	else if (type == VansAssetType::Model && !m_ArtifactRoot.empty())
	{
		const VansDerivedArtifactLocation artifact =
			VansDerivedArtifactLayout::ImportedRuntimeCache(m_ArtifactRoot, type, meta.guid);
		if (artifact && std::filesystem::is_regular_file(artifact.path, ec))
			cookedArtifactPath = artifact.path;
	}

    record = {};
    record.guid = meta.guid;
    record.type = type;
    record.sourcePath = normalized;
    record.metaPath = metaPath;
	record.authoringPath = type == VansAssetType::Material || type == VansAssetType::Shader || type == VansAssetType::RenderPass ||
		type == VansAssetType::Timeline || type == VansAssetType::ActionDefinition ||
		type == VansAssetType::AIBehavior || type == VansAssetType::Prefab ||
		type == VansAssetType::ActionSet || type == VansAssetType::GameplayEffect ||
		type == VansAssetType::GameplayCue || type == VansAssetType::AttributeSet ||
		type == VansAssetType::TargetingPolicy || type == VansAssetType::GameplayTagTree ||
		type == VansAssetType::PayloadSchema || type == VansAssetType::ActionGraph ||
		type == VansAssetType::CameraRigProfile || type == VansAssetType::CameraShakeProfile ||
		type == VansAssetType::DamageProfile || type == VansAssetType::GAFEditorLayout
		? normalized
		: std::filesystem::path{};
    record.artifactPath = cookedArtifactPath;
    record.artifactFormat = record.artifactPath.empty()
        ? VansAssetArtifactFormat::None
        : VansAssetArtifactFormat::Imported;
    record.sourceHash = sourceFingerprint.contentHash;
    record.sourceFingerprint = sourceFingerprint;
    record.metaHash = metaSnapshot.fingerprint.contentHash;
    record.textureInputKey = textureInputKey;
    record.hasSkeletalMesh = type == VansAssetType::Model && std::any_of(
        meta.subAssets.begin(), meta.subAssets.end(), [](const auto& subAsset) {
            return subAsset.first.rfind("bone:", 0) == 0;
        });
	record.memoryOnly = false;
	record.textureImport = textureImport;
    record.state = record.artifactPath.empty()
        ? VansAssetState::Discovered
        : VansAssetState::CpuReady;
    record.error = std::move(textureCookError);
    auto decodedMeta = std::make_shared<VansAssetMetaReadSnapshot>();
    decodedMeta->meta = std::move(meta);
    decodedMeta->fingerprint = metaSnapshot.fingerprint;
    record.metaSnapshot = std::move(decodedMeta);
    return true;
}

bool VansAssetDatabase::ReadMetadata(const VansAssetRecord& record,
    std::shared_ptr<const VansAssetMetaReadSnapshot>& snapshot, std::string& error)
{
    snapshot.reset();
    error.clear();
    if (record.metaSnapshot)
    {
        const auto& indexed = *record.metaSnapshot;
        VansFileFingerprint current;
        // 复验文件身份与 change time；稳定身份命中时不再读取或解码 Meta 内容。
        if (indexed.meta.guid != record.guid || indexed.fingerprint.contentHash != record.metaHash ||
            !ComputeFileFingerprint(record.metaPath, current, &error, &indexed.fingerprint) ||
            current.contentHash != record.metaHash)
        {
            if (error.empty())
                error = "Asset metadata changed after indexing: " + record.metaPath.u8string();
            return false;
        }
        snapshot = record.metaSnapshot;
        return true;
    }

    auto decoded = std::make_shared<VansAssetMetaReadSnapshot>();
    VansFileReadSnapshot fileSnapshot;
    if (!VansAssetMetaStorage::Load(record.metaPath, decoded->meta, error, &fileSnapshot))
        return false;
    decoded->fingerprint = fileSnapshot.fingerprint;
    snapshot = std::move(decoded);
    return true;
}

bool VansAssetDatabase::ValidateRegistration(const VansAssetRecord& record,
    const std::wstring& key, std::string& error) const
{
    if (const auto existing = m_ByGuid.find(record.guid); existing != m_ByGuid.end() &&
        existing->second.state != VansAssetState::Missing && PathKey(existing->second.sourcePath) != key)
    {
        error = "Duplicate asset guid in " + record.sourcePath.string() + " and " + existing->second.sourcePath.string();
        return false;
    }
    if (const auto existing = m_ByPath.find(key); existing != m_ByPath.end() && existing->second != record.guid)
    {
        error = "Case-insensitive asset path collision: " + record.sourcePath.string();
        return false;
    }
    return true;
}

bool VansAssetDatabase::PublishRefreshes(std::vector<VansAssetRecord> records,
    VansAssetObjectRepository& repository, VansAssetObjectRepository& candidates,
    const std::vector<std::pair<VansAssetGuid, std::uint64_t>>& objectGenerations, std::string& error)
{
    // Candidates are local to this save. The live index and objects move together under both locks.
    decltype(m_ByPath) stagedPaths;
    decltype(m_ByGuid) stagedRecords;
    stagedPaths.reserve(records.size());
    stagedRecords.reserve(records.size());
    for (auto& record : records)
    {
        if (!stagedPaths.emplace(PathKey(record.sourcePath), record.guid).second ||
            !stagedRecords.emplace(record.guid, std::move(record)).second)
        {
            error = "Asset refresh contains a duplicate path or GUID";
            return false;
        }
    }

    std::scoped_lock lock(m_Mutex, repository.m_Mutex);
    std::size_t newPaths = 0, newRecords = 0, newObjects = 0;
    for (const auto& [key, guid] : stagedPaths)
    {
        const auto& record = stagedRecords.at(guid);
        if (!ValidateRegistration(record, key, error))
            return false;
        const auto current = m_ByGuid.find(guid);
        if ((current == m_ByGuid.end() ? 0 : current->second.generation) != record.generation)
        {
            error = "Asset index changed during refresh: " + record.sourcePath.string();
            return false;
        }
        newPaths += m_ByPath.count(key) == 0;
        newRecords += current == m_ByGuid.end();
    }
    for (const auto& [guid, generation] : objectGenerations)
    {
        const auto current = repository.m_Entries.find(guid);
        if ((current == repository.m_Entries.end() ? 0 : current->second.generation) != generation)
        {
            error = "Asset object changed during refresh: " + guid.ToString();
            return false;
        }
        newObjects += current == repository.m_Entries.end() && candidates.m_Entries.count(guid) != 0;
    }

    if (newPaths) m_ByPath.reserve(m_ByPath.size() + newPaths);
    if (newRecords) m_ByGuid.reserve(m_ByGuid.size() + newRecords);
    if (newObjects) repository.m_Entries.reserve(repository.m_Entries.size() + newObjects);
    m_ByPath.merge(stagedPaths);
    for (auto& [guid, record] : stagedRecords)
    {
        ++record.generation;
        const auto current = m_ByGuid.find(guid);
        if (current != m_ByGuid.end())
            current->second = std::move(record);
    }
    m_ByGuid.merge(stagedRecords);
    for (auto& [guid, entry] : candidates.m_Entries)
    {
        const auto current = repository.m_Entries.find(guid);
        if (current != repository.m_Entries.end())
            current->second = std::move(entry);
    }
    repository.m_Entries.merge(candidates.m_Entries);
    if (newPaths)
        m_CatalogRevision.fetch_add(1, std::memory_order_release);
    return true;
}

bool VansAssetDatabase::ReadTextureImportSettings(const VansAssetMeta& meta,
    VansTextureAssetImportSettings& settings, std::string& error)
{
    error.clear();
    VansTextureAssetImportSettings parsed;
    if (!ReadTextureMaxResidentDimension(meta, parsed.maxResidentDimension, error)) return false;
    std::string colorSpace = meta.ReadStringSetting("colorSpace");
    std::transform(colorSpace.begin(), colorSpace.end(), colorSpace.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (!colorSpace.empty() && colorSpace != "linear" && colorSpace != "srgb")
    {
        error = "Texture colorSpace must be linear or sRGB";
        return false;
    }
    parsed.available = true;
    parsed.linear = colorSpace.empty() ? !meta.ReadBoolSetting("sRGB", true) : colorSpace == "linear";
    parsed.compressed = meta.ReadBoolSetting("useCompress", true);
    parsed.mipmapped = meta.ReadBoolSetting("needMip", true);
    parsed.channelCount = meta.ReadIntSetting("importChannel", 4);
    parsed.precision = meta.ReadStringSetting("precision", "low8");
    settings = std::move(parsed);
    return true;
}

bool VansAssetDatabase::RegisterMemoryAsset(VansAssetRecord record, std::string& error)
{
	error.clear();
	if (!record.guid.IsValid() || record.type == VansAssetType::Unknown || record.sourcePath.empty())
	{
		error = "Memory asset record has no valid identity";
		return false;
	}
	record.sourcePath = Normalize(record.sourcePath);
	record.metaPath = VansAssetMeta::MetaPathFor(record.sourcePath);
	const std::filesystem::path relative = record.sourcePath.lexically_relative(m_AssetsRoot);
	bool insideAssets = record.sourcePath == m_AssetsRoot ||
		(!relative.empty() && !relative.is_absolute());
	for (const std::filesystem::path& part : relative)
		if (part == "..") insideAssets = false;
	if (!insideAssets || Classify(record.sourcePath) != record.type)
	{
		error = "Memory asset path/type is outside the active Assets root";
		return false;
	}

	std::unique_lock lock(m_Mutex);
	const std::wstring key = PathKey(record.sourcePath);
	if (const auto found = m_ByGuid.find(record.guid); found != m_ByGuid.end() &&
		found->second.state != VansAssetState::Missing &&
		PathKey(found->second.sourcePath) != key)
	{
		error = "Memory asset GUID collides with another asset";
		return false;
	}
	if (const auto found = m_ByPath.find(key); found != m_ByPath.end() && found->second != record.guid)
	{
		error = "Memory asset path collides with another asset";
		return false;
	}
	record.state = VansAssetState::CpuReady;
	record.memoryOnly = true;
	if (record.generation == 0) record.generation = 1;
	m_ByGuid[record.guid] = record;
	if (m_ByPath.insert_or_assign(key, record.guid).second)
		m_CatalogRevision.fetch_add(1, std::memory_order_release);
	return true;
}

VansTextureArtifactEnsureResult VansAssetDatabase::EnsureTextureArtifact(VansAssetGuid guid)
{
    VansTextureArtifactEnsureResult result;
    const std::optional<VansAssetRecord> indexedRecord = Find(guid);
    if (!indexedRecord || indexedRecord->state == VansAssetState::Missing)
    {
        result.error = "Texture asset is not present in the authoring index: " + guid.ToString();
        return result;
    }
    if (indexedRecord->type != VansAssetType::Texture)
    {
        result.error = "Asset is not a texture: " + guid.ToString();
        return result;
    }

    std::shared_ptr<const VansAssetMetaReadSnapshot> metaSnapshot;
    VansFileFingerprint source;
    VansTextureCookResult cook;
    cook.status = VansTextureCookStatus::Failed;
    const auto* verifiedSource = indexedRecord->sourceFingerprint ? &*indexedRecord->sourceFingerprint : nullptr;
    if (ReadMetadata(*indexedRecord, metaSnapshot, cook.error) &&
        ComputeFileFingerprint(indexedRecord->sourcePath, source, &cook.error, verifiedSource))
    {
        if (metaSnapshot->meta.guid != guid || metaSnapshot->fingerprint.contentHash != indexedRecord->metaHash ||
            source.contentHash != indexedRecord->sourceHash)
            cook.error = "Texture source or metadata changed after indexing: " + indexedRecord->sourcePath.u8string();
        else
            cook = VansTextureCooker::CookIfNeeded(indexedRecord->sourcePath, metaSnapshot->meta, m_ArtifactRoot, source);
    }
    result.artifactPath = cook.artifactPath;
    result.error = cook.error;
    switch (cook.status)
    {
    case VansTextureCookStatus::NotEligible:
        result.status = VansTextureArtifactEnsureStatus::NotEligible;
        break;
    case VansTextureCookStatus::UpToDate:
        result.status = VansTextureArtifactEnsureStatus::UpToDate;
        break;
    case VansTextureCookStatus::Cooked:
        result.status = VansTextureArtifactEnsureStatus::Cooked;
        break;
    case VansTextureCookStatus::Failed:
    default:
        result.status = VansTextureArtifactEnsureStatus::Failed;
        break;
    }

    std::unique_lock lock(m_Mutex);
    const auto found = m_ByGuid.find(guid);
    if (found == m_ByGuid.end() || found->second.generation != indexedRecord->generation ||
        found->second.state == VansAssetState::Missing ||
        PathKey(found->second.sourcePath) != PathKey(indexedRecord->sourcePath))
    {
        result.status = VansTextureArtifactEnsureStatus::Failed;
        result.artifactPath.clear();
        result.error = "Texture asset changed while its cache was being prepared: " + guid.ToString();
        return result;
    }

    VansAssetRecord& record = found->second;
    const std::filesystem::path previousArtifactPath = record.artifactPath;
    const VansAssetState previousState = record.state;
    const std::string previousError = record.error;
    if (result.HasArtifact())
    {
        record.artifactPath = result.artifactPath;
        record.artifactFormat = VansAssetArtifactFormat::Imported;
        record.state = VansAssetState::CpuReady;
        record.error.clear();
    }
    else
    {
        // A stale cache must not remain readable after the source becomes
        // ineligible or a recook fails. Keep the file for diagnostics, but
        // remove it from the active authoring index so source fallback is used.
        record.artifactPath.clear();
        record.artifactFormat = VansAssetArtifactFormat::None;
        record.state = VansAssetState::Discovered;
        record.error = result.error;
    }
    if (record.artifactPath != previousArtifactPath || record.state != previousState ||
        record.error != previousError || result.status == VansTextureArtifactEnsureStatus::Cooked)
    {
        ++record.generation;
    }
    return result;
}

bool VansAssetDatabase::UpdateMeshArtifact(
    VansAssetGuid guid,
    const std::filesystem::path& artifactPath,
    std::string error)
{
    std::error_code ec;
    const bool artifactAvailable = !artifactPath.empty() &&
        std::filesystem::is_regular_file(artifactPath, ec);
    if (!artifactPath.empty() && !artifactAvailable)
        return false;

    std::unique_lock lock(m_Mutex);
    const auto found = m_ByGuid.find(guid);
    if (found == m_ByGuid.end() || found->second.type != VansAssetType::Model ||
        found->second.state == VansAssetState::Missing)
        return false;

    VansAssetRecord& record = found->second;
    const std::filesystem::path normalizedArtifact = artifactAvailable
        ? std::filesystem::absolute(artifactPath).lexically_normal()
        : std::filesystem::path{};
    const VansAssetState nextState = artifactAvailable
        ? VansAssetState::CpuReady
        : VansAssetState::Discovered;
    const VansAssetArtifactFormat nextFormat = artifactAvailable
        ? VansAssetArtifactFormat::Imported
        : VansAssetArtifactFormat::None;
    if (record.artifactPath != normalizedArtifact || record.state != nextState ||
        record.artifactFormat != nextFormat || record.error != error)
    {
        record.artifactPath = normalizedArtifact;
        record.artifactFormat = nextFormat;
        record.state = nextState;
        record.error = std::move(error);
        ++record.generation;
    }
    return true;
}

bool VansAssetDatabase::RemovePath(const std::filesystem::path& sourcePath)
{
    std::unique_lock lock(m_Mutex);
    const auto path = m_ByPath.find(PathKey(Normalize(sourcePath)));
    if (path == m_ByPath.end())
        return false;
    if (auto record = m_ByGuid.find(path->second); record != m_ByGuid.end())
    {
        record->second.state = VansAssetState::Missing;
        ++record->second.generation;
    }
    m_ByPath.erase(path);
    m_CatalogRevision.fetch_add(1, std::memory_order_release);
    return true;
}

std::optional<VansAssetRecord> VansAssetDatabase::Find(VansAssetGuid guid) const
{
    std::shared_lock lock(m_Mutex);
    const auto result = m_ByGuid.find(guid);
    return result == m_ByGuid.end() ? std::nullopt : std::optional<VansAssetRecord>(result->second);
}

std::optional<VansAssetRecord> VansAssetDatabase::Find(const std::filesystem::path& sourcePath) const
{
    std::shared_lock lock(m_Mutex);
    const auto path = m_ByPath.find(PathKey(Normalize(sourcePath)));
    if (path == m_ByPath.end())
        return std::nullopt;
    const auto record = m_ByGuid.find(path->second);
    return record == m_ByGuid.end() ? std::nullopt : std::optional<VansAssetRecord>(record->second);
}

std::vector<VansAssetRecord> VansAssetDatabase::All() const
{
    std::shared_lock lock(m_Mutex);
    std::vector<VansAssetRecord> result;
    result.reserve(m_ByGuid.size());
    for (const auto& [guid, record] : m_ByGuid)
        result.push_back(record);
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) { return left.sourcePath < right.sourcePath; });
    return result;
}

VansAssetType VansAssetDatabase::Classify(const std::filesystem::path& sourcePath)
{
	const std::wstring fileName = LowerFileName(sourcePath);
	for (const VansAssetTypeDescriptor& descriptor : AssetTypes)
		if (!descriptor.canonicalExtension.empty() &&
			EndsWith(fileName, descriptor.canonicalExtension))
			return descriptor.type;
	for (const VansAssetExtensionAlias& alias : AssetExtensionAliases)
		if (EndsWith(fileName, alias.extension)) return alias.type;
	if (EndsWith(fileName, ".json") &&
		HasPathComponent(sourcePath.parent_path(), L"vegetation"))
		return VansAssetType::VegetationConfig;
	return VansAssetType::Unknown;
}

const VansAssetTypeDescriptor* VansAssetDatabase::Describe(VansAssetType type) noexcept
{
	for (const VansAssetTypeDescriptor& descriptor : AssetTypes)
		if (descriptor.type == type) return &descriptor;
	return nullptr;
}

std::string VansAssetDatabase::ImporterFor(VansAssetType type)
{
	const VansAssetTypeDescriptor* descriptor = Describe(type);
	return descriptor ? std::string(descriptor->importer) : std::string{};
}

std::string_view VansAssetDatabase::SerializedTypeName(VansAssetType type) noexcept
{
	const VansAssetTypeDescriptor* descriptor = Describe(type);
	return descriptor ? descriptor->serializedName : std::string_view("unknown");
}

VansAssetType VansAssetDatabase::ParseSerializedType(std::string_view value) noexcept
{
	for (const VansAssetTypeDescriptor& descriptor : AssetTypes)
		if (descriptor.serializedName == value) return descriptor.type;
	return VansAssetType::Unknown;
}

std::filesystem::path VansAssetDatabase::Normalize(const std::filesystem::path& path) const
{
    return std::filesystem::absolute(path).lexically_normal();
}

std::wstring VansAssetDatabase::PathKey(const std::filesystem::path& path)
{
    std::wstring key = path.generic_wstring();
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t value) { return std::towlower(value); });
    return key;
}
}
