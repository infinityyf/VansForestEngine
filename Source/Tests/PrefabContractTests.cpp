#include <algorithm>
#include <unordered_map>
#include "../EngineCore/EngineAPILayer/Public/IRuntimeSceneEditorAPI.h"
#include "../EngineCore/SceneCore/VansSceneContentBuildPlan.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentRegistry.h"
#include "../EngineCore/AuthoringCore/VansAssetDocumentEditService.h"
#include "../EngineCore/EditorCore/VansEditorAssetSaveService.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/SceneCore/VansSceneRuntimeProjection.h"
#include "../EngineCore/SceneCore/VansSceneDocument.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/SceneCore/Storage/VansSceneFileStorage.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansSceneHierarchyService.h"
#include "../EngineCore/EditorCore/VansSceneObjectReferenceResolver.h"
#include "../EngineCore/EditorCore/VansEditorRuntimePreviewProjector.h"
#include "../EngineCore/EditorCore/VansPrefabEditService.h"
#include "../EngineCore/AssetCore/Storage/VansFileStorage.h"
#include "../EngineCore/AssetCore/VansAssetDocument.h"
#include "../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/SceneCore/VansSceneAssetDependencyBuilder.h"
#include <filesystem>
#include "../EngineCore/SceneCore/Prefab/VansPrefabAsset.h"
#include "../EngineCore/SceneCore/VansSceneEntityFactory.h"
#include "../EngineCore/SceneCore/VansSceneObjectGraph.h"
#include "../EngineCore/SceneCore/VansSceneParentReference.h"
#include "../EngineCore/SceneCore/VansSceneSchema.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"

#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace
{
using namespace Vans;
using Json = nlohmann::ordered_json;
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
Json JsonOf(const VansSerializedValue& value) { return EncodeSerializedValueJson<Json>(value); }

void CheckSceneEditingSafety()
{
    const auto a = VansAssetGuid::New().ToString(), b = VansAssetGuid::New().ToString(), c = VansAssetGuid::New().ToString();
    Json base{{"schemaVersion", VansSceneSchemaVersion}, {"sceneGuid", VansAssetGuid::New().ToString()},
        {"entities", Json::array({JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, a)),
            JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, b)), JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, c))})}};
    auto path = [](const std::string& value) { return MakeDocumentPropertyPath(DocumentPropertySpace::Scene, value); };
    std::string error;
    for (bool prefabField : {false, true}) for (std::size_t index = 0; index < 3; ++index)
    {
        auto root = base;
        if (prefabField) root["prefabInstances"] = Json::array();
        auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(root), {}, error);
        Check(document != nullptr, error);
        VansSceneEditService edits(*document);
        const auto removed = edits.Remove(path("/entities/" + std::to_string(index)));
        Check(removed.success && removed.changedEntityGuid == root["entities"][index]["id"],
            "Remove reported the next entity instead of the deleted identity");
        const auto after = JsonOf(document->SerializedRootSnapshot());
        Check(edits.Undo().success && JsonOf(document->SerializedRootSnapshot()) == root,
            "Array removal undo failed to restore every entity and its order");
        Check(edits.Redo().success && JsonOf(document->SerializedRootSnapshot()) == after,
            "Array removal redo changed unrelated entities");
    }
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(base), {}, error);
    Check(document != nullptr, error);
    VansSceneEditService edits(*document);
    Check(edits.Set(path("/entities/0/parent"), WriteEntityParentReference(b)).success &&
        edits.Set(path("/entities/1/parent"), WriteEntityParentReference(a)).success && !document->IsHealthy(),
        "Invalid authoring draft must remain editable with diagnostics");
    SceneReparentRequest request;
    request.childEntityGuid = c;
    request.transformPolicy = ReparentTransformPolicy::KeepLocal;
    VansSceneParentReference parent;
    VansAssetGuid::TryParse(a, parent.entityGuid);
    request.newParent = parent;
    const auto beforeRejectedEdit = JsonOf(document->AuthoringRootSnapshot());
    Check(!VansSceneHierarchyService::Reparent(*document, edits, request).success &&
        JsonOf(document->AuthoringRootSnapshot()) == beforeRejectedEdit,
        "Cyclic draft reparent must fail without hanging or mutating authoring state");
    Check(edits.Undo().success && document->IsHealthy(), "Cycle rejection damaged the previous undo entry");

    auto references = base;
    const auto first = VansAssetGuid::New().ToString(), second = VansAssetGuid::New().ToString();
    for (const auto& guid : {first, second}) references["entities"][0]["components"].push_back(
        {{"id", guid}, {"type", "Script"}, {"version", 1}, {"enabled", false}, {"data", Json::object()}});
    auto referenceDocument = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(references), {}, error);
    Check(referenceDocument != nullptr, error);
    ObjectReferenceSlotDescriptor slot;
    slot.expectedDomain = EditorObjectDomain::SceneComponent;
    slot.expectedComponentType = "Script";
    EditorObjectHandle handle;
    handle.domain = EditorObjectDomain::SceneComponent;
    handle.entityGuid = a; handle.componentGuid = second; handle.componentType = "Script";
    const auto resolved = ResolveSceneObjectReference(*referenceDocument, slot, handle);
    Check(resolved.success && resolved.handle.componentGuid == second, "Explicit component GUID was replaced by a type match");
    handle.componentGuid = VansAssetGuid::New().ToString();
    Check(!ResolveSceneObjectReference(*referenceDocument, slot, handle).success, "Missing GUID rebound to an unrelated component");
    handle.componentGuid.clear();
    Check(!ResolveSceneObjectReference(*referenceDocument, slot, handle).success, "Ambiguous type-only component reference was accepted");
}

void CheckPrefabPropertyEditScope()
{
    const auto assetGuid = VansAssetGuid::New();
    auto asset = std::make_shared<VansPrefabAsset>();
    asset->rootEntity = VansAssetGuid::New().ToString();
    asset->entities = VansSerializedValue::Array({VansSceneEntityFactory::BuildEmptyEntity({}, asset->rootEntity)});
    const auto localGuid = VansAssetGuid::New().ToString();
    Json root{{"schemaVersion", VansSceneSchemaVersion}, {"sceneGuid", VansAssetGuid::New().ToString()},
        {"entities", Json::array({JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, localGuid))})},
        {"prefabInstances", Json::array()}};
    for (int i = 0; i < 128; ++i) root["prefabInstances"].push_back(JsonOf(VansPrefabResolver::MakeInstance(assetGuid)));
    std::size_t lookups = 0;
    VansPrefabLookup lookup = [&](const std::string&) -> std::shared_ptr<const VansPrefabAsset> { ++lookups; return asset; };
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(root), lookup, error);
    Check(document != nullptr, error);
    Check(lookups == 1, "Opening a scene resolved the same Prefab GUID more than once");
    const auto initialRoot = &document->CreateSnapshot().Root();
    Check(document->RefreshPrefabView(error) && lookups == 2 &&
        &document->CreateSnapshot().Root() == initialRoot,
        "Unchanged Prefab references caused another expansion");
    VansSceneEditService edits(*document);
    auto path = [](const char* value) { return MakeDocumentPropertyPath(DocumentPropertySpace::Scene, value); };
    std::size_t sceneReloads = 0;
    edits.SetPrefabPreviewRefresh([&] { ++sceneReloads; return true; });
    lookups = 0;
    Check(edits.Set(path("/entities/0/name"), VansSerializedValue::String("Local edit")).success,
        "Local edit failed in a prefab scene");
    Check(lookups == 0 && JsonOf(document->AuthoringRootSnapshot())["prefabInstances"] == root["prefabInstances"],
        "Unrelated local edit recaptured or queried prefab templates");
    Check(edits.Undo().success && edits.Redo().success && lookups == 0 && sceneReloads == 0,
        "Local property history queried templates or reloaded the scene");
    lookups = 0;
    Check(edits.Set(path("/entities/37/name"), VansSerializedValue::String("Instance edit")).success && lookups == 1,
        "Single instance property edit queried unrelated templates");
    const auto changed = document->SerializedRootSnapshot();
    VansSerializedValue resolved;
    Check(VansPrefabResolver::ResolveScene(document->AuthoringRootSnapshot(), lookup, resolved, error), error);
    Check(JsonOf(changed) == JsonOf(resolved), "Incremental authoring and full resolution disagree");
    lookups = 0;
    VansSerializedValue captured;
    Check(VansPrefabResolver::CaptureScene(changed, lookup, captured, error), error);
    Check(lookups == 1 && JsonOf(captured) == JsonOf(document->AuthoringRootSnapshot()),
        "Full capture repeated template queries or differs from incremental capture");
    Check(edits.Undo().success && edits.Redo().success && sceneReloads == 0,
        "Property undo unnecessarily reloaded the runtime scene");
    auto replacement = std::make_shared<VansPrefabAsset>(*asset);
    SetSerializedObjectField(replacement->entities.arrayItems[0], "name", VansSerializedValue::String("Updated template"));
    asset = std::move(replacement);
    Check(document->RefreshPrefabView(error), error);
    const auto refreshed = JsonOf(document->SerializedRootSnapshot());
    Check(refreshed["entities"][1]["name"] == "Updated template" && refreshed["entities"][37]["name"] == "Instance edit",
        "Template refresh lost inheritance or a property override");
}

void CheckHierarchyTransactionsAndPreviewCoverage()
{
    const auto parentGuid = VansAssetGuid::New().ToString(), childGuid = VansAssetGuid::New().ToString();
    auto parent = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, parentGuid));
    auto child = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, childGuid));
    parent["components"][0]["data"]["position"] = {10, 0, 0};
    child["components"][0]["data"]["position"] = {2, 0, 0};
    child["parent"] = JsonOf(WriteEntityParentReference(parentGuid));
    Json root{{"schemaVersion", VansSceneSchemaVersion}, {"sceneGuid", VansAssetGuid::New().ToString()},
        {"entities", Json::array({parent, child})}};
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(root), {}, error);
    Check(document != nullptr, error);
    VansSceneEditService edits(*document);
    Check(!edits.Remove(MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/0")).success &&
        JsonOf(document->SerializedRootSnapshot()) == root, "Raw property removal orphaned a child");
    Check(edits.RemoveEntity(parentGuid).success && document->IsHealthy(), "Subtree deletion left an invalid authoring graph");
    const auto removed = JsonOf(document->SerializedRootSnapshot());
    Check(removed["entities"].empty(), "Parent deletion retained a promoted child");
    Check(edits.Undo().success && JsonOf(document->SerializedRootSnapshot()) == root, "Parent undo lost child parent or local pose");
    Check(edits.Redo().success && JsonOf(document->SerializedRootSnapshot()) == removed, "Subtree redo retained a descendant");

    VansSceneParentReference socket;
    socket.kind = VansSceneParentKind::Socket;
    VansAssetGuid::TryParse(parentGuid, socket.entityGuid);
    socket.animationComponentGuid = VansAssetGuid::New(); socket.anchorGuid = VansAssetGuid::New();
    socket.poseCheckpoint = "FinalPose";
    child["parent"] = JsonOf(WriteSceneParentReference(socket));
    const auto restore = BuildRuntimeEntityHierarchyPreviewChange(DecodeSerializedValueJson(child));
    Check(restore.hasTransform && restore.transform.space == EditorAPI::RuntimeTransformSpace::Local &&
        restore.transform.position.x == 2 && restore.parentEdits.size() == 1 &&
        restore.parentEdits[0].parent.kind == EditorAPI::RuntimeParentKind::Socket &&
        restore.parentEdits[0].parent.animationComponentGuid == socket.animationComponentGuid.ToString() &&
        restore.parentEdits[0].parent.anchorGuid == socket.anchorGuid.ToString() &&
        restore.parentEdits[0].parent.poseCheckpoint == socket.poseCheckpoint,
        "Hierarchy restoration discarded an anchor identity, checkpoint or authored local transform");
    auto moved = parent;
    moved["components"][0]["data"]["position"][0] = 20;
    Check(!RequiresRuntimeEntityRebuild(DecodeSerializedValueJson(parent), DecodeSerializedValueJson(moved)),
        "Transform editing unexpectedly requires reconstruction");
    parent["components"].push_back({{"id", VansAssetGuid::New().ToString()}, {"type", "Camera"},
        {"version", 1}, {"enabled", true}, {"data", {{"fov", 60}}}});
    auto lens = parent; lens["components"][1]["data"]["fov"] = 90;
    Check(RequiresRuntimeEntityRebuild(DecodeSerializedValueJson(parent), DecodeSerializedValueJson(lens)),
        "Unprojected camera data was reported as an incremental preview success");
    auto renamed = parent; renamed["name"] = "Renamed camera";
    Check(!RequiresRuntimeEntityRebuild(DecodeSerializedValueJson(parent), DecodeSerializedValueJson(renamed)),
        "An unchanged unsupported component forced a name-only edit to rebuild");
    auto light = parent;
    light["components"][1]["type"] = "PointLight";
    light["components"][1]["data"] = {{"intensity", 1}, {"shadowPriority", 1}};
    auto shadow = light; shadow["components"][1]["data"]["shadowPriority"] = 2;
    Check(RequiresRuntimeEntityRebuild(DecodeSerializedValueJson(light), DecodeSerializedValueJson(shadow)),
        "Unprojected shadow settings were silently treated as a light preview");
    auto reset = light; reset["components"][1]["data"].erase("intensity");
    Check(RequiresRuntimeEntityRebuild(DecodeSerializedValueJson(light), DecodeSerializedValueJson(reset)),
        "Removing an optional field failed to request its runtime default");

    auto failedDocument = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(root), {}, error);
    VansSceneEditService failedEdits(*failedDocument);
    int restores = 0;
    SceneEditLifecycleHooks hooks;
    hooks.afterExecute = [](const VansSceneDocument&) { return false; };
    hooks.afterUndo = [&](const VansSceneDocument&) { ++restores; return true; };
    Check(!failedEdits.RemoveEntity(parentGuid, hooks).success && !failedEdits.CanUndo() &&
        JsonOf(failedDocument->SerializedRootSnapshot()) == root && restores == 1,
        "Failed runtime deletion published a partial document or history command");
}

void CheckSubtreeRemovalRuntimeTransactions()
{
    // 模拟既有窄 Runtime Scene facet，检查真正的整批入口和文档事务边界。
    struct Runtime final : EditorAPI::IRuntimeSceneEditorAPI
    {
        std::unordered_map<std::string, VansSerializedValue> entities;
        std::vector<std::string> destroyed;
        bool rejectDestroy = false, rejectCreate = false;
        EditorAPI::RuntimeSceneEntitiesCreateResult CreateRuntimeSceneEntities(
            const EditorAPI::RuntimeSceneEntitiesCreateRequest& request) override
        {
            EditorAPI::RuntimeSceneEntitiesCreateResult result;
            if (rejectCreate) return result;
            auto candidate = entities;
            for (const auto& entity : request.sceneEntities)
                if (!candidate.emplace(ReadSerializedStringField(entity, "id"), entity).second) return result;
            entities = std::move(candidate); result.created = true; return result;
        }
        bool DestroyRuntimeSceneEntities(const std::vector<std::string>& guids) override
        {
            if (rejectDestroy) return false;
            auto candidate = entities;
            for (const auto& guid : guids) if (candidate.erase(guid) != 1) return false;
            entities = std::move(candidate); destroyed = guids; return true;
        }
        EditorAPI::RuntimeEntityDestroyResult DestroyRuntimeEntity(const EditorAPI::RuntimeEntityDestroyRequest&) override
        { throw std::runtime_error("Subtree deletion used the single-entity promotion entry"); }
        EditorAPI::ModelAssetPlacementPayload PrepareModelAssetPlacement(const EditorAPI::ModelAssetPlacementRequest&) override { return {}; }
        EditorAPI::RuntimeEntityReparentResult ReparentRuntimeEntity(const EditorAPI::RuntimeEntityReparentRequest&) override { return {}; }
        bool IsRuntimeSceneReady() const override { return true; }
        bool IsRuntimeSceneSwitching() const override { return false; }
        std::string PendingPlaySceneName() const override { return {}; }
        void FinishPlaySceneRequest(bool) override {}
        EditorAPI::RuntimeSceneLoadResult LoadRuntimeScene(const EditorAPI::RuntimeSceneLoadRequest&) override { return {}; }
        void UnloadRuntimeScene() override {}
        void UnloadRuntimeProjectResources() override {}
    } runtime;
    const auto rootId = VansAssetGuid::New().ToString(), childId = VansAssetGuid::New().ToString();
    const auto grandchildId = VansAssetGuid::New().ToString(), otherId = VansAssetGuid::New().ToString();
    auto root = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, rootId));
    auto child = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, childId));
    auto grandchild = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, grandchildId));
    auto other = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, otherId));
    child["parent"] = JsonOf(WriteEntityParentReference(rootId));
    grandchild["parent"] = JsonOf(WriteEntityParentReference(childId));
    Json source{{"schemaVersion", VansSceneSchemaVersion}, {"sceneGuid", VansAssetGuid::New().ToString()},
        {"entities", Json::array({grandchild, other, root, child})}};
    std::string error;
    auto document = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(source), {}, error);
    Check(document != nullptr, error);
    const auto initial = document->SerializedRootSnapshot();
    for (const auto& entity : FindObjectField(initial, "entities")->arrayItems)
        runtime.entities.emplace(ReadSerializedStringField(entity, "id"), entity);
    VansSceneEditService edits(*document);
    runtime.rejectDestroy = true;
    Check(!VansSceneHierarchyService::RemoveSubtree(*document, edits, runtime, rootId) &&
        runtime.entities.size() == 4 && !edits.CanUndo() && JsonOf(document->SerializedRootSnapshot()) == source,
        "Rejected subtree removal changed the runtime, document or history");
    runtime.rejectDestroy = false;
    Check(VansSceneHierarchyService::RemoveSubtree(*document, edits, runtime, rootId).success &&
        runtime.entities.size() == 1 && runtime.entities.count(otherId) &&
        runtime.destroyed == std::vector<std::string>{grandchildId, childId, rootId} &&
        JsonOf(document->SerializedRootSnapshot())["entities"] == Json::array({other}),
        "Subtree delete missed grandchildren, changed unrelated entities or used parent-first teardown");
    runtime.rejectCreate = true;
    Check(!edits.Undo() && edits.CanUndo() && !edits.CanRedo() && runtime.entities.size() == 1,
        "Rejected subtree Undo published authoring state or history");
    runtime.rejectCreate = false;
    Check(edits.Undo().success && runtime.entities.size() == 4 &&
        JsonOf(document->SerializedRootSnapshot()) == source, "Subtree Undo lost original order, local transforms or hierarchy");
    Check(edits.Redo().success && runtime.entities.size() == 1 && runtime.entities.count(otherId),
        "Subtree Redo did not remove the complete runtime batch");
    Check(!VansSceneHierarchyService::RemoveSubtree(*document, edits, runtime, rootId),
        "A missing subtree root created another deletion command");

    // 结构准入必须看到子节点的 Renderer，即使组根只有 Transform。
    Check(edits.Undo().success, "Could not restore the subtree before render-admission checks");
    auto renderChild = child;
    renderChild["components"].push_back({{"id", VansAssetGuid::New().ToString()}, {"type", "ModelRenderer"},
        {"version", 1}, {"enabled", true}, {"data", {{"model", {{"guid", VansAssetGuid::New().ToString()}}}}}});
    auto renderSource = source; renderSource["entities"][3] = renderChild;
    auto renderDocument = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(renderSource), {}, error);
    Check(renderDocument != nullptr, error);
    VansSceneEditService renderEdits(*renderDocument);
    VansAuthoringPublication publication;
    std::size_t candidateSize = 0;
    renderEdits.SetRenderStructurePreparer([&](const SceneDocumentSnapshot& candidate, VansAuthoringPublication pending)
    {
        candidateSize = FindObjectField(candidate.Root(), "entities")->arrayItems.size();
        publication = std::move(pending); return VansSceneAuthoringResult{true, {}};
    });
    const auto queued = VansSceneHierarchyService::RemoveSubtree(*renderDocument, renderEdits, runtime, rootId);
    Check(queued.preparing && publication.current() && candidateSize == 1 && !renderEdits.CanUndo() && runtime.entities.size() == 4,
        "A Transform-only parent bypassed descendant render-resource preparation");
    publication.reject("Injected admission failure");
    Check(JsonOf(renderDocument->SerializedRootSnapshot()) == renderSource && runtime.entities.size() == 4,
        "Failed render admission partially removed the subtree");
    Check(VansSceneHierarchyService::RemoveSubtree(*renderDocument, renderEdits, runtime, rootId).preparing &&
        publication.current() && publication.applyRuntimeStructure(error), "Prepared subtree delete could not retire the runtime batch");
    publication.publish();
    Check(runtime.entities.size() == 1 && renderEdits.CanUndo(), "Prepared subtree deletion did not publish once");
    Check(renderEdits.Undo().preparing && candidateSize == 4 && publication.current() &&
        publication.applyRuntimeStructure(error), "Prepared subtree Undo could not recreate the complete hierarchy");
    publication.publish();
    Check(JsonOf(renderDocument->SerializedRootSnapshot()) == renderSource &&
        JsonOf(runtime.entities.at(childId)) == renderChild, "Prepared Undo lost descendant components or source identity");
    Check(renderEdits.Redo().preparing && candidateSize == 1 && publication.current() &&
        publication.applyRuntimeStructure(error), "Prepared subtree Redo failed");
    publication.publish();
    Check(runtime.entities.size() == 1 && runtime.entities.count(otherId), "Prepared Redo left stale descendants");

    auto anchored = DecodeSerializedValueJson(source["entities"]);
    VansSceneParentReference socket;
    socket.kind = VansSceneParentKind::Socket;
    VansAssetGuid::TryParse(childId, socket.entityGuid);
    socket.animationComponentGuid = VansAssetGuid::New(); socket.anchorGuid = VansAssetGuid::New(); socket.poseCheckpoint = "FinalPose";
    SetSerializedObjectField(anchored.arrayItems[0], "parent", WriteSceneParentReference(socket));
    VansSerializedValue subtree;
    Check(ExtractSceneObjectSubtree(anchored, rootId, subtree, error) && subtree.arrayItems.size() == 3,
        "The shared subtree query skipped an anchored descendant");
    std::cout << "SCENE_SUBTREE_DELETE_PASS depth=3 unrelated=preserved undo=redo=pass runtime_batch=child_first "
        "destroy_failure=undo_failure=admission_failure=atomic prepared_history=pass socket_descendant=included" << std::endl;
}
}

void RunPrefabContractTests()
{
    using namespace Vans;
    CheckSceneEditingSafety();
    CheckPrefabPropertyEditScope();
    CheckHierarchyTransactionsAndPreviewCoverage();
    CheckSubtreeRemovalRuntimeTransactions();
    const auto rootId = VansAssetGuid::New().ToString();
    const auto childId = VansAssetGuid::New().ToString();
    auto root = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, rootId));
    auto child = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, childId));
    root["name"] = "Crate";
    root["components"][0]["data"]["position"] = { 3.0, 4.0, 5.0 };
    child["parent"] = JsonOf(WriteEntityParentReference(rootId));
    const auto scriptId = VansAssetGuid::New().ToString();
    const auto timelineId = VansAssetGuid::New().ToString();
    const auto materialId = VansAssetGuid::New().ToString();
    const auto externalId = VansAssetGuid::New().ToString();
    root["components"].push_back({ { "id", scriptId }, { "type", "Script" }, { "version", 1 },
        { "enabled", false }, { "data", {
            { "internal", { { "domain", "SceneEntity" }, { "guid", childId }, { "entityGuid", childId } } },
            { "external", { { "domain", "SceneEntity" }, { "guid", externalId }, { "entityGuid", externalId } } },
            { "asset", { { "domain", "ProjectAsset" }, { "guid", materialId } } },
            { "ordinaryText", childId }, { "speed", 3.0 } } } });
    root["components"].push_back({ { "id", timelineId }, { "type", "Timeline" }, { "version", 1 },
        { "enabled", true }, { "data", { { "bindingOverrides", Json::array({ {
            { "bindingId", "self" }, { "targetEntity", childId },
            { "targetComponent", child["components"][0]["id"] } } }) } } } });
    Json scene{ { "schemaVersion", VansSceneSchemaVersion }, { "sceneGuid", VansAssetGuid::New().ToString() },
        { "entities", Json::array({ root, child }) } };
    const auto assetId = VansAssetGuid::New();
    VansPrefabExtraction extracted;
    std::string error;
    Check(VansPrefabResolver::Extract(DecodeSerializedValueJson(scene), rootId, assetId, extracted, error), error);
    Check(VansPrefabCodec::Validate(extracted.asset, error), error);
    auto asset = std::make_shared<VansPrefabAsset>(extracted.asset);
    VansPrefabLookup lookup = [&asset, assetId](const std::string& guid)
        -> std::shared_ptr<const VansPrefabAsset> { return guid == assetId.ToString() ? asset : nullptr; };
    VansSerializedValue authoring, resolved;
    Check(VansPrefabResolver::CaptureScene(extracted.scene, lookup, authoring, error), error);
    Check(JsonOf(authoring)["entities"].empty(), "Inherited entities leaked into authoring scene");
    Check(VansPrefabResolver::ResolveScene(authoring, lookup, resolved, error), error);
    Check(JsonOf(resolved)["entities"] == scene["entities"], "Create/connect changed existing scene data or identities");
    Check(JsonOf(VansPrefabCodec::Encode(*asset))["entities"][0]["components"][1]["data"]["external"]["guid"] == "",
        "External scene reference leaked into prefab asset");
    auto instance = VansPrefabResolver::MakeInstance(assetId);
    VansSerializedValue first, second;
    Check(VansPrefabResolver::Instantiate(*asset, instance, first, error), error);
    Check(VansPrefabResolver::Instantiate(*asset, instance, second, error), error);
    Check(JsonOf(first) == JsonOf(second), "Instance identities are not stable");
    const auto a = JsonOf(first);
    const auto rootGuid = a[0]["id"];
    const auto childGuid = a[1]["id"];
    Check(a[0]["components"][1]["data"]["internal"]["guid"] == childGuid, "Internal reference not remapped");
    Check(a[0]["components"][1]["data"]["ordinaryText"] == childId, "Ordinary GUID-looking string was modified");
    Check(a[0]["components"][1]["data"]["asset"]["guid"] == materialId, "Shared asset identity changed");
    Check(a[0]["components"][2]["data"]["bindingOverrides"][0]["targetEntity"] == childGuid, "Timeline entity not remapped");
    Check(a[0]["components"][2]["data"]["bindingOverrides"][0]["targetComponent"] == a[1]["components"][0]["id"],
        "Timeline component not remapped");
    Check(a[1]["parent"]["entityGuid"] == rootGuid, "Parent identity not remapped");
    auto other = VansPrefabResolver::MakeInstance(assetId);
    Check(VansPrefabResolver::Instantiate(*asset, other, second, error), error);
    Check(JsonOf(second)[0]["id"] != rootGuid, "Different instances share object identities");
    auto edited = JsonOf(resolved);
    edited["entities"][0]["components"][1]["data"]["speed"] = 7.0;
    edited["entities"][1]["name"] = "Overridden child";
    Check(VansPrefabResolver::CaptureScene(DecodeSerializedValueJson(edited), lookup, authoring, error), error);
    auto changedAsset = JsonOf(VansPrefabCodec::Encode(*asset));
    changedAsset["entities"][0]["name"] = "Updated template";
    changedAsset["entities"][0]["components"][1]["data"]["speed"] = 9.0;
    Check(VansPrefabCodec::Decode(DecodeSerializedValueJson(changedAsset), *asset, error), error);
    Check(VansPrefabResolver::ResolveScene(authoring, lookup, resolved, error), error);
    const auto updated = JsonOf(resolved);
    Check(updated["entities"][0]["name"] == "Updated template", "Unmodified property did not inherit template change");
    Check(updated["entities"][0]["components"][1]["data"]["speed"] == 7.0, "Template erased instance override");
    Check(updated["entities"][1]["name"] == "Overridden child", "Entity override was lost");
    auto duplicate = JsonOf(authoring);
    duplicate["prefabInstances"].push_back(duplicate["prefabInstances"][0]);
    Check(!VansPrefabResolver::ResolveScene(DecodeSerializedValueJson(duplicate), lookup, resolved, error), "Duplicate instance identity accepted");
    VansPrefabLookup missing = [](const std::string&) -> std::shared_ptr<const VansPrefabAsset> { return {}; };
    Check(!VansPrefabResolver::ResolveScene(authoring, missing, resolved, error), "Missing prefab silently ignored");
    VansPrefabAsset roundTrip;
    Check(VansPrefabCodec::Decode(VansPrefabCodec::Encode(*asset), roundTrip, error), error);
    Check(JsonOf(VansPrefabCodec::Encode(roundTrip)) == JsonOf(VansPrefabCodec::Encode(*asset)), "Prefab codec lost data");
    auto invalidReference = JsonOf(asset->entities);
    invalidReference[0]["components"][2]["data"]["bindingOverrides"][0]["targetEntity"] = rootId;
    Check(!VansPrefabCodec::Validate({asset->rootEntity, DecodeSerializedValueJson(invalidReference)}, error),
        "Prefab accepted a component reference paired with the wrong owner");
    VansSceneData previewScene; previewScene.sceneGuid = VansAssetGuid::New();
    previewScene.settings = VansSceneSchema::MakeDefaultSettings();
    VansSceneContentBuildPlan previewPlan;
    const auto projectContext = VansProjectManager::Get().CaptureSceneProjectContext();
    SceneDiagnostics previewDiagnostics;
    const auto previewSnapshot = VansSceneRuntimeSnapshot::FromResolved(
        DecodeSerializedValueJson(VansSceneSchema::SerializeSceneJson(previewScene)), "PrefabPreview.scene")
        .ValidateForProject(projectContext, previewDiagnostics);
    const bool previewValid = previewSnapshot && VansSceneRuntimeProjection::BuildRuntimeSceneContentPlan(
        *previewSnapshot, projectContext, previewPlan, error);
    Check(previewValid, "Default empty scene is not runtime-loadable: " + error);
    auto healthScene = VansSceneSchema::SerializeSceneJson(previewScene);
    healthScene["entities"].push_back(JsonOf(
        VansSceneEntityFactory::BuildEmptyEntity({}, VansAssetGuid::New().ToString())));
    auto healthDocument = VansSceneDocument::CreateInMemory(
        DecodeSerializedValueJson(healthScene), {}, error);
    Check(healthDocument && healthDocument->IsHealthy(), "Healthy scene fixture failed: " + error);
    VansSceneEditService healthEdits(*healthDocument);
    const auto invalidTypeEdit = healthEdits.Set(
        MakeDocumentPropertyPath(
            DocumentPropertySpace::Scene, "/entities/0/components/0/type"),
        VansSerializedValue::String("UnknownRuntimeComponent"));
    Check(invalidTypeEdit.success && !healthDocument->IsHealthy(),
        "Scene diagnostics stayed healthy after an invalid component edit");
    Check(std::any_of(
        healthDocument->Diagnostics().begin(), healthDocument->Diagnostics().end(),
        [](const SceneDiagnostic& diagnostic)
        {
            return diagnostic.message.find("Unsupported runtime component") != std::string::npos;
        }), "Edited Scene diagnostics did not report the unsupported component");
    Check(healthEdits.Undo().success && healthDocument->IsHealthy(),
        "Undo did not rebuild healthy Scene diagnostics");
    Check(healthEdits.Redo().success && !healthDocument->IsHealthy(),
        "Redo did not rebuild invalid Scene diagnostics");
    Check(healthEdits.Undo().success && healthDocument->IsHealthy(),
        "Final health fixture restore failed");
    // 编辑命令始终保存精简作者数据；Undo/Redo 与磁盘重新打开恢复相同身份。
    auto doc = VansSceneDocument::CreateInMemory(authoring, lookup, error);
    Check(doc != nullptr, error);
    VansSceneEditService edits(*doc);
    const auto before = JsonOf(doc->AuthoringRootSnapshot());
    auto editResult = edits.Set(MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/1/name"), VansSerializedValue::String("Edited in Inspector"));
    Check(editResult.success, editResult.message);
    Check(JsonOf(doc->AuthoringRootSnapshot())["entities"].empty(), "Inspector expanded prefab into scene file");
    Check(edits.Undo().success, "Undo failed");
    Check(JsonOf(doc->AuthoringRootSnapshot()) == before, "Undo did not restore canonical instance");
    Check(edits.Redo().success, "Redo failed");
    auto place = VansPrefabEditService::Place(*doc, edits, assetId.ToString(),
        DecodeSerializedValueJson(Json{{"parent", nullptr}, {"position", {1,2,3}}, {"rotation", {0,0,0,1}}}), {});
    Check(place.success, place.message);
    Check(JsonOf(doc->SerializedRootSnapshot())["entities"].size() == 4, "Second instance not expanded");
    Check(edits.Undo().success && JsonOf(doc->SerializedRootSnapshot())["entities"].size() == 2, "Placement undo failed");
    Check(edits.Redo().success, "Placement redo failed");
    const auto firstRoot = JsonOf(doc->SerializedRootSnapshot())["entities"][0]["id"].get<std::string>();
    Check(VansPrefabEditService::Unpack(*doc, edits, firstRoot).success, "Unpack failed");
    Check(JsonOf(doc->AuthoringRootSnapshot())["entities"].size() == 2, "Unpack lost entities");
    Check(edits.Undo().success && JsonOf(doc->AuthoringRootSnapshot())["entities"].empty(), "Unpack undo lost source association");
    // 新的普通子树不受同场景中其他 Prefab 影响。
    auto mixed = JsonOf(doc->SerializedRootSnapshot());
    const auto independentId = VansAssetGuid::New().ToString();
    mixed["entities"].push_back(JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, independentId)));
    VansPrefabExtraction independent;
    Check(VansPrefabResolver::Extract(DecodeSerializedValueJson(mixed), independentId, VansAssetGuid::New(), independent, error, lookup), error);
    Check(!VansPrefabResolver::Extract(doc->SerializedRootSnapshot(), firstRoot, VansAssetGuid::New(), independent, error, lookup),
        "Existing instance was silently flattened during prefab creation");

    VansSerializedValue duplicated; std::string duplicateRoot;
    Check(VansPrefabResolver::DuplicateSubtree(doc->SerializedRootSnapshot(), lookup, firstRoot, duplicated, duplicateRoot, error), error);
    Check(JsonOf(duplicated)["prefabInstances"].size() == 3, "Duplicate lost prefab source association");
    Check(duplicateRoot != firstRoot, "Duplicate retained the original root identity");
    VansSerializedValue duplicateAuthoring;
    Check(VansPrefabResolver::CaptureScene(duplicated, lookup, duplicateAuthoring, error), error);
    Check(JsonOf(duplicateAuthoring)["entities"].empty(), "Duplicate flattened inherited objects");
    const auto firstRecord = JsonOf(doc->AuthoringRootSnapshot())["prefabInstances"][0];
    VansPrefabAsset applied; VansSerializedValue appliedInstance;
    Check(VansPrefabResolver::Apply(*asset, DecodeSerializedValueJson(firstRecord), applied, appliedInstance, error), error);
    Check(JsonOf(applied.entities)[0]["components"][1]["data"]["speed"] == 7.0, "Apply did not update template property");
    Check(JsonOf(applied.entities)[0]["components"][1]["data"]["external"]["guid"] == "", "Apply leaked external scene binding into source");
    VansSerializedValue appliedObjects;
    Check(VansPrefabResolver::Instantiate(applied, appliedInstance, appliedObjects, error), error);
    Check(JsonOf(appliedObjects)[0]["components"][1]["data"]["external"]["guid"] == externalId, "Apply erased instance external binding");
    // 模板重排后，撤销仍恢复对应对象上的作者覆盖而非数组位置。
    auto rebasedAsset = JsonOf(asset->entities);
    auto added = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, VansAssetGuid::New().ToString()));
    added["parent"] = JsonOf(WriteEntityParentReference(asset->rootEntity));
    rebasedAsset.insert(rebasedAsset.begin() + 1, added);
    const auto previousAsset = asset;
    asset = std::make_shared<VansPrefabAsset>(*asset);
    asset->entities = DecodeSerializedValueJson(rebasedAsset);
    Check(doc->RefreshPrefabView(error), error);
    Check(edits.Undo().success, "Prefab undo failed after template insertion");
    Check(edits.Redo().success, "Prefab redo failed after template insertion");
    asset = previousAsset;
    Check(doc->RefreshPrefabView(error), error);

    struct TestDirectory
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("ForestPrefabContract-" + VansAssetGuid::New().ToString());
        TestDirectory() { std::filesystem::create_directories(path / "Assets"); }
        ~TestDirectory() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } temporary;
    const auto scenePath = temporary.path / "Scene.vscene";
    Check(VansSceneFileStorage::WriteSceneDocument(
        scenePath, JsonOf(doc->AuthoringRootSnapshot()), error), error);
    const auto loaded = VansSceneDocumentLoader::Load(scenePath, lookup);
    Check(static_cast<bool>(loaded), "Saved prefab scene could not reopen");
    Check(JsonOf(loaded.document->SerializedRootSnapshot()) == JsonOf(doc->SerializedRootSnapshot()), "Save/open changed prefab identities or overrides");
    std::string bytes;
    Check(VansFileStorage::ReadAllBytes(scenePath, bytes, error), error);
    Check(Json::parse(bytes)["entities"].empty(), "Scene file contains expanded prefab entities");

    VansScopedIOContext write(VansIODomain::Authoring, "PrefabContract", true);
    const auto transactionTarget = temporary.path / "Atomic.txt";
    Check(VansFileStorage::WriteAtomicBytes(transactionTarget, "before", error), error);
    VansStagedFile file;
    Check(VansFileStorage::StageWriteBytes(transactionTarget, "after", file, error), error);
    {
        VansStagedFileTransaction transaction; transaction.Add(file);
        Check(transaction.PreparePublish(error), error);
        Check(transaction.PreparePublish(error), "Repeated prepare damaged the transaction");
        Check(VansFileStorage::ReadAllBytes(transactionTarget, bytes, error) && bytes == "after", "Prepared file invisible");
        // 不 Commit 模拟后续导入失败，析构必须恢复旧文件。
    }
    Check(VansFileStorage::ReadAllBytes(transactionTarget, bytes, error) && bytes == "before", "Failed save did not roll back disk");
    Check(VansFileStorage::StageWriteBytes(transactionTarget, "overwrite", file, error), error);
    file.requireAbsent = true;
    { VansStagedFileTransaction transaction; transaction.Add(file); Check(!transaction.Publish(error), "New asset overwrote existing file");
      Check(!transaction.PreparePublish(error), "Rolled-back transaction reported successful publication"); }
    Check(VansFileStorage::ReadAllBytes(transactionTarget, bytes, error) && bytes == "before", "Name collision changed existing asset");

    const auto retryPath = temporary.path / "Retry.json";
    Check(VansFileStorage::WriteAtomicBytes(retryPath, "{\"value\":1}", error), error);
    const auto retryOpenDocument = VansAssetDocumentRegistry::Get().GetOrOpen(retryPath);
    Check(retryOpenDocument && retryOpenDocument->sourceDocument.IsLoaded(),
        "Retry fixture document did not open");
    VansAssetDocument& retryDocument = retryOpenDocument->sourceDocument;
    Check(VansAssetDocumentEditService::ReplaceRoot(retryDocument, DecodeSerializedValueJson(Json{{"value",2}})).success,
        "Retry fixture edit failed");
    VansAssetDocumentSaveStage retryStage;
    Check(retryDocument.StageSave(retryStage, error), error);
    {
        VansStagedFileTransaction transaction;
        transaction.Add({retryStage.targetPath, retryStage.temporaryPath, retryStage.requireAbsent});
        Check(transaction.PreparePublish(error), error);
        Check(retryDocument.ObservePublishedSave(retryStage, error), error);
    }
    Check(retryDocument.StageSave(retryStage, error), "Rolled-back save poisoned document fingerprint: " + error);
    {
        VansStagedFileTransaction transaction;
        transaction.Add({retryStage.targetPath, retryStage.temporaryPath, retryStage.requireAbsent});
        Check(transaction.PreparePublish(error), error);
        Check(retryDocument.ObservePublishedSave(retryStage, error), error);
        transaction.Commit(); retryDocument.AdoptObservedSave(retryStage);
    }
    Check(!retryDocument.IsDirty(), "Successful save retry stayed dirty");

    const auto prefabPath = temporary.path / "Assets" / "Template.vprefab";
    Check(VansFileStorage::WriteAtomicBytes(prefabPath, JsonOf(VansPrefabCodec::Encode(*asset)).dump(), error), error);
    VansAssetMeta meta; meta.guid = assetId; meta.importer = "PrefabImporter";
    Check(VansAssetMetaStorage::SaveAtomic(VansAssetMeta::MetaPathFor(prefabPath), meta, error), error);
    VansAssetDatabase database(temporary.path / "Assets");
    Check(database.RegisterOrRefresh(prefabPath, VansAssetOperationPolicy::ReadOnly(), error), error);
    VansAssetObjectRepository repository;
    const auto bootstrap = VansAssetObjectBootstrapper::Publish(database.All(), repository);
    Check(static_cast<bool>(bootstrap), "Prefab asset bootstrap failed");
    Check(repository.ResolveLatest<VansPrefabAsset>(assetId) != nullptr, "Prefab asset was not published as typed memory object");
    {
        VansAssetObjectRepository proofRepository;
        const auto initialAsset = repository.ResolveLatest<VansPrefabAsset>(assetId);
        Check(proofRepository.Publish<VansPrefabAsset>(assetId, VansAssetType::Prefab, 1,
            initialAsset, {}, error).IsValid(), error);
        VansProjectSettings proofSettings;
        std::uint64_t generation = 1;
        const VansSceneProjectContext project{
            temporary.path.string(), generation, proofRepository, proofSettings, nullptr,
            [](VansAssetGuid) { return std::optional<VansAssetRecord>{}; }, {}, &generation
        };
        auto resolvedDocument = VansSceneDocumentLoader::Load(
            scenePath, VansPrefabResolver::FromRepository(proofRepository), project.Identity());
        Check(bool(resolvedDocument), "Repository-backed scene load failed");
        const auto sourceView = resolvedDocument.document->CreateSnapshot();
        const auto snapshot = resolvedDocument.document->CreateRuntimeSnapshot();
        SceneDiagnostics diagnostics;
        const auto first = snapshot.ValidateForProject(project, diagnostics);
        Check(first && &first->Root() == &sourceView.Root(), "Runtime validation rebuilt the current immutable root");

        auto replacement = std::make_shared<VansPrefabAsset>(*initialAsset);
        auto inserted = VansSceneEntityFactory::BuildEmptyEntity({}, VansAssetGuid::New().ToString());
        SetSerializedObjectField(inserted, "parent", WriteEntityParentReference(initialAsset->rootEntity));
        replacement->entities.arrayItems.push_back(std::move(inserted));
        Check(proofRepository.Publish<VansPrefabAsset>(assetId, VansAssetType::Prefab, 2,
            replacement, {}, error).IsValid(), error);
        Check(!first->IsCurrentFor(project), "A published Prefab replacement retained permission to use the old expansion");
        const auto rebuilt = snapshot.ValidateForProject(project, diagnostics);
        Check(rebuilt && &rebuilt->Root() != &first->Root() &&
            JsonOf(rebuilt->Root()).at("entities").size() > JsonOf(first->Root()).at("entities").size(),
            "Stale runtime snapshot did not resolve the new Prefab hierarchy from authoring");

        auto derived = rebuilt->Root();
        SetSerializedObjectField(derived, "schemaVersion", VansSerializedValue::Int(0));
        Check(!VansSceneRuntimeSnapshot::FromResolved(std::move(derived), scenePath)
            .ValidateForProject(project, diagnostics) && !diagnostics.empty(),
            "Modified preview input inherited the original root's validation");
        ++generation;
        Check(!snapshot.ValidateForProject(project, diagnostics) && !rebuilt->IsCurrentFor(project),
            "Retired project session accepted a previously validated snapshot");
        std::cout << "RUNTIME_SCENE_SNAPSHOT_PASS currentRootReused=1 prefabReplaced=1 derivedRejected=1 staleProjectRejected=1\n";
    }
    // 复合 Apply 同时恢复源资产和实例，不能在两个互不协调的撤销栈中拆开。
    auto sourceDocument = VansAssetDocumentRegistry::Get().GetOrOpen(prefabPath);
    Check(sourceDocument && sourceDocument->sourceDocument.IsLoaded(), "Prefab document registry open failed");
    VansAssetDocumentRegistry::Get().SetWorkingCopyPublisher([&asset](const VansOpenAssetDocument& source, std::string& why)
    {
        auto replacement = std::make_shared<VansPrefabAsset>();
        if (!VansPrefabCodec::Decode(source.sourceDocument.SerializedRootSnapshot(), *replacement, why))
            return false;
        asset = std::move(replacement);
        return true;
    });
    auto appliedScene = JsonOf(doc->AuthoringRootSnapshot());
    appliedScene["prefabInstances"][0] = JsonOf(appliedInstance);
    auto applyResult = edits.ApplyPrefab(sourceDocument, VansPrefabCodec::Encode(applied), DecodeSerializedValueJson(appliedScene));
    Check(applyResult.success, applyResult.message);
    Check(sourceDocument->sourceDocument.IsDirty(), "Apply did not mark template dirty");
    Check(edits.Undo().success && !sourceDocument->sourceDocument.IsDirty(), "Apply undo did not restore template saved state");
    Check(edits.Redo().success && sourceDocument->sourceDocument.IsDirty(), "Apply redo failed");
    Check(edits.Undo().success, "Apply final undo failed");
    VansAssetDocumentRegistry::Get().ClearWorkingCopyPublisher();
    VansAssetDocumentRegistry::Get().Clear();

    // 动态模板的默认模型必须参与依赖收集，即使场景里没有实例。
    VansPrefabAsset dependencyPrefab;
    const auto dependencyModel = VansAssetGuid::New();
    auto dependencyEntity = JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, VansAssetGuid::New().ToString()));
    auto renderer = VansSceneSchema::MakeModelRenderer(dependencyModel);
    dependencyEntity["components"].push_back({{"id", renderer.id.ToString()}, {"type", renderer.type}, {"version", renderer.version}, {"enabled", renderer.enabled}, {"data", JsonOf(renderer.data)}});
    dependencyPrefab.rootEntity = dependencyEntity["id"];
    dependencyPrefab.entities = DecodeSerializedValueJson(Json::array({dependencyEntity}));
    Check(repository.Publish<VansPrefabAsset>(assetId, VansAssetType::Prefab, 987,
        std::make_shared<const VansPrefabAsset>(dependencyPrefab), {}, error).IsValid(), error);
    Check(repository.PublishView<VansAssetMeta>(assetId, VansAssetType::Prefab, 987,
        std::make_shared<const VansAssetMeta>(meta), error).IsValid(), error);
    VansSceneData emptyScene; emptyScene.sceneGuid = VansAssetGuid::New();
    auto dependencyScene = VansSceneSchema::SerializeSceneJson(emptyScene);
    dependencyScene["prefabAssets"] = Json::array({assetId.ToString()});
    const auto dependencies = VansSceneAssetDependencyBuilder::BuildResourcePlan(database,
        DecodeSerializedValueJson(dependencyScene), scenePath, {}, repository);
    Check(dependencies.requiredModels.count(dependencyModel.ToString()) == 1, "Dynamic prefab default model missing from dependency closure");
    Check(!dependencies.success, "Missing prefab model silently accepted by resource collection");
    Check(std::any_of(dependencies.errors.begin(), dependencies.errors.end(), [&](const auto& text) { return text.find(dependencyModel.ToString()) != std::string::npos; }),
        "Dependency error did not identify the missing template model");
    dependencyScene["prefabAssets"] = Json::array({VansAssetGuid::New().ToString()});
    Check(!VansSceneAssetDependencyBuilder::BuildResourcePlan(database, DecodeSerializedValueJson(dependencyScene), scenePath, {}, repository).success,
        "Missing declared dynamic prefab silently omitted from package");
    auto unknown = dependencyPrefab.entities;
    unknown.arrayItems[0].objectFields.push_back({"opaque", VansSerializedValue::String("retained")});
    auto unknownJson = JsonOf(unknown); unknownJson[0]["components"][1]["type"] = "UnknownPrefabComponent";
    Check(!VansSceneSchema::ValidateEntityComponents(DecodeSerializedValueJson(unknownJson)).empty(),
        "Unsupported prefab component silently omitted from runtime");

    // 包内只保留缓存及索引路径，移除作者文件后依然能加载模板。
    const auto cache = temporary.path / "Cache"; std::filesystem::create_directories(cache);
    const auto cachedSource = cache / "Template.asset";
    const auto cachedMeta = cache / "Template.meta";
    std::filesystem::copy_file(prefabPath, cachedSource);
    std::filesystem::copy_file(VansAssetMeta::MetaPathFor(prefabPath), cachedMeta);
    auto packagedRecord = *database.Find(assetId);
    packagedRecord.sourcePath = cachedSource; packagedRecord.metaPath = cachedMeta; packagedRecord.authoringPath.clear();
    std::filesystem::remove(prefabPath); std::filesystem::remove(VansAssetMeta::MetaPathFor(prefabPath));
    VansAssetObjectRepository packagedRepository;
    Check(static_cast<bool>(VansAssetObjectBootstrapper::Publish({packagedRecord}, packagedRepository)), "Prefab cache requires an authoring source file");
    Check(static_cast<bool>(VansSceneDocumentLoader::Load(scenePath, VansPrefabResolver::FromRepository(packagedRepository))),
        "Packaged prefab scene failed after removing source asset files");

    // 使用真实编辑器 API 验证拖拽背后的资产创建、导入和复合保存入口。
    const auto projectPath = temporary.path / "EditorProject";
    std::filesystem::create_directories(projectPath / "Assets");
    VansProjectConfig configuration; configuration.SetDefaults("Prefab Editor Contract");
    Check(configuration.SaveToFile((projectPath / "ForestProject.json").string()), "Fixture project save failed");
    VansProjectOpenRequest openRequest; openRequest.m_ProjectRootPath = projectPath.string();
    openRequest.m_Options.m_UpdateRecentProjects = false; openRequest.m_Options.m_LoadProjectSettings = false;
    Check(VansProjectManager::Get().OpenProject(openRequest).m_Opened, "Fixture project open failed");
    struct ProjectScope
    {
        ~ProjectScope()
        {
            VansAssetDocumentRegistry::Get().ClearWorkingCopyPublisher();
            VansAssetDocumentRegistry::Get().Clear();
            VansAssetDocumentEditService::ClearAllHistories();
            VansProjectManager::Get().CloseProject();
        }
    } projectScope;
    EditorAPI::EngineAPIImpl api;
    VansAssetDocumentRegistry::Get().SetWorkingCopyPublisher([&](const VansOpenAssetDocument& document, std::string& why)
    {
        EditorAPI::AssetWorkingCopyPublishRequest request;
        request.sourcePath = document.sourcePath.string(); request.sourceLoaded = true; request.metaLoaded = true;
        request.sourceCanonicalJson = JsonOf(document.sourceDocument.SerializedRootSnapshot()).dump();
        request.metaCanonicalJson = JsonOf(document.metaDocument.SerializedRootSnapshot()).dump();
        const auto published = api.PublishAssetWorkingCopy(request); why = published.message; return published.success;
    });
    VansSceneData editorData; editorData.sceneGuid = VansAssetGuid::New(); editorData.settings = VansSceneSchema::MakeDefaultSettings();
    auto editorScene = VansSceneSchema::SerializeSceneJson(editorData);
    const auto editorRoot = VansAssetGuid::New().ToString();
    editorScene["entities"].push_back(JsonOf(VansSceneEntityFactory::BuildEmptyEntity({}, editorRoot)));
    editorScene["entities"][0]["name"] = "Editor Crate";
    auto editorDocument = VansSceneDocument::CreateInMemory(DecodeSerializedValueJson(editorScene), VansPrefabEditService::Lookup(api), error);
    Check(editorDocument != nullptr, error);
    const auto editorScenePath = projectPath / "MainScene.json";
    Check(VansSceneFileStorage::WriteSceneDocument(
        editorScenePath, JsonOf(editorDocument->AuthoringRootSnapshot()), error), error);
    auto loadedEditorDocument = VansSceneDocumentLoader::Load(
        editorScenePath, VansPrefabEditService::Lookup(api));
    Check(bool(loadedEditorDocument), "Editor fixture scene failed to reopen");
    editorDocument = std::move(loadedEditorDocument.document);
    VansSceneEditService editorEdits(*editorDocument);
    std::filesystem::path createdPath;
    const auto created = VansPrefabEditService::Create(api, *editorDocument, editorEdits, editorRoot, projectPath / "Assets", createdPath);
    Check(created.success, "Real editor prefab creation failed: " + created.message);
    Check(std::filesystem::is_regular_file(createdPath) && std::filesystem::is_regular_file(VansAssetMeta::MetaPathFor(createdPath)),
        "Create did not publish prefab and metadata together");
    Check(JsonOf(editorDocument->SerializedRootSnapshot())["entities"] == editorScene["entities"], "Create changed the original scene objects");
    Check(editorEdits.Undo().success && JsonOf(editorDocument->AuthoringRootSnapshot())["entities"].size() == 1,
        "Creation undo did not disconnect the scene subtree");
    Check(editorEdits.Redo().success, "Creation redo failed");
    Check(editorEdits.Set(MakeDocumentPropertyPath(DocumentPropertySpace::Scene, "/entities/0/name"), VansSerializedValue::String("Applied Crate")).success,
        "Editor instance edit failed");
    const auto apply = VansPrefabEditService::Apply(api, *editorDocument, editorEdits, editorRoot);
    Check(apply.success, "Real editor Apply failed: " + apply.message);
    std::string beforeAsset, beforeScene;
    Check(VansFileStorage::ReadAllBytes(createdPath, beforeAsset, error), error);
    Check(VansFileStorage::ReadAllBytes(editorScenePath, beforeScene, error), error);
    const auto beforeWriteTime = std::filesystem::last_write_time(editorScenePath);
    Check(VansFileStorage::WriteAtomicBytes(editorScenePath, beforeScene + "\n", error), error);
    Check(!VansEditorAssetSaveService::Get().SaveSceneAndOwnedAssets(api, editorDocument.get()), "Compound save ignored a scene conflict");
    Check(VansFileStorage::ReadAllBytes(createdPath, bytes, error) && bytes == beforeAsset, "Failed scene save partially saved its applied template");
    Check(VansFileStorage::WriteAtomicBytes(editorScenePath, beforeScene, error), error);
    std::filesystem::last_write_time(editorScenePath, beforeWriteTime);
    const auto editorSave = VansEditorAssetSaveService::Get().SaveSceneAndOwnedAssets(api, editorDocument.get());
    Check(static_cast<bool>(editorSave), "Compound save failed: " + editorSave.message);
    const auto reopened = VansSceneDocumentLoader::Load(editorScenePath, VansPrefabEditService::Lookup(api));
    Check(reopened && JsonOf(reopened.document->SerializedRootSnapshot())["entities"][0]["name"] == "Applied Crate",
        "Compound save/open lost the applied source value");
    Check(!editorDocument->IsDirty() && !VansAssetDocumentRegistry::Get().HasDirtyDocuments(), "Compound save did not adopt all saved states");

    const auto instanceState = VansPrefabEditService::InspectInstance(*editorDocument, editorRoot);
    Check(instanceState.isInstanceRoot && !instanceState.hasOverrides,
        "An applied instance still advertises overrides");
    const auto cleanState = editorDocument->CurrentStateId();
    const auto historyRevision = VansAuthoringHistory::CurrentRevision();
    int previewRefreshes = 0;
    editorEdits.SetPrefabPreviewRefresh([&] { ++previewRefreshes; return true; });
    SceneEditLifecycleHooks emptyRevertHooks;
    emptyRevertHooks.afterExecute = [&](const VansSceneDocument&) { ++previewRefreshes; return true; };
    Check(!VansPrefabEditService::Apply(api, *editorDocument, editorEdits, editorRoot) &&
        !VansPrefabEditService::Revert(*editorDocument, editorEdits, editorRoot, std::move(emptyRevertHooks)) &&
        editorDocument->CurrentStateId() == cleanState && previewRefreshes == 0 &&
        VansAuthoringHistory::CurrentRevision() == historyRevision &&
        !editorDocument->IsDirty() && !VansAssetDocumentRegistry::Get().HasDirtyDocuments(),
        "Empty Prefab Apply or Revert dirtied a document, added history or rebuilt preview");
    std::cout << "PREFAB_EMPTY_OVERRIDE_ACTIONS_PASS clean_scene clean_asset stable_history no_preview_reload\n";

    const std::filesystem::path engineRoot =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
    std::ifstream prefabSourceFile(
        engineRoot / "Source" / "EngineCore" / "SceneCore" / "Prefab" / "VansPrefabAsset.cpp",
        std::ios::binary);
    const std::string prefabSource{
        std::istreambuf_iterator<char>(prefabSourceFile),
        std::istreambuf_iterator<char>() };
    const std::size_t instantiateBegin = prefabSource.find(
        "VansSerializedValue InstantiateValidatedPrefab(");
    const std::size_t resolveBegin = prefabSource.find(
        "bool VansPrefabResolver::ResolveScene(", instantiateBegin);
    const std::size_t captureBegin = prefabSource.find(
        "bool VansPrefabResolver::CaptureScene(", resolveBegin);
    Check(instantiateBegin != std::string::npos && resolveBegin != std::string::npos &&
        captureBegin != std::string::npos,
        "Prefab runtime resolution source boundaries are unavailable");
    const std::string instantiateSource = prefabSource.substr(
        instantiateBegin, resolveBegin - instantiateBegin);
    const std::string resolveSource = prefabSource.substr(
        resolveBegin, captureBegin - resolveBegin);
    Check(instantiateSource.find("LocalSerializedEntities") != std::string::npos &&
        instantiateSource.find("CompleteSerializedIdentityMap") != std::string::npos &&
        instantiateSource.find("ToJson(") == std::string::npos &&
        instantiateSource.find("DecodeSerializedValueJson") == std::string::npos &&
        resolveSource.find("sceneEntities->arrayItems.insert") != std::string::npos &&
        resolveSource.find("ToJson(objects)") == std::string::npos &&
        resolveSource.find("DecodeSerializedValueJson(record)") == std::string::npos,
        "Prefab runtime resolution restored repeated JSON tree conversions");
    std::cout << "PREFAB_CONTRACT_PASS identity references timeline external-binding overrides roundtrip edit undo redo save reopen unpack transaction bootstrap apply duplicate dynamic-dependencies packaged-source-removal editor-create-import compound-save-conflict runtime-resolution=serialized-value\n";
}
