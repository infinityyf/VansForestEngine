#include "VansSceneDocumentLoader.h"
#include "VansSceneSchema.h"

#include "../AssetCore/Serialization/VansJsonDocumentCodec.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AssetCore/Storage/VansFileStorage.h"
#include "../IOCore/VansReadFile.h"
#include "../Util/VansFileFingerprint.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cwctype>

namespace Vans
{
namespace
{
std::wstring LowerExtension(const std::filesystem::path& path)
{
    std::wstring extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](wchar_t ch)
        {
            return static_cast<wchar_t>(std::towlower(ch));
        });
    return extension;
}

bool HasSceneDocumentExtension(const std::filesystem::path& path)
{
    const std::wstring extension = LowerExtension(path);
    return extension == L".json" ||
        extension == L".scene" ||
        extension == L".vscene";
}

SceneFileFingerprint FingerprintLoadedBytes(const VansReadFileLease& file, const std::string& bytes)
{
    if (!file || file.Size() != bytes.size()) return {};
    return { file.Size(), ComputeMemoryFnv1a64(bytes.data(), bytes.size()),
        FileWriteTimeTicks(file.Metadata()), true };
}
}

bool VansSceneDocumentLoader::IsSceneDocumentFile(const std::filesystem::path& path, std::string* error)
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "SceneDocument.Probe", false);
    if (!HasSceneDocumentExtension(path))
        return false;

    std::string bytes;
    std::string localError;
    if (!VansFileStorage::ReadAllBytes(path, bytes, localError))
    {
        if (error) *error = localError;
        return false;
    }

    SceneJson parsedRoot;
    if (!VansJsonDocumentCodec::Parse(bytes, parsedRoot, localError))
    {
        if (error) *error = localError;
        return false;
    }

    if (parsedRoot.is_object() && parsedRoot.contains("prefabInstances"))
        return parsedRoot.contains("sceneGuid") && parsedRoot.contains("schemaVersion") &&
            parsedRoot.contains("entities") && parsedRoot["entities"].is_array() && parsedRoot["prefabInstances"].is_array();
    const SceneDiagnostics diagnostics = VansSceneSchema::ValidateSceneJson(parsedRoot);
    const bool hasSchemaError = std::any_of(
        diagnostics.begin(),
        diagnostics.end(),
        [](const SceneDiagnostic& diagnostic)
        {
            return diagnostic.severity == SceneDiagnosticSeverity::Error;
        });
    if (hasSchemaError)
    {
        if (error) *error = "File is not a valid Forest scene document";
        return false;
    }
    return true;
}

SceneDocumentLoadResult VansSceneDocumentLoader::Load(const std::filesystem::path& path, VansPrefabLookup prefabLookup, VansSceneProjectIdentity project)
{
    VansReadFileLease file;
    if (const auto openError = VansOpenRead(path, file))
    {
        VansIOAudit::Record({ VansIODomain::Authoring, "SceneDocument.Load", false },
            VansIOOperation::Read, path, false);
        SceneDocumentLoadResult result;
        result.diagnostics.push_back({ SceneDiagnosticSeverity::Error, "", openError.Message() });
        return result;
    }
    return Load(file, path, std::move(prefabLookup), project);
}

SceneDocumentLoadResult VansSceneDocumentLoader::Load(const VansReadFileLease& file,
    const std::filesystem::path& path, VansPrefabLookup prefabLookup, VansSceneProjectIdentity project)
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "SceneDocument.Load", false);
    SceneDocumentLoadResult result;
    std::string bytes;
    std::string error;
    if (!VansFileStorage::ReadAllBytes(file, path, bytes, error))
    {
        result.diagnostics.push_back({ SceneDiagnosticSeverity::Error, "", error });
        return result;
    }

    try
    {
        auto document = std::make_unique<VansSceneDocument>();
        SceneJson parsedRoot;
        if (!VansJsonDocumentCodec::Parse(bytes, parsedRoot, error))
        {
            result.diagnostics.push_back({ SceneDiagnosticSeverity::Error, "", error });
            return result;
        }
        document->m_Root = std::make_shared<const VansSerializedValue>(
            DecodeSerializedValueJson(parsedRoot));
        document->m_ProjectIdentity = project;
        document->m_SourcePath = std::filesystem::absolute(path).lexically_normal();
        document->m_LoadedFingerprint = FingerprintLoadedBytes(file, bytes);
        if (VansSceneDocument::NeedsPrefabResolution(*document->m_Root))
        {
            if (!document->SetPrefabLookup(std::move(prefabLookup), error))
                document->m_Diagnostics = std::make_shared<const SceneDiagnostics>(
                    SceneDiagnostics{{SceneDiagnosticSeverity::Error, "/prefabInstances", error}});
        }
        else
        {
            document->m_PrefabLookup = std::move(prefabLookup);
            document->m_Diagnostics = std::make_shared<const SceneDiagnostics>(
                VansSceneSchema::ValidateSceneJson(parsedRoot));
        }

        result.diagnostics = document->Diagnostics();
        result.document = std::move(document);
    }
    catch (const std::exception& parseError)
    {
        result.diagnostics.push_back({ SceneDiagnosticSeverity::Error, "", parseError.what() });
    }
    return result;
}

SceneFileFingerprint VansSceneDocumentLoader::Fingerprint(const std::filesystem::path& path, std::string* error)
{
	VansScopedIOContext ioContext(
		VansIODomain::Authoring, "SceneDocument.Fingerprint", false);
    VansReadFileLease file;
    if (const auto openError = VansOpenRead(path, file))
    {
        VansIOAudit::Record(VansIOAudit::CurrentContext(), VansIOOperation::Read, path, false);
        if (error) *error = openError.Message();
        return {};
    }
    std::string bytes;
    std::string localError;
    if (!VansFileStorage::ReadAllBytes(file, path, bytes, localError))
    {
        if (error) *error = localError;
        return {};
    }
    return FingerprintLoadedBytes(file, bytes);
}
}
