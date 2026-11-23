#include "VansPrefabEditService.h"
#include "VansEditorAssetSaveService.h"
#include "../AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineAPILayer/Public/IEngineEditorAPI.h"
#include "../EngineAPILayer/Public/IAssetAuthoringEditorAPI.h"
#include "../EngineAPILayer/Public/IAssetEditorAPI.h"
#include "../SceneCore/VansSceneDocument.h"
#include "../AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../AssetCore/Serialization/VansAssetMetaJsonCodec.h"
#include <nlohmann/json.hpp>
#include <algorithm>

namespace Vans
{
namespace
{
using Json = nlohmann::ordered_json;
Json JsonOf(const VansSerializedValue& value) { return EncodeSerializedValueJson<Json>(value); }
int InstanceIndex(const VansSceneDocument& document, const std::string& root,
    const VansSerializedValue& authoringRoot)
{
    if (root.empty()) return -1;
    const auto* instances = FindObjectField(authoringRoot, "prefabInstances");
    if (!instances || instances->kind != VansSerializedValue::Kind::Array) return -1;
    for (std::size_t i = 0; i < instances->arrayItems.size(); ++i)
    {
        const auto& instance = instances->arrayItems[i];
        const auto asset = document.PrefabLookup()(ReadSerializedStringField(instance, "asset"));
        if (asset && VansPrefabResolver::InstanceObjectGuid(instance, asset->rootEntity, false) == root)
            return static_cast<int>(i);
    }
    return -1;
}

bool HasOverrides(const VansSerializedValue& record)
{
    const auto* overrides = FindObjectField(record, "overrides");
    return overrides && overrides->kind == VansSerializedValue::Kind::Array && !overrides->arrayItems.empty();
}
}

VansPrefabLookup VansPrefabEditService::Lookup(EditorAPI::IAssetAuthoringEditorAPI& api)
{
    return [&api](const std::string& guid) -> std::shared_ptr<const VansPrefabAsset>
    {
        return api.QueryPrefabAsset(guid);
    };
}

SceneEditResult VansPrefabEditService::Create(EditorAPI::IEngineEditorAPI& api, VansSceneDocument& document,
    VansSceneEditService& edits, const std::string& root, const std::filesystem::path& directory,
    std::filesystem::path& createdPath)
{
    try
    {
		EditorAPI::IAssetAuthoringEditorAPI& assetAuthoringAPI = api;
        const auto browser = assetAuthoringAPI.GetProjectBrowserRoot();
        if (!browser.projectLoaded) return {false, "Open a project before creating a prefab"};
        const auto assets = std::filesystem::weakly_canonical(std::filesystem::path(browser.assetsRootPath));
        const auto target = std::filesystem::weakly_canonical(directory);
        const auto relative = target.lexically_relative(assets);
        if (relative.empty() || relative.is_absolute() || !std::filesystem::is_directory(target))
            return {false, "Create prefabs inside the project Assets folder"};
        for (const auto& part : relative) if (part == "..")
            return {false, "Create prefabs inside the project Assets folder"};
        VansPrefabExtraction extraction; std::string error;
        const auto guid = VansAssetGuid::New();
        if (!VansPrefabResolver::Extract(document.SerializedRootSnapshot(), root, guid, extraction, error, document.PrefabLookup()))
            return {false, error};
        std::string name = "Prefab";
        for (const auto& entity : JsonOf(extraction.asset.entities))
            if (entity.at("id") == extraction.asset.rootEntity) name = entity.value("name", name);
        for (char& ch : name) if (static_cast<unsigned char>(ch) < 32 || std::string("<>:\"/\\|?*").find(ch) != std::string::npos) ch = '_';
        while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
        if (name.empty()) name = "Prefab";
        std::filesystem::path path;
        for (unsigned suffix = 0; ; ++suffix)
        {
            path = target / (name + (suffix ? " " + std::to_string(suffix) : "") + ".vprefab");
            if (!std::filesystem::exists(path) && !std::filesystem::exists(VansAssetMeta::MetaPathFor(path)) &&
                !VansAssetDocumentRegistry::Get().Find(path)) break;
        }
        // 候选文档不注册；只有文件提交、导入成功后才连接场景。
        auto candidate = std::make_shared<VansOpenAssetDocument>();
        candidate->sourcePath = path; candidate->metaPath = VansAssetMeta::MetaPathFor(path);
        VansAssetMeta meta; meta.guid = guid; meta.importer = "PrefabImporter";
        VansSerializedValue metadata;
        if (!VansAssetMetaJsonCodec::Encode(meta, metadata, error) ||
            !candidate->sourceDocument.InitializeNew(path, VansPrefabCodec::Encode(extraction.asset), error) ||
            !candidate->metaDocument.InitializeNew(candidate->metaPath, std::move(metadata), error))
            return {false, error};
        const auto originalLookup = document.PrefabLookup();
        const auto temporaryLookup = [originalLookup, guid, asset = std::make_shared<const VansPrefabAsset>(extraction.asset)](const std::string& key)
            -> std::shared_ptr<const VansPrefabAsset>
        { return key == guid.ToString() ? asset : (originalLookup ? originalLookup(key) : nullptr); };
        VansSerializedValue validated;
        if (!VansPrefabResolver::CaptureScene(extraction.scene, temporaryLookup, validated, error)) return {false, error};
        const auto saved = VansEditorAssetSaveService::Get().SaveAsset(api, candidate);
        if (!saved) return {false, saved.message};
        if (!document.SetPrefabLookup(Lookup(api), error)) return {false, error};
        const auto connected = edits.ReplaceRoot(std::move(extraction.scene));
        if (!connected) return connected;
        createdPath = path;
        return {true, {}};
    }
    catch (const std::exception& e) { return {false, e.what()}; }
}

SceneEditResult VansPrefabEditService::Place(VansSceneDocument& document, VansSceneEditService& edits,
    const std::string& assetGuid, VansSerializedValue placement, SceneEditLifecycleHooks hooks)
{
    VansAssetGuid guid;
    if (!VansAssetGuid::TryParse(assetGuid, guid)) return {false, "Invalid prefab GUID"};
    auto instance = JsonOf(VansPrefabResolver::MakeInstance(guid));
    instance["placement"] = JsonOf(placement);
    auto authoring = JsonOf(document.AuthoringRootSnapshot());
    if (!authoring.contains("prefabInstances")) authoring["prefabInstances"] = Json::array();
    authoring["prefabInstances"].push_back(instance);
    VansSerializedValue resolved; std::string error;
    if (!VansPrefabResolver::ResolveScene(DecodeSerializedValueJson(authoring), document.PrefabLookup(), resolved, error))
        return {false, error};
    return edits.ReplaceRoot(std::move(resolved), std::move(hooks));
}

VansPrefabEditService::InstanceState VansPrefabEditService::InspectInstance(
    const VansSceneDocument& document, const std::string& root)
{
    const auto snapshot = document.CreateSnapshot();
    const auto& authoringRoot = *snapshot.authoringRoot;
    const int index = InstanceIndex(document, root, authoringRoot);
    if (index < 0) return {};
    const auto* instances = FindObjectField(authoringRoot, "prefabInstances");
    return {true, HasOverrides(instances->arrayItems[static_cast<std::size_t>(index)])};
}

SceneEditResult VansPrefabEditService::Apply(EditorAPI::IAssetEditorAPI& assetAPI, VansSceneDocument& document,
    VansSceneEditService& edits, const std::string& root)
{
    const auto snapshot = document.CreateSnapshot();
    const int index = InstanceIndex(document, root, *snapshot.authoringRoot);
    if (index < 0) return {false, "Select a prefab instance root"};
    const auto& record = FindObjectField(*snapshot.authoringRoot, "prefabInstances")->arrayItems[index];
    if (!HasOverrides(record)) return {false, "Prefab instance has no overrides"};
    const auto guid = ReadSerializedStringField(record, "asset");
    const auto asset = document.PrefabLookup()(guid);
    if (!asset) return {false, "Prefab source unavailable"};
    VansPrefabAsset updated; VansSerializedValue instance; std::string error;
    if (!VansPrefabResolver::Apply(*asset, record, updated, instance, error))
        return {false, error};
    if (SerializedValuesEqual(updated.entities, asset->entities) && SerializedValuesEqual(instance, record))
        return {false, "No Prefab overrides can be applied to the source"};
    auto scene = JsonOf(*snapshot.authoringRoot);
    scene["prefabInstances"][index] = JsonOf(instance);
    for (const auto& entry : assetAPI.QueryAssets({EditorAPI::AssetType::Prefab}))
    {
        if (entry.guid != guid) continue;
        auto source = VansAssetDocumentRegistry::Get().GetOrOpen(entry.relativePath);
        if (!source || !source->sourceDocument.IsLoaded()) return {false, "Prefab authoring document unavailable"};
        const auto result = edits.ApplyPrefab(source, VansPrefabCodec::Encode(updated), DecodeSerializedValueJson(scene));
        if (result) source->saveWithScene = true;
        return result;
    }
    return {false, "Prefab source path is not in the project asset database"};
}

SceneEditResult VansPrefabEditService::Unpack(VansSceneDocument& document, VansSceneEditService& edits, const std::string& root)
{
    const auto snapshot = document.CreateSnapshot();
    const int index = InstanceIndex(document, root, *snapshot.authoringRoot);
    if (index < 0) return {false, "Select a prefab instance root"};
    auto scene = JsonOf(document.SerializedRootSnapshot());
    scene["prefabInstances"].erase(index);
    return edits.ReplaceRoot(DecodeSerializedValueJson(scene));
}

SceneEditResult VansPrefabEditService::Revert(VansSceneDocument& document, VansSceneEditService& edits,
    const std::string& root, SceneEditLifecycleHooks hooks)
{
    const auto snapshot = document.CreateSnapshot();
    const int index = InstanceIndex(document, root, *snapshot.authoringRoot);
    if (index < 0) return {false, "Select a prefab instance root"};
    const auto& record = FindObjectField(*snapshot.authoringRoot, "prefabInstances")->arrayItems[index];
    if (!HasOverrides(record)) return {false, "Prefab instance has no overrides"};
    auto scene = JsonOf(*snapshot.authoringRoot);
    scene["prefabInstances"][index]["overrides"] = Json::array();
    VansSerializedValue resolved; std::string error;
    if (!VansPrefabResolver::ResolveScene(DecodeSerializedValueJson(scene), document.PrefabLookup(), resolved, error))
        return {false, error};
    return edits.ReplaceRoot(std::move(resolved), std::move(hooks));
}
}
