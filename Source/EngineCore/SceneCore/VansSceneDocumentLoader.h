#pragma once

#include "VansSceneDocument.h"

#include <memory>

namespace Vans
{
class VansReadFileLease;

struct SceneDocumentLoadResult
{
    std::unique_ptr<VansSceneDocument> document;
    SceneDiagnostics diagnostics;

    explicit operator bool() const { return document && document->IsHealthy(); }
};

class VansSceneDocumentLoader
{
public:
    static bool IsSceneDocumentFile(const std::filesystem::path& path, std::string* error = nullptr);
    static SceneDocumentLoadResult Load(const std::filesystem::path& path, VansPrefabLookup prefabLookup = {}, VansSceneProjectIdentity project = {});
    static SceneDocumentLoadResult Load(const VansReadFileLease& file,
        const std::filesystem::path& path, VansPrefabLookup prefabLookup = {}, VansSceneProjectIdentity project = {});
    static SceneFileFingerprint Fingerprint(const std::filesystem::path& path, std::string* error = nullptr);
};
}
