#include "EngineAPIImpl.h"
#include "../../RenderCore/VansScene.h"
#include "../../RenderCore/VansSceneCloth.h"
#include "../../Util/VansLog.h"
#include "../../SceneRuntime/VansRuntimeComponentTypes.h"
#include "../../AuthoringCore/Cloth/VansClothSimulationBuilder.h"
#include <set>

namespace Vans::EditorAPI
{
bool EngineAPIImpl::BakeClothSimulationMesh(const std::string& entityGuid,const VansSerializedValue& draft,
    const VansEngine::VansClothSimulationBakeSettings& settings,VansSerializedValue& baked,std::string& error) const
{
    VansSceneClothConfig config;
    if(!VansReadClothData(draft,config,error))return false;
    const auto* scene=static_cast<const VansGraphics::VansScene*>(m_Scene);
    VansGraphics::VansClothSurfaceSnapshot surface;
    if(!scene || !scene->CaptureClothSurface(entityGuid,surface,error))return false;
    std::vector<int> indices(surface.triangleIndices.begin(),surface.triangleIndices.end());
    std::vector<std::uint32_t> pins;
    for(const auto& pin:config.pins)pins.push_back(pin.vertex);
    VansEngine::VansClothMeshInput source{&surface.sourceVertices,&surface.sourceTexCoords,&indices,
        std::uint32_t(surface.restLocalPositions.size()),surface.sourceStrideBytes,surface.rootWorld};
    VansEngine::VansClothSimulationMesh simulation;
    VansClothSimulationBakeReport report;
    if(!VansBuildClothSimulationMesh(source,config.geometryFingerprint,config.weldGroups,pins,config.settings,
        settings,simulation,report,error))return false;
    if(report.HasReduction())config.simulationMesh=std::move(simulation);
    else config.simulationMesh.reset();
    baked=VansWriteClothData(config);return true;
}

bool EngineAPIImpl::GetClothAuthoringMesh(const std::string& entityGuid, ClothAuthoringMesh& mesh, std::string& error) const
{
    mesh={};error.clear();
    const auto* scene=static_cast<const VansGraphics::VansScene*>(m_Scene);
    if (!scene) { error="Cloth authoring requires a loaded scene";return false; }
    VansGraphics::VansClothSurfaceSnapshot surface;
    if(!scene->CaptureClothSurface(entityGuid,surface,error))return false;
    mesh.fingerprint=std::move(surface.geometryFingerprint);
    mesh.positions.reserve(surface.restLocalPositions.size());mesh.worldPositions.reserve(surface.worldPositions.size());
    for(const auto& p:surface.restLocalPositions)mesh.positions.push_back({p.x,p.y,p.z});
    for(const auto& p:surface.worldPositions)mesh.worldPositions.push_back({p.x,p.y,p.z});
    mesh.triangles=std::move(surface.triangleIndices);mesh.capsuleSpherePairs=std::move(surface.capsuleSpherePairs);
    for(const auto& sphere:surface.collisionSpheres)mesh.collisionSpheres.push_back({{sphere.x,sphere.y,sphere.z},sphere.w});
    mesh.diagnostic=std::move(surface.diagnostic);
    return true;
}

bool EngineAPIImpl::SetClothPreview(const std::string& entityGuid,bool playing,bool reset,std::string& error)
{
    error.clear();auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
    if (!scene || !scene->SetClothPreview(entityGuid,playing,reset))
    { error="Cloth preview requires a configured Cloth component in Edit mode";return false; }
    return true;
}

bool EngineAPIImpl::ValidateClothData(const std::string& entityGuid,const VansSerializedValue& data,std::string& error) const
{
    VansSceneClothConfig config;
    if(!VansReadClothData(data,config,error))return false;
    const auto* scene=static_cast<const VansGraphics::VansScene*>(m_Scene);
    const auto* world=scene?scene->GetRuntimeWorld():nullptr;
    if(!world){error="Cloth validation requires a loaded scene";return false;}
    const auto owner=world->Entities().FindByGuid(entityGuid);
    const auto handle=world->FindComponentOwnedBy(owner,VansRuntimeComponentType_Cloth);
    const auto* storage=world->FindStorage<VansRuntimeClothComponent>(VansRuntimeComponentType_Cloth);
    const auto* current=storage?storage->Get(handle):nullptr;
    if(current && VansClothBindingsEqual(current->config,config))
        return scene->ValidateClothResponse(entityGuid,config,error);
    return true;
}

bool EngineAPIImpl::ApplyClothComponentPreview(const std::vector<RuntimeClothComponentEdit>& edits)
{
    auto* scene=static_cast<VansGraphics::VansScene*>(m_Scene);
    if(!scene)return false;
    std::vector<VansGraphics::VansClothComponentUpdate> updates;
    updates.reserve(edits.size());
    std::string error;
    for(const auto& edit:edits)
    {
        VansGraphics::VansClothComponentUpdate update{edit.entityGuid,edit.componentGuid,std::nullopt,edit.enabled};
        if(edit.data)
        {
            VansSceneClothConfig config;
            if(!VansReadClothData(*edit.data,config,error))
            {VANS_LOG_ERROR("[Cloth] Component edit rejected: "<<error);return false;}
            update.config=std::move(config);
        }
        updates.push_back(std::move(update));
    }
    if(!scene->ApplyClothComponents(updates,error))
    {VANS_LOG_ERROR("[Cloth] Component transaction rejected: "<<error);return false;}
    return true;
}

ClothEditorStatus EngineAPIImpl::GetClothStatus(const std::string& entityGuid) const
{
    ClothEditorStatus result;
    const auto* scene=static_cast<const VansGraphics::VansScene*>(m_Scene);
    if (!scene) return result;
    const auto status=scene->GetClothStatus(entityGuid);
    result.configured=status.configured;result.preview=status.preview;
    result.simulating=status.simulation.state==VansEngine::VansClothInstanceState::Active;
    result.steps=status.simulation.steps;result.substeps=status.simulation.substeps;result.contacts=status.simulation.contacts;
    result.microsteps=status.simulation.microsteps;
    result.materialSweeps=status.simulation.materialSweeps;
    result.contactIterations=status.simulation.contactIterations;
    result.retries=status.simulation.retries;
    result.candidatePairs=status.simulation.candidatePairs;
    result.continuousTests=status.simulation.continuousTests;
    result.scratchBytes=status.simulation.scratchBytes;
    result.maximumStrain=status.simulation.maximumStrain;
    result.minimumGap=status.simulation.minimumGap;
    result.unconsumedSeconds=status.simulation.unconsumedSeconds;
    result.droppedSeconds=status.simulation.droppedSeconds;
    result.presentationCorrections=status.simulation.presentationCorrections;
    result.maximumStretchRatio=status.maximumStretchRatio;
    result.maximumPresentationCorrection=status.simulation.maximumPresentationCorrection;
    result.diagnostic=status.diagnostic;return result;
}
}
