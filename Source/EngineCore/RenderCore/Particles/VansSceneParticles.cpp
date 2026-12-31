#include "../../SceneRuntime/Transform/VansTransformStore.h"
#include "../VansScene.h"
#include "../VulkanCore/VansMesh.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../GameplayActionAdapters/VFX/VansVFXActionService.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../AssetCore/VansAssetObjectRepository.h"
#include "../../AssetCore/VansShaderAuthoringAsset.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <cmath>

namespace VansGraphics
{
bool VansScene::ResolveParticleSource(const ParticleSourceBinding& binding,glm::mat4& world) const
{
    if (!m_RuntimeWorld || !m_RuntimeWorld->IsAlive(binding.sourceEntity)
        || !m_RuntimeWorld->Entities().IsHierarchyActive(binding.sourceEntity)) return false;
    const auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeTransformComponent>(
        Vans::VansRuntimeComponentType_Transform);
    const auto* transform = storage ? storage->Get(storage->FindFirstOwnedBy(binding.sourceEntity)) : nullptr;
    if (!transform || !Vans::VansTransformStore::IsAllocated(transform->transformStoreId)) return false;
    world = Vans::VansTransformStore::Read(transform->transformStoreId).GetModelMatrix();
    if (binding.source.IsAnchor())
    {
        glm::mat4 model(1); std::uint64_t revision = 0;
        if (!m_SkeletonAnchorRegistry.ResolveModelSpaceTransform(binding.anchor,model,revision)) return false;
        world *= model;
    }
    return true;
}
void VansScene::RetireCompletedParticlePulses()
{
    m_ParticleSources.erase(std::remove_if(m_ParticleSources.begin(),m_ParticleSources.end(),[&](const auto& binding) {
        if (!binding.autoRelease || binding.pendingStart) return false;
        const auto* runtime = m_ParticleManager.Resolve(binding.instance);
        if (runtime && !runtime->IsFinished()) return false;
        if (runtime) m_ParticleManager.Destroy(binding.instance);
        return true;
    }),m_ParticleSources.end());
}
void VansScene::PrepareParticleSources()
{
    RetireCompletedParticlePulses();
    for (auto& binding : m_ParticleSources)
    {
        binding.pendingStart = false;
        if (binding.detached) continue;
        const auto* runtime = m_ParticleManager.Resolve(binding.instance);
        if (!runtime) continue;
        glm::mat4 world(1);
        if (!m_RuntimeWorld->IsAlive(binding.owner) || !m_RuntimeWorld->Entities().IsHierarchyActive(binding.owner)
            || !ResolveParticleSource(binding,world))
        {
            m_ParticleManager.Queue(binding.instance,VansParticleControl::DetachAndDrain);
            binding.detached = true;
        }
        else
        {
            binding.lastSourcePosition = glm::vec3(world[3]);
            m_ParticleManager.SetOwnerWorldTransform(binding.instance,world);
        }
    }
}
Vans::VansVFXSceneBackend VansScene::MakeVFXSceneBackend()
{
    Vans::VansVFXSceneBackend backend;
    const auto play = [this](const Vans::VansVFXSpawnRequest& request,bool pulse,std::string& error) -> Vans::VansGenerationHandle {
        VANS_ASSERT_MAIN_THREAD();
        if (!m_RuntimeWorld || !m_RuntimeWorld->IsAlive(request.owner)
            || !m_RuntimeWorld->Entities().IsHierarchyActive(request.owner)) { error = "VFX owner is unavailable"; return {}; }
        RetireCompletedParticlePulses();
        ParticleSourceBinding binding;
        binding.owner = request.owner; binding.effect = request.effect; binding.source = request.source;
        binding.emissionGroup=request.emissionGroup;
        binding.autoRelease = pulse;
        binding.sourceEntity = m_RuntimeWorld->Entities().FindByGuid(request.source.entityGuid.ToString());
        if (binding.source.IsAnchor())
        {
            const auto component = m_RuntimeWorld->FindComponentByGuid(binding.source.animationComponentGuid.ToString(),Vans::VansRuntimeComponentType_Animation);
            const auto* storage = m_RuntimeWorld->FindStorage<Vans::VansRuntimeAnimationComponent>(Vans::VansRuntimeComponentType_Animation);
            const auto* animation = storage ? storage->Get(component) : nullptr;
            const auto* header = storage ? storage->GetHeader(component) : nullptr;
            if (!animation || !header || header->owner != binding.sourceEntity) { error = "VFX source animation does not belong to its entity"; return {}; }
            binding.anchor = m_SkeletonAnchorRegistry.MakeAnchorHandle({animation->skeletonInstanceId,animation->skeletonInstanceGeneration},
                binding.source.kind == Vans::VansSceneParentKind::Bone ? Vans::VansTransformAnchorKind::Bone : Vans::VansTransformAnchorKind::Socket,
                binding.source.anchorGuid.ToString());
        }
        glm::mat4 world(1);
        if (request.worldPosition)
        {
            world[3]=glm::vec4(*request.worldPosition,1);
            binding.detached=true;
        }
        else if (!ResolveParticleSource(binding,world)) { error = "VFX source cannot resolve its current pose"; return {}; }
        if (request.worldDirection)
        {
            const glm::dvec3 direction(*request.worldDirection);
            const double length=glm::length(direction);
            if (!request.worldPosition || !std::isfinite(length) || length==0)
            { error="VFX world direction requires a finite nonzero direction and detached world position"; return {}; }
            const auto forward=direction/length;
            const double horizontal=glm::length(glm::dvec2(forward.x,forward.z));
            const glm::dvec3 side=horizontal>0 ? glm::dvec3(-forward.z,0,forward.x)/horizontal : glm::dvec3(0,0,1);
            world[0]=glm::vec4(glm::vec3(forward),0);
            world[1]=glm::vec4(glm::vec3(glm::cross(side,forward)),0);
            world[2]=glm::vec4(glm::vec3(side),0);
        }
        const auto sameSource = [&](const auto& active) {
            return active.owner == binding.owner && active.effect == binding.effect && active.detached == binding.detached && active.sourceEntity == binding.sourceEntity
                && active.emissionGroup==binding.emissionGroup
                && active.source.kind == binding.source.kind && active.source.anchorGuid == binding.source.anchorGuid
                && active.source.animationComponentGuid == binding.source.animationComponentGuid
                && active.anchor.instanceId == binding.anchor.instanceId && active.anchor.instanceGeneration == binding.anchor.instanceGeneration;
        };
        if (pulse)
        {
            for (auto& active : m_ParticleSources)
            {
                if (!active.autoRelease || active.detached || !sameSource(active)) continue;
                const auto* runtime = m_ParticleManager.Resolve(active.instance);
                if (!runtime || (!active.pendingStart && runtime->IsFinished())) continue;
                if (!m_ParticleManager.Queue(active.instance,VansParticleControl::RefreshEmission))
                { error = "VFX pulse could not refresh its active instance"; return {}; }
                VANS_LOG("[VFX] Refresh effect=" << request.effect.ToString() << " instance=" << active.instance.index
                    << ":" << active.instance.generation << " playTime=" << runtime->GetPlayTime()
                    << " alive=" << runtime->AliveInstanceCount());
                return active.instance;
            }
        }
        const auto concurrent = std::count_if(m_ParticleSources.begin(),m_ParticleSources.end(),sameSource);
        if (concurrent >= request.maxConcurrentPerSource) { error = "VFX source concurrency limit reached"; return {}; }
        const auto asset = Vans::VansProjectManager::Get().GetAssetObjectRepository().ResolveLatest<VansParticleAsset>(request.effect);
        if (!asset) { error = "VFX particle asset is not loaded in memory"; return {}; }
        if (pulse && asset->m_Loop) { error = "VFX.Pulse requires a finite non-looping effect"; return {}; }
        if (request.emissionPoints && asset->m_Loop) { error="VFX.SurfaceField requires a finite non-looping effect"; return {}; }
        binding.instance = m_ParticleManager.Create(asset);
        if (!binding.instance.IsValid()) { error = "Particle scene capacity exhausted"; return {}; }
        binding.lastSourcePosition = glm::vec3(world[3]);
        if (!m_ParticleManager.SetOwnerWorldTransform(binding.instance,world))
        {
            m_ParticleManager.Destroy(binding.instance);
            error = "Particle source transform could not be initialized";
            return {};
        }
        if (request.emissionPoints && !m_ParticleManager.SetEmissionPoints(binding.instance,*request.emissionPoints))
        {
            m_ParticleManager.Destroy(binding.instance);
            error="Particle emission points could not be initialized"; return {};
        }
        m_ParticleManager.Queue(binding.instance,VansParticleControl::Play);
        if (request.worldPosition) m_ParticleManager.Queue(binding.instance,VansParticleControl::EmitInitialFrame);
        m_ParticleManager.Queue(binding.instance,VansParticleControl::DeferFirstUpdate);
        m_ParticleSources.push_back(binding);
        VANS_LOG("[VFX] Spawn effect=" << request.effect.ToString() << " source=" << binding.source.entityGuid.ToString()
            << " instance=" << binding.instance.index << ":" << binding.instance.generation);
        return binding.instance;
    };
    backend.spawn = [play](const auto& request,std::string& error) { return play(request,false,error); };
    backend.pulse = [play](const auto& request,std::string& error) { return play(request,true,error).IsValid(); };
    backend.stop = [this](auto instance,Vans::VansVFXStopMode mode) {
        if (mode == Vans::VansVFXStopMode::DetachAndDrain)
            for (auto& binding : m_ParticleSources) if (binding.instance == instance) binding.detached = true;
        return m_ParticleManager.Queue(instance,mode == Vans::VansVFXStopMode::Immediate ? VansParticleControl::Stop
            : mode == Vans::VansVFXStopMode::DetachAndDrain ? VansParticleControl::DetachAndDrain : VansParticleControl::StopEmitting);
    };
    backend.finished = [this](auto instance) { const auto* runtime = m_ParticleManager.Resolve(instance); return !runtime || runtime->IsFinished(); };
    backend.destroy = [this](auto instance) {
        m_ParticleSources.erase(std::remove_if(m_ParticleSources.begin(),m_ParticleSources.end(),[&](const auto& binding) { return binding.instance == instance; }),m_ParticleSources.end());
        return !m_ParticleManager.Resolve(instance) || m_ParticleManager.Destroy(instance);
    };
    backend.setEmissionPoints = [this](auto instance,const auto& points) { return m_ParticleManager.SetEmissionPoints(instance,points); };
    backend.sampleExtinction = [this](auto instance,const auto& positions,auto& values) {
        const auto* runtime=m_ParticleManager.Resolve(instance);
        if (!runtime || !runtime->HasVolumetricInjectionEnabled() || positions.size()>256
            || runtime->GetFrameData().medium.size()>VansParticleMaxEmissionPoints) return false;
        values.clear(); values.reserve(positions.size());
        for (const auto& position : positions) values.push_back(runtime->SampleVolumetricExtinction(position));
        return true;
    };
    return backend;
}
VansSceneParticleDiagnostics VansScene::CaptureParticleDiagnostics(bool includePoints) const
{
    VANS_ASSERT_MAIN_THREAD();
    VansSceneParticleDiagnostics result;
    result.activeInstances = m_ParticleManager.ActiveCount(); result.pointCapacity = m_ParticleManager.PointCapacity();
    result.rejectedInstances = m_ParticleManager.RejectedInstances();
    result.resimulationSteps = m_ParticleManager.ResimulationSteps();
    result.pendingResimulations = m_ParticleManager.PendingResimulations();
    result.simulationMilliseconds = m_ParticleManager.SimulationMilliseconds();
    result.resimulationMilliseconds = m_ParticleManager.ResimulationMilliseconds();
    result.mainThreadOverlapMilliseconds = m_ParticleManager.MainThreadOverlapMilliseconds();
    result.waitMilliseconds = m_ParticleManager.WaitMilliseconds();
    result.rendering = m_ParticleRenderSystem.Diagnostics();
    for (const auto& binding : m_ParticleSources)
    {
        const auto* runtime = m_ParticleManager.Resolve(binding.instance); if (!runtime) continue;
        VansParticleEffectDiagnostics effect;
        effect.instance = binding.instance; effect.effectGuid = binding.effect.ToString(); effect.sourceGuid = binding.source.entityGuid.ToString();
        effect.sourcePosition = binding.lastSourcePosition; effect.detached = binding.detached;
        effect.sourceForward = glm::vec3(runtime->OwnerWorldTransform()[0]);
        effect.emissionGroup = binding.emissionGroup;
        effect.playTime = runtime->GetPlayTime(); effect.alivePoints = runtime->AliveInstanceCount(); effect.substepOverruns = runtime->SubstepOverruns();
        static const char* states[] = {"Stopped", "Delayed", "Emitting", "Draining", "Finished"};
        effect.state = runtime->IsPaused() ? "Paused" : states[static_cast<unsigned>(runtime->GetState())];
        for (size_t i=0; i<runtime->GetAsset()->m_Emitters.size(); ++i)
            if (const auto* emitter = runtime->GetEmitter(i)) { effect.droppedSpawns += emitter->DroppedSpawns(); effect.breaks += emitter->BreakCount(); }
        if (includePoints) effect.ribbons = runtime->GetFrameData().ribbons;
        result.effects.push_back(std::move(effect));
    }
    return result;
}
std::shared_ptr<const VansParticleRenderAsset> VansScene::PrepareParticleRenderAsset(
    std::shared_ptr<const VansParticleAsset> asset)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!asset) return {};
    const auto found = m_ParticleRenderAssets.find(asset.get());
    if (found != m_ParticleRenderAssets.end()) if (auto cached = found->second.lock()) return cached;
    auto binding = std::make_shared<VansParticleRenderAsset>(); binding->definition = asset;
    binding->firstOutput.reserve(asset->m_Emitters.size());
    for (const auto& emitter : asset->m_Emitters)
    {
        binding->firstOutput.push_back(static_cast<std::uint32_t>(binding->textures.size()));
        if (!emitter) continue;
        for (const auto& output : emitter->m_Outputs)
        {
            auto& textures = binding->textures.emplace_back();
            if (output.m_Enabled && output.m_Type==VansParticleRendererType::Mesh)
            {
                // Borrow only the immutable GPU range owned by the scene's registered static model.
                const auto* mesh=dynamic_cast<const VansMesh*>(FindMeshAsset(output.m_MeshGuid));
                if (mesh)
                {
                    const auto& layout=mesh->m_VertexInputAttributeDescriptions;
                    const auto range=mesh->GetDrawGeometry();
                    const auto stride=mesh->GetMeshVertexStride();
                    const auto& bounds=mesh->GetLocalOBB();
                    const auto radius=glm::length(bounds.center)+glm::length(bounds.halfExtent);
                    if (range.vertexBuffer && range.indexBuffer && range.indexCount && range.indexCount%3==0 &&
                        (stride==16 || stride==24) && layout.size()>=2 &&
                        layout[0].binding==0 && layout[0].offset==0 && layout[0].format==VK_FORMAT_R16G16B16_SFLOAT &&
                        layout[1].binding==0 && layout[1].offset==6 && layout[1].format==VK_FORMAT_R16G16_SFLOAT &&
                        bounds.IsValid() && std::isfinite(radius) && radius>0)
                        textures.mesh=std::make_shared<VansParticleMeshBinding>(VansParticleMeshBinding{
                            range,stride,mesh->GetMeshVertexCount(),radius*1.001f+1.e-6f});
                }
                if (!textures.mesh) VANS_LOG_ERROR("[Particle] " << emitter->m_Name << " output " << output.m_NodeId
                    << " requires a resident single static mesh with position and UV: " << output.m_MeshGuid);
            }
            if (output.m_Enabled && output.m_LightingMode==VansParticleLightingMode::ProjectGLSL && output.m_ProjectShader)
            {
                Vans::VansAssetGuid guid;
                const auto& program=*output.m_ProjectShader;
                Vans::VansAssetGuid::TryParse(program.forwardGuid,guid);
                const auto declaration=Vans::VansProjectManager::Get().GetAssetObjectRepository()
                    .ResolveLatest<Vans::VansShaderAuthoringAsset>(guid);
                auto slots=std::make_shared<VansParticleShaderSlots>();
                std::string error;
                if (declaration && program.Pack(declaration->parameters,*slots,error))
                    textures.projectParameters=std::move(slots);
                else VANS_LOG_ERROR("[Particle] " << emitter->m_Name << " output " << output.m_NodeId
                    << " shader " << program.forwardGuid << " " << (declaration ? error : "missing declaration"));
            }
            output.VisitTextures([&](VansParticleTextureSlot slot, const std::string& guid) {
                textures.slots[static_cast<std::size_t>(slot)] =
                    static_cast<VansTexture*>(FindTextureAssetByGuid(guid));
            });
        }
    }
    for (auto iterator=m_ParticleRenderAssets.begin(); iterator!=m_ParticleRenderAssets.end();)
        if (iterator->second.expired()) iterator = m_ParticleRenderAssets.erase(iterator); else ++iterator;
    m_ParticleRenderAssets[asset.get()] = binding;
    return binding;
}
}

void VansGraphics::VansScene::ResolveParticleRenderFrame(bool accepted)
{ m_ParticleRenderSystem.ResolveRecordedFrame(accepted); }
