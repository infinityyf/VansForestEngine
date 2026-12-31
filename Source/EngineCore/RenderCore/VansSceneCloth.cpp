#include "VansScene.h"
#include "VansSceneCloth.h"
#include "VansRenderSceneSnapshot.h"
#include "VulkanCore/VansMesh.h"
#include "VulkanCore/VansVKDevice.h"
#include "VulkanCore/VansVKCommandBuffer.h"
#include "VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../AnimationCore/VansAnimationNode.h"
#include "../AnimationCore/VansPoseMath.h"
#include "../PhysicsCore/VansPhysics.h"
#include "../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../SceneRuntime/VansRuntimeWorld.h"
#include "../ScriptCore/VansScriptContext.h"
#include "../Util/VansLog.h"
#include "../Util/VansProfiler.h"
#include "../Util/VansJobSystem.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
namespace
{
struct PreparedClothRenderBinding
{
    std::unique_ptr<VansClothRenderBinding> binding;
    std::string error;
};
class PrepareClothBinding final : public IVansRenderThreadTransaction
{
public:
    PrepareClothBinding(std::shared_ptr<const VansEngine::VansClothPreparedMesh> mesh,
        VkDescriptorSetLayout layout,VkDescriptorSet dummy,
        std::shared_ptr<PreparedClothRenderBinding> output)
        :m_Mesh(std::move(mesh)),m_Layout(layout),m_Dummy(dummy),m_Output(std::move(output)) {}
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto* device=dynamic_cast<VansVKDevice*>(&backend);
        if(!device) {m_Output->error="Cloth render preparation requires the active Vulkan backend";return false;}
        m_Output->binding=std::make_unique<VansClothRenderBinding>(m_Mesh);
        return m_Output->binding->Initialize(device->GetLogicDevice(),m_Layout,m_Dummy,m_Output->error);
    }
private:
    std::shared_ptr<const VansEngine::VansClothPreparedMesh> m_Mesh;
    VkDescriptorSetLayout m_Layout;
    VkDescriptorSet m_Dummy;
    std::shared_ptr<PreparedClothRenderBinding> m_Output;
};

class VansClothResourceBarrier final : public IVansRenderThreadTransaction
{
public:
    bool Execute(VansGraphicsDevice& backend) override {return backend.WaitForIdle();}
};

VansEngine::VansClothMeshInput MeshInput(VansRenderNode& node)
{
    auto& mesh = *node.m_Mesh;
    return {&mesh.GetMeshRawPositionData(), &mesh.GetMeshRawTexCoordData(), &mesh.GetMeshTriangleIndex(),
        mesh.GetMeshVertexCount(), mesh.GetMeshVertexStride(), node.GetTransformMatrix()};
}

bool PositiveScale(const glm::mat4& matrix, glm::vec3& scale)
{
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        if (!std::isfinite(matrix[c][r])) return false;
    for (int c=0;c<3;++c) scale[c]=glm::length(glm::vec3(matrix[c]));
    if (glm::any(glm::lessThanEqual(scale,glm::vec3(1.0e-6f))) || glm::determinant(glm::mat3(matrix))<=0) return false;
    for (int a=0;a<3;++a) for (int b=a+1;b<3;++b)
        if (std::abs(glm::dot(glm::vec3(matrix[a])/scale[a],glm::vec3(matrix[b])/scale[b]))>0.0001f) return false;
    return true;
}

VansAnimationNode* AnimationSource(Vans::VansRuntimeWorld& world, Vans::VansComponentHandle handle)
{
    auto* storage=world.FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation);
    auto* component=storage?storage->Get(handle):nullptr;
    return component?component->animationNode:nullptr;
}

bool AttachmentReference(const Vans::VansTransformGraph& graph,const VansSkeletonAnchorRegistry& anchors,
    std::uint32_t meshTransform,std::uint32_t sourceTransform,glm::dmat4& reference,std::string& error)
{
    reference=glm::dmat4(1);
    // The authored parent chain defines mesh placement in source model space.
    // Source world motion and the animation's current pose never define a bind.
    for(std::size_t depth=0;meshTransform!=sourceTransform;++depth)
    {
        const auto* link=graph.GetLink(meshTransform);
        Vans::VansLocalTransform local;glm::mat4 anchor(1);
        if(depth>=1024 || !link || !graph.TryGetLocalTransform(meshTransform,local))
        {error="Animated Cloth must follow a canonical parent chain beneath its animation source entity";return false;}
        if(link->usesAnchor && !anchors.ResolveReferenceModelSpaceTransform(link->anchor,anchor,error))return false;
        reference=glm::dmat4(anchor)*glm::dmat4(local.ToMatrix())*reference;
        meshTransform=link->parentTransformId;
    }
    return true;
}

bool ReferenceMatches(const Vans::VansTransformGraph& graph,const VansSkeletonAnchorRegistry& anchors,
    Vans::VansRuntimeWorld& world,const VansSceneClothRuntime& runtime,std::string& error)
{
    if(!runtime.animationSource.IsValid())return true;
    auto* animation=AnimationSource(world,runtime.animationSource);
    glm::dmat4 reference;
    if(!animation || !AttachmentReference(graph,anchors,runtime.renderNode->m_TransformID,
        animation->GetTransformID(),reference,error))return false;
    // Compare each basis/translation vector relative to its magnitude. A
    // near-zero element of a scaled rotation has no independent relative scale.
    for(int c=0;c<4;++c)
        if(glm::length(reference[c]-runtime.attachmentReference[c])>
            1.0e-6*std::max(1.0,glm::length(reference[c])))return false;
    return true;
}

enum class ClothBindingState { Current,Unavailable,Changed };
ClothBindingState BindingState(VansScene& scene,const VansSceneClothRuntime& runtime,const Vans::VansSceneClothConfig& config)
{
    auto& world=*scene.GetRuntimeWorld();
    glm::vec3 scale;
    if(!PositiveScale(runtime.renderNode->GetTransformMatrix(),scale))return ClothBindingState::Unavailable;
    bool changed=glm::any(glm::greaterThan(glm::abs(scale-runtime.mesh->initialScale),1.0e-4f*glm::max(scale,glm::vec3(1))));
    if(config.animationSource)
    {
        const auto current=world.FindComponentByGuid(config.animationSource->componentGuid,Vans::VansRuntimeComponentType_Animation);
        auto* animation=AnimationSource(world,current);
        if(!animation)return ClothBindingState::Unavailable;
        changed|=current!=runtime.animationSource || animation->GetSkeleton().signature!=runtime.skeletonSignature;
    }
    for(std::size_t p=0;p<runtime.proxies.size();++p)
    {
        const auto& guid=config.spheres[p].entityGuid;
        const auto current=world.Entities().FindByGuid(guid);
        auto* proxy=scene.FindObjectByGuid(guid);
        if(!current.IsValid() || !proxy || !Vans::VansTransformStore::IsAllocated(proxy->m_TransformID))
            return ClothBindingState::Unavailable;
        changed|=current!=runtime.proxies[p].entity || proxy->m_TransformID!=runtime.proxies[p].transform ||
            Vans::VansTransformStore::GetGeneration(proxy->m_TransformID)!=runtime.proxies[p].generation;
    }
    return changed?ClothBindingState::Changed:ClothBindingState::Current;
}

bool CollectPins(Vans::VansRuntimeWorld& world, const VansSceneClothRuntime& runtime,
    VansEngine::VansClothFrameInput& input, std::string& error)
{
    input.pinnedWorld.resize(runtime.mesh->pinnedLocalPositions.size());
    if (!runtime.animationSource.IsValid())
    {
        for (std::size_t p=0;p<input.pinnedWorld.size();++p)
            input.pinnedWorld[p]=glm::vec3(input.rootWorld*glm::vec4(runtime.mesh->pinnedLocalPositions[p],1));
        return true;
    }
    auto* animation=AnimationSource(world,runtime.animationSource);
    if (!animation || !world.IsComponentEffectivelyEnabled(runtime.animationSource))
    { error="Cloth animation source is unavailable or disabled";return false; }
    const auto pose=animation->GetFinalPoseView();
    if (!pose.IsValid() || pose.skeleton->signature!=runtime.skeletonSignature)
    { error="Cloth animation source skeleton changed; rebuild its binding";return false; }
    const auto transform=animation->GetTransformID();
    if (!Vans::VansTransformStore::IsAllocated(transform))
    { error="Cloth animation source transform is unavailable";return false; }
    const auto root=Vans::VansTransformStore::Read(transform).GetModelMatrix();
    for (std::size_t p=0;p<input.pinnedWorld.size();++p)
    {
        glm::vec4 position(0);
        const auto& skin=runtime.pinSkin[p];
        for (std::uint32_t i=0;i<skin.boneCount;++i)
        {
            const auto& influence=skin.boneWeights[i];
            if ((influence.boneIndex<0 || static_cast<std::size_t>(influence.boneIndex)>=pose.modelTransforms->size()))
            { error="Cloth pin bone is outside the final pose";return false; }
            position+=root*(*pose.modelTransforms)[influence.boneIndex]*glm::vec4(influence.boneLocalOffset,1)*influence.weight;
        }
        input.pinnedWorld[p]=glm::vec3(position);
    }
    return true;
}

bool CollectCollisionShapes(Vans::VansRuntimeWorld& world,const VansSceneClothRuntime& runtime,
    const Vans::VansSceneClothConfig& config,VansEngine::VansClothFrameInput& input,std::string& error)
{
    input.spheresWorld.clear();input.capsuleSpherePairs=runtime.capsulePairs;
    for(std::size_t s=0;s<runtime.proxies.size();++s)
    {
        const auto& proxy=runtime.proxies[s];glm::vec3 scale;
        if(!world.IsAlive(proxy.entity) || !world.Entities().IsHierarchyActive(proxy.entity) ||
            !Vans::VansTransformStore::IsAllocated(proxy.transform) ||
            Vans::VansTransformStore::GetGeneration(proxy.transform)!=proxy.generation)
        {error="Cloth collision proxy is unavailable: "+config.spheres[s].entityGuid;return false;}
        const auto matrix=Vans::VansTransformStore::Read(proxy.transform).GetModelMatrix();
        if(!PositiveScale(matrix,scale))
        {error="Cloth collision proxy requires a positive, unsheared Transform";return false;}
        input.spheresWorld.emplace_back(glm::vec3(matrix[3]),config.spheres[s].radius*std::max({scale.x,scale.y,scale.z}));
    }
    return true;
}

}

bool VansScene::CaptureClothSurface(const std::string& entityGuid,
    VansClothSurfaceSnapshot& surface,std::string& error) const
{
    surface={};error.clear();
    auto* node=FindPrimaryRenderNodeByEntityGuid(entityGuid);
    if (!node || !node->m_Mesh)
    { error="Cloth requires a ModelRenderer with CPU mesh data";return false; }
    if(!VansEngine::VansClothGeometryFingerprint(MeshInput(*node),surface.geometryFingerprint,error))return false;
    const auto& raw=node->m_Mesh->GetMeshRawPositionData();
    const auto count=node->m_Mesh->GetMeshVertexCount();
    surface.restLocalPositions.reserve(count);surface.worldPositions.reserve(count);
    const auto transform=node->GetTransformMatrix();
    surface.sourceVertices=raw;surface.sourceTexCoords=node->m_Mesh->GetMeshRawTexCoordData();
    surface.sourceStrideBytes=node->m_Mesh->GetMeshVertexStride();surface.rootWorld=transform;
    for(std::size_t v=0;v<count;++v)
    {
        const glm::vec3 local(raw[v*8],raw[v*8+1],raw[v*8+2]);
        surface.restLocalPositions.push_back(local);
        surface.worldPositions.push_back(glm::vec3(transform*glm::vec4(local,1)));
    }
    const auto& indices=node->m_Mesh->GetMeshTriangleIndex();
    surface.triangleIndices.assign(indices.begin(),indices.end());
    if(const auto found=m_ClothRuntimes.find(entityGuid);found!=m_ClothRuntimes.end())
    {
        const auto& runtime=*found->second;
        const auto* positions=runtime.presentationMode==VansSceneClothRuntime::PresentationMode::Rest?
            &runtime.restPresentation:m_ClothWorld->PresentationPositions(runtime.instance);
        if(positions && positions->size()==runtime.mesh->initialWorldParticles.size())
        {
            VansEngine::VansClothSurfaceScratch scratch;
            VansEngine::VansClothSurfacePositions(*runtime.mesh,*positions,transform,scratch,surface.worldPositions);
        }
        surface.collisionSpheres=runtime.input.spheresWorld;
        surface.capsuleSpherePairs=runtime.input.capsuleSpherePairs;
        surface.diagnostic=runtime.status.diagnostic;
    }
    return true;
}

std::unique_ptr<VansSceneClothRuntime> VansScene::PrepareClothRuntime(const std::string& entityGuid,const std::string& componentGuid,
    const Vans::VansSceneClothConfig& candidate,std::string& error)
{
    error.clear();
    const auto& config=candidate;
    auto* object=FindObjectByGuid(entityGuid);
    auto* node=FindPrimaryRenderNodeByEntityGuid(entityGuid);
    auto* device=dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
    const auto entity=m_RuntimeWorld?m_RuntimeWorld->Entities().FindByGuid(entityGuid):Vans::VansEntityHandle{};
    if (!object || !entity.IsValid() || !node || !node->m_Mesh || !device || componentGuid.empty() ||
        object->GetComponent<VansScriptAnimationComponent>() || node->HasValidSkeletalSkinningResources() || node->m_AnimationEnabled ||
        m_RuntimeWorld->FindComponentOwnedBy(entity,Vans::VansRuntimeComponentType_HairPhysics).IsValid() ||
        object->GetComponent<VansScriptLodGroupComponent>())
    { error="Cloth requires one ModelRenderer and a stable component identity, without another deformation owner";return {}; }
    const auto existing=m_RuntimeWorld->FindComponentOwnedBy(entity,Vans::VansRuntimeComponentType_Cloth);
    if (existing.IsValid() && m_RuntimeWorld->GetComponentHeader(existing)->stableGuid!=componentGuid)
    { error="Cloth component identity differs from the existing owner";return {}; }
    const auto identity=m_RuntimeWorld->FindComponentByGuid(componentGuid);
    if (identity.IsValid() && identity!=existing)
    { error="Cloth component identity is already owned by another component";return {}; }

    if (!m_TransformGraph.Resolve()) { error=m_TransformGraph.GetLastError();return {}; }
    auto runtime=std::make_unique<VansSceneClothRuntime>();
    runtime->renderNode=node;
    auto prepared=std::make_shared<VansEngine::VansClothPreparedMesh>();
    std::vector<std::uint32_t> pins;
    for (const auto& pin:config.pins) pins.push_back(pin.vertex);
    if (!VansEngine::VansPrepareClothMesh(MeshInput(*node),config.geometryFingerprint,config.weldGroups,
            pins,config.settings,config.simulationMesh,*prepared,error)) return {};
    runtime->mesh=prepared;

    if (config.animationSource)
    {
        const auto& source=*config.animationSource;
        runtime->animationSource=m_RuntimeWorld->FindComponentByGuid(source.componentGuid,Vans::VansRuntimeComponentType_Animation);
        const auto* header=m_RuntimeWorld->GetComponentHeader(runtime->animationSource);
        const auto sourceOwner=m_RuntimeWorld->Entities().FindByGuid(source.entityGuid);
        auto* animation=AnimationSource(*m_RuntimeWorld,runtime->animationSource);
        if (!header || header->owner!=sourceOwner || !animation)
        { error="Cloth animation source does not identify an Animation component on the specified entity";return {}; }
        const auto& skeleton=animation->GetSkeleton();
        runtime->skeletonSignature=skeleton.signature;
        std::vector<glm::mat4> reference;
        if (!VansPoseMath::BuildReferenceModelTransforms(skeleton,reference,&error)) return {};
        if(!AttachmentReference(m_TransformGraph,m_SkeletonAnchorRegistry,node->m_TransformID,
            animation->GetTransformID(),runtime->attachmentReference,error))return {};
        runtime->pinSkin.resize(prepared->pinnedParticles.size());
        for (std::size_t p=0;p<runtime->pinSkin.size();++p)
        {
            const auto particle=prepared->pinnedParticles[p];
            const auto found=std::find_if(config.pins.begin(),config.pins.end(),[&](const auto& pin)
                {return prepared->originalToParticle[pin.vertex]==particle;});
            if (found==config.pins.end() || !VansClothBindingResolver::Resolve(skeleton,found->influences,reference,
                    glm::vec3(runtime->attachmentReference*glm::dvec4(glm::dvec3(prepared->pinnedLocalPositions[p]),1)),runtime->pinSkin[p],error)) return {};
        }
    }
    std::unordered_map<std::string,std::uint32_t> sphereIds;
    for (const auto& sphere:config.spheres)
    {
        auto* proxy=FindObjectByGuid(sphere.entityGuid);
        const auto proxyEntity=m_RuntimeWorld->Entities().FindByGuid(sphere.entityGuid);
        glm::vec3 scale;
        if (!proxy || !proxyEntity.IsValid() || !Vans::VansTransformStore::IsAllocated(proxy->m_TransformID) ||
            !PositiveScale(Vans::VansTransformStore::Read(proxy->m_TransformID).GetModelMatrix(),scale))
        { error="Cloth collision sphere requires a resolved entity with a positive, unsheared Transform";return {}; }
        sphereIds.emplace(sphere.id,static_cast<std::uint32_t>(runtime->proxies.size()));
        runtime->proxies.push_back({proxyEntity,proxy->m_TransformID,Vans::VansTransformStore::GetGeneration(proxy->m_TransformID)});
    }
    for (const auto& capsule:config.capsules)
    { runtime->capsulePairs.push_back(sphereIds.at(capsule.sphereA));runtime->capsulePairs.push_back(sphereIds.at(capsule.sphereB)); }
    if(GetVertexDeformationDescriptorSet()!=VK_NULL_HANDLE)
    {
        // An already loaded scene must validate all replacement GPU resources
        // before publishing the typed component or retiring its current owner.
        auto output=std::make_shared<PreparedClothRenderBinding>();
        if(!ExecuteRenderThreadTransaction(std::make_unique<PrepareClothBinding>(prepared,
                GetVertexDeformationDescriptorSetLayout(),GetVertexDeformationDescriptorSet(),output)))
        {error=output->error.empty()?"Cloth replacement render preparation failed":output->error;return {};}
        runtime->renderBinding=std::move(output->binding);
    }
    else
    {
        // Initial assembly is followed by the mandatory scene render-preparation
        // stage, which establishes the descriptor owner before Ready is published.
        runtime->renderBinding=std::make_unique<VansClothRenderBinding>(prepared);
    }
    if (!m_ClothWorld) m_ClothWorld=std::make_unique<VansEngine::VansClothWorld>();
    runtime->instance=m_ClothWorld->Create(prepared,config.settings,error);
    if (!runtime->instance.IsValid()) return {};
    VansEngine::VansClothFrameInput initial;
    initial.instance=runtime->instance;initial.rootWorld=node->GetTransformMatrix();
    initial.gravityWorld=VansEngine::VansPhysicsSystem::GetInstance().GetGravity();
    std::string dependencyError;
    initial.dependenciesAvailable=CollectPins(*m_RuntimeWorld,*runtime,initial,dependencyError) &&
        CollectCollisionShapes(*m_RuntimeWorld,*runtime,config,initial,dependencyError);
    if(!m_ClothWorld->ValidateInput(initial,error))
    {m_ClothWorld->Destroy(runtime->instance);return {};}
    runtime->status.diagnostic=std::move(dependencyError);
    runtime->component=existing;
    return runtime;
}

bool VansScene::ConfigureCloth(const std::string& entityGuid,const std::string& componentGuid,
    const Vans::VansSceneClothConfig& config,bool enabled,std::string& error)
{
    return ApplyClothComponents({{entityGuid,componentGuid,config,enabled}},error);
}

bool VansScene::ApplyClothComponents(const std::vector<VansClothComponentUpdate>& updates,std::string& error)
{
    error.clear();
    if(!m_RuntimeWorld) {error="Cloth component editing requires a loaded Scene";return false;}
    struct Edit
    {
        VansClothComponentUpdate value;
        std::unique_ptr<VansSceneClothRuntime> candidate;
        Vans::VansComponentHandle existing;
        bool scalar=false;
    };
    std::vector<Edit> edits;
    edits.reserve(updates.size());
    auto* storage=m_RuntimeWorld->FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    if(!storage && std::any_of(updates.begin(),updates.end(),[](const auto& value){return value.config.has_value();}))
        storage=m_RuntimeWorld->GetOrRegisterStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    std::unordered_set<std::string> owners,identities;
    // Every identity and scalar edit is validated before allocating candidates.
    for(const auto& update:updates)
    {
        if(!owners.insert(update.entityGuid).second)
        {error="Cloth transaction contains duplicate owners";return false;}
        const auto entity=m_RuntimeWorld->Entities().FindByGuid(update.entityGuid);
        const auto existing=m_RuntimeWorld->FindComponentOwnedBy(entity,Vans::VansRuntimeComponentType_Cloth);
        Edit edit;edit.value=update;edit.existing=existing;
        if(update.config)
        {
            Vans::VansSceneClothConfig decoded;
            if(!entity.IsValid() || !Vans::VansReadClothData(Vans::VansWriteClothData(*update.config),decoded,error))return false;
            edit.value.config=std::move(decoded);
            const auto identity=m_RuntimeWorld->FindComponentByGuid(update.componentGuid);
            if(update.componentGuid.empty() || !identities.insert(update.componentGuid).second ||
                (identity.IsValid() && identity!=existing) ||
                (existing.IsValid() && m_RuntimeWorld->GetComponentHeader(existing)->stableGuid!=update.componentGuid))
            {error="Cloth transaction contains a stale or duplicate component identity";return false;}
            if(const auto* current=storage->Get(existing))
            {
                const auto runtime=m_ClothRuntimes.find(update.entityGuid);
                edit.scalar=Vans::VansClothBindingsEqual(current->config,*edit.value.config) && runtime!=m_ClothRuntimes.end() &&
                    BindingState(*this,*runtime->second,current->config)!=ClothBindingState::Changed &&
                    ReferenceMatches(m_TransformGraph,m_SkeletonAnchorRegistry,*m_RuntimeWorld,*runtime->second,error);
                if(edit.scalar && !ValidateClothResponse(update.entityGuid,*edit.value.config,error))return false;
            }
        }
        edits.push_back(std::move(edit));
    }
    // Unpublished native instances are owned by this scope on every failure path.
    struct CandidateCleanup
    {
        VansScene* scene;std::vector<Edit>& edits;
        ~CandidateCleanup()
        {for(auto& edit:edits) if(edit.candidate && edit.candidate->instance.IsValid()) scene->m_ClothWorld->Destroy(edit.candidate->instance);}
    } cleanup{this,edits};
    VansRayTracingGeometryEdits geometryEdits;
    for(auto& edit:edits)
    {
        if(edit.scalar)continue;
        if(edit.value.config)
        {
            edit.candidate=PrepareClothRuntime(edit.value.entityGuid,edit.value.componentGuid,*edit.value.config,error);
            if(!edit.candidate)return false;
            if(m_ClothRuntimes.find(edit.value.entityGuid)==m_ClothRuntimes.end())
                geometryEdits.clothExclusions.emplace(edit.candidate->renderNode,true);
        }
        else if(const auto found=m_ClothRuntimes.find(edit.value.entityGuid);found!=m_ClothRuntimes.end())
            geometryEdits.clothExclusions.emplace(found->second->renderNode,false);
    }
    if(!geometryEdits.clothExclusions.empty() && m_SceneState==VansSceneState::Ready &&
        !ReplaceRayTracingGeometry(geometryEdits,error))return false;
    if(geometryEdits.clothExclusions.empty() && m_SceneState==VansSceneState::Ready &&
        std::any_of(edits.begin(),edits.end(),[](const auto& edit){return bool(edit.candidate);}) &&
        !ExecuteRenderThreadTransaction(std::make_unique<VansClothResourceBarrier>()))
    {error="Cloth resource replacement could not retire submitted work";return false;}
    // Publication only moves prepared ownership and applies prevalidated values.
    for(auto& edit:edits)
    {
        const auto& value=edit.value;
        if(edit.scalar)
        {
            auto* current=storage->Get(edit.existing);
            if(current->config.settings!=value.config->settings)
            {
                if(!m_ClothWorld->ApplySettings(current->instance,value.config->settings,error))return false;
                current->config.settings=value.config->settings;
            }
            m_RuntimeWorld->SetComponentEnabled(edit.existing,value.enabled);
            if(auto* facade=FindObjectByGuid(value.entityGuid)->GetComponent<VansScriptClothComponent>())
                facade->MirrorRuntimeEnabledState(value.enabled,m_RuntimeWorld->IsComponentEffectivelyEnabled(edit.existing));
            continue;
        }
        const auto previous=m_ClothRuntimes.find(value.entityGuid);
        if(!value.config)
        {
            if(previous==m_ClothRuntimes.end())continue;
            RetireCloth(value.entityGuid);
            continue;
        }
        auto& runtime=*edit.candidate;
        if(edit.existing.IsValid())
        {
            auto* component=storage->Get(edit.existing);
            component->config=std::move(*edit.value.config);component->instance=runtime.instance;
            runtime.component=edit.existing;m_RuntimeWorld->SetComponentEnabled(edit.existing,value.enabled);
        }
        else
        {
            const auto entity=m_RuntimeWorld->Entities().FindByGuid(value.entityGuid);
            m_RuntimeWorld->Commands().AddClothComponent(entity,value.componentGuid,
                Vans::VansRuntimeClothComponent{std::move(*edit.value.config),runtime.instance},value.enabled);
            ApplyRuntimeActivity(m_RuntimeWorld->CommitCommands(m_SceneState==VansSceneState::Ready?
                Vans::VansRuntimeCommandCommitPoint::AuthoringTransaction:Vans::VansRuntimeCommandCommitPoint::SceneAssembly));
            runtime.component=m_RuntimeWorld->FindComponentByGuid(value.componentGuid,Vans::VansRuntimeComponentType_Cloth);
            if(!runtime.component.IsValid())throw std::logic_error("Prevalidated Cloth component publication failed");
        }
        if(previous!=m_ClothRuntimes.end())
        {runtime.status.preview=previous->second->status.preview;m_ClothWorld->Destroy(previous->second->instance);}
        auto* object=FindObjectByGuid(value.entityGuid);
        auto* facade=object->GetComponent<VansScriptClothComponent>();
        if(!facade){facade=new VansScriptClothComponent();facade->m_ComponentName="cloth";object->AddComponent(facade);}
        facade->m_ComponentGuid=value.componentGuid;
        facade->MirrorRuntimeEnabledState(value.enabled,m_RuntimeWorld->IsComponentEffectivelyEnabled(runtime.component));
        runtime.renderNode->SetClothRenderBinding(runtime.renderBinding.get());runtime.status.configured=true;
        m_ClothRuntimes[value.entityGuid]=std::move(edit.candidate);
    }
    return true;
}

bool VansScene::ValidateClothResponse(const std::string& entityGuid,const Vans::VansSceneClothConfig& candidate,std::string& error) const
{
    const auto found=m_ClothRuntimes.find(entityGuid);
    if(found==m_ClothRuntimes.end() || !m_RuntimeWorld || !m_ClothWorld)
    {error="Cloth response edit requires a configured component";return false;}
    const auto* storage=m_RuntimeWorld->FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    const auto* component=storage?storage->Get(found->second->component):nullptr;
    if(!component || !Vans::VansClothBindingsEqual(component->config,candidate))
    {error="Cloth binding changed and requires a structural component rebuild";return false;}
    if(component->config.settings==candidate.settings) return true;
    return m_ClothWorld->ValidateSettings(found->second->instance,candidate.settings,error);
}

bool VansScene::RemoveCloth(const std::string& entityGuid)
{
    if(m_ClothRuntimes.find(entityGuid)==m_ClothRuntimes.end())return true;
    std::string error;
    const bool applied=ApplyClothComponents({{entityGuid,{},std::nullopt,true}},error);
    if(!applied)VANS_LOG_ERROR("[Cloth] Component removal rejected; previous state retained: "<<error);
    return applied;
}

void VansScene::RetireCloth(const std::string& entityGuid)
{
    const auto found=m_ClothRuntimes.find(entityGuid);
    if(found==m_ClothRuntimes.end())return;
    auto& old=*found->second;
    old.renderNode->SetClothRenderBinding(nullptr);old.renderNode->SetClothWorldBounds(std::nullopt);
    m_ClothWorld->Destroy(old.instance);m_RuntimeWorld->RemoveComponent(old.component);
    if(auto* object=FindObjectByGuid(entityGuid))
        if(auto* facade=object->GetComponent<VansScriptClothComponent>())object->RemoveComponent(facade);
    m_ClothRuntimes.erase(found);
}

void VansScene::ClearCloth()
{
    // Scene teardown has already joined RenderThread and waited for the device.
    for (auto& entry:m_ClothRuntimes)
    {
        entry.second->renderNode->SetClothRenderBinding(nullptr);
        entry.second->renderNode->SetClothWorldBounds(std::nullopt);
    }
    if (m_ClothWorld) m_ClothWorld->Clear();
    m_ClothRuntimes.clear();m_ClothWorld.reset();
}

VansClothStatus VansScene::GetClothStatus(const std::string& entityGuid) const
{
    const auto found=m_ClothRuntimes.find(entityGuid);
    if(found==m_ClothRuntimes.end())return {};
    auto status=found->second->status;
    status.maximumStretchRatio=m_ClothWorld->MeasureStretchRatio(found->second->instance);
    return status;
}

bool VansScene::SetClothPreview(const std::string& entityGuid,bool playing,bool reset)
{
    const auto found=m_ClothRuntimes.find(entityGuid);
    if (m_LoadMode!=VansSceneLoadMode::Editor || found==m_ClothRuntimes.end()) return false;
    found->second->status.preview=playing;found->second->reset|=reset;return true;
}

bool VansScene::BeginClothSimulation(double gameplayDelta,double previewDelta,const Vans::VansWindSample& wind)
{
    if (m_ClothRuntimes.empty() || !m_RuntimeWorld || !m_ClothWorld) return false;
    VANS_PROFILE_SCOPE("Cloth::PrepareInputs",Vans::ProfileCategory::Physics);
    auto* storage=m_RuntimeWorld->FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    std::vector<std::string> removed;
    for(const auto& entry:m_ClothRuntimes)
        if(!storage || !storage->Get(entry.second->component)) removed.push_back(entry.first);
    for(const auto& guid:removed)
        if(!RemoveCloth(guid)) throw std::runtime_error("Removed Cloth component could not retire its render resources");
    // Scale changes alter rest lengths and masses. Rebuild at the same resource
    // safe point as an Inspector topology edit, before collecting frame values.
    std::vector<std::string> rebuild;
    for (const auto& entry:m_ClothRuntimes)
    {
        const auto& runtime=*entry.second;
        const auto* component=storage->Get(runtime.component);
        if(BindingState(*this,runtime,component->config)==ClothBindingState::Changed)
            rebuild.push_back(entry.first);
    }
    for (const auto& guid:rebuild)
    {
        const auto handle=m_ClothRuntimes.at(guid)->component;
        const auto* component=storage?storage->Get(handle):nullptr;
        const auto* header=m_RuntimeWorld->GetComponentHeader(handle);
        if (!component || !header) continue;
        const auto config=component->config;const auto componentGuid=header->stableGuid;const bool enabled=header->selfEnabled;
        std::string error;
        if (!ConfigureCloth(guid,componentGuid,config,enabled,error)) m_ClothRuntimes.at(guid)->status.diagnostic=error;
    }
    std::vector<VansEngine::VansClothFrameInput> inputs;inputs.reserve(m_ClothRuntimes.size());
    bool previewing=false;
    for (auto& entry:m_ClothRuntimes)
    {
        auto& r=*entry.second;auto& input=r.input;
        const auto* component=storage?storage->Get(r.component):nullptr;
        const auto* header=m_RuntimeWorld->GetComponentHeader(r.component);
        const auto rootWorld=r.renderNode->GetTransformMatrix();
        // 静态固定点沿用已有输入值；根矩阵、绑定或依赖变化后仍按原公式重算。
        const bool reuseStaticPins=component && !r.animationSource.IsValid() && input.instance==r.instance &&
            input.dependenciesAvailable && input.rootWorld==rootWorld &&
            input.pinnedWorld.size()==r.mesh->pinnedLocalPositions.size();
        input.instance=r.instance;input.enabled=header && header->effectiveEnabled &&
            (m_LoadMode==VansSceneLoadMode::Runtime || r.status.preview);
        input.reset=r.reset;input.dependenciesAvailable=component!=nullptr;
        input.rootWorld=rootWorld;
        input.gravityWorld=VansEngine::VansPhysicsSystem::GetInstance().GetGravity();
        input.wind=wind;
        std::string error;
        if (!reuseStaticPins && !CollectPins(*m_RuntimeWorld,r,input,error)) input.dependenciesAvailable=false;
        if(component && !CollectCollisionShapes(*m_RuntimeWorld,r,component->config,input,error))input.dependenciesAvailable=false;
        r.status.diagnostic=error;
        previewing|=input.enabled;
        inputs.push_back(std::move(input));
    }
    const auto timing=VansEngine::VansPhysicsSystem::GetInstance().GetTiming();
    std::string error;
    const bool started=m_ClothWorld->BeginAdvance(m_LoadMode==VansSceneLoadMode::Runtime?gameplayDelta:(previewing?previewDelta:0),
        timing.clothFixedTimeStep,timing.clothMaximumSteps,inputs,error);
    std::size_t index=0;
    for(auto& entry:m_ClothRuntimes)entry.second->input=std::move(inputs[index++]);
    if(!started)VANS_LOG_ERROR("[Cloth] "<<error);
    return started;
}

void VansScene::CompleteClothSimulation(VansRenderFrameId frameId,VansRenderSceneFrameSnapshot& snapshot)
{
    if(m_ClothRuntimes.empty() || !m_RuntimeWorld || !m_ClothWorld)return;
    VANS_PROFILE_SCOPE("Cloth::CompleteFrame",Vans::ProfileCategory::Physics);
    std::string error;
    if(m_ClothWorld->HasPendingAdvance() && !m_ClothWorld->CompleteAdvance(error))VANS_LOG_ERROR("[Cloth] "<<error);
    auto* storage=m_RuntimeWorld->FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    VANS_PROFILE_SCOPE("Cloth::BuildPresentation",Vans::ProfileCategory::RenderPrepare);
    std::vector<Vans::VansJobSystem::Job> geometryJobs;
    std::vector<std::string> geometryErrors(m_ClothRuntimes.size());
    std::vector<VansSceneClothRuntime::PresentationMode> modes(m_ClothRuntimes.size());
    snapshot.cloth.resize(m_ClothRuntimes.size());
    std::size_t index=0;
    for (auto& entry:m_ClothRuntimes)
    {
        auto& r=*entry.second;const auto frameIndex=index++;
        if (const auto* diagnostics=m_ClothWorld->Diagnostics(r.instance))
        { r.status.simulation=*diagnostics;if (!diagnostics->diagnostic.empty()) r.status.diagnostic=diagnostics->diagnostic; }
        const auto* component=storage?storage->Get(r.component):nullptr;
        const auto* positions=m_ClothWorld->PresentationPositions(r.instance);
        const auto* header=m_RuntimeWorld->GetComponentHeader(r.component);
        const bool rest=m_LoadMode==VansSceneLoadMode::Editor && header && header->effectiveEnabled && !r.status.preview;
        const auto mode=rest?VansSceneClothRuntime::PresentationMode::Rest:
            r.status.simulation.state==VansEngine::VansClothInstanceState::Active?
                VansSceneClothRuntime::PresentationMode::Simulated:VansSceneClothRuntime::PresentationMode::Frozen;
        if(rest && (r.restPresentation.empty() || r.restRoot!=r.input.rootWorld ||
            r.restDependenciesAvailable!=r.input.dependenciesAvailable ||
            (r.input.dependenciesAvailable && r.restPins!=r.input.pinnedWorld)))
        {
            VansEngine::VansClothRestPositions(*r.mesh,r.input.rootWorld,r.restPresentation);
            if (r.input.dependenciesAvailable) for (std::size_t p=0;p<r.mesh->pinnedParticles.size();++p)
                r.restPresentation[r.mesh->pinnedParticles[p]]=r.input.pinnedWorld[p];
            r.restRoot=r.input.rootWorld;r.restDependenciesAvailable=r.input.dependenciesAvailable;r.restPins=r.input.pinnedWorld;
        }
        if(rest)positions=&r.restPresentation;
        if (!positions || !component) continue;
        auto& frame=snapshot.cloth[frameIndex];frame.entityGuid=entry.first;frame.instance=r.instance;
        frame.model=r.input.rootWorld;
        if(r.reset || mode!=r.presentationMode || r.status.simulation.resetReason!=VansEngine::VansClothResetReason::None)
            r.historyResetFrame=frameId;
        frame.historyResetFrame=r.historyResetFrame;
        const auto* material=(r.renderNode->m_Material ? r.renderNode->m_Material->m_Cloth.get() : nullptr);
        const bool gpuSkinning=!material || material->m_Params.gpuSkinning;
        geometryJobs.emplace_back([binding=r.renderBinding.get(),positions,model=r.input.rootWorld,gpuSkinning,
            thickness=component->config.settings.thickness,output=&frame,outputError=&geometryErrors[frameIndex]]
        {
            if(gpuSkinning)binding->BuildGpuFrame(*positions,model,thickness,*output,*outputError);
            else binding->BuildFrame(*positions,model,thickness,*output,*outputError);
        });
        modes[frameIndex]=mode;
    }
    if(geometryJobs.size()>1 && Vans::VansJobSystem::Get().IsRunning())
    {
        const auto jobs=Vans::VansJobSystem::Get().QueueJobGroup(geometryJobs);jobs->Wait();
        if(jobs->HasErrors())throw std::runtime_error(jobs->GetError());
    }
    else for(auto& job:geometryJobs)job();
    index=0;
    for(auto& entry:m_ClothRuntimes)
    {
        auto& runtime=*entry.second;const auto frameIndex=index++;
        if(!geometryErrors[frameIndex].empty())runtime.status.diagnostic=geometryErrors[frameIndex];
        const auto& frame=snapshot.cloth[frameIndex];
        if(!frame.geometry)continue;
        runtime.reset=false;runtime.presentationMode=modes[frameIndex];
        // 同一不可变结果只发布一次；几何改变但 bounds 相同仍须通知 deformation 消费者。
        if(runtime.publishedGeometry!=frame.geometry)
        {
            runtime.publishedGeometry=frame.geometry;
            runtime.renderNode->SetClothWorldBounds(frame.bounds);
            runtime.renderNode->UpdateWorldBoundsFromTransform();
        }
    }
    snapshot.cloth.erase(std::remove_if(snapshot.cloth.begin(),snapshot.cloth.end(),
        [](const auto& frame){return !frame.geometry;}),snapshot.cloth.end());
}

bool VansScene::PrepareClothRenderResources()
{
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    for (auto& entry:m_ClothRuntimes)
    {
        auto& binding=*entry.second->renderBinding;
        if (binding.IsInitialized()) continue;
        std::string error;
        if (!binding.Initialize(device->GetLogicDevice(),GetVertexDeformationDescriptorSetLayout(),
                GetVertexDeformationDescriptorSet(),error))
        { VANS_LOG_ERROR("[Cloth] "<<error);return false; }
    }
    return true;
}

void VansScene::WriteClothResultsToStagingBuffers(const VansRenderSceneFrameSnapshot& snapshot)
{
    if (!PrepareClothRenderResources()) throw std::runtime_error("Cloth render resources could not be prepared");
    auto* device=static_cast<VansVKDevice*>(m_GraphicsDevice);
    for(const auto& frame:snapshot.cloth)
    {
        const auto found=m_ClothRuntimes.find(frame.entityGuid);
        if(found==m_ClothRuntimes.end() || found->second->instance!=frame.instance)continue;
        std::string error;
        if(!found->second->renderBinding->PrepareSlot(device->GetFrameResourceSlot(),frame,error))
            throw std::runtime_error(error);
    }
}

void VansScene::AppendClothUploadResources(VansFrameSubmitNode& node) const
{
    for(const auto& entry:m_ClothRuntimes)entry.second->renderBinding->AppendUploadResources(node);
}

void VansScene::AppendClothDrawResources(VansFrameSubmitNode& node) const
{
    for(const auto& entry:m_ClothRuntimes)entry.second->renderBinding->AppendDrawResources(node);
}

void VansScene::RecordClothVertexUploads(VansVKCommandBuffer& command,const VansRenderSceneFrameSnapshot& snapshot)
{
    if(snapshot.cloth.empty())return;
    std::vector<VansClothRenderBinding*> bindings;bindings.reserve(snapshot.cloth.size());
    for (const auto& frame:snapshot.cloth)
    {
        const auto found=m_ClothRuntimes.find(frame.entityGuid);
        if (found!=m_ClothRuntimes.end() && found->second->instance==frame.instance)
            bindings.push_back(found->second->renderBinding.get());
    }
    VansClothRenderBinding::RecordUploads(command,bindings);
}

void VansScene::ResolveClothRenderFrame(bool submitted)
{
    for (auto& entry:m_ClothRuntimes) entry.second->renderBinding->ResolveRecordedFrame(submitted);
}
}
