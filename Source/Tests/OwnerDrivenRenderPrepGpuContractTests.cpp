#define VK_NO_PROTOTYPES
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/VansTimer.h"
#include <functional>
#include <memory>
#include <cstring>

bool TestMeshGeometryGpuContract(bool,
    const std::function<void(VansGraphics::VansVKDevice&)>&, unsigned,
    VansGraphics::VansPresentationMode);

namespace
{
using namespace VansGraphics;
using VansTests::Check;
using Snapshot=VansRenderSceneFrameSnapshot;

// 在真实提交完成后读取 backend 当前帧；不增加一层大型 FrameSource 返回值栈帧。
__declspec(noinline) std::unique_ptr<Snapshot> DrawFrame(VansTests::ScenePreviewFixture& fixture,const char* phase)
{
    std::cout<<"[OwnerDrivenStep] phase="<<phase<<" state=begin"<<std::endl;
    VansTimer::Update();
    Check(fixture.renderer.BeginFrame(fixture.camera),"Owner-driven BeginFrame rejected");
    Check(bool(fixture.renderer.SubmitFrame()) && fixture.renderer.WaitForIdle(),
        "Owner-driven real GPU frame failed");
    auto snapshot=std::make_unique<Snapshot>(fixture.device.GetCurrentRenderSceneSnapshot());
    const auto& stats=fixture.scene.GetRenderSourcePreparationStats();
    std::cout<<"[OwnerDrivenStep] phase="<<phase<<" state=complete epoch="<<snapshot->sceneEpoch
        <<" prepared="<<stats.preparedSources<<" transforms="<<snapshot->transforms.size()
        <<" cull="<<snapshot->mainCameraCull.Inputs().size()<<" opaque="<<snapshot->opaqueDraws.size()
        <<" casters="<<snapshot->shadowCasters.size()<<" shadowDraws="<<snapshot->shadowDraws.size()<<std::endl;
    return snapshot;
}

template<class Array> std::size_t ChangedPages(const Array& previous,const Array& current)
{
    std::size_t count=0;
    current.ForEachChangedPage(previous,[&](std::size_t,const auto*,std::size_t){++count;});
    return count;
}

struct OwnedTransforms
{
    std::vector<std::uint32_t> ids;
    ~OwnedTransforms(){for(const auto id:ids)Vans::VansTransformStore::Release(id);}
};

__declspec(noinline) void ReloadFixture(VansTests::ScenePreviewFixture& fixture)
{
    Check(fixture.renderer.WaitForIdle(),"Owner-driven reload could not retire preceding frame");
    fixture.api.ReleaseRuntimePreviewResources();
    const auto path=std::filesystem::path(fixture.project.GetPathResolver().GetProjectRoot())/
        fixture.project.GetSceneManager().GetDefaultScenePath();
    auto document=Vans::VansSceneDocumentLoader::Load(path,
        Vans::VansPrefabEditService::Lookup(fixture.api),fixture.api.GetSceneProjectIdentity());
    Check(bool(document),"Owner-driven reload document expansion failed");
    Vans::EditorAPI::RuntimeSceneLoadRequest request;
    request.mode=Vans::EditorAPI::RuntimeSceneLoadMode::Editor;
    request.document=document.document->CreateRuntimeSnapshot();
    Check(fixture.api.LoadRuntimeScene(request).success && fixture.scene.IsSceneReady(),
        "Owner-driven real scene reload failed");
}

std::size_t TransformIndex(const Snapshot& frame,VansRenderProxyHandle proxy)
{
    const auto found=std::find_if(frame.transforms.begin(),frame.transforms.end(),
        [&](const auto& value){return value.proxy==proxy;});
    Check(found!=frame.transforms.end(),"Fixture transform is absent from published frame");
    return std::size_t(found-frame.transforms.begin());
}

VansRenderProxyHandle ProxyAtSlot(const Snapshot& frame,std::int32_t slot)
{
    Check(slot>=0,"Fixture node has no logical transform slot");
    const auto found=std::find_if(frame.transforms.begin(),frame.transforms.end(),
        [&](const auto& value){return value.transformSlot==std::uint32_t(slot);});
    Check(found!=frame.transforms.end(),"Fixture slot is absent from the published transform page");
    Check(std::count_if(frame.transforms.begin(),frame.transforms.end(),
        [&](const auto& value){return value.transformSlot==std::uint32_t(slot);})==1,
        "Fixture slot has ambiguous published proxy identity");
    return found->proxy;
}

void CheckPublished(const char* phase,const Snapshot& frame,VansRenderProxyHandle proxy,bool enabled,bool shadow)
{
    const auto& inputs=frame.mainCameraCull.Inputs();
    const bool cull=std::any_of(inputs.begin(),inputs.end(),[&](const auto& value){return value.proxy==proxy;});
    const auto opaque=std::find_if(frame.opaqueDraws.begin(),frame.opaqueDraws.end(),
        [&](const auto& value){return value.proxy==proxy;});
    const auto caster=std::find_if(frame.shadowCasters.begin(),frame.shadowCasters.end(),
        [&](const auto& value){return value.proxy==proxy;});
    const auto draw=std::find_if(frame.shadowDraws.begin(),frame.shadowDraws.end(),
        [&](const auto& value){return value.proxy==proxy;});
    const auto countProxy=[&](const auto& values) {
        return std::count_if(values.begin(),values.end(),[&](const auto& value){return value.proxy==proxy;});
    };
    std::cout<<"[OwnerDrivenPublication] phase="<<phase<<" epoch="<<frame.sceneEpoch
        <<" proxy="<<proxy.index<<':'<<proxy.generation<<" expected_enabled="<<enabled
        <<" expected_shadow="<<shadow<<" actual_cull="<<countProxy(inputs)
        <<" actual_opaque="<<countProxy(frame.opaqueDraws)<<" actual_caster="<<countProxy(frame.shadowCasters)
        <<" actual_shadowDraw="<<countProxy(frame.shadowDraws)<<" actual_transform="<<countProxy(frame.transforms)
        <<std::endl;
    Check(cull==enabled && (opaque!=frame.opaqueDraws.end())==enabled,
        "Cull and opaque publication disagree with source enablement");
    Check((caster!=frame.shadowCasters.end())==shadow && (draw!=frame.shadowDraws.end())==shadow,
        "Shadow qualification did not follow its source owner");
    if (!enabled)return;
    const auto index=TransformIndex(frame,proxy);
    Check(opaque->transformIndex==index && opaque->resourceBinding &&
        opaque->geometry.vertexBuffer!=VK_NULL_HANDLE && opaque->geometry.indexBuffer!=VK_NULL_HANDLE,
        "Opaque fixture bypassed the real GBuffer resource boundary");
    Check(opaque->instanceData.transformIndex==std::int32_t(frame.transforms[index].transformSlot),
        "Opaque slot does not match its transform page");
    if (shadow)
        Check(draw->transformIndex==index && draw->casterIndex<frame.shadowCasters.size() &&
            frame.shadowCasters[draw->casterIndex].proxy==proxy &&
            draw->instanceData.transformIndex==opaque->instanceData.transformIndex,
            "Shadow, opaque and transform publication disagree");
}

void FreezeBackground(VansTests::ScenePreviewFixture& fixture)
{
    auto& scene=fixture.scene;
    auto& world=*scene.GetRuntimeWorld();
    std::vector<Vans::VansComponentHandle> hair;
    if (const auto* storage=world.FindStorage<Vans::VansRuntimeHairPhysicsComponent>(Vans::VansRuntimeComponentType_HairPhysics))
        for (const auto& header:storage->Headers())
            hair.push_back(world.FindComponentOwnedBy(header.owner,Vans::VansRuntimeComponentType_HairPhysics));
    for (const auto component:hair)
        Check(world.SetComponentEnabled(component,false),"Could not disable background HairPhysics owner");
    scene.ClearCloth();
    for (auto* animation:scene.GetAnimationNodes())if(animation)animation->SetEnabled(false);
    const auto disable=[](const auto& nodes){for(auto* node:nodes)if(node)node->SetEnabled(false);};
    disable(scene.GetOpaqueRenderNodes());disable(scene.GetHairRenderNodes());
    disable(scene.GetTransparentRenderNodes());disable(scene.GetForwardOpaquePreAtmosphereRenderNodes());
    disable(scene.GetDecalRenderNodes());
}

__declspec(noinline) void RunBody(VansVKDevice& device,const char* projectPath)
{
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto owner=std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture=*owner;fixture.Load(projectPath);
    auto& scene=fixture.scene;auto& world=*scene.GetRuntimeWorld();
    VansRenderNode* source=nullptr;
    for(auto* node:scene.GetOpaqueRenderNodes())
    {
        if (!node || !node->m_Mesh || !node->m_Mesh->HasLocalOBB() || !node->m_Material ||
            node->BuildVertexFeatureMask()!=0 || node->m_Mesh->m_HasAnimation || node->m_Mesh->m_HasNodeTransformAnimation ||
            !node->m_Material->GetShadowPassBinding() || !node->m_Material->GetPunctualShadowPassBinding() ||
            !node->GetPublishedDrawBinding(node->m_Mesh,VansPass::GBUFFER) || node->m_Mesh->GetIndexCount()==0)continue;
        if (!source || node->m_Mesh->GetIndexCount()<source->m_Mesh->GetIndexCount())source=node;
    }
    Check(source!=nullptr,"Owner-driven contract requires a real bounded opaque GBuffer/Shadow mesh");
    FreezeBackground(fixture);
    const auto parent=world.CreateEntity({"owner-driven-parent","Owner-driven parent"});
    Check(parent.IsValid(),"Could not create source hierarchy parent");
    const auto view=fixture.camera.BuildRenderViewSnapshot(device.GetRenderWidth(),device.GetRenderHeight());
    const auto& local=source->m_Mesh->GetLocalOBB();
    const float extent=std::max({local.halfExtent.x,local.halfExtent.y,local.halfExtent.z,.0001f});
    const float scale=.12f/extent;
    std::vector<VansCommonRenderNode*> nodes;
    auto native=device.GetLogicDevice();
    for(unsigned i=0;i<130;++i)
    {
        const auto guid="owner-driven-node-"+std::to_string(i);
        const auto entity=world.CreateEntity({guid,guid,i<2?parent:Vans::VansEntityHandle{}});
        auto node=std::make_unique<VansCommonRenderNode>(native,OPAQUE_NODE);
        node->m_ParentEntityGuid=guid;node->SetName(guid);
        node->SetMesh(source->m_Mesh);node->SetMaterial(source->m_Material);
        node->m_SourceMesh=source->m_SourceMesh;node->m_SubmeshIndex=source->m_SubmeshIndex;
        node->SetSupportShadow(true);node->SetRayTracingEnabled(false);
        const auto slot=scene.AllocateTransformSlot();
        Check(entity.IsValid() && slot!=UINT32_MAX,"Could not allocate fixture entity/transform slot");
        node->SetTransformSlot(int(slot));
        const auto center=view.position+view.forward*10.f+view.right*(float(i%13)-6.f)*.28f+
            view.up*(float(i/13)-4.5f)*.28f;
        node->SetTransformData(center-local.center*scale,glm::vec3(0),glm::vec3(scale));
        node->CreateDescriptorSets(scene.GetCamera(),*scene.GetLightManager(),*scene.GetMaterialManager());
        auto* pointer=node.get();scene.RegistRenderNode(node.release(),OPAQUE_NODE);
        Check(world.AddComponent(entity,Vans::VansRuntimeComponentType_Render,
            Vans::VansRuntimeRenderComponent{pointer,{pointer}}).IsValid(),"Could not register fixture Render component");
        nodes.push_back(pointer);
    }
    DrawFrame(fixture,"initial_publish");DrawFrame(fixture,"initial_settle");
    auto frozen=DrawFrame(fixture,"initial_frozen");
    Check(scene.GetRenderSourcePreparationStats().preparedSources==0,
        "Stable static scene still prepared render sources");
    auto stable=DrawFrame(fixture,"static_stable");
    Check(scene.GetRenderSourcePreparationStats().preparedSources==0 &&
        ChangedPages(frozen->transforms,stable->transforms)==0 &&
        ChangedPages(frozen->opaqueDraws,stable->opaqueDraws)==0 &&
        ChangedPages(frozen->shadowDraws,stable->shadowDraws)==0,
        "Stable frames rewrote immutable transform/draw pages");
    auto* target=nodes[70];const auto proxy=ProxyAtSlot(*stable,target->m_TransfromIndex);
    CheckPublished("static_stable",*stable,proxy,true,true);
    Check(device.ShouldDrawMainCameraProxy(proxy),"Real fixture group did not reach main-camera visibility");
    const auto index=TransformIndex(*frozen,proxy);
    const auto original=frozen->transforms[index];
    target->SetDecalReceiverId(7);
    auto metadata=DrawFrame(fixture,"single_metadata");
    Check(scene.GetRenderSourcePreparationStats().preparedSources==1 &&
        ChangedPages(stable->transforms,metadata->transforms)==1 &&
        ChangedPages(stable->opaqueDraws,metadata->opaqueDraws)==1,
        "One instance metadata edit rewrote unrelated source pages");
    Check(metadata->transforms[index].position.w==7 && frozen->transforms[index].position.w==original.position.w,
        "Instance metadata edit mutated a frozen frame");
    target->SetTransformData(glm::vec3(original.position)+glm::vec3(.15f,0,0),glm::vec3(0),glm::vec3(scale));
    auto moved=DrawFrame(fixture,"single_transform");CheckPublished("single_transform",*moved,proxy,true,true);
    Check(scene.GetRenderSourcePreparationStats().preparedSources==1 &&
        ChangedPages(metadata->transforms,moved->transforms)==1 &&
        moved->transforms[index].modelMatrix!=original.modelMatrix &&
        frozen->transforms[index].modelMatrix==original.modelMatrix,
        "Single transform write changed unrelated pages or an older frame");
    auto settled=DrawFrame(fixture,"single_transform_settle");
    Check(settled->transforms[index].previousModelMatrix==settled->transforms[index].modelMatrix,
        "Stopped transform did not settle previousModel on its next frame");
    Check(ChangedPages(moved->shadowCasters,settled->shadowCasters)==0 &&
        ChangedPages(moved->mainCameraCull.Inputs(),settled->mainCameraCull.Inputs())==0 &&
        ChangedPages(moved->mainCameraCull.Details(),settled->mainCameraCull.Details())==0 &&
        ChangedPages(moved->opaqueDraws,settled->opaqueDraws)==0 &&
        ChangedPages(moved->shadowDraws,settled->shadowDraws)==0,
        "Previous-model settling republished unchanged spatial/caster/draw pages");
    DrawFrame(fixture,"single_transform_stable");
    Check(scene.GetRenderSourcePreparationStats().preparedSources==0,"Stopped source remained permanently dirty");

    {
        // Scene accepts repeated source entries. Keep draws in source order but
        // publish one canonical caster/transform per registered node identity.
        struct DuplicateRegistration
        {
            VansTests::ScenePreviewFixture& fixture;
            VansRenderNode* node;
            DuplicateRegistration(VansTests::ScenePreviewFixture& value,VansRenderNode* source)
                :fixture(value),node(source){fixture.scene.RegistRenderNode(node,OPAQUE_NODE);}
            ~DuplicateRegistration()
            {fixture.renderer.WaitForIdle();fixture.scene.RemoveRenderNodeFromVector(node);}
        } duplicate(fixture,target);
        auto repeated=DrawFrame(fixture,"duplicate_same_node");
        const auto count=[&](const auto& rows) {
            return std::count_if(rows.begin(),rows.end(),[&](const auto& row){return row.proxy==proxy;});
        };
        Check(count(repeated->transforms)==1 && count(repeated->shadowCasters)==1 &&
            count(repeated->opaqueDraws)==2 && count(repeated->shadowDraws)==2 &&
            count(repeated->mainCameraCull.Inputs())==2,
            "Repeated source changed canonical caster/transform or repeated draw/cull semantics");
        const auto caster=std::find_if(repeated->shadowCasters.begin(),repeated->shadowCasters.end(),
            [&](const auto& row){return row.proxy==proxy;});
        const auto canonical=std::size_t(caster-repeated->shadowCasters.begin());
        for(const auto& draw:repeated->shadowDraws)
            if(draw.proxy==proxy)Check(draw.casterIndex==canonical,
                "Repeated shadow draw did not reference its canonical caster");
        target->SetDecalReceiverId(8);
        auto repeatedDirty=DrawFrame(fixture,"duplicate_same_node_dirty");
        Check(count(repeatedDirty->shadowCasters)==1 && count(repeatedDirty->shadowDraws)==2,
            "Changed repeated node duplicated its canonical caster");
    }
    DrawFrame(fixture,"duplicate_removed");DrawFrame(fixture,"duplicate_removed_stable");

    nodes[1]->ShareTransform(nodes[0]->m_TransformID);
    DrawFrame(fixture,"shared_binding");DrawFrame(fixture,"shared_binding_settle");DrawFrame(fixture,"shared_binding_stable");
    auto value=Vans::VansTransformStore::Read(nodes[0]->m_TransformID);value.m_Position.x+=.15f;
    Vans::VansTransformStore::Write(nodes[0]->m_TransformID,value);
    auto shared=DrawFrame(fixture,"shared_transform");
    const auto first=ProxyAtSlot(*frozen,nodes[0]->m_TransfromIndex),second=ProxyAtSlot(*frozen,nodes[1]->m_TransfromIndex);
    Check(scene.GetRenderSourcePreparationStats().preparedSources==2 &&
        shared->transforms[TransformIndex(*shared,first)].modelMatrix==shared->transforms[TransformIndex(*shared,second)].modelMatrix,
        "Shared Transform value notification missed a dependent source");
    Check(world.SetEntityActive(parent,false),"Could not disable parent hierarchy");
    auto inactive=DrawFrame(fixture,"parent_inactive");CheckPublished("parent_inactive_first",*inactive,first,false,false);CheckPublished("parent_inactive_second",*inactive,second,false,false);
    Check(world.SetEntityActive(parent,true),"Could not reactivate parent hierarchy");
    auto active=DrawFrame(fixture,"parent_active");CheckPublished("parent_active_first",*active,first,true,true);CheckPublished("parent_active_second",*active,second,true,true);
    target->SetEnabled(false);auto disabled=DrawFrame(fixture,"node_disabled");CheckPublished("node_disabled",*disabled,proxy,false,false);
    target->SetEnabled(true);auto enabled=DrawFrame(fixture,"node_enabled");CheckPublished("node_enabled",*enabled,proxy,true,true);
    target->SetSupportShadow(false);auto noShadow=DrawFrame(fixture,"shadow_disabled");CheckPublished("shadow_disabled",*noShadow,proxy,true,false);
    CheckPublished("frozen_after_shadow_disabled",*frozen,proxy,true,true);
    target->SetSupportShadow(true);auto shadow=DrawFrame(fixture,"shadow_enabled");CheckPublished("shadow_enabled",*shadow,proxy,true,true);

    // 释放共享值后先确认两个旧 generation 的 owner 都退出，再真实复用同 ID。
    // Allocate 的 FIFO 有限队列必定包含刚释放的 ID；临时 owner 保留此前取到的空闲项。
    const auto releasedId=nodes[0]->m_TransformID;
    const auto releasedGeneration=Vans::VansTransformStore::GetGeneration(releasedId);
    const auto sharedValue=Vans::VansTransformStore::Read(releasedId);
    Vans::VansTransformStore::Release(releasedId);
    auto invalid=DrawFrame(fixture,"transform_released");
    CheckPublished("transform_released_first",*invalid,first,false,false);CheckPublished("transform_released_second",*invalid,second,false,false);
    {
        OwnedTransforms acquired;
        std::uint32_t replacement;
        do
        {
            replacement=Vans::VansTransformStore::Allocate();
            acquired.ids.push_back(replacement);
        }while(replacement!=releasedId);
        Check(Vans::VansTransformStore::GetGeneration(replacement)!=releasedGeneration,
            "Released Transform reuse did not change generation");
        Vans::VansTransformStore::Write(replacement,sharedValue);
        auto reused=DrawFrame(fixture,"transform_generation_reused");
        CheckPublished("transform_generation_reused_first",*reused,first,false,false);CheckPublished("transform_generation_reused_second",*reused,second,false,false);
        // 相同 ID 的新 generation 只在明确 Share 后恢复，不能凭 ID 自动重新绑定。
        nodes[0]->ShareTransform(replacement);nodes[1]->ShareTransform(replacement);
        auto recovered=DrawFrame(fixture,"explicit_share_recover");
        CheckPublished("explicit_share_recover_first",*recovered,first,true,true);CheckPublished("explicit_share_recover_second",*recovered,second,true,true);
        Check(recovered->transforms[TransformIndex(*recovered,first)].modelMatrix==
            recovered->transforms[TransformIndex(*recovered,second)].modelMatrix,
            "Explicit Share recovery did not bind both source dependents");
        nodes[0]->ShareTransform(nodes[2]->m_TransformID);
        nodes[1]->ShareTransform(nodes[2]->m_TransformID);
        DrawFrame(fixture,"share_to_surviving_owner");
    }
    // 通过真实 EngineAPI 请求，列表仅在下一次准备发布；关闭消费与 Atlas 请求互不续订。
    {
        const auto absent=fixture.api.GetPunctualShadowDebugSnapshot();
        Check(!absent.available,"Closed shadow debugger constructed an unsolicited full snapshot");
        DrawFrame(fixture,"shadow_debug_requested");
        const auto requested=fixture.api.GetPunctualShadowDebugSnapshot();
        Check(requested.available && requested.totalPages>0,"Requested shadow diagnostic payload was not published");
        DrawFrame(fixture,"shadow_debug_final_request");
        device.RequestPunctualShadowDebugPreview();
        DrawFrame(fixture,"shadow_preview_without_cpu_list");
        DrawFrame(fixture,"shadow_debug_closed");
        const auto closed=fixture.api.GetPunctualShadowDebugSnapshot();
        Check(closed.available && closed.frameIndex==requested.frameIndex+1,
            "Atlas preview or closed frames republished the full CPU diagnostic list");
    }
    // 原 Scene 卸载/重建后，旧 COW 页仍可读取，新 Scene 不得复用旧 source roster。
    const auto beforeReloadEpoch=scene.GetRenderSceneEpoch();
    ReloadFixture(fixture);
    Check(scene.GetRenderSceneEpoch()!=beforeReloadEpoch,"Scene reload did not advance render epoch");
    FreezeBackground(fixture);
    DrawFrame(fixture,"reload_publish");DrawFrame(fixture,"reload_settle");DrawFrame(fixture,"reload_freeze");
    auto reloaded=DrawFrame(fixture,"reload_stable");
    Check(reloaded->sceneEpoch!=frozen->sceneEpoch &&
        scene.GetRenderSourcePreparationStats().preparedSources==0,
        "Reload retained stale source membership or permanent dirtiness");
    CheckPublished("reload_old_proxy_absent",*reloaded,proxy,false,false);
    Check(frozen->transforms[index].modelMatrix==original.modelMatrix &&
        frozen->transforms[index].position.w==original.position.w,
        "Scene reload mutated a frozen transform page");

    const auto twoSlots = ApplyRenderSettings(device, &fixture.renderer, VansCommandRecordingConfig{true, 2, false});
    Check(twoSlots.accepted, twoSlots.error);
    const auto originalProfile = fixture.api.GetPostProcessSettings();
    auto profile = originalProfile;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"exposure.enableAutoExposure")->value) = true;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"dof.enable")->value) = true;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"bloom.enable")->value) = true;
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"dof.blurTransmissionBackground")->value) = true;
    std::get<float>(Vans::EditorAPI::FindPostProcessField(profile,"bloom.threshold")->value) += 0.25f;
    fixture.api.ApplyPostProcessSettings(profile);
    const auto postProcessFrame = DrawFrame(fixture, "post_process_enabled");
    Check(postProcessFrame->postProcess.enableAutoExposure && postProcessFrame->postProcess.enableDepthOfField &&
        postProcessFrame->postProcess.enableBloom, "Enabled post-process settings did not reach the render frame");
    device.RequestPunctualShadowDebugPreview();
    DrawFrame(fixture, "post_process_enabled_next_slot");
    Check(device.GetCurrentFrameContext().punctualShadowDebugPreviewWritten,
        "Requested punctual-shadow preview did not record");
    auto* punctualPreview = device.GetPunctualShadowDebugImage();
    Check(punctualPreview && punctualPreview->GetImage(), "Punctual-shadow preview was not allocated");
    const auto previewAllocation = punctualPreview->GetAllocationRevision();
    const auto* bloomBeforeResize = device.GetBloomResult();
    Check(bloomBeforeResize != nullptr, "Bloom image was not prepared");
    const auto priorBloomAllocation = bloomBeforeResize->GetAllocationRevision();
    VansUpscalerConfig nativeOutput;
    nativeOutput.backend = VansUpscalerBackend::Off;
    nativeOutput.quality = VansUpscaleQualityMode::NativeAA;
    const auto resized = ApplyRenderSettings(device, &fixture.renderer, VansUpscalerSettingsChange{nativeOutput, {528, 496}});
    Check(resized.accepted && resized.renderExtent.width == 528 && resized.renderExtent.height == 496,
        "Offscreen output resize was rejected: " + resized.error);
    const auto* bloomResult = device.GetBloomResult();
    Check(bloomResult && bloomResult->GetAllocationRevision() != priorBloomAllocation,
        "Output resize did not rebuild the Bloom image");
    const auto* resizedPreview = device.GetPunctualShadowDebugImage();
    Check(resizedPreview && resizedPreview->GetAllocationRevision() == previewAllocation,
        "Render-size change replaced the fixed punctual-shadow preview");
    device.RequestPunctualShadowDebugPreview();
    DrawFrame(fixture, "post_process_resized");
    Check(device.GetCurrentFrameContext().punctualShadowDebugPreviewWritten,
        "Punctual-shadow preview did not record after resize");
    std::get<bool>(Vans::EditorAPI::FindPostProcessField(profile,"dof.enable")->value) = false;
    fixture.api.ApplyPostProcessSettings(profile);
    DrawFrame(fixture, "post_process_scene_color");
    DrawFrame(fixture, "post_process_scene_color_next_slot");
    fixture.api.ApplyPostProcessSettings(originalProfile);
    DrawFrame(fixture, "post_process_restored");
    std::cout<<"OWNER_DRIVEN_RENDER_PREP_GPU_PASS static_nodes=130 stable_prepared=0 single_page=pass "
        "frozen_frame=pass prev_settle=pass settle_spatial_pages=pass duplicate_source=pass shared_transform=pass parent_active=pass enabled=pass shadow_toggle=pass "
        "invalid_release=pass generation_reuse=pass explicit_share_recover=pass reload=pass punctual_preview_resize=pass\n";
}
}

bool RunOwnerDrivenRenderPrepGpuContractTests(const char* projectPath)
{
    return TestMeshGeometryGpuContract(true,[&](VansGraphics::VansVKDevice& device){RunBody(device,projectPath);},
        512,VansGraphics::VansPresentationMode::Offscreen);
}
