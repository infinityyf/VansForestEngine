#include "../EngineCore/RenderCore/VansShaderManager.h"
#define VK_NO_PROTOTYPES
#include "MaterialTestSurface.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansDrawSubmission.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VansRenderNode.h"
#include "../EngineCore/RenderCore/VansRenderSceneSnapshot.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VulkanCore/VansShader.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <memory>

namespace
{
using namespace VansGraphics;
void CheckPublished(bool value,const char* message)
{ if(!value)throw std::runtime_error(message); }
template<class T>T Handle(std::uintptr_t value)
{
    if constexpr(std::is_pointer_v<T>)return reinterpret_cast<T>(value);
    else return static_cast<T>(value);
}
struct NativeBindProbe
{
    std::uint32_t pipelines=0,descriptors=0,vertices=0,indices=0,executions=0,dynamicOffset=0;
    static NativeBindProbe* active;
    PFN_vkCmdBindPipeline pipeline=VansGraphics::vkCmdBindPipeline;
    PFN_vkCmdBindDescriptorSets descriptor=VansGraphics::vkCmdBindDescriptorSets;
    PFN_vkCmdBindVertexBuffers vertex=VansGraphics::vkCmdBindVertexBuffers;
    PFN_vkCmdBindIndexBuffer index=VansGraphics::vkCmdBindIndexBuffer;
    PFN_vkCmdExecuteCommands execute=VansGraphics::vkCmdExecuteCommands;
    static VKAPI_ATTR void VKAPI_CALL Pipeline(VkCommandBuffer,VkPipelineBindPoint,VkPipeline)
    { ++active->pipelines; }
    static VKAPI_ATTR void VKAPI_CALL Descriptors(VkCommandBuffer,VkPipelineBindPoint,VkPipelineLayout,
        std::uint32_t,std::uint32_t,const VkDescriptorSet*,std::uint32_t count,const std::uint32_t* offsets)
    { ++active->descriptors;active->dynamicOffset=count==1 ? offsets[0] : 0; }
    static VKAPI_ATTR void VKAPI_CALL Vertex(VkCommandBuffer,std::uint32_t,std::uint32_t,const VkBuffer*,const VkDeviceSize*)
    { ++active->vertices; }
    static VKAPI_ATTR void VKAPI_CALL Index(VkCommandBuffer,VkBuffer,VkDeviceSize,VkIndexType)
    { ++active->indices; }
    static VKAPI_ATTR void VKAPI_CALL Execute(VkCommandBuffer,std::uint32_t count,const VkCommandBuffer*)
    { active->executions+=count; }
    NativeBindProbe()
    {
        active=this;VansGraphics::vkCmdBindPipeline=&Pipeline;VansGraphics::vkCmdBindDescriptorSets=&Descriptors;
        VansGraphics::vkCmdBindVertexBuffers=&Vertex;VansGraphics::vkCmdBindIndexBuffer=&Index;
        VansGraphics::vkCmdExecuteCommands=&Execute;
    }
    ~NativeBindProbe()
    {
        VansGraphics::vkCmdExecuteCommands=execute;VansGraphics::vkCmdBindIndexBuffer=index;
        VansGraphics::vkCmdBindVertexBuffers=vertex;VansGraphics::vkCmdBindDescriptorSets=descriptor;
        VansGraphics::vkCmdBindPipeline=pipeline;active=nullptr;
    }
};
NativeBindProbe* NativeBindProbe::active=nullptr;
}

bool RunPublishedGBufferContractTests()
{
    using namespace VansGraphics;
    try
    {
        VANS_INIT_MAIN_THREAD();
        static_assert(std::is_trivially_copyable_v<VansRenderOpaqueDrawInput>);
        static_assert(!std::is_copy_constructible_v<VansRenderNode> && !std::is_move_constructible_v<VansRenderNode>);
        static_assert(!std::is_assignable_v<decltype((std::declval<VansRenderNode&>().m_Mesh)),VansMesh*>);
        static_assert(!std::is_assignable_v<decltype((std::declval<VansRenderNode&>().m_Material)),VansMaterial*>);
        static_assert(!std::is_assignable_v<decltype((std::declval<VansRenderNode&>().m_ModelData)),ModelDataStruct>);
        static_assert(!std::is_assignable_v<decltype((std::declval<VansRenderNode&>().m_TransformID)),std::uint32_t>);
        VansGraphicsShader first,second,push;
        const auto bind = [](VansGraphicsShader& shader, const char* name) {
            VansShaderEntry entry;
            entry.name = name;
            entry.usage = VansPass::GBUFFER;
            entry.definition = ForestTests::SurfaceDefinition("Lit");
            VansShaderManager::Get().RegisterShader(std::move(entry));
            shader.SetName(name);
        };
        bind(first, "PublishedGBufferFirst");
        bind(second, "PublishedGBufferSecond");
        push.SetPushConstant(4);
        VansMesh mesh,otherMesh;
        mesh.m_VertexInputBindingDescriptions={{0,16,VK_VERTEX_INPUT_RATE_VERTEX}};
        mesh.m_VertexInputAttributeDescriptions={{0,0,VK_FORMAT_R32G32B32_SFLOAT,0}};
        otherMesh.m_VertexInputBindingDescriptions=mesh.m_VertexInputBindingDescriptions;
        otherMesh.m_VertexInputAttributeDescriptions=mesh.m_VertexInputAttributeDescriptions;
        const std::vector<VkDescriptorSetLayout> layouts{Handle<VkDescriptorSetLayout>(1),Handle<VkDescriptorSetLayout>(2)};
        const auto& original=first.PublishDrawBinding(mesh,layouts);
        CheckPublished(&original==&first.PublishDrawBinding(otherMesh,layouts),
            "Equivalent mesh/layout resources did not share one shader-owned GBuffer binding");
        mesh.m_VertexInputBindingDescriptions[0].stride=32;
        const auto& changed=first.PublishDrawBinding(mesh,layouts);
        CheckPublished(&changed!=&original && original.vertexBindings[0].stride==16 && changed.vertexBindings[0].stride==32,
            "Publishing a changed vertex ABI overwrote the old immutable resource source");
        auto changedLayouts=layouts;changedLayouts[1]=Handle<VkDescriptorSetLayout>(3);
        CheckPublished(&first.PublishDrawBinding(mesh,changedLayouts)!=&changed,
            "Distinct descriptor layout identities shared a canonical source");
        CheckPublished(&second.PublishDrawBinding(mesh,layouts)!=&changed,
            "Two shader owners shared a native pipeline source");
        bool rejected=false;
        try { first.PublishDrawBinding(mesh,{VK_NULL_HANDLE}); } catch(const std::invalid_argument&) { rejected=true; }
        CheckPublished(rejected,"An invalid descriptor layout was accepted at resource publication");

        GlobalStateData contextA,contextB;
        contextA.currentRenderPass=Handle<VkRenderPass>(91);contextB.currentRenderPass=Handle<VkRenderPass>(92);
        contextA.renderPassOwner=reinterpret_cast<const VansVKRenderPass*>(std::uintptr_t(191));
        contextB.renderPassOwner=reinterpret_cast<const VansVKRenderPass*>(std::uintptr_t(192));
        const auto& nativeA=first.PublishNativeDrawBinding(original,contextA);
        const auto& nativeB=first.PublishNativeDrawBinding(original,contextB);
        CheckPublished(&nativeA!=&nativeB && &nativeA==&first.PublishNativeDrawBinding(original,contextA),
            "Two render-pass contexts overwrote one native binding or lost stable identity");
        contextB.currentSubpass=1;
        CheckPublished(&nativeB!=&first.PublishNativeDrawBinding(original,contextB),
            "Distinct subpasses shared one native binding");
        contextA.currentRenderPass=Handle<VkRenderPass>(93);
        CheckPublished(&nativeA==&first.PublishNativeDrawBinding(original,contextA),
            "Recreating a logical pass leaked a new native binding context");
        first.TriggerReCreateGraphicsPipeline();
        CheckPublished(&nativeA==&first.PublishNativeDrawBinding(original,contextA),
            "Shader invalidation invalidated the borrowed native binding address");

        VansMaterial material,alternate;
        ForestTests::InitSurface(material, "Lit");ForestTests::InitSurface(alternate, "Lit");
        material.SetPassShader(VansPass::GBUFFER,&first);alternate.SetPassShader(VansPass::GBUFFER,&second);
        const auto* frozen=material.GetGBufferPassBinding();
        material.SwapPassShaders(alternate);
        CheckPublished(material.GetGBufferPassBinding()->shader==&second && frozen->shader==&first &&
            alternate.GetGBufferPassBinding()==frozen,"Typed GBuffer pass swap mutated a previously borrowed record");
        material.SetPassShader(VansPass::GBUFFER,nullptr);
        CheckPublished(!material.GetGBufferPassBinding() && !material.HasPass(VansPass::GBUFFER) && frozen->shader==&first,
            "Removing the GBuffer relation invalidated its shader-owned record");
        material.SetPassShader(VansPass::GBUFFER,&first);

        {
            static_assert(!std::is_copy_constructible_v<VansMaterial>);
            VansMaterial independent;
            independent.SetPassShader(VansPass::GBUFFER, &first);
            CheckPublished(independent.GetRenderResourceId()!=material.GetRenderResourceId() &&
                independent.GetGBufferPassBinding()==material.GetGBufferPassBinding(),
                "Shared shader binding must not merge distinct material identities");
            auto firstSceneOwner=std::make_unique<VansMaterialManager>();auto& firstScene=*firstSceneOwner;
            auto secondSceneOwner=std::make_unique<VansMaterialManager>();auto& secondScene=*secondSceneOwner;
            VansTexture firstTexture,secondTexture;
            auto transient=std::make_unique<VansMaterial>();const auto identity=transient->GetRenderResourceId();
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{&firstTexture});
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless,{&firstTexture});
            VkDevice emptyDevice=VK_NULL_HANDLE;VansCommonRenderNode dependent(emptyDevice,OPAQUE_NODE);
            dependent.SetMaterial(transient.get());std::uint32_t contentEvents=0;
            dependent.SetSourceChangeObserver([&](VansRenderNode&,VansRenderNodeChange){++contentEvents;});
            firstScene.RegisterMaterialContentObserver(*transient);secondScene.RegisterMaterialContentObserver(*transient);
            firstScene.OnTextureViewChanged(firstTexture,false);
            CheckPublished(contentEvents==0 && firstScene.ConsumeChangedMaterialContents().empty() &&
                secondScene.ConsumeChangedMaterialContents().empty(),"View-only texture publication invalidated material content");
            firstScene.OnTextureViewChanged(firstTexture,true);
            CheckPublished(contentEvents==0,"Pure sampled pixel content dirtied the frozen node source inputs");
            firstTexture.NotifySampledContentChanged();
            CheckPublished(firstScene.ConsumeChangedMaterialContents()==std::vector<std::uint64_t>{identity} &&
                secondScene.ConsumeChangedMaterialContents()==std::vector<std::uint64_t>{identity},
                "Material content observers lost deduplication or consumed another Scene's events");
            firstScene.UnregisterMaterialContentObserver(identity);transient->NotifyMaterialContentChanged();
            CheckPublished(firstScene.ConsumeChangedMaterialContents().empty() &&
                secondScene.ConsumeChangedMaterialContents()==std::vector<std::uint64_t>{identity},
                "Unregistering one Scene disabled another Scene's material content subscription");
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{&secondTexture});
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Bindless,{});
            secondScene.ConsumeChangedMaterialContents();contentEvents=0;
            firstTexture.NotifySampledContentChanged();
            CheckPublished(contentEvents==0 && secondScene.ConsumeChangedMaterialContents().empty(),
                "An unused sampled image retained its old material content observer");
            secondTexture.NotifySampledContentChanged();
            CheckPublished(contentEvents==0 && secondScene.ConsumeChangedMaterialContents()==std::vector<std::uint64_t>{identity},
                "Replacement sampled image did not drive the material/Scene content publication");
            auto retiredTexture=std::make_unique<VansTexture>();
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{retiredTexture.get()});
            secondScene.ConsumeChangedMaterialContents();retiredTexture.reset();
            transient->SetSampledTextureDependencies(VansMaterialTextureDomain::Owned,{&secondTexture});
            secondScene.ConsumeChangedMaterialContents();
            transient.reset();secondScene.UnregisterMaterialContentObserver(identity);
            CheckPublished(secondScene.ConsumeChangedMaterialContents().empty(),
                "Expired material publication retained an unconsumed phantom content event");
            CheckPublished(dependent.m_Material==nullptr,"A retired material left a dangling node resource owner");
        }

        {
            auto manager=std::make_unique<VansMaterialManager>();VansMaterial parameters{};ForestTests::InitSurface(parameters, "Lit");
            // 夹具发布真实有限参数；默认未作者化的 roughness 在 Debug 下不是可增量修改的值。
            parameters.m_Lit->m_BasePBRParam={glm::vec3(0.8f),0.5f,0.5f,0.0f,1.0f,0.0f};
            CheckPublished(VansBasePBRParam{}.m_specular == 0.5f && sizeof(VansBasePBRParam) == 32,
                "Default dielectric reflectance or the existing GPU material stride changed");
            parameters.SetGlobalMaterialIndex(0);
            manager->m_GlobalPBRParamData.push_back(parameters.m_Lit->m_BasePBRParam);
            manager->m_GlobalTreeLeafParamData.push_back(parameters.m_Lit->m_TreeLeafParams);
            VkDevice emptyDevice=VK_NULL_HANDLE;VansCommonRenderNode node(emptyDevice,OPAQUE_NODE);
            node.SetMaterial(&parameters);std::uint32_t changes=0;
            auto kind=VansRenderNodeChange::Resources;
            node.SetSourceChangeObserver([&](VansRenderNode&,VansRenderNodeChange change){++changes;kind=change;});
            CheckPublished(manager->FlushMaterialPayload(parameters) && changes==0,
                "Equal material GPU payloads dirtied their node sources");
            parameters.m_Lit->m_BasePBRParam.m_roughness+=0.125f;
            CheckPublished(manager->FlushMaterialPayload(parameters) && changes==1 && kind==VansRenderNodeChange::MaterialParameters,
                "A material parameter update rebuilt geometry instead of publishing content-only input change");
            parameters.m_Lit->m_BasePBRParam.m_specular=0.125f;
            CheckPublished(manager->FlushMaterialPayload(parameters) && changes==2 && kind==VansRenderNodeChange::MaterialParameters &&
                manager->m_GlobalPBRParamData[0].m_specular==0.125f,
                "Dielectric reflectance did not publish through the existing material owner");
            CheckPublished(!node.PrepareModelDataForRenderFrame(),"Initial zero-motion model falsely changed");
            node.SetTransformData(glm::vec3(2,3,4));
            CheckPublished(node.PrepareModelDataForRenderFrame() && node.PrepareModelDataForRenderFrame() &&
                !node.PrepareModelDataForRenderFrame(),"Model values did not report move/history-catchup/steady transitions");
            node.SetDecalReceiverId(7);
            CheckPublished(node.PrepareModelDataForRenderFrame() && !node.PrepareModelDataForRenderFrame(),
                "Independent instance w changes were not published exactly once");
        }

        {
            VkDevice device=VK_NULL_HANDLE;
            VansCommonRenderNode node(device,OPAQUE_NODE);
            std::uint32_t notifications=0;
            node.SetSourceChangeObserver([&](VansRenderNode&,VansRenderNodeChange){++notifications;});
            node.SetMaterial(&material);node.SetMesh(&mesh);
            const auto old=material.GetGBufferPassBinding();rejected=false;
            try { material.SetPassShader(VansPass::GBUFFER,&push); } catch(const std::invalid_argument&) { rejected=true; }
            CheckPublished(rejected && material.GetGBufferPassBinding()==old,
                "Invalid GBuffer ABI changed an opaque node's material relation");
            notifications=0;node.SetMesh(&mesh);node.SetGroundWeatherEffects(node.m_GroundWeatherEffects);
            CheckPublished(notifications==0,"Equal source setter values caused a false dirty event");
            mesh.NotifyGeometryContentChanged();
            CheckPublished(notifications==1,"Actual mesh content publication did not notify its node source owner");
            node.SetDrawLodMeshes({&otherMesh});notifications=0;otherMesh.NotifyGeometryContentChanged();
            CheckPublished(notifications==1,"LOD resource changes were not connected to the node source");
            node.SetDrawLodMeshes({});node.SetMesh(&otherMesh);notifications=0;
            mesh.NotifyGeometryContentChanged();
            CheckPublished(notifications==0,"Replaced mesh retained a stale node subscription");
            otherMesh.NotifyGeometryContentChanged();
            CheckPublished(notifications==1,"Replacement mesh did not take over source notifications");
            notifications=0;material.SetPassShader(VansPass::GBUFFER,&second);
            CheckPublished(notifications==1,"A material pass write did not notify its actual node dependent");
            node.SetMaterial(nullptr);notifications=0;material.SetPassShader(VansPass::GBUFFER,&first);
            CheckPublished(notifications==0,"A detached material retained its former node dependent");
        }

        {
            auto manager=std::make_unique<VansMaterialManager>();
            VansMaterial glass;VansTexture reflection,emission;
            ForestTests::InitSurface(glass, "Glass");glass.SetGlobalMaterialIndex(0);
            glass.m_AuxTextures[4]=&reflection;glass.m_AuxTextures[7]=&emission;
            glass.m_CustomMaterialPayload.values[5]=glm::vec4(-1,0.25f,1,-1);
            glass.m_CustomMaterialPayload.values[6]=glm::vec4(1,0.5f,0.25f,2.5f);
            manager->m_GlobalCustomMaterialParamData.emplace_back();
            manager->m_GlobalCustomMaterialParamData[0].values[5]=glm::vec4(31,0.5f,0,47);
            CheckPublished(manager->FlushMaterialPayload(glass) &&
                manager->FindCustomTextureBindingIndex(glass,4)==31 &&
                manager->FindCustomTextureBindingIndex(glass,7)==47 &&
                manager->m_GlobalCustomMaterialParamData[0].values[5].y==0.25f &&
                manager->m_GlobalCustomMaterialParamData[0].values[6].a==2.5f,
                "Transmission parameter publication lost its allocated reflection/emission bindings");
        }

        // 纯值合同：native handles 仅作已准备 packet 的输入值，不创建或调用 GPU。
        // 真正 pipeline/descriptor 发布与 slot 轮转另由 native lifecycle 合同验证。
        VansPreparedGraphicsDrawBinding ready;
        ready.pipeline=Handle<VkPipeline>(11);
        ready.pipelineLayout=Handle<VkPipelineLayout>(12);ready.pipelineHash=13;
        const std::vector<VkDescriptorSet> sets{Handle<VkDescriptorSet>(21),Handle<VkDescriptorSet>(22)};
        VansRenderOpaqueDrawInput input;input.proxy={7,9};input.resourceBinding=&original;
        input.stableOrder=42;input.instanceData={5,6,7,8};
        VansGeometryKey geometry;geometry.vertexBuffer=Handle<VkBuffer>(31);geometry.indexBuffer=Handle<VkBuffer>(32);
        geometry.indexCount=33;geometry.vertexOffset=34;geometry.indexOffset=35;
        VansDrawSubmissionList submission;
        {
            VansDrawPacketWriter writer(submission);
            writer.Append([&](VansDrawPacket& packet){VansDrawSubmission::BuildPublishedOpaquePacket(input,ready,sets,geometry,12.5f,packet);return true;});
            input.stableOrder=43;input.instanceData.transformIndex=50;
            writer.Append([&](VansDrawPacket& packet){VansDrawSubmission::BuildPublishedOpaquePacket(input,ready,sets,geometry,13.5f,packet);return true;});
        }
        VansDrawSubmission::BuildBatches(submission);
        CheckPublished(submission.packets.size()==2 && submission.batches.size()==1 && submission.batches[0].instanceCount==2 &&
            submission.packets[0].pipeline==ready.pipeline && submission.packets[0].pipelineHash==13 &&
            submission.packets[0].descriptorSets==sets && submission.packets[0].geometry==geometry &&
            submission.packets[0].mainCameraProxy==input.proxy && submission.packets[0].stableOrder==42 &&
            submission.instanceData[0].transformIndex==5 && submission.instanceData[1].transformIndex==50,
            "Published GBuffer assembly changed resource identity, instance order or batch compatibility");
        {
            // 截获生产 command owner 的 native 发射，不创建 GPU；证明 prepared/general 共用同一状态缓存。
            NativeBindProbe calls;VansVKCommandBuffer command{};
            command.BindPreparedGraphicsPipeline(ready.pipeline,ready.pipelineLayout);
            command.BindPreparedGraphicsDescriptorSets(ready.pipelineLayout,sets);
            command.BindPreparedGraphicsPipeline(ready.pipeline,ready.pipelineLayout);
            command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,ready.pipelineLayout,0,sets,{});
            CheckPublished(calls.pipelines==1 && calls.descriptors==1,"Prepared/general bind owners duplicated identical native state");
            const auto nextLayout=Handle<VkPipelineLayout>(41);
            command.BindGraphicsPipeline(Handle<VkPipeline>(42),nextLayout);
            command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,nextLayout,0,sets,{});
            command.BindPreparedGraphicsPipeline(Handle<VkPipeline>(42),nextLayout);
            command.BindPreparedGraphicsDescriptorSets(nextLayout,sets);
            CheckPublished(calls.pipelines==2 && calls.descriptors==2,"General-to-prepared layout change lost shared cache invalidation");
            command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,nextLayout,1,{sets[1]},{});
            command.BindPreparedGraphicsDescriptorSets(nextLayout,sets);
            CheckPublished(calls.descriptors==4,"A partial general bind left a stale prepared descriptor cache");
        }
        {
            NativeBindProbe calls;VansVKCommandBuffer primary;
            primary.GetVKCommandBuffer()=Handle<VkCommandBuffer>(51);
            std::vector<VkCommandBuffer> secondary{Handle<VkCommandBuffer>(52)};
            auto bind=[&] {
                primary.BindPreparedGraphicsPipeline(ready.pipeline,ready.pipelineLayout);
                primary.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,ready.pipelineLayout,0,sets,{256});
                const VkDeviceSize offset=0;
                primary.BindVertexBuffers(0,1,&geometry.vertexBuffer,&offset);
                primary.BindIndexBuffer(geometry.indexBuffer,0,VK_INDEX_TYPE_UINT32);
            };
            bind();bind();
            CheckPublished(calls.pipelines==1 && calls.descriptors==1 && calls.vertices==1 && calls.indices==1,
                "Primary did not reuse identical bindings within a recording");
            primary.ExecuteSecondaryCommandBuffer(secondary);
            bind();bind();
            std::cout<<"SECONDARY_CACHE executed="<<calls.executions<<" pipeline="<<calls.pipelines
                <<" sets="<<calls.descriptors<<" vertex="<<calls.vertices<<" index="<<calls.indices<<'\n';
            CheckPublished(calls.executions==1 && calls.pipelines==2 && calls.descriptors==2 &&
                calls.dynamicOffset==256 && calls.vertices==2 && calls.indices==2,
                "Executing secondary commands retained undefined primary bindings");
        }
        std::cout<<"PUBLISHED_GBUFFER_PASS canonical=1 immutable=1 abi=1 material=1 mesh_observer=1 packet=1\n";
        return true;
    }
    catch(const std::exception& error)
    { std::cerr<<"PUBLISHED_GBUFFER_FAIL "<<error.what()<<'\n';return false; }
}
