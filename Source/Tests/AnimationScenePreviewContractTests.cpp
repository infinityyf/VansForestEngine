#include "EditorScenePreviewFixture.h"
#include "AnimationScenePreviewContractTests.h"
#include "../EngineCore/EngineAPILayer/Private/EngineAPIImpl.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VansCamera.h"
#include "../EngineCore/RenderCore/VansRenderSystem.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/Animation/VansAnimationRenderBinding.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimatorIO.h"
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/RuntimeCore/VansRuntimeServices.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include "../EngineCore/AudioCore/VansAudioMixConfig.h"
#include "../EngineCore/AudioCore/VansAudioVoice.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "VansReplayTestClock.h"
#include "../EngineCore/RenderCore/VansSceneRuntimeFramePort.h"
#include "../EngineCore/RuntimeCore/VansRuntimeFrameScheduler.h"
#include <AL/al.h>
#include <chrono>
#include <thread>

#include <nlohmann/json.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace
{
using namespace VansGraphics;
using namespace Vans::EditorAPI;

void Check(bool value, const std::string& error)
{
    if (!value) throw std::runtime_error(error);
}

using VansTests::ScenePreviewFixture;

__declspec(noinline) void SubmitPreviewFrame(ScenePreviewFixture& fixture, const char* stage)
{
    VansTimer::Update();
    Check(fixture.renderer.BeginFrame(fixture.camera) && bool(fixture.renderer.SubmitFrame()) &&
        fixture.renderer.WaitForIdle(), "Actual Editor preview frame submission failed");
    std::cout << "[ScenePreviewGPU] FRAME_SUBMITTED stage=" << stage << '\n';
}

struct SkinDescriptorWrite
{
    VkDescriptorSet set=VK_NULL_HANDLE;
    std::uint32_t binding=0;
    VkBuffer buffer=VK_NULL_HANDLE;
};
struct SkinDescriptorObservation
{
    PFN_vkUpdateDescriptorSets original=nullptr;
    std::mutex mutex;
    std::vector<SkinDescriptorWrite> writes;
    void Reset() { std::lock_guard<std::mutex> lock(mutex);writes.clear(); }
    std::vector<SkinDescriptorWrite> Capture()
    { std::lock_guard<std::mutex> lock(mutex);return writes; }
};
std::atomic<SkinDescriptorObservation*> activeSkinDescriptorObservation{nullptr};

// 测试期记录实际 Vulkan 管线的输入；诊断必须关联程序与布局，不根据报错猜测具体网格。
struct GraphicsPipelineObservation
{
    PFN_vkCreateGraphicsPipelines original = nullptr;
    std::unordered_map<VkShaderModule, std::string> vertexPrograms;
};
std::atomic<GraphicsPipelineObservation*> activeGraphicsPipelineObservation{nullptr};

VKAPI_ATTR VkResult VKAPI_CALL ObserveGraphicsPipelines(VkDevice device, VkPipelineCache cache,
    std::uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
    const VkAllocationCallbacks* allocator, VkPipeline* pipelines)
{
    auto& observation = *activeGraphicsPipelineObservation.load(std::memory_order_acquire);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        std::ostringstream line;
        line << "[NativePipeline] vertex=";
        for (std::uint32_t j = 0; j < infos[i].stageCount; ++j)
            if (infos[i].pStages[j].stage == VK_SHADER_STAGE_VERTEX_BIT)
            {
                const auto found = observation.vertexPrograms.find(infos[i].pStages[j].module);
                line << (found == observation.vertexPrograms.end() ? "<private program>" : found->second);
            }
        line << " locations=";
        if (const auto* input = infos[i].pVertexInputState)
            for (std::uint32_t j = 0; j < input->vertexAttributeDescriptionCount; ++j)
                line << input->pVertexAttributeDescriptions[j].location << ',';
        std::cout << line.str() << std::endl;
    }
    return observation.original(device, cache, count, infos, allocator, pipelines);
}

struct ObserveScenePipelines
{
    ScenePreviewFixture& fixture;
    GraphicsPipelineObservation observation;
    explicit ObserveScenePipelines(ScenePreviewFixture& value) : fixture(value)
    {
        VansShaderManager::Get().ForEachShader([&](const VansShaderRecord& record)
        {
            if (!record.shader) return;
            const auto found = record.shader->m_ShaderModuleDataMap.find(VK_SHADER_STAGE_VERTEX_BIT);
            if (found != record.shader->m_ShaderModuleDataMap.end())
                observation.vertexPrograms.emplace(found->second.m_ShaderModule,
                    record.entry.name + ":" + found->second.m_ShaderTextResourceFileName);
        });
        Check(!activeGraphicsPipelineObservation.load(), "Another native pipeline observer is active");
        observation.original = VansGraphics::vkCreateGraphicsPipelines;
        activeGraphicsPipelineObservation.store(&observation, std::memory_order_release);
        VansGraphics::vkCreateGraphicsPipelines = ObserveGraphicsPipelines;
    }
    ~ObserveScenePipelines()
    {
        fixture.renderer.WaitForIdle();
        VansGraphics::vkCreateGraphicsPipelines = observation.original;
        activeGraphicsPipelineObservation.store(nullptr, std::memory_order_release);
    }
};

VKAPI_ATTR void VKAPI_CALL ObserveSkinDescriptorUpdates(VkDevice device,std::uint32_t count,
    const VkWriteDescriptorSet* writes,std::uint32_t copyCount,const VkCopyDescriptorSet* copies)
{
    auto& observation=*activeSkinDescriptorObservation.load(std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(observation.mutex);
        for(std::uint32_t i=0;i<count;++i)
            if(writes[i].pBufferInfo && (writes[i].descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                writes[i].descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER))
                for(std::uint32_t j=0;j<writes[i].descriptorCount;++j)
                    observation.writes.push_back({writes[i].dstSet,writes[i].dstBinding,writes[i].pBufferInfo[j].buffer});
    }
    observation.original(device,count,writes,copyCount,copies);
}

__declspec(noinline) void CheckSkinOwnerFrameUpdates(ScenePreviewFixture& fixture)
{
    VansRenderNode* target=nullptr;
    for(auto* animation:fixture.scene.GetAnimationNodes())
    {
        for(auto* node:fixture.scene.GetAnimationRenderNodes(animation))
        {
            if(!node || node->m_VertexDeformationState.poseSource!=animation ||
                !node->HasValidSkeletalSkinningResources() || !node->IsEnabled() || node->m_TransfromIndex<0)continue;
            const auto& transforms=fixture.device.GetCurrentRenderSceneSnapshot().transforms;
            if(std::none_of(transforms.begin(),transforms.end(),[&](const auto& transform)
                {return transform.transformSlot==static_cast<std::uint32_t>(node->m_TransfromIndex);}))continue;
            const auto role=node->GetNodeType();
            if(role==OPAQUE_NODE || role==HAIR_NODE || role==FORWARD_OPAQUE_PRE_ATMOSPHERE_NODE)
            {target=node;break;}
        }
        if(target)break;
    }
    Check(target!=nullptr,"Skin owner fixture requires a loaded enabled Common node with native skin resources");
    SkinDescriptorObservation observation;
    observation.original=VansGraphics::vkUpdateDescriptorSets;
    Check(activeSkinDescriptorObservation.load()==nullptr,"Another skin descriptor observer is active");
    const bool enabled=target->IsEnabled();
    struct Restore
    {
        ScenePreviewFixture& fixture;VansRenderNode& node;bool enabled;PFN_vkUpdateDescriptorSets original;
        ~Restore()
        {
            fixture.renderer.WaitForIdle();
            VansGraphics::vkUpdateDescriptorSets=original;
            activeSkinDescriptorObservation.store(nullptr,std::memory_order_release);
            node.SetEnabled(enabled);
        }
    } restore{fixture,*target,enabled,observation.original};
    activeSkinDescriptorObservation.store(&observation,std::memory_order_release);
    VansGraphics::vkUpdateDescriptorSets=&ObserveSkinDescriptorUpdates;
    class DirtySkinDescriptors final : public IVansRenderThreadTransaction
    {
    public:
        explicit DirtySkinDescriptors(VansRenderNode& renderNode):node(renderNode){}
        bool Execute(VansGraphicsDevice& backend) override
        {
            if(!backend.WaitForIdle())return false;
            node.MarkDescriptorSetsDirty();return true;
        }
    private:VansRenderNode& node;
    };
    const auto markDirty=[&]
    {
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<DirtySkinDescriptors>(*target)),
            "Skin descriptor resource preparation transaction failed");
    };
    const auto currentSet=[&]
    {
        std::vector<VkDescriptorSetLayout> layouts;std::vector<VkDescriptorSet> sets;
        Check(target->CopyProjectDrawBindings(layouts,sets) && sets.size()>3 && sets[3]!=VK_NULL_HANDLE,
            "Common draw did not publish its current-slot native deformation descriptor");
        return sets[3];
    };
    std::uint32_t nativeWrites=0;
    const auto verifyUpdated=[&]
    {
        const auto slot=fixture.device.GetFrameResourceSlot();
        const auto set=currentSet();
        const auto writes=observation.Capture();
        auto& owner=*target->m_VertexDeformationState.gpuBinding;
        const auto current=owner.GetCurrentPoseBuffer(slot).GetNativeBuffer();
        const auto previous=owner.GetPreviousPoseBuffer(slot).GetNativeBuffer();
        const auto has=[&](std::uint32_t binding,VkBuffer buffer)
        {return std::any_of(writes.begin(),writes.end(),[&](const auto& write)
            {return write.set==set && write.binding==binding && write.buffer==buffer;});};
        Check(has(VERTEX_DEFORMATION_BINDING_BONE_SSBO,current) &&
            has(VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO,previous),
            "Enabled animation owner did not write its current-slot native pose buffers to the public draw binding");
        nativeWrites+=static_cast<std::uint32_t>(std::count_if(writes.begin(),writes.end(),
            [&](const auto& write){return write.set==set;}));
        return set;
    };
    markDirty();
    const auto frames=fixture.device.GetEffectiveFramesInFlight();
    std::vector<bool> seen(VansCommandRecordingConfig::MaximumFramesInFlight,false);
    for(std::uint32_t i=0;i<frames;++i)
    {
        observation.Reset();SubmitPreviewFrame(fixture,"skin-owner-slot");verifyUpdated();
        seen.at(fixture.device.GetFrameResourceSlot())=true;
    }
    Check(static_cast<std::uint32_t>(std::count(seen.begin(),seen.end(),true))==frames,
        "Skin owner fixture did not visit every active frame slot");
    target->SetEnabled(false);markDirty();observation.Reset();
    SubmitPreviewFrame(fixture,"skin-owner-disabled");
    const auto disabledSet=currentSet();const auto disabledWrites=observation.Capture();
    Check(std::none_of(disabledWrites.begin(),disabledWrites.end(),
        [&](const auto& write){return write.set==disabledSet;}),"Disabled animation member rewrote native descriptors");
    target->SetEnabled(true);bool pendingSlotUpdated=false;
    for(std::uint32_t i=0;i<frames;++i)
    {
        observation.Reset();SubmitPreviewFrame(fixture,"skin-owner-reenabled");
        pendingSlotUpdated=verifyUpdated()==disabledSet || pendingSlotUpdated;
    }
    Check(pendingSlotUpdated,"Reenabled animation member lost the disabled slot's pending native descriptor update");
    std::cout<<"SKIN_OWNER_FRAME_UPDATES_GPU_PASS active_slots="<<frames
        <<" native_descriptor_writes="<<nativeWrites<<" disabled_writes=0 reenable_pending_slot=1\n";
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
    const auto finalComposition = [](const VansAnimationController& controller)
    {
        nlohmann::json graph;
        if (const auto definition = controller.CloneFinalCompositionGraph()) definition->SerializeToJsonObject(graph);
        return graph;
    };
    const auto originalFinalComposition = finalComposition(*target);
    const bool originalFinalAfterProcedural = target->IsFinalCompositionAfterProcedural();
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
        Check(finalComposition(*target) == originalFinalComposition &&
            target->IsFinalCompositionAfterProcedural() == originalFinalAfterProcedural,
            "Preview did not restore the target's final composition ownership/phase");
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
    if (retarget && asset->composeBeforeRetarget)
        Check(finalComposition(*node->GetCharacterMotionController()).is_null() ==
                (asset->FindFinalCompositionGraph() == nullptr) &&
            finalComposition(*target) == originalFinalComposition,
            "Retarget preview moved a Source-owned final composition onto the Target");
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
    if (retarget)
    {
        // 同一真实预览依次切换 Source/Target 资源域；恒等图仍通过实际编译、交换与姿态发布。
        auto ownershipDefinition = definition;
        auto& graphs = ownershipDefinition["graphs"];
        graphs.erase(std::remove_if(graphs.begin(),graphs.end(),[](const auto& graph)
            { return graph.value("role","")=="finalComposition"; }),graphs.end());
        graphs.push_back({{"id","preview-owner-final"},{"name","Preview owner final"},{"role","finalComposition"},
            {"graph",{{"nodes",nlohmann::json::array({
                {{"id",1},{"type","TargetPoseInput"},{"name","Input"},{"properties",nlohmann::json::object()}},
                {{"id",2},{"type","Output"},{"name","Output"},{"properties",nlohmann::json::object()}}})},
                {"links",nlohmann::json::array({{{"id",1},{"fromNode",1},{"fromPin",0},{"toNode",2},{"toPin",0}}})}}}});
        ownershipDefinition["finalCompositionAfterProcedural"] = true;
        std::uint64_t revision = 100;
        for (const bool onSource : {true,false,true})
        {
            const auto previousPoseRevision = node->GetFinalPoseView().revision;
            ownershipDefinition["composeBeforeRetarget"] = onSource;
            update.revision = ++revision;
            update.canonicalJson = ownershipDefinition.dump();
            const auto changed = fixture.api.UpdateAnimationPreviewDefinition(update);
            Check(changed.success,"Preview final composition owner switch failed: "+changed.message);
            auto* source = node->GetCharacterMotionController();
            Check(bool(source->CloneFinalCompositionGraph()) == onSource &&
                (!onSource || source->IsFinalCompositionAfterProcedural()),
                "Source final composition owner/phase differs from the authored policy");
            Check(onSource ? finalComposition(*target) == originalFinalComposition :
                bool(target->CloneFinalCompositionGraph()) && target->IsFinalCompositionAfterProcedural(),
                "Target final composition owner/phase differs from the authored policy");
            fixture.api.TickAnimationPreview(session.id,1.0f/60.0f);
            Check(node->GetFinalPoseView().IsValid() && node->GetFinalPoseView().revision != previousPoseRevision,
                "Final composition owner switch stopped publishing a target pose");
        }
        std::cout << "[ScenePreviewGPU] FINAL_COMPOSITION_OWNER_PASS source_target_source=1 phase=preserved\n";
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
    auto fixtureOwner=std::make_unique<ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;
    const auto root = fixture.Load(projectRoot, {}, true);
    SubmitPreviewFrame(fixture, "baseline");
    CheckSkinOwnerFrameUpdates(fixture);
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
    auto fixtureOwner=std::make_unique<ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;
    const auto root = fixture.Load(projectRoot);
    CheckDependencyPlan(fixture, root);
}


void TestLocalAnimatorSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot, int captureFrames)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Check(captureFrames >= 2 && captureFrames <= 290, "Native office capture frames must be in [2,290]");
    {
    auto owner = std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture = *owner;
    fixture.Load(projectRoot, {}, true);
    ObserveScenePipelines observePipelines(fixture);
    const std::string entity = "eaee199a-55f9-52f7-9b58-d36da034a752";
    auto* object = fixture.scene.FindObjectByGuid(entity);
    auto* animation = object ? object->GetComponent<VansScriptAnimationComponent>() : nullptr;
    auto* audio = object ? object->GetComponent<VansScriptAudioComponent>() : nullptr;
    Check(animation && animation->m_AnimNode && audio, "Actual project facial animation/audio components missing");
    auto& node = *animation->m_AnimNode;
    Check(fixture.scene.BeginExternalAnimationEvaluation(&node), "Cannot own deterministic facial capture evaluation");
    struct EndEvaluation
    {
        VansScene& scene; VansAnimationNode& node;
        ~EndEvaluation() { scene.EndExternalAnimationEvaluation(&node); }
    } endEvaluation{fixture.scene, node};
    auto* face = node.GetLocalAnimators().Find("face");
    Check(face && face->IsLocalPoseOnly(), "Scene did not assemble the independent face instance");
    std::ifstream sequence(std::filesystem::path(projectRoot) / "Assets/Characters/OfficeMale/Face/OfficeMale_Enzo.vtimeline");
    const std::string canonical((std::istreambuf_iterator<char>(sequence)), std::istreambuf_iterator<char>());
    const std::string preview = "LocalAnimator.Native";
    std::string error;
    Check(fixture.scene.StartTimelinePreview(preview, canonical, entity, false, false, error), error);
    struct StopPreview
    {
        VansScene& scene; std::string id;
        ~StopPreview() { if (!scene.StopTimelinePreview(id)) std::cerr << "Local Animator preview stop failed\n"; }
    } stop{fixture.scene, preview};
    const auto evaluate = [&](std::int64_t tick, float bodyDelta)
    {
        Check(fixture.scene.SeekTimelinePreview(preview, tick, false), "Actual face Timeline seek failed");
        fixture.scene.UpdateTimelinePreviewsPostScript(0);
        node.Update({ VansAnimationEvaluationPurpose::EditorPreview, bodyDelta });
    };
    Check(fixture.scene.PlayTimelinePreview(preview), "Cannot play actual face/audio Timeline");
    evaluate(120000, 0);
    Check(audio->m_Source.GetVoice() && audio->m_Source.GetVoice()->IsPlaying(), "Audio Clip did not start its component voice");
    Check(fixture.scene.PauseTimelinePreview(preview), "Cannot pause actual face/audio Timeline");
    fixture.scene.UpdateTimelinePreviewsPostScript(0);
    Check(audio->m_Source.GetVoice()->IsPaused(), "Audio Clip did not follow Timeline pause");
    evaluate(300000, .1f);
    Check(audio->m_Source.GetVoice()->IsPaused() &&
        std::abs(audio->m_Source.GetVoice()->GetPlaybackOffsetSeconds() - 5.0) < .001,
        "Paused Audio Clip did not follow the same seek as the face");
    Check(fixture.scene.PlayTimelinePreview(preview), "Cannot resume actual dialogue Timeline");
    fixture.scene.UpdateTimelinePreviewsPostScript(0);
    Check(audio->m_Source.GetVoice()->IsPlaying(), "Audio Clip did not resume");
    const float bodyTime = node.GetController()->GetCurrentPlayTime();
    Check(fixture.scene.StopTimelinePreview(preview), "Dialogue Timeline stop failed");
    node.Update({ VansAnimationEvaluationPurpose::EditorPreview, 0 });
    Check(!audio->m_Source.GetVoice() && node.GetController()->GetCurrentPlayTime() == bodyTime,
        "Dialogue stop did not restore the empty audio source or altered body playback");
    // 同时覆盖已有来源的恢复，避免对白切换丢失原 Voice 的作者属性与传输位置。
    Vans::VansSceneAudioResourceRequest previousAudio;
    previousAudio.assetGuid = "ab75db55-6110-4ced-9313-53a224911fbe";
    previousAudio.path = (std::filesystem::path(projectRoot) / "Assets/Characters/OfficeMale/Face/scene_00_enzo_face_to_face.wav").string();
    previousAudio.volume = .37f; previousAudio.pitch = 1.3f; previousAudio.spatial = true;
    previousAudio.loop = true; previousAudio.referenceDistance = 2; previousAudio.maxDistance = 40;
    previousAudio.rolloff = .6f; previousAudio.attenuationMode = "inverse";
    previousAudio.reverbSend = .2f; previousAudio.lowpassHighFrequencyGain = .6f; previousAudio.bus = "Ambient";
    fixture.scene.GetAudioManager()->Load({ previousAudio });
    Check(audio->m_Source.SwitchSource(previousAudio.assetGuid), "Cannot bind existing-source fixture");
    auto* prior = audio->m_Source.GetVoice();
    prior->SetStereoPan(.25f); prior->Play(); prior->Pause();
    const auto buffer = fixture.scene.GetAudioManager()->Get(previousAudio.assetGuid)->GetStaticBufferId();
    ALint bytes = 0, bits = 0, channels = 0, frequency = 0;
    alGetBufferi(buffer, AL_SIZE, &bytes); alGetBufferi(buffer, AL_BITS, &bits);
    alGetBufferi(buffer, AL_CHANNELS, &channels); alGetBufferi(buffer, AL_FREQUENCY, &frequency);
    Check(bits == 16 && channels == 1 && frequency == 48000 && bytes / 2 == 311040,
        "Resampling the 6.48-second dialogue must drain all output samples");
    Check(prior->Seek(6.48) && std::abs(prior->GetPlaybackOffsetSeconds() -
        (static_cast<double>(bytes / 2 - 1) / frequency)) < .000001,
        "Audio endpoint seek must select the final complete decoded sample");
    Check(prior->Seek(1.2), "Prior audio seek failed");
    Check(fixture.scene.StartTimelinePreview(preview, canonical, entity, false, false, error), error);
    Check(fixture.scene.PlayTimelinePreview(preview), "Cannot play dialogue over an existing source");
    evaluate(120000, 0);
    Check(fixture.scene.StopTimelinePreview(preview), "Existing-source dialogue stop failed");
    prior = audio->m_Source.GetVoice();
    Check(prior && audio->m_Source.GetSourceName() == previousAudio.assetGuid && prior->IsPaused() &&
        std::abs(prior->GetPlaybackOffsetSeconds() - 1.2) < .001 &&
        std::abs(prior->GetStereoPan() - .25f) < 1.e-6f && std::abs(prior->GetVolume() - .37f) < 1.e-6f &&
        std::abs(prior->GetPitch() - 1.3f) < 1.e-6f && prior->GetLoop() && prior->GetSpatial() &&
        prior->GetRefDistance() == 2 && prior->GetMaxDistance() == 40 &&
        prior->GetAttenuationMode() == VansEngine::AudioAttenuationMode::Inverse && prior->GetBusName() == "Ambient",
        "Audio Clip did not restore prior source properties and paused transport");
    Check(audio->m_Source.SwitchSource(""), "Cannot restore the unassigned project source");
    Check(fixture.scene.StartTimelinePreview(preview, canonical, entity, false, false, error), error);
    Check(fixture.scene.PlayTimelinePreview(preview), "Cannot replay dialogue Timeline");
    evaluate(0, 0);
    Check(fixture.scene.PauseTimelinePreview(preview), "Cannot hold capture transport");
    fixture.scene.UpdateTimelinePreviewsPostScript(0);
    const auto pose = node.GetFinalPoseView();
    const auto ownerWorld = Vans::VansTransformStore::Read(node.GetTransformID()).GetModelMatrix();
    const auto head = glm::vec3(ownerWorld * (*pose.modelTransforms)[node.GetSkeleton().FindBoneIndex("head")][3]);
    const auto forward = glm::normalize(glm::vec3(ownerWorld * glm::vec4(0, 0, 1, 0)));
    const auto output = std::filesystem::path(outputRoot);
    std::filesystem::create_directories(output / "frames");
    nlohmann::json renderNodes = nlohmann::json::array();
    for (auto* renderNode : fixture.scene.GetAnimationRenderNodes(&node))
    {
        auto* mesh = renderNode->GetDrawMesh();
        nlohmann::json locations = nlohmann::json::array();
        if (mesh) for (const auto& attribute : mesh->m_VertexInputAttributeDescriptions) locations.push_back(attribute.location);
        renderNodes.push_back({{"node", renderNode->m_NodeName}, {"enabled", renderNode->IsEnabled()},
            {"type", renderNode->GetNodeType()}, {"vertexLocations", locations}});
    }
    std::ofstream(output / "role_render_nodes.json") << renderNodes.dump(2);
    auto view = fixture.camera.CaptureView();
    const auto cameraAt = [&](const glm::vec3& position, const glm::vec3& target, float fov)
    {
        view.pose.position = position;
        const auto direction = glm::normalize(target - position);
        view.pose.rotationDegrees = { glm::degrees(std::asin(direction.y)), glm::degrees(std::atan2(direction.z, direction.x)), 0 };
        view.lens.fieldOfView = fov; view.lens.nearClip = .03f; view.lens.farClip = 300;
        fixture.camera.ApplyView(view);
    };
    cameraAt(head + forward * 3.5f - glm::vec3(0, .4f, 0), head - glm::vec3(0, .7f, 0), 42);
    Check(node.GetLocalAnimators().SetEnabled("face", false), "Cannot disable facial contribution for body baseline");
    node.Update({ VansAnimationEvaluationPurpose::EditorPreview, 0 });
    std::cout << "LOCAL_ANIMATOR_BODY_ONLY_RENDER_BEGIN\n";
    for (int frame = 0; frame < 3; ++frame) SubmitPreviewFrame(fixture, "body-without-local-face");
    std::cout << "LOCAL_ANIMATOR_BODY_ONLY_RENDER_END\n";
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output / "body_baseline.ppm")), "Body baseline capture failed");
    Check(node.GetLocalAnimators().SetEnabled("face", true), "Cannot enable facial contribution");
    evaluate(120000, 0);
    SubmitPreviewFrame(fixture, "local-body");
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output / "body_and_face.ppm")), "Body/face capture failed");
    // 短对白特写跟随头部，完整起身表演用固定机位检查座椅、脚步和结束位置。
    node.GetController()->SetFloat("RiseSpeed", 1);
    if (captureFrames > 195)
    {
        const auto size = device.GetUpscalerOutputExtent();
        Check(size.width && size.height, "Office preview has no display extent");
        fixture.camera.SetAspectRatio(static_cast<float>(size.width) / size.height);
        cameraAt(glm::vec3(ownerWorld * glm::vec4(2.62f, 1.68f, 4.15f, 1)),
            glm::vec3(ownerWorld * glm::vec4(.57f, .78f, .89f, 1)), 45);
    }
    for (int frame = 0; frame < captureFrames; ++frame)
    {
        evaluate(frame * 2000 % 388800, frame == 0 ? 0 : 1.0f / 30);
        if (captureFrames <= 195)
        {
            const auto current = node.GetFinalPoseView();
            const auto focus = glm::vec3(ownerWorld * (*current.modelTransforms)[node.GetSkeleton().FindBoneIndex("head")][3]);
            cameraAt(focus + forward, focus - glm::vec3(0, .025f, 0), 28);
        }
        Check(audio->m_Source.GetVoice() && !audio->m_Source.GetVoice()->IsPlaying(), "Paused audio capture transport advanced");
        SubmitPreviewFrame(fixture, "local-face");
        char name[40]; std::snprintf(name, sizeof(name), "frame_%04d.ppm", frame);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output / "frames" / name)), "Face native capture failed");
    }
    std::ofstream(output / "native_result.json") << nlohmann::json({ {"status", "PASS"}, {"frames", captureFrames}, {"fps", 30},
        {"scene", "project default scene"}, {"body", "OfficeMale_SitToStand"},
        {"face", "independent LocalPose Animator"}, {"audioPauseSeekResumeRestore", true},
        {"capture", "native final display at shared Timeline sample positions; original audio is muxed for review"} }).dump(2);
    std::cout << "LOCAL_ANIMATOR_NATIVE_PASS frames=" << captureFrames << '\n';
    }
    // 独立重载原场景为正式 Runtime；沿 Gameplay Timeline 调度和 Scene 动画批处理验证。
    auto runtimeOwner = std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& runtime = *runtimeOwner;
    runtime.Load(projectRoot, {}, true, RuntimeSceneLoadMode::Runtime);
    runtime.services.StartSimulation();
    auto* object = runtime.scene.FindObjectByGuid("eaee199a-55f9-52f7-9b58-d36da034a752");
    auto* animation = object ? object->GetComponent<VansScriptAnimationComponent>() : nullptr;
    auto* audio = object ? object->GetComponent<VansScriptAudioComponent>() : nullptr;
    Check(animation && animation->m_AnimNode && audio, "Runtime face owner missing");
    auto& node = *animation->m_AnimNode;
    const std::string component = "6aefba0c-b053-5462-897a-a041d09a44f7";
    Vans::VansSceneRuntimeFramePort port(&runtime.scene, &runtime.scripts);
    const Vans::VansRuntimeFramePolicy policy{true, true, true, false};
    // 先运行角色 on_start，让入门脚本初始化坐姿，再模拟同一帧的身体与对白启动。
    Vans::VansRuntimeFrameScheduler::RunGameplay(port, nullptr, policy, {1.0 / 30});
    runtime.scene.EvaluateAnimations(1.0f / 30);
    Check(!audio->m_Source.GetVoice(), "Runtime dialogue started before office entry");
    node.GetController()->SetFloat("RiseSpeed", 1);
    Check(runtime.scene.PlayRuntimeTimeline(component, true), "Runtime dialogue component Play failed");
    glm::mat4 firstJaw(1), firstPelvis(1);
    float jawMotion = 0, bodyMotion = 0;
    const int jaw = node.GetSkeleton().FindBoneIndex("FACIAL_C_Jaw");
    const int pelvis = node.GetSkeleton().FindBoneIndex("pelvis");
    for (int frame = 0; frame < 180; ++frame)
    {
        Vans::VansRuntimeFrameScheduler::RunGameplay(port, nullptr, policy, {1.0 / 30});
        runtime.scene.EvaluateAnimations(1.0f / 30);
        const auto pose = node.GetFinalPoseView();
        Check(pose.IsValid(), "Runtime pose publication missing");
        if (frame == 0) { firstJaw = (*pose.localTransforms)[jaw]; firstPelvis = (*pose.modelTransforms)[pelvis]; }
        for (int column = 0; column < 4; ++column)
            jawMotion = std::max(jawMotion, glm::length(firstJaw[column] - (*pose.localTransforms)[jaw][column]));
        bodyMotion = std::max(bodyMotion, glm::distance(glm::vec3(firstPelvis[3]), glm::vec3((*pose.modelTransforms)[pelvis][3])));
        Check(audio->m_Source.GetVoice() && audio->m_Source.GetVoice()->IsPlaying(), "Runtime audio did not play with the face");
    }
    Check(jawMotion > .001f && bodyMotion > .001f, "Runtime did not advance body and face together");
    Check(runtime.scene.StopRuntimeTimeline(component), "Runtime dialogue Stop failed");
    Check(!audio->m_Source.GetVoice(), "Runtime dialogue did not restore the empty audio source");
    runtime.services.PauseSimulation();
    const auto report = std::filesystem::path(outputRoot) / "runtime_result.json";
    std::ofstream(report) << nlohmann::json({{"status", "PASS"}, {"frames", 180},
        {"scope", "original default scene, Runtime load, Gameplay scheduler, Scene animation batch and component Timeline"},
        {"jawLocalMotion", jawMotion}, {"bodyPelvisTravelMeters", bodyMotion}, {"audioPlayingAndRestore", true}}).dump(2);
    std::cout << "LOCAL_ANIMATOR_RUNTIME_PASS frames=180\n";
}

void TestSplineIKSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner = std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture = *owner;
    nlohmann::json manifest;
    std::ifstream(std::filesystem::path(projectRoot) / "test_manifest.json") >> manifest;
    const auto root = fixture.Load(projectRoot, manifest.at("scene"), true);
    auto* object = fixture.scene.FindObjectByGuid(manifest.at("fiber_entity_guid").get<std::string>());
    auto* animation = object ? object->GetComponent<VansScriptAnimationComponent>() : nullptr;
    Check(animation && animation->m_AnimNode, "Blender fiber was not assembled into an animation node");
    auto* animationNode = animation->m_AnimNode;
    Check(animationNode->GetSkeleton().FindBoneIndex("DEF_Fiber_24") >= 0, "Blender terminal joint was lost");
    auto view = fixture.camera.CaptureView();
    view.pose.position = glm::vec3(-3, 2.6f, -4.5f);
    const glm::vec3 direction = glm::normalize(glm::vec3(0,1,0) - view.pose.position);
    view.pose.rotationDegrees = {glm::degrees(std::asin(direction.y)), glm::degrees(std::atan2(direction.z, direction.x)), 0};
    view.lens.fieldOfView = 40; view.lens.nearClip = .1f; view.lens.farClip = 100;
    fixture.camera.ApplyView(view);
    AnimationPreviewCreateRequest request;
    request.targetKind = AnimationPreviewTargetKind::SceneAnimationComponent;
    request.entityGuid = manifest.at("fiber_entity_guid");
    request.animationComponentGuid = manifest.at("fiber_animation_component_guid");
    request.animatorAssetGuid = manifest.at("animator_guid");
    const auto created = fixture.api.CreateAnimationPreview(request);
    Check(created.success, created.message);
    const auto session = created.sessionId;
    struct RestorePreview { EngineAPIImpl& api; AnimationPreviewSessionId id; ~RestorePreview() { api.DestroyAnimationPreview(id); } } restore{fixture.api,session};
    Check(fixture.api.SetAnimationPreviewPlayback({session,false,1,false,0}), "Cannot pause Spline preview");
    const std::filesystem::path output(outputRoot);
    std::filesystem::create_directories(output / "frames");
    nlohmann::json rows = nlohmann::json::array();
    const glm::vec3 hidden[4] = {{0,0,.27f},{.4f,0,.30f},{1.5f,0,.27f},{4,0,.27f}};
    const glm::vec3 extended[4] = {{0,0,.27f},{.1f,0,.85f},{-.18f,0,1.6f},{.1f,0,3.15f}};
    const auto setFloat = [&](const char* name,float value)
    {
        AnimationPreviewParameterValue parameter;parameter.sessionId=session;parameter.name=name;parameter.floatValue=value;
        Check(fixture.api.SetAnimationPreviewParameter(parameter),std::string("Cannot set ")+name);
    };
    float maxLengthError=0, minimumTipHeight=1000, maximumTipHeight=-1000;int solved=0;
    for (int frame = 0; frame <= 420; ++frame)
    {
        const float t = float(frame) / 30;
        float grow = t < 3 ? t/3 : (t > 11 ? (14-t)/3 : 1);
        grow = grow*grow*(3-2*grow);
        for (int i=0;i<4;++i)
        {
            glm::vec3 point=glm::mix(hidden[i],extended[i],grow);
            if(i>0)point.x+=.06f*std::sin(t*1.5f+i+1)*grow;
            AnimationPreviewParameterValue parameter;parameter.sessionId=session;parameter.name="FiberPoint"+std::to_string(i+1);
            parameter.type=AnimationPreviewParameterType::Vector3;parameter.vectorValue={point.x,point.y,point.z};
            Check(fixture.api.SetAnimationPreviewParameter(parameter),"Cannot set Spline point");
        }
        const float twist=t>5 && t<8 ? (t-5)/3*720 : (t>=8 && t<11 ? (11-t)/3*720 : 0);
        setFloat("FiberTwist",twist);setFloat("FiberWeight",1);
        fixture.api.TickAnimationPreview(session,0);
        const auto snapshot=fixture.api.GetAnimationPreviewSnapshot(session);
        const auto rig=fixture.api.GetAnimationPreviewRigSnapshot(session);
        Check(snapshot.available && snapshot.compiled,snapshot.diagnostic);
        Check(rig.constraintDiagnostics.empty(),rig.constraintDiagnostics.empty()?"":rig.constraintDiagnostics.front());
        const auto* records=animationNode->GetController()->GetProceduralDebugRecords();
        Check(records && !records->empty() && records->front().result.status==VansProceduralSolverStatus::Solved,
            "Spline did not solve the growth/sway/twist sequence");
        ++solved;
        const auto& model=animationNode->GetController()->GetCachedGlobalTransforms();
        const auto& skeleton=animationNode->GetSkeleton();
        const auto tip = glm::vec3(model[skeleton.FindBoneIndex("DEF_Fiber_24")][3]);
        minimumTipHeight=std::min(minimumTipHeight,tip.z);
        maximumTipHeight=std::max(maximumTipHeight,tip.z);
        if(frame==0 || frame==420)Check(tip.z < .4f,"Fiber did not retract into its reserve");
        if(frame==90)Check(tip.z > 1.4f,"Paused preview parameter edits did not grow the actual pose");
        for(int i=1;i<25;++i)
        {
            const int a=skeleton.FindBoneIndex("DEF_Fiber_"+(i<10?std::string("0"):std::string{})+std::to_string(i));
            const int b=skeleton.bones[a].parentIndex;
            maxLengthError=std::max(maxLengthError,std::abs(glm::distance(glm::vec3(model[a][3]),glm::vec3(model[b][3]))-.1f));
        }
        SubmitPreviewFrame(fixture,"spline");
        char file[40];std::snprintf(file,sizeof(file),"frame_%04d.ppm",frame);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output/"frames"/file)),"Native Spline capture failed");
        if(frame%30==0)rows.push_back({{"frame",frame},{"time",t},{"growth",grow},{"twist",twist},{"actualTipModel",{tip.x,tip.y,tip.z}}});
    }
    Check(maxLengthError < .0001f,"Imported fiber changed bone length");
    Check(maximumTipHeight-minimumTipHeight>1.4f,"Native fiber pose did not animate");
    std::ofstream(output/"native_result.json")<<nlohmann::json({{"status","PASS"},{"frames",solved},{"fps",30},
        {"producer","ForestEngine native Scene, AnimationPreview, Spline solver, skinning and final display"},
        {"maxBoneLengthErrorMeters",maxLengthError},{"tipHeightRangeMeters",maximumTipHeight-minimumTipHeight},
        {"rows",rows},{"growthMethod","fixed-length emergence through occluding outlet"}}).dump(2);
    std::cout<<"SPLINE_IK_NATIVE_PASS frames="<<solved<<" maxLengthError="<<maxLengthError<<'\n';
}

void TestGameFiberSceneGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner=std::make_unique<ScenePreviewFixture>(device);
    auto& fixture=*owner;
    nlohmann::json manifest;
    std::ifstream(std::filesystem::path(projectRoot)/"game_fiber_manifest.json")>>manifest;
    fixture.Load(projectRoot,manifest.at("scene"),true,RuntimeSceneLoadMode::Editor);
    auto view=fixture.camera.CaptureView();
    view.pose.position={4.2f,1.8f,-.15f};
    const auto direction=glm::normalize(glm::vec3(0,1.1f,0)-view.pose.position);
    view.pose.rotationDegrees={glm::degrees(std::asin(direction.y)),glm::degrees(std::atan2(direction.z,direction.x)),0};
    view.lens.fieldOfView=44;view.lens.nearClip=.1f;fixture.camera.ApplyView(view);
    std::vector<VansAnimationNode*> nodes;
    std::vector<VansLuaScriptComponent*> scripts;
    std::vector<VansScriptRenderComponent*> renders;
    for(const auto& actor:manifest.at("actors"))
    {
        auto* object=fixture.scene.FindObjectByGuid(actor.at("guid"));
        Check(object!=nullptr,"Game fiber entity missing");
        auto* script=object->GetComponent<VansLuaScriptComponent>();
        auto* animation=object->GetComponent<VansScriptAnimationComponent>();
        Check(script && animation && animation->m_AnimNode,"Game fiber component missing");
        if(!script->IsLoaded())Check(script->Instantiate(),"Game fiber Lua instantiate failed");
        script->Enable();
        scripts.push_back(script);nodes.push_back(animation->m_AnimNode);
        renders.push_back(object->GetComponent<VansScriptRenderComponent>());
        Check(fixture.scene.BeginExternalAnimationEvaluation(nodes.back()),"Cannot own deterministic fiber sampling");
    }
    struct RestoreSampling { ScenePreviewFixture& fixture;std::vector<VansAnimationNode*>& nodes;
        ~RestoreSampling(){for(auto* node:nodes)fixture.scene.EndExternalAnimationEvaluation(node);} } restore{fixture,nodes};
    const std::filesystem::path output(outputRoot);std::filesystem::create_directories(output/"frames");
    nlohmann::json rows=nlohmann::json::array();std::unordered_set<std::string> phases;
    float maximumLengthError=0,residueMotion=0,stoppedPoseDifference=0,wrapWinding=0;std::string previousPhase;
    glm::vec3 residueTip(0);std::vector<glm::mat4> stoppedPose;
    for(int frame=0;frame<=768;++frame)
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        for(auto* script:scripts)
        {
            script->CallUpdate(frame?1.f/24:0);
            Check(script->m_State!=VansLuaScriptState::Faulted,"Game fiber Lua faulted");
        }
        for(auto* node:nodes)
        {
            Check(fixture.scene.EvaluateExternalAnimationStep(node,0),"Game fiber pose evaluation failed");
            const auto* records=node->GetController()->GetProceduralDebugRecords();
            Check(records && !records->empty(),"Game fiber solver debug missing");
            const auto actorIndex=std::find(nodes.begin(),nodes.end(),node)-nodes.begin();
            const auto expected=renders[actorIndex]->IsEnabled()?VansProceduralSolverStatus::Solved:VansProceduralSolverStatus::NoEffect;
            Check(records->front().result.status==expected,
                "frame="+std::to_string(frame)+" actor="+std::to_string(actorIndex)+": "+records->front().diagnostic);
            const auto& skeleton=node->GetSkeleton();const auto& model=node->GetController()->GetCachedGlobalTransforms();
            for(int joint=1;joint<25;++joint)
            {
                const int index=skeleton.FindBoneIndex("DEF_Fiber_"+(joint<10?std::string("0"):std::string{})+std::to_string(joint));
                Check(index>=0,"Game fiber terminal/hierarchy lost");
                maximumLengthError=std::max(maximumLengthError,std::abs(glm::distance(glm::vec3(model[index][3]),
                    glm::vec3(model[skeleton.bones[index].parentIndex][3]))-.1f));
            }
        }
        auto* lua=fixture.scripts.GetLuaState();lua_rawgeti(lua,LUA_REGISTRYINDEX,scripts.front()->m_InstanceRef);
        lua_getfield(lua,-1,"phase");const std::string phase=lua_tostring(lua,-1);lua_pop(lua,2);phases.insert(phase);
        const bool cut=phase=="root_sever";
        Check(renders[0]->IsEnabled()!=cut && renders[1]->IsEnabled()==cut && renders[2]->IsEnabled()==cut,
            "Cut/full mesh component state mismatch");
        const auto& mainPose=nodes[0]->GetController()->GetCachedGlobalTransforms();
        const auto tip=glm::vec3(mainPose[nodes[0]->GetSkeleton().FindBoneIndex("DEF_Fiber_24")][3]);
        if(frame==576)residueTip=tip;
        if(frame==600)residueMotion=glm::distance(residueTip,tip);
        if(frame==696)stoppedPose=mainPose;
        if(frame==768)for(std::size_t bone=0;bone<mainPose.size();++bone)
            for(int column=0;column<4;++column)for(int row=0;row<4;++row)
                stoppedPoseDifference=std::max(stoppedPoseDifference,std::abs(mainPose[bone][column][row]-stoppedPose[bone][column][row]));
        if(frame==216)
        {
            const auto& skeleton=nodes[0]->GetSkeleton();const auto& model=nodes[0]->GetController()->GetCachedGlobalTransforms();int aroundArm=0;float previousAngle=0;
            for(int i=0;i<25;++i)
            {
                const auto p=glm::vec3(model[skeleton.FindBoneIndex("DEF_Fiber_"+(i<10?std::string("0"):std::string{})+std::to_string(i))][3]);
                if(std::abs(glm::length(glm::vec2(p.x-.8f,p.z-.95f))-.18f)<.06f)
                {
                    const float angle=std::atan2(p.z-.95f,p.x-.8f);
                    if(aroundArm)wrapWinding+=std::remainder(angle-previousAngle,2*glm::pi<float>());
                    previousAngle=angle;++aroundArm;
                }
            }
            Check(aroundArm>=5 && wrapWinding>4.8f,"Actual fiber did not wind around the authored arm path");
            auto close=view;close.pose.position={1.5f,1.4f,.65f};
            const auto look=glm::normalize(glm::vec3(-.2f,.97f,0)-close.pose.position);
            close.pose.rotationDegrees={glm::degrees(std::asin(look.y)),glm::degrees(std::atan2(look.z,look.x)),0};
            fixture.camera.ApplyView(close);SubmitPreviewFrame(fixture,"game-fiber-wrap-closeup");
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output/"wrap_closeup.ppm")),"Wrap closeup capture failed");
            fixture.camera.ApplyView(view);
        }
        SubmitPreviewFrame(fixture,"game-fiber");char name[40];std::snprintf(name,sizeof(name),"frame_%04d.ppm",frame);
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output/"frames"/name)),"Game fiber capture failed");
        if(phase!=previousPhase || frame%24==0)
        {
            rows.push_back({{"frame",frame},{"time",float(frame)/24},{"phase",phase},{"intactVisible",renders[0]->IsEnabled()},
                {"rootVisible",renders[1]->IsEnabled()},{"distalVisible",renders[2]->IsEnabled()}});
            previousPhase=phase;
        }
    }
    Check(phases.size()==10 && maximumLengthError<.0001f,"Game fiber phases/length failed");
    Check(residueMotion>.0001f && stoppedPoseDifference<.000001f,"Residue micro-motion/main shutdown behavior failed");
    std::ofstream(output/"native_result.json")<<nlohmann::json({{"status","PASS"},{"frames",769},{"fps",24},
        {"phases",phases},{"maxBoneLengthErrorMeters",maximumLengthError},{"residueTipMotionMeters",residueMotion},
        {"stoppedPoseMaxDifference",stoppedPoseDifference},{"wrapWindingRadians",wrapWinding},{"rows",rows},
        {"scope","project Lua -> existing component enable + Spline IK -> ordinary skinning; no physics or gameplay hit testing"}}).dump(2);
    std::cout<<"GAME_FIBER_NATIVE_PASS frames=769 phases="<<phases.size()<<" lengthError="<<maximumLengthError<<'\n';
}

// 项目级验收：同一 Scene loader、运行调度器、Lua、CCT、Combat、动画与显示读回。
void TestLightGoesOnLightingGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot)
{
    // The explicit off/blackout stages may correctly produce an all-black image.
    // Keep the generic Editor acceptance capture's non-black guard unchanged.
    class CaptureLightingFrame final : public VansGraphics::IVansRenderThreadTransaction
    {
    public:
        explicit CaptureLightingFrame(std::filesystem::path path):path(std::move(path)){}
        bool Execute(VansGraphics::VansGraphicsDevice& backend) override
        {
            VansGraphics::VansDisplayCapture capture;std::string error;
            Check(backend.CaptureFinalDisplay(capture,error),error);
            Check(capture.width&&capture.height&&capture.rgb.size()==size_t(capture.width)*capture.height*3,"Invalid lighting capture dimensions");
            std::ofstream file(path,std::ios::binary);file<<"P6\n"<<capture.width<<' '<<capture.height<<"\n255\n";
            file.write(reinterpret_cast<const char*>(capture.rgb.data()),std::streamsize(capture.rgb.size()));
            Check(bool(file),"Lighting image write failed");
            // Read the accepted backend publication, without modifying renderer
            // state: distinguish stale caster bounds from atlas/draw problems.
            if(auto* device=dynamic_cast<VansVKDevice*>(&backend))
            {
                // The offscreen contract starts with a square device. Project
                // output can be widescreen, so prove the submitted projection
                // matches the captured pixels before using them for art review.
                const auto& camera=device->GetCameraData();
                const float submittedAspect=std::abs(camera.projectionMatrix[1][1]/camera.projectionMatrix[0][0]);
                const float displayAspect=float(capture.width)/float(capture.height);
                Check(std::abs(submittedAspect-displayAspect)<0.001f,"Lighting capture projection/display aspect mismatch");
                auto cameraPath=path;cameraPath.replace_extension(".camera.json");
                auto projection=nlohmann::json::array(),view=nlohmann::json::array();
                for(int column=0;column<4;++column)
                {
                    const auto p=camera.projectionMatrix[column],v=camera.viewMatrix[column];
                    projection.push_back({p.x,p.y,p.z,p.w});view.push_back({v.x,v.y,v.z,v.w});
                }
                std::ofstream(cameraPath)<<nlohmann::json({{"submittedAspect",submittedAspect},{"displayWidth",capture.width},{"displayHeight",capture.height},
                    {"projectionColumnMajor",projection},{"viewColumnMajor",view},{"scope","Actual accepted GPU camera, not authoring camera intent"}}).dump(2);
                const auto& s=device->GetCurrentRenderSceneSnapshot();
                auto casters=nlohmann::json::array(),transforms=nlohmann::json::array();
                auto draws=nlohmann::json::array(),jobs=nlohmann::json::array();
                const auto vec=[](const glm::vec3& v){return nlohmann::json::array({v.x,v.y,v.z});};
                for(const auto& c:s.shadowCasters)casters.push_back({{"proxy",MakeRenderProxyStableId(c.proxy)},
                    {"min",vec(c.bounds.aabb.min)},{"max",vec(c.bounds.aabb.max)},{"hasBounds",c.hasBounds},
                    {"contentRevision",c.contentRevision},{"updateRevision",c.updateRevision},{"dynamic",c.dynamic}});
                for(const auto& t:s.transforms)transforms.push_back({{"proxy",MakeRenderProxyStableId(t.proxy)},
                    {"slot",t.transformSlot},{"position",vec(glm::vec3(t.position))},{"scale",vec(glm::vec3(t.scale))}});
                for(const auto& d:s.shadowDraws)draws.push_back({{"proxy",MakeRenderProxyStableId(d.proxy)},
                    {"casterIndex",d.casterIndex},{"transformIndex",d.transformIndex},{"order",d.stableOrder},
                    {"punctualBinding",d.punctualResourceBinding!=nullptr},{"worldStatic",d.worldStaticEligible}});
                for(const auto& j:s.punctualShadowJobs)
                {auto handles=nlohmann::json::array();for(const auto h:j.casterHandles)handles.push_back(MakeRenderProxyStableId(h));
                    jobs.push_back({{"gpuLightIndex",j.gpuLightIndex},{"face",j.faceIndex},{"casters",std::move(handles)}});}
                auto diagnostic=path;diagnostic.replace_extension(".publication.json");
                std::ofstream(diagnostic)<<nlohmann::json({{"sceneEpoch",s.sceneEpoch},{"casters",std::move(casters)},
                    {"transforms",std::move(transforms)},{"draws",std::move(draws)},{"jobs",std::move(jobs)}}).dump(2);
            }
            return true;
        }
    private:
        std::filesystem::path path;
    };
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner=std::make_unique<ScenePreviewFixture>(device);auto& fixture=*owner;
    fixture.Load(projectRoot,"Scenes/LightingVerification.json",true,RuntimeSceneLoadMode::Runtime);
    fixture.camera.SetAspectRatio(device.GetAspectRatio());
    fixture.services.StartSimulation();VansTimer::SetTimePaused(false);VansTimer::Reset();
    Vans::VansSceneRuntimeFramePort port(&fixture.scene,&fixture.scripts);
    const Vans::VansRuntimeFramePolicy policy{true,true,true,true};
    const std::filesystem::path output(outputRoot);std::filesystem::create_directories(output);
    auto* lua=fixture.scripts.GetLuaState();std::string stage,previous,capturedStage,failure;int frames=0;bool done=false;
    nlohmann::json samples=nlohmann::json::array(),shadowDebug=nlohmann::json::object();
    const auto start=std::chrono::steady_clock::now();auto next=start;
    try
    {
        while(std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<220)
        {
            next+=std::chrono::milliseconds(42);std::this_thread::sleep_until(next);VansTimer::Update();
            Vans::VansRuntimeFrameScheduler::RunGameplay(port,nullptr,policy,{VansTimer::GetDeltaTime()});
            Check(fixture.renderer.BeginFrame(fixture.camera)&&bool(fixture.renderer.SubmitFrame())&&fixture.renderer.WaitForIdle(),"Lighting render failed");
            for(auto* object:fixture.scene.GetSceneObjects())for(auto* component:object->GetComponents())
                if(auto* script=dynamic_cast<VansLuaScriptComponent*>(component))Check(script->m_State!=VansLuaScriptState::Faulted,"Lighting script fault: "+object->m_ObjectName);
            Check(luaL_dostring(lua,"return __sliceLighting.stage, __sliceLighting.done, __sliceLighting.captureReady")==LUA_OK,"Lighting observation failed");
            stage=lua_tostring(lua,-3);done=lua_toboolean(lua,-2)!=0;const bool captureReady=lua_toboolean(lua,-1)!=0;lua_pop(lua,3);
            if(stage!=previous){std::cout<<"[SliceLightingNative] "<<stage<<'\n';previous=stage;}
            // One settled readback per stage. Repeated full-display drains were
            // extending the capture wall time without adding distinct evidence.
            if(captureReady&&capturedStage!=stage&&!done)
            {
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<CaptureLightingFrame>(output/(stage+".ppm"))),"Lighting capture failed");
                samples.push_back({{"frame",frames},{"stage",stage}});
                capturedStage=stage;
                const auto debug=fixture.api.GetPunctualShadowDebugSnapshot();
                if(debug.available)
                {
                    auto lights=nlohmann::json::array();
                    for(const auto& light:debug.lights)lights.push_back({{"gpuIndex",light.gpuLightIndex},{"kind",static_cast<int>(light.lightKind)},
                        {"state",light.runtimeState},{"displayMode",static_cast<int>(light.displayMode)},{"policy",light.policy},
                        {"activeResolution",light.activeResolution},{"validFaces",light.validFaceMask},{"staleFrames",light.staleFrames},
                        {"atlasIndex",light.atlasViews.empty()?-1:static_cast<int>(light.atlasViews.front().atlasIndex)},
                        {"lastRenderedFrame",light.lastRenderedFrame}});
                    shadowDebug[stage]={{"frame",debug.frameIndex},{"residentLights",debug.residentLights},{"fallbackLights",debug.fallbackLights},{"lights",std::move(lights)}};
                }
            }
            ++frames;if(done)break;
        }
        Check(done,"Lighting sequence timed out");
    }
    catch(const std::exception& error){failure=error.what();}
    std::ofstream(output/"native_result.json")<<nlohmann::json({{"status",failure.empty()?"CAPTURED":"FAIL"},{"error",failure},{"frames",frames},{"samples",samples},{"shadowDebug",shadowDebug},
        {"scope","production Script/Transform/frame publication and GPU images; image difference checks and visual review are separate"}}).dump(2);
    fixture.services.PauseSimulation();Check(failure.empty(),failure);
    std::cout<<"LIGHT_GOES_ON_LIGHTING_NATIVE_CAPTURED frames="<<frames<<'\n';
}

void TestLightGoesOnLocomotionGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner = std::make_unique<ScenePreviewFixture>(device);
    auto& fixture = *owner;
    fixture.Load(projectRoot, "Scenes/Verification.json", true, RuntimeSceneLoadMode::Runtime);
    fixture.services.StartSimulation();
    VansTimer::SetTimePaused(false);
    VansTimer::Reset();
    Vans::VansSceneRuntimeFramePort port(&fixture.scene, &fixture.scripts);
    const Vans::VansRuntimeFramePolicy policy{true, true, true, true};
    const auto output = std::filesystem::path(outputRoot) / "frames";
    std::filesystem::create_directories(output);
    auto* lua = fixture.scripts.GetLuaState();
    // 特写机位只用于当前帧提交，不能写回场景相机，否则下一帧瞄准和移动会随取景改变。
    VansGraphics::VansCamera detailCamera(&device);
    detailCamera.SetAspectRatio(device.GetAspectRatio());
    // GPU 回读的耗时不能改变松键帧或动画相位。首帧仍遵守启动时零间隔的约定。
    int hz = 30;
    for (int frame = 1; frame <= 4500; ++frame)
    {
        VansReplayTestClock::Tick(frame == 1 ? 0.0 : 1.0 / hz);
        Vans::VansRuntimeFrameScheduler::RunGameplay(port, nullptr, policy, {VansTimer::GetDeltaTime()});
        auto* renderCamera = &fixture.camera;
        if (luaL_dostring(lua, "local v=__sliceVerify return v and v.metricsOnly, v and v.capture_view and v.capture_view()") != LUA_OK)
            throw std::runtime_error(lua_tostring(lua, -1));
        const bool metricsOnly = lua_toboolean(lua, -2) != 0;
        if (lua_istable(lua, -1))
        {
            auto readNumber = [&](int index) {
                lua_rawgeti(lua, -1, index);
                Check(lua_isnumber(lua, -1), "Invalid close-up camera parameter");
                float value = static_cast<float>(lua_tonumber(lua, -1));
                lua_pop(lua, 1);
                return value;
            };
            auto view = fixture.camera.CaptureView();
            view.pose.position = {readNumber(1), readNumber(2), readNumber(3)};
            view.pose.rotationDegrees = {readNumber(4), readNumber(5), 0.0f};
            view.lens.fieldOfView = readNumber(6);
            view.lens.nearClip = 0.1f;
            detailCamera.ApplyView(view);
            renderCamera = &detailCamera;
        }
        lua_pop(lua, 2);
        // 无画面的数值回归仍须执行渲染准备阶段负责的骨架求值和事件发布。
        if (metricsOnly)
            fixture.scene.EvaluateAnimations(static_cast<float>(VansTimer::GetDeltaTime()));
        else
            Check(fixture.renderer.BeginFrame(*renderCamera) && bool(fixture.renderer.SubmitFrame()) &&
                  fixture.renderer.WaitForIdle(), "Locomotion render failed");
        for (auto* object : fixture.scene.GetSceneObjects())
            for (auto* component : object->GetComponents())
                if (auto* script = dynamic_cast<VansLuaScriptComponent*>(component))
                    Check(script->m_State != VansLuaScriptState::Faulted, "Lua fault in " + object->m_ObjectName);
        if (luaL_dostring(lua, "local v=assert(__sliceVerify) assert(v.observe_post_frame()) return v.capture,v.done,v.hz or 30") != LUA_OK)
            throw std::runtime_error(lua_tostring(lua, -1));
        const bool capture = lua_toboolean(lua, -3) != 0;
        Check(!capture || !metricsOnly, "A metrics-only replay cannot request a screenshot");
        const bool done = lua_toboolean(lua, -2) != 0;
        hz = static_cast<int>(lua_tointeger(lua, -1));
        lua_pop(lua, 3);
        Check(hz == 30 || hz == 60 || hz == 120, "Invalid locomotion sample rate");
        if (capture)
        {
            char name[64];
            std::snprintf(name, sizeof(name), "frame_%05d.ppm", frame);
            Check(fixture.renderer.ExecuteRenderThreadTransaction(
                std::make_unique<VansTests::CaptureEditorFrame>(output / name)), "Locomotion capture failed");
        }
        if (done)
        {
            fixture.services.PauseSimulation();
            std::cout << "LIGHT_GOES_ON_LOCOMOTION_CAPTURED frames=" << frame << '\n';
            return;
        }
    }
    fixture.services.PauseSimulation();
    Check(false, "Locomotion capture timed out");
}

void TestLightGoesOnSliceGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot, const std::string& outputRoot)
{
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner=std::make_unique<ScenePreviewFixture>(device);auto& fixture=*owner;
    fixture.Load(projectRoot,"Scenes/Verification.json",true,RuntimeSceneLoadMode::Runtime);
    fixture.services.StartSimulation();VansTimer::SetTimePaused(false);VansTimer::Reset();
    Vans::VansSceneRuntimeFramePort port(&fixture.scene,&fixture.scripts);
    const Vans::VansRuntimeFramePolicy policy{true,true,true,true};
    const std::filesystem::path output(outputRoot);std::filesystem::create_directories(output/"frames");
    auto* lua=fixture.scripts.GetLuaState();
    auto stringValue=[&](const char* expression){Check(luaL_dostring(lua,expression)==LUA_OK,"Slice state observation failed");
        const std::string value=lua_tostring(lua,-1)?lua_tostring(lua,-1):"";lua_pop(lua,1);return value;};
    auto boolValue=[&](const char* expression){Check(luaL_dostring(lua,expression)==LUA_OK,"Slice boolean observation failed");
        const bool value=lua_toboolean(lua,-1)!=0;lua_pop(lua,1);return value;};
    const auto started=std::chrono::steady_clock::now();auto nextFrame=started;
    nlohmann::json rows=nlohmann::json::array();std::unordered_set<std::string> phases;
    std::string previousPhase,previousStage;std::string failure;bool done=false;int frame=0,captures=0;
    float maximumLengthError=0;std::vector<glm::mat4> stoppedPose;float stoppedDifference=0;
    try
    {
        while(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()<300)
        {
            nextFrame+=std::chrono::milliseconds(42);std::this_thread::sleep_until(nextFrame);
            VansTimer::Update();const auto dt=VansTimer::GetDeltaTime();
            Vans::VansRuntimeFrameScheduler::RunGameplay(port,nullptr,policy,{dt});
            Check(fixture.renderer.BeginFrame(fixture.camera)&&bool(fixture.renderer.SubmitFrame())&&fixture.renderer.WaitForIdle(),"Slice render submission failed");
            const auto phase=stringValue("return require('slice_state').phase");
            const auto stage=stringValue("return __sliceVerify and __sliceVerify.stage or 'starting'");
            Check(boolValue("return not __sliceVerify or not __sliceVerify.observe_post_frame or __sliceVerify.observe_post_frame()"),"Post-frame fiber observation failed");
            phases.insert(phase);
            for(auto* object:fixture.scene.GetSceneObjects())
                for(auto* component:object->GetComponents())
                    if(auto* script=dynamic_cast<VansLuaScriptComponent*>(component))
                        Check(script->m_State!=VansLuaScriptState::Faulted,"Lua fault in "+object->m_ObjectName);
            for(auto* node:fixture.scene.GetAnimationNodes())
            {
                const bool palm = node->GetSkeleton().FindBoneIndex("Fiber_00") >= 0;
                if(!palm && node->GetSkeleton().FindBoneIndex("DEF_Fiber_00")<0)continue;
                const auto* debug=node->GetController()->GetProceduralDebugRecords();
                if(debug)for(const auto& record:*debug)
                    Check((record.result.status==VansProceduralSolverStatus::Solved || record.result.status==VansProceduralSolverStatus::NoEffect) && record.diagnostic.empty(),"Fiber solve did not commit: "+record.diagnostic);
                const auto& pose=node->GetController()->GetCachedGlobalTransforms();const auto& skeleton=node->GetSkeleton();
                for(int joint=1;joint<(palm?61:25);++joint)
                {
                    char a[32],b[32];std::snprintf(a,sizeof(a),palm?"Fiber_%02d":"DEF_Fiber_%02d",joint-1);std::snprintf(b,sizeof(b),palm?"Fiber_%02d":"DEF_Fiber_%02d",joint);
                    const int ia=skeleton.FindBoneIndex(a),ib=skeleton.FindBoneIndex(b);
                    if(ia>=0&&ib>=0)maximumLengthError=std::max(maximumLengthError,std::abs(glm::length(glm::vec3(pose[ib][3]-pose[ia][3]))-(palm?.04f:.1f)));
                }
                if(stage=="stopped")
                {
                    if(stoppedPose.empty())stoppedPose=pose;
                    else if(stoppedPose.size()==pose.size())for(size_t i=0;i<pose.size();++i)
                        for(int c=0;c<4;++c)for(int r=0;r<4;++r)stoppedDifference=std::max(stoppedDifference,std::abs(stoppedPose[i][c][r]-pose[i][c][r]));
                    break;
                }
            }
            const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
            if(frame%2==0)
            {
                char name[64];std::snprintf(name,sizeof(name),"frame_%05d.ppm",captures++);
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output/"frames"/name)),"Slice capture failed");
                rows.push_back({{"time",elapsed},{"phase",phase},{"stage",stage},{"image",name}});
            }
            if(phase!=previousPhase||stage!=previousStage)
            {
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(output/(std::to_string(frame)+"_"+phase+"_"+stage+".ppm"))),"Slice phase capture failed");
                std::cout<<"[SliceNative] frame="<<frame<<" phase="<<phase<<" stage="<<stage<<'\n';
                previousPhase=phase;previousStage=stage;
            }
            ++frame;done=boolValue("return __sliceVerify and __sliceVerify.done");if(done)break;
        }
        Check(done,"Slice verification did not complete its real input/shot/reset sequence");
        for(const char* phase:{"attack","wrap","tear","escape","body_recoil","root_sever","reconnect","cover","lever","invert","residue_alive","failed"})
            Check(phases.count(phase)!=0,std::string("Missing actual encounter phase: ")+phase);
        Check(maximumLengthError<.001f,"Slice changed fixed fiber bone length");
        Check(boolValue("return __sliceVerify.rootFirstProtected and __sliceVerify.rootShots==2"),"Supply did not require two actual root impacts");
        Check(boolValue("return __sliceVerify.multiInstances==6 and __sliceVerify.socketMaxError<.005"),"Palm instances lost their hand attachment");
        Check(boolValue("return __sliceVerify.targetLossPass and __sliceVerify.failureRetry"),"Target loss or failure retry was not accepted");
        Check(boolValue("return __sliceVerify.missPass and __sliceVerify.hands.l and __sliceVerify.hands.r"),"Miss or both palm attacks were not accepted");
        Check(boolValue("return (__sliceVerify.wrapRadians or 0)>5 and (__sliceVerify.wrapJoints or 0)>10"),"Fixed-length fibers did not coil around the forearm");
    }
    catch(const std::exception& error){failure=error.what();}
    std::ofstream(output/"native_result.json")<<nlohmann::json({{"status",failure.empty()?"PASS":"FAIL"},{"error",failure},
        {"frames",frame},{"captures",captures},{"phases",phases},{"maximumBoneLengthErrorMeters",maximumLengthError},
        {"stoppedPoseDifference",stoppedDifference},{"rows",rows},
        {"scope","production runtime scheduler and project Lua; synthetic controller inputs and isolated checkpoint teleports, actual Combat hits; not a continuous manual playthrough"}}).dump(2);
    fixture.services.PauseSimulation();Check(failure.empty(),failure);
    std::cout<<"LIGHT_GOES_ON_SLICE_NATIVE_PASS frames="<<frame<<" captures="<<captures<<'\n';
}
