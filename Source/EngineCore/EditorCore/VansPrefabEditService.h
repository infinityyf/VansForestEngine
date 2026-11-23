#pragma once
#include "../SceneCore/Prefab/VansPrefabAsset.h"
#include "VansSceneEditService.h"
#include <filesystem>

namespace Vans
{
namespace EditorAPI
{
class IAssetAuthoringEditorAPI;
class IAssetEditorAPI;
class IEngineEditorAPI;
}
class VansPrefabEditService
{
public:
    struct InstanceState
    {
        bool isInstanceRoot = false;
        bool hasOverrides = false;
    };

    static VansPrefabLookup Lookup(EditorAPI::IAssetAuthoringEditorAPI& api);
    static SceneEditResult Create(EditorAPI::IEngineEditorAPI& api, VansSceneDocument& document,
        VansSceneEditService& edits, const std::string& root, const std::filesystem::path& directory,
        std::filesystem::path& createdPath);
    static SceneEditResult Place(VansSceneDocument& document, VansSceneEditService& edits,
        const std::string& assetGuid, VansSerializedValue placement, SceneEditLifecycleHooks hooks);
    static SceneEditResult Apply(EditorAPI::IAssetEditorAPI& api, VansSceneDocument& document,
        VansSceneEditService& edits, const std::string& root);
    static SceneEditResult Unpack(VansSceneDocument& document, VansSceneEditService& edits,
        const std::string& root);
    static SceneEditResult Revert(VansSceneDocument& document, VansSceneEditService& edits,
        const std::string& root, SceneEditLifecycleHooks hooks);
    static InstanceState InspectInstance(const VansSceneDocument& document, const std::string& root);
};
}
