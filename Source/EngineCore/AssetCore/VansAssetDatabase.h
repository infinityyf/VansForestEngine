#pragma once

#include "VansAssetMeta.h"
#include "../Util/VansFileFingerprint.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Vans
{
enum class VansAssetType
{
    Unknown,
    Model,
    Texture,
	IESProfile,
    Material,
    Shader,
	Audio,
	Video,
    Scene,
    Particle,
    AnimationClip,
    AnimatorController,
	AnimationRig,
	RetargetProfile,
	BoneMask,
	Timeline,
	NavigationMesh,
	AIBehavior,
	ActionDefinition,
	ActionSet,
	GameplayEffect,
	GameplayCue,
	AttributeSet,
	TargetingPolicy,
	GameplayTagTree,
	PayloadSchema,
	ActionGraph,
	CameraRigProfile,
	CameraShakeProfile,
	GAFEditorLayout,
    SkinProfile,
    PostProcessProfile,
    RagdollProfile,
    AudioReverbPreset,
    AudioBusSnapshot,
    AudioDuckingRules,
	UIScreen,
	UIComponent,
	UIThemeTokens,
	UILocalization,
	UIXaml,
	VegetationConfig,
	Terrain,
	PlantType,
	PcgMask,
	PcgSpline,
	DamageProfile,
        Prefab,
        RenderPass
};

struct VansAssetTypeDescriptor
{
	VansAssetType type = VansAssetType::Unknown;
	std::string_view serializedName;
	std::string_view canonicalExtension;
	std::string_view importer;
};

enum class VansAssetState
{
    Discovered,
    Importing,
    CpuReady,
    GpuReady,
    Failed,
    Missing
};

enum class VansAssetArtifactFormat
{
    None,
    Imported,
    Source,
	Cooked
};

struct VansTextureAssetImportSettings
{
	bool available = false;
	bool linear = false;
	bool compressed = true;
	bool mipmapped = false;
	int channelCount = 0;
	std::string precision = "low8";
	std::uint32_t maxResidentDimension = 0;
};

struct VansAssetMetaReadSnapshot
{
    VansAssetMeta meta;
    VansFileFingerprint fingerprint;
};

struct VansAssetRecord
{
    VansAssetGuid guid;
    VansAssetType type = VansAssetType::Unknown;
    VansAssetState state = VansAssetState::Discovered;
    std::filesystem::path sourcePath;
    std::filesystem::path metaPath;
	std::filesystem::path authoringPath;
    std::filesystem::path artifactPath;
    VansAssetArtifactFormat artifactFormat = VansAssetArtifactFormat::None;
    std::uint64_t sourceHash = 0;
    std::uint64_t metaHash = 0;
    std::uint64_t generation = 0;
    bool hasSkeletalMesh = false;
	bool memoryOnly = false;
	VansTextureAssetImportSettings textureImport;
    std::string error;
    std::optional<VansFileFingerprint> sourceFingerprint;
    std::uint64_t textureInputKey = 0;
    std::shared_ptr<const VansAssetMetaReadSnapshot> metaSnapshot;
};

struct VansAssetScanResult
{
    std::size_t registered = 0;
    std::size_t generatedMeta = 0;
    std::size_t cookedArtifacts = 0;
    std::vector<std::string> errors;

    explicit operator bool() const { return errors.empty(); }
};

enum class VansTextureArtifactEnsureStatus
{
    NotEligible,
    UpToDate,
    Cooked,
    Failed
};

struct VansTextureArtifactEnsureResult
{
    VansTextureArtifactEnsureStatus status = VansTextureArtifactEnsureStatus::Failed;
    std::filesystem::path artifactPath;
    std::string error;

    bool HasArtifact() const
    {
        return (status == VansTextureArtifactEnsureStatus::UpToDate ||
            status == VansTextureArtifactEnsureStatus::Cooked) &&
            !artifactPath.empty();
    }
};

enum class VansAssetMetaPolicy
{
    RequireExisting,
    CreateMissing
};

enum class VansAssetArtifactPolicy
{
    ResolveExisting,
    CookIfNeeded
};

struct VansAssetOperationPolicy
{
    VansAssetMetaPolicy meta = VansAssetMetaPolicy::RequireExisting;
    VansAssetArtifactPolicy artifact = VansAssetArtifactPolicy::ResolveExisting;

    static VansAssetOperationPolicy ReadOnly();
    static VansAssetOperationPolicy Authoring();
    static VansAssetOperationPolicy Cooking();
};

class VansAssetObjectRepository;

class VansAssetDatabase
{
public:
    explicit VansAssetDatabase(
        std::filesystem::path assetsRoot,
        std::filesystem::path artifactRoot = {});

    VansAssetScanResult Scan(const VansAssetOperationPolicy& policy, bool useFingerprintCache = false);
    bool RegisterOrRefresh(
        const std::filesystem::path& sourcePath,
        const VansAssetOperationPolicy& policy,
        std::string& error,
        bool* artifactCooked = nullptr);
    bool PrepareRefresh(const std::filesystem::path& sourcePath, const VansAssetOperationPolicy& policy,
        VansAssetRecord& record, std::string& error) const;
    bool PublishRefreshes(std::vector<VansAssetRecord> records, VansAssetObjectRepository& repository,
        VansAssetObjectRepository& candidates,
        const std::vector<std::pair<VansAssetGuid, std::uint64_t>>& objectGenerations, std::string& error);
    bool RegisterNew(const std::filesystem::path& sourcePath, VansAssetGuid expectedGuid,
        VansAssetRecord& registered, std::string& error);
    bool UndoNewRegistration(const VansAssetRecord& registered);
	bool RegisterMemoryAsset(VansAssetRecord record, std::string& error);
    VansTextureArtifactEnsureResult EnsureTextureArtifact(VansAssetGuid guid);
    bool UpdateMeshArtifact(
        VansAssetGuid guid,
        const std::filesystem::path& artifactPath,
        std::string error = {});
    bool RemovePath(const std::filesystem::path& sourcePath);
    std::optional<VansAssetRecord> Find(VansAssetGuid guid) const;
    std::optional<VansAssetRecord> Find(const std::filesystem::path& sourcePath) const;
    std::vector<VansAssetRecord> All() const;
    std::uint64_t CatalogRevision() const { return m_CatalogRevision.load(std::memory_order_acquire); }
    const std::filesystem::path& AssetsRoot() const { return m_AssetsRoot; }
    const std::filesystem::path& ArtifactRoot() const { return m_ArtifactRoot; }
	static bool ReadTextureImportSettings(const VansAssetMeta& meta,
		VansTextureAssetImportSettings& settings, std::string& error);
    static bool ReadMetadata(const VansAssetRecord& record,
        std::shared_ptr<const VansAssetMetaReadSnapshot>& snapshot, std::string& error);

    static VansAssetType Classify(const std::filesystem::path& sourcePath);
    static const VansAssetTypeDescriptor* Describe(VansAssetType type) noexcept;
    static std::string ImporterFor(VansAssetType type);
    static std::string_view SerializedTypeName(VansAssetType type) noexcept;
    static VansAssetType ParseSerializedType(std::string_view value) noexcept;

private:
    struct ScanFingerprints;
    bool RegisterOrRefresh(const std::filesystem::path& sourcePath,
        const VansAssetOperationPolicy& policy, std::string& error, bool* artifactCooked,
        ScanFingerprints* fingerprints, const VansAssetGuid* expectedNewGuid = nullptr,
        VansAssetRecord* registered = nullptr);
    bool ReadRecord(const std::filesystem::path& sourcePath, const VansAssetOperationPolicy& policy,
        VansAssetRecord& record, std::string& error, bool* artifactCooked, ScanFingerprints* fingerprints) const;
    bool ValidateRegistration(const VansAssetRecord& record, const std::wstring& key,
        std::string& error) const;
    std::filesystem::path Normalize(const std::filesystem::path& path) const;
    static std::wstring PathKey(const std::filesystem::path& path);

    std::filesystem::path m_AssetsRoot;
    std::filesystem::path m_ArtifactRoot;
    mutable std::shared_mutex m_Mutex;
    std::atomic<std::uint64_t> m_CatalogRevision{0};
    std::unordered_map<VansAssetGuid, VansAssetRecord> m_ByGuid;
    std::unordered_map<std::wstring, VansAssetGuid> m_ByPath;
};
}
