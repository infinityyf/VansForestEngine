#include "HairPhysicsContractTests.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/SceneCore/VansSceneHairPhysicsConfig.h"
#include "../EngineCore/RenderCore/VansSceneHairPhysics.h"
#include "../EngineCore/RenderCore/Animation/VansAnimationRenderBinding.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/SceneCore/Storage/VansSceneFileStorage.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansEditorAssetSaveService.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNode.h"
#include "../EngineCore/PhysicsCore/VansCharacterControllerNode.h"
#include "../EngineCore/PhysicsCore/VansSecondaryMotionCollisions.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNativeAccess.h"
#include "../EngineCore/AnimationCore/VansPoseMath.h"
#include "../EngineCore/VansTimer.h"
#include "../EngineCore/Util/VansProfiler.h"
#include <cstring>
#include <unordered_map>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

namespace
{
// FrameSourceOutput 含大型逐帧灯光值。禁止将多个返回值临时内联到长期存活的
// GPU 合同栈帧；这里的单个短期返回值不与随后 BeginFrame 的准备链同时存活。
__declspec(noinline) std::unique_ptr<VansGraphics::VansRenderFrameSourceOutput> PrepareHairFrame(
    VansGraphics::VansScene& scene,const VansGraphics::VansRenderFramePreparationContext& context)
{
    auto prepared=scene.PrepareMainThreadRenderFrame(context);
    VansTests::Check(bool(prepared),"Hair contract production frame preparation was rejected");
    return std::make_unique<VansGraphics::VansRenderFrameSourceOutput>(std::move(*prepared));
}

// 当前 Leon 用真实源图的 Clip Switch 参数选姿态；case 索引来自已加载资产，
// 不复制旧 graph-set 名称，也不为测试改造 Animator 定义。
std::unordered_map<std::string,int> CurrentLeonBaseCases(VansTests::ScenePreviewFixture& fixture,
    const nlohmann::json& root,const std::string& actorGuid)
{
    const auto actor=std::find_if(root.at("entities").begin(),root.at("entities").end(),
        [&](const auto& value){return value.at("id")==actorGuid;});
    VansTests::Check(actor!=root.at("entities").end(),"Leon contract actor is absent from authoring data");
    const auto animation=std::find_if(actor->at("components").begin(),actor->at("components").end(),
        [](const auto& value){return value.at("type")=="Animation";});
    VansTests::Check(animation!=actor->at("components").end(),"Leon contract requires its actual Animation component");
    const std::string sourceGuid=animation->at("data").at("retarget").at("source_animator").at("guid");
    Vans::VansAssetGuid guid;
    VansTests::Check(Vans::VansAssetGuid::TryParse(sourceGuid,guid),"Leon source Animator identity is invalid");
    const auto asset=fixture.project.GetAssetObjectRepository().ResolveLatest<VansGraphics::AnimatorAssetData>(guid);
    VansTests::Check(bool(asset),"Current Leon source Animator is absent from its resource owner");
    nlohmann::json definition;std::string error;
    VansTests::Check(VansGraphics::VansAnimatorIO::SerializeToJsonObject(*asset,definition,error),error);
    std::unordered_map<std::string,int> cases;
    for(const auto& graph:definition.at("graphs"))
    {
        const auto& nodes=graph.at("graph").at("nodes");
        for(const auto& selector:nodes)
        {
            if(selector.at("type")!="Switch" || selector.at("properties").value("paramName","")!="LeonBaseA")continue;
            for(const auto& link:graph.at("graph").at("links"))
            {
                if(link.at("toNode")!=selector.at("id"))continue;
                const auto clip=std::find_if(nodes.begin(),nodes.end(),[&](const auto& node){return node.at("id")==link.at("fromNode");});
                if(clip!=nodes.end() && clip->at("type")=="Clip")
                    cases.emplace(clip->at("properties").at("clipName").get<std::string>(),link.at("toPin").get<int>());
            }
        }
    }
    for(const char* name:{"Base_Idle","Base_WalkF","Base_Jog","Base_CrouchStart","Base_CrouchEnd"})
        VansTests::Check(cases.count(name)==1,std::string("Current Leon graph has no production base case: ")+name);
    std::cout<<"[HairLeonGraph] animator="<<sourceGuid<<" cases="<<cases.size()
        <<" idle="<<cases.at("Base_Idle")<<" walk="<<cases.at("Base_WalkF")<<" jog="<<cases.at("Base_Jog")
        <<" crouch="<<cases.at("Base_CrouchStart")<<" stand="<<cases.at("Base_CrouchEnd")<<std::endl;
    return cases;
}

void ApplyCurrentLeonBase(VansGraphics::VansAnimationNode& animation,
    const std::unordered_map<std::string,int>& cases,const char* clip,float time,int epoch,bool loop,float fade)
{
    auto* controller=animation.GetController();
    VansTests::Check(controller && animation.GetCharacterMotionController()->GetClip(clip),
        std::string("Production Leon clip is unavailable: ")+clip);
    for(const char* name:{"LeonBaseA","LeonBaseB","LeonBaseTimeA","LeonBaseTimeB","LeonBaseLoop",
        "LeonBaseEpoch","LeonDirectionBlend","LeonBaseFade","LeonNativeBaseFade"})
        VansTests::Check(controller->HasParameter(name),std::string("Production Leon parameter is absent: ")+name);
    controller->SetInt("LeonBaseA",cases.at(clip));controller->SetInt("LeonBaseB",cases.at(clip));
    controller->SetFloat("LeonBaseTimeA",time);controller->SetFloat("LeonBaseTimeB",time);
    controller->SetBool("LeonBaseLoop",loop);controller->SetInt("LeonBaseEpoch",epoch);
    controller->SetFloat("LeonDirectionBlend",0);controller->SetFloat("LeonBaseFade",fade);
    controller->SetFloat("LeonNativeBaseFade",fade);
}

void ActivateCurrentLeonGraph(VansGraphics::VansAnimationNode& animation)
{
    const auto result=animation.SwitchGraphSet("graph-set-default");
    using Result=VansGraphics::VansGraphSetSwitchResult;
    VansTests::Check((result==Result::Started || result==Result::Completed || result==Result::AlreadyActive ||
        result==Result::Queued) && animation.UsesRetargetSource(),"Current Leon source graph could not own the contract pose");
}

void ObserveFollowRetargetLocalPose(const VansGraphics::VansAnimationNode& animation)
{
    using namespace VansGraphics;
    const auto* target=animation.GetController();const auto* source=animation.GetRetargetSourceController();
    const auto& sourceSkeleton=animation.GetRetargetSourceSkeleton();const auto& targetSkeleton=animation.GetSkeleton();
    const auto* rig=target?target->GetAnimationRig():nullptr;
    if(!source || !target || !rig){std::cout<<"[HairFollowRetargetPure] missingSourceTargetRig=1\n";return;}
    auto processor=std::make_unique<VansRetargetProcessor>();
    std::string error;std::vector<glm::mat4> models,locals;
    const bool built=processor->Build(sourceSkeleton,targetSkeleton,*rig,animation.GetRetargetRuntimeDesc(),&error);
    const bool processed=built && processor->Process(source->GetCachedGlobalTransforms(),sourceSkeleton,targetSkeleton,models);
    const bool local=processed && VansPoseMath::BuildLocalTransforms(models,targetSkeleton,locals,&error);
    std::size_t failed=0;
    for(std::size_t index=0;local && index<locals.size();++index)
    {
        VansBoneTransform atom;if(VansPoseMath::TryDecompose(locals[index],atom))continue;
        ++failed;const auto& bone=targetSkeleton.bones[index];const int parent=bone.parentIndex;
        std::cout<<"[HairFollowRetargetReject] index="<<index<<" name="<<bone.name<<" parent="<<parent
            <<" parentName="<<(parent>=0?targetSkeleton.bones[parent].name:std::string("none"))<<" local=";
        for(int c=0;c<4;++c)for(int r=0;r<4;++r)std::cout<<locals[index][c][r]<<',';
        std::cout<<" referenceLocal=";
        for(int c=0;c<4;++c)for(int r=0;r<4;++r)std::cout<<bone.localTransform[c][r]<<',';
        std::cout<<'\n';
    }
    std::cout<<"[HairFollowRetargetPure] sourceRevision="<<source->GetFinalPoseView(sourceSkeleton).revision
        <<" targetRevision="<<target->GetFinalPoseView(targetSkeleton).revision
        <<" sourceModels="<<source->GetCachedGlobalTransforms().size()<<" targetModels="<<models.size()
        <<" built="<<built<<" processed="<<processed<<" local="<<local<<" rejects="<<failed<<" error="<<error<<std::endl;
}

// 只记录公开的真实结果和 PhysX 值快照；四个独立 CPU solver 不回写 Scene。
// GPU 合同仍完整跑完原 1608 帧，并保留最后全部质量断言。
class HairMovementReplay
{
    using Json=nlohmann::json;
    VansGraphics::VansRenderNode& node;
    Vans::VansSceneHairPhysicsConfig config;
    std::filesystem::path folder;
    std::ofstream stream,comparisons;
    float meshScale=1;
    bool first=true;
    std::size_t sequence=0;
    std::vector<glm::vec3> previousNative;
    VansEngine::VansSecondaryMotionCollisionHistory history;
    std::array<Vans::VansHairSimulation,4> solvers;
    std::array<float,4> maxima{1,1,1,1};
    std::array<std::string,4> errors;
    float maximumReplayError=0;
    static Json Vec(const glm::vec3& p){return Json::array({p.x,p.y,p.z});}
    static Json Matrix(const glm::mat4& m){Json out=Json::array();for(int c=0;c<4;++c)for(int r=0;r<4;++r)out.push_back(m[c][r]);return out;}
    std::vector<glm::mat4> Attachments(const glm::mat4& world) const
    {
        const auto rotation=glm::mat3_cast(glm::normalize(glm::quat_cast(glm::mat3(world)/meshScale)));
        std::vector<glm::mat4> values;
        for(const auto& guide:config.guides)
        {
            glm::mat4 value(rotation);const auto rest=guide.points.front();
            value[3]=glm::vec4(glm::vec3(world*glm::vec4(rest,1))-rotation*(rest*meshScale),1);
            values.push_back(value);
        }
        return values;
    }
    std::vector<glm::vec3> NativePoints(const glm::mat4& world) const
    {
        std::vector<glm::vec3> points;std::size_t segment=0;
        const auto* pose=node.m_VertexDeformationState.poseSource;
        for(const auto& guide:config.guides)
        {
            for(std::size_t p=0;p<guide.points.size();++p)
            {
                const auto matrix=pose?pose->GetBoneSSBO().boneMatrices[segment+std::min(p,guide.points.size()-2)]:glm::mat4(1);
                points.push_back(glm::vec3(world*matrix*glm::vec4(guide.points[p],1)));
            }
            segment+=guide.points.size()-1;
        }
        return points;
    }
public:
    HairMovementReplay(VansGraphics::VansRenderNode& target,const Vans::VansSceneHairPhysicsConfig& author,
        const Json& authorData,const std::filesystem::path& artifacts):node(target),config(author),folder(artifacts),
        stream(artifacts/"collision_inputs.jsonl"),comparisons(artifacts/"collision_cpu_replay.csv")
    {
        using VansTests::Check;
        meshScale=glm::length(glm::vec3(node.GetTransformMatrix()[0]));
        auto guides=config.guides;for(auto& guide:guides)for(auto& p:guide.points)p*=meshScale;
        auto regions=config.attachments;for(auto& region:regions)
        {region.center*=meshScale;region.cardAnchor*=meshScale;region.radius*=meshScale;region.falloff*=meshScale;}
        for(unsigned i=0;i<solvers.size();++i)
        {
            auto settings=config.simulation;
            if(i>=2){settings.fixedStep=1.f/240;settings.maximumSteps=16;settings.iterations=6;}
            Check(solvers[i].Initialize(guides,settings,errors[i],regions),errors[i]);
        }
        Json header{{"kind","header"},{"mesh_scale",meshScale},{"author_data",authorData},
            {"source_mesh_has_animation",node.m_Mesh->m_HasAnimation},
            {"source_has_skin_before_first_render",node.m_VertexDeformationState.HasValidSkeletalSkinningResources()},
            {"variant_order",{"production_contacts","production_no_contacts","reference240x6_contacts","reference240x6_no_contacts"}}};
        stream<<header.dump()<<'\n';
        Json initial{{"kind","before_first_advance"},{"world",Matrix(node.GetTransformMatrix())},{"rest_world_points",Json::array()},
            {"capsules",Json::array()}};
        for(const auto& guide:config.guides)for(const auto& p:guide.points)
            initial["rest_world_points"].push_back(Vec(glm::vec3(node.GetTransformMatrix()*glm::vec4(p,1))));
        const auto center=glm::vec3(node.GetTransformMatrix()*glm::vec4(config.guides.front().points.front(),1));
        const auto colliders=VansEngine::VansSecondaryMotionCollisions::Capture(center,1);
        for(const auto& c:colliders.capsules)initial["capsules"].push_back({{"id",c.colliderIdentity},{"a",Vec(c.a)},{"b",Vec(c.b)},{"radius",c.radius}});
        stream<<initial.dump()<<'\n';stream.flush();
        comparisons<<"sequence,stage,dt,native_stretch,production_contacts,production_no_contacts,reference_contacts,reference_no_contacts,replay_max_error_m\n";
    }
    void Record(const std::string& stage,float dt,const Vans::VansWindSample& wind,const VansGraphics::VansHairPhysicsStatus& status)
    {
        const auto world=node.GetTransformMatrix();const auto attachments=Attachments(world);const auto native=NativePoints(world);
        const auto center=glm::vec3(attachments.front()*glm::vec4(config.guides.front().points.front()*meshScale,1));
        float radius=.1f;
        for(std::size_t g=0;g<config.guides.size();++g)for(const auto& p:config.guides[g].points)
            radius=std::max(radius,glm::length(glm::vec3(attachments[g]*glm::vec4(p*meshScale,1))-center));
        if(!first)for(const auto& p:previousNative)radius=std::max(radius,glm::length(p-center));
        auto captured=VansEngine::VansSecondaryMotionCollisions::Capture(center,radius+.25f);
        history.Resolve(captured,dt,first);
        Json entry{{"kind","input"},{"sequence",sequence},{"stage",stage},{"dt",dt},{"reset",first},
            {"world",Matrix(world)},{"attachments",Json::array()},{"actual_world_points",Json::array()},{"capsules",Json::array()},
            {"query_center",Vec(center)},{"query_radius",radius+.25f},{"native_stretch",status.simulation.maximumStretchRatio},
            {"native_contacts",status.simulation.contacts},{"native_reset",status.simulation.reset},
            {"query_count_matches_native",captured.capsules.size()==status.colliders},
            {"wind",{{"direction",wind.direction},{"speed",wind.speedMetersPerSecond},{"time",wind.timeSeconds},
                {"turbulence",wind.turbulenceIntensity},{"length",wind.turbulenceLengthMeters},{"advection",wind.advectionMeters}}}};
        for(const auto& value:attachments)entry["attachments"].push_back(Matrix(value));
        for(const auto& point:native)entry["actual_world_points"].push_back(Vec(point));
        std::vector<Vans::VansHairCollisionCapsule> colliders;
        for(const auto& c:captured.capsules)
        {
            colliders.push_back({c.a,c.b,c.previousA,c.previousB,c.radius});
            entry["capsules"].push_back({{"id",c.colliderIdentity},{"a",Vec(c.a)},{"b",Vec(c.b)},
                {"previous_a",Vec(c.previousA)},{"previous_b",Vec(c.previousB)},{"radius",c.radius}});
        }
        for(unsigned i=0;i<solvers.size();++i)
        {
            if(errors[i].empty() && !solvers[i].Advance(dt,attachments,i%2?std::vector<Vans::VansHairCollisionCapsule>{}:colliders,wind,first,errors[i]))
                entry["replay_errors"][std::to_string(i)]=errors[i];
            maxima[i]=std::max(maxima[i],solvers[i].Diagnostics().maximumStretchRatio);
        }
        float replayError=0;
        for(std::size_t p=0;p<native.size();++p)replayError=std::max(replayError,glm::length(native[p]-solvers[0].Positions()[p]));
        maximumReplayError=std::max(maximumReplayError,replayError);
        entry["production_replay_max_error_m"]=replayError;
        stream<<entry.dump()<<'\n';
        comparisons<<sequence<<','<<stage<<','<<dt<<','<<status.simulation.maximumStretchRatio;
        for(const auto& solver:solvers)comparisons<<','<<solver.Diagnostics().maximumStretchRatio;
        comparisons<<','<<replayError<<'\n';
        if(stage=="fixed60:0" || stage=="fixed60:539")
        {
            std::ofstream(folder/(stage=="fixed60:0"?"collision_first0.json":"collision_worst539.json"))<<entry.dump(2)<<'\n';
            std::cout<<"[HairCollisionReplay] stage="<<stage<<" native="<<status.simulation.maximumStretchRatio
                <<" production="<<solvers[0].Diagnostics().maximumStretchRatio<<" noContacts="<<solvers[1].Diagnostics().maximumStretchRatio
                <<" reference="<<solvers[2].Diagnostics().maximumStretchRatio<<" replayError="<<replayError<<std::endl;
        }
        first=false;previousNative=native;++sequence;
    }
    void Finish()
    {
        stream.flush();comparisons.flush();
        std::ofstream(folder/"collision_replay_summary.json")<<Json({{"records",sequence},{"variant_max_stretch",maxima},
            {"production_replay_max_error_m",maximumReplayError},{"errors",errors}}).dump(2)<<'\n';
    }
};

// The Editor owns the swapchain UI pass. A headless Editor frame still needs
// that pass to finish the presentation layout, even without ImGui draw lists.
class EmptyEditorOverlay final : public VansGraphics::IVansRenderFrameOverlay
{
public:
    explicit EmptyEditorOverlay(VansGraphics::VansRenderNode& node) : node(node) {}
    bool Record(VansGraphics::VansGraphicsDevice& device) override
    {
        auto& backend = static_cast<VansGraphics::VansVKDevice&>(device);
        const auto& inputs = backend.GetCurrentRenderSceneSnapshot().mainCameraCull.Inputs();
        const auto input = std::find_if(inputs.begin(), inputs.end(), [&](const auto& candidate)
        {
            return backend.ResolveCurrentMainCameraCullData(candidate).nodeName == node.m_NodeName;
        });
        VansTests::Check(input != inputs.end(), "Hair draw proxy is absent from the render snapshot");
        VansTests::Check(backend.IsCurrentRenderProxyEnabled(input->proxy), "Hair draw proxy is disabled");
        VansTests::Check(backend.ShouldDrawMainCameraProxy(input->proxy), "Hair draw proxy is culled");
        const auto& model = node.GetPreparedModelData().ModelMatrix;
        const auto& view = static_cast<VansGraphics::VansVKDevice&>(device).GetCurrentRenderViewSnapshot();
        std::cout << "[HairEditorDraw] camera=" << view.position.x << ',' << view.position.y << ',' << view.position.z
            << " model=" << model[3].x << ',' << model[3].y << ',' << model[3].z
            << " skin=" << node.m_VertexDeformationState.HasValidSkeletalSkinningResources() << '\n';
        const auto expectedModel = node.GetTransformMatrix();
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
            VansTests::Check(std::abs(model[c][r] - expectedModel[c][r]) < 1e-4f,
                "Hair draw model transform disagrees with its simulation transform");
        if (node.m_VertexDeformationState.HasValidSkeletalSkinningResources())
        {
            auto& buffer = node.m_VertexDeformationState.gpuBinding->GetCurrentPoseBuffer(backend.GetFrameResourceSlot());
            VansTests::Check(buffer.PersistentMap(), "Hair GPU pose could not be inspected");
            VansTests::Check(std::memcmp(buffer.GetMappedPtr(), &node.m_VertexDeformationState.poseSource->GetBoneSSBO(),
                sizeof(VansGraphics::BoneMatricesSSBO)) == 0, "Hair GPU pose differs from the published simulation pose");
        }
        device.BeginUIRenderPass();
        device.EndUIRenderPass();
        return true;
    }
private:
    VansGraphics::VansRenderNode& node;
};

}

void TestHairPhysicsEditorGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& artifactDirectory, const std::string& scenePath)
{
    using namespace VansGraphics;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;
    const auto root = fixture.Load(projectRoot, scenePath);
    {
        struct TransformLease
        {
            std::uint32_t id = Vans::VansTransformStore::Allocate();
            ~TransformLease() { Vans::VansTransformStore::Release(id); }
        } transform;
        const glm::vec3 center(10000, 10000, 10000);
        Vans::VansTransformStore::Write(transform.id, {center, glm::vec3(0), glm::vec3(1)});
        VansEngine::PhysicsNodeProperties properties;
        properties.enabled = true;
        properties.bodyType = VansEngine::PhysicsBodyType::Dynamic;
        properties.colliderType = VansEngine::PhysicsColliderType::Capsule;
        properties.initialLinearVelocity = glm::vec3(1, 2, 3);
        VansEngine::VansPhysicsNode capsule, trigger, unsupported;
        capsule.Initialize(properties, transform.id);
        properties.bodyType = VansEngine::PhysicsBodyType::Static;
        properties.colliderType = VansEngine::PhysicsColliderType::Sphere;
        properties.isTrigger = true;
        trigger.Initialize(properties, transform.id);
        properties.isTrigger = false;
        properties.colliderType = VansEngine::PhysicsColliderType::Box;
        unsupported.Initialize(properties, transform.id);
        Check(capsule.IsInScene() && trigger.IsInScene() && unsupported.IsInScene(), "Hair collision fixture did not publish native actors");
        const auto snapshot = VansEngine::VansSecondaryMotionCollisions::Capture(center, 3);
        Check(snapshot.capsules.size() == 1 && snapshot.unsupportedShapes == 1 && !snapshot.truncated,
            "Hair collision snapshot did not distinguish capsule, trigger and unsupported shapes");
        Check(glm::length(snapshot.capsules.front().velocityA - glm::vec3(1,2,3)) < 1e-5f &&
            std::abs(glm::length(snapshot.capsules.front().b - snapshot.capsules.front().a) - 2) < 1e-5f,
            "Hair collision snapshot lost native capsule geometry or velocity");
        VansEngine::VansPhysicsNode proxy;
        properties.bodyType = VansEngine::PhysicsBodyType::Kinematic;
        properties.colliderType = VansEngine::PhysicsColliderType::Sphere;
        properties.isTrigger = true;
        properties.secondaryMotionProxy = true;
        proxy.Initialize(properties, transform.id);
        VansEngine::VansCharacterControllerNode controller;
        Check(controller.Initialize({}, transform.id, center), "Hair controller exclusion fixture failed");
        const auto withProxy = VansEngine::VansSecondaryMotionCollisions::Capture(center, 3);
        Check(withProxy.capsules.size() == 2 && withProxy.unsupportedShapes == 1,
            "Hair snapshot must include explicit trigger proxies and exclude locomotion capsules");
        const auto movedCenter = center + glm::vec3(10, 0, 0);
        Vans::VansTransformStore::Write(transform.id, {movedCenter, glm::vec3(0), glm::vec3(1)});
        proxy.SyncActorFromTransform();
        const auto moved = VansEngine::VansSecondaryMotionCollisions::Capture(movedCenter, 2);
        Check(moved.capsules.size() == 1 && glm::length(moved.capsules.front().a - movedCenter) < 1e-4f,
            "Hair snapshot used stale actor pose instead of the query-visible kinematic target");
    }
    VansRenderNode* node = nullptr;
    for (auto* candidate : fixture.scene.GetHairRenderNodes())
        if (candidate && candidate->m_Mesh && !candidate->m_EntityGuid.empty() &&
            (!node || candidate->m_Mesh->GetMeshVertexCount() > node->m_Mesh->GetMeshVertexCount())) node = candidate;
    Check(node != nullptr, "Editor hair fixture project has no hair ModelRenderer");
    const auto entityGuid = node->m_EntityGuid;
    auto data = Vans::VansDefaultHairPhysicsData();
    Vans::VansSerializedValue guides;
    std::string error;
    Check(fixture.api.GenerateHairPhysicsGuides(entityGuid, data, guides, error), error);
    *Vans::FindObjectField(data, "guides") = guides;
    auto weatherWind = fixture.api.GetWindWeatherSettings();
    Check(weatherWind.available, "Weather wind is unavailable to the Hair Editor fixture");
    weatherWind.directionX = 1; weatherWind.directionZ = 0; weatherWind.speedMetersPerSecond = 3;
    Check(fixture.api.ApplyWindWeatherSettings(weatherWind).accepted, "Weather wind edit failed");
    struct TemporaryScene
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
            ("ForestHairEditor_" + Vans::VansAssetGuid::New().ToString() + ".json");
        ~TemporaryScene() { std::error_code ec; std::filesystem::remove(path, ec); }
    } temporary;
    Check(Vans::VansSceneFileStorage::WriteSceneDocument(temporary.path, Vans::SceneJson::parse(root.dump()), error), error);
    const auto lookup = Vans::VansPrefabResolver::FromRepository(fixture.project.GetAssetObjectRepository());
    auto document = Vans::VansSceneDocumentLoader::Load(temporary.path, lookup);
    Check(bool(document), "Hair Editor document failed to load");
    Vans::VansSceneEditService edits(*document.document);
    auto resolved = document.document->CreateSnapshot().Root();
    auto* entities = Vans::FindObjectField(resolved, "entities");
    std::size_t entityIndex = 0;
    while (entityIndex < entities->arrayItems.size() &&
        Vans::ReadSerializedStringField(entities->arrayItems[entityIndex], "id") != entityGuid) ++entityIndex;
    Check(entityIndex < entities->arrayItems.size(), "Hair renderer has no editable source entity");
    auto components = *Vans::FindObjectField(entities->arrayItems[entityIndex], "components");
    const auto originalComponents = components;
    const auto originalCount = components.arrayItems.size();
    const auto existingHair = std::find_if(components.arrayItems.begin(), components.arrayItems.end(), [](const auto& value) {
        return Vans::ReadSerializedStringField(value, "type") == "HairPhysics";
    });
    const bool hasHair = existingHair != components.arrayItems.end();
    // Preserve the scene's existing common component envelope. Hair data has
    // one current schema; it introduces no compatibility metadata or branches.
    auto hairComponent = hasHair ? *existingHair : components.arrayItems.front();
    if (!hasHair)
        Vans::SetSerializedObjectField(hairComponent, "id", Vans::VansSerializedValue::String(Vans::VansAssetGuid::New().ToString()));
    Vans::SetSerializedObjectField(hairComponent, "type", Vans::VansSerializedValue::String("HairPhysics"));
    Vans::SetSerializedObjectField(hairComponent, "enabled", Vans::VansSerializedValue::Bool(true));
    Vans::SetSerializedObjectField(hairComponent, "data", data);
    if (hasHair) *existingHair = std::move(hairComponent);
    else components.arrayItems.push_back(std::move(hairComponent));
    const auto changed = edits.Set({Vans::DocumentPropertySpace::Scene,
        "/entities/" + std::to_string(entityIndex) + "/components"}, components);
    Check(bool(changed), "Hair component edit failed: " + changed.message);
    Check(bool(edits.Undo()), "Hair component Undo failed");
    resolved = document.document->CreateSnapshot().Root();
    Check(Vans::SerializedValuesEqual(*Vans::FindObjectField(
        Vans::FindObjectField(resolved, "entities")->arrayItems[entityIndex], "components"), originalComponents),
        "Undo did not restore the original hair components and parameters");
    Check(bool(edits.Redo()), "Hair component Redo failed");
    for (const auto& diagnostic : document.document->Diagnostics())
        if (diagnostic.severity == Vans::SceneDiagnosticSeverity::Error)
            std::cerr << "[HairEditorDocument] " << diagnostic.propertyPointer << ": " << diagnostic.message << '\n';
    const auto saved = Vans::VansEditorAssetSaveService::Get().SaveSceneAndAssets(
        Vans::VansEditorAssetSaveOperations{}, *document.document, {});
    Check(bool(saved) && !document.document->IsDirty(), "Hair Editor save failed: " + saved.message);
    auto reopened = Vans::VansSceneDocumentLoader::Load(temporary.path, lookup);
    Check(bool(reopened), "Saved Hair component failed to reopen");
    resolved = reopened.document->CreateSnapshot().Root();
    auto editedEntity = Vans::FindObjectField(resolved, "entities")->arrayItems[entityIndex];
    Check(Vans::FindObjectField(editedEntity, "components")->arrayItems.size() == originalCount + (hasHair ? 0 : 1),
        "Hair component did not survive save/reopen");
    const auto& reopenedComponents = Vans::FindObjectField(editedEntity, "components")->arrayItems;
    const auto savedHair = std::find_if(reopenedComponents.begin(), reopenedComponents.end(), [](const auto& value) {
        return Vans::ReadSerializedStringField(value, "type") == "HairPhysics";
    });
    Check(savedHair != reopenedComponents.end() &&
        Vans::SerializedValuesEqual(*Vans::FindObjectField(*savedHair, "data"), data),
        "Hair parameters or generated guides changed during save/reopen");
    Vans::VansLocalTransform sourceWorld;
    Check(fixture.scene.TryGetEntityWorldTransformByGuid(entityGuid, sourceWorld), "Hair fixture world pose unavailable");
    Check(fixture.api.DestroyRuntimeEntity({entityGuid}).destroyed, "Hair Editor rebuild destroy failed");
    Vans::EditorAPI::RuntimeSceneEntitiesCreateRequest create;
    // 与厘米制角色挂接相同：父级 0.01、发片局部 100，最终世界尺寸仍为原来的米制大小。
    // 若 SceneAssembly 在解析父级之前建立约束，预览会报 scale changed 而停止。
    using Value = Vans::VansSerializedValue;
    const auto parentGuid = Vans::VansAssetGuid::New().ToString();
    auto& childComponents = *Vans::FindObjectField(editedEntity, "components");
    auto transform = std::find_if(childComponents.arrayItems.begin(), childComponents.arrayItems.end(),
        [](const Value& c) { return Vans::ReadSerializedStringField(c, "type") == "Transform"; });
    Check(transform != childComponents.arrayItems.end(), "Hair fixture transform missing");
    auto parentTransform = *transform;
    Vans::SetSerializedObjectField(parentTransform, "id", Value::String(Vans::VansAssetGuid::New().ToString()));
    auto& parentData = *Vans::FindObjectField(parentTransform, "data");
    // The source may already be bone-parented with a centimetre local scale.
    // Preserve its resolved world pose when building the independent scale fixture.
    Vans::SetSerializedObjectField(parentData, "position", Value::Array({Value::Float(sourceWorld.position.x),
        Value::Float(sourceWorld.position.y), Value::Float(sourceWorld.position.z)}));
    Vans::SetSerializedObjectField(parentData, "rotation", Value::Array({Value::Float(sourceWorld.rotation.x),
        Value::Float(sourceWorld.rotation.y), Value::Float(sourceWorld.rotation.z), Value::Float(sourceWorld.rotation.w)}));
    Vans::SetSerializedObjectField(parentData, "scale", Value::Array({Value::Float(sourceWorld.scale.x * .01),
        Value::Float(sourceWorld.scale.y * .01), Value::Float(sourceWorld.scale.z * .01)}));
    Value parent = Value::Object({});
    Vans::SetSerializedObjectField(parent, "id", Value::String(parentGuid));
    Vans::SetSerializedObjectField(parent, "name", Value::String("Hair scale contract parent"));
    Vans::SetSerializedObjectField(parent, "parent", Value{});
    Vans::SetSerializedObjectField(parent, "components", Value::Array({parentTransform}));
    auto& childData = *Vans::FindObjectField(*transform, "data");
    Vans::SetSerializedObjectField(childData, "position", Value::Array({Value::Float(0), Value::Float(0), Value::Float(0)}));
    Vans::SetSerializedObjectField(childData, "rotation", Value::Array({Value::Float(0), Value::Float(0), Value::Float(0), Value::Float(1)}));
    Vans::SetSerializedObjectField(childData, "scale", Value::Array({Value::Float(100), Value::Float(100), Value::Float(100)}));
    Value parentReference = Value::Object({});
    Vans::SetSerializedObjectField(parentReference, "kind", Value::String("entity"));
    Vans::SetSerializedObjectField(parentReference, "entityGuid", Value::String(parentGuid));
    Vans::SetSerializedObjectField(editedEntity, "parent", std::move(parentReference));
    create.sceneEntities.push_back(std::move(parent));
    create.sceneEntities.push_back(editedEntity);
    const auto created = fixture.api.CreateRuntimeSceneEntities(create);
    Check(created.created, "Hair Editor rebuild failed: " + created.message);
    auto* object = fixture.scene.FindObjectByGuid(entityGuid);
    node = object ? object->GetComponent<VansScriptRenderComponent>()->m_RenderNode : nullptr;
    Check(node != nullptr, "Rebuilt Hair renderer is missing");
    const auto expectedWorld = sourceWorld.ToMatrix();
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        Check(std::abs(node->GetTransformMatrix()[c][r] - expectedWorld[c][r]) < .001f,
            "Hair rebuild scale fixture changed the resolved source world pose");
    const auto& hairNodes = fixture.scene.GetHairRenderNodes();
    Check(std::find(hairNodes.begin(), hairNodes.end(), node) != hairNodes.end(), "Rebuilt Hair renderer is absent from the hair draw list");
    const auto sourceDeformation = node->m_VertexDeformationState;
    Vans::VansSceneHairPhysicsConfig config;
    Check(Vans::VansReadHairPhysicsData(data, config, error), error);
    // Use deliberate wind so a nearly vertical hairstyle still exercises a
    // measurable dynamic displacement, independent of the project's pose.
    Check(fixture.api.GetHairPhysicsStatus(entityGuid).configured,
        "Scene assembly did not publish the authored HairPhysics component");
    glm::vec3 center(0);
    std::size_t pointCount = 0;
    for (const auto& guide : config.guides) for (const auto& p : guide.points) { center += p; ++pointCount; }
    center /= static_cast<float>(pointCount);
    float radius = 0.1f;
    for (const auto& guide : config.guides) for (const auto& p : guide.points) radius = std::max(radius, glm::length(p - center));
    radius *= sourceWorld.scale.x;
    const auto target = glm::vec3(node->GetTransformMatrix() * glm::vec4(center, 1));
    fixture.camera.DetachTransformPreservingPose();
    auto cameraView = fixture.camera.CaptureView();
    cameraView.pose.position = target + glm::vec3(0, 0, radius * 3.5f);
    cameraView.pose.rotationDegrees = glm::vec3(0, -90, 0);
    cameraView.lens.fieldOfView = 45;
    cameraView.lens.nearClip = 0.01f;
    fixture.camera.ApplyView(cameraView);
    glm::vec3 projectedTarget;
    Check(fixture.camera.ProjectWorldToViewport(target, projectedTarget), "Hair capture target is outside the camera");
    std::cout << "[HairEditorCamera] target=" << target.x << ',' << target.y << ',' << target.z
        << " radius=" << radius << " camera=" << cameraView.pose.position.x << ','
        << cameraView.pose.position.y << ',' << cameraView.pose.position.z << std::endl;
    const auto renderFrame = [&]()
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Check(fixture.renderer.BeginFrame(fixture.camera), "Hair Editor render frame preparation failed");
        const auto submitted = fixture.renderer.SubmitFrame(std::make_unique<EmptyEditorOverlay>(*node));
        Check(bool(submitted) && fixture.renderer.WaitForIdle(), "Hair Editor frame submission failed");
        const auto outcome = fixture.renderer.GetFrameOutcome(submitted.frameId);
        Check(outcome && outcome->status == VansRenderFrameStatus::PresentQueued,
            "Hair Editor frame did not reach presentation");
    };
    // Publish initial render-proxy mutations before inspecting prepared CPU
    // frames independently. Discarding the first packet would lose creates.
    renderFrame();
    if (!artifactDirectory.empty()) Check(fixture.renderer.ExecuteRenderThreadTransaction(
        std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::path(artifactDirectory) / "hair_source.ppm")), "Source frame capture failed");
    Check(fixture.api.SetHairPhysicsPreview(entityGuid, true, true, error), error);
    renderFrame();
    if (!artifactDirectory.empty()) Check(fixture.renderer.ExecuteRenderThreadTransaction(
        std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::path(artifactDirectory) / "hair_rest.ppm")), "Rest frame capture failed");
    VansRenderFramePreparationContext context;
    context.view.viewportWidth = 1280;
    context.view.viewportHeight = 720;
    context.timing.deltaSeconds = 0.0;
    context.timing.renderDeltaSeconds = 1.0 / 60.0;
    BoneMatricesSSBO initial;
    for (int frame = 0; frame < 90; ++frame)
    {
        if (frame == 45)
        {
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            weatherWind.directionX = -1;
            Check(fixture.api.ApplyWindWeatherSettings(weatherWind).accepted, "Live weather wind reversal failed");
        }
        VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
        context.frameId = VansRenderFrameId(frame + 1);
        const auto prepared = PrepareHairFrame(fixture.scene,context);
        Check(prepared && prepared->scene.sceneReady, "Editor hair frame preparation failed");
        Check(prepared->scene.wind.speedMetersPerSecond == 3 &&
            prepared->scene.wind.direction[0] == (frame < 45 ? 1.f : -1.f),
            "Hair preview and vegetation frame do not share the current weather wind");
        Check(node->m_VertexDeformationState.poseSource != sourceDeformation.poseSource,
            "Hair preview never acquired its per-instance deformation binding");
        if (frame == 0) initial = node->m_VertexDeformationState.poseSource->GetBoneSSBO();
    }
    const auto status = fixture.api.GetHairPhysicsStatus(entityGuid);
    Check(status.configured && status.preview && status.simulating && status.steps > 0 && status.diagnostic.empty(),
        "Hair preview failed to advance: " + status.diagnostic);
    const auto& pose = node->m_VertexDeformationState.poseSource->GetBoneSSBO();
    float displacement = 0;
    for (std::uint32_t i = 0; i < status.segments; ++i)
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        {
            Check(std::isfinite(pose.boneMatrices[i][c][r]), "Hair published nonfinite skin matrices");
            displacement = std::max(displacement, std::abs(pose.boneMatrices[i][c][r] - initial.boneMatrices[i][c][r]));
        }
    Check(displacement > 0.0001f, "Hair wind preview did not change the actual deformation pose");
    renderFrame();
    if (!artifactDirectory.empty()) Check(fixture.renderer.ExecuteRenderThreadTransaction(
        std::make_unique<VansTests::CaptureEditorFrame>(std::filesystem::path(artifactDirectory) / "hair_wind.ppm")), "Wind frame capture failed");
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto& world = *fixture.scene.GetRuntimeWorld();
    const auto owner = world.Entities().FindByGuid(entityGuid);
    const auto component = world.FindComponentOwnedBy(owner, Vans::VansRuntimeComponentType_HairPhysics);
    world.Commands().SetComponentEnabled(component, false);
    world.CommitCommands(Vans::VansRuntimeCommandCommitPoint::RuntimeFrame);
    VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
    PrepareHairFrame(fixture.scene,context);
    Check(!fixture.api.GetHairPhysicsStatus(entityGuid).simulating && node->m_VertexDeformationState.poseSource == sourceDeformation.poseSource,
        "Disabling HairPhysics did not restore the source binding");
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    world.Commands().SetComponentEnabled(component, true);
    world.CommitCommands(Vans::VansRuntimeCommandCommitPoint::RuntimeFrame);
    Check(fixture.api.SetHairPhysicsPreview(entityGuid, false, false, error), error);
    VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
    PrepareHairFrame(fixture.scene,context);
    Check(node->m_VertexDeformationState.poseSource == sourceDeformation.poseSource &&
        node->m_VertexDeformationState.gpuBinding == sourceDeformation.gpuBinding, "Stopping hair preview did not restore source skinning");
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto invalid = config;
    invalid.guides.front().points[1] = invalid.guides.front().points[0];
    Check(!fixture.scene.ConfigureHairPhysics(entityGuid, invalid, error), "Invalid guide edit was accepted");
    Check(fixture.api.GetHairPhysicsStatus(entityGuid).configured, "Invalid guide edit destroyed the previous binding");
    Check(fixture.api.SetHairPhysicsPreview(entityGuid, true, true, error), error);
    VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
    const auto resetFrame = PrepareHairFrame(fixture.scene,context);
    bool resetHistory = false;
    for (const auto& animation : resetFrame->scene.animations) resetHistory |= animation.resetHistory;
    Check(resetHistory, "Hair reset did not invalidate deformation history in the immutable frame");
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    for (int frame = 0; frame < 3; ++frame) renderFrame();
    auto cleared = config;
    cleared.guides.clear();
    Check(fixture.scene.ConfigureHairPhysics(entityGuid, cleared, error), error);
    Check(!fixture.api.GetHairPhysicsStatus(entityGuid).configured, "Hair removal retained its simulation binding");
    renderFrame(); // The surviving renderer must not reference the released pose buffers.
    Check(fixture.scene.ConfigureHairPhysics(entityGuid, config, error), error);
    Check(fixture.api.SetHairPhysicsPreview(entityGuid, true, true, error), error);
    renderFrame();
    Check(fixture.api.DestroyRuntimeEntity({entityGuid}).destroyed, "Active Hair component removal failed");
    Check(!fixture.api.GetHairPhysicsStatus(entityGuid).configured, "Hair removal retained its simulation binding");
    std::cout << "HAIR_PHYSICS_EDITOR_PASS entity=" << entityGuid << " guides=" << status.guides
        << " segments=" << status.segments << " matrix_delta=" << displacement
        << " preview=start_stop_reset invalid_edit=atomic source_skinning=restored"
        << " authoring=undo_redo_save_reopen runtime=rebuild_disable_enable_remove physx=capsule_velocity_trigger_filter presented_frames=8\n";
}

// 简单场景复用生产 Survival 骨架和发片，通过既有预览接口驱动动作与变换。
void TestHairPhysicsFollowGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;
    const auto root = fixture.Load(projectRoot, scenePath);
    const auto entity = [&](const char* name) -> const nlohmann::json& {
        for (const auto& value : root.at("entities")) if (value.at("name") == name) return value;
        throw std::runtime_error(std::string("Acceptance entity missing: ") + name);
    };
    const auto component = [](const nlohmann::json& value, const char* type) -> const nlohmann::json& {
        for (const auto& c : value.at("components")) if (c.at("type") == type) return c;
        throw std::runtime_error(std::string("Acceptance component missing: ") + type);
    };
    const auto& character = entity("SurvivalCharacter");
    const auto& hair = entity("HairCardObject_TestV2");
    const auto& animation = component(character, "Animation");
    const std::string characterGuid = character.at("id"), hairGuid = hair.at("id");
    auto* actor = fixture.scene.FindObjectByGuid(characterGuid);
    auto* animationNode = actor->GetComponent<VansScriptAnimationComponent>()->m_AnimNode;
    auto* node = fixture.scene.FindObjectByGuid(hairGuid)->GetComponent<VansScriptRenderComponent>()->m_RenderNode;
    Check(animationNode && node, "Acceptance runtime assembly missing");
    std::string error;
    Vans::VansSceneHairPhysicsConfig config;
    auto hairData = Vans::DecodeSerializedValueJson(component(hair, "HairPhysics").at("data"));
    Check(Vans::VansReadHairPhysicsData(hairData, config, error), error);
    Check(config.guides.size() == 24 && config.collideWithPhysics, "Unexpected acceptance hair setup");
    Vans::VansLocalTransform characterRest, hairLocal;
    Check(fixture.scene.TryGetEntityLocalTransformByGuid(characterGuid, characterRest) &&
        fixture.scene.TryGetEntityLocalTransformByGuid(hairGuid, hairLocal), "Acceptance local poses unavailable");
    AnimationPreviewCreateRequest request;
    request.targetKind = AnimationPreviewTargetKind::SceneAnimationComponent;
    request.entityGuid = characterGuid;
    request.animationComponentGuid = animation.at("id");
    request.animatorAssetGuid = animation.at("data").at("retarget").at("source_animator").at("guid");
    const auto created = fixture.api.CreateAnimationPreview(request);
    Check(created.success, "Survival animation preview: " + created.message);
    struct PreviewLease { EngineAPIImpl& api; std::uint64_t id; ~PreviewLease() { api.DestroyAnimationPreview(id); } } preview{fixture.api, created.sessionId};
    AnimationPreviewPlaybackRequest playback;
    playback.sessionId = preview.id;
    Check(fixture.api.SetAnimationPreviewPlayback(playback), "Animation preview playback failed");
    Check(fixture.api.SwitchAnimationPreviewGraphSet({preview.id,"graph-set-default"}),
        "Current Leon default graph preview could not be selected");
    Check(animationNode->UsesRetargetSource(),"Follow preview selected the target graph instead of its Leon source");
    const auto leonCases=CurrentLeonBaseCases(fixture,root,characterGuid);
    ApplyCurrentLeonBase(*animationNode,leonCases,"Base_Idle",0,1,true,1);
    Check(fixture.api.SetHairPhysicsPreview(hairGuid, true, true, error), error);
    fixture.camera.DetachTransformPreservingPose();
    auto view = fixture.camera.CaptureView();
    view.pose.position = glm::vec3(0, 1.55f, 2.2f);
    view.pose.rotationDegrees = glm::vec3(0, -90, 0);
    view.lens.fieldOfView = 38;
    view.lens.nearClip = .1f;
    fixture.camera.ApplyView(view);
    const auto render = [&]() {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        Check(fixture.renderer.BeginFrame(fixture.camera), "Acceptance render preparation failed");
        const auto ticket = fixture.renderer.SubmitFrame(std::make_unique<EmptyEditorOverlay>(*node));
        Check(bool(ticket) && fixture.renderer.WaitForIdle(), "Acceptance render submission failed");
        const auto outcome = fixture.renderer.GetFrameOutcome(ticket.frameId);
        Check(outcome && outcome->status == VansRenderFrameStatus::PresentQueued, "Acceptance frame not presented");
    };
    render(); // 先发布绘制代理，再以固定时间步独立推进测试。
    const auto artifacts = std::filesystem::path(artifactDirectory);
    std::filesystem::create_directories(artifacts);
    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
        artifacts / "attached_rest.ppm")), "Acceptance rest image capture failed");
    std::ofstream csv(artifacts / "measurements.csv");
    csv << "phase,frame,root_error_m,attachment_error_m,stretch,contacts,colliders,head_y\n";
    float maximumRootError = 0, maximumAttachmentError = 0, maximumStretch = 1;
    float minimumHead = 100, maximumHead = -100;
    std::uint64_t contacts = 0;
    std::uint32_t frameId = 0;
    BoneMatricesSSBO calmPose;
    float windDelta = 0;
    const auto parameter = [&](const char* name, float value) {
        AnimationPreviewParameterValue p;
        p.sessionId = preview.id; p.name = name; p.floatValue = value;
        Check(fixture.api.SetAnimationPreviewParameter(p), std::string("Preview parameter rejected: ") + name);
    };
    for (int phase = 0; phase < 7; ++phase)
    {
        const char* names[] = {"idle", "move_turn", "crouch", "stand", "calm", "wind", "teleport"};
        const auto name = names[phase];
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        if (phase == 0 || phase == 5)
        {
            auto wind = fixture.api.GetWindWeatherSettings();
            wind.directionX = 1; wind.directionZ = 0; wind.speedMetersPerSecond = phase == 0 ? 0.f : 2.5f;
            Check(fixture.api.ApplyWindWeatherSettings(wind).accepted, "Follow fixture weather wind edit failed");
            Check(fixture.api.SetHairPhysicsPreview(hairGuid, true, phase == 0, error), error);
        }
        if (phase == 1) parameter("Speed", 1.8f);
        if (phase == 2 || phase == 3)
        {
            parameter("Speed", 0);
        }
        if(phase>0 && phase<4)
            Check(animationNode->SavePoseSnapshot("LeonBasePrevious","layer-base"),"Leon production transition snapshot failed");
        // 暂停动画，隔离风力参数对形变的影响。
        if (phase == 4) { playback.playing = false; Check(fixture.api.SetAnimationPreviewPlayback(playback), "Preview pause failed"); }
        for (int frame = 0; frame < 180; ++frame)
        {
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            auto transform = characterRest;
            if (phase == 1)
            {
                const float t = float(frame) / 179;
                transform.position.x += .4f * std::sin(t * 6.2831853f);
                transform.rotation = glm::angleAxis(.6f * std::sin(t * 6.2831853f), glm::vec3(0,1,0)) * characterRest.rotation;
            }
            if (phase == 6) transform.position.x += 2.0f;
            Check(fixture.scene.SetEntityLocalTransformByGuid(characterGuid, transform), "Character motion edit failed");
            if(phase<4)
            {
                const char* clip=phase==1?"Base_WalkF":phase==2?"Base_CrouchStart":phase==3?"Base_CrouchEnd":"Base_Idle";
                ApplyCurrentLeonBase(*animationNode,leonCases,clip,float(frame+1)/60,phase+1,phase<2,
                    phase==0?1.f:std::min(1.f,float(frame+1)/15));
            }
            fixture.api.TickAnimationPreview(preview.id, 1.0f / 60);
            if(phase==0 && frame==0)ObserveFollowRetargetLocalPose(*animationNode);
            if(frame==0 || frame==179)
            {
                const auto* targetController=animationNode->GetController();
                const auto* sourceController=animationNode->GetRetargetSourceController();
                std::cout<<"[HairFollowPoseOwner] phase="<<name<<" frame="<<frame
                    <<" source="<<animationNode->UsesRetargetSource()<<" graph="<<animationNode->GetActiveGraphSetId()
                    <<" target_case="<<targetController->GetInt("LeonBaseA")
                    <<" source_case="<<sourceController->GetInt("LeonBaseA")
                    <<" target_time="<<targetController->GetFloat("LeonBaseTimeA")
                    <<" source_time="<<sourceController->GetFloat("LeonBaseTimeA")
                    <<" playback="<<int(sourceController->GetPlaybackState())
                    <<" pose_revision="<<animationNode->GetFinalPoseView().revision<<std::endl;
            }
            VansRenderFramePreparationContext context;
            context.frameId = VansRenderFrameId(++frameId);
            context.view.viewportWidth = context.view.viewportHeight = 512;
            context.timing.renderDeltaSeconds = 1.0 / 60;
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
            Check(bool(PrepareHairFrame(fixture.scene,context)), "Acceptance simulation preparation failed");
            const auto status = fixture.api.GetHairPhysicsStatus(hairGuid);
            Check(status.simulating && status.diagnostic.empty() && status.droppedSeconds == 0 && !status.colliderBudgetExceeded,
                "Acceptance simulation failed: " + status.diagnostic);
            const auto finalPose = animationNode->GetFinalPoseView();
            Check(finalPose.IsValid(), "Animated final pose unavailable");
            const auto headIndex = finalPose.skeleton->FindBoneIndex("head");
            Check(headIndex >= 0 && headIndex < static_cast<int>(finalPose.modelTransforms->size()), "Animated head pose unavailable");
            const auto head = (*finalPose.modelTransforms)[headIndex];
            const auto expected = transform.ToMatrix() * head * hairLocal.ToMatrix();
            const auto actual = node->GetTransformMatrix();
            float attachmentError = 0, rootError = 0;
            const auto& pose = node->m_VertexDeformationState.poseSource->GetBoneSSBO();
            std::size_t segment = 0;
            for (const auto& guide : config.guides)
            {
                const glm::vec4 point(guide.points.front(), 1);
                attachmentError = std::max(attachmentError, glm::length(glm::vec3(actual * point - expected * point)));
                rootError = std::max(rootError, glm::length(glm::vec3(actual * pose.boneMatrices[segment] * point - actual * point)));
                segment += guide.points.size() - 1;
            }
            maximumRootError = std::max(maximumRootError, rootError);
            maximumAttachmentError = std::max(maximumAttachmentError, attachmentError);
            maximumStretch = std::max(maximumStretch, status.maximumStretchRatio);
            contacts += status.contacts;
            const auto headY = (transform.ToMatrix() * head)[3].y;
            minimumHead = std::min(minimumHead, headY); maximumHead = std::max(maximumHead, headY);
            csv << name << ',' << frame << ',' << rootError << ',' << attachmentError << ','
                << status.maximumStretchRatio << ',' << status.contacts << ',' << status.colliders << ',' << headY << '\n';
            Check(rootError < .0005f && attachmentError < .0005f, "Hair root/attachment drift exceeded 0.5 mm");
            Check(status.maximumStretchRatio < 1.15f, "Hair stretched more than 15 percent during acceptance");
            if (phase == 4 && frame == 179) calmPose = pose;
            if (phase == 5 && frame == 179)
                for (std::size_t i = 0; i < segment; ++i)
                    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                        windDelta = std::max(windDelta, std::abs(pose.boneMatrices[i][c][r] - calmPose.boneMatrices[i][c][r]));
            if (frame == 60 || frame == 179)
            {
                view.pose.position.x = phase == 6 ? 2.0f : 0;
                fixture.camera.ApplyView(view);
                render();
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                    artifacts / (std::string(name) + "_" + std::to_string(frame) + ".ppm"))), "Acceptance image capture failed");
                if (frame == 179)
                {
                    auto front = view;
                    front.pose.position = glm::vec3(view.pose.position.x, headY + .07f, -1.2f);
                    front.pose.rotationDegrees = glm::vec3(0, 90, 0);
                    fixture.camera.ApplyView(front);
                    render();
                    Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                        artifacts / (std::string(name) + "_front.ppm"))), "Acceptance front image capture failed");
                    fixture.camera.ApplyView(view);
                }
            }
        }
    }
    Check(contacts > 0, "Acceptance did not exercise body collision");
    Check(maximumHead - minimumHead > .15f, "Acceptance did not exercise stance height");
    Check(windDelta > .001f, "Acceptance did not exercise wind response");
    std::ofstream summary(artifacts / "summary.json");
    summary << nlohmann::json({{"frames", frameId}, {"rootErrorMetres", maximumRootError},
        {"attachmentErrorMetres", maximumAttachmentError}, {"maximumStretchRatio", maximumStretch},
        {"contacts", contacts}, {"headTravelMetres", maximumHead - minimumHead}, {"windMatrixDelta", windDelta}}).dump(2);
    Check(bool(csv) && bool(summary), "Acceptance measurements could not be written");
    std::cout << "HAIR_PHYSICS_FOLLOW_PASS frames=" << frameId << " root_error=" << maximumRootError
        << " attachment_error=" << maximumAttachmentError << " stretch=" << maximumStretch
        << " head_travel=" << maximumHead - minimumHead << " wind_delta=" << windDelta << '\n';
}


// Play 模式回归：输入意图经过真实 locomotion/CCT，PhysX 以独立固定步推进。
// 静止头部排除角色运动，比较稳态偏转与真实湍流持续运动；读取生产蒙皮与实际图像。
void TestHairPhysicsAerodynamicsGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory)
{
    using namespace VansGraphics;using namespace Vans::EditorAPI;using VansTests::Check;
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;const auto root=fixture.Load(projectRoot,scenePath,false);
    std::string hairGuid,actorGuid,error;Vans::VansSceneHairPhysicsConfig config;
    for(const auto& e:root.at("entities"))if(e.at("name")=="SurvivalCharacter")actorGuid=e.at("id");
    for(const auto& e:root.at("entities"))if(e.at("name")=="HairCardObject_TestV2")
    {
        hairGuid=e.at("id");for(const auto& c:e.at("components"))if(c.at("type")=="HairPhysics")
            Check(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(c.at("data")),config,error),error);
    }
    Check(config.guides.size()==24,"Aerodynamics fixture requires the actual 24 Survival guides");
    auto* animation=fixture.scene.FindObjectByGuid(actorGuid)->GetComponent<VansScriptAnimationComponent>()->m_AnimNode;
    ActivateCurrentLeonGraph(*animation);
    const auto leonCases=CurrentLeonBaseCases(fixture,root,actorGuid);
    ApplyCurrentLeonBase(*animation,leonCases,"Base_Idle",0,1,true,1);
    auto* node=fixture.scene.FindObjectByGuid(hairGuid)->GetComponent<VansScriptRenderComponent>()->m_RenderNode;
    Check(node,"Missing actual hair render node");fixture.camera.DetachTransformPreservingPose();
    const auto artifacts=std::filesystem::path(artifactDirectory);Check(!std::filesystem::exists(artifacts),"Use a fresh aerodynamic evidence folder");
    std::filesystem::create_directories(artifacts);std::ofstream csv(artifacts/"tips.csv");
    csv<<"case,frame,time,guide,x,y,z,stretch,root_error_m\n";
    const auto render=[&]() {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        const auto point=glm::vec3(node->GetTransformMatrix()*glm::vec4(config.guides.front().points.front(),1));
        auto view=fixture.camera.CaptureView();view.pose.position=point+glm::vec3(0,-.05f,-1.2f);
        view.pose.rotationDegrees={0,90,0};view.lens.fieldOfView=38;view.lens.nearClip=.1f;fixture.camera.ApplyView(view);
        Check(fixture.renderer.BeginFrame(fixture.camera),"Aerodynamics render prepare failed");
        const auto ticket=fixture.renderer.SubmitFrame(std::make_unique<EmptyEditorOverlay>(*node));
        Check(bool(ticket)&&fixture.renderer.WaitForIdle(),"Aerodynamics render failed");
    };
    Check(fixture.api.SetHairPhysicsPreview(hairGuid,true,true,error),error);render();
    struct Case {const char* name;float speed,turbulence;};
    const Case cases[]{{"calm",0,.25f},{"laminar",2.5f,0},{"turbulent",2.5f,.25f},{"strong",8,.25f}};
    nlohmann::json result;result["cases"]=nlohmann::json::array();std::uint64_t frameId=0;
    float laminarRms=0,turbulentRms=0;
    for(const auto& scenario:cases)
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);auto wind=fixture.api.GetWindWeatherSettings();
        wind.directionX=.35f;wind.directionZ=.94f;wind.speedMetersPerSecond=scenario.speed;
        wind.turbulenceIntensity=scenario.turbulence;wind.turbulenceLengthMeters=.5f;
        Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Aerodynamic weather edit failed");
        const auto readback=fixture.api.GetWindWeatherSettings();
        Check(readback.turbulenceIntensity==scenario.turbulence&&readback.turbulenceLengthMeters==.5f,"Wind API lost turbulence controls");
        auto invalid=readback;invalid.turbulenceIntensity=-1;
        Check(!fixture.api.ApplyWindWeatherSettings(invalid).accepted&&fixture.api.GetWindWeatherSettings().turbulenceIntensity==scenario.turbulence,
            "Invalid weather edit changed current turbulent flow");
        Check(fixture.api.SetHairPhysicsPreview(hairGuid,true,true,error),error);
        std::vector<glm::dvec3> sum(config.guides.size(),glm::dvec3(0)),squares(sum);unsigned samples=0;
        float maxStretch=1,maxRootError=0;
        for(unsigned frame=0;frame<480;++frame)
        {
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);VansRenderFramePreparationContext context;
            context.frameId=VansRenderFrameId(++frameId);context.view.viewportWidth=context.view.viewportHeight=512;
            context.timing.deltaSeconds=0;context.timing.renderDeltaSeconds=1./60;
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
            Check(bool(PrepareHairFrame(fixture.scene,context)),"Aerodynamic preview preparation failed");
            const auto status=fixture.scene.GetHairPhysicsStatus(hairGuid);
            Check(status.simulating&&status.diagnostic.empty()&&status.simulation.droppedSeconds==0&&
                (frame==0||!status.simulation.reset),"Aerodynamic preview reset or failed");
            maxStretch=std::max(maxStretch,status.simulation.maximumStretchRatio);
            const auto& pose=node->m_VertexDeformationState.poseSource->GetBoneSSBO();std::size_t segment=0,g=0;
            for(const auto& guide:config.guides)
            {
                const auto world=node->GetTransformMatrix();const glm::vec4 rootPoint(guide.points.front(),1);
                const float rootError=glm::length(glm::vec3(world*pose.boneMatrices[segment]*rootPoint-world*rootPoint));
                maxRootError=std::max(maxRootError,rootError);segment+=guide.points.size()-1;
                const glm::dvec3 tip(world*pose.boneMatrices[segment-1]*glm::vec4(guide.points.back(),1));
                csv<<scenario.name<<','<<frame<<','<<float(frame+1)/60<<','<<g<<','<<tip.x<<','<<tip.y<<','<<tip.z<<','
                    <<status.simulation.maximumStretchRatio<<','<<rootError<<'\n';
                if(frame>=240){sum[g]+=tip;squares[g]+=tip*tip;}++g;
            }
            if(frame>=240)++samples;
            if(frame>=360&&frame%6==0)
            {
                render();Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                    artifacts/(std::string(scenario.name)+"_"+std::to_string(frame)+".ppm"))),"Aerodynamic capture failed");
            }
        }
        double variance=0;
        for(std::size_t g=0;g<sum.size();++g){const auto mean=sum[g]/double(samples);
            const auto v=glm::max(squares[g]/double(samples)-mean*mean,glm::dvec3(0));variance+=v.x+v.y+v.z;}
        const float rms=float(std::sqrt(variance/sum.size()));
        Check(maxRootError<.0005f&&maxStretch<1.15f,"Aerodynamic preview lost attachment or length constraints");
        if(std::string(scenario.name)=="laminar")laminarRms=rms;
        if(std::string(scenario.name)=="turbulent")turbulentRms=rms;
        result["cases"].push_back({{"name",scenario.name},{"speed_mps",scenario.speed},{"turbulence",scenario.turbulence},
            {"tip_rms_m",rms},{"maximum_stretch",maxStretch},{"maximum_root_error_m",maxRootError}});
        std::ofstream(artifacts/"summary.json")<<result.dump(2)<<'\n';
        std::cout<<"[HairAerodynamicGPU] case="<<scenario.name<<" tip_rms_m="<<rms<<" stretch="<<maxStretch<<std::endl;
    }
    Check(turbulentRms>laminarRms*2&&turbulentRms>.00002f,"Actual hair did not sustain turbulent motion above steady-flow control");
    result["passed"]=true;result["frames"]=1920;result["static_head"]=true;result["actual_gpu_pose_verified"]=true;
    std::ofstream(artifacts/"summary.json")<<result.dump(2)<<'\n';
    std::cout<<"HAIR_PHYSICS_AERODYNAMICS_GPU_PASS frames=1920 staticHead=1 weatherCases=4\n";
}

void TestHairPhysicsMovementGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture=*fixtureOwner;
    const auto root = fixture.Load(projectRoot, scenePath, false, RuntimeSceneLoadMode::Runtime);
    std::string actorGuid, hairGuid;
    nlohmann::json hairAuthorData;
    Vans::VansSceneHairPhysicsConfig config;
    std::string error;
    for (const auto& e : root.at("entities"))
    {
        if (e.at("name") == "SurvivalCharacter") actorGuid = e.at("id");
        if (e.at("name") == "HairCardObject_TestV2")
        {
            hairGuid = e.at("id");
            for (const auto& c : e.at("components")) if (c.at("type") == "HairPhysics")
            {
                hairAuthorData=c.at("data");
                Check(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(hairAuthorData), config, error), error);
            }
        }
    }
    auto* actor = fixture.scene.FindObjectByGuid(actorGuid);
    auto* controller = actor->GetComponent<VansScriptCharacterControllerComponent>()->m_ControllerNode;
    auto* animation = actor->GetComponent<VansScriptAnimationComponent>()->m_AnimNode;
    auto* node = fixture.scene.FindObjectByGuid(hairGuid)->GetComponent<VansScriptRenderComponent>()->m_RenderNode;
    Check(controller && animation && node, "Movement fixture needs actual Survival CCT, animation and hair");
    ActivateCurrentLeonGraph(*animation);
    const auto leonCases=CurrentLeonBaseCases(fixture,root,actorGuid);
    std::string activeLeonClip;float leonClipTime=0,leonFadeTime=0;int leonEpoch=0;
    fixture.camera.DetachTransformPreservingPose();
    const auto artifacts = std::filesystem::path(artifactDirectory);
    std::filesystem::create_directories(artifacts);
    auto replay=std::make_unique<HairMovementReplay>(*node,config,hairAuthorData,artifacts);
    std::ofstream csv(artifacts / "movement.csv");
    csv << "scenario,frame,time,dt,actor_x,actor_y,actor_z,stretch,relative_tip_step_m,contacts,reset\n";
    float time = 0, maximumStretch = 1, maximumStep = 0, maximumRootError = 0, travel = 0, maximumNormalizedStep = 0, settledNormalizedStep = 0;
    int totalFrames = 0;
    auto previousPosition = Vans::VansTransformStore::Read(controller->GetTransformID()).m_Position;
    double physicsTime = 0;
    std::vector<glm::vec3> previousTips;
    const auto render = [&](const char* stage) {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        const auto position = glm::vec3(node->GetTransformMatrix() * glm::vec4(config.guides.front().points.front(),1));
        auto view = fixture.camera.CaptureView();
        view.pose.position = position + glm::vec3(0, -.05f, -1.2f);
        view.pose.rotationDegrees = glm::vec3(0,90,0);
        view.lens.fieldOfView = 38; view.lens.nearClip = .1f;
        fixture.camera.ApplyView(view);
        Check(fixture.renderer.BeginFrame(fixture.camera), "Movement render begin failed");
        const auto ticket = fixture.renderer.SubmitFrame(std::make_unique<EmptyEditorOverlay>(*node));
        Check(bool(ticket) && fixture.renderer.WaitForIdle(), "Movement render failed");
        replay->Record(stage,static_cast<float>(VansTimer::GetDeltaTime()),device.GetCurrentRenderSceneSnapshot().wind,
            fixture.scene.GetHairPhysicsStatus(hairGuid));
    };
    render("render_initial");
    for (int scenario = 0; scenario < 4; ++scenario)
    {
        time = 0; physicsTime = 0; previousTips.clear();
        const std::string scenarioName = scenario == 0 ? "fixed60" : scenario == 1 ? "variable" :
            scenario == 2 ? "fixed14" : "fixed10";
        const int frameCount = scenario == 0 ? 720 : scenario == 1 ? 600 : scenario == 2 ? 168 : 120;
        for (int frame = 0; frame < frameCount; ++frame)
        {
            VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
            const float rates[] = {1.f/120, 1.f/45, 1.f/60, 1.f/24};
            const float dt = scenario == 2 ? 1.f/14 : scenario == 3 ? 1.f/10 :
                (scenario == 0 || frame < 240 ? 1.f/60 : rates[frame % 4]);
            time += dt;
            Vans::VansCharacterMotionIntent intent;
            intent.valid = true; intent.hasFacing = true;
            intent.desiredSpeed = time < 1 || time > 9 ? 0 : (time < 4 ? 2.0f : 6.0f);
            intent.moveInputLocal = time < 6 ? glm::vec2(0,1) : glm::vec2(1,0);
            intent.desiredFacingYaw = time < 7 ? 0 : 90;
            fixture.scene.UpdatePhysicsTransforms();
            controller->SetMotionIntent(intent);
            auto* graph = animation->GetController();
            graph->SetFloat("Speed", intent.desiredSpeed / 7.0f);
            graph->SetFloat("Direction", time < 6 ? 0 : -1.5707963f);
            graph->SetInt("MoveState", intent.desiredSpeed == 0 ? 0 : (intent.desiredSpeed > 3 ? 2 : 1));
            const char* clip=intent.desiredSpeed==0?"Base_Idle":intent.desiredSpeed>3?"Base_Jog":"Base_WalkF";
            if(activeLeonClip!=clip)
            {
                if(!activeLeonClip.empty())Check(animation->SavePoseSnapshot("LeonBasePrevious","layer-base"),
                    "Movement production transition snapshot failed");
                activeLeonClip=clip;leonClipTime=leonFadeTime=0;++leonEpoch;
            }
            leonClipTime+=dt;leonFadeTime+=dt;
            ApplyCurrentLeonBase(*animation,leonCases,clip,leonClipTime,leonEpoch,true,
                leonEpoch==1?1.f:std::min(1.f,leonFadeTime/.25f));
            fixture.scene.PrepareCharacterLocomotion(dt);
            fixture.scene.UpdateCharControllerTransforms();
            physicsTime += dt;
            auto& physics = VansEngine::VansPhysicsSystem::GetInstance();
            while (physicsTime >= 1.0/60)
            {
                std::lock_guard<std::mutex> lock(physics.GetSimulationMutex());
                auto* scene = VansEngine::VansPhysicsNativeAccess::Scene(physics);
                scene->simulate(1.f/60); scene->fetchResults(true);
                physicsTime -= 1.0/60;
            }
            VansRenderFramePreparationContext context;
            context.frameId = VansRenderFrameId(++totalFrames);
            context.view.viewportWidth = context.view.viewportHeight = 512;
            context.timing.deltaSeconds = context.timing.renderDeltaSeconds = dt;
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);
            const auto prepared=PrepareHairFrame(fixture.scene,context);
            Check(bool(prepared), "Movement preparation failed");
            const auto status = fixture.scene.GetHairPhysicsStatus(hairGuid);
            replay->Record(scenarioName+":"+std::to_string(frame),dt,prepared->scene.wind,status);
            Check(status.simulating && status.diagnostic.empty(), "Movement solver failed: " + status.diagnostic);
            Check(status.simulation.droppedSeconds == 0 && !status.colliderBudgetExceeded && status.colliders >= 3,
                "Movement skipped simulation time or lost authored collision proxies");
            Check(frame == 0 || !status.simulation.reset, "Movement hid instability by resetting the solver");
            const auto& pose = node->m_VertexDeformationState.poseSource->GetBoneSSBO();
            std::vector<glm::vec3> tips;
            std::size_t segment = 0;
            float step = 0;
            for (const auto& guide : config.guides)
            {
                const auto world = node->GetTransformMatrix();
                const glm::vec4 rootPoint(guide.points.front(),1);
                maximumRootError = std::max(maximumRootError, glm::length(glm::vec3(
                    world * pose.boneMatrices[segment] * rootPoint - world * rootPoint)));
                segment += guide.points.size()-1;
                const auto tip = glm::vec3(pose.boneMatrices[segment-1] * glm::vec4(guide.points.back(),1));
                if (!previousTips.empty()) step = std::max(step,glm::length(tip - previousTips[tips.size()]));
                tips.push_back(tip);
            }
            previousTips = std::move(tips);
            if (time > 1)
            {
                maximumStep = std::max(maximumStep,step);
                maximumNormalizedStep = std::max(maximumNormalizedStep, step / (60 * dt));
                maximumStretch = std::max(maximumStretch,status.simulation.maximumStretchRatio);
                if (time > 10) settledNormalizedStep = std::max(settledNormalizedStep, step / (60 * dt));
            }
            const auto position = Vans::VansTransformStore::Read(controller->GetTransformID()).m_Position;
            travel += glm::length(position - previousPosition);
            previousPosition = position;
            csv << scenarioName << ',' << frame << ',' << time << ',' << dt << ',' << position.x << ',' << position.y << ',' << position.z << ','
                << status.simulation.maximumStretchRatio << ',' << step << ',' << status.simulation.contacts << ',' << status.simulation.reset << '\n';
            if (frame % 12 == 0 || (scenario == 1 && frame >= 240 && frame <= 420))
            {
                render("render_capture");
                Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                    artifacts / (scenarioName + "_" + std::to_string(frame) + ".ppm"))), "Movement capture failed");
            }
        }
    }
    replay->Finish();
    std::ofstream(artifacts / "summary.json") << nlohmann::json({{"maximumStretchRatio", maximumStretch},
        {"maximumRelativeTipStepMetres",maximumStep},{"secondsPerScenario",time},{"frames",totalFrames},
        {"maximumTipStepAt60HzMetres",maximumNormalizedStep},{"settledTipStepAt60HzMetres",settledNormalizedStep},
        {"maximumRootErrorMetres",maximumRootError},{"actorTravelMetres",travel}}).dump(2);
    Check(travel > 20, "Movement input did not exercise the actual character controller");
    Check(maximumRootError < .0005f, "Movement root drift exceeded 0.5 mm");
    Check(maximumStretch < 1.15f, "Play movement stretched hair more than 15 percent");
    // A 24 Hz frame covers 2.5 times as much motion as a 60 Hz frame.
    // Keep the same 10 cm / 60 Hz bound for both schedules, while recording raw displacements.
    Check(maximumNormalizedStep < .1f, "Play movement exceeded 10 cm relative tip travel per 60 Hz interval");
    Check(settledNormalizedStep < .03f, "Hair failed to settle after stopping");
    std::cout << "HAIR_PHYSICS_MOVEMENT_PASS stretch=" << maximumStretch << " tip_step=" << maximumStep << '\n';
}

void TestHairRenderOwnerGpu(VansGraphics::VansVKDevice& device, const std::string& projectRoot,
    const std::string& scenePath, const std::string& artifactDirectory)
{
    using namespace VansGraphics;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);

    const auto output = std::filesystem::path(artifactDirectory);
    Check(std::filesystem::create_directories(output), "Use a fresh Hair render evidence directory");
    auto& profiler = Vans::VansProfiler::Get();
    struct Restore
    {
        VansVKDevice& device;
        Vans::VansProfiler& profiler;
        bool timerPaused = VansTimer::IsTimePaused();
        bool capture = profiler.IsCaptureEnabled();
        bool profilerPaused = profiler.IsPaused();
        ~Restore()
        {
            profiler.SetCaptureEnabled(false);
            device.WaitForDevice();
            Vans::VansGpuProfiler::Get().Destroy();
            profiler.SetCaptureEnabled(capture);
            profiler.SetPaused(profilerPaused);
            VansTimer::SetTimePaused(timerPaused);
        }
    } restore{device, profiler};
    auto fixtureOwner = std::make_unique<VansTests::ScenePreviewFixture>(device);
    auto& fixture = *fixtureOwner;
    const auto root = fixture.Load(projectRoot, scenePath, false);
    const auto& entities = root.at("entities");
    const auto hair = std::find_if(entities.begin(), entities.end(), [](const auto& entity) {
        return entity.at("name") == "HairCardObject_TestV2";
    });
    Check(hair != entities.end(), "The canonical Hair fixture is required");
    const auto& components = hair->at("components");
    const auto component = std::find_if(components.begin(), components.end(), [](const auto& entry) {
        return entry.at("type") == "HairPhysics" && entry.value("enabled", false);
    });
    Check(component != components.end(), "The canonical HairPhysics component is disabled or absent");
    Vans::VansSceneHairPhysicsConfig physics;
    std::string error;
    Check(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(component->at("data")), physics, error), error);
    const auto hairGuid = hair->at("id").get<std::string>();
    auto* object = fixture.scene.FindObjectByGuid(hairGuid);
    auto* render = object ? object->GetComponent<VansScriptRenderComponent>() : nullptr;
    auto* node = render ? render->m_RenderNode : nullptr;
    const auto& hairNodes = fixture.scene.GetHairRenderNodes();
    Check(node && std::find(hairNodes.begin(), hairNodes.end(), node) != hairNodes.end(),
        "The authored Hair material did not publish a native Hair draw");

    constexpr unsigned Extent = 512;
    VansRenderRuntimeConfig config;
    config.output = {Extent, Extent};
    config.upscaler.backend = VansUpscalerBackend::Off;
    config.upscaler.quality = VansUpscaleQualityMode::NativeAA;
    config.transparency.enabled = true;
    auto applied = ApplyRenderSettings(device, &fixture.renderer, config);
    Check(applied.accepted && applied.effective.backend == config.upscaler.backend &&
        applied.effective.quality == config.upscaler.quality &&
        applied.renderExtent == VansExtent2D{Extent, Extent}, "Could not configure offscreen NativeAA Hair proof");

    VansTimer::Reset();
    VansTimer::SetTimePaused(true);
    const auto submit = [&] {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        VansTimer::Update();
        Check(fixture.renderer.BeginFrame(fixture.camera), "Could not prepare the Hair render frame");
        const auto ticket = fixture.renderer.SubmitFrame();
        Check(bool(ticket) && fixture.renderer.WaitForIdle(), "Could not retire the Hair render frame");
        const auto outcome = fixture.renderer.GetFrameOutcome(ticket.frameId);
        Check(outcome && outcome->status == VansRenderFrameStatus::SubmittedWithoutPresent,
            "The offscreen Hair render frame did not submit");
    };

    // Publish the bone attachment before computing the fixed camera from the original guide positions.
    submit();
    glm::vec3 center(0.0f);
    size_t pointCount = 0;
    for (const auto& guide : physics.guides)
        for (const auto& point : guide.points)
        {
            center += point;
            ++pointCount;
        }
    Check(pointCount != 0, "Hair fixture has no authored guide positions");
    center /= static_cast<float>(pointCount);
    const auto world = node->GetTransformMatrix();
    const auto target = glm::vec3(world * glm::vec4(center, 1.0f));
    float radius = 0.1f;
    for (const auto& guide : physics.guides)
        for (const auto& point : guide.points)
            radius = (std::max)(radius, glm::length(glm::vec3(world * glm::vec4(point, 1.0f)) - target));
    fixture.camera.DetachTransformPreservingPose();
    auto view = fixture.camera.CaptureView();
    view.pose.position = target + glm::vec3(0, 0, radius * 3.5f);
    view.pose.rotationDegrees = {0, -90, 0};
    view.lens.fieldOfView = 45;
    view.lens.nearClip = 0.1f;
    fixture.camera.ApplyView(view);
    glm::vec3 projected;
    Check(fixture.camera.ProjectWorldToViewport(target, projected), "The fixed camera misses the authored Hair");

    constexpr std::array<const char*, 3> ScopeNames{
        "Hair Visibility Pass", "Hair Depth Resolve Pass", "Hair Lighting Pass"};
    constexpr std::array<const char*, 4> PreviewKeys{
        "hair.coverage", "hair.opticalDepth", "hair.nearestDepth", "hair.radiance"};
    std::cout << "HAIR_RENDER_CAMERA target=" << target.x << ',' << target.y << ',' << target.z
        << " position=" << view.pose.position.x << ',' << view.pose.position.y << ',' << view.pose.position.z
        << " fov=" << view.lens.fieldOfView << " entity=" << hairGuid << '\n';
    fixture.renderer.InitializeGpuProfiler();
    profiler.SetCaptureEnabled(true);
    profiler.SetPaused(false);
    const auto profileSubmit = [&] {
        profiler.BeginFrame();
        struct EndFrame
        {
            Vans::VansProfiler& profiler;
            ~EndFrame() { profiler.EndFrame(); }
        } end{profiler};
        const auto index = profiler.GetActiveFrameIndex();
        Check(index != Vans::VansProfiler::INVALID_FRAME_INDEX, "The Hair profiler did not begin a native frame");
        submit();
        return index;
    };
    struct SlotSample
    {
        std::uint64_t profileFrame = 0;
        std::uint64_t serial = 0;
    };
    auto timing = std::make_unique<Vans::ProfileFrame>();
    constexpr std::array<unsigned, 3> SlotSequence{1, 2, 1};
    for (size_t phase = 0; phase < SlotSequence.size(); ++phase)
    {
        const auto slots = SlotSequence[phase];
        config.commandRecording.framesInFlight = slots;
        applied = ApplyRenderSettings(device, &fixture.renderer, config.commandRecording);
        Check(applied.accepted && device.GetConfiguredFramesInFlight() == slots,
            "The Hair frame slot configuration was not applied");

        const auto previewGroup = static_cast<std::uint32_t>(VansRenderTextureDiagnosticGroup::Hair);
        std::array<SlotSample, VansCommandRecordingConfig::MaximumFramesInFlight> samples{};
        unsigned capturedSlots = 0;
        for (unsigned attempt = 0; attempt < 2 * slots && capturedSlots < slots; ++attempt)
        {
            device.RequestHairDebugPreview();
            device.QueryRuntimeRenderTextures(previewGroup);
            const auto profileFrame = profileSubmit();

            const auto serial = device.GetFrameRecordingSerial();
            const auto slot = device.GetFrameResourceSlot();
            Check(device.GetEffectiveFramesInFlight() == slots && slot < slots && serial,
                "The retired Hair render used an unexpected slot");
            if (samples[slot].serial)
                continue;

            const auto previews = device.PeekRuntimeRenderTextures();
            for (const auto* key : PreviewKeys)
            {
                const auto entry = std::find_if(previews->begin(), previews->end(), [key](const auto& item) {
                    return item.key == key;
                });
                Check(entry != previews->end() && entry->initialized && entry->width == Extent && entry->height == Extent,
                    std::string("Hair debug preview did not publish: ") + key);
            }
            Check(device.GetCurrentRenderSceneSnapshot().features.hasHair, "Hair did not reach the retired render snapshot");
            const auto stem = "phase" + std::to_string(phase) + "-slot" + std::to_string(slot);
            Check(fixture.renderer.ExecuteRenderThreadTransaction(
                std::make_unique<VansTests::CaptureEditorFrame>(output / (stem + ".ppm"))),
                "Could not capture the retired Hair frame");
            samples[slot] = {profileFrame, serial};
            ++capturedSlots;
        }
        Check(capturedSlots == slots, "The Hair render proof missed an active Vulkan frame slot");

        // The following submission polls the retired queries on the render thread.
        // The next main-thread profiler tick ingests those results into the saved frame IDs.
        profileSubmit();
        profiler.BeginFrame();
        profiler.EndFrame();
        for (unsigned slot = 0; slot < slots; ++slot)
        {
            const auto& sample = samples[slot];
            profiler.BuildFrameSnapshot(sample.profileFrame, *timing);
            Check(timing->gpuStatus == Vans::VansProfileGpuStatus::Complete,
                "No complete GPU timestamps for retired Hair frame " + std::to_string(sample.serial));
            const auto eventEnd = timing->events.begin() + timing->eventCount;
            std::array<double, ScopeNames.size()> elapsed{};
            for (size_t i = 0; i < ScopeNames.size(); ++i)
            {
                const auto event = std::find_if(timing->events.begin(), eventEnd, [&](const auto& item) {
                    return (item.flags & Vans::ProfileEventFlagGpu) && std::string_view(item.name) == ScopeNames[i];
                });
                Check(event != eventEnd, std::string("Missing retired GPU scope: ") + ScopeNames[i]);
                elapsed[i] = event->endUs - event->startUs;
            }
            std::cout << "HAIR_RENDER_SLOT phase=" << phase << " slots=" << slots << " slot=" << slot
                << " serial=" << sample.serial << " visibility_us=" << elapsed[0] << " depth_us=" << elapsed[1]
                << " lighting_us=" << elapsed[2] << " previews=" << PreviewKeys.size() << std::endl;
        }
    }
    std::cout << "HAIR_RENDER_OWNER_GPU_PASS backend=Off quality=NativeAA slot_sequence=1,2,1" << std::endl;
}
