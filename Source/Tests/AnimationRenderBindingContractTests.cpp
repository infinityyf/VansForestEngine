#include <optional>
#include <thread>
#include <atomic>
#include <array>
#include "AnimationRenderBindingContractTests.h"
#include "ClothRenderReference.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h"

#include "../EngineCore/AnimationCore/VansAnimationNode.h"
#include "../EngineCore/AnimationCore/VansAnimGraph.h"
#include "../EngineCore/AnimationCore/Procedural/VansAnimationRig.h"
#include "../EngineCore/RenderCore/Animation/VansAnimationRenderBinding.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/VansScene.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/GeometryCore/VansMeshGeometryReadback.h"
#include "../EngineCore/RenderCore/SceneBuild/VansSceneAssembly.h"
#include "../EngineCore/RenderCore/SceneBuild/VansScenePhysicsComponentBuilder.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNativeAccess.h"
#include "../EngineCore/PhysicsCore/Cloth/VansClothWorld.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include "../EngineCore/AnimationCore/VansClothBindingResolver.h"
#include "../EngineCore/AnimationCore/VansPoseMath.h"
#include "../EngineCore/RenderCore/Animation/VansClothRenderBinding.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>
#include "../EngineCore/AssetCore/VansAssetObjectRepository.h"
#include "../EngineCore/AssetCore/VansDerivedArtifactLayout.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/SceneCore/VansSceneClothConfig.h"
#include "../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"
#include <glm/gtc/matrix_transform.hpp>
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
bool AdvanceClothFrame(VansEngine::VansClothWorld& world,double delta,double fixedStep,std::uint32_t maximumSteps,
    const std::vector<VansEngine::VansClothFrameInput>& inputs,std::string& error)
{return world.BeginAdvance(delta,fixedStep,maximumSteps,inputs,error) && world.CompleteAdvance(error);}

using namespace VansGraphics;
using Vans::VansTransformStore;

void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// 观察真实 CommonRenderNode 的 descriptor 标志，不创建 Vulkan 资源或生产测试钩子。
class VansBindingContractRenderNode final : public VansCommonRenderNode
{
public:
    explicit VansBindingContractRenderNode(VkDevice& device)
        : VansCommonRenderNode(device, OPAQUE_NODE) {}

    void MarkAnimationDescriptorDirty() override
    {
        ++markCount;
        VansCommonRenderNode::MarkAnimationDescriptorDirty();
    }

    void ResetObservation()
    {
        markCount = 0;
        m_AnimationDescriptorDirtySlots.fill(false);
    }

    bool AllSlotsDirty() const
    {
        return std::all_of(m_AnimationDescriptorDirtySlots.begin(),
            m_AnimationDescriptorDirtySlots.end(), [](bool value) { return value; });
    }

    void CreateGpuDescriptors()
    {
        VansDescriptorSetLayoutFactory::CreateAndAllocate_VertexDeformation(
            modelBufferLayout, modelBufferDescriptorSets, VansCommandRecordingConfig::MaximumFramesInFlight);
        Require(modelBufferDescriptorSets.size() == VansCommandRecordingConfig::MaximumFramesInFlight, "Descriptor allocation failed");
    }
    void UpdateGpuSlot(std::uint32_t slot) { UpdateAnimationDescriptorSetForSlot(slot); }
    bool SlotDirty(std::uint32_t slot) const { return m_AnimationDescriptorDirtySlots.at(slot); }

    int markCount = 0;
};

Skeleton MakeSkeleton(const std::string& guid)
{
    Skeleton skeleton;
    skeleton.sourceSkeletonGuid = guid;
    BoneInfo root;
    root.id = 0;
    root.guid = guid + "-root";
    root.name = "root";
    root.canonicalPath = "/root";
    skeleton.bones.push_back(root);
    skeleton.boneNameToIndex.emplace(root.name, 0);
    skeleton.bonePathToIndex.emplace(root.canonicalPath, 0);
    skeleton.boneGuidToIndex.emplace(root.guid, 0);
    skeleton.BuildTopologicalOrder();
    return skeleton;
}

std::unique_ptr<VansAnimationController> MakeController(bool withNodeTrack)
{
    auto controller = std::make_unique<VansAnimationController>();
    VansAnimationClip clip;
    clip.clipName = "DoorMotion";
    clip.duration = 1.0f;
    clip.rootMotion.enabled = false;
    clip.boneKeyframes = {{
        {0.0f, glm::vec3(0), glm::quat(1, 0, 0, 0), glm::vec3(1)},
        {1.0f, glm::vec3(0), glm::quat(1, 0, 0, 0), glm::vec3(1)}}};
    if (withNodeTrack)
    {
        NodeTransformChannel channel;
        channel.nodeName = "Door";
        channel.nodePath = "/Root/Door";
        channel.keyframes = {
            {0.0f, glm::vec3(2, 3, 4), glm::quat(1, 0, 0, 0), glm::vec3(1)},
            {1.0f, glm::vec3(6, 3, 4), glm::quat(1, 0, 0, 0), glm::vec3(1)}};
        clip.nodeTransformChannels.push_back(std::move(channel));
    }
    controller->AddClip("DoorMotion", std::move(clip));
    auto graph = std::make_unique<VansAnimGraph>();
    auto clipNode = std::make_unique<AnimGraphClipNode>();
    clipNode->m_ClipName = "DoorMotion";
    clipNode->m_RootMotion = false;
    const auto clipId = graph->AddNode(std::move(clipNode));
    const auto outputId = graph->AddNode(std::make_unique<AnimGraphOutputNode>());
    graph->AddLink(clipId, 0, outputId, 0);
    VansAnimationLayerSetup layer;
    layer.definition.id = "layer-base";
    layer.definition.name = "Base";
    layer.definition.kind = VansAnimationLayerKind::Base;
    layer.definition.rootMotion = VansLayerRootMotionMode::Base;
    layer.definition.nodeTracks = VansLayerNodeTrackMode::Override;
    std::vector<VansAnimationLayerSetup> layers;
    layers.push_back(std::move(layer));
    VansAnimationGraphSetSetup graphSet;
    graphSet.definition.id = "default";
    graphSet.definition.name = "Default";
    graphSet.definition.bindings.push_back({"layer-base", "graph-base", true});
    VansAnimationGraphBindingSetup binding;
    binding.definition = graphSet.definition.bindings.front();
    binding.graph = std::move(graph);
    graphSet.bindings.push_back(std::move(binding));
    std::vector<VansAnimationGraphSetSetup> graphSets;
    graphSets.push_back(std::move(graphSet));
    std::string error;
    Require(controller->SetAnimationGraphSets(std::move(layers), std::move(graphSets),
        "default", {}, {}, error), error.c_str());
    return controller;
}

bool IsCleared(const VansBindingContractRenderNode& node)
{
    const auto& state = node.m_VertexDeformationState;
    return !node.m_HasSkeletonBone && !node.m_AnimationEnabled &&
        state.featureMask == VANS_VERTEX_FEATURE_NONE && !state.poseSource &&
        !state.gpuBinding && state.submeshIndex == 0 &&
        !state.boneIDBuffer && !state.boneWeightBuffer;
}


void TestSkeletonSignatureMemoContract()
{
    const auto make = [](unsigned scenario)
    {
        Skeleton skeleton;
        skeleton.sourceSkeletonGuid = "signature-contract";
        for (int index = 0; index < 4; ++index)
        {
            BoneInfo bone;
            bone.guid = "b-" + std::to_string(index);
            bone.canonicalPath = "/root/b" + std::to_string(index);
            bone.parentIndex = index == 0 ? -1 : 0;
            bone.localTransform = glm::mat4(1);
            bone.localTransform[3][0] = float(index) * .25f;
            skeleton.bones.push_back(bone);
        }
        Skeleton::VirtualBoneLink link;
        link.boneIndex = 3; link.sourceBoneIndex = 1; link.targetBoneIndex = 2;
        skeleton.virtualBoneLinks.push_back(link);
        const auto bits = [](float& target, std::uint32_t value) { std::memcpy(&target, &value, sizeof(value)); };
        switch (scenario)
        {
        case 1: skeleton.sourceSkeletonGuid += "x"; break;
        case 2: skeleton.bones[0].guid += "x"; break;
        case 3: skeleton.bones[1].canonicalPath += "x"; break;
        case 4: skeleton.bones[2].parentIndex = 1; break;
        case 5: skeleton.bones[3].localTransform[2][1] = .5f; break;
        case 6: skeleton.bones.pop_back(); break;
        case 7: { auto bone = skeleton.bones.back(); bone.guid = "extra"; bone.canonicalPath = "/root/extra"; bone.parentIndex = 2; skeleton.bones.push_back(bone); break; }
        case 8: std::swap(skeleton.bones[1], skeleton.bones[2]); break;
        case 9: skeleton.virtualBoneLinks[0].boneIndex = 2; break;
        case 10: skeleton.virtualBoneLinks[0].sourceBoneIndex = 0; break;
        case 11: skeleton.virtualBoneLinks[0].targetBoneIndex = 1; break;
        case 12: link.boneIndex = 2; link.sourceBoneIndex = 0; link.targetBoneIndex = 1; skeleton.virtualBoneLinks.push_back(link); break;
        case 13: skeleton.virtualBoneLinks.clear(); break;
        case 14: bits(skeleton.bones[0].localTransform[0][1], 0x80000000u); break;
        case 15: bits(skeleton.bones[3].localTransform[1][1], 0x7fc01234u); break;
        case 16: skeleton.signature = 123; skeleton.bones[0].name = "ignored display"; skeleton.bones[0].offsetMatrix = glm::mat4(2); skeleton.globalInverseTransform = glm::mat4(2); break;
        case 17: skeleton.bones.clear(); break;
        case 18: link.boneIndex = 2; link.sourceBoneIndex = 0; link.targetBoneIndex = 1; skeleton.virtualBoneLinks.insert(skeleton.virtualBoneLinks.begin(), link); break;
        case 19: bits(skeleton.bones[3].localTransform[3][3], 0x7f800000u); break;
        case 20: skeleton.sourceSkeletonGuid.clear(); break;
        case 21: skeleton.bones[0].guid = std::string("b-\0z", 4); break;
        case 22: skeleton.bones[1].canonicalPath = std::string("path\0tail", 9); break;
        case 23: skeleton.bones[2].parentIndex = -2; break;
        }
        return skeleton;
    };
    constexpr std::array<std::uint64_t,24> expected = { 0xd0b12f3a05f4d731ull, 0xe06fedb7f144c4c5ull, 0xa6f13997a7fca685ull, 0xb90b964c520daa05ull, 0x7b21b4dae90161b0ull, 0xfdf9c2184242bbecull, 0xc940f59484b2f925ull, 0xaf9dc5f9cad81b4ull, 0xb3de148392088697ull, 0x499404890246b4a6ull, 0xf1abc041a7710632ull, 0x30b68331afbf1aa0ull, 0x81dfbb50ca1b8a91ull, 0xcb205c9e1b83d784ull, 0xbdc3c8cb7fd54fb1ull, 0xf89ce52a32eada3ull, 0xd0b12f3a05f4d731ull, 0xf7555a0476d3aa82ull, 0x8f94f37407635bc1ull, 0xd45a90a6eb5fa671ull, 0x261573c154838b58ull, 0x8d28a874d8c67f8bull, 0x239860cfa7338557ull, 0x7bba939a05543742ull };
    std::optional<Skeleton> reused;
    for (unsigned round = 0; round < 3; ++round)
        for (unsigned scenario = 0; scenario < expected.size(); ++scenario)
        {
            reused.emplace(make(scenario));
            for (unsigned repeat = 0; repeat < 3; ++repeat)
                Require(reused->ComputeSignature() == expected[scenario], "Skeleton signature changed or retained stale inputs");
        }
    std::vector<Skeleton> churn;
    for (unsigned i = 0; i < 40; ++i) churn.push_back(make(i % expected.size()));
    for (unsigned i = 0; i < churn.size(); ++i)
        Require(churn[i].ComputeSignature() == expected[i % expected.size()], "Signature memo eviction changed identity");
    std::atomic<bool> correct{true};
    std::vector<std::thread> workers;
    for (unsigned worker = 0; worker < 4; ++worker)
        workers.emplace_back([&]
        {
            std::optional<Skeleton> value;
            for (unsigned round = 0; round < 4; ++round)
                for (unsigned scenario = 0; scenario < expected.size(); ++scenario)
                {
                    value.emplace(make(scenario));
                    if (value->ComputeSignature() != expected[scenario]) correct.store(false);
                }
        });
    for (auto& worker : workers) worker.join();
    Require(correct.load(), "Concurrent signature calculation changed identity");
    std::cout << "SKELETON_SIGNATURE_MEMO_CONTRACT_PASS golden=24 reuse=72 eviction=40 threads=4 canonical=unchanged\n";
}

void TestBindingAndEvaluation()
{
    VkDevice device = VK_NULL_HANDLE;
    VansMesh exactMesh, wrongPathMesh, nameMesh, pathMesh, unmatchedMesh;
    exactMesh.m_SourceNodeName = "Door";
    exactMesh.m_SourceNodePath = "/Root/Door";
    wrongPathMesh.m_SourceNodeName = "Door";
    wrongPathMesh.m_SourceNodePath = "/Wrong/Door";
    nameMesh.m_SourceNodeName = "Door";
    pathMesh.m_SourceNodeName = "OtherName";
    pathMesh.m_SourceNodePath = "/Root/Door";
    unmatchedMesh.m_SourceNodeName = "Other";
    unmatchedMesh.m_SourceNodePath = "/Other";
    VansBindingContractRenderNode owner(device), exact(device), wrongPath(device),
        nameOnly(device), pathOnly(device), unmatched(device), noMesh(device), invalid(device);
    exact.SetMesh(&exactMesh);
    wrongPath.SetMesh(&wrongPathMesh);
    nameOnly.SetMesh(&nameMesh);
    pathOnly.SetMesh(&pathMesh);
    unmatched.SetMesh(&unmatchedMesh);
    invalid.SetMesh(&exactMesh);
    invalid.ShareTransform(UINT32_MAX);
    struct OwnedScene
    {
        VansScene scene;
        ~OwnedScene() { scene.UnloadScene(nullptr); }
    } owned;
    auto pendingAnimation = std::make_unique<VansAnimationNode>("BindingContract");
    auto& animation = *pendingAnimation;
    animation.SetSkeleton(MakeSkeleton("binding-contract"));
    animation.SetTransformID(owner.m_TransformID);
    auto ownerTransform = VansTransformStore::Read(owner.m_TransformID);
    ownerTransform.m_Position = glm::vec3(10, 20, 30);
    VansTransformStore::Write(owner.m_TransformID, ownerTransform);
    const auto initialWrongPath = VansTransformStore::Read(wrongPath.m_TransformID).m_Position;
    auto pendingBinding = std::make_unique<VansAnimationRenderBinding>();
    auto& gpuBinding = *pendingBinding;
    VansVKBuffer idBuffer, weightBuffer;
    const std::vector<VansBindingContractRenderNode*> observed{
        &exact, &wrongPath, &nameOnly, &pathOnly, &unmatched, &noMesh, &invalid};
    for (auto* node : observed)
    {
        node->SetSkeletonBoneEnabled(true);
        node->SetAnimationEnabled(true);
        node->SetVertexDeformationState({VANS_VERTEX_FEATURE_SKELETAL_SKINNING,
            &animation, &gpuBinding, 7, &idBuffer, &weightBuffer});
        node->ResetObservation();
    }
    const std::vector<VansRenderNode*> nodes{nullptr, &exact, &wrongPath, &nameOnly,
        &pathOnly, &unmatched, &noMesh, &invalid, &exact};
    gpuBinding.SetRenderNodes(nodes, animation);
    Require(gpuBinding.GetRenderNodes() == nodes && gpuBinding.GetRenderNodes().front() == nullptr,
        "Render association order/null/duplicates changed");
    for (const auto* node : observed)
        Require(node->m_AnimationEnabled && node->markCount == 0,
            "Binding without a Controller changed render state");
    Require(animation.SetController(MakeController(true)), "Controller binding rejected");
    gpuBinding.RebuildNodeTransformBindings(animation);
    for (const auto* node : {&exact, &wrongPath, &nameOnly, &pathOnly})
        Require(IsCleared(*node) && node->AllSlotsDirty(),
            "Matched node did not immediately clear skinning and dirty every descriptor slot");
    Require(exact.markCount == 2 && wrongPath.markCount == 1 &&
        nameOnly.markCount == 1 && pathOnly.markCount == 1,
        "Binding duplicates or path/name admission changed");
    for (const auto* node : {&unmatched, &noMesh, &invalid})
        Require(node->m_AnimationEnabled && node->markCount == 0 &&
            node->m_VertexDeformationState.boneIDBuffer == &idBuffer,
            "Unmatched/missing mesh/invalid transform state was changed");

    Require(owned.scene.RegisterAnimationRuntime(&animation, std::move(pendingBinding)),
        "Scene rejected animation registration");
    pendingAnimation.release();
    animation.Play({VansAnimationEvaluationPurpose::EditorPreview, 0.0f});
    for (const auto purpose : {VansAnimationEvaluationPurpose::EditorPreview,
        VansAnimationEvaluationPurpose::Gameplay})
    {
        const auto beforePrepare = VansTransformStore::GetRevision();
        animation.PrepareAnimationFrame({purpose, 0.125f});
        Require(VansTransformStore::GetRevision() == beforePrepare + 4,
            "Prepare phase lost sampled transforms or changed duplicate writes");
        const auto beforeGather = VansTransformStore::GetRevision();
        animation.GatherAnimationWorldQueries();
        Require(VansTransformStore::GetRevision() == beforeGather,
            "Gather unexpectedly wrote node transforms");
        animation.ResolveAnimationWorldQueries({});
        Require(VansTransformStore::GetRevision() == beforeGather + 4,
            "Resolve phase lost transforms when no world queries exist");
        const auto& samples = animation.GetController()->GetSampledNodeTransforms();
        Require(samples.size() == 1, "Node track fixture did not produce one sample");
        const glm::vec3 expected = glm::vec3(samples.front().modelTransform[3]) + ownerTransform.m_Position;
        for (const auto* node : {&exact, &nameOnly, &pathOnly})
            Require(glm::length(VansTransformStore::Read(node->m_TransformID).m_Position - expected) < 0.00001f,
                "Node track was not composed with the current owner transform");
        Require(VansTransformStore::Read(wrongPath.m_TransformID).m_Position == initialWrongPath,
            "Nonempty unmatched path incorrectly fell back to the node name");
        Require(VansTransformStore::Read(owner.m_TransformID).m_Position == ownerTransform.m_Position,
            "A node track moved the owner without root motion");
    }

    auto* original = animation.GetController();
    auto previous = MakeController(false);
    auto* previousSentinel = previous.get();
    for (auto* node : observed) node->ResetObservation();
    Require(!owned.scene.ExchangeAnimationRuntimeController(&animation, nullptr, previous) &&
        previous.get() == previousSentinel && animation.GetController() == original,
        "Null replacement changed Controller ownership");
    Skeleton otherSkeleton = MakeSkeleton("other-skeleton");
    VansCompiledAnimationRig rig;
    rig.name = "OtherRig";
    rig.skeleton = &otherSkeleton;
    rig.skeletonGuid = otherSkeleton.sourceSkeletonGuid;
    rig.skeletonSignature = otherSkeleton.ComputeSignature();
    auto rejected = MakeController(true);
    std::string error;
    Require(rejected->SetAnimationRig(std::move(rig), {}, error), error.c_str());
    rejected->SetRuntimeSkeleton(std::make_unique<Skeleton>(MakeSkeleton("incompatible-runtime")));
    const auto skeletonSignature = animation.GetSkeleton().ComputeSignature();
    Require(!owned.scene.ExchangeAnimationRuntimeController(&animation, std::move(rejected), previous) &&
        previous.get() == previousSentinel && animation.GetController() == original &&
        animation.GetSkeleton().ComputeSignature() == skeletonSignature,
        "Failed Rig bind changed Controller ownership or failed to restore Skeleton");
    for (const auto* node : observed)
        Require(node->markCount == 0, "Rejected replacement rebuilt render descriptors");
    const auto beforeRejectedFrame = VansTransformStore::GetRevision();
    animation.Update({VansAnimationEvaluationPurpose::EditorPreview, 0.0f});
    Require(VansTransformStore::GetRevision() == beforeRejectedFrame + 8,
        "Rejected replacement discarded the old node-transform bindings");

    Require(owned.scene.ExchangeAnimationRuntimeController(&animation, MakeController(false), previous) && previous.get() == original,
        "Successful replacement did not return the old Controller");
    const auto beforeEmptyFrame = VansTransformStore::GetRevision();
    animation.Play({VansAnimationEvaluationPurpose::EditorPreview, 0.0f});
    Require(VansTransformStore::GetRevision() == beforeEmptyFrame,
        "Controller without node tracks retained old transform bindings");
    Require(IsCleared(exact) && exact.markCount == 0,
        "Replacement without node tracks restored skinning or dirtied descriptors");

    auto rollback = std::move(previous);
    Require(owned.scene.ExchangeAnimationRuntimeController(&animation, std::move(rollback), previous) &&
        animation.GetController() == original && previous && exact.markCount == 2,
        "Preview-style Controller rollback did not restore bindings immediately");
    const auto beforeRollback = VansTransformStore::GetRevision();
    animation.Update({VansAnimationEvaluationPurpose::EditorPreview, 0.0f});
    Require(VansTransformStore::GetRevision() == beforeRollback + 8,
        "Controller rollback did not restore same-frame sampled transforms");

    VansCompiledAnimationRig targetRig;
    targetRig.skeleton = &animation.GetSkeleton();
    targetRig.skeletonGuid = animation.GetSkeleton().sourceSkeletonGuid;
    targetRig.skeletonSignature = animation.GetSkeleton().ComputeSignature();
    Require(animation.GetController()->SetAnimationRig(std::move(targetRig), {}, error), error.c_str());
    VansRetargetRuntimeDesc desc;
    desc.debugDraw = true;
    desc.translationScaleMode = VansRetargetTranslationScaleMode::Explicit;
    desc.translationScale = 1.0f;
    Require(animation.ConfigureRetargetSource(animation.GetSkeleton(), MakeController(true), desc, error), error.c_str());
    exact.SetEnabled(false);
    const auto audit = owned.scene.CreateAnimationFrameContext(animation, VansAnimationEvaluationPurpose::EditorPreview);
    Require(audit.retargetAuditRenderNodeCount == 9 && audit.retargetAuditEnabledRenderNodeCount == 6,
        "Retarget audit lost null/duplicate/disabled Render facts");
    animation.Play(audit);
    Require(!animation.NeedsRetargetPoseAudit(), "Play did not audit the first successful retarget pose");
    const auto ordinary = owned.scene.CreateAnimationFrameContext(animation, VansAnimationEvaluationPurpose::Gameplay, 0.25f);
    Require(ordinary.deltaTime == 0.25f && ordinary.retargetAuditRenderNodeCount == 0 &&
        ordinary.retargetAuditEnabledRenderNodeCount == 0, "Ordinary frame retained unnecessary Render audit facts");
    for (auto* node : observed) node->ResetObservation();
    Require(animation.ExchangeRetargetSourceController(MakeController(true), previous), "Source swap rejected");
    for (const auto* node : observed)
        Require(node->markCount == 0, "Source controller swap rebuilt target Render bindings");

    gpuBinding.SetRenderNodes({nullptr}, animation);
    Require(owned.scene.GetAnimationRenderNodes(&animation).size() == 1 &&
        !owned.scene.GetAnimationRenderNodes(&animation).front(),
        "Single null binding was normalized into an empty collection");
    gpuBinding.SetRenderNodes({}, animation);
    Require(owned.scene.GetAnimationRenderNodes(&animation).empty(), "Explicit empty binding did not clear the collection");
}
}

bool RunAnimationRenderBindingContractTests()
{
    try
    {
        TestSkeletonSignatureMemoContract();
        TestBindingAndEvaluation();
        std::cout << "ANIMATION_RENDER_BINDING_PASS admission=path_or_name sampling=path_first "
            "duplicates=preserved prepare_resolve=same_frame rejection=atomic empty_tracks=no_restore\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "ANIMATION_RENDER_BINDING_FAIL " << error.what() << '\n';
        return false;
    }
}

namespace
{
PFN_vkUpdateDescriptorSets originalDescriptorUpdate = nullptr;
std::array<VkBuffer, 5> writtenBuffers{};
std::map<std::pair<VkDescriptorSet,std::uint32_t>,VkBuffer> writtenDescriptorBuffers;
std::uint32_t descriptorWrites = 0;
VKAPI_ATTR void VKAPI_CALL ObserveDescriptorUpdate(VkDevice device, std::uint32_t count,
    const VkWriteDescriptorSet* writes, std::uint32_t copyCount, const VkCopyDescriptorSet* copies)
{
    descriptorWrites += count;
    for (std::uint32_t index = 0; index < count; ++index)
        if (writes[index].dstBinding < writtenBuffers.size() && writes[index].pBufferInfo)
        {
            writtenBuffers[writes[index].dstBinding] = writes[index].pBufferInfo->buffer;
            writtenDescriptorBuffers[{writes[index].dstSet,writes[index].dstBinding}]=writes[index].pBufferInfo->buffer;
        }
    originalDescriptorUpdate(device, count, writes, copyCount, copies);
}
struct DescriptorObservation
{
    DescriptorObservation() { originalDescriptorUpdate = VansGraphics::vkUpdateDescriptorSets; VansGraphics::vkUpdateDescriptorSets = ObserveDescriptorUpdate; }
    ~DescriptorObservation() { VansGraphics::vkUpdateDescriptorSets = originalDescriptorUpdate; }
};

struct ClothCommandObservation
{
    inline static ClothCommandObservation* active=nullptr;
    PFN_vkCmdCopyBuffer copy=VansGraphics::vkCmdCopyBuffer;
    PFN_vkCmdDispatch dispatch=VansGraphics::vkCmdDispatch;
    bool sampling=false;
    std::uint32_t copies=0,dispatches=0;
    static VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer command,VkBuffer source,VkBuffer destination,
        std::uint32_t count,const VkBufferCopy* regions)
    {
        if(active->sampling)++active->copies;
        active->copy(command,source,destination,count,regions);
    }
    static VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer command,std::uint32_t x,std::uint32_t y,std::uint32_t z)
    {
        if(active->sampling)++active->dispatches;
        active->dispatch(command,x,y,z);
    }
    ClothCommandObservation()
    {
        active=this;VansGraphics::vkCmdCopyBuffer=Copy;VansGraphics::vkCmdDispatch=Dispatch;
    }
    ~ClothCommandObservation()
    {
        VansGraphics::vkCmdCopyBuffer=copy;VansGraphics::vkCmdDispatch=dispatch;active=nullptr;
    }
    void Begin(){copies=dispatches=0;sampling=true;}
    void End(){sampling=false;}
};


}

void TestAnimationClothBindingGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot)
{
    using namespace VansGraphics;
    using namespace VansEngine;
    auto& project = Vans::VansProjectManager::Get();
    Require(!project.IsProjectLoaded(), "Cloth fixture requires an unopened project manager");
    struct ProjectGuard { Vans::VansProjectManager& project; ~ProjectGuard() { project.CloseProject(); } } projectGuard{project};
    Vans::VansProjectOpenRequest request;
    request.m_ProjectRootPath = projectRoot;
    request.m_Options.m_UpdateRecentProjects = false;
    request.m_Options.m_AssetLoadMode = Vans::VansProjectAssetLoadMode::None;
    const auto opened = project.OpenProject(request);
    Require(opened.m_Opened, opened.m_Message.c_str());
    auto& physics = VansPhysicsSystem::GetInstance();
    struct Services
    {
        bool physicsOwned = !VansPhysicsNativeAccess::Physics(VansPhysicsSystem::GetInstance());
        VansGraphicsDevice* previousDevice = m_GraphicsDevice;
#ifdef _DEBUG
        VansFramePhase previousPhase = g_CurrentFramePhase;
#endif
        ~Services()
        {
            if (physicsOwned) VansPhysicsSystem::GetInstance().Shutdown();
            m_GraphicsDevice = previousDevice;
#ifdef _DEBUG
            g_CurrentFramePhase = previousPhase;
#endif
        }
    } services;
    Require(!services.physicsOwned || physics.Initialize(), "Cloth fixture PhysX initialization failed");
    m_GraphicsDevice = &device;
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    VansMesh mesh(true, false);
    {
        struct InputFile
        {
            std::filesystem::path path = std::filesystem::temp_directory_path() /
                ("ForestAnimationCloth_" + std::to_string(GetCurrentProcessId()) + ".obj");
            ~InputFile() { std::error_code error; std::filesystem::remove(path, error); }
        } input;
        { std::ofstream file(input.path); file <<
            "v -1 1 0\nv 1 1 0\nv -1 -1 0\nv 1 -1 0\n"
            "vt 0 0\nvt 1 0\nvt 0 1\nvt 1 1\nvn 0 0 1\n"
            "f 1/1/1 3/3/1 2/2/1\nf 2/2/1 3/3/1 4/4/1\n";
            Require(bool(file), "Cloth fixture mesh write failed"); }
        mesh.LoadMesh(device.GetLogicDevice(), device.GetGraphicsQueue(),
            &device.GetImmediateGraphicsCommandBuffer(), input.path.string());
    }
    Require(mesh.GetMeshVertexStride() == 16 && mesh.GetMeshVertexCount() == 4 &&
        mesh.HasCPUPlacementData(), "Cloth fixture must use the real imported 16-byte mesh ABI");
    auto nativeDevice = device.GetLogicDevice();
    auto& clothShaders=VansShaderManager::Get();
    struct ClothShadersLifetime
    {
        VansShaderManager& shaders;VansVKDevice& device;
        ~ClothShadersLifetime()
        {
            device.WaitForIdle();
#ifdef _DEBUG
            const auto previousRole=g_CurrentThreadRole;VANS_INIT_RENDER_THREAD();
#endif
            for(const auto* name:{"ClothSurfaceFrames","ClothSkinCache","ClothPackVertices"})shaders.RemoveUnpublishedShaderAtIdle(name);
#ifdef _DEBUG
            g_CurrentThreadRole=previousRole;
#endif
        }
    } clothShadersLifetime{clothShaders,device};
    clothShaders.RegisterComputeShaderFile("ClothSurfaceFrames","EngineAssets/Shaders/ClothDeformation","ClothSurfaceFrames.comp");
    clothShaders.RegisterComputeShaderFile("ClothSkinCache","EngineAssets/Shaders/ClothDeformation","ClothSkinCache.comp");
    clothShaders.RegisterComputeShaderFile("ClothPackVertices","EngineAssets/Shaders/ClothDeformation","ClothPackVertices.comp",16);
    const auto engineRoot=project.GetPathResolver().GetEngineRoot();
    Require(clothShaders.LoadAll(engineRoot,Vans::VansDerivedArtifactLayout::EngineShaderCache(engineRoot).path,nativeDevice),"Cloth GPU fixture shader load failed");
    const auto& raw=mesh.GetMeshRawPositionData();
    std::vector<std::uint32_t> pinned;
    for (std::uint32_t v=0;v<mesh.GetMeshVertexCount();++v) if (raw[v*8+1]==1.0f) pinned.push_back(v);
    VansClothMeshInput source{&raw,&mesh.GetMeshRawTexCoordData(),&mesh.GetMeshTriangleIndex(),
        mesh.GetMeshVertexCount(),mesh.GetMeshVertexStride(),glm::mat4(1)};
    VansClothSettings settings;settings.gravityScale=0;settings.dragCoefficient=settings.liftCoefficient=0;
    std::string error,fingerprint;
    Require(VansClothGeometryFingerprint(source,fingerprint,error),error.c_str());
    auto prepared=std::make_shared<VansClothPreparedMesh>();
    Require(VansPrepareClothMesh(source,fingerprint,{},pinned,settings,std::nullopt,*prepared,error),error.c_str());
    Require(prepared->dynamicEdges.size()==4,"Cloth dynamic edge cache retained the fully fixed top edge");
    {
        VansClothWorld contactWorld;VansClothFrameInput input;
        input.instance=contactWorld.Create(prepared,settings,error);input.pinnedWorld=prepared->pinnedLocalPositions;
        Require(input.instance.IsValid(),error.c_str());
        std::vector<glm::vec3> rest;VansClothRestPositions(*prepared,input.rootWorld,rest);
        std::size_t freeParticle=rest.size();float clearance=0;
        for(std::size_t particle=0;particle<rest.size();++particle)
        {
            if(prepared->initialWorldParticles[particle].w==0)continue;
            float nearest=(std::numeric_limits<float>::max)();
            for(const auto& pin:input.pinnedWorld)nearest=std::min(nearest,glm::distance(rest[particle],pin));
            if(nearest>clearance){clearance=nearest;freeParticle=particle;}
        }
        const float radius=.01f,contactDistance=radius+settings.thickness+prepared->surfaceEnvelope;
        Require(freeParticle<rest.size() && clearance>contactDistance+.001f,"Cloth contact transition needs a free receiver away from pins");
        const auto sample=[&]
        {
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
            Require(AdvanceClothFrame(contactWorld,0,1.0/120,8,{input},error),error.c_str());
            const auto positions=*contactWorld.PresentationPositions(input.instance);
            for(std::size_t pin=0;pin<input.pinnedWorld.size();++pin)
                Require(positions[prepared->pinnedParticles[pin]]==input.pinnedWorld[pin],"Cloth contact path changed a fixed pin");
            return positions;
        };
        Require(sample()[freeParticle]==rest[freeParticle],"Empty Cloth contacts changed the rest presentation");
        auto invalid=input;invalid.pinnedWorld.front().x=std::numeric_limits<float>::quiet_NaN();
        Require(!contactWorld.ValidateInput(invalid,error),"Empty contacts skipped finite pin validation");
        invalid=input;invalid.capsuleSpherePairs={0,0};
        Require(!contactWorld.ValidateInput(invalid,error),"Empty contacts skipped capsule endpoint validation");
        input.spheresWorld.emplace_back(rest[freeParticle],radius);
        Require(contactWorld.ValidateInput(input,error),error.c_str());
        const auto projected=sample();
        Require(contactWorld.Diagnostics(input.instance)->contacts>0 &&
            glm::distance(projected[freeParticle],rest[freeParticle])>=contactDistance-1.e-4f,
            "Cloth contacts did not activate after an empty-shape frame");
        input.spheresWorld.clear();
        Require(sample()[freeParticle]==rest[freeParticle],"Empty Cloth contacts retained the previous sphere projection");
        std::cout<<"CLOTH_EMPTY_CONTACT_PASS empty_sphere_empty=preserved pins=preserved finite_and_indices=validated\n";
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    }
    auto skeleton=MakeSkeleton("ClothGpuSkeleton");
    BoneInfo bone;bone.id=1;bone.parentIndex=0;bone.name="pin";bone.guid="exact-pin-guid";bone.canonicalPath="/root/pin";
    skeleton.bones.push_back(bone);skeleton.bones[0].children.push_back(1);skeleton.BuildTopologicalOrder();skeleton.RebuildIdentityMapsAndSignature();
    std::vector<glm::mat4> reference;
    Require(VansPoseMath::BuildReferenceModelTransforms(skeleton,reference,&error),error.c_str());
    std::vector<VansClothPinSkinData> skin(pinned.size());
    for (std::size_t p=0;p<pinned.size();++p)
        Require(VansClothBindingResolver::Resolve(skeleton,{{bone.guid,1}},reference,
            prepared->pinnedLocalPositions[p],skin[p],error),error.c_str());
    VansClothPinSkinData rejected;
    Require(!VansClothBindingResolver::Resolve(skeleton,{{bone.name,1}},reference,{},rejected,error),
        "Cloth bone binding accepted a name fallback");
    VansClothWorld world;
    // A millimetre mesh in uniform free fall has large absolute travel but no
    // local deformation. Its tessellation must not exhaust the integration budget.
    {
        auto tinySource=source;tinySource.model=glm::scale(glm::mat4(1),glm::vec3(.0005f));
        auto freeSettings=settings;freeSettings.gravityScale=1;freeSettings.damping=0;
        std::string tinyFingerprint;
        Require(VansClothGeometryFingerprint(tinySource,tinyFingerprint,error),error.c_str());
        auto tiny=std::make_shared<VansClothPreparedMesh>();
        Require(VansPrepareClothMesh(tinySource,tinyFingerprint,{},{},freeSettings,std::nullopt,*tiny,error),error.c_str());
        VansClothWorld translation;
        VansClothFrameInput input;input.instance=translation.Create(tiny,freeSettings,error);input.rootWorld=tinySource.model;
        Require(input.instance.IsValid(),error.c_str());
        VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
        Require(!translation.MeasureStretchRatio(input.instance),"Uninitialized Cloth fabricated a stretch sample");
        unsigned maximumSamples=0;
        for(unsigned tick=0;tick<180;++tick)
        {
            Require(translation.BeginAdvance(1.0/120,1.0/120,8,{input},error),error.c_str());
            Require(!translation.MeasureStretchRatio(input.instance),"Pending Cloth exposed worker-owned diagnostic data");
            Require(translation.CompleteAdvance(error),error.c_str());
            const auto& status=*translation.Diagnostics(input.instance);
            Require(status.state==VansClothInstanceState::Active && status.diagnostic.empty(),
                ("Uniform free fall failed at tick "+std::to_string(tick)+": "+status.diagnostic).c_str());
            const auto stretch=translation.MeasureStretchRatio(input.instance);
            Require(stretch && *stretch<1.02f,"Uniform free fall deformed the tiny Cloth surface");
            Require(translation.MeasureStretchRatio(input.instance)==stretch,"Diagnostic read changed the completed Cloth sample");
            maximumSamples=std::max(maximumSamples,status.substeps);
        }
        std::cout<<"[ClothTranslation] maximumSamples="<<maximumSamples<<" finalY="
            <<translation.PresentationPositions(input.instance)->front().y<<" minimumEdge="<<tiny->minimumEdgeLength<<std::endl;
        Require(translation.PresentationPositions(input.instance)->front().y<-5,
            "Fine Cloth did not complete the free-fall motion");
        Require(translation.Destroy(input.instance),"Completed Cloth could not retire its instance");
        Require(!translation.MeasureStretchRatio(input.instance),"Retired Cloth exposed a stretch sample");
        std::cout<<"CLOTH_TRANSLATION_INVARIANT_PASS edgeMeters=.001 ticks=180 maximumSamples="<<maximumSamples<<'\n';
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    }
    {
        struct Jobs
        {
            bool owned=!Vans::VansJobSystem::Get().IsRunning();
            Jobs(){if(owned)Vans::VansJobSystem::Get().Initialize(2);}
            ~Jobs(){if(owned)Vans::VansJobSystem::Get().Shutdown();}
        } jobs;
        VansClothWorld solo,mixed;
        auto quietSettings=settings;quietSettings.gravityScale=1;quietSettings.dragCoefficient=.1f;
        auto busySettings=settings;busySettings.dragCoefficient=.4f;busySettings.liftCoefficient=.1f;busySettings.selfCollisionDistance=.001f;
        VansClothFrameInput quiet,busy;
        quiet.instance=solo.Create(prepared,quietSettings,error);Require(quiet.instance.IsValid(),error.c_str());
        const auto mixedQuiet=mixed.Create(prepared,quietSettings,error);Require(mixedQuiet.IsValid(),error.c_str());
        busy.instance=mixed.Create(prepared,busySettings,error);Require(busy.instance.IsValid(),error.c_str());
        quiet.wind.direction={0,0,1};quiet.wind.speedMetersPerSecond=3;
        busy.wind.direction={0,0,1};busy.wind.speedMetersPerSecond=12;busy.pinnedWorld=prepared->pinnedLocalPositions;
        VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
        for(unsigned tick=0;tick<30;++tick)
        {
            const glm::vec3 offset(.004f*tick,0,0);quiet.rootWorld=glm::translate(glm::mat4(1),offset);
            quiet.pinnedWorld.clear();for(const auto& p:prepared->pinnedLocalPositions)quiet.pinnedWorld.push_back(p+offset);
            auto copy=quiet;copy.instance=mixedQuiet;
            Require(AdvanceClothFrame(solo,1.0/120,1.0/120,8,{quiet},error),error.c_str());
            Require(AdvanceClothFrame(mixed,1.0/120,1.0/120,8,{copy,busy},error),error.c_str());
            Require(solo.Diagnostics(quiet.instance)->diagnostic.empty() && mixed.Diagnostics(mixedQuiet)->diagnostic.empty(),
                "Independent quiet Cloth failed beside a different wind load");
            Require(solo.Diagnostics(quiet.instance)->substeps==mixed.Diagnostics(mixedQuiet)->substeps,
                "Another Cloth changed this instance's force sampling cadence");
            const auto& a=*solo.PresentationPositions(quiet.instance);const auto& b=*mixed.PresentationPositions(mixedQuiet);
            for(std::size_t p=0;p<a.size();++p)Require(glm::distance(a[p],b[p])<1.e-5f,
                "Parallel Cloth changed independent motion or shared state");
        }
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        std::cout<<"CLOTH_INSTANCE_INDEPENDENCE_PASS ticks=30 serial_vs_parallel=equivalent\n";
    }
    const auto instance=world.Create(prepared,settings,error),other=world.Create(prepared,settings,error);
    Require(instance.IsValid() && other.IsValid(),error.c_str());
    struct DescriptorFixture
    {
        VkDevice device;VkDescriptorSetLayout layout=VK_NULL_HANDLE;std::vector<VkDescriptorSet> sets;VansVKBuffer dummy;
        ~DescriptorFixture()
        {
            auto* descriptors=VansVKDescriptorManager::GetInstance();
            descriptors->DestroyDescriptorSet(sets);descriptors->ReleaseDescriptorSetLayout(layout);
            dummy.DestroyVulkanBuffer(device);
        }
    } descriptors{nativeDevice};
    VansDescriptorSetLayoutFactory::CreateAndAllocate_VertexDeformation(descriptors.layout,descriptors.sets);
    Require(descriptors.dummy.CreatVulkanBuffer(nativeDevice,64,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),"Cloth dummy allocation failed");
    auto* manager=VansVKDescriptorManager::GetInstance();manager->BeginDescriptorUpdate();
    for (std::uint32_t binding=0;binding<5;++binding)
        manager->WriteBufferDescriptor(descriptors.sets.front(),binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            {{descriptors.dummy.GetNativeBuffer(),0,64}});
    manager->CommitDescriptorUpdates();
    VansClothRenderBinding binding(prepared);
    VansClothRenderBinding referenceBinding(prepared);
    DescriptorObservation observation;
    Require(binding.Initialize(nativeDevice,descriptors.layout,descriptors.sets.front(),error),error.c_str());
    const auto bytes=mesh.GetMeshVertexCount()*mesh.GetMeshVertexStride();
    struct Readback
    {
        VkDevice device;VansVKBuffer buffer;
        ~Readback(){buffer.DestroyVulkanBuffer(device);}
    } readback{nativeDevice};
    Require(readback.buffer.CreatVulkanBuffer(nativeDevice,mesh.GetMeshVertexCount()*(24+sizeof(glm::vec4)),VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.buffer.PersistentMap(),"Cloth readback allocation failed");
    struct RenderScope
    {
#ifdef _DEBUG
        VansThreadRole role=g_CurrentThreadRole;VansFramePhase phase=g_CurrentFramePhase;
#endif
        RenderScope(){VANS_INIT_RENDER_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);}
        ~RenderScope(){
#ifdef _DEBUG
            g_CurrentThreadRole=role;g_CurrentFramePhase=phase;
#endif
        }
    };
    const glm::vec3 deltas[]={{0,0,0},{1.5f,2,0},{0,2,0},{-.5f,2,0},{-.45f,2,0},{-.4f,2,0}};
    std::vector<glm::vec4> accepted;VansRenderFrameId acceptedResetFrame;
    std::array<VkBuffer,2> slotBuffers{};
    std::vector<VansClothFrameInput> inputs(2);inputs[0].instance=instance;inputs[1].instance=other;
    for (auto& input:inputs) input.pinnedWorld=prepared->pinnedLocalPositions;
    const double authoredTick=double(1.f/120.f);
    for (std::uint32_t frameIndex=0;frameIndex<6;++frameIndex)
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
        for (std::size_t p=0;p<pinned.size();++p)
        {
            const auto& influence=skin[p].boneWeights[0];
            inputs[0].pinnedWorld[p]=glm::vec3(glm::translate(glm::mat4(1),deltas[frameIndex])*
                reference[influence.boneIndex]*glm::vec4(influence.boneLocalOffset,1));
        }
        Require(world.BeginAdvance(authoredTick,authoredTick,8,inputs,error),error.c_str());
        if(frameIndex==0)
        {
            std::string rejected;
            Require(world.HasPendingAdvance() && !world.Destroy(instance) && !world.ApplySettings(instance,settings,rejected) &&
                !world.BeginAdvance(authoredTick,authoredTick,8,inputs,rejected) &&
                world.PresentationPositions(instance)==nullptr && world.Diagnostics(instance)==nullptr,
                "In-flight Cloth frame exposed mutable state or allowed ownership changes");
        }
        Require(world.CompleteAdvance(error),error.c_str());
        Require(!world.HasPendingAdvance(),"Completed Cloth frame still reports pending work");
        if(frameIndex==0)
        {
            const auto preserved=*world.PresentationPositions(instance);
            std::string rejected;
            Require(!world.BeginAdvance(-1,authoredTick,8,inputs,rejected) && !world.HasPendingAdvance() &&
                *world.PresentationPositions(instance)==preserved,
                "Rejected Cloth frame start discarded the last valid presentation");
        }
        if(frameIndex==0) Require(world.Diagnostics(instance)->substeps==1 &&
            world.Diagnostics(instance)->microsteps>=1 &&
            world.Diagnostics(instance)->materialSweeps>=world.Diagnostics(instance)->microsteps &&
            world.Diagnostics(instance)->maximumStrain<1.e-4f && world.MeasureStretchRatio(instance).value_or(2.f)<1.0001f,
            "Unforced cloth changed the external sampling cadence or failed to converge to the rest shape");
        if(frameIndex==1) Require(world.Diagnostics(instance)->resetReason==VansClothResetReason::Teleported,
            "A discontinuous pin pose did not use the component teleport policy");
        const auto* result=world.PresentationPositions(instance);
        const auto* isolated=world.PresentationPositions(other);
        Require(result && isolated && world.Diagnostics().activeInstances==2,"Cloth world lost an instance");
        for (std::size_t p=0;p<pinned.size();++p)
        {
            Require(glm::distance((*result)[prepared->pinnedParticles[p]],inputs[0].pinnedWorld[p])<1.0e-5f,"Cloth presentation pin lagged the pose");
            Require(glm::distance((*isolated)[prepared->pinnedParticles[p]],prepared->pinnedLocalPositions[p])<1.0e-5f,"Cloth instances shared state");
        }
        VansRenderClothFrameData frame;
        Require(binding.BuildGpuFrame(*result,glm::mat4(1),settings.thickness,frame,error),error.c_str());
        VansRenderClothFrameData reference;
        Require(referenceBinding.BuildFrame(*result,glm::mat4(1),settings.thickness,reference,error),error.c_str());
        Require(frame.geometry->simulatedVertices.empty() && frame.geometry->currentWorldPositions.empty() &&
            frame.geometry->simulationParticles.size()==result->size(),"GPU Cloth reconstructed or uploaded full CPU geometry");
        VansRenderClothFrameData cached;
        Require(binding.BuildGpuFrame(*result,glm::mat4(1),settings.thickness,cached,error) && cached.geometry==frame.geometry,
            "Unchanged Cloth geometry was rebuilt instead of sharing immutable output");
        if(frameIndex==0)
        {
            // GPU 缓存直接比较不可变 pose；改一项必须发布新几何，模式切换也不能误命中。
            auto changed=*result;changed.front().x+=.01f;
            VansRenderClothFrameData edited,cpuMode,cpuCached,gpuMode,gpuCached;
            Require(binding.BuildGpuFrame(changed,glm::mat4(1),settings.thickness,edited,error) &&
                edited.geometry!=frame.geometry && glm::vec3(edited.geometry->simulationParticles.front())==changed.front(),
                "Cloth GPU pose cache ignored a changed particle");
            Require(binding.BuildFrame(*result,glm::mat4(1),settings.thickness,cpuMode,error) &&
                cpuMode.geometry->simulationParticles.empty() &&
                binding.BuildFrame(*result,glm::mat4(1),settings.thickness,cpuCached,error) && cpuCached.geometry==cpuMode.geometry,
                "Cloth CPU source cache was lost during a GPU-to-CPU transition");
            Require(binding.BuildGpuFrame(*result,glm::mat4(1),settings.thickness,gpuMode,error) &&
                !gpuMode.geometry->simulationParticles.empty() &&
                binding.BuildGpuFrame(*result,glm::mat4(1),settings.thickness,gpuCached,error) && gpuCached.geometry==gpuMode.geometry,
                "Cloth immutable GPU pose cache was lost during a CPU-to-GPU transition");
        }
        frame.historyResetFrame=VansRenderFrameId(frameIndex==0?1:2);
        // A discontinuity first appears in an extracted frame which never
        // reaches RenderThread, followed by a recorded but rejected frame.
        if(frameIndex==1) continue;
        {
            RenderScope renderScope;
            const auto slot=frameIndex%VansCommandRecordingConfig::MaximumFramesInFlight;
            Require(binding.PrepareSlot(slot,frame,error),error.c_str());
            VansDrawPacket packet;packet.descriptorSets.resize(4);
            Require(binding.ApplyGeometry(packet),"Cloth geometry did not reach the common draw packet");
            if (slotBuffers[slot]) Require(slotBuffers[slot]==packet.geometry.vertexBuffer,"Cloth slot buffer was reallocated");
            slotBuffers[slot]=packet.geometry.vertexBuffer;
            Require(packet.geometry.vertexBuffer!=mesh.GetDrawGeometry().vertexBuffer,"Cloth overwrote the shared asset geometry");
            const auto history=writtenDescriptorBuffers.at({packet.descriptorSets[3],VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO});
            auto& command=device.GetImmediateGraphicsCommandBuffer();
            Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Cloth command begin failed");
            VansClothRenderBinding::RecordUploads(command,{&binding});
            VkBufferMemoryBarrier transfer{};transfer.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            transfer.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT;transfer.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            transfer.srcQueueFamilyIndex=transfer.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;transfer.size=VK_WHOLE_SIZE;
            std::vector<VkBufferMemoryBarrier> transitions;
            for (auto buffer:{packet.geometry.vertexBuffer,history}) { transfer.buffer=buffer;transitions.push_back(transfer); }
            command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},transitions);
            command.CopyBuffer(packet.geometry.vertexBuffer,readback.buffer.GetNativeBuffer(),0,0,bytes);
            command.CopyBuffer(history,readback.buffer.GetNativeBuffer(),0,bytes,mesh.GetMeshVertexCount()*sizeof(glm::vec4));
            Require(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),nativeDevice,
                {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence),"Cloth GPU upload/readback failed");
            command.ResetCommandBuffer(false);
            readback.buffer.InvalidateMappedRange(0,readback.buffer.GetBufferSize());
            const auto current=VansTests::CheckClothGpuVertices(static_cast<const std::uint16_t*>(readback.buffer.GetMappedPtr()),reference);
            const auto& expectedPrevious=accepted.empty() || acceptedResetFrame!=frame.historyResetFrame?current:accepted;
            const auto* previous=static_cast<const std::uint8_t*>(readback.buffer.GetMappedPtr())+bytes;
            VansTests::CheckClothGpuHistory(previous,expectedPrevious);
            const bool accept=frameIndex!=2 && frameIndex!=4;
            binding.ResolveRecordedFrame(accept);
            if (accept) {accepted=current;acceptedResetFrame=frame.historyResetFrame;}
        }
    }
    Require(slotBuffers[0] && slotBuffers[1] && slotBuffers[0]!=slotBuffers[1],"Cloth frame slots alias vertex storage");
    {
        // Exercise actual proxy-frame skinning, the 24-byte tangent ABI, nonuniform
        // scale, moving/rotating roots, history reset and a rejected frame.
        auto proxySource=source;proxySource.vertexStrideBytes=24;
        proxySource.model=glm::scale(glm::mat4(1),glm::vec3(1.3f,.8f,1.1f));
        std::string proxyFingerprint;
        Require(VansClothGeometryFingerprint(proxySource,proxyFingerprint,error),error.c_str());
        VansClothSimulationMesh proxy;
        proxy.sourceBindingFingerprint=VansClothSimulationBindingFingerprint(proxyFingerprint,{},pinned);
        for(unsigned k=0;k<3;++k)proxy.triangles.push_back(std::uint32_t((*source.indices)[k]));
        for(unsigned v=0;v<source.vertexCount;++v)
        {
            VansClothSimulationMesh::SurfaceBinding e;e.weights={.2f,.3f,.5f};
            for(unsigned k=0;k<3;++k)if(proxy.triangles[k]==v){e.weights=glm::vec3(0);e.weights[k]=1;}
            proxy.surfaceBindings.push_back(e);
        }
        auto low=std::make_shared<VansClothPreparedMesh>();
        Require(VansPrepareClothMesh(proxySource,proxyFingerprint,{},pinned,settings,proxy,*low,error),error.c_str());
        Require(low->hasSurfaceSkinning && low->cookParticles.size()==3,"GPU proxy fixture lost its simulated surface mapping");
        VansClothRenderBinding gpu(low),cpu(low);
        Require(gpu.Initialize(nativeDevice,descriptors.layout,descriptors.sets.front(),error),error.c_str());
        VansRenderClothFrameData frozenFrame,frozenReference;
        std::vector<glm::vec4> lastAccepted;VansRenderFrameId lastReset;
        for(unsigned tick=0;tick<8;++tick)
        {
            auto model=glm::translate(glm::mat4(1),glm::vec3(18.2f,.7f,-3.6f))*
                glm::rotate(glm::mat4(1),.2f*tick,glm::vec3(0,1,0))*proxySource.model;
            std::vector<glm::vec3> positions;
            for(std::size_t p=0;p<low->simulationRestLocalPositions.size();++p)
            {
                auto point=glm::vec3(model*glm::vec4(low->simulationRestLocalPositions[p],1));
                point.z+=.12f*std::sin(float(tick)*.4f+float(p));positions.push_back(point);
            }
            VansRenderClothFrameData frame,reference;frame.model=reference.model=model;
            Require(gpu.BuildGpuFrame(positions,model,settings.thickness,frame,error),error.c_str());
            Require(cpu.BuildFrame(positions,model,settings.thickness,reference,error),error.c_str());
            frame.historyResetFrame=VansRenderFrameId(tick<4?1:2);
            if(tick==7){frozenFrame=frame;frozenReference=reference;}
            RenderScope renderScope;const auto slot=tick%VansCommandRecordingConfig::MaximumFramesInFlight;
            Require(gpu.PrepareSlot(slot,frame,error),error.c_str());
            VansDrawPacket packet;packet.descriptorSets.resize(4);Require(gpu.ApplyGeometry(packet),"GPU proxy draw missing");
            const auto history=writtenDescriptorBuffers.at({packet.descriptorSets[3],VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO});
            auto& command=device.GetImmediateGraphicsCommandBuffer();
            Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"GPU proxy record failed");
            VansClothRenderBinding::RecordUploads(command,{&gpu});
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
            const auto vertexBytes=source.vertexCount*24;
            command.CopyBuffer(packet.geometry.vertexBuffer,readback.buffer.GetNativeBuffer(),0,0,vertexBytes);
            command.CopyBuffer(history,readback.buffer.GetNativeBuffer(),0,vertexBytes,source.vertexCount*sizeof(glm::vec4));
            Require(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),nativeDevice,
                {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence),"GPU proxy readback failed");
            Require(command.ResetCommandBuffer(false),"GPU proxy reset failed");
            readback.buffer.InvalidateMappedRange(0,readback.buffer.GetBufferSize());
            auto current=VansTests::CheckClothGpuVertices(static_cast<const std::uint16_t*>(readback.buffer.GetMappedPtr()),reference);
            for(const auto& p:current)Require(glm::all(glm::greaterThanEqual(glm::vec3(p),frame.bounds.aabb.min)) &&
                glm::all(glm::lessThanEqual(glm::vec3(p),frame.bounds.aabb.max)),"GPU Cloth escaped its conservative CPU culling bound");
            const auto& previous=lastAccepted.empty() || lastReset!=frame.historyResetFrame?current:lastAccepted;
            VansTests::CheckClothGpuHistory(static_cast<const std::uint8_t*>(readback.buffer.GetMappedPtr())+vertexBytes,previous);
            const bool accept=tick!=2 && tick!=5;gpu.ResolveRecordedFrame(accept);
            if(accept){lastAccepted=std::move(current);lastReset=frame.historyResetFrame;}
        }
        {
            ClothCommandObservation commands;
            // 两个槽先追平同一接受姿态，随后冻结帧和 history reset 都不应重发相同数据。
            for(unsigned tick=8;tick<14;++tick)
            {
                if(tick==12)frozenFrame.historyResetFrame=VansRenderFrameId(3);
                RenderScope renderScope;const auto slot=tick%VansCommandRecordingConfig::MaximumFramesInFlight;
                Require(gpu.PrepareSlot(slot,frozenFrame,error),error.c_str());
                VansFrameSubmitNode producer,consumer;
                gpu.AppendUploadResources(producer);
                gpu.AppendDrawResources(consumer);
                if(tick>=10)Require(producer.resources.empty() && !consumer.resources.empty(),
                    "Frozen Cloth published phantom writes or dropped live draw resources");
                VansDrawPacket packet;packet.descriptorSets.resize(4);Require(gpu.ApplyGeometry(packet),"Frozen Cloth draw missing");
                const auto history=writtenDescriptorBuffers.at({packet.descriptorSets[3],VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO});
                auto& command=device.GetImmediateGraphicsCommandBuffer();
                Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Frozen Cloth record failed");
                commands.Begin();VansClothRenderBinding::RecordUploads(command,{&gpu});commands.End();
                if(tick>=10)Require(commands.copies==0 && commands.dispatches==0,"Frozen Cloth copied history or repeated deformation");
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
                ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
                const auto vertexBytes=source.vertexCount*24;
                command.CopyBuffer(packet.geometry.vertexBuffer,readback.buffer.GetNativeBuffer(),0,0,vertexBytes);
                command.CopyBuffer(history,readback.buffer.GetNativeBuffer(),0,vertexBytes,source.vertexCount*sizeof(glm::vec4));
                Require(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),nativeDevice,
                    {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence),"Frozen Cloth readback failed");
                Require(command.ResetCommandBuffer(false),"Frozen Cloth reset failed");
                readback.buffer.InvalidateMappedRange(0,readback.buffer.GetBufferSize());
                const auto current=VansTests::CheckClothGpuVertices(static_cast<const std::uint16_t*>(readback.buffer.GetMappedPtr()),frozenReference);
                VansTests::CheckClothGpuHistory(static_cast<const std::uint8_t*>(readback.buffer.GetMappedPtr())+vertexBytes,current);
                gpu.ResolveRecordedFrame(true);
            }
            std::cout<<"CLOTH_FROZEN_PUBLICATION_PASS slots=2 unchangedCopies=0 unchangedDispatches=0 phantomWrites=0 historyReset=preserved\n";
        }
        std::cout<<"CLOTH_GPU_SKIN_CACHE_PASS proxyParticles=3 renderVertices=4 stride=24 rotatingScaledRoot=1 rejectedFrames=2 bounds=conservative\n";
    }
    const auto clothesLine=std::filesystem::path(projectRoot)/"Assets/ClothesLine/ClothesLine.vprefab";
    if(std::filesystem::is_regular_file(clothesLine))
    {
        nlohmann::json prefab;std::ifstream(clothesLine)>>prefab;unsigned garments=0;
        for(const auto& entity:prefab.at("entities"))
        {
            const nlohmann::json *cloth=nullptr,*transform=nullptr;
            for(const auto& component:entity.at("components"))
            {
                if(component.at("type")=="Cloth")cloth=&component.at("data");
                if(component.at("type")=="Transform")transform=&component.at("data");
            }
            if(!cloth)continue;
            const auto name=entity.at("name").get<std::string>();
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            VansMesh imported(true,false);
            imported.LoadMesh(nativeDevice,device.GetGraphicsQueue(),&device.GetImmediateGraphicsCommandBuffer(),
                (clothesLine.parent_path()/"Meshes"/(name+".obj")).string(),true);
            Vans::VansSceneClothConfig config;
            Require(Vans::VansReadClothData(Vans::DecodeSerializedValueJson(*cloth),config,error),error.c_str());
            const auto& position=transform->at("position");
            const auto model=glm::translate(glm::mat4(1),glm::vec3(264.5f+position[0].get<float>(),
                30.4f+position[1].get<float>(),77.f+position[2].get<float>()));
            VansClothMeshInput input{&imported.GetMeshRawPositionData(),&imported.GetMeshRawTexCoordData(),&imported.GetMeshTriangleIndex(),
                imported.GetMeshVertexCount(),imported.GetMeshVertexStride(),model};
            std::vector<std::uint32_t> pins;for(const auto& pin:config.pins)pins.push_back(pin.vertex);
            auto garment=std::make_shared<VansClothPreparedMesh>();
            Require(VansPrepareClothMesh(input,config.geometryFingerprint,config.weldGroups,pins,config.settings,
                config.simulationMesh,*garment,error),error.c_str());
            VansClothRenderBinding gpu(garment),cpu(garment);
            Require(gpu.Initialize(nativeDevice,descriptors.layout,descriptors.sets.front(),error),error.c_str());
            Readback realReadback{nativeDevice};
            const VkDeviceSize vertexBytes=input.vertexCount*input.vertexStrideBytes;
            const VkDeviceSize historyBytes=input.vertexCount*sizeof(glm::vec4);
            Require(realReadback.buffer.CreatVulkanBuffer(nativeDevice,vertexBytes+historyBytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && realReadback.buffer.PersistentMap(),"Garment readback allocation failed");
            VansClothWorld garmentWorld;VansClothFrameInput simulation;
            simulation.instance=garmentWorld.Create(garment,config.settings,error);Require(simulation.instance.IsValid(),error.c_str());
            simulation.rootWorld=model;simulation.gravityWorld=physics.GetGravity();
            for(const auto& pin:garment->pinnedLocalPositions)simulation.pinnedWorld.emplace_back(model*glm::vec4(pin,1));
            std::vector<glm::vec4> lastAccepted;
            VansTests::ClothGpuErrorMetrics errors;
            for(unsigned tick=0;tick<24;++tick)
            {
                VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
                Require(AdvanceClothFrame(garmentWorld,tick?1.0/60:0,1.0/120,8,{simulation},error),error.c_str());
                const auto& positions=*garmentWorld.PresentationPositions(simulation.instance);
                VansRenderClothFrameData frame,reference;frame.model=reference.model=model;frame.entityGuid=reference.entityGuid=name;
                if(tick==12)Require(gpu.BuildFrame(positions,model,config.settings.thickness,frame,error),error.c_str());
                else Require(gpu.BuildGpuFrame(positions,model,config.settings.thickness,frame,error),error.c_str());
                Require(cpu.BuildFrame(positions,model,config.settings.thickness,reference,error),error.c_str());
                frame.historyResetFrame=VansRenderFrameId(1);
                RenderScope renderScope;const auto slot=tick%VansCommandRecordingConfig::MaximumFramesInFlight;
                Require(gpu.PrepareSlot(slot,frame,error),error.c_str());VansDrawPacket packet;packet.descriptorSets.resize(4);
                Require(gpu.ApplyGeometry(packet),"Garment draw geometry missing");
                const auto history=writtenDescriptorBuffers.at({packet.descriptorSets[3],VERTEX_DEFORMATION_BINDING_PREVIOUS_WORLD_SSBO});
                auto& command=device.GetImmediateGraphicsCommandBuffer();
                Require(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Garment command begin failed");
                VansClothRenderBinding::RecordUploads(command,{&gpu});
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
                ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
                command.CopyBuffer(packet.geometry.vertexBuffer,realReadback.buffer.GetNativeBuffer(),0,0,vertexBytes);
                command.CopyBuffer(history,realReadback.buffer.GetNativeBuffer(),0,vertexBytes,historyBytes);
                Require(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),nativeDevice,
                    {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence),"Garment readback submit failed");
                Require(command.ResetCommandBuffer(false),"Garment command reset failed");
                realReadback.buffer.InvalidateMappedRange(0,vertexBytes+historyBytes);
                auto current=VansTests::CheckClothGpuVertices(static_cast<const std::uint16_t*>(realReadback.buffer.GetMappedPtr()),reference,&errors);
                VansTests::CheckClothGpuHistory(static_cast<const std::uint8_t*>(realReadback.buffer.GetMappedPtr())+vertexBytes,
                    lastAccepted.empty() || tick==12 || tick==13?current:lastAccepted);
                const bool accept=tick!=2 && tick!=5;gpu.ResolveRecordedFrame(accept);
                if(accept)lastAccepted=std::move(current);
            }
            ++garments;std::cout<<"CLOTH_SOURCE_GPU_PASS garment="<<name<<" particles="<<garment->cookParticles.size()<<" render="<<input.vertexCount
                <<" positionErrorMax="<<errors.position<<" normalErrorMax="<<errors.normal<<" tangentErrorMax="<<errors.tangent<<" uvErrorMax="<<errors.uv<<std::endl;
        }
        Require(garments==9,"Cloth source GPU fixture lost actual garments");
    }
    VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
    Require(AdvanceClothFrame(world,10.5*authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics().steps==8 && world.Diagnostics().droppedSeconds>=1.99*authoredTick &&
        world.Diagnostics().accumulatorSeconds>0 && world.Diagnostics().accumulatorSeconds<authoredTick &&
        world.Diagnostics(instance)->resetReason==VansClothResetReason::None &&
        world.Diagnostics(other)->resetReason==VansClothResetReason::None,
        "A slow Cloth frame reset the shape instead of preserving motion and bounded fixed-step catch-up");
    std::cout<<"CLOTH_SLOW_FRAME_CONTINUITY_PASS ticks=8 fractionalRemainder=retained restReset=0\n";
    auto forceSettings=settings;forceSettings.dragCoefficient=.4f;forceSettings.gravityScale=1;
    Require(world.ApplySettings(instance,forceSettings,error),error.c_str());
    const auto preserved=*world.PresentationPositions(instance);
    inputs[0].gravityWorld={0,-1.e8f,0};
    Require(AdvanceClothFrame(world,authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics(instance)->state==VansClothInstanceState::Failed &&
        world.Diagnostics(instance)->diagnostic.find("integration budget exceeded")!=std::string::npos &&
        *world.PresentationPositions(instance)==preserved && world.Diagnostics().activeInstances==1,
        "An unsupported force exceeded the integration budget without freezing only its last valid surface");
    inputs[0].gravityWorld={0,-9.81f,0};
    Require(AdvanceClothFrame(world,authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics(instance)->state==VansClothInstanceState::Active,"Cloth did not recover after force input was corrected");
    const auto recovered=*world.PresentationPositions(instance);
    const auto pin=inputs[0].pinnedWorld.front();
    inputs[0].spheresWorld={{pin,.1f}};
    Require(AdvanceClothFrame(world,authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics(instance)->state==VansClothInstanceState::Failed &&
        world.Diagnostics(instance)->diagnostic.find("collision sphere")!=std::string::npos &&
        *world.PresentationPositions(instance)==recovered && world.Diagnostics().activeInstances==1,
        "A running pin/proxy conflict was not isolated before solving");
    inputs[0].spheresWorld={{pin+glm::vec3(-1,0,0),.1f},{pin+glm::vec3(1,0,0),.1f}};
    inputs[0].capsuleSpherePairs={0,1};
    Require(AdvanceClothFrame(world,authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics(instance)->state==VansClothInstanceState::Failed &&
        world.Diagnostics(instance)->diagnostic.find("collision capsule")!=std::string::npos,
        "A pin between capsule endpoints bypassed the hard attachment conflict check");
    inputs[0].spheresWorld.clear();inputs[0].capsuleSpherePairs.clear();
    Require(AdvanceClothFrame(world,authoredTick,authoredTick,8,inputs,error) &&
        world.Diagnostics(instance)->state==VansClothInstanceState::Active && world.Diagnostics().activeInstances==2,
        "Cloth did not recover after the manual proxy configuration was corrected");
    std::cout<<"CLOTH_INPUT_ISOLATION_PASS budget=frozen pinSphere=frozen pinCapsule=frozen recovery=active cadence=adaptive\n";
    Require(world.Destroy(instance) && !world.Destroy(instance) && world.InstanceCount()==1,"Cloth stale handle remained live");
    world.Clear();Require(world.InstanceCount()==0,"Cloth clear retained native instances");
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    std::cout<<"ANIMATION_CLOTH_GPU_PASS association=bone_guid_only frames=6 pins=2 instances=2 slots=2 history=accepted_only upload=readback clear=clean\n";
}

void TestAnimationRenderBindingGpu(VansGraphics::VansVKDevice& device)
{
    using namespace VansGraphics;
    VansAnimationRenderBinding binding;
    BoneMatricesSSBO initial{};
    initial.boneMatrices[0] = glm::mat4(1.0f);
    initial.boneMatrices[2] = initial.boneMatrices[7] = glm::mat4(1.0f);
    Require(binding.Initialize(device.GetLogicDevice(), 3, initial, "BindingGpuContract"),
        "Animation GPU initialization failed");
    auto matches = [](VansVKBuffer& buffer, const BoneMatricesSSBO& pose)
    {
        return buffer.GetBufferSize() == sizeof(pose) && buffer.GetMappedPtr() &&
            std::memcmp(buffer.GetMappedPtr(), &pose, sizeof(pose)) == 0;
    };
    for (std::uint32_t slot = 0; slot < 3; ++slot)
        Require(matches(binding.GetCurrentPoseBuffer(slot), initial) &&
            matches(binding.GetPreviousPoseBuffer(slot), initial), "Initial pose buffers differ");
    std::vector<std::vector<VertexBoneData>> weights(2);
    weights[0].resize(2);
    weights[0][0].boneIDs[0] = 2; weights[0][0].weights[0] = 0.75f;
    weights[0][1].boneIDs[0] = 7; weights[0][1].weights[0] = 1.0f;
    Require(binding.UploadSkinWeights(weights, "BindingGpuContract") && binding.GetSubmeshCount() == 2,
        "Skin buffer upload lost a submesh");
    const auto* ids = static_cast<const VertexBoneID*>(binding.GetBoneIdBuffer(0).GetMappedPtr());
    const auto* values = static_cast<const VertexBoneWeight*>(binding.GetBoneWeightBuffer(0).GetMappedPtr());
    for (std::size_t vertex = 0; vertex < weights[0].size(); ++vertex)
        for (std::uint32_t influence = 0; influence < 4; ++influence)
            Require(ids[vertex].boneIDs[influence] == std::max(0,weights[0][vertex].boneIDs[influence]) &&
                values[vertex].weights[influence] == weights[0][vertex].weights[influence],
                "Skin buffer packing changed");
    Require(binding.GetBoneIdBuffer(0).GetBufferSize() == weights[0].size()*16 &&
        binding.GetBoneWeightBuffer(0).GetBufferSize() == weights[0].size()*16, "Narrow skin streams grew");
    {
        VansAnimationRenderBinding wide;
        auto expanded = weights;
        auto& vertex = expanded[0].emplace_back();
        for (int i=0; i<8; ++i) vertex.AddBoneInfluence(255-i, float(i+1));
        vertex.AddBoneInfluence(231,0.25f);
        vertex.Normalize();
        Require(wide.Initialize(device.GetLogicDevice(),1,initial,"Skin8") &&
            wide.UploadSkinWeights(expanded,"Skin8"),"Wide skin buffer upload failed");
        const auto* joints = static_cast<const VertexBoneID*>(wide.GetBoneIdBuffer(0).GetMappedPtr());
        const auto* amounts = static_cast<const VertexBoneWeight*>(wide.GetBoneWeightBuffer(0).GetMappedPtr());
        Require(wide.GetSkinVertexCount(0)==3 && wide.GetBoneIdBuffer(0).GetBufferSize()==64 &&
            wide.GetBoneWeightBuffer(0).GetBufferSize()==64 && joints[2].boneIDs[0]==511,
            "Sparse skin extension changed the vertex count or palette");
        for (int i=0; i<8; ++i)
            Require((joints[2+i/4].boneIDs[i%4]&255)==255-i &&
                std::abs(amounts[2+i/4].weights[i%4]-float(i+1)/36.f)<1.e-6f, "Skin8 weight mismatch");
    }
    Require(binding.GetBoneIdBuffer(1).GetBufferSize() == 64 &&
        binding.GetBoneWeightBuffer(1).GetBufferSize() == 64, "Empty submesh allocation changed");
    Require(binding.CaptureRasterSkinningBounds(0,0,2).has_value() && !binding.CaptureRasterSkinningBounds(0,0,3) &&
        !binding.CaptureRasterSkinningBounds(3,0,2) && !binding.CaptureRasterSkinningBounds(0,1,0),
        "Skin proof ignored its uploaded slot, vertex count or empty support");
    auto moved=initial;moved.boneMatrices[2][3].x=20.0f;moved.boneMatrices[7][3].x=30.0f;
    const auto poseBuffer=binding.GetCurrentPoseBuffer(2).GetNativeBuffer();
    binding.UploadPose(2,moved,false);
    const auto movedSupport=binding.CaptureRasterSkinningBounds(2,0,2);
    const auto source=VansRasterPrimitiveCluster{glm::vec3(-.5f),glm::vec3(.5f),1u};
    const auto movedBounds=movedSupport ? movedSupport->Deform(source,false) : std::nullopt;
    const auto originalSupport=binding.CaptureRasterSkinningBounds(0,0,2);
    const auto originalBounds=originalSupport ? originalSupport->Deform(source,false) : std::nullopt;
    Require(movedBounds && movedBounds->minimum.x>19 && originalBounds && originalBounds->maximum.x<1 &&
        poseBuffer==binding.GetCurrentPoseBuffer(2).GetNativeBuffer(),"Skin proof did not read the exact uploaded frame slot");
    auto invalidPose=moved;invalidPose.boneMatrices[2][0][3]=.1f;
    binding.UploadPose(2,invalidPose,false);
    Require(!binding.CaptureRasterSkinningBounds(2,0,2),"Non-affine uploaded pose supplied a proof");
    invalidPose=initial;invalidPose.boneMatrices[0][0][0]=std::numeric_limits<float>::quiet_NaN();
    binding.UploadPose(2,invalidPose,false);
    Require(binding.CaptureRasterSkinningBounds(2,0,2).has_value(),"Zero-weight matrix affected the skin proof");
    invalidPose.boneMatrices[2][0][0]=std::numeric_limits<float>::quiet_NaN();binding.UploadPose(2,invalidPose,false);
    Require(!binding.CaptureRasterSkinningBounds(2,0,2),"Contributing NaN matrix supplied a proof");
    binding.UploadPose(2,initial,false);binding.ResolveRecordedFrame(false);
    std::cout<<"ANIMATION_SKIN_BOUNDS_GPU_PASS exactUploadedSlot=1 zeroWeightIds=inBounds invalidPose=unknown buffersUnchanged=1\n";
    BoneMatricesSSBO first = initial, second = initial;
    first.boneMatrices[0][3].x = 3.0f; second.boneMatrices[0][3].x = 8.0f;
    binding.UploadPose(1, first, false);
    Require(matches(binding.GetCurrentPoseBuffer(1), first) &&
        matches(binding.GetPreviousPoseBuffer(1), first), "First upload must seed both histories");
    binding.ResolveRecordedFrame(true);
    binding.UploadPose(9, second, false);
    binding.ResolveRecordedFrame(true);
    binding.UploadPose(2, second, false);
    Require(matches(binding.GetCurrentPoseBuffer(2), second) &&
        matches(binding.GetPreviousPoseBuffer(2), first) &&
        matches(binding.GetCurrentPoseBuffer(0), initial), "Cross-slot pose history changed");
    binding.ResolveRecordedFrame(true);
    BoneMatricesSSBO rejected=initial, recovered=initial, cut=initial, retry=initial;
    rejected.boneMatrices[0][3].x=13.0f; recovered.boneMatrices[0][3].x=21.0f;
    cut.boneMatrices[0][3].x=34.0f; retry.boneMatrices[0][3].x=55.0f;
    binding.UploadPose(0,rejected,false);
    Require(matches(binding.GetPreviousPoseBuffer(0),second),"Candidate pose did not use the accepted history");
    binding.ResolveRecordedFrame(false);
    binding.UploadPose(1,recovered,false);
    Require(matches(binding.GetCurrentPoseBuffer(1),recovered) && matches(binding.GetPreviousPoseBuffer(1),second),
        "Rejected pose advanced another slot's accepted history");
    binding.ResolveRecordedFrame(true);
    binding.UploadPose(2,cut,true);
    Require(matches(binding.GetCurrentPoseBuffer(2),cut) && matches(binding.GetPreviousPoseBuffer(2),cut),
        "Cut did not seed current/previous skeletal data together");
    binding.ResolveRecordedFrame(false);
    binding.UploadPose(0,retry,false);
    Require(matches(binding.GetCurrentPoseBuffer(0),retry) && matches(binding.GetPreviousPoseBuffer(0),retry),
        "Rejected cut consumed the history reset before recovery");
    binding.ResolveRecordedFrame(true);
    binding.UploadPose(1,first,false);
    Require(matches(binding.GetPreviousPoseBuffer(1),retry),"Accepted recovery did not resume continuous skeletal history");
    binding.ResolveRecordedFrame(false);
    std::cout<<"ANIMATION_ACCEPTED_POSE_GPU_PASS slots=3 rejectedPose=preserved cut=seeded rejectedCut=retained recovery=continuous allocationDelta=0\n";
    {
        auto nativeDevice = device.GetLogicDevice();
        VansBindingContractRenderNode renderNode(nativeDevice);
        VansAnimationNode animation("GpuDescriptorContract");
        VansMesh mesh;
        mesh.m_SourceNodeName = "Door";
        renderNode.SetMesh(&mesh);
        animation.SetSkeleton(MakeSkeleton("gpu-contract"));
        Require(animation.SetController(MakeController(true)), "GPU fixture Controller rejected");
        binding.SetRenderNodes({&renderNode}, animation);
        // SceneBuild publishes skin resources after the initial node-track rebuild.
        renderNode.SetSkeletonBoneEnabled(true);
        renderNode.SetAnimationEnabled(true);
        renderNode.SetVertexDeformationState({VANS_VERTEX_FEATURE_SKELETAL_SKINNING,
            &animation, &binding, 0, &binding.GetBoneIdBuffer(0), &binding.GetBoneWeightBuffer(0)});
        renderNode.CreateGpuDescriptors();
        DescriptorObservation observation;
        for (std::uint32_t slot = 0; slot < VansCommandRecordingConfig::MaximumFramesInFlight; ++slot)
        {
            descriptorWrites = 0; writtenBuffers.fill(VK_NULL_HANDLE);
            renderNode.UpdateGpuSlot(slot);
            Require(descriptorWrites == 5 && !renderNode.SlotDirty(slot) &&
                writtenBuffers[VERTEX_DEFORMATION_BINDING_BONEID_SSBO] == binding.GetBoneIdBuffer(0).GetNativeBuffer() &&
                writtenBuffers[VERTEX_DEFORMATION_BINDING_BONE_SSBO] == binding.GetCurrentPoseBuffer(slot).GetNativeBuffer() &&
                writtenBuffers[VERTEX_DEFORMATION_BINDING_BONEWEIGHT_SSBO] == binding.GetBoneWeightBuffer(0).GetNativeBuffer() &&
                writtenBuffers[VERTEX_DEFORMATION_BINDING_PREVIOUS_BONE_SSBO] == binding.GetPreviousPoseBuffer(slot).GetNativeBuffer(),
                "Actual descriptor writes do not match the selected pose/skin slot");
        }
        binding.RebuildNodeTransformBindings(animation);
        descriptorWrites = 0;
        renderNode.UpdateGpuSlot(0);
        Require(IsCleared(renderNode) && renderNode.AllSlotsDirty() && descriptorWrites == 0,
            "Node-track rebuild did not invalidate skin descriptors");
    }
    // The borrowed Render node is already gone; GPU reset/destruction must not dereference it.
    Require(binding.Initialize(device.GetLogicDevice(), 2, second, "BindingGpuReinitialize") &&
        binding.GetSubmeshCount() == 0, "Reinitialize retained old skin buffers");
    binding.UploadPose(0, first, false);
    Require(matches(binding.GetCurrentPoseBuffer(0), first) &&
        matches(binding.GetPreviousPoseBuffer(0), first), "Reinitialize retained old pose history");
    std::cout << "ANIMATION_RENDER_BINDING_GPU_PASS slots=3 skin_submeshes=2 history=exact descriptor_slots=2 invalidation=exact reinitialize=reset\n";
}
