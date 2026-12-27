#include "EngineAPIImpl.h"
#include "VansMaterialLiveEditService.h"
#include "../../AssetCore/VansAssetReference.h"
#include "../../AssetCore/VansMaterialAuthoringAsset.h"
#include "../../AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../RenderCore/SceneBuild/VansSceneMaterialBuilder.h"
#include "../../RenderCore/SceneBuild/VansSceneRenderNodeBuilder.h"
#include "../../RenderCore/SceneBuild/VansSceneProjectResourceBuilder.h"
#include "../../ProjectSystem/VansProjectManager.h"
#include "../../AuthoringCore/IVansSceneAuthoringHost.h"
#include "../../SceneCore/VansSceneDocument.h"
#include "../../SceneCore/VansSceneAssetDependencyBuilder.h"
#include "../../SceneCore/VansSceneRuntimeProjection.h"
#include "../../SceneCore/VansSceneRenderNodeConfig.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansRenderSystem.h"
#include "../../RenderCore/VansRenderSettings.h"
#include "../../PcgCore/VansPcgResourcePlan.h"
#include "../../RenderCore/PcgCore/VansPcgPreviewProjector.h"
#include "../../RenderCore/VegetationCore/VansVegetationCollection.h"
#include "../../RenderCore/SceneBuild/VansSceneRenderResourceProjector.h"
#include "../../RenderCore/SceneBuild/VansSceneResourceArtifactPrewarmer.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansLog.h"
#include <unordered_set>

namespace Vans::EditorAPI
{
PathTracingSettingsSnapshot EngineAPIImpl::GetPathTracingSettings() const
{
    VANS_ASSERT_MAIN_THREAD();
    PathTracingSettingsSnapshot result;
    const auto& projects = VansProjectManager::Get();
    if (!projects.IsProjectLoaded()) return result;
    result.settings = projects.GetProjectSettings().GetPathTracingConfig();
    const auto* device = static_cast<const VansGraphics::VansVKDevice*>(m_Device);
    result.available = device && m_RenderSystem;
    if (device) result.capabilities = device->GetPathTracingCapabilities();
    if (device)
    {
        result.effectiveMode = device->GetEffectiveRenderMode();
        result.sampling = device->GetPathTracingSamplingStatus();
    }
    return result;
}

ApplyPathTracingSettingsResult EngineAPIImpl::ApplyPathTracingSettings(const VansGraphics::VansPathTracingConfig& config)
{
    VANS_ASSERT_MAIN_THREAD();
    ApplyPathTracingSettingsResult result;
    auto& projects = VansProjectManager::Get();
    if (!projects.IsProjectLoaded()) { result.message = "No project is loaded"; return result; }
    if (!VansGraphics::ValidatePathTracingConfig(config, result.message)) return result;
    auto* device = static_cast<VansGraphics::VansVKDevice*>(m_Device);
    if (!device || !m_RenderSystem) { result.message = "Renderer is unavailable"; return result; }
    const auto applied = VansGraphics::ApplyRenderSettings(*device, m_RenderSystem, config);
    if (!applied.accepted) { result.message = applied.error; return result; }
    if (!projects.SetProjectPathTracingConfig(config, result.message)) return result;
    result.accepted = true;
    result.message = "Rendering settings applied in memory. Save project documents to persist.";
    return result;
}

struct EngineAPIImpl::RenderResourceApply
{
    ProjectRenderResourceApplyState state = ProjectRenderResourceApplyState::Failed;
    std::string error;
    std::filesystem::path projectRoot, documentPath;
    const VansSceneDocument* document = nullptr;
    VansAuthoringPublication authoring;
    std::unordered_set<std::string> bindingTextureGuids;
    std::unordered_set<std::string> bindingShaderGuids;
    std::unique_ptr<VansGraphics::IVansRenderThreadTransaction> bindingCommit;
    std::unique_ptr<VansGraphics::IVansRenderThreadTransaction> fixedBindingCommit;
    std::shared_ptr<const VansPcgResourcePlan> vegetationPlan;
    std::shared_ptr<const VansPcgBatchUpdate> vegetationUpdate;
    std::shared_ptr<std::string> vegetationError;
    SceneStateId documentState = 0;
    std::vector<VansAssetGuid> roots;
    VansTextureStreamingMode mode = VansTextureStreamingMode::Disabled;
    std::shared_ptr<VansGraphics::VansSceneRenderResourceProjector::Request> request;
};

ProjectRenderResourceSettingsSnapshot EngineAPIImpl::GetProjectRenderResourceSettings() const
{
    VANS_ASSERT_MAIN_THREAD();
    ProjectRenderResourceSettingsSnapshot result;
    const auto& project=VansProjectManager::Get();
    result.textureStreaming = project.GetProjectSettings().GetTextureStreamingMode();
    for(const auto& guid:project.GetProjectSettings().GetProjectRenderPasses())result.assetGuids.push_back(guid.ToString());
    result.available=project.IsProjectLoaded()&&m_Scene&&m_RenderSystem;
    if (m_RenderResourceApply && m_RenderResourceApply->projectRoot == project.GetProjectRootPath() &&
        (!m_RenderResourceApply->authoring.publish || m_RenderResourceApply->request))
    {
        result.applyState = m_RenderResourceApply->state;
        result.applyError = m_RenderResourceApply->error;
    }
    auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
    if(scene&&scene->ProjectRenderPasses().Configuration())result.configuredRevision=scene->ProjectRenderPasses().Configuration()->revision;
    if(auto* device=dynamic_cast<VansGraphics::VansVKDevice*>(static_cast<VansGraphics::VansGraphicsDevice*>(m_Device)))
    {
        const auto runtime=device->ProjectRenderPassRuntime().CaptureSnapshot();
        result.generation=runtime.generation;result.allocatedBytes=runtime.allocatedBytes;
        result.passCount=runtime.passCount;result.draws=runtime.draws;result.runtimeError=runtime.error;
        for(const auto& pass:runtime.passes)
        {
            ProjectRenderPassFrameDiagnostic diagnostic;
            diagnostic.passId=pass.passId;diagnostic.shaders=pass.shaders;
            diagnostic.enabled=pass.enabled;diagnostic.submitted=pass.submitted;
            diagnostic.commandSlot=pass.commandSlot;diagnostic.targetSlot=pass.targetSlot;
            diagnostic.batches=pass.batches;diagnostic.instances=pass.instances;diagnostic.imageBarriers=pass.imageBarriers;
            diagnostic.candidates=pass.filter.candidates;diagnostic.inactive=pass.filter.inactive;
            diagnostic.unmatchedShader=pass.filter.unmatchedShader;diagnostic.excludedLayer=pass.filter.excludedLayer;
            diagnostic.missingProxy=pass.filter.missingProxy;diagnostic.unsupportedDynamic=pass.filter.unsupportedDynamic;
            diagnostic.capacityExceeded=pass.filter.capacityExceeded;diagnostic.cameraCulled=pass.filter.cameraCulled;
            diagnostic.uploadedBytes=pass.uploadedBytes;diagnostic.payloadBytes=pass.payloadBytes;
            result.passes.push_back(std::move(diagnostic));
        }
    }
    return result;
}
void EngineAPIImpl::ApplyProjectRenderPassSettings(const std::vector<std::string>& ids)
{
    BeginProjectRenderResourceUpdate(VansProjectManager::Get().GetProjectSettings().GetTextureStreamingMode(), &ids);
}

void EngineAPIImpl::ApplyTextureStreamingMode(VansTextureStreamingMode mode)
{
    if (mode != VansProjectManager::Get().GetProjectSettings().GetTextureStreamingMode())
        BeginProjectRenderResourceUpdate(mode, nullptr);
}

bool EngineAPIImpl::IsPcgPreviewPreparing() const
{
    return m_RenderResourceApply && m_RenderResourceApply->request && m_RenderResourceApply->vegetationPlan;
}

PcgEditorOperationResult EngineAPIImpl::CommitPcgPreview(std::shared_ptr<const VansPcgBatchUpdate> update,
    const VansPcgRecipeAsset& recipe)
{
    VANS_ASSERT_MAIN_THREAD();
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    if (!scene || !m_PcgSceneDocument)
        return {false, "An active scene is required for vegetation preview."};
    auto& project = VansProjectManager::Get();
    auto* database = project.GetAssetDatabase();
    if (!database || !m_RenderSystem)
        return {false, "The PCG resource index or renderer is unavailable."};
    auto resources = std::make_shared<VansPcgResourcePlan>(BuildPcgResourcePlan(recipe,
        project.GetAssetObjectRepository(), [&](VansAssetGuid guid) { return database->Find(guid); }));
    if (!*resources)
        return {false, resources->error};

    if (m_RenderResourceApply && m_RenderResourceApply->request)
    {
        if (!IsPcgPreviewPreparing())
            return {false, "Another scene resource edit is preparing. Apply the vegetation preview again after it finishes."};
        VansGraphics::VansSceneRenderResourceProjector::Cancel(m_RenderResourceApply->request, *m_RenderSystem);
        m_RenderResourceApply.reset();
    }

    auto request = std::make_shared<RenderResourceApply>();
    auto& pending = *request;
    pending.vegetationPlan = std::move(resources);
    pending.vegetationUpdate = std::move(update);
    pending.vegetationError = std::make_shared<std::string>();
    const auto& settings = project.GetProjectSettings();
    pending.roots = settings.GetProjectRenderPasses();
    pending.mode = settings.GetTextureStreamingMode();
    const auto& repository = project.GetAssetObjectRepository();
    std::vector<std::pair<VansAssetGuid, std::uint64_t>> inputs;
    for (const auto& resource : pending.vegetationPlan->resources)
    {
        VansAssetObjectSnapshotInfo info;
        if (repository.FindInfo(resource.guid, info))
            inputs.emplace_back(resource.guid, info.generation);
    }
    VansAssetGuid recipeGuid;
    VansAssetObjectSnapshotInfo recipeInfo;
    if (VansAssetGuid::TryParse(m_PcgSceneRecipeGuid, recipeGuid) && repository.FindInfo(recipeGuid, recipeInfo))
        inputs.emplace_back(recipeGuid, recipeInfo.generation);
    pending.authoring.current = [this, recipe = m_PcgSceneRecipeGuid, inputs = std::move(inputs)]
    {
        if (recipe != m_PcgSceneRecipeGuid)
            return false;
        const auto& repository = VansProjectManager::Get().GetAssetObjectRepository();
        for (const auto& [guid, generation] : inputs)
        {
            VansAssetObjectSnapshotInfo current;
            if (!repository.FindInfo(guid, current) || current.generation != generation)
                return false;
        }
        return true;
    };
    pending.authoring.publish = [this, scene]
    {
        scene->DiscardPendingVegetationUpdates();
        m_PcgPreviewError.clear();
    };
    pending.authoring.reject = [this, document = m_PcgSceneDocument, revision = m_SceneContentRevision](std::string error)
    {
        if (document == m_PcgSceneDocument && revision == m_SceneContentRevision)
            m_PcgPreviewError = std::move(error);
    };

    m_PcgPreviewError.clear();
    if (!PrepareRenderResourceUpdate(pending, m_PcgSceneDocument->CreateSnapshot(), false))
    {
        m_PcgPreviewError = pending.error;
        return {false, std::move(pending.error)};
    }
    m_RenderResourceApply = std::move(request);
    return {true, {}};
}

void EngineAPIImpl::BeginProjectRenderResourceUpdate(VansTextureStreamingMode mode, const std::vector<std::string>* passIds)
{
    VANS_ASSERT_MAIN_THREAD();
    if (m_RenderResourceApply && m_RenderResourceApply->request)
        return;
    m_RenderResourceApply = std::make_shared<RenderResourceApply>();
    auto& pending = *m_RenderResourceApply;
    auto& project=VansProjectManager::Get();
    pending.projectRoot = project.GetProjectRootPath();
    const auto* document = m_SceneAuthoringHost ? m_SceneAuthoringHost->SceneDocument() : nullptr;
    if (!document)
    {
        pending.error = "A loaded scene document is required";
        return;
    }
    pending.mode = mode;
    if (passIds)
    {
        if (passIds->size() > 64) { pending.error = "Project Pass count exceeds 64"; return; }
        for (const auto& id : *passIds)
        {
            VansAssetGuid guid;
            if (!VansAssetGuid::TryParse(id, guid) || !guid.IsValid())
            {
                pending.error = "Invalid project Pass GUID: " + id;
                return;
            }
            pending.roots.push_back(guid);
        }
    }
    else
        pending.roots = project.GetProjectSettings().GetProjectRenderPasses();
    auto settings = project.GetProjectSettings();
    if (!settings.SetRenderResourceSettings(mode, pending.roots, pending.error))
        return;
    PrepareRenderResourceUpdate(pending, document->CreateSnapshot(), passIds != nullptr);
}

VansSceneAuthoringResult EngineAPIImpl::PrepareSceneRenderResourceEdit(const SceneDocumentSnapshot& candidate,
    VansAuthoringPublication publication, const std::string& materialOverrideEntity)
{
    VANS_ASSERT_MAIN_THREAD();
    if (!publication.current || !publication.publish || !publication.reject || !publication.current())
        return {false, "Scene edit is no longer current"};
    if (m_RenderResourceApply && m_RenderResourceApply->request)
        return {false, "Another render resource update is preparing"};
    auto request = std::make_shared<RenderResourceApply>();
    auto& pending = *request;
    if (!materialOverrideEntity.empty())
    {
        const auto* document = m_SceneAuthoringHost ? m_SceneAuthoringHost->SceneDocument() : nullptr;
        auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
        if (!document || !scene || !IsRuntimeSceneReady() || IsRuntimeSceneSwitching())
            return {false, "A loaded scene is required for the material override"};
        VansSceneRenderNodeConfig before, after;
        const auto active = document->CreateSnapshot();
        if (VansSceneRuntimeProjection::ProjectModelRenderer(active.Root(), materialOverrideEntity, before) &&
            VansSceneRuntimeProjection::ProjectModelRenderer(candidate.Root(), materialOverrideEntity, after) &&
            before.mesh == after.mesh && before.submesh == after.submesh && before.type == after.type)
        {
            if (before.type == "opaque" && after.type == "opaque")
                pending.bindingCommit = VansGraphics::VansSceneMaterialBuilder::PrepareRendererMaterialBindings(
                    *scene, materialOverrideEntity, before.materials, after.materials);
            if (!pending.bindingCommit)
                publication.applyRuntimeStructure = VansGraphics::VansSceneRenderNodeBuilder::PrepareMaterialOverride(
                    *scene, before, after);
        }
        if (!pending.bindingCommit && !publication.applyRuntimeStructure)
            return {false, {}, true};
    }
    pending.authoring = std::move(publication);
    const auto& settings = VansProjectManager::Get().GetProjectSettings();
    pending.roots = settings.GetProjectRenderPasses();
    pending.mode = settings.GetTextureStreamingMode();
    if (!PrepareRenderResourceUpdate(pending, candidate, false))
        return {false, std::move(pending.error)};
    m_RenderResourceApply = std::move(request);
    return {true, {}};
}

std::optional<AssetDocumentEditResult> EngineAPIImpl::PrepareMaterialAssetEdit(
    const std::filesystem::path& sourcePath, const VansSerializedValue& before, const VansSerializedValue& after,
    VansAuthoringPublication publication)
{
    VANS_ASSERT_MAIN_THREAD();
    const auto unchanged = [&](const char* name)
    {
        const auto* from = FindObjectField(before, name);
        const auto* to = FindObjectField(after, name);
        return (!from && !to) || (from && to && SerializedValuesEqual(*from, *to));
    };
    const bool shaderChanged = !unchanged("shader") || !unchanged("shaderPasses");
    const bool typeChanged = !unchanged("materialType");
    const bool texturesChanged = !unchanged("textures") || !unchanged("customTextures");
    if (!shaderChanged && !typeChanged && !texturesChanged)
        return std::nullopt;

    auto& project = VansProjectManager::Get();
    auto* database = project.GetAssetDatabase();
    const auto record = database ? database->Find(sourcePath) : std::nullopt;
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    const auto* document = m_SceneAuthoringHost ? m_SceneAuthoringHost->SceneDocument() : nullptr;
    if (!record || record->type != VansAssetType::Material || !scene || !document ||
        !IsRuntimeSceneReady() || IsRuntimeSceneSwitching() ||
        !scene->FindMaterialAsset(record->guid.ToString()))
        return std::nullopt;

    const auto& repository = project.GetAssetObjectRepository();
    const auto current = repository.ResolveLatest<VansMaterialAuthoringAsset>(record->guid);
    const auto meta = repository.ResolveLatest<VansAssetMeta>(record->guid);
    const auto standardPbr = [](const VansMaterialAuthoringAsset& asset)
    {
        const auto empty = [](const VansSerializedValue& v) {
            return v.IsNull() || (v.kind == VansSerializedValue::Kind::Object && v.objectFields.empty());
        };
        return asset.materialType == "pbr" && empty(asset.shader) && empty(asset.shaderPasses) &&
            empty(asset.customTextures);
    };
    if (!current || !meta)
        return std::nullopt;

    VansMaterialAuthoringAsset candidate;
    std::string error;
    if (!ReadMaterialAuthoringAsset(after, candidate, error))
        return AssetDocumentEditResult{false, std::move(error)};
    auto request = std::make_shared<RenderResourceApply>();
    auto& pending = *request;
    if (typeChanged && current->materialType != candidate.materialType)
        return AssetDocumentEditResult{false, "Changing the material type requires rebuilding its scene consumers"};
    if (shaderChanged)
    {
        if (texturesChanged || !unchanged("parameters") || !unchanged("customParameters"))
            return AssetDocumentEditResult{false, "Combined Shader and material payload changes require rebuilding its scene consumers"};
        const auto addShader = [&](const VansSerializedValue& reference)
        {
            VansAssetGuid guid;
            if (TryReadAssetGuidReference(reference, guid))
                pending.bindingShaderGuids.insert(guid.ToString());
        };
        addShader(candidate.shader);
        for (const auto& [pass, reference] : candidate.shaderPasses.objectFields)
            addShader(reference);
        publication.applyRuntimeStructure = [scene, guid = record->guid.ToString(),
            source = VansSceneRuntimeProjection::ProjectMaterial(record->guid, *current, repository),
            target = VansSceneRuntimeProjection::ProjectMaterial(record->guid, candidate, repository)](std::string& reason)
        {
            return VansGraphics::VansSceneMaterialBuilder::ApplyShaderBindings(*scene, guid, source, target, reason);
        };
    }
    else if (standardPbr(*current) && standardPbr(candidate))
    {
        pending.bindingCommit = VansGraphics::VansSceneMaterialBuilder::PreparePbrTextureBindings(
            *scene, record->guid.ToString(), VansSceneRuntimeProjection::ProjectMaterial(record->guid, *current, repository),
            VansSceneRuntimeProjection::ProjectMaterial(record->guid, candidate, repository), pending.bindingTextureGuids);
    }
    else
    {
        pending.fixedBindingCommit = VansGraphics::VansMaterialLiveEditService::PrepareFixedTextureBindings(
            *scene, record->guid.ToString(), *current, candidate, pending.bindingTextureGuids, error);
        if (!error.empty())
            return AssetDocumentEditResult{false, std::move(error)};
    }
    if (!pending.bindingCommit && !pending.fixedBindingCommit && !publication.applyRuntimeStructure)
        return std::nullopt;

    if (!publication.current || !publication.publish || !publication.reject || !publication.current())
        return AssetDocumentEditResult{false, "Material edit is no longer current"};
    if (m_RenderResourceApply && m_RenderResourceApply->request)
        return AssetDocumentEditResult{false, "Another render resource update is preparing"};
    publication.current = [check = std::move(publication.current), guid = record->guid, current, meta]
    {
        const auto& repository = VansProjectManager::Get().GetAssetObjectRepository();
        return check() && repository.ResolveLatest<VansMaterialAuthoringAsset>(guid) == current &&
            repository.ResolveLatest<VansAssetMeta>(guid) == meta;
    };
    pending.authoring = std::move(publication);
    const auto& settings = project.GetProjectSettings();
    pending.roots = settings.GetProjectRenderPasses();
    pending.mode = settings.GetTextureStreamingMode();
    const VansSceneMaterialPlanCandidate overrideMaterial{record->guid, candidate};
    if (!PrepareRenderResourceUpdate(pending, document->CreateSnapshot(), false, &overrideMaterial))
        return AssetDocumentEditResult{false, std::move(pending.error)};
    m_RenderResourceApply = std::move(request);
    return AssetDocumentEditResult{true, {}, true};
}

bool EngineAPIImpl::PrepareRenderResourceUpdate(RenderResourceApply& pending, const SceneDocumentSnapshot& candidate,
    bool configurePasses, const VansSceneMaterialPlanCandidate* materialCandidate)
{
    auto& project = VansProjectManager::Get();
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    const auto* document = m_SceneAuthoringHost ? m_SceneAuthoringHost->SceneDocument() : nullptr;
    auto* builtIn = project.GetBuiltInAssetDatabase();
    if (!project.IsProjectLoaded() || !scene || !m_RenderSystem || !document ||
        !IsRuntimeSceneReady() || IsRuntimeSceneSwitching() ||
        !candidate.HasRoot() || candidate.sourcePath != document->SourcePath() || !project.GetAssetDatabase() || !builtIn)
    {
        pending.error = "A loaded project, scene document and render safe point are required";
        return false;
    }
    pending.projectRoot = project.GetProjectRootPath();
    pending.document = document;
    pending.documentPath = document->SourcePath();
    pending.documentState = document->CurrentStateId();
    const auto* vegetation = scene->GetVegetationCollection();
    const auto activeVegetation = vegetation ? vegetation->RecipeResources() : nullptr;
    const auto buildPlan = [&](const SceneDocumentSnapshot& snapshot, const VansSceneMaterialPlanCandidate* material,
        const VansPcgResourcePlan* vegetationResources)
    {
        auto plan = VansSceneAssetDependencyBuilder::BuildResourcePlan(*project.GetAssetDatabase(), snapshot.Root(),
            snapshot.sourcePath, project.GetConfig().runtimeAssetBindings, project.GetAssetObjectRepository(), builtIn,
            pending.roots, pending.mode, material, vegetationResources);
        std::string error;
        if (plan.success && !VansGraphics::VansSceneProjectResourceBuilder::IncludeImportedModelTextures(
                *scene, project, snapshot.Root(), plan.resourcePlan.textures, error))
        {
            plan.success = false;
            plan.errors.push_back(std::move(error));
        }
        return plan;
    };
    const auto dependencies = buildPlan(candidate, materialCandidate,
        pending.vegetationPlan ? pending.vegetationPlan.get() : activeVegetation.get());
    if(!dependencies.success)
    {
        pending.error="Scene render resource dependency planning failed";
        for(const auto& error:dependencies.errors)pending.error+="\n"+error;
        return false;
    }
    using Projector = VansGraphics::VansSceneRenderResourceProjector;
    Projector::ConsumerCommit consumers;
    consumers.applyStructure = std::move(pending.authoring.applyRuntimeStructure);
    if (consumers.applyStructure)
        consumers.requiredMeshGuids = Projector::InspectConsumerMeshes(*scene, dependencies.resourcePlan.meshes);
    consumers.requiredShaderGuids = std::move(pending.bindingShaderGuids);
    consumers.publishFixedConsumers = std::move(pending.fixedBindingCommit);
    if (pending.vegetationPlan)
        pending.bindingTextureGuids = dependencies.vegetationTextureGuids;
    if (consumers.applyStructure || consumers.publishFixedConsumers || pending.vegetationPlan)
    {
        auto changes = Projector::InspectConsumerTextures(*scene, dependencies.resourcePlan.textures);
        if (consumers.applyStructure)
            pending.bindingTextureGuids = std::move(changes.cold);
        if (!changes.promotions.empty())
        {
            auto previous = buildPlan(document->CreateSnapshot(), nullptr, activeVegetation.get());
            if (!previous.success)
            {
                pending.error = "Cannot recover the current texture admission plan if the consumer update fails";
                return false;
            }
            for (auto& texture : previous.resourcePlan.textures)
                if (changes.promotions.count(texture.assetGuid) && texture.streamFallback != VansTextureStreamFallback::None)
                    consumers.restoreStreams.push_back(std::move(texture));
        }
    }
    std::unordered_set<std::string> vegetationMeshes;
    if (pending.vegetationPlan)
        for (const auto& resource : pending.vegetationPlan->resources)
            if (resource.type == VansAssetType::Model)
                vegetationMeshes.insert(resource.guid.ToString());
    if (configurePasses || !pending.bindingTextureGuids.empty() || !vegetationMeshes.empty() ||
        !consumers.requiredMeshGuids.empty())
    {
        VansSceneResourceBuildPlan artifacts;
        artifacts.includeDefaultTextureSet = false;
        artifacts.loadRegisteredShaders = false;
        auto meshGuids = vegetationMeshes;
        meshGuids.insert(consumers.requiredMeshGuids.begin(), consumers.requiredMeshGuids.end());
        std::unordered_set<std::string> shaderGuids;
        auto textureGuids = pending.bindingTextureGuids;
        if (configurePasses)
        {
            for (const auto& pass : dependencies.resourcePlan.projectRenderPasses)
            {
                if (pass.definition.instanceMesh.IsValid())
                    meshGuids.insert(pass.definition.instanceMesh.ToString());
                for (const auto& guid : pass.definition.shaders)
                    shaderGuids.insert(guid.ToString());
                for (const auto& texture : pass.definition.textures)
                    textureGuids.insert(texture.asset.ToString());
            }
        }
        for(const auto& mesh:dependencies.resourcePlan.meshes)if(meshGuids.count(mesh.assetGuid))artifacts.meshes.push_back(mesh);
        for(const auto& shader:dependencies.resourcePlan.shaders)if(shaderGuids.count(shader.assetGuid))artifacts.shaders.push_back(shader);
        for(const auto& texture:dependencies.resourcePlan.textures)
            if(textureGuids.count(texture.assetGuid)&&!scene->FindPlannedTextureAssetByGuid(texture.assetGuid))artifacts.textures.push_back(texture);
        const auto prewarm=VansGraphics::VansSceneResourceArtifactPrewarmer::Prewarm(project.GetProjectRootPath(),
            *project.GetAssetDatabase(),*builtIn,artifacts);
        if(!prewarm.Succeeded())
        {
            pending.error = "Scene render resource artifact preparation failed";
            for (const auto& error : prewarm.errors)
                pending.error += "\n" + error;
            return false;
        }
    }
    const auto context=VansSceneResourceLoadContext::ForEditor(project.GetProjectRootPath(),project.GetPathResolver().GetEngineRoot(),
        project.EnumerateAssetRecords(),project.GetAssetDatabase()->ArtifactRoot(),builtIn->ArtifactRoot());
    if (pending.vegetationPlan)
    {
        std::vector<VansSceneMeshResourceRequest> meshes;
        for (const auto& mesh : dependencies.resourcePlan.meshes)
            if (vegetationMeshes.count(mesh.assetGuid))
                meshes.push_back(mesh);
        consumers.publishFixedConsumers = VansGraphics::VansPcgPreviewProjector::Prepare(*scene,
            {std::move(meshes), context, pending.vegetationPlan, std::move(pending.vegetationUpdate)}, pending.vegetationError);
    }
    pending.request = Projector::Begin(*scene, *m_RenderSystem,
        dependencies.resourcePlan, context, configurePasses ? VansGraphics::VansSceneRenderResourceUpdate::ProjectPasses :
            VansGraphics::VansSceneRenderResourceUpdate::TextureResidency, pending.error,
        std::move(pending.bindingCommit), std::move(pending.bindingTextureGuids), std::move(consumers));
    if (!pending.request)
        return false;
    pending.state = ProjectRenderResourceApplyState::Preparing;
    return true;
}

void EngineAPIImpl::ProcessPendingRenderResourceChanges()
{
    VANS_ASSERT_MAIN_THREAD();
    if (!m_RenderResourceApply || !m_RenderResourceApply->request)
        return;
    auto& pending = *m_RenderResourceApply;
    auto& project = VansProjectManager::Get();
    auto* scene = static_cast<VansGraphics::VansScene*>(m_Scene);
    const auto* document = m_SceneAuthoringHost ? m_SceneAuthoringHost->SceneDocument() : nullptr;
    using Projector = VansGraphics::VansSceneRenderResourceProjector;
    using Status = VansGraphics::VansSceneRenderResourceApplyStatus;
    auto status = Status::Failed;
    if (scene && document && m_RenderSystem && project.IsProjectLoaded() && document == pending.document &&
        pending.projectRoot == project.GetProjectRootPath() && pending.documentPath == document->SourcePath() &&
        pending.documentState == document->CurrentStateId())
    {
        if (pending.authoring.current && !pending.authoring.current())
            pending.error = "The authoring edit changed during render resource preparation";
        else
            status = Projector::Advance(pending.request, *scene, *m_RenderSystem, m_RenderSystem->GetRenderWidth(),
                m_RenderSystem->GetRenderHeight(), pending.error);
    }
    else
        pending.error = "The project or scene document changed during render resource preparation";
    if (status == Status::Preparing)
        return;
    if (status == Status::Failed)
    {
        if (m_RenderSystem)
            Projector::Cancel(pending.request, *m_RenderSystem);
        if (pending.vegetationError && !pending.vegetationError->empty())
            pending.error = std::move(*pending.vegetationError);
    }
    pending.request.reset();
    if (pending.authoring.publish)
    {
        if (status == Status::Applied)
        {
            pending.authoring.publish();
            if (!pending.vegetationPlan)
                VANS_LOG("[RenderResources] Applied authoring edit");
        }
        else
        {
            pending.authoring.reject(pending.error);
            VANS_LOG_WARN("[RenderResources] Authoring edit failed: " << pending.error);
        }
        m_RenderResourceApply.reset();
        return;
    }

    pending.state = status == Status::Applied &&
        project.SetRenderResourceSettings(pending.mode, std::move(pending.roots), pending.error)
        ? ProjectRenderResourceApplyState::Applied : ProjectRenderResourceApplyState::Failed;
    if (pending.state == ProjectRenderResourceApplyState::Applied)
    {
        VANS_LOG("[RenderResources] Applied project settings, textureStreaming=" << TextureStreamingModeName(pending.mode));
    }
    else
    {
        VANS_LOG_WARN("[RenderResources] Project settings update failed: " << pending.error);
    }
}
}
