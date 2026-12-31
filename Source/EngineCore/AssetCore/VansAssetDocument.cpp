#include "VansAssetDocument.h"
#include "VansAssetDatabase.h"

#include "Serialization/VansSerializedValueJsonAdapter.h"
#include "Serialization/VansJsonDocumentCodec.h"
#include "Storage/VansFileStorage.h"
#include "Storage/VansJsonFileStorage.h"
#include "VansAssetDocumentJson.h"
#include "../IOCore/VansReadFile.h"
#include "../Util/VansFileFingerprint.h"

#include <nlohmann/json.hpp>
#include <utility>
#include <unordered_set>

namespace Vans
{
namespace
{
bool IsShaderSource(const std::filesystem::path& path)
{
    return VansAssetDatabase::Classify(path) == VansAssetType::Shader;
}

VansAssetFileFingerprint FingerprintLoadedAssetBytes(
    const VansReadFileLease& file,
    const std::string& bytes)
{
    return {true, file.Size(), FileWriteTimeTicks(file.Metadata()),
        ComputeMemoryFnv1a64(bytes.data(), bytes.size())};
}
}

VansAssetDocument::VansAssetDocument()
    : m_Root(std::make_unique<VansSerializedValue>(VansSerializedValue::Object({})))
{
}

VansAssetDocument::~VansAssetDocument() = default;

VansSerializedValue VansAssetDocument::SerializedRootSnapshot() const
{
    return *m_Root;
}

VansAssetFileFingerprint VansAssetDocument::Fingerprint(const std::filesystem::path& path, std::string& error)
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "AssetDocument.Fingerprint", false);
    VansReadFileLease file;
    if (const auto openError = VansOpenRead(path, file))
    {
        // 新建文档的保存前检查允许目标尚不存在。
        if (openError.code != VansIOErrorCode::NotFound)
        {
            error = openError.Message();
            VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
        }
        return {};
    }

    std::string bytes;
    if (!VansFileStorage::ReadAllBytes(file, path, bytes, error))
        return {};
    return FingerprintLoadedAssetBytes(file, bytes);
}

void VansAssetDocument::Reset()
{
    m_Path.clear();
    *m_Root = VansSerializedValue::Object({});
    m_LoadedFingerprint = {};
    m_Loaded = false;
    m_CurrentStateId = 1;
    m_SavedStateId = 1;
    m_NextStateId = 2;
}

bool VansAssetDocument::Load(const std::filesystem::path& path, std::string& error)
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "AssetDocument.Load", false);
    Reset();
    try
    {
        VansReadFileLease file;
        if (const auto openError = VansOpenRead(path, file))
        {
            error = openError.Message();
            VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
            return false;
        }
		std::string bytes;
		if (!VansFileStorage::ReadAllBytes(file, path, bytes, error))
			return false;
        const auto fingerprint = FingerprintLoadedAssetBytes(file, bytes);
        if (IsShaderSource(path))
            *m_Root = VansSerializedValue::String(std::move(bytes));
        else
        {
            AssetDocumentJson root;
            if (VansAssetDatabase::Classify(path) == VansAssetType::Material)
            {
                // JSON 默认以后一个重名键覆盖前一个，必须在构造对象时检查。
                std::vector<std::unordered_set<std::string>> keys;
                root = AssetDocumentJson::parse(bytes, [&](int, AssetDocumentJson::parse_event_t event,
                    AssetDocumentJson& value)
                {
                    using Event = AssetDocumentJson::parse_event_t;
                    if (event == Event::object_start) keys.emplace_back();
                    if (event == Event::object_end) keys.pop_back();
                    if (event == Event::key && !keys.back().insert(value.get<std::string>()).second)
                        throw std::runtime_error("Duplicate material key " + value.get<std::string>());
                    return true;
                });
            }
            else if (!VansJsonDocumentCodec::Parse(bytes, root, error))
                return false;
            if (!root.is_object())
            {
                error = "Asset document root must be an object: " + path.string();
                return false;
            }
            *m_Root = DecodeSerializedValueJson(root);
        }
        m_Path = std::filesystem::absolute(path).lexically_normal();
        m_LoadedFingerprint = fingerprint;
        m_Loaded = true;
        m_CurrentStateId = 1;
        m_SavedStateId = 1;
        m_NextStateId = 2;
        return true;
    }
    catch (const std::exception& exception)
    {
        error = path.u8string() + ": " + exception.what();
        return false;
    }
}

bool VansAssetDocument::InitializeNew(
	const std::filesystem::path& path,
	VansSerializedValue root,
	std::string& error)
{
	error.clear();
	Reset();
	if (path.empty() || root.kind != (IsShaderSource(path)
        ? VansSerializedValue::Kind::String : VansSerializedValue::Kind::Object))
	{
		error = "New asset document requires a target path and a matching root type";
		return false;
	}
	m_Path = std::filesystem::absolute(path).lexically_normal();
	*m_Root = std::move(root);
	m_LoadedFingerprint = {};
	m_Loaded = true;
	m_CurrentStateId = 2;
	m_SavedStateId = 1;
	m_NextStateId = 3;
	return true;
}

VansAssetDocumentStateId VansAssetDocument::AllocateStateId()
{
    return m_NextStateId++;
}

VansAssetDocumentStateId VansAssetDocument::ApplyEditedSerializedRoot(VansSerializedValue root)
{
    if (!m_Loaded)
        return m_CurrentStateId;
    *m_Root = std::move(root);
    m_CurrentStateId = AllocateStateId();
    return m_CurrentStateId;
}

void VansAssetDocument::RestoreEditedSerializedRoot(VansSerializedValue root, VansAssetDocumentStateId stateId)
{
    if (!m_Loaded)
        return;
    *m_Root = std::move(root);
    m_CurrentStateId = stateId;
    if (m_CurrentStateId >= m_NextStateId)
        m_NextStateId = m_CurrentStateId + 1;
}

bool VansAssetDocument::StageSave(VansAssetDocumentSaveStage& stage, std::string& error) const
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "AssetDocument.StageSave", true);
    stage = {};
    if (!m_Loaded || !IsDirty()) return true;
    const VansAssetFileFingerprint currentFingerprint = Fingerprint(m_Path, error);
    if (!error.empty())
        return false;
    if (currentFingerprint != m_LoadedFingerprint)
    {
        error = "Asset document changed on disk: " + m_Path.string();
        return false;
    }

    stage.targetPath = m_Path;
    stage.stateId = m_CurrentStateId;
    stage.requireAbsent = !m_LoadedFingerprint.exists;

    const bool shader = IsShaderSource(m_Path);
    if (shader && m_Root->kind != VansSerializedValue::Kind::String)
    {
        error = "Expected Shader source text: " + m_Path.string();
        stage = {};
        return false;
    }
    VansStagedFile fileStage;
    if (!(shader ? VansFileStorage::StageWriteBytes(m_Path, m_Root->stringValue, fileStage, error)
        : VansJsonFileStorage::StageWrite(m_Path, EncodeSerializedValueJson<AssetDocumentJson>(*m_Root), fileStage, error)))
    {
        stage = {};
        return false;
    }
    stage.temporaryPath = std::move(fileStage.temporaryPath);
    return true;
}

bool VansAssetDocument::AdoptStagedSave(const VansAssetDocumentSaveStage& stage, std::string& error)
{
	if (!ObservePublishedSave(stage, error))
		return false;
	AdoptObservedSave(stage);
	return true;
}

bool VansAssetDocument::ObservePublishedSave(
	const VansAssetDocumentSaveStage& stage,
	std::string& error)
{
    if (!m_Loaded)
        return true;
    if (!stage.targetPath.empty() && stage.targetPath != m_Path)
    {
        error = "Asset document save stage target mismatch: " + stage.targetPath.string();
        return false;
    }
    m_ObservedFingerprint = Fingerprint(m_Path, error);
    if (!error.empty())
        return false;
    if (!m_ObservedFingerprint.exists)
    {
        error = "Saved asset document is missing: " + m_Path.string();
        return false;
    }
    return true;
}

void VansAssetDocument::AdoptObservedSave(const VansAssetDocumentSaveStage& stage)
{
	if (!m_Loaded) return;
    m_LoadedFingerprint = m_ObservedFingerprint;
	m_SavedStateId = stage.stateId != 0 ? stage.stateId : m_CurrentStateId;
}
}
