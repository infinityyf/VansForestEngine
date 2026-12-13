// 只读诊断 fixture：复用正式源冻结、收集、Recast 和 Runtime updater，不发布作者资产。
#include "../../../../EngineCore/SceneCore/VansSceneEnvironmentNodeConfigReader.h"
#include "../../../../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../../../../EngineCore/SceneCore/VansSceneRuntimeProjection.h"
#include "../../../../EngineCore/SceneCore/VansSceneContentBuildPlan.h"
#include "../../../../EngineCore/SceneCore/VansAssetObjectBootstrapper.h"
#include "../../../../EngineCore/AssetCore/Importers/VansMultiMeshSource.h"
#include "../../../../EngineCore/AssetCore/Importers/VansStaticMeshSource.h"
#include "../../../../EngineCore/AssetCore/Storage/VansAssetMetaStorage.h"
#include "../../../../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../../../../EngineCore/TerrainCore/Storage/VansTerrainAssetStorage.h"
#include "../../../../EngineCore/PcgCore/Storage/VansPcgSplineAssetStorage.h"
#include "../../../../EngineCore/PcgCore/VansPcgSplineField.h"
#include "../../../../EngineCore/NavigationCore/Detail/VansNavigationBuildInputMemory.h"
#include "../../../../EngineCore/NavigationCore/Storage/VansNavigationSettingsStorage.h"
#include "../../../../EngineCore/NavigationCore/Storage/VansNavigationMeshStorage.h"
#include "../../../../EngineCore/NavigationCore/VansNavigationSourceCollector.h"
#include "../../../../EngineCore/NavigationCore/VansNavigationBuilder.h"
#include "../../../../EngineCore/SceneRuntime/VansSceneNavigationRuntime.h"
#include "../../../../EngineCore/SceneRuntime/VansRuntimeWorld.h"
#include "../../../../EngineCore/SceneRuntime/Transform/VansTransform.h"
#include "../../../../EngineCore/Util/VansJobSystem.h"
#include "../../../../EngineCore/PhysicsCore/VansPhysics.h"
#include "../../../../EngineCore/PhysicsCore/VansPhysicsQuery.h"
#include "../../../../EngineCore/PhysicsCore/VansCollisionLayerManager.h"
#include "../../../../EngineCore/ProjectSystem/VansProjectManager.h"
#include "../../../../EngineCore/RuntimeCore/VansRuntimePhaseGuard.h"
#include <RecastAlloc.h>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace
{
union NavigationAuditAllocation { std::max_align_t alignment; std::size_t size; };
std::size_t navigationAuditLive=0,navigationAuditPeak=0;
void* NavigationAuditAllocate(std::size_t size,rcAllocHint)
{
    auto* allocation=static_cast<NavigationAuditAllocation*>(std::malloc(sizeof(NavigationAuditAllocation)+size));
    if(!allocation) return nullptr;
    allocation->size=size; navigationAuditLive+=size;
    navigationAuditPeak=(std::max)(navigationAuditPeak,navigationAuditLive);
    return allocation+1;
}
void NavigationAuditFree(void* memory)
{
    if(!memory) return;
    auto* allocation=static_cast<NavigationAuditAllocation*>(memory)-1;
    navigationAuditLive-=allocation->size; std::free(allocation);
}

// 独立 PhysX 世界：使用正式冻结碰撞和实际 CCT，记录具体命中，不改作者场景。
bool ProbeOfficePhysics(const Vans::VansNavigationSourceSnapshot& snapshot,
    const Vans::VansSceneContentBuildPlan& plan,const Vans::VansSerializedValue& scene,
    const std::filesystem::path& reportPath)
{
    using namespace Vans; using namespace VansEngine;
    using Json=nlohmann::ordered_json;
    std::cout<<"[OfficePhysicsProbe] captured sources="<<snapshot.sources.size()<<std::endl;
    const auto point=[](glm::vec3 p){return Json::array({p.x,p.y,p.z});};
    std::map<std::string,const VansSceneObjectBuildConfig*> objects;
    for(const auto& object:plan.objects.objects) objects.emplace(object.entityGuid,&object);
    std::vector<std::unique_ptr<VansPhysicsNode>> nodes;
    std::vector<std::uint32_t> transforms;
    std::map<std::uint32_t,Json> identities;
    std::set<std::uint32_t> doorBodies;
    VansRuntimePhaseGuard cleanup([&](){for(auto& node:nodes)node->Shutdown(); for(auto id:transforms)VansTransformStore::Release(id);});
    const auto allocate=[&](glm::vec3 position)
    {
        const auto id=VansTransformStore::Allocate(); transforms.push_back(id);
        VansTransform value;value.m_Position=position;value.m_Rotation=glm::vec3(0);value.m_Scale=glm::vec3(1);
        VansTransformStore::Write(id,value);return id;
    };
    Json report;report["scope"]="Native cooked current authored poses, Player layer capsule sweeps and actual CCT; independent CPU world; no current Play script state or authoring writes";
    report["actors"]=Json::array();report["paths"]=Json::array();report["sweepHits"]=Json::array();
    for(const auto& source:snapshot.sources)
    {
        if(!source.enabled || source.isTrigger || !source.geometry || source.geometry->Empty()) continue;
        if(source.boundsMaximum.x<7 || source.boundsMinimum.x>17 || source.boundsMaximum.z<-11 || source.boundsMinimum.z>1 ||
            source.boundsMaximum.y<-.1f || source.boundsMinimum.y>3.5f) continue;
        const auto found=objects.find(source.ownerId);if(found==objects.end())continue;
        const auto& object=*found->second;
        auto geometry=std::make_shared<VansTriangleMeshData>(*source.geometry);
        for(std::size_t i=0;i<geometry->positions.size();i+=3)
        {
            const auto p=glm::vec3(source.worldTransform*glm::vec4(geometry->positions[i],geometry->positions[i+1],geometry->positions[i+2],1));
            geometry->positions[i]=p.x;geometry->positions[i+1]=p.y;geometry->positions[i+2]=p.z;
        }
        const auto id=allocate(glm::vec3(0));
        PhysicsNodeProperties properties;properties.enabled=true;properties.layerName=source.collisionLayer;properties.bodyType=PhysicsBodyType::Static;
        properties.colliderType=PhysicsColliderType::Mesh;properties.useMeshCollider=true;
        auto node=std::make_unique<VansPhysicsNode>();node->SetName(object.name);node->Initialize(properties,id,geometry);
        if(!node->HasActor()){std::cerr<<"[OfficePhysicsProbe] Actor creation failed: "<<object.name<<std::endl;return false;}
        const bool door=(object.physicsComponents.physics && object.physicsComponents.physics->bodyType.value_or("static")!="static") ||
            object.name.find(u8"默认锁定碰撞")!=std::string::npos;
        if(door)doorBodies.insert(id);
        Json row={{"entity",source.ownerId},{"component",source.id},{"name",object.name},{"transformId",id},
            {"ownRenderEnabled",object.render.has_value() && object.renderEnabled},{"doorBody",door},
            {"minimum",point(source.boundsMinimum)},{"maximum",point(source.boundsMaximum)},{"triangles",geometry->TriangleCount()}};
        identities.emplace(id,row);report["actors"].push_back(row);nodes.push_back(std::move(node));
    }
    CharControllerProperties capsule;
    std::cout<<"[OfficePhysicsProbe] actors="<<nodes.size()<<std::endl;
    const auto authored=EncodeSerializedValueJson<Json>(scene);
    for(const auto& entity:authored.at("entities"))if(entity.at("name")=="SurvivalCharacter")
        for(const auto& component:entity.at("components"))if(component.at("type")=="CharacterController")
        {
            const auto& c=component.at("data");capsule.m_Radius=c.at("radius");capsule.m_Height=c.at("height");
            capsule.m_SlopeLimit=c.at("slopeLimit");capsule.m_StepOffset=c.at("stepOffset");capsule.m_ContactOffset=c.at("contactOffset");
            const auto& p=c.at("positionOffset");capsule.m_PositionOffset={p[0].get<float>(),p[1].get<float>(),p[2].get<float>()};
            capsule.m_LayerName=c.at("layer");capsule.m_ClimbingMode=VansCharacterClimbingMode::Constrained;
        }
    report["capsule"]={{"radius",capsule.m_Radius},{"cylinderHeight",capsule.m_Height},{"step",capsule.m_StepOffset},
        {"skin",capsule.m_ContactOffset},{"offset",point(capsule.m_PositionOffset)}};
    int playerLayer=-1;VansCollisionLayerManager::Get().TryGetLayerIndex(capsule.m_LayerName,playerLayer);
    std::map<std::string,std::size_t> counts;
    for(int doorState=0;doorState<2;++doorState)
    {
        for(auto& node:nodes)if(doorBodies.count(node->GetTransformID()))node->SetEnabled(doorState==0);
        const char* state=doorState==0?"AuthoredDoorBodies":"DoorBodiesExcluded_DiagnosticOnly";
        for(float x=8.75f;x<=15.75f;x+=.5f)for(float z=-9.5f;z<=-.5f;z+=.5f)
            for(const auto direction:{glm::vec3(1,0,0),glm::vec3(-1,0,0),glm::vec3(0,0,1),glm::vec3(0,0,-1)})
            {
                VansPhysicsCapsuleSweepRequest request;request.origin=glm::vec3(x,.025f,z)+capsule.m_PositionOffset;
                request.direction=direction;request.distance=.3f;request.radius=capsule.m_Radius;
                request.halfHeight=capsule.m_Height*.5f+capsule.m_Radius;
                request.computePenetration=true;request.ignoreInitialOverlapsMovingOut=true;
                request.filter.includeTriggers=false;request.filter.includeControllers=false;request.filter.collisionLayerIndex=playerLayer;
                VansPhysicsQueryHit hit;
                if(VansPhysicsQuery::SweepCapsuleClosest(request,hit))
                {
                    ++counts[std::string(state)+"/"+hit.objectName];
                    report["sweepHits"].push_back({{"state",state},{"feet",point({x,.025f,z})},{"direction",point(direction)},
                        {"name",hit.objectName},{"transformId",hit.transformId},{"distance",hit.distance},{"normal",point(hit.normal)},
                        {"position",point(hit.position)},{"initialOverlap",hit.initialOverlap},{"penetration",hit.penetrationDepth}});
                }
            }
        struct Path {const char* name;glm::vec3 start,delta;};
        const Path paths[]={
            {"FactoryToOffice",{7.3f,.025f,-5.47f},{4.5f,0,0}},
            {"FrontDoorToOffice",{12.65f,.025f,-10.5f},{0,0,3.2f}},
            {"YardToOffice",{16.8f,.025f,-2.55f},{-1.9f,0,0}},
            {"OfficeFormerDesk",{9.2f,.025f,-5.47f},{2.6f,0,0}},
            {"OfficeFormerDeskReverse",{11.8f,.025f,-5.47f},{-2.6f,0,0}},
            {"OfficeFrontSpace",{10.f,.025f,-8.3f},{4.f,0,0}}};
        for(const auto& path:paths)
        {
            const auto id=allocate(path.start);VansCharacterControllerNode controller;
            if(!controller.Initialize(capsule,id,path.start+capsule.m_PositionOffset))
            {std::cerr<<"[OfficePhysicsProbe] CCT creation failed: "<<path.name<<std::endl;return false;}
            controller.SeedGroundedContact(true);
            for(int frame=0;frame<180;++frame)
            {
                controller.QueueMove(path.delta/180.f+glm::vec3(0,-.02f,0),1.f/60.f);
                std::lock_guard<std::mutex> lock(VansPhysicsSystem::GetInstance().GetSimulationMutex());controller.FlushMoveAndSync();
            }
            const auto end=controller.GetPosition()-capsule.m_PositionOffset;
            Json contacts=Json::array();
            for(const auto direction:{glm::vec3(1,0,0),glm::vec3(-1,0,0),glm::vec3(0,0,1),glm::vec3(0,0,-1)})
            {
                VansPhysicsCapsuleSweepRequest request;request.origin=controller.GetPosition();request.direction=direction;
                request.distance=.5f;request.radius=capsule.m_Radius;request.halfHeight=capsule.m_Height*.5f+capsule.m_Radius;
                request.computePenetration=true;request.ignoreInitialOverlapsMovingOut=true;request.filter.ignoredTransformId=id;
                request.filter.includeTriggers=false;request.filter.includeControllers=false;request.filter.collisionLayerIndex=playerLayer;
                VansPhysicsQueryHit hit;
                if(VansPhysicsQuery::SweepCapsuleClosest(request,hit))contacts.push_back({{"name",hit.objectName},{"transformId",hit.transformId},
                    {"distance",hit.distance},{"normal",point(hit.normal)},{"position",point(hit.position)}});
            }
            const auto remaining=glm::distance(glm::vec2(end.x,end.z),glm::vec2(path.start.x+path.delta.x,path.start.z+path.delta.z));
            report["paths"].push_back({{"state",state},{"name",path.name},{"start",point(path.start)},{"intendedDelta",point(path.delta)},
                {"end",point(end)},{"remainingMetres",remaining},{"contacts",contacts}});
            std::cout<<"[OfficePhysicsProbe] "<<state<<'/'<<path.name<<" end="<<end.x<<','<<end.y<<','<<end.z<<" remaining="<<remaining<<" contacts="<<contacts.dump()<<'\n';std::cout.flush();
        }
    }
    report["hitCounts"]=counts;
    std::filesystem::create_directories(reportPath.parent_path());std::ofstream output(reportPath);output<<report.dump(2)<<'\n';
    return output.good();
}
}

bool RunNavigationSceneAudit(const std::filesystem::path& root,const std::filesystem::path& reportPath,bool officePhysicsProbe)
{
    using namespace Vans;
    namespace fs=std::filesystem;
    std::string error;
    auto& project=VansProjectManager::Get();
    VansProjectOpenRequest request; request.m_ProjectRootPath=root.generic_string();
    request.m_Options.m_UpdateRecentProjects=false; request.m_Options.m_LoadProjectSettings=true;
    request.m_Options.m_AssetLoadMode=VansProjectAssetLoadMode::Catalog;
    request.m_Options.m_AssetPolicy=VansAssetOperationPolicy::ReadOnly();
    const auto opened=project.OpenProject(request);
    if(!opened.m_Opened) { std::cerr<<opened.m_Message<<'\n'; return false; }
    VansRuntimePhaseGuard close([&](){project.CloseProject();});
    auto* database=project.GetAssetDatabase(); auto& repository=project.GetAssetObjectRepository();
    VansProjectConfig config;
    if(!config.LoadFromFile((root/"ForestProject.json").string())) return false;
    VansNavigationSettings settings;
    if(!VansNavigationSettingsStorage::Load((root/config.navigationSettings).string(),settings,error))
    { std::cerr<<error<<'\n'; return false; }
    const auto records=database->All(); std::vector<VansAssetRecord> prefabs;
    for(const auto& record:records) if(record.type==VansAssetType::Prefab) prefabs.push_back(record);
    if(!VansAssetObjectBootstrapper::Publish(prefabs,repository,records)) return false;
    const auto loaded=VansSceneDocumentLoader::Load(root/config.defaultScene,VansPrefabResolver::FromRepository(repository));
    if(!loaded) return false;
    const auto scene=loaded.document->SerializedRootSnapshot();
    const auto* entities=FindObjectField(scene,"entities");
    VansSceneContentBuildPlan plan;
    if(!entities || !VansSceneRuntimeProjection::BuildRuntimeSceneEntityPlan(*entities,
        [&](VansAssetGuid guid){return database->Find(guid);},plan,error)) return false;
    const auto* sceneSettings=FindObjectField(scene,"settings");
    if(const auto* value=sceneSettings?FindObjectField(*sceneSettings,"terrain"):nullptr)
    {
        auto terrain=VansSceneEnvironmentNodeConfigReader::ReadTerrain(*value);
        VansAssetGuid guid; if(!VansAssetGuid::TryParse(terrain.assetGuid,guid)) return false;
        const auto record=database->Find(guid); auto asset=std::make_shared<VansTerrainAsset>();
        if(!record || !VansTerrainAssetStorage::Load(record->sourcePath,[&](VansAssetGuid id)->std::optional<fs::path>
            {const auto texture=database->Find(id); return texture?std::optional<fs::path>(texture->sourcePath):std::nullopt;},*asset,error)) return false;
        if(const auto* splines=FindObjectField(*sceneSettings,"pcgSplines"))
        {
            const auto* id=FindObjectField(*splines,"guid"); VansAssetGuid splineGuid;
            if(!id || !VansAssetGuid::TryParse(id->stringValue,splineGuid)) return false;
            const auto source=database->Find(splineGuid); VansPcgSplineAsset spline;
            if(!source || !VansPcgSplineAssetStorage::Load(source->sourcePath,spline,error)) return false;
            const auto field=VansPcgSplineFieldBuilder::Build(spline,asset,{},error);
            if(!field) return false; terrain.asset=field->effectiveTerrain;
        }
        else terrain.asset=std::move(asset);
        plan.terrain=std::move(terrain);
    }
    auto& physics=VansEngine::VansPhysicsSystem::GetInstance();
    if(!physics.Initialize()) return false;
    VansRuntimePhaseGuard stopPhysics([&](){physics.Shutdown();});
    std::unordered_map<std::string,VansTriangleMeshData> meshCache;
    const VansNavigationMeshResolver resolver=[&](const std::string& id,VansTriangleMeshData& data,std::string& why)
    {
        if(const auto cached=meshCache.find(id);cached!=meshCache.end()) { data=cached->second; return true; }
        VansAssetGuid guid; if(!VansAssetGuid::TryParse(id,guid)) return false;
        const auto record=database->Find(guid); if(!record) return false;
        VansAssetMeta meta; if(!VansAssetMetaStorage::Load(record->metaPath,meta,why)) return false;
        const bool fbx=record->sourcePath.extension()==".fbx" || record->sourcePath.extension()==".FBX";
        const auto scale=meta.ReadFloatSetting("scaleFactor",1.f);
        const auto tangents=meta.ReadBoolSetting("generateTangents",true);
        const bool ok=meta.ReadBoolSetting("loadMultiMesh",fbx)?
            ReadMultiMeshTriangles(record->sourcePath,tangents,scale,ReadSkeletalMeshImportSettings(meta),data,why):
            ReadStaticMeshTriangles(record->sourcePath,tangents,scale,data,why);
        if(ok) meshCache.emplace(id,data); return ok;
    };
    std::vector<std::string> layers; const auto& manager=VansEngine::VansCollisionLayerManager::Get();
    for(int i=0;i<manager.GetLayerCount();++i) layers.push_back(manager.GetLayerName(i));
    if(officePhysicsProbe)
    {
        bool bound=false;
        for(auto& object:plan.objects.objects)
        {
            if(object.navigationSurface && !bound)
            {
                object.navigationSurface->runtime.collection=VansNavigationCollection::All;
                object.navigationSurface->runtime.sources.clear();object.navigationSurface->runtime.collisionLayers.clear();
                object.navigationSurface->runtime.boundsCenterMeters={12,1,-5};object.navigationSurface->runtime.boundsHalfExtentsMeters={5,2,6};bound=true;
            }
            else object.navigationSurface.reset();
            object.navigationSource.reset();
            if(object.physicsComponents.physics)
            {
                const auto& p=*object.physicsComponents.physics;
                if(p.secondaryMotionProxy.value_or(false) || !p.hitRegion.value_or("").empty())object.physicsComponents.physics.reset();
                else if(p.bodyType.value_or("static")!="static" && !p.isTrigger.value_or(false))
                { object.navigationSource=VansSceneNavigationSourceConfig{};object.componentGuids["navigation_source"]=object.componentGuids.at("physics"); }
            }
        }
        if(!bound)return false;plan.terrain.reset();
    }
    VansNavigationSourceSnapshot snapshot; VansNavigationBuildInput input;
    if(!VansSceneNavigationGeometry::CaptureSnapshot(plan,repository,settings,layers,resolver,snapshot,error))
    { std::cerr<<error<<'\n'; return false; }
    if(officePhysicsProbe)return ProbeOfficePhysics(snapshot,plan,scene,reportPath);
    if(!VansNavigationSourceCollector::Collect(snapshot,settings,"World",input,error))
    { std::cerr<<error<<'\n'; return false; }
    nlohmann::ordered_json report; report["scene"]=config.defaultScene;
    report["scope"]="Native CPU source capture, collision cooking, collector and updater; no authoring writes or visual acceptance";
    VansNavigationBuildInputMemory memory; for(const auto& profile:input.profiles) memory.Add(profile);
    report["inputBytes"]=memory.bytes; report["clippedTriangles"]=input.profiles.front().geometry->TriangleCount();
    if(!input.profiles.front().heightfields.empty())
    {
        VansNavigationGeometry terrain; glm::vec3 low(25,-1,-14.5f),high(43,3,-3.5f);
        if(!CollectNavigationHeightfieldTile(input.profiles.front().heightfields,low,high,settings.maximumConcurrentBuildBytes,terrain,error)) return false;
        float minimum=(std::numeric_limits<float>::max)(),maximum=-minimum;
        for(std::size_t i=1;i<terrain.vertices.size();i+=3) { minimum=(std::min)(minimum,terrain.vertices[i]); maximum=(std::max)(maximum,terrain.vertices[i]); }
        report["warehouseTerrain"]={{"triangles",terrain.TriangleCount()},{"minimumY",minimum},{"maximumY",maximum}};
    }
    report["queryReservationBytes"]=EstimateNavigationQueryBytes(settings.query);
    report["avoidanceReservationBytes"]=EstimateNavigationAvoidanceBytes(settings.query.maximumActiveAgents,settings.avoidance);
    report["sources"]=nlohmann::ordered_json::array();
    for(const auto& source:snapshot.sources)
    {
        const auto suffix="/"+source.id; bool included=false;
        for(const auto& contribution:input.profiles.front().contributions)
            included=included || (contribution.id.size()>=suffix.size() && contribution.id.compare(contribution.id.size()-suffix.size(),suffix.size(),suffix)==0);
        if(!included) continue;
        auto isolated=snapshot; isolated.sources={source}; VansNavigationBuildInput collected;
        // 完整输入已证明该源被选中；单源计数探针不再验证其他源的引用。
        for(auto& surface:isolated.surfaces) { surface.surface.collection=VansNavigationCollection::All; surface.surface.sources.clear(); }
        if(!VansNavigationSourceCollector::Collect(isolated,settings,"World",collected,error))
        { std::cerr<<"Isolated source audit: "<<error<<'\n'; return false; }
        nlohmann::ordered_json row={{"id",source.id},{"owner",source.ownerId},{"kind",static_cast<int>(source.kind)},
            {"layer",source.collisionLayer},{"sourceTriangles",source.geometry?source.geometry->TriangleCount():0},
            {"clippedTriangles",collected.profiles.front().geometry->TriangleCount()}};
        row["boundsMinimum"]={source.boundsMinimum.x,source.boundsMinimum.y,source.boundsMinimum.z};
        row["boundsMaximum"]={source.boundsMaximum.x,source.boundsMaximum.y,source.boundsMaximum.z};
        for(const auto& object:plan.objects.objects) if(object.entityGuid==source.ownerId) row["name"]=object.name;
        if(source.heightfield) { row["grid"]={source.heightfield->columns,source.heightfield->rows}; row["samplesBytes"]=source.heightfield->samples.capacity()*sizeof(std::int16_t); row["spacingMeters"]={source.heightfield->spacingX,source.heightfield->spacingZ}; }
        report["sources"].push_back(std::move(row));
    }
    navigationAuditLive=0; navigationAuditPeak=0; rcAllocSetCustom(NavigationAuditAllocate,NavigationAuditFree);
    std::shared_ptr<const VansNavigationMeshAsset> built;
    const bool baked=VansNavigationBuilder::Build(input,settings,config.defaultScene,nullptr,built,error);
    rcAllocSetCustom(nullptr,nullptr);
    report["offlineBuild"]={{"success",baked},{"error",error},{"recastPeakBytes",navigationAuditPeak},{"recastUnreleasedBytes",navigationAuditLive},
        {"assetBytes",built?built->EstimateResidentBytes():0}};
    std::cout<<"[NavigationSceneAudit] collected triangles="<<report["clippedTriangles"]<<" inputBytes="<<memory.bytes<<" RecastPeak="<<navigationAuditPeak<<'\n';
    std::cout.flush();
    auto& jobs=VansJobSystem::Get(); const bool ownJobs=!jobs.IsRunning(); if(ownJobs) jobs.Initialize(2);
    VansRuntimePhaseGuard stopJobs([&](){if(ownJobs) jobs.Shutdown();});
    report["cases"]=nlohmann::ordered_json::array();
    for(int test=0;test<7;++test)
    {
        auto candidate=snapshot; auto policy=settings;
        if(test==1 || test==5 || test==6) candidate.sources.erase(std::remove_if(candidate.sources.begin(),candidate.sources.end(),[](const auto& s){return s.kind==VansNavigationGeometryKind::Terrain;}),candidate.sources.end());
        if(test==2 || test==5) for(auto& source:candidate.sources) if(source.geometry)
        {
            glm::vec3 low((std::numeric_limits<float>::max)()),high=-low;
            for(std::size_t i=0;i<source.geometry->positions.size();i+=3)
            { const glm::vec3 p(source.geometry->positions[i],source.geometry->positions[i+1],source.geometry->positions[i+2]); low=glm::min(low,p); high=glm::max(high,p); }
            auto proxy=std::make_shared<VansTriangleMeshData>();
            for(int i=0;i<8;++i) { const auto p=glm::mix(low,high,glm::vec3(i&1?1.f:0.f,i&2?1.f:0.f,i&4?1.f:0.f)); proxy->positions.insert(proxy->positions.end(),{p.x,p.y,p.z}); }
            proxy->indices={0,3,1,0,2,3,4,5,7,4,7,6,0,1,5,0,5,4,2,6,7,2,7,3,0,4,6,0,6,2,1,3,7,1,7,5}; source.geometry=std::move(proxy);
        }
        if(test==3) policy.maximumResidentBytes=512*1024*1024;
        if(test==4 || test==6) policy.query.maximumActiveAgents=8;
        VansRuntimeWorld world; std::vector<std::uint32_t> transforms;
        VansAssetObjectRepository assets;
        for(const auto& surface:candidate.surfaces)
        {
            if(surface.worldTransform!=glm::mat4(1)) return false;
            const auto owner=world.CreateEntity({surface.ownerId,"NavigationAuditSurface",{},true});
            const auto id=VansTransformStore::Allocate(); transforms.push_back(id); VansTransform transform;
            transform.m_Position=glm::vec3(0); transform.m_Rotation=glm::vec3(0); transform.m_Scale=glm::vec3(1);
            VansTransformStore::Write(id,transform);
            world.AddComponent(owner,VansRuntimeComponentType_Transform,VansRuntimeTransformComponent{id},surface.id+"/Transform");
            world.AddComponent(owner,VansRuntimeComponentType_NavigationSurface,surface.surface,surface.id);
            VansAssetGuid guid; if(!VansAssetGuid::TryParse(surface.surface.navigationMeshGuid,guid)) return false;
            const auto record=database->Find(guid); std::shared_ptr<const VansNavigationMeshAsset> asset;
            if(!record || !VansNavigationMeshStorage::Load(record->sourcePath,asset,error) ||
                !assets.Publish<VansNavigationMeshAsset>(guid,VansAssetType::NavigationMesh,1,asset,{},error).IsValid()) return false;
        }
        VansSceneNavigationRuntime runtime;
        bool ok=runtime.Initialize(world,assets,policy,error);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        VansNavigationTileUpdateStats stats;
        while(ok && std::chrono::steady_clock::now()<deadline)
        {
            ok=runtime.Synchronize(candidate,1,error); stats=runtime.CaptureTileUpdateStats();
            if(!ok || (!stats.pendingMaps && !stats.activeBuilds)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const char* names[]={"Current","ExcludeTerrainOnly","AllMeshAABB_DiagnosticOnly","Resident512MiB_DiagnosticOnly","AgentCapacity8_DiagnosticOnly","NoTerrainAndMeshAABB_DiagnosticOnly","NoTerrainAndAgent8_DiagnosticOnly"};
        report["cases"].push_back({{"name",names[test]},{"success",ok && !stats.pendingMaps && !stats.activeBuilds},
            {"error",error},{"retainedBytes",stats.retainedBytes},{"publishedCells",stats.publishedCells},{"failedMaps",stats.failedMaps}});
        std::cout<<"[NavigationSceneAudit] "<<names[test]<<" success="<<ok<<" pending="<<stats.pendingMaps<<" error="<<error<<'\n'; std::cout.flush();
        runtime.Shutdown(); world.Clear(); for(const auto id:transforms) VansTransformStore::Release(id);
    }
    fs::create_directories(reportPath.parent_path()); std::ofstream output(reportPath); output<<report.dump(2)<<'\n';
    return output.good();
}
