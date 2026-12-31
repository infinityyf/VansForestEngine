#include "MaterialTestSurface.h"
#include "SceneDependencyContractTests.h"
#include "../EngineCore/SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../EngineCore/SceneCore/VansSceneSchema.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/AssetCore/VansBuiltInAssetCatalog.h"
#include "../EngineCore/AssetCore/VansMaterialAuthoringAsset.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/RuntimeUI/Serialization/VansUIAssetDocument.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace Vans;
using Json = nlohmann::json;
constexpr const char* OwnerGuid = "e3100000-0000-4000-8000-000000000001";
constexpr const char* TargetGuid = "e3100000-0000-4000-8000-000000000002";

void Check(bool value, const std::string& message)
{
    if (!value) throw std::runtime_error(message);
}

VansSerializedValue Value(const Json& json)
{
    return DecodeSerializedValueJson(json);
}

Json Scene(const Json& components = Json::array())
{
    return {{"schemaVersion", VansSceneSchemaVersion}, {"entities", Json::array({
        {{"name", "Dependency fixture"}, {"components", components}}})}};
}

// 完全使用公开的内存资产入口，不生成作者文件、缓存或第二份资源规划器。
struct Fixture
{
    std::filesystem::path root = std::filesystem::temp_directory_path() / "SceneDependencyContract";
    VansAssetDatabase database{root / "Assets", root / "Artifacts"};
    VansAssetDatabase builtIns{root / "EngineAssets", root / "EngineArtifacts"};
    VansAssetObjectRepository repository;
    std::uint64_t revision = 0;

    VansAssetRecord Add(VansAssetDatabase& target, const char* guid, VansAssetType type,
        const std::filesystem::path& path, bool metadataOnly = true)
    {
        VansAssetRecord record;
        Check(VansAssetGuid::TryParse(guid, record.guid), "Invalid fixture GUID");
        record.type = type;
        record.sourcePath = path;
        record.artifactPath = target.ArtifactRoot() / (path.filename().string() + ".cache");
        std::string error;
        Check(target.RegisterMemoryAsset(record, error), error);
        record = *target.Find(record.guid);
        if (metadataOnly) Meta(record, Json::object());
        return record;
    }

    void Meta(const VansAssetRecord& record, const Json& settings)
    {
        VansAssetMeta meta;
        meta.guid = record.guid;
        meta.SetSerializedSettings(Value(settings));
        std::string error;
        Check(repository.Publish<VansAssetMeta>(record.guid, record.type, ++revision,
            std::make_shared<const VansAssetMeta>(meta), {}, error).IsValid(), error);
    }

    template <class Asset>
    void Publish(const VansAssetRecord& record, const Asset& asset)
    {
        std::string error;
        Check(repository.Publish<Asset>(record.guid, record.type, ++revision,
            std::make_shared<const Asset>(asset), {}, error).IsValid(), error);
        VansAssetMeta meta;
        meta.guid = record.guid;
        meta.SetSerializedSettings(Value(Json::object()));
        Check(repository.PublishView<VansAssetMeta>(record.guid, record.type, revision,
            std::make_shared<const VansAssetMeta>(meta), error).IsValid(), error);
    }

    void Material(const Json& reference)
    {
        const auto record = Add(database, OwnerGuid, VansAssetType::Material, root / "Assets/Owner.mat", false);
        VansMaterialAuthoringAsset material;
        material.guid = OwnerGuid;
        const auto shader = Add(database, "47aaf61f-24b5-405c-a2d4-070e23667f3b",
            VansAssetType::Shader, root / "Assets/Surface.vshader", false);
        Publish(shader, *ForestTests::SurfaceDefinition("Lit"));
        material.SetShader(shader.guid.ToString());
        material.textures = Value({{"BaseMap", reference}});
        Publish(record, material);
    }

    VansSceneAssetDependencyBuildResult Build(const Json& scene, bool useBuiltIns = false)
    {
        return VansSceneAssetDependencyBuilder::BuildResourcePlan(database, Value(scene),
            root / "Scenes/Memory.json", {}, repository, useBuiltIns ? &builtIns : nullptr);
    }
};

void Trace(const std::string& name, const VansSceneAssetDependencyBuildResult& result)
{
    // 记录公开结果及原容器顺序，供修改前后比较；不重建或预测规划器内部算法。
    Json trace = {{"case", name}, {"success", result.success}, {"errors", result.errors},
        {"assets", result.requiredAssets}, {"models", result.requiredModels},
        {"materials", result.requiredMaterials}, {"textures", result.requiredTextures},
        {"shaders", result.requiredShaders}, {"skin", result.requiredSkinProfiles}};
    trace["requests"] = Json::array();
    for (const auto& t : result.resourcePlan.textures)
        trace["requests"].push_back({t.name, t.assetGuid, t.path, t.artifactPath, t.textureType,
            t.srgb, t.useCompress, t.needMip, t.maxResidentDimension, t.precision,
            t.importChannel, t.addressMode, t.retainRgba8Pixels});
    std::cout << "[SceneDependencyTrace] " << trace.dump() << '\n';
}

void CheckNavigationReferences()
{
    for (const std::string kind : {"empty", "metadata-only", "path", "malformed", "unregistered", "wrong-type"})
    {
        Fixture fixture;
        Json reference = {{"guid", TargetGuid}};
        if (kind == "empty") reference["guid"] = "";
        else if (kind == "path") reference = {{"path", "Assets/Navigation/Review.vnavmesh"}};
        else if (kind == "malformed") reference["guid"] = "invalid";
        if (kind == "metadata-only" || kind == "wrong-type")
            fixture.Add(fixture.database, TargetGuid, kind == "metadata-only" ? VansAssetType::NavigationMesh : VansAssetType::Texture,
                fixture.root / (kind == "wrong-type" ? "Assets/Navigation/Review.png" : "Assets/Navigation/Review.vnavmesh"));
        const auto result = fixture.Build(Scene(Json::array({{{"type", "NavigationSurface"},
            {"data", {{"navigationMesh", reference}}}}})));
        const bool expected = kind == "empty";
        Trace("navigation-" + kind, result);
        Check(result.success == expected, "Navigation optional GUID dependency disagreed with component authoring: " + kind);
        if (kind == "empty")
            Check(result.requiredAssets.empty(), "Empty NavigationSurface added an unresolved dependency");
        if (kind == "metadata-only")
            Check(result.requiredAssets.count(TargetGuid) == 1, "Bound NavigationSurface lost its asset dependency");
    }
    std::cout << "EDITOR_NAVIGATION_DEPENDENCY_PASS empty=allowed bound_memory=required path_malformed_missing_wrong_type=rejected\n";
}

void CheckReferences()
{
    for (bool ui : {false, true})
    for (const std::string kind : {"valid", "malformed", "unregistered", "wrong-type", "missing"})
    {
        Fixture fixture;
        Json reference = {{"guid", TargetGuid}};
        if (kind == "malformed") reference["unexpected"] = true;
        if (kind != "unregistered")
        {
            const auto type = kind == "wrong-type" ? VansAssetType::Model :
                (ui ? VansAssetType::UIXaml : VansAssetType::Texture);
            const char* file = type == VansAssetType::Model ? "Target.obj" :
                (ui ? "Target.xaml" : "Target.png");
            const auto record = fixture.Add(fixture.database, TargetGuid, type, fixture.root / "Assets" / file);
            if (kind == "missing") Check(fixture.database.RemovePath(record.sourcePath), "Missing fixture setup failed");
        }
        Json scene = Scene();
        const std::string chain = ui ? "UI.xaml" : std::string("Material '") + OwnerGuid + "'.textures['BaseMap']";
        if (ui)
        {
            const auto record = fixture.Add(fixture.database, OwnerGuid, VansAssetType::UIScreen,
                fixture.root / "Assets/Owner.vui.json", false);
            VansRuntime::VansUIAssetDocument document;
            document.root = Value({{"xaml", reference}});
            fixture.Publish(record, document);
            scene = Scene(Json::array({{{"type", "UIController"},
                {"data", {{"preload", Json::array({{{"guid", OwnerGuid}}})}}}}}));
        }
        else
        {
            fixture.Material(reference);
            scene = Scene(Json::array({{{"type", "ModelRenderer"},
                {"data", {{"materialOverrides", {{"0", {{"guid", OwnerGuid}}}}}}}}}));
        }
        const auto result = fixture.Build(scene);
        Trace((ui ? "ui/" : "material/") + kind, result);
        if (kind == "valid")
            Check(result.success && result.requiredAssets.count(TargetGuid) == 1, "Valid declared reference was lost");
        else
        {
            if (!ui && kind == "malformed")
            {
                Check(!result.success && result.errors.size() == 1 &&
                    result.errors.front().find(OwnerGuid) != std::string::npos &&
                    result.errors.front().find("BaseMap expected one nonempty {guid} asset reference") != std::string::npos,
                    "Malformed texture was not identified by owning material and field");
                continue;
            }
            const std::string expected = chain + (kind == "malformed"
                ? " must contain exactly one valid guid"
                : std::string(" resolves to a missing or wrong-type asset: ") + TargetGuid);
            Check(!result.success && result.errors == std::vector<std::string>{expected},
                "Declared reference rejection changed: " + expected);
        }
    }
}

void CheckMeshStorage()
{
    Fixture fixture;
    fixture.Add(fixture.database, TargetGuid, VansAssetType::Model, fixture.root / "Assets/Target.obj");
    Json components = Json::array();
    components.push_back({{"type", "Physics"}, {"data", {
        {"useMeshCollider", true}, {"colliderType", "mesh"}, {"mesh", TargetGuid}}}});
    auto result = fixture.Build(Scene(components));
    Check(result.success && result.resourcePlan.meshes.size() == 1, "Collision mesh was omitted");
    const auto& collision = result.resourcePlan.meshes.front();
    Check(collision.needCpuData && !collision.uploadGpu && !collision.supportRayTracing,
        "Collision-only geometry requested GPU resources");

    components.push_back({{"type", "ModelRenderer"}, {"data", {{"model", {{"guid", TargetGuid}}}}}});
    result = fixture.Build(Scene(components));
    Check(result.success && result.resourcePlan.meshes.size() == 1, "Shared mesh was duplicated");
    const auto& shared = result.resourcePlan.meshes.front();
    Check(shared.needCpuData && shared.uploadGpu && shared.supportRayTracing,
        "A shared render and collision mesh lost one of its consumers");
}

void CheckTextures()
{
    for (bool builtIn : {false, true})
    for (const std::string kind : {"ordinary", "rect", "compressed", "channels", "precision", "resident-cap"})
    {
        Fixture fixture;
        VansAssetRecord texture;
        const char* alias = nullptr;
        if (builtIn)
        {
            for (const auto& entry : VansBuiltInAssetCatalog::Entries())
            {
                const bool shader = entry.type == VansAssetType::Shader;
                const auto record = fixture.Add(fixture.builtIns, entry.guid, entry.type, fixture.root / entry.sourcePath, !shader);
                if (shader)
                    fixture.Publish(record, *ForestTests::SurfaceDefinition(record.sourcePath.stem().string()));
                if (!texture.guid.IsValid() && entry.type == VansAssetType::Texture)
                {
                    texture = record;
                    alias = entry.runtimeAlias;
                }
            }
        }
        else texture = fixture.Add(fixture.database, TargetGuid, VansAssetType::Texture, fixture.root / "Assets/Target.png");
        const auto guid = texture.guid.ToString();
        fixture.Material({{"guid", guid}});
        Json settings = {{"sRGB", false}, {"useCompress", false}, {"needMip", true},
            {"importChannel", 4}, {"precision", "low8"}, {"addressMode", "clamp"}, {"maxResidentDimension", 64}};
        if (kind == "compressed") settings["useCompress"] = true;
        if (kind == "channels") settings["importChannel"] = 1;
        if (kind == "precision") settings["precision"] = "mid16";
        if (kind == "resident-cap") settings["maxResidentDimension"] = -1;
        fixture.Meta(texture, settings);
        const bool rect = kind != "ordinary";
        Json components = Json::array();
        if (rect)
            components.push_back({{"type", "RectLight"}, {"data", {{"emissive_texture_guid", guid}}}});
        if (!builtIn)
            components.push_back({{"type", "ModelRenderer"},
                {"data", {{"materialOverrides", {{"0", {{"guid", OwnerGuid}}}}}}}});
        const auto result = fixture.Build(Scene(components), builtIn);
        Trace((builtIn ? "builtin/" : "project/") + kind, result);
        const auto request = std::find_if(result.resourcePlan.textures.begin(), result.resourcePlan.textures.end(),
            [&](const auto& item) { return item.assetGuid == guid; });
        if (kind == "ordinary" || kind == "rect")
        {
            Check(result.success && request != result.resourcePlan.textures.end(), "Valid texture request was omitted");
            Check(request->name == (builtIn ? alias : guid) &&
                request->path == (builtIn ? "" : "Assets/Target.png") &&
                request->artifactPath == texture.artifactPath.string() && request->textureType == 0 &&
                !request->srgb && !request->useCompress && request->needMip &&
                request->maxResidentDimension == 64 && request->precision == "low8" &&
                request->importChannel == 4 && request->addressMode == "clamp" &&
                request->retainRgba8Pixels == rect, "Texture request semantics changed");
        }
        else
        {
            Check(!result.success && request == result.resourcePlan.textures.end() && result.errors.size() == 1,
                "Rejected texture was published or error count changed");
            const std::string expected = kind == "resident-cap" ? "Texture " + guid + " has invalid import settings: " :
                "RectLight emissive texture " + guid + " must be a 2D, uncompressed, four-channel low8 texture";
            Check(result.errors.front().find(expected) == 0, "Texture rejection diagnostic changed");
        }
    }
}
}

bool TestSceneDependencyPlanContract()
{
    try
    {
        CheckReferences();
        CheckNavigationReferences();
        CheckTextures();
        CheckMeshStorage();
        std::cout << "[SceneDependency] PASS references=10 textures=12 meshStorage=2 sourceFiles=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[SceneDependency] FAIL: " << error.what() << '\n';
        return false;
    }
}
