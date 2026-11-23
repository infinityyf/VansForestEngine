#include "EditorScenePreviewFixture.h"
#include "AnimationScenePreviewContractTests.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansCamera.h"
#include "../EngineCore/RenderCore/VansRenderSystem.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimatorIO.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/RuntimeCore/VansRuntimeServices.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include "../EngineCore/AudioCore/VansAudioMixConfig.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/VansTimer.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace VansGraphics;
using namespace Vans::EditorAPI;

void Check(bool value, const std::string& error)
{
    if (!value) throw std::runtime_error(error);
}

using VansTests::ScenePreviewFixture;

void SubmitPreviewFrame(ScenePreviewFixture& fixture, const char* stage)
{
    VansTimer::Update();
    Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
        fixture.renderer.WaitForIdle(), "Actual Editor preview frame submission failed");
    std::cout << "[ScenePreviewGPU] FRAME_SUBMITTED stage=" << stage << '\n';
}

struct PreviewSession
{
    EngineAPIImpl& api;
    std::uint64_t id;
    ~PreviewSession() { if (id) api.DestroyAnimationPreview(id); }
};

void CheckDependencyPlan(ScenePreviewFixture& fixture, const nlohmann::json& root)
{
    struct Actor { VansAnimationNode* node; std::string entity, component; };
    std::vector<Actor> actors;
    VansScriptObject* targetObject = nullptr;
    std::string targetGuid;
    for (const auto& entity : root.at("entities"))
    {
        const auto guid = entity.at("id").get<std::string>();
        auto* object = fixture.scene.FindObjectByGuid(guid);
        if (!object) continue;
        auto* animation = object->GetComponent<VansScriptAnimationComponent>();
        if (animation && animation->m_AnimNode && animation->m_AnimNode->GetController() &&
            animation->m_AnimNode->GetSkeleton().bones.size() > 16 &&
            fixture.scene.GetAnimationTargetDependencies(*animation->m_AnimNode).empty())
        {
            for (const auto& component : entity.at("components"))
                if (component.at("type") == "Animation")
                    actors.push_back({animation->m_AnimNode, guid, component.at("id").get<std::string>()});
        }
        else if (!animation && !targetObject && fixture.scene.GetParentTransformID(object->m_TransformID) == UINT32_MAX)
        { targetObject = object; targetGuid = guid; }
    }
    Check(actors.size() >= 2 && targetObject, "Dependency fixture requires two independent skeletons and an unparented target");
    auto& source = actors[0];
    auto& consumer = actors[1];
    struct Restore
    {
        VansScene& scene;
        VansAnimationNode& node;
        std::vector<VansAnimationTargetBinding> bindings;
        std::uint32_t transform;
        Vans::VansTransform world;
        ~Restore()
        {
            scene.EndExternalAnimationEvaluation(&node);
            node.SetTargetBindings(std::move(bindings));
            scene.ClearTransformParentID(transform);
            Vans::VansTransformStore::Write(transform, world);
            Vans::VansTransformStore::MarkDirty(transform);
        }
    } restore{fixture.scene, *consumer.node, consumer.node->GetTargetBindings(), targetObject->m_TransformID,
        Vans::VansTransformStore::Read(targetObject->m_TransformID)};
    Check(fixture.scene.BeginExternalAnimationEvaluation(consumer.node), "Cannot reserve dependency fixture consumer");
    const auto bindSource = [&]
    {
        Vans::VansSceneParentReference parent;
        parent.kind = Vans::VansSceneParentKind::Bone;
        Check(Vans::VansEntityGuid::TryParse(source.entity, parent.entityGuid) &&
            Vans::VansComponentGuid::TryParse(source.component, parent.animationComponentGuid) &&
            Vans::VansAssetGuid::TryParse(source.node->GetSkeleton().bones.at(0).guid, parent.anchorGuid),
            "Dependency fixture anchor identities are invalid");
        Check(fixture.scene.SetTransformAnchorReference(targetObject->m_TransformID, source.node->GetTransformID(),
            parent, Vans::VansTransformReparentMode::Snap), "Dependency fixture could not bind its bone target");
    };
    bindSource();
    consumer.node->SetTargetBindings({{"dependency-contract", targetGuid}});
    for (int frame = 0; frame < 4; ++frame)
    {
        const auto revision = source.node->GetFinalPoseView().revision;
        Check(fixture.scene.EvaluateExternalAnimationStep(consumer.node, 1.f/60), "Layered dependency evaluation failed");
        Check(source.node->GetFinalPoseView().revision != revision, "Cached order stopped evaluating the source skeleton");
        const auto& targets = consumer.node->GetController()->GetAnimationExternalInput().targets;
        Check(targets.size() == 1 && targets[0].valid && targets[0].space == VansAnimationTargetSpace::World &&
            glm::length(targets[0].positionWorld - Vans::VansTransformStore::Read(targetObject->m_TransformID).m_Position) < .001f,
            "Consumer did not receive this frame's resolved source pose");
    }
    const auto noSource = [&]
    {
        const auto revision = source.node->GetFinalPoseView().revision;
        Check(fixture.scene.EvaluateExternalAnimationStep(consumer.node, 1.f/60), "Independent evaluation failed");
        Check(source.node->GetFinalPoseView().revision == revision, "Removed dependency still evaluated its source");
    };
    consumer.node->SetTargetBindings({{"dependency-contract", consumer.entity}});
    noSource(); // Binding changed without changing TransformGraph topology.
    consumer.node->SetTargetBindings({{"dependency-contract", targetGuid}});
    Check(fixture.scene.EvaluateExternalAnimationStep(consumer.node, 1.f/60), "Restored dependency was not evaluated");
    fixture.scene.ClearTransformParentID(targetObject->m_TransformID);
    noSource(); // Same target identity, changed hierarchy.
    bindSource();
    const auto revision = source.node->GetFinalPoseView().revision;
    Check(fixture.scene.EvaluateExternalAnimationStep(consumer.node, 1.f/60) &&
        source.node->GetFinalPoseView().revision != revision, "Rebound dependency reused a stale execution plan");
    std::cout << "ANIMATION_DEPENDENCY_PLAN_PASS live_pose=binding_change=detach=rebind\n";
}

bool CheckPreviewTarget(ScenePreviewFixture& fixture, const nlohmann::json& entity,
    const nlohmann::json& component)
{
    auto* object = fixture.scene.FindObjectByName(entity.at("name").get<std::string>());
    auto* animationComponent = object ? object->GetComponent<VansScriptAnimationComponent>() : nullptr;
    auto* node = animationComponent ? animationComponent->m_AnimNode : nullptr;
    Check(node && node->GetCharacterMotionController(), "Scene animation component was not assembled");
    const bool retarget = node->IsRetargetEnabled();
    const auto& data = component.at("data");
    const auto& animator = retarget ? data.at("retarget").at("source_animator") : data.at("animator");
    AnimationPreviewCreateRequest request;
    request.targetKind = AnimationPreviewTargetKind::SceneAnimationComponent;
    request.entityGuid = entity.at("id").get<std::string>();
    request.animationComponentGuid = component.at("id").get<std::string>();
    request.animatorAssetGuid = animator.at("guid").get<std::string>();
    auto* original = node->GetCharacterMotionController();
    auto* target = node->GetController();
    const auto targetParameters = target->GetParameters();
    const auto targetPostProcess = [&]
    {
        nlohmann::json graph;
        if (const auto definition = target->CloneTargetPostProcessGraph())
            definition->SerializeToJsonObject(graph);
        return graph;
    };
    const auto originalPostProcess = retarget ? targetPostProcess() : nlohmann::json{};
    const auto checkRetargetDefinition = [&]
    {
        if (!retarget) return;
        Check(targetPostProcess() == originalPostProcess, "Source update replaced the Retarget target post-process graph");
        const auto& parameters = target->GetParameters();
        for (const auto& [name, parameter] : targetParameters)
        {
            const auto found = parameters.find(name);
            Check(found != parameters.end() && found->second.type == parameter.type,
                "Source update replaced the Retarget target parameter " + name);
        }
    };
    const auto originalState = node->GetState();
    const auto originalSpeed = node->GetSpeed();
    const auto renderNodes = fixture.scene.GetAnimationRenderNodes(node);
    const auto checkRestored = [&]
    {
        Check(node->GetCharacterMotionController() == original && node->GetController() == target &&
            node->GetState() == originalState && node->GetSpeed() == originalSpeed,
            "Preview did not restore original Controller/playback state");
        Check(fixture.scene.GetAnimationRenderNodes(node) == renderNodes, "Preview replaced the Render association");
        Check(fixture.scene.BeginExternalAnimationEvaluation(node), "Preview retained its external owner");
        fixture.scene.EndExternalAnimationEvaluation(node);
        checkRetargetDefinition();
    };
    const auto created = fixture.api.CreateAnimationPreview(request);
    PreviewSession session{fixture.api, created.sessionId};
    if (!created.success)
    {
        Check(!created.sessionId, "Failed Preview published a session ID");
        checkRestored();
        std::cout << "[ScenePreviewGPU] CREATE_REJECTED ownership=unchanged target=" << entity.at("name") << '\n';
        Check(false, created.message);
    }
    Check(node->GetCharacterMotionController() != original, "Preview did not replace its Controller");
    Check(!retarget || node->GetController() == target, "Retarget preview replaced the target Controller");
    Check(created.retargetTargetAnimatorGuid == (retarget ? node->GetAnimatorAssetGuid() : std::string{}),
        "Preview did not identify the Scene's actual target Animator");
    Check(fixture.scene.GetAnimationRenderNodes(node) == renderNodes, "Preview replaced the Render association");
    auto* preview = node->GetCharacterMotionController();
    const auto duplicate = fixture.api.CreateAnimationPreview(request);
    PreviewSession duplicateSession{fixture.api, duplicate.sessionId};
    Check(!duplicate.success && !duplicate.sessionId && node->GetCharacterMotionController() == preview,
        "Duplicate Preview changed the active session");
    Check(!fixture.scene.BeginExternalAnimationEvaluation(node), "Preview failed to reserve external evaluation");
    fixture.api.TickAnimationPreview(session.id, 1.0f / 60.0f);
    SubmitPreviewFrame(fixture, "active-preview");
    auto snapshot = fixture.api.GetAnimationPreviewSnapshot(session.id);
    Check(snapshot.available && snapshot.compiled && snapshot.sceneTarget && !snapshot.bones.empty(),
        "Real preview evaluation did not publish a pose snapshot");

    // 使用当前内存资产更新定义；既有项目源文件保持只读。
    Vans::VansAssetGuid guid;
    Check(Vans::VansAssetGuid::TryParse(request.animatorAssetGuid, guid), "Invalid scene Animator identity");
    const auto asset = fixture.project.GetAssetObjectRepository().ResolveLatest<AnimatorAssetData>(guid);
    Check(bool(asset), "Scene Animator is missing from its repository");
    nlohmann::json definition;
    std::string error;
    Check(VansAnimatorIO::SerializeToJsonObject(*asset, definition, error), error);
    AnimationPreviewDefinitionUpdate update;
    update.sessionId = session.id;
    update.revision = 1;
    update.canonicalJson = definition.dump();
    const auto updated = fixture.api.UpdateAnimationPreviewDefinition(update);
    Check(updated.success && updated.displayedRevision == 1, "Preview definition update failed: " + updated.message);
    Check(node->GetCharacterMotionController() != preview, "Preview definition update did not exchange its Controller");
    Check(!retarget || node->GetController() == target, "Definition update changed the Retarget target Controller");
    checkRetargetDefinition();
    preview = node->GetCharacterMotionController();
    update.revision = 2;
    update.canonicalJson = "{";
    const auto rejected = fixture.api.UpdateAnimationPreviewDefinition(update);
    Check(!rejected.success && rejected.acceptedRevision == 2 && rejected.displayedRevision == 1 &&
        node->GetCharacterMotionController() == preview, "Invalid definition replaced the last valid Controller");
    fixture.api.TickAnimationPreview(session.id, 1.0f / 60.0f);
    snapshot = fixture.api.GetAnimationPreviewSnapshot(session.id);
    Check(snapshot.available && snapshot.compiled && snapshot.displayedRevision == 1 && !snapshot.bones.empty(),
        "Invalid definition prevented evaluation of the retained Controller");
    std::size_t overlayMasks = 0;
    auto fullBodyDefinition = definition;
    for (auto& layer : fullBodyDefinition.at("layers"))
    {
        if (layer.at("kind") != "overlay") continue;
        layer.at("mask") = {{"guid", ""}, {"pathHint", ""}};
        ++overlayMasks;
    }
    if (overlayMasks)
    {
        update.revision = 3;
        update.canonicalJson = fullBodyDefinition.dump();
        const auto fullBody = fixture.api.UpdateAnimationPreviewDefinition(update);
        Check(fullBody.success && fullBody.displayedRevision == 3,
            "Empty Overlay mask did not compile as full-body: " + fullBody.message);
        preview = node->GetCharacterMotionController();
        for (const std::string badMask : {"invalid-mask-guid", "918c0019-3954-45b0-8831-1effa27b6ac9"})
        {
            auto invalidMaskDefinition = fullBodyDefinition;
            for (auto& layer : invalidMaskDefinition.at("layers"))
                if (layer.at("kind") == "overlay") layer.at("mask").at("guid") = badMask;
            ++update.revision;
            update.canonicalJson = invalidMaskDefinition.dump();
            const auto invalidMask = fixture.api.UpdateAnimationPreviewDefinition(update);
            Check(!invalidMask.success && invalidMask.displayedRevision == 3 &&
                node->GetCharacterMotionController() == preview,
                "Explicit invalid/missing Overlay mask replaced the last valid Controller");
        }
        ++update.revision;
        update.canonicalJson = definition.dump();
        const auto recovered = fixture.api.UpdateAnimationPreviewDefinition(update);
        Check(recovered.success && recovered.displayedRevision == update.revision,
            "Original Overlay masks did not recover after rejected updates: " + recovered.message);
        fixture.api.TickAnimationPreview(session.id, 1.0f / 60.0f);
        snapshot = fixture.api.GetAnimationPreviewSnapshot(session.id);
        Check(snapshot.available && snapshot.compiled && !snapshot.bones.empty(),
            "Recovered Overlay masks did not produce a pose");
        Check(!retarget || node->GetController() == target,
            "Overlay mask changes replaced the Retarget target Controller");
        std::cout << "[ScenePreviewGPU] MASK_PASS overlays=" << overlayMasks
            << " empty=full_body explicit_invalid=reject explicit_missing=reject recovery=actual\n";
    }
    fixture.api.DestroyAnimationPreview(session.id);
    Check(!fixture.api.GetAnimationPreviewSnapshot(session.id).available, "Destroyed Preview still published a snapshot");
    session.id = 0;
    checkRestored();
    SubmitPreviewFrame(fixture, "restored-controller");
    if (!retarget)
    {
        // 仅替换运行时 Rig 身份，触发 Controller 已交换之后的真实作者会话失败。
        // 用公开运行时输入注入故障，不添加生产测试开关或修改项目资产。
        const std::string missingRig = "c5b742c9-fb73-4a42-b4dd-1964051dc803";
        Vans::VansAssetGuid missingGuid;
        Check(Vans::VansAssetGuid::TryParse(missingRig, missingGuid) &&
            !fixture.project.FindAssetRecord(missingGuid), "Fault Rig unexpectedly exists in this project");
        struct RestoreRigIdentity
        {
            VansAnimationNode& node;
            std::string guid;
            ~RestoreRigIdentity() { if (auto* controller = node.GetController()) controller->SetAnimationRigAssetGuid(guid); }
        } restoreRig{*node, target->GetAnimationRigAssetGuid()};
        target->SetAnimationRigAssetGuid(missingRig);
        const auto failedCreate = fixture.api.CreateAnimationPreview(request);
        PreviewSession failedSession{fixture.api, failedCreate.sessionId};
        Check(!failedCreate.success && !failedCreate.sessionId &&
            failedCreate.message.find("Scene target Animation Rig is unavailable for Socket authoring:") == 0,
            "Fault did not reach post-exchange Rig authoring rejection: " + failedCreate.message);
        checkRestored();
        std::cout << "[ScenePreviewGPU] POST_EXCHANGE_ROLLBACK_PASS target=" << entity.at("name") << '\n';
    }
    std::cout << "[ScenePreviewGPU] TARGET_PASS target=" << entity.at("name")
        << " retarget=" << retarget << " create_tick_update_reject_destroy=actual ownership=restored\n";
    return retarget;
}
}

void TestAnimationScenePreviewGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Check(!Vans::VansProjectManager::Get().IsProjectLoaded(), "Scene preview fixture requires an unopened project");
    ScenePreviewFixture fixture(device);
    const auto root = fixture.Load(projectRoot, {}, true);
    SubmitPreviewFrame(fixture, "baseline");
    std::size_t direct = 0, retargeted = 0, failed = 0;
    for (const auto& entity : root.at("entities"))
    {
        for (const auto& component : entity.at("components"))
        {
            if (component.at("type") != "Animation") continue;
            try
            {
                if (CheckPreviewTarget(fixture, entity, component)) ++retargeted; else ++direct;
            }
            catch (const std::exception& error)
            {
                ++failed;
                std::cerr << "[ScenePreviewGPU] TARGET_FAIL target=" << entity.at("name") << ": " << error.what() << '\n';
            }
        }
    }
    std::cout << "[ScenePreviewGPU] SUMMARY direct_pass=" << direct << " retarget_pass=" << retargeted
        << " failed=" << failed << '\n';
    Check(failed == 0, "Actual scene Preview contract failed; see individual target diagnostics");
    Check(direct > 0 && retargeted > 0, "Fixture project must contain direct and retargeted animation targets");
    std::cout << "ANIMATION_SCENE_PREVIEW_GPU_PASS direct=" << direct << " retarget=" << retargeted
        << " ready=actual create_tick_destroy=actual ownership=restored\n";
}

void TestAnimationDependencyPlanGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Check(!Vans::VansProjectManager::Get().IsProjectLoaded(), "Dependency fixture requires an unopened project");
    ScenePreviewFixture fixture(device);
    const auto root = fixture.Load(projectRoot);
    CheckDependencyPlan(fixture, root);
}
