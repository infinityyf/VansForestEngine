#include "VansSceneDocument.h"

#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AssetCore/Storage/VansStagedFileTransaction.h"
#include "Storage/VansSceneFileStorage.h"
#include "VansSceneDocumentLoader.h"
#include "VansSceneSchema.h"

#include <nlohmann/json.hpp>

#include <utility>
#include <stdexcept>
#include <unordered_set>
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"

namespace Vans
{
SceneDocumentSnapshot::SceneDocumentSnapshot() = default;

SceneDocumentSnapshot::SceneDocumentSnapshot(
    std::shared_ptr<const VansSerializedValue> root,
    std::filesystem::path sourcePath,
    SceneFileFingerprint sourceFingerprint,
    SceneStateId stateId)
    : sourcePath(std::move(sourcePath))
    , sourceFingerprint(sourceFingerprint)
    , stateId(stateId)
    , m_Root(std::move(root))
{
}

SceneDocumentSnapshot::~SceneDocumentSnapshot() = default;

VansSerializedValue SceneDocumentSnapshot::SerializedRootSnapshot() const
{
    return Root();
}

VansSerializedValue SceneDocumentSnapshot::AuthoringRootSnapshot() const
{
    return authoringRoot ? *authoringRoot : Root();
}

const VansSerializedValue& SceneDocumentSnapshot::Root() const
{
    static const VansSerializedValue emptyRoot = VansSerializedValue::Object({});
    if (!m_Root)
        return emptyRoot;
    return *m_Root;
}

bool SceneFileFingerprint::operator==(const SceneFileFingerprint& other) const
{
    if (!valid || !other.valid)
        return valid == other.valid;
    return size == other.size && contentHash == other.contentHash && writeTime == other.writeTime;
}

VansSceneDocument::VansSceneDocument()
    : m_Root(std::make_shared<const VansSerializedValue>(VansSerializedValue::Object({})))
{
}

VansSceneDocument::~VansSceneDocument() = default;

VansSerializedValue VansSceneDocument::SerializedRootSnapshot() const
{
    return m_ResolvedRoot ? *m_ResolvedRoot : *m_Root;
}

std::unique_ptr<VansSceneDocument> VansSceneDocument::CreateInMemory(VansSerializedValue root, VansPrefabLookup lookup, std::string& error)
{
    auto document = std::make_unique<VansSceneDocument>();
    document->m_Root = std::make_shared<const VansSerializedValue>(std::move(root));
    if (!document->SetPrefabLookup(std::move(lookup), error)) return {};
    if (!document->IsHealthy()) { error = document->m_Diagnostics.front().message; return {}; }
    return document;
}

bool VansSceneDocument::SetPrefabLookup(VansPrefabLookup lookup, std::string& error)
{
    auto previous = m_PrefabLookup;
    m_PrefabLookup = std::move(lookup);
    if (RefreshPrefabView(error)) return true;
    m_PrefabLookup = std::move(previous);
    return false;
}

bool VansSceneDocument::RefreshPrefabView(std::string& error)
{
    return RebuildResolvedViewFromAuthoring(*m_Root, error);
}

bool VansSceneDocument::IsHealthy() const
{
    for (const SceneDiagnostic& diagnostic : m_Diagnostics)
    {
        if (diagnostic.severity == SceneDiagnosticSeverity::Error)
            return false;
    }
    return m_Root && m_Root->kind == VansSerializedValue::Kind::Object;
}

SceneDocumentSnapshot VansSceneDocument::CreateSnapshot() const
{
    SceneDocumentSnapshot snapshot{
        m_ResolvedRoot ? m_ResolvedRoot : m_Root,
        m_SourcePath,
        m_LoadedFingerprint,
        m_CurrentStateId
    };
    snapshot.authoringRoot = m_Root;
    return snapshot;
}

bool VansSceneDocument::StageSave(SceneDocumentSaveStage& stage, std::string& error) const
{
    stage = {};
    error.clear();
    if (!IsDirty())
        return true;
    const SceneJson root = EncodeSerializedValueJson<SceneJson>(*m_Root);
    if (!IsHealthy() || !root.is_object())
    {
        error = "Cannot save an invalid scene document";
        return false;
    }
    if (m_SourcePath.empty())
    {
        error = "Scene save target is empty";
        return false;
    }
    const std::filesystem::path target =
        std::filesystem::absolute(m_SourcePath).lexically_normal();
    const SceneFileFingerprint current = VansSceneDocumentLoader::Fingerprint(target, &error);
    if (!current.valid)
        return false;
    if (current != m_LoadedFingerprint)
    {
        error = "Scene file was modified outside the editor";
        return false;
    }
    VansStagedFile file;
    if (!VansSceneFileStorage::StageSceneDocument(target, root, file, error))
        return false;
    stage.targetPath = std::move(file.targetPath);
    stage.temporaryPath = std::move(file.temporaryPath);
    stage.stateId = m_CurrentStateId;
    return true;
}

bool VansSceneDocument::AdoptStagedSave(
    const SceneDocumentSaveStage& stage,
    std::string& error)
{
    if (!ObservePublishedSave(stage, error)) return false;
    AdoptObservedSave(stage);
    return true;
}

bool VansSceneDocument::ObservePublishedSave(const SceneDocumentSaveStage& stage, std::string& error)
{
    error.clear();
    if (stage.targetPath.empty())
        return true;
    const std::filesystem::path target =
        std::filesystem::absolute(stage.targetPath).lexically_normal();
    if (target != std::filesystem::absolute(m_SourcePath).lexically_normal())
    {
        error = "Scene document save stage target mismatch: " + target.string();
        return false;
    }
    const SceneFileFingerprint fingerprint = VansSceneDocumentLoader::Fingerprint(target, &error);
    if (!fingerprint.valid)
        return false;
    m_ObservedFingerprint = fingerprint;
    return true;
}

void VansSceneDocument::AdoptObservedSave(const SceneDocumentSaveStage& stage)
{
    if (!stage.targetPath.empty())
        MarkSaved(stage.targetPath, m_ObservedFingerprint, stage.stateId != 0 ? stage.stateId : m_CurrentStateId);
}

std::unique_ptr<VansSceneDocument> VansSceneDocument::ForkForEdit() const
{
    auto candidate = std::make_unique<VansSceneDocument>();
    candidate->m_Root = m_Root;
    candidate->m_ResolvedRoot = m_ResolvedRoot;
    candidate->m_PrefabIndex = m_PrefabIndex;
    candidate->m_PrefabLookup = m_PrefabLookup;
    candidate->m_SourcePath = m_SourcePath;
    candidate->m_LoadedFingerprint = m_LoadedFingerprint;
    candidate->m_Diagnostics = m_Diagnostics;
    candidate->m_CurrentStateId = m_CurrentStateId;
    candidate->m_SavedStateId = m_SavedStateId;
    candidate->m_NextStateId = m_NextStateId;
    return candidate;
}

void VansSceneDocument::AdoptEditedState(VansSceneDocument& candidate) noexcept
{
    m_Root = std::move(candidate.m_Root);
    m_ResolvedRoot = std::move(candidate.m_ResolvedRoot);
    m_PrefabIndex = std::move(candidate.m_PrefabIndex);
    m_Diagnostics = std::move(candidate.m_Diagnostics);
    m_CurrentStateId = candidate.m_CurrentStateId;
    m_NextStateId = candidate.m_NextStateId;
}

void VansSceneDocument::RestoreAuthoringRoot(VansSerializedValue root, SceneStateId state)
{
    std::string error;
    if (!RebuildResolvedViewFromAuthoring(std::move(root), error))
        throw std::runtime_error(error);
    m_CurrentStateId = state;
    if (state >= m_NextStateId) m_NextStateId = state + 1;
}

bool VansSceneDocument::RebuildResolvedViewFromAuthoring(
    VansSerializedValue authoringRoot,
    std::string& error,
    std::shared_ptr<const VansSerializedValue> propertyView)
{
    error.clear();
    auto nextRoot = std::make_shared<const VansSerializedValue>(std::move(authoringRoot));
    std::shared_ptr<const VansSerializedValue> nextResolvedRoot = std::move(propertyView);
    auto nextIndex = m_PrefabIndex;
    const VansSerializedValue* instances = FindObjectField(*nextRoot, "prefabInstances");
    if (!nextResolvedRoot && instances &&
        !(instances->kind == VansSerializedValue::Kind::Array && instances->arrayItems.empty()))
    {
        if (!m_PrefabLookup)
        {
            error = "Prefab asset lookup is unavailable";
            return false;
        }
        VansSerializedValue resolved;
        auto index = std::make_shared<VansPrefabSceneIndex>();
        if (!VansPrefabResolver::ResolveScene(*nextRoot, m_PrefabLookup, resolved, error, index.get()))
            return false;
        nextResolvedRoot = std::make_shared<const VansSerializedValue>(std::move(resolved));
        nextIndex = std::move(index);
    }

    SceneDiagnostics nextDiagnostics = VansSceneSchema::ValidateSceneJson(
        EncodeSerializedValueJson<SceneJson>(nextResolvedRoot ? *nextResolvedRoot : *nextRoot));
    m_Root = std::move(nextRoot);
    m_ResolvedRoot = std::move(nextResolvedRoot);
    m_PrefabIndex = m_ResolvedRoot ? std::move(nextIndex) : nullptr;
    m_Diagnostics = std::move(nextDiagnostics);
    return true;
}

SceneStateId VansSceneDocument::AllocateStateId()
{
    return m_NextStateId++;
}

bool VansSceneDocument::CapturePropertyEdit(const VansSerializedValue& edited, VansSerializedValue& authoring) const
{
    if (!m_ResolvedRoot || !m_PrefabIndex) return false;
    const auto* beforeInstances = FindObjectField(*m_Root, "prefabInstances");
    const auto* instances = FindObjectField(edited, "prefabInstances");
    const auto* previous = FindObjectField(*m_ResolvedRoot, "entities");
    const auto* next = FindObjectField(edited, "entities");
    if (!beforeInstances || !instances || !SerializedValuesEqual(*beforeInstances, *instances) ||
        !previous || !next || next->kind != VansSerializedValue::Kind::Array ||
        previous->arrayItems.size() != next->arrayItems.size()) return false;

    std::unordered_set<std::size_t> changedInstances;
    for (std::size_t i = 0; i < next->arrayItems.size(); ++i)
    {
        const auto& oldEntity = previous->arrayItems[i];
        const auto& entity = next->arrayItems[i];
        const auto id = ReadSerializedStringField(entity, "id");
        const auto* oldParent = FindObjectField(oldEntity, "parent");
        const auto* parent = FindObjectField(entity, "parent");
        // Structural changes still go through full graph capture and instance-boundary validation.
        if (id != ReadSerializedStringField(oldEntity, "id") || !oldParent || !parent ||
            !SerializedValuesEqual(*oldParent, *parent)) return false;
        const auto owner = m_PrefabIndex->instanceByEntity.find(id);
        if (owner != m_PrefabIndex->instanceByEntity.end() && !SerializedValuesEqual(oldEntity, entity))
            changedInstances.insert(owner->second);
    }
    authoring = edited;
    auto* locals = FindObjectField(authoring, "entities");
    locals->arrayItems.clear();
    std::unordered_map<std::size_t, VansSerializedValue> changedObjects;
    for (const auto index : changedInstances)
        changedObjects.emplace(index, VansSerializedValue::Array({}));
    for (const auto& entity : next->arrayItems)
    {
        const auto owner = m_PrefabIndex->instanceByEntity.find(ReadSerializedStringField(entity, "id"));
        if (owner == m_PrefabIndex->instanceByEntity.end()) locals->arrayItems.push_back(entity);
        else if (const auto changed = changedObjects.find(owner->second); changed != changedObjects.end())
            changed->second.arrayItems.push_back(entity);
    }
    auto* records = FindObjectField(authoring, "prefabInstances");
    for (const auto& [index, objects] : changedObjects)
    {
        auto& record = records->arrayItems.at(index);
        const auto asset = m_PrefabLookup(ReadSerializedStringField(record, "asset"));
        if (!asset) throw std::runtime_error("Prefab source unavailable while editing");
        VansSerializedValue captured;
        std::string error;
        if (!VansPrefabResolver::CaptureInstance(*asset, record, objects, captured, error))
            throw std::runtime_error(error);
        VansSerializedValue checked;
        if (!VansPrefabResolver::Instantiate(*asset, captured, checked, error))
            throw std::runtime_error(error);
        record = std::move(captured);
    }
    return true;
}

void VansSceneDocument::PublishEditedRoot(VansSerializedValue root)
{
    std::string error;
    VansSerializedValue authoring;
    std::shared_ptr<const VansSerializedValue> propertyView;
    if (CapturePropertyEdit(root, authoring))
    {
        SetSerializedObjectField(root, "prefabInstances", *FindObjectField(authoring, "prefabInstances"));
        propertyView = std::make_shared<const VansSerializedValue>(std::move(root));
    }
    else
    {
        authoring = std::move(root);
        if (FindObjectField(authoring, "prefabInstances"))
        {
            VansSerializedValue captured;
            if (!VansPrefabResolver::CaptureScene(authoring, m_PrefabLookup, captured, error))
                throw std::runtime_error(error);
            authoring = std::move(captured);
        }
    }
    if (!RebuildResolvedViewFromAuthoring(std::move(authoring), error, std::move(propertyView)))
        throw std::runtime_error(error);
}

SceneStateId VansSceneDocument::ApplyEditedSerializedRoot(VansSerializedValue root)
{
    PublishEditedRoot(std::move(root));
    m_CurrentStateId = AllocateStateId();
    return m_CurrentStateId;
}

void VansSceneDocument::RestoreEditedSerializedRoot(VansSerializedValue root, SceneStateId stateId)
{
    PublishEditedRoot(std::move(root));
    m_CurrentStateId = stateId;
    if (m_CurrentStateId >= m_NextStateId)
        m_NextStateId = m_CurrentStateId + 1;
}

void VansSceneDocument::MarkSaved(const std::filesystem::path& path,
    const SceneFileFingerprint& fingerprint, SceneStateId savedStateId)
{
    m_SourcePath = path;
    m_LoadedFingerprint = fingerprint;
    m_SavedStateId = savedStateId;
}
}
