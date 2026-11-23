#include "VansSceneRenderResourceProjector.h"
#include "VansSceneProjectResourceBuilder.h"
#include "VansSceneShaderPrograms.h"
#include "../VansScene.h"
#include "../VansShaderManager.h"
#include "../VansRenderThreadTransaction.h"
#include "../TextureStreaming/VansTextureStreaming.h"
#include "../VulkanCore/VansVKDevice.h"
#include "../VulkanCore/VansTexture.h"
#include "../VulkanCore/VansMesh.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <memory>
#include <optional>
#include <functional>
#include <unordered_set>

namespace VansGraphics
{
struct VansSceneRenderResourceProjector::Request
{
    explicit Request(Vans::VansSceneResourceLoadContext context):loadContext(std::move(context)) {}
    VansScene* scene=nullptr;
    std::optional<VansProjectRenderPassState> passes;
    VansProjectRenderPassFrameInput frame;
    Vans::VansSceneResourceBuildPlan resources;
    Vans::VansSceneResourceLoadContext loadContext;
    VansPendingTextureResidency residency;
    std::unordered_set<std::string> textureGuids;
    std::unique_ptr<IVansRenderThreadTransaction> bindingCommit;
    ConsumerCommit consumers;
    std::vector<std::unique_ptr<VansAsset>> stagedTextures;
    std::vector<std::unique_ptr<VansAsset>> stagedMeshes;
    std::vector<VansShaderEntry> preparedShaders;
    std::vector<std::string> stagedShaders;
    bool structureStaged = false;
    bool restoreStreamsOnCancel = false;
    bool deferred=false;
    std::uint32_t width=0,height=0;
    std::uint64_t epoch=0;
    std::string error;
};
class VansSceneRenderResourceProjector::Transaction final:public IVansRenderThreadTransaction
{
public:
    enum class Phase { Begin, Commit, FinishStructure, Cancel };
    Transaction(std::shared_ptr<Request> candidate, Phase phase):m_Candidate(std::move(candidate)),m_Phase(phase) {}
    bool RequiresIdle() const override { return m_Phase == Phase::Commit; }
    bool CanExecuteAfterFatal() const override { return m_Phase == Phase::Cancel; }
    bool Execute(VansGraphicsDevice& backend) override
    {
        VANS_ASSERT_RENDER_THREAD();
        auto* device=dynamic_cast<VansVKDevice*>(&backend);
        auto& candidate=*m_Candidate;
        if(!device){candidate.error="Scene render resources require a Vulkan device";return false;}
        if (m_Phase == Phase::Cancel)
        {
            candidate.residency.Cancel(*device);
            DiscardShaders(*candidate.scene, candidate.stagedShaders);
            for (auto& mesh : candidate.stagedMeshes)
                candidate.scene->m_AssetRegistry.RemoveMesh(mesh.get());
            candidate.stagedMeshes.clear();
            if (candidate.structureStaged)
            {
                for (auto& texture : candidate.stagedTextures)
                    candidate.scene->m_AssetRegistry.RemoveTexture(texture.get());
                candidate.stagedTextures.clear();
                candidate.structureStaged = false;
            }
            if (candidate.restoreStreamsOnCancel)
            {
                RestoreStreams(candidate, *device);
                candidate.restoreStreamsOnCancel = false;
            }
            return true;
        }
        if (m_Phase == Phase::Begin)
        {
            return PrepareShaders(candidate) && candidate.residency.Begin(*candidate.scene,
                candidate.resources.textures, candidate.loadContext, *device, candidate.error, candidate.textureGuids);
        }
        if (m_Phase == Phase::FinishStructure)
        {
            Finish(candidate, *device);
            return true;
        }
        const auto status = candidate.residency.Revalidate(*candidate.scene, *device, candidate.error);
        candidate.deferred = status == VansTextureResidencyStatus::Preparing;
        if (candidate.deferred)
            return true;
        if (status != VansTextureResidencyStatus::Ready)
            return false;
        if (!InstallShaders(candidate, *device))
            return false;
        if (!PrepareConsumerMeshes(candidate, *device))
            return false;
        ColdTextures cold{*candidate.scene};
        if (!RegisterColdTextures(candidate, *device, cold.assets) ||
            (candidate.passes && !PreparePasses(candidate, *device)))
            return false;
        if (candidate.bindingCommit && !candidate.bindingCommit->Execute(backend))
        {
            candidate.error = "Renderer material binding changed or is no longer available";
            return false;
        }
        candidate.restoreStreamsOnCancel = !candidate.consumers.restoreStreams.empty();
        candidate.residency.CommitAtIdle(*candidate.scene, *device);
        if (candidate.consumers.publishFixedConsumers && !candidate.consumers.publishFixedConsumers->Execute(backend))
        {
            candidate.error = "Fixed texture consumers could not be published";
            return false;
        }
        if (candidate.consumers.applyStructure)
        {
            // 新节点需要用已完成的固定图像建描述符，Main 在下一次帧提取前提交节点。
            candidate.stagedTextures = std::move(cold.assets);
            candidate.structureStaged = true;
        }
        else
        {
            ReleaseStagedAssets(cold.assets);
            ReleaseStagedAssets(candidate.stagedMeshes);
            candidate.stagedShaders.clear();
            candidate.restoreStreamsOnCancel = false;
            Finish(candidate, *device);
        }
        return true;
    }

    static void ReleaseStagedAssets(std::vector<std::unique_ptr<VansAsset>>& textures)
    {
        for (auto& texture : textures)
            texture.release();
        textures.clear();
    }

private:
    static bool PrepareConsumerMeshes(Request& candidate, VansVKDevice& device)
    {
        auto remaining = candidate.consumers.requiredMeshGuids;
        auto native = device.GetLogicDevice();
        for (const auto& request : candidate.resources.meshes)
        {
            if (!remaining.erase(request.assetGuid))
                continue;
            const auto* existing = dynamic_cast<const VansMesh*>(candidate.scene->GetMeshAsset(request.name));
            if (existing && existing->HasGpuGeometry())
                continue;
            if (!candidate.loadContext.ResolveMesh(request).artifactAvailable ||
                !VansSceneProjectResourceBuilder::LoadMeshes(*candidate.scene, {request}, candidate.loadContext, native, &device))
            {
                candidate.error = "Scene consumer mesh preparation failed: " + request.assetGuid;
                return false;
            }
            candidate.stagedMeshes.emplace_back(candidate.scene->GetMeshAsset(request.name));
        }
        if (!remaining.empty())
        {
            candidate.error = "A consumer mesh is missing from the scene resource plan";
            return false;
        }
        return true;
    }

    static void DiscardShaders(VansScene& scene, std::vector<std::string>& shaders)
    {
        if (shaders.empty())
            return;
        for (const auto& name : shaders)
            VansShaderManager::Get().RemoveUnpublishedShaderAtIdle(name);
        shaders.clear();
        scene.SyncShaderAssetsFromShaderManager();
    }

    static bool PrepareShaders(Request& candidate)
    {
        auto& registry = VansShaderManager::Get();
        std::vector<VansShaderEntry> programs;
        if (!PrepareSceneShaderPrograms(candidate.resources.shaders, candidate.loadContext, programs, candidate.error) ||
            !ValidateRegisteredSceneShaderPrograms(programs, registry, candidate.error))
            return false;

        auto required = candidate.consumers.requiredShaderGuids;
        if (candidate.passes)
            for (const auto& pass : candidate.resources.projectRenderPasses)
                for (const auto& shader : pass.definition.shaders)
                    required.insert(shader.ToString());

        for (auto& entry : programs)
        {
            if (!required.erase(entry.assetGuid))
                continue;
            if (entry.kind != VansManagedShaderKind::Graphics)
            {
                candidate.error = "Material and project passes require a graphics Shader: " + entry.assetGuid;
                return false;
            }
            candidate.preparedShaders.push_back(std::move(entry));
        }
        if (!required.empty())
        {
            candidate.error = "A required graphics Shader is missing from the scene resource plan: " + *required.begin();
            return false;
        }
        return true;
    }

    static bool InstallShaders(Request& candidate, VansVKDevice& device)
    {
        if (candidate.preparedShaders.empty())
            return true;
        auto& registry = VansShaderManager::Get();
        const auto revision = registry.GetSourceRegistryRevision();
        auto native = device.GetLogicDevice();
        if (!ValidateRegisteredSceneShaderPrograms(candidate.preparedShaders, registry, candidate.error) ||
            !registry.InstallProjectShaderPrograms(candidate.preparedShaders, native, true,
                candidate.error, &candidate.stagedShaders))
            return false;
        if (registry.GetSourceRegistryRevision() != revision)
            candidate.scene->SyncShaderAssetsFromShaderManager();
        return true;
    }

    static void RestoreStreams(Request& candidate, VansVKDevice& device)
    {
        VansSceneProjectResourceBuilder::AdmitResidentTextureStreamsAtIdle(*candidate.scene,
            candidate.consumers.restoreStreams, candidate.loadContext, device);
    }

    static void Finish(Request& candidate, VansVKDevice& device)
    {
        VansSceneProjectResourceBuilder::AdmitResidentTextureStreamsAtIdle(*candidate.scene,
            candidate.resources.textures, candidate.loadContext, device);
        RetireUnplannedTextures(candidate, device);
    }

    struct ColdTextures
    {
        VansScene& scene;
        std::vector<std::unique_ptr<VansAsset>> assets;

        ~ColdTextures()
        {
            for (const auto& texture : assets)
                if (texture)
                    scene.m_AssetRegistry.RemoveTexture(texture.get());
        }
    };

    static void RetireUnplannedTextures(Request& candidate, VansVKDevice& device)
    {
        auto& scene = *candidate.scene;
        std::unordered_set<std::string> planned;
        planned.reserve(candidate.resources.textures.size());
        for (const auto& texture : candidate.resources.textures)
            planned.insert(texture.assetGuid);
        for (const auto& [asset, guid] : scene.m_AssetRegistry.CollectUnplannedTextures(planned))
        {
            auto& texture = static_cast<VansTexture&>(*asset);
            if (scene.GetMaterialManager()->UsesBindlessTexture(texture))
                continue;
            const auto bytes = texture.GetImage().GetAllocationSize();
            device.UnregisterTextureStream(texture);
            scene.m_AssetRegistry.RemoveTexture(asset);
            delete asset;
            VANS_LOG("[TextureStreaming] Retired unreferenced scene texture=" << guid.ToString()
                << " allocationBytes=" << bytes);
        }
    }

    static bool RegisterColdTextures(Request& candidate, VansVKDevice& device,
        std::vector<std::unique_ptr<VansAsset>>& newTextures)
    {
        if (candidate.textureGuids.empty())
            return true;
        auto& scene = *candidate.scene;
        std::size_t found = 0;
        for (const auto& request : candidate.resources.textures)
        {
            if (!candidate.textureGuids.count(request.assetGuid))
                continue;
            ++found;
            auto* byGuid = scene.FindPlannedTextureAssetByGuid(request.assetGuid);
            auto* byName = scene.GetPlannedTextureAsset(request.name);
            if (byGuid || byName)
            {
                if (byGuid != byName)
                {
                    candidate.error = "Texture GUID and runtime name identify different assets: " + request.assetGuid;
                    return false;
                }
                continue;
            }
            if (auto prepared = candidate.residency.TakeColdTextureAtIdle(request.assetGuid, device))
            {
                auto& registered = newTextures.emplace_back(std::move(prepared));
                scene.AddTextureAsset(registered.get(), request.assetGuid);
                scene.m_AssetRegistry.OwnTextureForPlan(*registered);
                continue;
            }
            if (!VansSceneProjectResourceBuilder::LoadTextures(scene, {request}, candidate.loadContext, &device, false))
            {
                candidate.error = "Candidate Texture loading failed: " + request.assetGuid;
                return false;
            }
            auto* loaded = scene.GetPlannedTextureAsset(request.name);
            if (!loaded)
            {
                candidate.error = "Candidate Texture was not registered: " + request.assetGuid;
                return false;
            }
            newTextures.emplace_back(loaded);
            scene.m_AssetRegistry.OwnTextureForPlan(*loaded);
        }
        if (found != candidate.textureGuids.size())
        {
            candidate.error = "A candidate Texture is missing from the scene resource plan";
            return false;
        }
        return true;
    }

    static bool PreparePasses(Request& candidate, VansVKDevice& backend)
    {
        auto* device = &backend;
        std::vector<std::unique_ptr<VansAsset>> newMeshes;
        bool committed=false;
        struct Rollback
        {
            std::function<void()> action;bool& committed;
            ~Rollback(){if(!committed)action();}
        } rollback{[&] {
            device->WaitForDevice();
            for(auto& mesh:newMeshes)candidate.scene->m_AssetRegistry.RemoveMesh(mesh.get());
        },committed};
        std::unordered_set<std::string> meshGuids;
        for(const auto& pass:candidate.frame.configuration->passes)
            if(pass.definition.instanceMesh.IsValid())meshGuids.insert(pass.definition.instanceMesh.ToString());
        auto native=device->GetLogicDevice();
        for(const auto& mesh:candidate.resources.meshes)
        {
            if(!meshGuids.count(mesh.assetGuid))continue;
            const auto* existing = dynamic_cast<const VansMesh*>(candidate.scene->GetMeshAsset(mesh.name));
            if (!existing || !existing->HasGpuGeometry())
            {
                const auto resolved=candidate.loadContext.ResolveMesh(mesh);
                if(!resolved.artifactAvailable){candidate.error="Project mesh requires its prepared runtime artifact: "+mesh.assetGuid;return false;}
                if(!VansSceneProjectResourceBuilder::LoadMeshes(*candidate.scene,{mesh},candidate.loadContext,native,device))
                {candidate.error="Project Pass candidate mesh loading failed: "+mesh.assetGuid;return false;}
                newMeshes.emplace_back(candidate.scene->GetMeshAsset(mesh.name));
            }
        }
        if(!device->ProjectRenderPassRuntime().Prepare(*device,*candidate.scene,candidate.frame,device->GetEffectiveFramesInFlight(),
            {candidate.width,candidate.height},candidate.epoch,candidate.error))return false;
        for(auto& mesh:newMeshes)mesh.release();
        committed=true;
        return true;
    }

    std::shared_ptr<Request> m_Candidate;
    Phase m_Phase;
};

std::unordered_set<std::string> VansSceneRenderResourceProjector::InspectConsumerMeshes(VansScene& scene,
    const std::vector<Vans::VansSceneMeshResourceRequest>& requests)
{
    std::unordered_set<std::string> missing;
    for (const auto& request : requests)
    {
        const auto* mesh = dynamic_cast<const VansMesh*>(scene.GetMeshAsset(request.name));
        if (!mesh || !mesh->HasGpuGeometry())
            missing.insert(request.assetGuid);
    }
    return missing;
}

VansSceneRenderResourceProjector::ConsumerTextureChanges VansSceneRenderResourceProjector::InspectConsumerTextures(
    VansScene& scene, const std::vector<Vans::VansSceneTextureResourceRequest>& requests)
{
    VANS_ASSERT_MAIN_THREAD();
    ConsumerTextureChanges result;
    for (const auto& texture : requests)
    {
        const auto* existing = static_cast<VansTexture*>(scene.FindPlannedTextureAssetByGuid(texture.assetGuid));
        if (!existing)
            result.cold.insert(texture.assetGuid);
        else if (texture.streamFallback == Vans::VansTextureStreamFallback::None &&
            VansVKDevice::GetTextureStreamHandle(*existing))
            result.promotions.insert(texture.assetGuid);
    }
    return result;
}

std::shared_ptr<VansSceneRenderResourceProjector::Request> VansSceneRenderResourceProjector::Begin(
    VansScene& scene, IVansRenderThreadTransactionExecutor& executor,
    const Vans::VansSceneResourceBuildPlan& resources,Vans::VansSceneResourceLoadContext loadContext,
    VansSceneRenderResourceUpdate update, std::string& error,
    std::unique_ptr<IVansRenderThreadTransaction> bindingCommit,
    std::unordered_set<std::string> bindingTextureGuids, ConsumerCommit consumers)
{
    VANS_ASSERT_MAIN_THREAD();
    auto candidate = std::make_shared<Request>(std::move(loadContext));
    candidate->scene = &scene;
    candidate->bindingCommit = std::move(bindingCommit);
    candidate->consumers = std::move(consumers);
    candidate->textureGuids = std::move(bindingTextureGuids);
    if (update == VansSceneRenderResourceUpdate::ProjectPasses)
    {
        if (candidate->bindingCommit || !candidate->textureGuids.empty() ||
            candidate->consumers.applyStructure || candidate->consumers.publishFixedConsumers)
        {
            error = "Project Pass configuration and scene consumer edits have separate commit contracts";
            return {};
        }
        for (const auto& pass : resources.projectRenderPasses)
            for (const auto& texture : pass.definition.textures)
                candidate->textureGuids.insert(texture.asset.ToString());
        candidate->passes = scene.ProjectRenderPasses();
        if (!candidate->passes->Configure(resources, error))
            return {};
    }
    candidate->resources=resources;
    candidate->epoch=scene.GetRenderSceneEpoch();
    if(!executor.ExecuteRenderThreadTransaction(std::make_unique<Transaction>(candidate, Transaction::Phase::Begin)))
    {
        error=candidate->error.empty()?"Scene render resource preparation could not start":candidate->error;
        Cancel(candidate, executor);
        return {};
    }
    return candidate;
}

VansSceneRenderResourceApplyStatus VansSceneRenderResourceProjector::Advance(const std::shared_ptr<Request>& candidate,
    VansScene& scene, IVansRenderThreadTransactionExecutor& executor, std::uint32_t width, std::uint32_t height, std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();
    using Status = VansSceneRenderResourceApplyStatus;
    if (candidate->scene != &scene || candidate->epoch != scene.GetRenderSceneEpoch())
    {
        error = "The scene changed during render resource preparation";
        return Status::Failed;
    }
    const auto residency = candidate->residency.Status(error);
    if (residency == VansTextureResidencyStatus::Preparing)
        return Status::Preparing;
    if (residency != VansTextureResidencyStatus::Ready)
        return Status::Failed;
    if (candidate->passes)
    {
        candidate->frame = candidate->passes->CaptureFrame();
        scene.CollectProjectRenderPassDraws(candidate->frame);
        candidate->width = width;
        candidate->height = height;
    }
    if(!executor.ExecuteRenderThreadTransaction(std::make_unique<Transaction>(candidate, Transaction::Phase::Commit)))
    {
        error=candidate->error.empty()?"Render resource preparation failed or the safe point is unavailable":candidate->error;
        return Status::Failed;
    }
    if (candidate->deferred)
        return Status::Preparing;
    if (candidate->consumers.applyStructure)
    {
        try
        {
            if (!candidate->consumers.applyStructure(error))
                return Status::Failed;
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            return Status::Failed;
        }
        // 运行时已经发布消费者。即使后端停止，也保留它们持有的纹理。
        Transaction::ReleaseStagedAssets(candidate->stagedTextures);
        Transaction::ReleaseStagedAssets(candidate->stagedMeshes);
        candidate->stagedShaders.clear();
        candidate->structureStaged = false;
        candidate->restoreStreamsOnCancel = false;
        if (!executor.ExecuteRenderThreadTransaction(std::make_unique<Transaction>(candidate, Transaction::Phase::FinishStructure)))
            VANS_LOG_WARN("[RenderResources] Could not reconcile streaming after runtime structure publication");
    }
    if (candidate->passes)
        scene.ProjectRenderPasses() = std::move(*candidate->passes);
    error.clear();return Status::Applied;
}

void VansSceneRenderResourceProjector::Cancel(const std::shared_ptr<Request>& request, IVansRenderThreadTransactionExecutor& executor)
{
    executor.ExecuteRenderThreadTransaction(std::make_unique<Transaction>(request, Transaction::Phase::Cancel));
}
}
