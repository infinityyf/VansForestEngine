#include "MaterialTestSurface.h"
#include "../EngineCore/SceneRuntime/VansRuntimeWorld.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNode.h"
#include "../EngineCore/SceneRuntime/Transform/VansTransformStore.h"
#include "../EngineCore/RenderCore/ShadowCore/VansPunctualShadowFrameState.h"
#include "../EngineCore/RenderCore/VansRenderFrame.h"
#include "../EngineCore/RenderCore/ShadowCore/VansWorldShadowContent.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/BRDFData/VansGIWorldLightIndex.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace VansTests
{
struct VansPunctualShadowDeltaAccess
{
    static void Prepare(VansGraphics::VansPunctualShadowFrameState& state,
        VansGraphics::VansShadowCasterStore& casters,
        VansGraphics::VansRenderSceneFrameSnapshot& scene, std::uint64_t frame,
        const std::vector<std::uint64_t>& changed={})
    { casters.Publish(scene);state.PreparePublishedFrame(scene,frame,casters,changed); }
    static std::vector<std::uint32_t> ResidentLights(
        const VansGraphics::VansPunctualShadowFrameState& state, std::uint64_t identity)
    {
        const auto found=state.m_MaterialResidentLights.find(identity);
        std::vector<std::uint32_t> lights;
        if (found != state.m_MaterialResidentLights.end())
            for (const auto& entry : found->second) lights.push_back(entry.first);
        return lights;
    }

};
}

namespace
{
void RequireSourceChange(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}
using Kind = Vans::VansRuntimeSourceChangeKind;
using Change = Vans::VansRuntimeSourceChange;

bool ContainsChange(const std::vector<Change>& changes, Kind kind,
    Vans::VansEntityHandle entity, Vans::VansComponentHandle component = {})
{
    return std::any_of(changes.begin(), changes.end(), [&](const auto& change) {
        return change.kind == kind && change.entity == entity && change.component == component;
    });
}

void CheckHierarchyActivityBatch()
{
    Vans::VansRuntimeWorld world;
    const auto parent = world.CreateEntity({"parent", "Parent", {}, false});
    const auto child = world.CreateEntity({"child", "Child", parent});
    const auto leaf = world.CreateEntity({"leaf", "Leaf", child});
    auto add = [&](Vans::VansEntityHandle owner, bool enabled = true) {
        return world.AddComponent(owner, Vans::VansRuntimeComponentType_Render,
            Vans::VansRuntimeRenderComponent{}, {}, enabled);
    };
    const auto first = add(leaf);
    const auto second = add(child);
    const auto off = add(leaf, false);
    const auto third = add(leaf);
    RequireSourceChange(!world.IsComponentEffectivelyEnabled(first) &&
        !world.IsComponentEffectivelyEnabled(second), "creation ignored inactive ancestor");
    std::vector<Vans::VansComponentHandle> events;
    world.SetSourceChangeObserver([&](const Change& change) {
        if (change.kind == Kind::ComponentEnabled) events.push_back(change.component);
    });
    auto& commands = world.Commands();
    const auto point = Vans::VansRuntimeCommandCommitPoint::RuntimeFrame;
    commands.SetEntityActive(parent, true);
    commands.SetEntityActive(parent, false);
    world.CommitCommands(point);
    RequireSourceChange(events.empty(), "temporary activation escaped command batch");
    commands.SetEntityActive(parent, true);
    commands.SetEntityActive(parent, false);
    commands.DestroyEntity(parent, Vans::VansDestroyChildrenPolicy::ReparentToParent);
    commands.CreateEntity({"replacement", "New", {}, false});
    world.CommitCommands(point);
    const auto replacement = world.Entities().FindByGuid("replacement");
    RequireSourceChange(replacement.index == parent.index && replacement != parent &&
        world.IsComponentEffectivelyEnabled(first) && world.IsComponentEffectivelyEnabled(second) &&
        !world.IsComponentEffectivelyEnabled(off) && world.IsComponentEffectivelyEnabled(third),
        "surviving children did not inherit activity after deletion");
    RequireSourceChange(events == std::vector<Vans::VansComponentHandle>{first, second, third},
        "component activation order or multiplicity changed");
    events.clear();
    commands.SetParent(child, replacement);
    commands.DestroyEntity(leaf);
    commands.CreateEntity({"reused", "Reused"});
    world.CommitCommands(point);
    RequireSourceChange(events == std::vector<Vans::VansComponentHandle>{second} &&
        !world.GetComponentHeader(first) && !world.IsComponentEffectivelyEnabled(second),
        "destroyed owners or swap-removes corrupted deferred activity");
    const auto reused = world.Entities().FindByGuid("reused");
    const auto fresh = add(reused);
    RequireSourceChange(reused.index == leaf.index && reused != leaf &&
        !world.SetEntityActive(leaf, false) && world.IsComponentEffectivelyEnabled(fresh),
        "stale activity affected a reused entity");
    world.DestroyEntity(replacement, Vans::VansDestroyChildrenPolicy::ReparentToRoot);
    RequireSourceChange(world.IsComponentEffectivelyEnabled(second), "direct reparent did not update immediately");
    world.SetSourceChangeObserver({});
}

void CheckSubtreeTraversal()
{
    using Handle = Vans::VansEntityHandle;
    Vans::VansRuntimeWorld world;
    const auto outside = world.CreateEntity({});
    auto child = [&](Handle parent) { return world.CreateEntity({{}, {}, parent}); };
    const auto root = child(outside), left = child(root), first = child(left), last = child(left);
    const auto right = child(root), sibling = child(outside);
    const std::vector<Handle> preorder{root, left, first, last, right};
    for (auto owner : preorder)
        world.AddComponent(owner, Vans::VansRuntimeComponentType_Render, Vans::VansRuntimeRenderComponent{});
    std::vector<Handle> active, destroyed, removed;
    world.SetSourceChangeObserver([&](const Change& c) {
        if (c.kind == Kind::EntityActivity) active.push_back(c.entity);
        if (c.kind == Kind::EntityDestroyed) destroyed.push_back(c.entity);
        if (c.kind == Kind::ComponentRemoved) removed.push_back(c.entity);
    });
    RequireSourceChange(!world.SetParent(root, last) && !world.SetParent(first, first) &&
        world.SetEntityActive(root, false) && active == preorder, "hierarchy order or cycle check failed");
    RequireSourceChange(world.DestroyEntity(root) && removed == preorder &&
        destroyed == std::vector<Handle>{first, last, left, right, root} &&
        world.Entities().Get(outside)->children == std::vector<Handle>{sibling},
        "retirement changed sibling order, slot recycling or component cleanup");
    world.SetSourceChangeObserver({});

    const auto head = child(outside);
    RequireSourceChange(head.index == root.index && head != root && !world.SetParent(sibling, root),
        "retired parent generation accepted");
    auto tip = head;
    for (int i = 0; i < 16384; ++i) tip = child(tip);
    RequireSourceChange(!world.SetParent(head, tip) && world.SetEntityActive(head, false) &&
        !world.Entities().IsHierarchyActive(tip) && world.DestroyEntity(head) &&
        !world.IsAlive(tip) && world.Entities().AliveCount() == 2, "deep hierarchy did not fully retire");
}

void CheckRuntimeOwnerChanges()
{
    Vans::VansRuntimeWorld world;
    // 已有 storage 和订阅后才新建的 storage 均由同一 World owner 连接。
    auto* renders = world.GetOrRegisterStorage<Vans::VansRuntimeRenderComponent>(Vans::VansRuntimeComponentType_Render);
    std::vector<Change> changes;
    world.SetSourceChangeObserver([&](const auto& change) { changes.push_back(change); });
    auto root = world.CreateEntity({"source-root", "Root", {}, true});
    auto child = world.CreateEntity({"source-child", "Child", root, true});
    auto grandchild = world.CreateEntity({"source-grandchild", "Grandchild", child, true});
    auto inactive = world.CreateEntity({"source-inactive", "Inactive", {}, false});
    RequireSourceChange(ContainsChange(changes, Kind::EntityCreated, child), "create notification missing");
    const auto render = renders->Add(child, {});
    RequireSourceChange(ContainsChange(changes, Kind::ComponentAdded, child, render), "direct Add notification missing");
    auto* transforms = world.GetOrRegisterStorage<Vans::VansRuntimeTransformComponent>(Vans::VansRuntimeComponentType_Transform);
    const auto transform = transforms->Add(grandchild, {});
    RequireSourceChange(ContainsChange(changes, Kind::ComponentAdded, grandchild, transform), "future storage observer missing");

    changes.clear();
    RequireSourceChange(renders->SetEnabled(render, false, true), "direct disable failed");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentEnabled, child, render), "direct disable event missing");
    changes.clear();
    renders->SetEnabled(render, false, true);
    RequireSourceChange(changes.empty(), "identical enabled write emitted event");
    RequireSourceChange(world.SetComponentEnabled(render, true), "world enable failed");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentEnabled, child, render), "world enable event missing");

    changes.clear();
    RequireSourceChange(world.SetParent(child, inactive), "reparent failed");
    RequireSourceChange(ContainsChange(changes, Kind::EntityHierarchy, child), "hierarchy root event missing");
    RequireSourceChange(ContainsChange(changes, Kind::EntityActivity, child) &&
        ContainsChange(changes, Kind::EntityActivity, grandchild), "descendant activity event missing");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentEnabled, child, render), "effective component event missing");
    RequireSourceChange(!world.IsComponentEffectivelyEnabled(render), "inactive hierarchy did not disable component");
    changes.clear();
    RequireSourceChange(!world.SetParent(inactive, grandchild), "hierarchy cycle accepted");
    RequireSourceChange(changes.empty(), "rejected hierarchy emitted event");
    RequireSourceChange(world.SetParent(child, root), "reparent restore failed");
    RequireSourceChange(world.IsComponentEffectivelyEnabled(render), "effective enable did not recover");
    changes.clear();
    RequireSourceChange(world.SetEntityActive(root, false), "active change failed");
    RequireSourceChange(ContainsChange(changes, Kind::EntityActivity, root) &&
        ContainsChange(changes, Kind::EntityActivity, child), "active subtree event missing");
    RequireSourceChange(world.SetEntityActive(root, true), "active restore failed");

    changes.clear();
    renders->Get(render); // 普通读取不得伪装成修改事件。
    RequireSourceChange(changes.empty(), "mutable lookup itself emitted event");
    RequireSourceChange(renders->NotifyValueChanged(render), "value notification rejected live handle");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentValue, child, render), "explicit value write event missing");
    changes.clear();
    RequireSourceChange(!renders->NotifyValueChanged({}), "invalid value notification accepted");
    RequireSourceChange(changes.empty(), "invalid value notification emitted event");

    const auto second = renders->Add(grandchild, {});
    changes.clear();
    RequireSourceChange(renders->Remove(render), "direct remove failed");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentRemoved, child, render), "remove lost old full handle");
    RequireSourceChange(renders->GetHeader(second)->owner == grandchild &&
        renders->FindFirstOwnedBy(grandchild) == second, "swap remove corrupted moved owner");
    const auto replacement = renders->Add(child, {});
    RequireSourceChange(replacement.index == render.index && replacement.generation != render.generation,
        "component slot reuse lost generation");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentAdded, child, replacement), "reused component notification missing");

    changes.clear();
    RequireSourceChange(world.DestroyEntity(child), "destroy subtree failed");
    RequireSourceChange(ContainsChange(changes, Kind::EntityDestroyed, child) &&
        ContainsChange(changes, Kind::EntityDestroyed, grandchild), "destroy lost subtree full handle");
    RequireSourceChange(ContainsChange(changes, Kind::ComponentRemoved, child, replacement), "destroy lost component removal");
    changes.clear();
    world.Clear();
    RequireSourceChange(std::any_of(changes.begin(), changes.end(), [](const auto& c) { return c.kind == Kind::ComponentsCleared; }) &&
        ContainsChange(changes, Kind::EntitiesCleared, {}), "clear reset event missing");
    changes.clear();
    world.CreateEntity({"after-clear", "Reload", {}, true});
    RequireSourceChange(!changes.empty(), "Clear silently detached source observer");
    world.SetSourceChangeObserver({});
    changes.clear();
    world.CreateEntity({"detached", "Detached", {}, true});
    RequireSourceChange(changes.empty(), "detached source observer still called");

    Vans::VansEntityRegistry registry;
    registry.SetSourceChangeObserver([&](const auto& c) { changes.push_back(c); });
    const auto direct = registry.CreateEntity({"direct-registry", "Direct", {}, true});
    changes.clear();
    registry.SetSelfActive(direct, false);
    RequireSourceChange(ContainsChange(changes, Kind::EntityActivity, direct), "direct registry active write missing");
    registry.SetSourceChangeObserver({});
}

__declspec(noinline) bool AdmitCasterFixture(const VansGraphics::VansRenderSceneFrameSnapshot& scene)
{
    VansGraphics::VansRenderFrameBuilder builder(VansGraphics::VansRenderFrameId{1},VansGraphics::VansLogicFrameId{1},VansGraphics::VansSurfaceEpoch{1});
    return builder.SetScene(scene);
}
void CheckPunctualCasterDelta()
{
    using namespace VansGraphics;
    VansMaterial materialA,materialB;
    const auto identityA=materialA.GetRenderResourceId(),identityB=materialB.GetRenderResourceId();
    auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
    scene->sceneReady=true;scene->light.prepared=true;scene->light.punctualShadowMapWidth=64;
    scene->punctualShadow.prepared=true;scene->gi.prepared=true;scene->postProcess.prepared=true;
    scene->materials.prepared=true;
    for(auto* buffer:{&scene->materials.pbr,&scene->materials.cloth,&scene->materials.treeLeaf,
        &scene->materials.skin,&scene->materials.custom}) buffer->elementStride=1;
    for(std::uint32_t index=0;index<130;++index)
    {
        VansRenderShadowCasterInput caster;caster.proxy={index+1u,3u};caster.hasBounds=index%17u!=0;
        caster.shadowCasterMask=1u<<(index%2u);caster.updateRevision=1;caster.contentRevision=1;
        caster.materialIdentity=index%3u?identityA:identityB;
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.1f),glm::vec3(.1f),
            glm::translate(glm::mat4(1),glm::vec3(float(index%11)-5.0f,0,.5f)));
        scene->shadowCasters.push_back(caster);
    }
    VansShadowCasterStore casters;
    const auto updateAndCompare=[&] {
        RequireSourceChange(AdmitCasterFixture(*scene),"Delta fixture failed real frame admission");
        casters.Publish(*scene);
        for(const auto identity:{identityA,identityB})
        {
            std::vector<std::uint64_t> expected;
            for(const auto& caster:scene->shadowCasters)
                if(caster.materialIdentity==identity)expected.push_back(MakeRenderProxyStableId(caster.proxy));
            std::vector<std::uint64_t> actual;
            for(const auto proxy:casters.MaterialCasters(identity))
                actual.push_back(MakeRenderProxyStableId(proxy));
            std::sort(expected.begin(),expected.end());std::sort(actual.begin(),actual.end());
            RequireSourceChange(actual==expected,"Material reverse lost changed-page/full-generation membership");
        }
        for(std::uint32_t mask:{1u,2u,4u})
        {
            std::vector<VansRenderProxyHandle> expected;
            for(const auto& caster:scene->shadowCasters)
                if((caster.shadowCasterMask&mask)!=0 && (!caster.hasBounds || RenderBoundsIntersectsClipFrustum(caster.bounds,glm::mat4(1))))
                    expected.push_back(caster.proxy);
            std::vector<std::uint32_t> indices;casters.Query(glm::mat4(1),mask,indices);
            std::vector<VansRenderProxyHandle> actual;
            for(const auto index:indices)actual.push_back(casters.CasterAt(index).proxy);
            RequireSourceChange(actual==expected,
                "Incremental caster BVH changed brute-force source order/results");
        }
    };
    updateAndCompare();updateAndCompare();
    scene->shadowCasters.Edit(5,[&](auto& caster){caster.materialIdentity=identityB;++caster.updateRevision;});
    updateAndCompare();
    scene->shadowCasters.Edit(65,[](auto& caster){
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.1f),glm::vec3(.1f),
            glm::translate(glm::mat4(1),glm::vec3(0,0,.5f)));++caster.updateRevision;
    });
    updateAndCompare();
    scene->shadowCasters.Edit(65,[](auto& caster){++caster.contentRevision;++caster.updateRevision;});
    updateAndCompare();
    const auto retired=scene->shadowCasters[7].proxy;
    scene->shadowCasters.Edit(7,[](auto& caster){++caster.proxy.generation;});
    updateAndCompare();
    RequireSourceChange(!casters.FindCaster(retired) && casters.FindCaster(scene->shadowCasters[7].proxy),
        "Same-slot generation replacement retained removed caster history");
    auto first=scene->shadowCasters[5],last=scene->shadowCasters[92];
    scene->shadowCasters.Set(5,last);scene->shadowCasters.Set(92,first);
    updateAndCompare();
    const auto erased=scene->shadowCasters[64].proxy;
    scene->shadowCasters.erase(scene->shadowCasters.begin()+64);
    updateAndCompare();
    RequireSourceChange(!casters.FindCaster(erased),"Shape reconciliation retained removed caster");
    VansRenderShadowCasterInput added;added.proxy={700u,8u};added.shadowCasterMask=4;added.updateRevision=1;
    scene->shadowCasters.push_back(added);updateAndCompare();
    scene->shadowCasters.clear();updateAndCompare();
    RequireSourceChange(!casters.FindCaster(added.proxy),"Empty reconciliation retained caster");

    VansRenderProxyLookup<int> lookup;
    lookup.Emplace({10,1},11);lookup.Emplace({10,2},22);lookup.Emplace({10,3},33);lookup.Emplace({5,1},55);
    RequireSourceChange(lookup.Erase({10,2}) && !lookup.Find({10,2}) && *lookup.Find({10,1})==11 &&
        *lookup.Find({10,3})==33 && *lookup.Find({5,1})==55,"Sparse erase damaged same-slot generation chains");
    RequireSourceChange(lookup.Erase({10,3}) && lookup.Erase({5,1}) && lookup.Erase({10,1}) && lookup.Empty() &&
        !lookup.Erase({10,1}),"Sparse erase damaged swap-remove heads");
}

void CheckSharedShadowPublication()
{
    using namespace VansGraphics;
    VansGraphicsShader shader;
    shader.SetName(ForestTests::RegisterLitProgram(VansPass::SHADOW));
    VansMesh mesh;
    const auto* pass=&shader.PublishMaterialPassBinding();
    const auto* resource=&shader.PublishDrawBinding(mesh,{reinterpret_cast<VkDescriptorSetLayout>(std::uintptr_t(501))});
    auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
    scene->sceneReady=true;scene->sceneEpoch=71;scene->shadowOpaqueNodeCount=3;
    scene->light.prepared=true;scene->light.punctualShadowMapWidth=64;scene->punctualShadow.prepared=true;
    scene->gi.prepared=true;scene->postProcess.prepared=true;scene->materials.prepared=true;
    for(auto* buffer:{&scene->materials.pbr,&scene->materials.cloth,&scene->materials.treeLeaf,
        &scene->materials.skin,&scene->materials.custom})buffer->elementStride=1;
    for(std::uint32_t i=0;i<3;++i)
    {
        VansRenderShadowCasterInput caster;caster.proxy={i+1,1};caster.hasBounds=i<2;
        caster.cascadeSpatialIndexed=i==0;caster.updateRevision=1;caster.contentRevision=1;
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-1),glm::vec3(1),glm::mat4(1));
        scene->shadowCasters.push_back(caster);
        if(i<2)
        {
            VansRenderTransformFrameData transform;transform.proxy=caster.proxy;transform.transformSlot=i;
            transform.modelMatrix=glm::mat4(1);scene->transforms.push_back(transform);
        }
    }
    for(std::uint32_t i=0;i<3;++i)
    {
        VansRenderShadowDrawInput draw;draw.casterIndex=i<2?0:1;draw.transformIndex=draw.casterIndex;
        draw.proxy=scene->shadowCasters[draw.casterIndex].proxy;draw.stableOrder=i;draw.mesh=&mesh;
        draw.passBinding=draw.punctualPassBinding=pass;draw.resourceBinding=draw.punctualResourceBinding=resource;
        draw.geometry.vertexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t(101));
        draw.geometry.indexBuffer=reinterpret_cast<VkBuffer>(std::uintptr_t(102));draw.geometry.indexCount=3;
        draw.geometryRevision=1;draw.instanceData.transformIndex=std::int32_t(draw.transformIndex);
        draw.worldStaticEligible=draw.cascadeStaticEligible=true;scene->shadowDraws.push_back(draw);
    }
    VansShadowCasterStore casters;VansWorldShadowContent world;VansShadowCasterStability stability;
    const auto publish=[&]
    {
        RequireSourceChange(AdmitCasterFixture(*scene),"Shared shadow fixture failed real input admission");
        casters.Publish(*scene);stability.ResetForScene(scene->sceneEpoch);world.Prepare(*scene,casters,stability);
    };
    publish();
    const VansRenderProxyHandle first{1,1};
    RequireSourceChange(casters.CascadeSources(first)==std::vector<std::uint32_t>{0,1} &&
        casters.PunctualSources(first)==std::vector<std::uint32_t>{0,1} &&
        casters.CascadeFallbacks()==std::vector<VansRenderProxyHandle>{{2,1},{3,1}},
        "Shared source associations or spatial fallback classification are incorrect");
    RequireSourceChange(world.Sources()==std::vector<std::uint32_t>{0,1,2},"World did not publish all eligible sources");
    const auto original=world.Input().content;publish();
    RequireSourceChange(casters.Changes().empty() && casters.ChangedDraws().empty() && world.Input().content==original,
        "Unchanged frozen input caused caster/source deltas or changed World content");
    scene->transforms.Edit(0,[](auto& value){value.modelMatrix[3][0]=2;});
    scene->shadowCasters.Edit(0,[](auto& value){++value.updateRevision;value.bounds=
        MakeRenderBoundsFromLocalAABB(glm::vec3(-1),glm::vec3(1),glm::translate(glm::mat4(1),glm::vec3(2,0,0)));});
    publish();RequireSourceChange(world.Sources()==std::vector<std::uint32_t>{2},"Moving World source was not removed");
    for(unsigned frame=1;frame<=16;++frame)
    {
        publish();RequireSourceChange(world.Sources()==(frame<16?std::vector<std::uint32_t>{2}:std::vector<std::uint32_t>{0,1,2}),
            "Duplicate draws advanced settling more than once per frozen frame");
    }
    RequireSourceChange(!stability.Preview(first,scene->transforms[0].modelMatrix),
        "World readmission changed conservative CSM dynamic history");
    const auto settled=world.Input().content;
    scene->shadowDraws.Edit(1,[](auto& draw){++draw.geometryRevision;draw.punctualPassBinding=nullptr;draw.punctualResourceBinding=nullptr;});
    publish();RequireSourceChange(world.Input().content!=settled && casters.PunctualSources(first)==std::vector<std::uint32_t>{0} &&
        casters.CascadeSources(first)==std::vector<std::uint32_t>{0,1},"Content or pass delta was not published to the correct consumer");
    auto a=scene->shadowDraws[0],b=scene->shadowDraws[2];a.stableOrder=2;b.stableOrder=0;
    scene->shadowDraws.Set(0,b);scene->shadowDraws.Set(2,a);publish();
    RequireSourceChange(casters.CascadeSources(first)==std::vector<std::uint32_t>{1,2} &&
        casters.CascadeSources({2,1})==std::vector<std::uint32_t>{0},"Same-size source reorder lost one-to-many associations");
    scene->shadowCasters.Edit(0,[](auto& value){++value.proxy.generation;});
    scene->transforms.Edit(0,[](auto& value){++value.proxy.generation;});
    for(auto index:{1u,2u})scene->shadowDraws.Edit(index,[](auto& value){++value.proxy.generation;});
    publish();RequireSourceChange(!casters.FindCaster(first) && casters.CascadeSources(first).empty() &&
        casters.CascadeSources({1,2})==std::vector<std::uint32_t>{1,2},"Proxy generation reuse retained retired source associations");
    scene->shadowCasters.Edit(1,[](auto& value){value.cascadeSpatialIndexed=true;});publish();
    RequireSourceChange(casters.CascadeFallbacks()==std::vector<VansRenderProxyHandle>{{3,1}},
        "Spatial membership delta retained redundant fallback work");
    ++scene->sceneEpoch;scene->shadowCasters.clear();scene->shadowDraws.clear();scene->transforms.clear();scene->shadowOpaqueNodeCount=0;
    publish();RequireSourceChange(!casters.FindCaster({1,2}) && world.Sources().empty() && casters.CascadeSources().empty(),
        "Scene epoch retirement retained caster or World content data");
}

void CheckSecondaryMaterialContentInvalidation()
{
    using namespace VansGraphics;
    VansPunctualShadowManager manager;
    VansPunctualShadowCameraData camera;
    std::vector<VansPunctualShadowLightInput> lights(2);
    for(std::uint32_t index=0;index<lights.size();++index)
    {
        auto& light=lights[index];light.stableLightId=100u+index;light.gpuLightIndex=index;
        light.type=VansPunctualShadowLightType::Point;light.position={20.0f*index,0,-3};
        light.intensity=10;light.radius=3;light.settings.castShadows=true;
        light.settings.resolution=VansShadowResolution::R128;light.settings.maxShadowDistance=100;
    }
    RequireSourceChange(!manager.InvalidateLightContents(999u),"Missing resident accepted targeted content invalidation");
    manager.PrepareFrame(camera,lights,1);manager.NotifyRenderJobsSubmitted();
    manager.PrepareFrame(camera,lights,2);
    std::uint32_t secondary=0;VansShadowAtlasBlock originalBlock;
    for(const auto& light:manager.CaptureDebugSnapshot().lights)
        if(light.activeBlocks[0].atlasIndex==VANS_PUNCTUAL_SHADOW_SECONDARY_ATLAS_INDEX)
        {secondary=light.stableLightId;originalBlock=light.activeBlocks[0];}
    RequireSourceChange(secondary!=0,"Point fixture did not allocate real secondary six-face group");
    manager.NotifyRenderJobsSubmitted();
    const auto position=lights[secondary-100u].position;
    const auto bounds = [&](float z) {
        const auto center = position + glm::vec3(0, 0, z);
        return VansRenderAABB{center - glm::vec3(.1f), center + glm::vec3(.1f)};
    };
    const auto check = [&](std::uint32_t frame, std::uint32_t expected, std::uint32_t reason) {
        manager.PrepareFrame(camera, lights, frame);
        std::uint32_t mask = 0, atomic = 0;
        for (const auto& job : manager.GetRenderJobs()) if (job.stableLightId == secondary)
        {
            if (!atomic) atomic = job.atomicGroupId;
            const auto bit = 1u << job.faceIndex;
            RequireSourceChange(!(mask & bit) && atomic && atomic == job.atomicGroupId &&
                !job.rendersPendingAllocation && (job.dirtyReasons & reason), "Invalid secondary face group");
            mask |= bit;
        }
        const auto& gpu = manager.GetGPUShadowData()[manager.GetShadowMetaIndex(secondary)];
        RequireSourceChange(mask == expected && (gpu.flags & VansShadowGPU_HasAtlas) && gpu.viewCount == 6,
            "Dirty faces or current-frame view publication mismatch");
    };
    manager.InvalidateCastersInBounds(bounds(1), bounds(-1), VansShadowDirty_CasterTransform);
    check(3, 0x30u, VansShadowDirty_CasterTransform);
    check(4, 0x30u, VansShadowDirty_CasterTransform);
    manager.NotifyRenderJobsSubmitted();
    manager.InvalidateCastersInBounds(bounds(1), {}, VansShadowDirty_ResourceContents);
    check(5, 0x3fu, VansShadowDirty_ResourceContents);
    check(6, 0x3fu, VansShadowDirty_ResourceContents);
    manager.NotifyRenderJobsSubmitted();
    manager.PrepareFrame(camera,lights,7);
    RequireSourceChange((manager.GetGPUShadowData()[manager.GetShadowMetaIndex(secondary)].flags&VansShadowGPU_HasAtlas)!=0,
        "Accepted material update did not republish secondary group");
    for(const auto& light:manager.CaptureDebugSnapshot().lights)if(light.stableLightId==secondary)
        RequireSourceChange(light.activeBlocks[0].atlasIndex==originalBlock.atlasIndex &&
            light.activeBlocks[0].nodeIndex==originalBlock.nodeIndex && light.activeResolution==originalBlock.resolution,
            "Material invalidation changed allocation or quality policy");
    RequireSourceChange(std::none_of(manager.GetRenderJobs().begin(),manager.GetRenderJobs().end(),
        [&](const auto& job){return job.stableLightId==secondary;}),"Accepted update did not resume secondary static cache policy");
}

void CheckSubmittedMaterialCacheDependencies()
{
    using namespace VansGraphics;
    VansMaterial materials[3];
    auto scene=std::make_unique<VansRenderSceneFrameSnapshot>();
    scene->sceneReady=true;scene->sceneEpoch=7;
    scene->light.prepared=true;scene->light.punctualShadowMapWidth=64;
    scene->light.pointLights.resize(2);
    scene->punctualShadow.prepared=true;scene->gi.prepared=true;scene->postProcess.prepared=true;
    scene->materials.prepared=true;
    for(auto* buffer:{&scene->materials.pbr,&scene->materials.cloth,&scene->materials.treeLeaf,
        &scene->materials.skin,&scene->materials.custom}) buffer->elementStride=1;
    for(std::uint32_t index=0;index<2;++index)
    {
        VansPunctualShadowLightInput light;light.stableLightId=200u+index;light.gpuLightIndex=index;
        light.type=VansPunctualShadowLightType::Point;light.position={20.0f*index,0,-3};
        light.intensity=10;light.radius=3;light.settings.castShadows=true;
        light.settings.resolution=VansShadowResolution::R128;light.settings.maxShadowDistance=100;
        scene->punctualShadow.lights.push_back(light);
        VansRenderShadowCasterInput caster;caster.proxy={index+1u,1u};caster.hasBounds=true;
        caster.materialIdentity=materials[index].GetRenderResourceId();caster.updateRevision=1;caster.contentRevision=1;
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.2f),glm::vec3(.2f),
            glm::translate(glm::mat4(1),light.position+glm::vec3(0,0,.5f)));
        scene->shadowCasters.push_back(caster);
    }
    VansPunctualShadowFrameState state;VansShadowCasterStore casters;
    const auto prepare=[&](std::uint64_t frame,const std::vector<std::uint64_t>& changed=std::vector<std::uint64_t>{}) {
        scene->punctualShadowJobs.clear();scene->features.hasPunctualShadowJobs=false;
        RequireSourceChange(AdmitCasterFixture(*scene),"Resident-dependency fixture failed checked admission");
        state.RequestDebugSnapshot();
        VansTests::VansPunctualShadowDeltaAccess::Prepare(state,casters,*scene,frame,changed);
    };
    prepare(1);
    for(const auto& material:materials)
        RequireSourceChange(VansTests::VansPunctualShadowDeltaAccess::ResidentLights(state,material.GetRenderResourceId()).empty(),
            "Unsubmitted preparation published resident material dependencies");
    state.NotifyRenderJobsSubmitted();prepare(2);
    std::uint32_t secondary=0;
    for(const auto& light:state.RequestDebugSnapshot()->lights)
        if(light.activeBlocks[0].atlasIndex==VANS_PUNCTUAL_SHADOW_SECONDARY_ATLAS_INDEX)secondary=light.stableLightId;
    RequireSourceChange(secondary>=200u && secondary<202u,"Dependency fixture did not allocate real secondary group");
    const auto sourceIndex=secondary-200u;
    const auto identity=materials[sourceIndex].GetRenderResourceId();
    const auto containsSecondary=[&] {
        const auto lights=VansTests::VansPunctualShadowDeltaAccess::ResidentLights(state,identity);
        return std::find(lights.begin(),lights.end(),secondary)!=lights.end();
    };
    const auto secondaryJobCount=[&] {
        return std::count_if(scene->punctualShadowJobs.begin(),scene->punctualShadowJobs.end(),
            [&](const auto& job){return job.stableLightId==secondary;});
    };
    RequireSourceChange(containsSecondary(),"Accepted six-face cache lost its real material dependency");
    state.NotifyRenderJobsSubmitted();
    // Only the old +Z face is affected. Its previous dependency survives a rejected submission.
    scene->shadowCasters.Edit(sourceIndex,[](auto& caster) {
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.2f),glm::vec3(.2f),
            glm::translate(glm::mat4(1),glm::vec3(1000,0,0)));++caster.updateRevision;
    });
    prepare(3);
    RequireSourceChange(secondaryJobCount()==1 && containsSecondary(), "Movement missed the old resident face");
    prepare(4,{materials[2].GetRenderResourceId()});
    RequireSourceChange(secondaryJobCount()==1 && containsSecondary(), "Unrelated content expanded a pending update");
    prepare(5,{identity});
    RequireSourceChange(secondaryJobCount()==6 && containsSecondary(),
        "Content change failed to invalidate cached old location after caster moved away");
    const auto meta = scene->punctualShadow.lights[sourceIndex].gpuLightIndex;
    RequireSourceChange((state.GetGPUShadowData()[meta].flags & VansShadowGPU_HasAtlas) != 0,
        "A complete current-frame replacement must publish its new views");
    // No acknowledgement: the old dependency survives a rejected empty-content redraw.
    prepare(6,{identity});
    RequireSourceChange(secondaryJobCount()==6 && containsSecondary(),"Unaccepted redraw dropped old resident dependencies");
    state.NotifyRenderJobsSubmitted();prepare(7,{identity});
    RequireSourceChange(secondaryJobCount()==0 && !containsSecondary() &&
        (state.GetGPUShadowData()[meta].flags&VansShadowGPU_HasAtlas)!=0,
        "Accepted complete empty redraw did not precisely replace dependency/publication");
    state.NotifyRenderJobsSubmitted();
    const auto originalPosition=scene->punctualShadow.lights[sourceIndex].position+glm::vec3(0,0,.5f);
    scene->shadowCasters.Edit(sourceIndex,[&](auto& caster) {
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.2f),glm::vec3(.2f),
            glm::translate(glm::mat4(1),originalPosition));++caster.updateRevision;
    });
    prepare(8,{identity});state.NotifyRenderJobsSubmitted();
    RequireSourceChange(containsSecondary(),"Real rebuilt cache did not restore its material dependency");
    scene->shadowCasters.Edit(sourceIndex,[&](auto& caster) {
        caster.bounds=MakeRenderBoundsFromLocalAABB(glm::vec3(-.2f),glm::vec3(.2f),
            glm::translate(glm::mat4(1),glm::vec3(1000,0,0)));
        caster.materialIdentity=materials[2].GetRenderResourceId();++caster.updateRevision;++caster.contentRevision;
    });
    prepare(9);
    RequireSourceChange(secondaryJobCount()==6 && containsSecondary(),
        "Material owner replacement lost old-position resident dependency before accepted redraw");
    state.NotifyRenderJobsSubmitted();
    RequireSourceChange(!containsSecondary(),"Complete replacement retained obsolete old-material dependency");
    ++scene->sceneEpoch;scene->shadowCasters.clear();scene->punctualShadow.lights.clear();scene->light.pointLights.clear();
    prepare(10);
    RequireSourceChange(!containsSecondary(),"Scene epoch retained obsolete resident dependencies");
}

void CheckPhysicsModeOwnerChanges()
{
    // 真实 Initialize 写口的 disabled 分支不创建 PhysX actor，也不需要 GPU。
    VansEngine::VansPhysicsNode node;
    VansEngine::PhysicsNodeProperties properties;
    properties.enabled = false;
    std::size_t notifications = 0;
    node.SetBodyTypeChangeObserver([&] { ++notifications; });
    node.Initialize(properties, 0u);
    RequireSourceChange(notifications == 0, "identical body mode emitted event");
    properties.bodyType = VansEngine::PhysicsBodyType::Dynamic;
    node.Initialize(properties, 0u);
    RequireSourceChange(notifications == 1 && !node.HasActor(), "body mode owner event missing");
    node.Initialize(properties, 0u);
    RequireSourceChange(notifications == 1, "identical reinitialize emitted body mode event");
    properties.bodyType = VansEngine::PhysicsBodyType::Static;
    node.Initialize(properties, 0u);
    RequireSourceChange(notifications == 2, "body mode restore missing");
    node.SetBodyTypeChangeObserver({});
    properties.bodyType = VansEngine::PhysicsBodyType::Dynamic;
    node.Initialize(properties, 0u);
    RequireSourceChange(notifications == 2, "body mode observer detach failed");
}

struct TransformObserverLease
{
    std::uint64_t first = 0, second = 0;
    ~TransformObserverLease()
    {
        Vans::VansTransformStore::RemoveValueChangeObserver(first);
        Vans::VansTransformStore::RemoveValueChangeObserver(second);
    }
};
void CheckTransformOwnerChanges()
{
    using Store = Vans::VansTransformStore;
    const auto id = Store::Allocate();
    const auto generation = Store::GetGeneration(id);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> first, second;
    TransformObserverLease lease;
    lease.first = Store::AddValueChangeObserver([&](auto changed, auto gen) { first.emplace_back(changed, gen); });
    lease.second = Store::AddValueChangeObserver([&](auto changed, auto gen) { second.emplace_back(changed, gen); });
    auto value = Store::Read(id);
    Store::Write(id, value);
    RequireSourceChange(first.empty() && second.empty(), "identical transform emitted change");
    Store::MarkDirty(id);
    Store::ClearDirty();
    RequireSourceChange(first.empty(), "physics dirty emitted value event");
    value.m_Position.x += 1.0f;
    Store::Write(id, value);
    RequireSourceChange(first.size() == 1 && first == second && first.back() == std::make_pair(id, generation),
        "real transform write did not reach independent observers");
    Store::ClearDirty();
    RequireSourceChange(first.size() == 1, "ClearDirty consumed observer history");
    Store::RemoveValueChangeObserver(lease.second);
    lease.second = 0;
    value.m_Rotation.y += 7.0f;
    Store::Write(id, value);
    RequireSourceChange(first.size() == 2 && second.size() == 1, "transform observer detach failed");
    Store::Release(id);
    RequireSourceChange(first.back() == std::make_pair(id, generation) &&
        Store::GetGeneration(id) != generation && !Store::IsAllocated(id), "release lost old generation identity");
    first.clear();
    const auto next = Store::Allocate();
    RequireSourceChange(first.size() == 1 && first.back() == std::make_pair(next, Store::GetGeneration(next)),
        "allocate did not publish live generation");
    Store::Release(next);
    Store::RemoveValueChangeObserver(lease.first);
    lease.first = 0;
}

void CheckWorldLightPublication()
{
    using namespace VansGraphics::WorldLightIndex;
    Publication owner;
    const auto allZero=[](const Index& index) {
        const auto* bytes=reinterpret_cast<const unsigned char*>(&index);
        return std::all_of(bytes,bytes+sizeof(Index),[](unsigned char byte){return byte==0;});
    };
    owner.Prepare({1,0,0});owner.Record(0,{1,2,3},1);
    const auto first=owner.Finish();
    RequireSourceChange(first && first->originAndEnabled[3]==1,"Light owner did not publish its prepared support");
    const auto frozen=std::make_unique<Index>(*first);
    owner.Prepare({1,0,0});owner.Record(0,{1,2,3},1);
    RequireSourceChange(owner.Finish()==first,"Unchanged light support republished its immutable index");
    owner.Record(0,{8,2,3},1);
    const auto moved=owner.Finish();
    RequireSourceChange(moved && moved!=first && std::memcmp(first.get(),frozen.get(),sizeof(Index))==0 &&
        moved->originAndEnabled[0]!=first->originAndEnabled[0],"Changed light mutated a previously submitted index");

    owner.Record(0,{8,2,3},std::numeric_limits<float>::quiet_NaN());
    const auto invalidRadius=owner.Finish();
    RequireSourceChange(invalidRadius && allZero(*invalidRadius),"Invalid light radius retained partial index data");
    owner.Record(0,{8,std::numeric_limits<float>::quiet_NaN(),3},1);
    const auto invalidCenter=owner.Finish();
    RequireSourceChange(invalidCenter && allZero(*invalidCenter),"Invalid light center retained partial index data");
    // X 的范围合法，Y 的两个有限端点相减溢出；失败不能留下已写入的 X header。
    const float extreme=std::numeric_limits<float>::max()*.75f;
    owner.Prepare({2,0,0});owner.Record(0,{3,extreme,0},1);owner.Record(1,{3,-extreme,0},1);
    const auto invalidExtent=owner.Finish();
    RequireSourceChange(invalidExtent && allZero(*invalidExtent),"Later-axis extent failure published a partial light index");
    owner.Prepare({1,0,0});owner.Record(0,{1,2,3},1);
    const auto recovered=owner.Finish();
    RequireSourceChange(recovered && std::memcmp(recovered.get(),frozen.get(),sizeof(Index))==0 &&
        allZero(*invalidExtent) && std::memcmp(first.get(),frozen.get(),sizeof(Index))==0,
        "Light publication failed to recover or changed an older immutable result");
    const Support support{{1,2,3},1,0};
    const auto built=Build(&support,1);
    RequireSourceChange(std::memcmp(&built,recovered.get(),sizeof(Index))==0,"Public light Build disagrees with its production owner");
    const Support overflow[]{{{3,extreme,0},1,0},{{3,-extreme,0},1,1}};
    RequireSourceChange(allZero(Build(overflow,2)),"Public light Build changed its checked invalid-result semantics");
    owner.Prepare({0,0,0});
    const auto empty=owner.Finish();
    RequireSourceChange(empty && allZero(*empty) && owner.Finish()==empty,"Disabled light publication did not settle to a stable empty index");
}
}

int RunRuntimeSourceChangeContractTests()
{
    try
    {
        CheckHierarchyActivityBatch();
        CheckSubtreeTraversal();
        CheckRuntimeOwnerChanges();
        CheckTransformOwnerChanges();
        CheckPhysicsModeOwnerChanges();
        CheckPunctualCasterDelta();
        CheckSharedShadowPublication();
        CheckSecondaryMaterialContentInvalidation();
        CheckSubmittedMaterialCacheDependencies();
        CheckWorldLightPublication();
        std::puts("RUNTIME_SOURCE_CHANGE_CONTRACT_PASS transform_value=owner physics_dirty=independent multi_observer=1 hierarchy_subtree=1 direct_storage=1 generation=full clear_detach=1 physics_mode=owner punctual_delta=1 shared_shadow_sources=1 world_settling_per_frame=1 material_reverse=1 secondary_content_retry=1 submitted_cache_dependencies=1 world_light_publication=1");
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::fprintf(stderr, "RUNTIME_SOURCE_CHANGE_CONTRACT_FAIL %s\n", exception.what());
        return 1;
    }
}
