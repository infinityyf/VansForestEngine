#include "VansScene.h"
#include "../PhysicsCore/VansPhysicsNode.h"
#include "../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../SceneRuntime/Transform/VansTransformStore.h"
#include "../Util/VansProfiler.h"
#include <algorithm>

namespace
{
    std::uint64_t EntityKey(Vans::VansEntityHandle entity)
    {
        return (std::uint64_t(entity.generation) << 32u) | entity.index;
    }
}

void VansGraphics::VansScene::AttachRenderSourceObservers()
{
    if (m_RuntimeWorld.get() != m_ObservedRenderWorld)
    {
        if (m_ObservedRenderWorld) m_ObservedRenderWorld->SetSourceChangeObserver({});
        m_ObservedRenderWorld = m_RuntimeWorld.get();
        if (m_ObservedRenderWorld)
            m_ObservedRenderWorld->SetSourceChangeObserver([this](const Vans::VansRuntimeSourceChange& change) {
                std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
                m_RenderSourceChanges.push_back(change);
            });
    }
    if (!m_RenderTransformObserver)
        m_RenderTransformObserver = Vans::VansTransformStore::AddValueChangeObserver(
            [this](std::uint32_t id, std::uint32_t generation) {
                std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
                if(id<m_ObservedRenderTransformGenerations.size() && m_ObservedRenderTransformGenerations[id]==generation)
                    m_RenderTransformChanges.emplace_back(id, generation);
            });
}

void VansGraphics::VansScene::ResetRenderSourcePublication()
{
    if (m_RenderTransformObserver)
        Vans::VansTransformStore::RemoveValueChangeObserver(std::exchange(m_RenderTransformObserver, 0));
    if (m_ObservedRenderWorld) m_ObservedRenderWorld->SetSourceChangeObserver({});
    m_ObservedRenderWorld = nullptr;
    for (const auto& entry : m_MainRenderProxyBindings)
        const_cast<VansRenderNode*>(entry.first)->SetSourceChangeObserver({});
    for (auto* body : m_PhysicsNodes)
        if (body) body->SetBodyTypeChangeObserver({});
    {
        std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
        m_RenderSourceChanges.clear(); m_RenderTransformChanges.clear(); m_RenderNodeChanges.clear();
        m_ObservedRenderTransformGenerations.clear();
    }
    m_RenderSourcesByTransform.clear(); m_RenderSourcesByEntity.clear();
    m_DirtyRenderSources.clear(); m_RenderTransformSettle.clear(); m_RenderPreparationSources.clear();
    m_RenderDrivenEntities.clear(); ResetRenderMaterialReferences(); m_RenderDrawLocations.clear();
    m_PublishedAnimations.clear();
    m_PublishedMainCameraCull.Clear(); m_PublishedShadowCasters.clear();
    m_PublishedTransforms.clear(); m_PublishedShadowDraws.clear(); m_PublishedOpaqueDraws.clear();
    m_TextureUsageBounds = {}; m_TextureUsageCandidates.clear(); m_RenderPublicationHasTextureStreams = false;
    m_RenderDrivenMembershipDirty = true; m_RenderSourceLayoutDirty = true;
    m_RenderSourcePublicationReady = false;
    m_RenderSourcePreparationStats={};
}

void VansGraphics::VansScene::NotifyRenderNodeChanged(VansRenderNode& node, VansRenderNodeChange change)
{
    std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
    m_RenderNodeChanges.emplace_back(&node, change);
}

void VansGraphics::VansScene::MarkRenderSourceDirty(const VansRenderNode* node, bool sourceChanged, bool drawInputsChanged)
{
    const auto found = m_MainRenderProxyBindings.find(node);
    if (found == m_MainRenderProxyBindings.end()) return;
    found->second.drawInputsDirty = found->second.drawInputsDirty || drawInputsChanged;
    if(sourceChanged && !found->second.sourceValueDirty)
    {++found->second.updateRevision;found->second.sourceValueDirty=true;}
    if(found->second.preparationDirty)return;
    found->second.preparationDirty = true;
    m_DirtyRenderSources.push_back(node);
}

void VansGraphics::VansScene::BeginRenderMaterialReferenceRebuild()
{
    // 真正结构变化才重计引用；仍存活的 material 保留观察租约及已排队内容事件。
    for (auto& entry : m_RenderActiveMaterialReferences) entry.second.references = 0;
    m_PublishedActiveMaterials.clear();
    m_PublishedActiveMaterialIdentities.clear();
}

void VansGraphics::VansScene::EndRenderMaterialReferenceRebuild()
{
    for (auto entry = m_RenderActiveMaterialReferences.begin(); entry != m_RenderActiveMaterialReferences.end();)
        if (entry->second.references == 0)
        {
            m_MaterialManager.UnregisterMaterialContentObserver(entry->first);
            entry = m_RenderActiveMaterialReferences.erase(entry);
        }
        else ++entry;
}

void VansGraphics::VansScene::ResetRenderMaterialReferences()
{
    m_MaterialManager.ResetMaterialContentObservers();
    m_RenderActiveMaterialReferences.clear();
    m_PublishedActiveMaterials.clear();
    m_PublishedActiveMaterialIdentities.clear();
}

void VansGraphics::VansScene::AddRenderMaterialReference(VansMaterial* material)
{
    if (!material) return;
    const auto identity = material->GetRenderResourceId();
    if (const auto found = m_RenderActiveMaterialReferences.find(identity); found != m_RenderActiveMaterialReferences.end())
    {
        if (found->second.references == 0)
        {
            const auto index = m_PublishedActiveMaterials.size();
            m_PublishedActiveMaterials.push_back(material);
            try { m_PublishedActiveMaterialIdentities.push_back(identity); }
            catch (...) { m_PublishedActiveMaterials.pop_back(); throw; }
            found->second.publishedIndex = index;
        }
        found->second.material = material;
        ++found->second.references;
        return;
    }
    m_MaterialManager.RegisterMaterialContentObserver(*material);
    const auto size = m_PublishedActiveMaterials.size();
    try
    {
        m_PublishedActiveMaterials.push_back(material);
        m_PublishedActiveMaterialIdentities.push_back(identity);
        ActiveRenderMaterialReference reference;
        reference.references = 1; reference.publishedIndex = size; reference.material = material;
        m_RenderActiveMaterialReferences.emplace(identity, reference);
    }
    catch (...)
    {
        m_PublishedActiveMaterials.resize(size);
        m_PublishedActiveMaterialIdentities.resize(size);
        m_MaterialManager.UnregisterMaterialContentObserver(identity);
        throw;
    }
}

void VansGraphics::VansScene::RemoveRenderMaterialReference(std::uint64_t identity)
{
    if (!identity) return;
    const auto found = m_RenderActiveMaterialReferences.find(identity);
    if (found == m_RenderActiveMaterialReferences.end() || --found->second.references != 0) return;
    const auto index = found->second.publishedIndex;
    const auto movedIdentity = m_PublishedActiveMaterialIdentities.back();
    m_PublishedActiveMaterials[index] = m_PublishedActiveMaterials.back();
    m_PublishedActiveMaterialIdentities[index] = movedIdentity;
    m_PublishedActiveMaterials.pop_back(); m_PublishedActiveMaterialIdentities.pop_back();
    if (movedIdentity != identity) m_RenderActiveMaterialReferences.at(movedIdentity).publishedIndex = index;
    m_MaterialManager.UnregisterMaterialContentObserver(identity);
    m_RenderActiveMaterialReferences.erase(found);
}

void VansGraphics::VansScene::UpdateObservedRenderTransformGeneration(std::uint32_t id)
{
    if (id == UINT32_MAX) return;
    std::uint32_t generation = 0;
    const auto liveGeneration = Vans::VansTransformStore::IsAllocated(id)
        ? Vans::VansTransformStore::GetGeneration(id) : 0u;
    if (const auto sources = m_RenderSourcesByTransform.find(id); sources != m_RenderSourcesByTransform.end())
        for (const auto* node : sources->second)
        {
            const auto binding = m_MainRenderProxyBindings.find(node);
            if (binding == m_MainRenderProxyBindings.end()) continue;
            const auto registered = binding->second.transformGeneration;
            if (!generation) generation = registered;
            if (registered != 0 && registered == liveGeneration) { generation = registered; break; }
        }
    std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
    if (generation != 0 && id >= m_ObservedRenderTransformGenerations.size())
        m_ObservedRenderTransformGenerations.resize(std::size_t(id) + 1, 0);
    if (id < m_ObservedRenderTransformGenerations.size()) m_ObservedRenderTransformGenerations[id] = generation;
}

void VansGraphics::VansScene::ReleaseRenderSourceResources(const VansRenderNode* node)
{
    const auto found = m_MainRenderProxyBindings.find(node);
    if (found == m_MainRenderProxyBindings.end()) return;
    auto& binding = found->second;
    RemoveRenderMaterialReference(binding.cachedMaterialIdentity);
    binding.cachedMaterial = nullptr; binding.cachedMaterialIdentity = 0;
    const auto id = binding.observedTransformId;
    if (const auto sources = m_RenderSourcesByTransform.find(id); sources != m_RenderSourcesByTransform.end())
    {
        auto& values = sources->second;
        values.erase(std::remove(values.begin(), values.end(), node), values.end());
        if (values.empty()) m_RenderSourcesByTransform.erase(sources);
    }
    binding.observedTransformId = UINT32_MAX;
    binding.transformGeneration = 0;
    UpdateObservedRenderTransformGeneration(id);
}

void VansGraphics::VansScene::ProcessRenderResourceChange(const VansRenderNode* node)
{
    const auto found = m_MainRenderProxyBindings.find(node);
    if (found == m_MainRenderProxyBindings.end()) return;
    auto& binding = found->second;
    const auto materialIdentity = node->m_Material ? node->m_Material->GetRenderResourceId() : 0u;
    if (binding.cachedMaterialIdentity != materialIdentity)
    {
        // 新观察租约先完整建立；失败仍保留旧关联，旧 material 无需解引用。
        AddRenderMaterialReference(node->m_Material);
        RemoveRenderMaterialReference(binding.cachedMaterialIdentity);
        binding.cachedMaterial = node->m_Material; binding.cachedMaterialIdentity = materialIdentity;
    }
    const auto id = node->m_TransformID;
    // 只接受 Node 的显式绑定身份。材质变化不能把失效 slot 接到新 owner 的代际。
    const auto generation = node->GetTransformBindingGeneration();
    if (binding.observedTransformId != id || binding.transformGeneration != generation)
    {
        const auto previousId = binding.observedTransformId;
        if (const auto previous = m_RenderSourcesByTransform.find(previousId); previous != m_RenderSourcesByTransform.end())
        {
            auto& values = previous->second;
            values.erase(std::remove(values.begin(), values.end(), node), values.end());
            if (values.empty()) m_RenderSourcesByTransform.erase(previous);
        }
        binding.observedTransformId = id;
        binding.transformGeneration = generation;
        if (generation != 0) m_RenderSourcesByTransform[id].push_back(node);
        UpdateObservedRenderTransformGeneration(previousId);
        UpdateObservedRenderTransformGeneration(id);
        if (const auto locations = m_RenderDrawLocations.find(node); locations != m_RenderDrawLocations.end())
            for (auto& location : locations->second) location.transformId = id;
    }
    MarkRenderSourceDirty(node,true,true);
}

void VansGraphics::VansScene::CollectRenderSourceChanges()
{
    VANS_PROFILE_SCOPE("RenderSources::ConsumeOwnerChanges", Vans::ProfileCategory::RenderPrepare);
    AttachRenderSourceObservers();
    std::vector<Vans::VansRuntimeSourceChange> sourceChanges;
    std::vector<std::pair<std::uint32_t,std::uint32_t>> transformChanges;
    std::vector<std::pair<const VansRenderNode*,VansRenderNodeChange>> nodeChanges;
    {
        std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
        sourceChanges.swap(m_RenderSourceChanges);
        transformChanges.swap(m_RenderTransformChanges);
        nodeChanges.swap(m_RenderNodeChanges);
    }
    for (const auto* node : m_RenderTransformSettle) MarkRenderSourceDirty(node,false);
    m_RenderTransformSettle.clear();
    for (const auto& change : transformChanges)
        if (const auto found = m_RenderSourcesByTransform.find(change.first); found != m_RenderSourcesByTransform.end())
            for (const auto* node : found->second)
                if (const auto binding = m_MainRenderProxyBindings.find(node);
                    binding != m_MainRenderProxyBindings.end() && binding->second.transformGeneration == change.second)
                    MarkRenderSourceDirty(node);
    for (const auto& change : nodeChanges)
    {
        MarkRenderSourceDirty(change.first,true,change.second!=VansRenderNodeChange::MaterialParameters);
        if(change.second!=VansRenderNodeChange::Enabled)
            if(const auto found=m_MainRenderProxyBindings.find(change.first);found!=m_MainRenderProxyBindings.end())
                ++found->second.contentRevision;
        if (change.second == VansRenderNodeChange::Resources)
            ProcessRenderResourceChange(change.first);
    }
    using Kind = Vans::VansRuntimeSourceChangeKind;
    for (const auto& change : sourceChanges)
    {
        const auto type = change.component.typeId;
        const bool render = type == Vans::VansRuntimeComponentType_Render;
        const bool driving = type == Vans::VansRuntimeComponentType_Animation ||
            type == Vans::VansRuntimeComponentType_CharacterController ||
            type == Vans::VansRuntimeComponentType_Vehicle || type == Vans::VansRuntimeComponentType_Physics;
        if (change.kind == Kind::EntitiesCleared || change.kind == Kind::EntityCreated ||
            change.kind == Kind::EntityDestroyed ||
            (render && (change.kind == Kind::ComponentAdded || change.kind == Kind::ComponentRemoved ||
                        change.kind == Kind::ComponentsCleared || change.kind == Kind::ComponentValue)))
            m_MainRenderProxySourcesDirty = true;
        if (change.kind == Kind::EntityHierarchy || change.kind == Kind::EntitiesCleared ||
            (driving && change.kind != Kind::ComponentEnabled))
            m_RenderDrivenMembershipDirty = true;
        if (const auto found = m_RenderSourcesByEntity.find(EntityKey(change.entity)); found != m_RenderSourcesByEntity.end())
            for (const auto* node : found->second) MarkRenderSourceDirty(node);
    }
}

void VansGraphics::VansScene::RebuildRenderDrivenMembership()
{
    VANS_PROFILE_SCOPE("RenderSources::RebuildDrivingMembership", Vans::ProfileCategory::RenderPrepare);
    m_RenderDrivenEntities.clear();
    std::vector<Vans::VansEntityHandle> closure;
    const auto mark = [&](Vans::VansEntityHandle owner) {
        if (!owner.IsValid()) return;
        if (owner.index >= m_RenderDrivenEntities.size()) m_RenderDrivenEntities.resize(std::size_t(owner.index) + 1, 0);
        if (m_RenderDrivenEntities[owner.index] == owner.generation) return;
        m_RenderDrivenEntities[owner.index] = owner.generation;
        closure.push_back(owner);
    };
    if (m_RuntimeWorld)
    {
        const auto owners = [&](const auto* storage) {
            if (storage) for (const auto& header : storage->Headers()) mark(header.owner);
        };
        owners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation));
        owners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeCharacterControllerComponent>(Vans::VansRuntimeComponentType_CharacterController));
        owners(m_RuntimeWorld->FindStorage<Vans::VansRuntimeVehicleComponent>(Vans::VansRuntimeComponentType_Vehicle));
        if (const auto* physics = m_RuntimeWorld->FindStorage<Vans::VansRuntimePhysicsComponent>(Vans::VansRuntimeComponentType_Physics))
            for (std::size_t i = 0; i < physics->DenseData().size(); ++i)
            {
                auto* body = physics->DenseData()[i].physicsNode;
                if (!body) continue;
                const auto owner = physics->Headers()[i].owner;
                body->SetBodyTypeChangeObserver([this, owner] {
                    std::lock_guard<std::mutex> lock(m_RenderSourceChangeMutex);
                    m_RenderSourceChanges.push_back({Vans::VansRuntimeSourceChangeKind::ComponentValue, owner,
                        {Vans::VansRuntimeComponentType_Physics, Vans::VansInvalidRuntimeIndex, 0}});
                });
                if (body->GetProperties().bodyType != VansEngine::PhysicsBodyType::Static) mark(owner);
            }
        for (std::size_t i = 0; i < closure.size(); ++i)
            if (const auto* entity = m_RuntimeWorld->Entities().Get(closure[i]))
                for (const auto child : entity->children) mark(child);
    }
    for (const auto& source : m_MainRenderProxySources)
        if (source.firstForNode) MarkRenderSourceDirty(source.node);
    m_RenderDrivenMembershipDirty = false;
}
