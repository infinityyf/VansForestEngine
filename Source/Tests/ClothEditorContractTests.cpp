#include "ClothEditorContractTests.h"
#include "../EngineCore/AssetCore/Importers/VansMultiMeshSource.h"
#include "ClothRenderReference.h"
#include "EditorScenePreviewFixture.h"
#include "../EngineCore/RenderCore/VansSceneCloth.h"
#include "../EngineCore/RenderCore/Animation/VansClothRenderBinding.h"
#include "../EngineCore/SceneRuntime/VansRuntimeComponentTypes.h"
#include "../EngineCore/SceneCore/VansSceneClothConfig.h"
#include "../EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/PhysicsCore/VansCharacterControllerNode.h"
#include "../EngineCore/PhysicsCore/VansPhysicsNativeAccess.h"
#include "../EngineCore/PhysicsCore/VansClothSystem.h"
#include "../EngineCore/WeatherCore/VansWind.h"
#include "../EngineCore/Util/VansJobSystem.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "../EngineCore/SceneCore/VansSceneDocumentLoader.h"
#include "../EngineCore/SceneCore/Prefab/VansPrefabAsset.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include "../EngineCore/EditorCore/VansSceneEditService.h"
#include "../EngineCore/EditorCore/VansEditorRuntimePreviewProjector.h"
#include "../EngineCore/AuthoringCore/Cloth/VansClothSimulationBuilder.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace
{
float MeasuredStretch(const std::optional<float>& sample)
{
    VansTests::Check(sample.has_value(),"Cloth stretch diagnostic has no completed simulation sample");
    return *sample;
}
bool AdvanceClothFrame(VansEngine::VansClothWorld& world,double delta,double fixedStep,std::uint32_t maximumSteps,
    const std::vector<VansEngine::VansClothFrameInput>& inputs,std::string& error)
{return world.BeginAdvance(delta,fixedStep,maximumSteps,inputs,error) && world.CompleteAdvance(error);}

void VerifyClothCharacterPrefab(const std::string& projectRoot)
{
    using namespace Vans;
    using VansTests::Check;
    const auto path=std::filesystem::path(projectRoot)/"Assets/ClothAcceptance/ClothCharacterAcceptance.vprefab";
    std::ifstream file(path),metaFile(path.string()+".meta");
    Check(bool(file) && bool(metaFile),"Formal Cloth character Prefab is missing");
    const auto source=DecodeSerializedValueJson(nlohmann::json::parse(file));
    const auto meta=nlohmann::json::parse(metaFile);
    VansAssetGuid guid;Check(VansAssetGuid::TryParse(meta.at("guid").get<std::string>(),guid),"Cloth Prefab asset GUID is invalid");
    VansPrefabAsset asset;std::string error;
    Check(VansPrefabCodec::Decode(source,asset,error),error);
    VansSceneClothConfig original;
    std::string clothLocal;
    for(const auto& entity:asset.entities.arrayItems)
        for(const auto& component:FindObjectField(entity,"components")->arrayItems)
            if(ReadSerializedStringField(component,"type")=="Cloth")
            {
                clothLocal=ReadSerializedStringField(entity,"id");
                Check(VansReadClothData(*FindObjectField(component,"data"),original,error),error);
            }
    Check(!clothLocal.empty() && original.animationSource && original.spheres.size()==3 &&
        original.capsules.size()==1 && original.pins.size()==21,"Cloth character Prefab is incomplete");
    std::unordered_set<std::string> allEntities,allComponents;
    for(unsigned clone=0;clone<2;++clone)
    {
        const auto instance=VansPrefabResolver::MakeInstance(guid);
        VansSerializedValue entities;
        Check(VansPrefabResolver::Instantiate(asset,instance,entities,error),error);
        const auto actor=VansPrefabResolver::InstanceObjectGuid(instance,original.animationSource->entityGuid,false);
        const auto animation=VansPrefabResolver::InstanceObjectGuid(instance,original.animationSource->componentGuid,true);
        const auto cloth=VansPrefabResolver::InstanceObjectGuid(instance,clothLocal,false);
        bool checked=false;
        for(const auto& entity:entities.arrayItems)
        {
            const auto id=ReadSerializedStringField(entity,"id");
            Check(allEntities.insert(id).second,"Cloth Prefab instances share an entity identity");
            if(const auto* parent=FindObjectField(entity,"parent");parent && !parent->IsNull())
                Check(ReadSerializedStringField(*parent,"entityGuid")==actor &&
                    ReadSerializedStringField(*parent,"animationComponentGuid")==animation,
                    "Cloth Prefab bone parent retained the source actor identity");
            for(const auto& component:FindObjectField(entity,"components")->arrayItems)
            {
                Check(allComponents.insert(ReadSerializedStringField(component,"id")).second,"Cloth Prefab instances share a component identity");
                if(id!=cloth || ReadSerializedStringField(component,"type")!="Cloth")continue;
                VansSceneClothConfig config;
                Check(VansReadClothData(*FindObjectField(component,"data"),config,error),error);
                Check(config.spheres.size()==original.spheres.size() && config.pins.size()==original.pins.size() &&
                    config.capsules.size()==original.capsules.size(),"Cloth Prefab lost binding entries while cloning");
                Check(config.animationSource && config.animationSource->entityGuid==actor && config.animationSource->componentGuid==animation,
                    "Cloth Prefab animation source was not remapped with its instance");
                for(std::size_t s=0;s<original.spheres.size();++s)
                    Check(config.spheres[s].entityGuid==VansPrefabResolver::InstanceObjectGuid(instance,original.spheres[s].entityGuid,false) &&
                        config.spheres[s].id==original.spheres[s].id,"Cloth Prefab proxy reference or internal sphere identity changed domains");
                for(std::size_t p=0;p<original.pins.size();++p)
                    Check(config.pins[p].id==original.pins[p].id && config.pins[p].influences.front().boneGuid==original.pins[p].influences.front().boneGuid,
                        "Cloth Prefab treated a pin or bone GUID as an entity reference");
                Check(config.capsules.front().sphereA==original.capsules.front().sphereA &&
                    config.capsules.front().sphereB==original.capsules.front().sphereB,"Cloth Prefab capsule lost its local sphere references");
                checked=true;
            }
        }
        Check(checked,"Instantiated character Prefab lost its Cloth component");
    }
    std::cout<<"CLOTH_PREFAB_PASS instances=2 source=remapped proxies=remapped boneParents=remapped internalIds=preserved\n";
}

PFN_vkAllocateDescriptorSets originalClothAllocateDescriptors=nullptr;
unsigned clothDescriptorCalls=0,clothDescriptorFailures=0;
VKAPI_ATTR VkResult VKAPI_CALL FailClothCandidateDescriptors(VkDevice device,const VkDescriptorSetAllocateInfo* info,VkDescriptorSet* sets)
{
    // Structural Cloth edits allocate raster descriptors. Removing the Cloth
    // owner instead allocates GI descriptors for the newly static geometry.
    if(++clothDescriptorCalls==1)
    {
        ++clothDescriptorFailures;
        std::fill(sets,sets+info->descriptorSetCount,VK_NULL_HANDLE);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return originalClothAllocateDescriptors(device,info,sets);
}
struct ClothDescriptorFailure
{
    ClothDescriptorFailure()
    {
        originalClothAllocateDescriptors=VansGraphics::vkAllocateDescriptorSets;
        clothDescriptorCalls=clothDescriptorFailures=0;
        VansGraphics::vkAllocateDescriptorSets=FailClothCandidateDescriptors;
    }
    ~ClothDescriptorFailure() {VansGraphics::vkAllocateDescriptorSets=originalClothAllocateDescriptors;}
};

double CapsuleGap(const glm::vec3& position,const glm::vec4& a,const glm::vec4& b)
{
    // Independent numerical distance to the swept sphere hull, including
    // unequal endpoint radii; do not reuse the production contact projection.
    const auto gap=[&](double t)
    {return glm::length(glm::dvec3(position)-glm::mix(glm::dvec3(a),glm::dvec3(b),t))-glm::mix(double(a.w),double(b.w),t);};
    double left=0,right=1;
    for(unsigned iteration=0;iteration<36;++iteration)
    {
        const double x=left+(right-left)/3,y=right-(right-left)/3;
        if(gap(x)<gap(y)) right=y;else left=x;
    }
    return std::min({gap(0),gap(1),gap((left+right)*.5)});
}

struct ClothEditorFrameSource final : VansGraphics::IVansRenderFrameSource
{
    VansGraphics::VansScene* scene=nullptr;
    double gameplayDelta=0,renderDelta=0;
    bool rejectPreparedFrame=false;
    std::optional<VansGraphics::VansRenderFrameSourceOutput> PrepareMainThreadRenderFrame(
        const VansGraphics::VansRenderFramePreparationContext& context) override
    {
        auto input=context;
        input.timing.deltaSeconds=gameplayDelta;input.timing.renderDeltaSeconds=renderDelta;
        using Output=std::optional<VansGraphics::VansRenderFrameSourceOutput>;
        // 直接接收返回值；避免转发实参再次保留整份快照临时。
        auto output=std::unique_ptr<Output>(new Output(scene->PrepareMainThreadRenderFrame(input)));
        if(rejectPreparedFrame){rejectPreparedFrame=false;return std::nullopt;}
        return std::move(*output);
    }
};

class ClothEditorOverlay final : public VansGraphics::IVansRenderFrameOverlay
{
public:
    using CapturedFrames=std::vector<std::vector<VansGraphics::VansRenderClothFrameData>>;
    explicit ClothEditorOverlay(std::vector<std::string> names,std::size_t instances,std::shared_ptr<CapturedFrames> captured={})
        :m_Names(std::move(names)),m_Captured(std::move(captured)),m_Instances(instances){}
    bool Record(VansGraphics::VansGraphicsDevice& device) override
    {
        auto& backend=static_cast<VansGraphics::VansVKDevice&>(device);
        const auto& snapshot=backend.GetCurrentRenderSceneSnapshot();
        if(m_Captured)m_Captured->push_back(VansTests::EvaluateClothReferences(snapshot.cloth));
        VansTests::Check(snapshot.cloth.size()==m_Instances,"Configured Cloth instances must reach RenderThread");
        for(const auto& name:m_Names)
        {
            const auto& cullInputs=snapshot.mainCameraCull.Inputs();
            const auto found=std::find_if(cullInputs.begin(),cullInputs.end(),
                [&](const auto& input){return backend.ResolveCurrentMainCameraCullData(input).nodeName==name;});
            VansTests::Check(found!=cullInputs.end() && backend.IsCurrentRenderProxyEnabled(found->proxy) &&
                backend.ShouldDrawMainCameraProxy(found->proxy),"Cloth instance was absent or culled: "+name);
        }
        device.BeginUIRenderPass();device.EndUIRenderPass();return true;
    }
private:
    std::vector<std::string> m_Names;
    std::shared_ptr<CapturedFrames> m_Captured;
    std::size_t m_Instances;
};

class ClothRecordingSettings final : public VansGraphics::IVansRenderThreadTransaction
{
public:
    ClothRecordingSettings(unsigned slots,bool async):m_Slots(slots),m_Async(async){}
    bool Execute(VansGraphics::VansGraphicsDevice& backend) override
    {
        auto& device=static_cast<VansGraphics::VansVKDevice&>(backend);
        VansTests::Check(device.WaitForIdle(),"Cloth recording switch could not retire frames");
        const auto previous=device.GetConfiguredFramesInFlight();
        const auto applied=device.ApplyRenderSettingsAtSafePoint(
            VansGraphics::VansCommandRecordingConfig{true,m_Slots,m_Async});
        if(m_Slots==3)
        {
            VansTests::Check(!applied.accepted &&
                device.GetConfiguredFramesInFlight()==previous,"Unsupported third Cloth frame slot changed the active renderer");
            return true;
        }
        VansTests::Check(applied.accepted &&
            device.GetConfiguredFramesInFlight()==m_Slots,"Cloth recording settings were rejected");
        std::cout<<"[ClothRecording] slots="<<m_Slots<<" asyncRequested="<<m_Async<<" asyncEffective="<<device.IsAsyncComputeEnabled()<<'\n';
        return true;
    }
private:
    unsigned m_Slots;bool m_Async;
};

struct AcceptedClothFrame {VansGraphics::VansRenderFrameId resetFrame;std::vector<glm::vec4> positions;};
using AcceptedClothFrames=std::unordered_map<std::string,AcceptedClothFrame>;
class VerifyClothUploads final : public VansGraphics::IVansRenderThreadTransaction
{
public:
    VerifyClothUploads(std::unordered_map<std::string,VansGraphics::VansClothRenderBinding*> bindings,
        std::shared_ptr<AcceptedClothFrames> accepted):m_Bindings(std::move(bindings)),m_Accepted(std::move(accepted)){}
    bool Execute(VansGraphics::VansGraphicsDevice& backend) override
    {
        using namespace VansGraphics;using VansTests::Check;
        auto& device=static_cast<VansVKDevice&>(backend);
        Check(device.WaitForIdle(),"Cloth readback could not retire rendering");
        struct Range
        {
            VansRenderClothFrameData frame;
            bool gpu;
            VkBuffer vertices,history;
            VkDeviceSize offset,bytes,historyBytes;
        };
        std::vector<Range> ranges;
        VkDeviceSize totalBytes=0;
        for(const auto& frame:device.GetCurrentRenderSceneSnapshot().cloth)
        {
            const auto reference=VansTests::EvaluateClothReference(frame);
            const auto bytes=reference.geometry->simulatedVertices.size()*sizeof(std::uint16_t);
            const auto historyBytes=reference.geometry->currentWorldPositions.size()*sizeof(glm::vec4);
            auto& binding=*m_Bindings.at(frame.entityGuid);
            VansDrawPacket packet;packet.descriptorSets.resize(4);
            Check(binding.ApplyGeometry(packet),"Common Cloth draw packet has no geometry");
            VansFrameSubmitNode uses;binding.AppendDrawResources(uses);
            VkBuffer history=VK_NULL_HANDLE;
            for(const auto& use:uses.resources) if(use.name.find("ClothPreviousWorld:")==0) history=use.physical.buffer;
            Check(history!=VK_NULL_HANDLE,"Cloth submit contract lost its actual history buffer");
            ranges.push_back({reference,!frame.geometry->simulationParticles.empty(),packet.geometry.vertexBuffer,history,totalBytes,bytes,historyBytes});
            totalBytes+=bytes+historyBytes;
        }
        if(ranges.empty())return true;
        // 全部实例共用一次回读提交；仍逐帧、逐实例核对 current 和 previous 的全部字节。
        struct Readback
        { VkDevice device;VansVKBuffer buffer;~Readback(){buffer.DestroyVulkanBuffer(device);} } readback{device.GetLogicDevice()};
        Check(readback.buffer.CreatVulkanBuffer(device.GetLogicDevice(),totalBytes,VK_FORMAT_UNDEFINED,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            readback.buffer.PersistentMap(),"Cloth GPU readback allocation failed");
        auto& command=device.GetImmediateGraphicsCommandBuffer();
        Check(command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Cloth readback begin failed");
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
        ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready});
        for(const auto& range:ranges)
        {
            command.CopyBuffer(range.vertices,readback.buffer.GetNativeBuffer(),0,range.offset,range.bytes);
            command.CopyBuffer(range.history,readback.buffer.GetNativeBuffer(),0,range.offset+range.bytes,range.historyBytes);
        }
        Check(command.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
            {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence),"Cloth GPU readback submit failed");
        Check(command.ResetCommandBuffer(false),"Cloth readback command reset failed");
        readback.buffer.InvalidateMappedRange(0,totalBytes);
        for(const auto& range:ranges)
        {
            const auto& frame=range.frame;
            const auto* data=static_cast<const std::uint8_t*>(readback.buffer.GetMappedPtr())+range.offset;
            auto current=range.gpu?VansTests::CheckClothGpuVertices(reinterpret_cast<const std::uint16_t*>(data),frame):frame.geometry->currentWorldPositions;
            if(!range.gpu)Check(std::memcmp(data,frame.geometry->simulatedVertices.data(),range.bytes)==0,"GPU Cloth vertices differ from the submitted immutable frame");
            const auto found=m_Accepted->find(frame.entityGuid);
            const auto& previous=found==m_Accepted->end() || found->second.resetFrame!=frame.historyResetFrame?current:found->second.positions;
            if(range.gpu)VansTests::CheckClothGpuHistory(data+range.bytes,previous);
            else Check(std::memcmp(data+range.bytes,previous.data(),range.historyBytes)==0,"Cloth GPU previous world positions do not match the last submitted frame");
            (*m_Accepted)[frame.entityGuid]={frame.historyResetFrame,std::move(current)};
        }
        return true;
    }
private:
    std::unordered_map<std::string,VansGraphics::VansClothRenderBinding*> m_Bindings;
    std::shared_ptr<AcceptedClothFrames> m_Accepted;
};
}

bool TestClothSourceBake(const std::string& projectRoot,const std::string& nativeReports,
    const std::string& outputPath,float triangleRatio,float maximumErrorMeters)
{
    using namespace VansEngine;using VansTests::Check;using Json=nlohmann::json;
    try
    {
        const auto root=std::filesystem::path(projectRoot),output=std::filesystem::path(outputPath);
        Check(!std::filesystem::exists(output),"Use a fresh Cloth bake evidence directory");
        std::filesystem::create_directories(output);
        Json prefab;{std::ifstream input(root/"Assets/ClothesLine/ClothesLine.vprefab");Check(bool(input),"Cloth source prefab is missing");input>>prefab;}
        Json report={{"triangleRatio",triangleRatio},{"maximumErrorMeters",maximumErrorMeters},{"surfaces",Json::array()}};
        for(auto& entity:prefab.at("entities"))for(auto& component:entity.at("components"))
        {
            if(component.at("type")!="Cloth")continue;
            std::string error;Vans::VansSceneClothConfig config;
            Check(Vans::VansReadClothData(Vans::DecodeSerializedValueJson(component.at("data")),config,error),error);
            const auto name=entity.at("name").get<std::string>();Json native;
            {std::ifstream input(std::filesystem::path(nativeReports)/(name+".json"));Check(bool(input),"Native Cloth report missing");input>>native;}
            Vans::VansFileFingerprint fingerprint;
            Check(Vans::ComputeFileFingerprint((root/"Assets/ClothesLine/Meshes"/(name+".obj")).string(),fingerprint,&error),error);
            Check(fingerprint.size==native.at("sourceBytes").get<std::uint64_t>() &&
                fingerprint.contentHash==native.at("sourceFnv1a64").get<std::uint64_t>(),"Cloth bake source report is stale");
            const unsigned count=native.at("vertexCount");
            std::vector<float> raw(count*8,0),uv(count*2,0);
            std::vector<int> indices=native.at("indices").get<std::vector<int>>();
            for(unsigned vertex=0;vertex<count;++vertex)
            {
                const auto& point=native.at("vertices").at(vertex);
                for(unsigned axis=0;axis<3;++axis){raw[vertex*8+axis]=point.at("position").at(axis);raw[vertex*8+4+axis]=point.at("normal").at(axis);}
                for(unsigned axis=0;axis<2;++axis)uv[vertex*2+axis]=point.at("uv").at(axis);
            }
            glm::vec3 scale(1);
            for(const auto& c:entity.at("components"))if(c.at("type")=="Transform")
                for(unsigned axis=0;axis<3;++axis)scale[axis]=c.at("data").at("scale").at(axis);
            VansClothMeshInput mesh{&raw,&uv,&indices,count,native.at("vertexStride").get<unsigned>(),glm::scale(glm::mat4(1),scale)};
            std::vector<std::uint32_t> pins;for(const auto& pin:config.pins)pins.push_back(pin.vertex);
            VansClothSimulationMesh simulation;Vans::VansClothSimulationBakeReport stats;
            const bool baked=Vans::VansBuildClothSimulationMesh(mesh,config.geometryFingerprint,config.weldGroups,pins,
                config.settings,{triangleRatio,maximumErrorMeters},simulation,stats,error);
            report["surfaces"].push_back({{"name",name},{"accepted",baked},{"error",error},
                {"sourceParticles",stats.sourceParticles},{"simulationParticles",stats.simulationParticles},
                {"sourceTriangles",stats.sourceTriangles},{"simulationTriangles",stats.simulationTriangles},
                {"mergedThicknessPairs",stats.mergedThicknessPairs},{"simulationSourceTriangles",stats.simulationSourceTriangles},
                {"maximumSurfaceOffsetMeters",stats.maximumSurfaceOffsetMeters}});
            std::ofstream(output/"bake-report.json")<<report.dump(2)<<'\n';
            Check(baked,name+": "+error);
            VansClothPreparedMesh prepared;
            Check(VansPrepareClothMesh(mesh,config.geometryFingerprint,config.weldGroups,pins,config.settings,simulation,prepared,error),error);
            double sourceArea=0,simulatedArea=0;
            for(std::size_t t=0;t<prepared.originalTriangles.size();t+=3)
            {
                const auto a=prepared.restLocalVertices[prepared.originalTriangles[t]]*prepared.initialScale,
                    b=prepared.restLocalVertices[prepared.originalTriangles[t+1]]*prepared.initialScale,
                    c=prepared.restLocalVertices[prepared.originalTriangles[t+2]]*prepared.initialScale;
                sourceArea+=.5*glm::length(glm::cross(glm::dvec3(b-a),glm::dvec3(c-a)));
            }
            for(std::size_t t=0;t<prepared.particleTriangles.size();t+=3)
            {
                const auto a=glm::dvec3(prepared.cookParticles[prepared.particleTriangles[t]]),
                    b=glm::dvec3(prepared.cookParticles[prepared.particleTriangles[t+1]]),
                    c=glm::dvec3(prepared.cookParticles[prepared.particleTriangles[t+2]]);
                simulatedArea+=.5*glm::length(glm::cross(b-a,c-a))*prepared.aerodynamicAreaScale[t/3];
            }
            Check(std::abs(sourceArea-simulatedArea)<1.e-5*std::max(1.0,sourceArea),
                "Cloth simulation surface changed its source aerodynamic area");
            VansClothSurfaceScratch scratch;std::vector<glm::vec3> particles,rendered;
            for(const auto& rigid:{glm::mat4(1),glm::translate(glm::mat4(1),glm::vec3(7,-3,11))*
                glm::rotate(glm::mat4(1),1.7f,glm::normalize(glm::vec3(1,2,3)))})
            {
                const auto model=rigid*mesh.model;
                VansClothRestPositions(prepared,model,particles);
                VansClothSurfacePositions(prepared,particles,model,scratch,rendered);
                for(std::size_t v=0;v<rendered.size();++v)
                    Check(glm::distance(rendered[v],glm::vec3(model*glm::vec4(prepared.restLocalVertices[v],1)))<2.e-5f,
                        "Cloth surface binding changed the rest shape or failed rigid motion");
            }
            auto stale=simulation;stale.sourceBindingFingerprint[0]=stale.sourceBindingFingerprint[0]=='0'?'1':'0';
            VansClothPreparedMesh rejected;
            Check(!VansPrepareClothMesh(mesh,config.geometryFingerprint,config.weldGroups,pins,config.settings,stale,rejected,error),
                "Cloth accepted a stale simulation binding");
            auto changedPins=pins;
            for(std::uint32_t v=0;v<count;++v)if(std::find(pins.begin(),pins.end(),v)==pins.end()){changedPins.push_back(v);break;}
            Check(!VansPrepareClothMesh(mesh,config.geometryFingerprint,config.weldGroups,changedPins,config.settings,simulation,rejected,error),
                "Cloth accepted a simulation binding baked for different pins");
            error.clear();
            if(stats.HasReduction())config.simulationMesh=std::move(simulation);
            else config.simulationMesh.reset();
            component["data"]=Vans::EncodeSerializedValueJson<Json>(Vans::VansWriteClothData(config));
        }
        Check(report["surfaces"].size()==9,"Cloth bake did not process all nine source garments");
        std::ofstream(output/"ClothesLine.vprefab")<<prefab.dump(2)<<'\n';
        std::cout<<"CLOTH_SOURCE_BAKE_PASS garments=9 renderMesh=unchanged pins=retained rigidMotion=exact staleBinding=rejected\n";return true;
    }
    catch(const std::exception& error){std::cerr<<"CLOTH_SOURCE_BAKE_FAIL: "<<error.what()<<'\n';return false;}
}

bool TestClothSourcePhysics(const std::string& projectRoot,const std::string& nativeReports,
    const std::string& placementPath,const std::string& outputPath,unsigned frames,bool captureProfile,const std::string& prefabOverride)
{
    using namespace VansEngine;using VansTests::Check;using Json=nlohmann::json;
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    try
    {
        const auto output=std::filesystem::path(outputPath),root=std::filesystem::path(projectRoot);
        Check(!std::filesystem::exists(output),"Use a fresh Cloth source evidence directory");
        Check(frames>=60 && frames<=1200,"Invalid Cloth source frame budget");
        std::filesystem::create_directories(output);
        const auto load=[](const auto& path){Json value;std::ifstream input(path);Check(bool(input),"Cloth fixture input missing");input>>value;return value;};
        const auto prefab=load(prefabOverride.empty()?root/"Assets/ClothesLine/ClothesLine.vprefab":std::filesystem::path(prefabOverride)),placement=load(placementPath);
        const auto scene=load(root/"Scenes/DemoHall2.json"),physicsSettings=load(root/"ProjectSettings/PhysicsSettings.json");
        const double h=physicsSettings.at("simulation").at("clothFixedTimeStep");
        const unsigned maximumSteps=physicsSettings.at("simulation").at("clothMaximumSteps");
        struct Services
        {
            bool physics=false,cloth=false,jobs=false;
            ~Services()
            {
                if(jobs)Vans::VansJobSystem::Get().Shutdown();
                if(cloth)VansClothSystem::GetInstance().Shutdown();
                if(physics)VansPhysicsSystem::GetInstance().Shutdown();
            }
        } services;
        Check(!VansPhysicsNativeAccess::Physics(VansPhysicsSystem::GetInstance()),"Source fixture requires private Physics services");
        Check(VansPhysicsSystem::GetInstance().Initialize(),"Source fixture Physics initialization failed");services.physics=true;
        Check(VansClothSystem::GetInstance().Initialize(),"Source fixture Cloth initialization failed");services.cloth=true;
        Check(!Vans::VansJobSystem::Get().IsRunning(),"Source fixture requires private JobSystem");
        Vans::VansJobSystem::Get().Initialize();services.jobs=true;
        Vans::VansWindSettings weather;
        const auto& authoredWind=scene.at("settings").at("weather").at("wind");
        weather.directionX=authoredWind.at("directionX");weather.directionZ=authoredWind.at("directionZ");
        weather.speedMetersPerSecond=authoredWind.at("speedMetersPerSecond");
        weather.turbulenceIntensity=authoredWind.at("turbulenceIntensity");weather.turbulenceLengthMeters=authoredWind.at("turbulenceLengthMeters");
        Vans::VansWindRuntime wind;std::string error;Check(wind.ApplySettings(weather,error),error);
        VansClothWorld world;
        struct Surface
        {
            std::string name;std::shared_ptr<VansClothPreparedMesh> mesh;VansClothFrameInput input;
            unsigned diagnosticFrames=0;float pinError=0,stretch=1,renderStretch=1;double firstMean=0,lastMean=0;
            bool renderQuality=true;float maximumElongationAbovePrimaryLimit=0;
            std::vector<VansClothPreparedMesh::DynamicEdge> renderEdges;
            VansClothSurfaceScratch surfaceScratch;
            std::vector<glm::vec3> rendered;
            Json worstRenderEdge;
        };
        std::vector<Surface> surfaces;
        for(const auto& entity:prefab.at("entities"))
        {
            const Json *cloth=nullptr,*transform=nullptr;
            for(const auto& c:entity.at("components"))
            {if(c.at("type")=="Cloth")cloth=&c.at("data");if(c.at("type")=="Transform")transform=&c.at("data");}
            if(!cloth)continue;
            Vans::VansSceneClothConfig config;Check(Vans::VansReadClothData(Vans::DecodeSerializedValueJson(*cloth),config,error),error);
            const auto name=entity.at("name").get<std::string>();
            const auto report=load(std::filesystem::path(nativeReports)/(name+".json"));
            Vans::VansFileFingerprint fingerprint;
            Check(Vans::ComputeFileFingerprint((root/"Assets/ClothesLine/Meshes"/(name+".obj")).string(),fingerprint,&error),error);
            Check(fingerprint.size==report.at("sourceBytes").get<std::uint64_t>() &&
                fingerprint.contentHash==report.at("sourceFnv1a64").get<std::uint64_t>(),"Source Cloth native report is stale");
            const unsigned count=report.at("vertexCount");
            std::vector<float> raw(count*8,0),uv(count*2,0);std::vector<int> indices=report.at("indices").get<std::vector<int>>();
            for(unsigned v=0;v<count;++v)
            {
                const auto& point=report.at("vertices").at(v);
                for(unsigned axis=0;axis<3;++axis){raw[v*8+axis]=point.at("position").at(axis);raw[v*8+4+axis]=point.at("normal").at(axis);}
                for(unsigned axis=0;axis<2;++axis)uv[v*2+axis]=point.at("uv").at(axis);
            }
            std::vector<unsigned> pins;for(const auto& pin:config.pins)pins.push_back(pin.vertex);
            for(const auto& row:placement.at("rows"))
            {
                Surface surface;surface.name=row.at("name").get<std::string>()+" / "+name;
                const auto& r=row.at("worldPosition");const auto& t=transform->at("position");
                glm::vec3 position;for(unsigned axis=0;axis<3;++axis)position[axis]=r.at(axis).get<float>()+t.at(axis).get<float>();
                const auto model=glm::translate(glm::mat4(1),position);
                surface.mesh=std::make_shared<VansClothPreparedMesh>();
                VansClothMeshInput mesh{&raw,&uv,&indices,count,report.at("vertexStride").get<unsigned>(),model};
                Check(VansPrepareClothMesh(mesh,config.geometryFingerprint,config.weldGroups,pins,config.settings,config.simulationMesh,*surface.mesh,error),error);
                std::set<std::pair<unsigned,unsigned>> edges;
                for(std::size_t t=0;t<indices.size();t+=3)for(unsigned k=0;k<3;++k)
                {
                    const unsigned a=indices[t+k],b=indices[t+(k+1)%3];
                    if(!edges.emplace(std::min(a,b),std::max(a,b)).second)continue;
                    const auto pa=surface.mesh->originalToParticle[a],pb=surface.mesh->originalToParticle[b];
                    if(pa!=UINT32_MAX && pb!=UINT32_MAX && surface.mesh->cookParticles[pa].w==0 && surface.mesh->cookParticles[pb].w==0)continue;
                    const float rest=glm::length((surface.mesh->restLocalVertices[a]-surface.mesh->restLocalVertices[b])*surface.mesh->initialScale);
                    if(rest>1.e-7f)surface.renderEdges.push_back({a,b,rest});
                }
                surface.input.instance=world.Create(surface.mesh,config.settings,error);Check(surface.input.instance.IsValid(),error);
                surface.input.rootWorld=model;surface.input.gravityWorld=VansPhysicsSystem::GetInstance().GetGravity();
                for(const auto& pin:surface.mesh->pinnedLocalPositions)surface.input.pinnedWorld.push_back(glm::vec3(model*glm::vec4(pin,1)));
                surfaces.push_back(std::move(surface));
            }
        }
        Check(surfaces.size()==45,"Source fixture did not construct all 45 Cloth instances");
        Json result={{"frames",frames},{"wind",authoredWind},{"fixedTimeStep",h},{"profileEnabled",captureProfile},{"advanceMs",Json::array()},{"samples",Json::array()}};
        auto& profiler=Vans::VansProfiler::Get();profiler.SetCaptureEnabled(captureProfile);
        std::vector<VansClothFrameInput> inputs;inputs.reserve(surfaces.size());
        unsigned diagnosticFrames=0;
        for(unsigned frame=0;frame<frames;++frame)
        {
            if(frame==frames/2){weather.directionX=-weather.directionX;weather.directionZ=-weather.directionZ;Check(wind.ApplySettings(weather,error),error);}
            wind.Update(1.f/60);const auto sample=wind.SampleWind();inputs.clear();
            for(auto& s:surfaces)
            {
                s.input.wind=sample;inputs.push_back(s.input);
            }
            VANS_SET_FRAME_PHASE(VansFramePhase::RenderPrep);profiler.BeginFrame();
            const auto start=std::chrono::steady_clock::now();
            Check(AdvanceClothFrame(world,1.0/60,h,maximumSteps,inputs,error),error);
            const double milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            profiler.EndFrame();result["advanceMs"].push_back(milliseconds);
            for(auto& s:surfaces)
            {
                const auto& status=*world.Diagnostics(s.input.instance);const auto& positions=*world.PresentationPositions(s.input.instance);
                const float stretch=MeasuredStretch(world.MeasureStretchRatio(s.input.instance));
                const bool invalid=!status.diagnostic.empty()||status.state!=VansClothInstanceState::Active;
                s.diagnosticFrames+=invalid?1u:0u;diagnosticFrames+=invalid?1u:0u;s.stretch=std::max(s.stretch,stretch);
                VansClothSurfacePositions(*s.mesh,positions,s.input.rootWorld,s.surfaceScratch,s.rendered);
                const auto& rendered=s.rendered;
                for(const auto& p:rendered)
                    Check(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z),"Source Cloth render surface became nonfinite");
                float renderStretch=1;
                for(const auto& edge:s.renderEdges)
                {
                    const auto displayLength=glm::distance(rendered[edge.a],rendered[edge.b]);
                    const auto ratio=displayLength/edge.restLength;
                    s.renderQuality=s.renderQuality && VansTests::ClothRenderEdgeWithinVisualLimits(displayLength,edge.restLength);
                    if(ratio>1.25f)s.maximumElongationAbovePrimaryLimit=std::max(s.maximumElongationAbovePrimaryLimit,displayLength-edge.restLength);
                    renderStretch=std::max(renderStretch,ratio);
                    if(ratio>s.renderStretch)
                    {
                        s.renderStretch=ratio;
                        s.worstRenderEdge={{"frame",frame},{"vertices",{edge.a,edge.b}},
                            {"restLength",edge.restLength},{"displayLength",glm::distance(rendered[edge.a],rendered[edge.b])}};
                    }
                }
                s.renderStretch=std::max(s.renderStretch,renderStretch);
                for(unsigned pin=0;pin<s.mesh->pinnedParticles.size();++pin)
                    s.pinError=std::max(s.pinError,glm::distance(positions[s.mesh->pinnedParticles[pin]],s.input.pinnedWorld[pin]));
                double mean=0;unsigned free=0;
                for(unsigned p=0;p<positions.size();++p)
                {
                    Check(std::isfinite(positions[p].x)&&std::isfinite(positions[p].y)&&std::isfinite(positions[p].z),"Source Cloth became nonfinite");
                    if(s.mesh->initialWorldParticles[p].w>0){mean+=positions[p].z;++free;}
                }
                mean/=free;
                if(frame>=frames/2-20 && frame<frames/2)s.firstMean+=mean/20;
                if(frame>=frames-20)s.lastMean+=mean/20;
                result["samples"].push_back({{"frame",frame},{"name",s.name},{"steps",status.steps},{"substeps",status.substeps},
                    {"nativeIterations",status.nativeIterations},{"droppedSeconds",status.droppedSeconds},
                    {"renderStretch",renderStretch},
                    {"stretch",stretch},{"meanZ",mean},{"diagnostic",status.diagnostic}});
            }
            if(frame%30==0)std::cout<<"[ClothSource] frame="<<frame<<" advanceMs="<<milliseconds<<" diagnosticFrames="<<diagnosticFrames<<std::endl;
        }
        result["surfaces"]=Json::array();bool accepted=diagnosticFrames==0;
        for(const auto& s:surfaces)
        {
            const auto response=(s.lastMean-s.firstMean)*weather.directionZ;
            accepted=accepted && s.pinError<.001f && s.stretch<1.25f && s.renderQuality && response>.002;
            result["surfaces"].push_back({{"name",s.name},{"particles",s.mesh->initialWorldParticles.size()},
                {"renderVertices",s.mesh->restLocalVertices.size()},{"maximumRenderStretch",s.renderStretch},
                {"worstRenderEdge",s.worstRenderEdge},
                {"visualEdgeLimitsPassed",s.renderQuality},{"maximumElongationAbovePrimaryLimitMeters",s.maximumElongationAbovePrimaryLimit},
                {"pinError",s.pinError},{"maximumStretch",s.stretch},{"windResponseMeters",response},{"diagnosticFrames",s.diagnosticFrames}});
        }
        result["accepted"]=accepted;result["diagnosticFrames"]=diagnosticFrames;
        result["visualEdgeLimits"]={{"primaryStretchRatio",1.25},{"smallDetailMaximumStretchRatio",1.5},{"smallDetailMaximumElongationMeters",.01}};
        std::ofstream(output/"cloth-source-physics.json")<<result.dump(2)<<'\n';
        if(captureProfile){profiler.BeginFrame();profiler.EndFrame();profiler.SetCaptureEnabled(false);profiler.DumpTraceJson(output.string().c_str());}
        std::cout<<"CLOTH_SOURCE_PHYSICS_"<<(accepted?"PASS":"FAIL")<<" instances=45 frames="<<frames<<" diagnostics="<<diagnosticFrames<<std::endl;
        return accepted;
    }
    catch(const std::exception& error){std::cerr<<"CLOTH_SOURCE_PHYSICS_ERROR: "<<error.what()<<std::endl;return false;}
}

void TestClothMeshImportGpu(VansGraphics::VansVKDevice& device,const std::string& sourcePath,
    const std::string& reportPath)
{
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    Check(std::filesystem::is_regular_file(sourcePath),"Cloth import fixture source is missing");
    std::string fingerprint,error;
    Vans::VansFileFingerprint before,after;
    Check(Vans::ComputeFileFingerprint(sourcePath,before,&error),error);
    Check(Vans::ProbeModelSourceSectionCount(sourcePath)==1,"Cloth import fixture requires one actual submesh");
    VansGraphics::VansMesh mesh(true,false);
    mesh.LoadMesh(device.GetLogicDevice(),device.GetGraphicsQueue(),
        &device.GetImmediateGraphicsCommandBuffer(),sourcePath,true);
    Check(mesh.HasCPUPlacementData() && mesh.GetMeshVertexStride()==24 && mesh.GetIndexCount()>0,
        "Cloth import lost CPU topology, tangent layout or GPU geometry");
    const auto& raw=mesh.GetMeshRawPositionData();const auto& uv=mesh.GetMeshRawTexCoordData();
    const auto& indices=mesh.GetMeshTriangleIndex();
    VansEngine::VansClothMeshInput input{&raw,&uv,&indices,mesh.GetMeshVertexCount(),mesh.GetMeshVertexStride(),glm::mat4(1)};
    Check(VansEngine::VansClothGeometryFingerprint(input,fingerprint,error),error);
    Check(Vans::ComputeFileFingerprint(sourcePath,after,&error),error);
    Check(before.size==after.size && before.contentHash==after.contentHash && before.writeTime==after.writeTime,
        "Cloth source changed during native import");
    nlohmann::json vertices=nlohmann::json::array();
    for(std::uint32_t v=0;v<mesh.GetMeshVertexCount();++v)
        vertices.push_back({{"position",{raw[v*8],raw[v*8+1],raw[v*8+2]}},
            {"normal",{raw[v*8+4],raw[v*8+5],raw[v*8+6]}},{"uv",{uv[v*2],uv[v*2+1]}}});
    const auto parent=std::filesystem::path(reportPath).parent_path();
    if(!parent.empty())std::filesystem::create_directories(parent);
    std::ofstream report(reportPath);
    report<<nlohmann::json{{"source",sourcePath},{"vertexStride",mesh.GetMeshVertexStride()},
        {"sourceBytes",after.size},{"sourceFnv1a64",after.contentHash},
        {"vertexCount",mesh.GetMeshVertexCount()},{"geometryFingerprint",fingerprint},
        {"generateTangents",true},{"scaleFactor",1},{"vertices",vertices},{"indices",indices}}.dump(2);
    Check(bool(report),"Cloth imported mesh report could not be written");
    std::cout<<"CLOTH_MESH_IMPORT_PASS vertices="<<mesh.GetMeshVertexCount()<<" triangles="<<indices.size()/3
        <<" fingerprint="<<fingerprint<<'\n';
}

void TestHangingClothSceneGpu(VansGraphics::VansVKDevice& device,const std::string& projectRoot,
    const std::string& scenePath,const std::string& artifactDirectory,bool play,const std::string& optionsPath)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    std::filesystem::create_directories(artifactDirectory);
    nlohmann::json options=nlohmann::json::object();
    if(!optionsPath.empty())
    {
        std::ifstream input(optionsPath);Check(bool(input),"Hanging Cloth options file missing");input>>options;
    }
    ClothEditorFrameSource frameSource;
    auto fixtureOwner=std::make_unique<VansTests::ScenePreviewFixture>(device,&frameSource);
    auto& fixture=*fixtureOwner;frameSource.scene=&fixture.scene;
    fixture.Load(projectRoot,scenePath,false,play?RuntimeSceneLoadMode::Runtime:RuntimeSceneLoadMode::Editor);
    if(options.contains("previewExposureCompensation"))
    {
        auto post=fixture.api.GetPostProcessSettings();Check(post.available,"Hanging Cloth post process unavailable");
        std::get<bool>(Vans::EditorAPI::FindPostProcessField(post,"exposure.enableAutoExposure")->value)=false;std::get<float>(Vans::EditorAPI::FindPostProcessField(post,"exposure.exposureCompensation")->value)=options.at("previewExposureCompensation").get<float>();
        fixture.api.ApplyPostProcessSettings(post);
    }
    auto& world=*fixture.scene.GetRuntimeWorld();
    auto* storage=world.FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    Check(storage!=nullptr,"Hanging scene has no Cloth storage");
    struct Surface
    {
        VansRenderNode* node=nullptr;
        Vans::VansComponentHandle component;
        std::vector<glm::vec4> initial;
        std::unordered_set<unsigned> pinned;
        float maximumPinError=0,maximumDisplacement=0,maximumStretch=1,maximumSolverStretch=1;
        bool visualEdgesValid=true;
        nlohmann::json worstEdge;
        double negativeMean=0,positiveMean=0;
        unsigned diagnosticFrames=0;
    };
    std::vector<Surface> surfaces;
    std::vector<std::string> drawNames;
    std::unordered_map<std::string,VansClothRenderBinding*> bindings;
    std::string error;
    for(auto* node:fixture.scene.GetOpaqueRenderNodes()) if(node && node->m_ClothRenderBinding)
    {
        Check(fixture.scene.GetRayTracingGeometry().MeshIndex(node)<0,
            "Cloth simulation geometry unexpectedly participates in ray tracing");
        Surface surface;surface.node=node;
        surface.component=world.FindComponentOwnedBy(world.Entities().FindByGuid(node->m_EntityGuid),Vans::VansRuntimeComponentType_Cloth);
        const auto* value=storage->Get(surface.component);Check(value!=nullptr,"Hanging Cloth component missing");
        Check(!value->config.animationSource && !value->config.pins.empty(),"Hanging Cloth needs explicit Transform suspension pins");
        ClothAuthoringMesh authoring;Check(fixture.api.GetClothAuthoringMesh(node->m_EntityGuid,authoring,error),error);
        Check(authoring.fingerprint==value->config.geometryFingerprint,"Hanging Cloth native fingerprint differs");
        for(const auto& pin:value->config.pins)surface.pinned.insert(pin.vertex);
        for(const auto& group:value->config.weldGroups)
        {
            const bool pinned=std::any_of(group.begin(),group.end(),[&](auto v){return surface.pinned.count(v)>0;});
            if(pinned)for(auto v:group)surface.pinned.insert(v);
        }
        Check(surface.pinned.size()<authoring.positions.size(),"Suspension pinned the entire garment");
        if(!play)Check(fixture.api.SetClothPreview(node->m_EntityGuid,true,true,error),error);
        surfaces.push_back(std::move(surface));drawNames.push_back(node->m_NodeName);
        bindings.emplace(node->m_EntityGuid,node->m_ClothRenderBinding);
    }
    Check(!surfaces.empty(),"Hanging scene imported no Cloth surfaces");
    if(options.contains("expectedInstances"))
        Check(surfaces.size()==options.at("expectedInstances").get<std::size_t>(),"Hanging Cloth instance count differs from the authored scene");
    fixture.camera.DetachTransformPreservingPose();
    auto view=fixture.camera.CaptureView();view.pose.position={-4.5f,1.25f,7};
    view.pose.rotationDegrees={0,glm::degrees(std::atan2(-7.f,4.5f)),0};view.lens.nearClip=.1f;view.lens.fieldOfView=55;
    if(options.contains("camera"))
    {
        const auto& camera=options.at("camera");
        const auto& position=camera.at("position");const auto& rotation=camera.at("rotationDegrees");
        view.pose.position={position.at(0).get<float>(),position.at(1).get<float>(),position.at(2).get<float>()};
        view.pose.rotationDegrees={rotation.at(0).get<float>(),rotation.at(1).get<float>(),rotation.at(2).get<float>()};
        view.lens.fieldOfView=camera.at("fieldOfView").get<float>();
    }
    fixture.camera.ApplyView(view);
    auto accepted=std::make_shared<AcceptedClothFrames>();
    VansTests::ClothReferenceCache referenceCache;
    const auto render=[&](double delta,bool capture,const std::string& label)
    {
        const auto start=std::chrono::steady_clock::now();
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        frameSource.gameplayDelta=play?delta:0;frameSource.renderDelta=delta;
        Check(fixture.renderer.BeginFrame(fixture.camera),"Hanging Cloth frame preparation failed");
        const auto preparedAt=std::chrono::steady_clock::now();
        const auto frames=referenceCache.Evaluate(fixture.renderer.GetOpenFrameForDiagnostics()->Scene().cloth);
        const auto ticket=fixture.renderer.SubmitFrame(std::make_unique<ClothEditorOverlay>(drawNames,surfaces.size()));
        Check(bool(ticket) && fixture.renderer.WaitForIdle(),"Hanging Cloth frame submit failed");
        const auto submittedAt=std::chrono::steady_clock::now();
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VerifyClothUploads>(bindings,accepted)),
            "Hanging Cloth actual GPU upload/history differs");
        if(capture)
            std::cout<<"[HangingClothFrameCost] label="<<label<<" prepareMs="
                <<std::chrono::duration<double,std::milli>(preparedAt-start).count()<<" submitWaitMs="
                <<std::chrono::duration<double,std::milli>(submittedAt-preparedAt).count()<<" readbackMs="
                <<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-submittedAt).count()<<std::endl;
        if(capture)Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
            std::filesystem::path(artifactDirectory)/(label+".ppm"))),"Hanging Cloth display capture failed");
        return frames;
    };
    for(const auto& frame:render(0,true,"rest"))
    {
        auto found=std::find_if(surfaces.begin(),surfaces.end(),[&](const auto& s){return s.node->m_EntityGuid==frame.entityGuid;});
        Check(found!=surfaces.end(),"Unowned hanging Cloth frame");found->initial=frame.geometry->currentWorldPositions;
    }
    auto wind=fixture.api.GetWindWeatherSettings();wind.directionX=0;wind.directionZ=-1;
    wind.speedMetersPerSecond=options.value("windSpeedMetersPerSecond",3.f);
    Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Hanging Cloth weather rejected");
    nlohmann::json samples=nlohmann::json::array();
    std::uint64_t steps=0;
    const unsigned Frames=options.value("frames",120u),Reverse=Frames/2,Average=20;
    Check(Frames>=60 && Frames<=600,"Hanging Cloth replay frame budget is invalid");
    for(unsigned index=0;index<Frames;++index)
    {
        if(index%30==0)std::cout<<"[HangingClothProgress] frame="<<index<<'/'<<Frames<<std::endl;
        if(index==Reverse)
        {
            wind.directionZ=1;Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Hanging Cloth weather reversal rejected");
        }
        const auto frames=render(1.0/60,(play && index%4==3) || index==59 || index==Reverse-1 || index==Reverse+59 || index==Frames-1,
            "frame_"+std::to_string(index));
        for(const auto& frame:frames)
        {
            auto found=std::find_if(surfaces.begin(),surfaces.end(),[&](const auto& s){return s.node->m_EntityGuid==frame.entityGuid;});
            Check(found!=surfaces.end(),"Unowned hanging Cloth simulation frame");auto& s=*found;
            const auto status=fixture.api.GetClothStatus(frame.entityGuid);steps+=status.steps;
            const float stretch=MeasuredStretch(status.maximumStretchRatio);
            s.maximumSolverStretch=std::max(s.maximumSolverStretch,stretch);
            if(!status.configured || !status.simulating || !status.diagnostic.empty())++s.diagnosticFrames;
            const auto& raw=s.node->m_Mesh->GetMeshRawPositionData();
            const auto& positions=frame.geometry->currentWorldPositions;
            Check(positions.size()==s.initial.size(),"Hanging Cloth vertex count changed");
            double mean=0;unsigned freeCount=0;
            for(unsigned v=0;v<positions.size();++v)
            {
                const auto p=glm::vec3(positions[v]);
                Check(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z),"Hanging Cloth nonfinite position");
                if(s.pinned.count(v))
                {
                    const auto expected=glm::vec3(frame.model*glm::vec4(raw[v*8],raw[v*8+1],raw[v*8+2],1));
                    s.maximumPinError=std::max(s.maximumPinError,glm::distance(expected,p));
                }
                else
                {
                    s.maximumDisplacement=std::max(s.maximumDisplacement,glm::distance(p,glm::vec3(s.initial[v])));
                    mean+=p.z;++freeCount;
                }
            }
            const auto& triangles=s.node->m_Mesh->GetMeshTriangleIndex();
            for(std::size_t t=0;t<triangles.size();t+=3)for(unsigned edge=0;edge<3;++edge)
            {
                const auto a=triangles[t+edge],b=triangles[t+(edge+1)%3];
                const auto rest=glm::length(glm::vec3(frame.model*glm::vec4(
                    raw[b*8]-raw[a*8],raw[b*8+1]-raw[a*8+1],raw[b*8+2]-raw[a*8+2],0)));
                if(rest>0)
                {
                    const auto length=glm::distance(glm::vec3(positions[a]),glm::vec3(positions[b]));
                    const auto ratio=length/rest;
                    s.visualEdgesValid=s.visualEdgesValid && VansTests::ClothRenderEdgeWithinVisualLimits(length,rest);
                    if(ratio>s.maximumStretch)
                    {
                        s.maximumStretch=ratio;
                        s.worstEdge={{"frame",index},{"vertices",{a,b}},{"restLength",rest},{"displayLength",length},
                            {"pinned",{s.pinned.count(a)>0,s.pinned.count(b)>0}}};
                    }
                }
            }
            if(index>=Reverse-Average && index<Reverse)s.negativeMean+=mean/freeCount/Average;
            if(index>=Frames-Average)s.positiveMean+=mean/freeCount/Average;
            samples.push_back({{"frame",index},{"entity",s.node->m_NodeName},{"steps",status.steps},
                {"substeps",status.substeps},{"stretch",stretch},{"diagnostic",status.diagnostic}});
        }
        if(index%30==29)for(const auto& s:surfaces)
            std::cout<<"[HangingClothSample] frame="<<index<<" entity="<<s.node->m_NodeName
                <<" pinError="<<s.maximumPinError<<" stretch="<<s.maximumStretch
                <<" solverStretch="<<s.maximumSolverStretch
                <<" freeDisplacement="<<s.maximumDisplacement<<" diagnostics="<<s.diagnosticFrames<<std::endl;
    }
    const auto beforePause=render(0,false,"pause");
    for(const auto& s:surfaces)Check(fixture.api.GetClothStatus(s.node->m_EntityGuid).steps==0,"Paused hanging Cloth advanced");
    const auto afterPause=render(0,false,"pause_again");
    Check(beforePause.size()==afterPause.size(),"Pause lost hanging Cloth instances");
    for(std::size_t i=0;i<beforePause.size();++i)
    {
        Check(beforePause[i].geometry->currentWorldPositions==afterPause[i].geometry->currentWorldPositions,"Paused hanging Cloth positions changed");
        Check(beforePause[i].geometry==afterPause[i].geometry,"Paused Cloth rebuilt unchanged immutable geometry");
    }
    {
        const auto& surface=surfaces.front();const auto guid=surface.node->m_EntityGuid;
        const auto original=fixture.api.GetRuntimeTransform(guid,RuntimeTransformSpace::World);
        Check(original.available,"Static Cloth root transform is unavailable");
        RuntimeEntityPreviewChange move;move.hasTransform=true;move.transform.entityGuid=guid;
        move.transform.space=RuntimeTransformSpace::World;move.transform.writeRotation=move.transform.writeScale=false;
        move.transform.position={original.position.x+.125f,original.position.y,original.position.z};
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(move),"Static Cloth root move failed");
        const auto moved=render(0,false,"static_pin_root_changed");
        const auto verifyPins=[&](const auto& frames)
        {
            const auto found=std::find_if(frames.begin(),frames.end(),[&](const auto& frame){return frame.entityGuid==guid;});
            Check(found!=frames.end(),"Static Cloth root move lost its frame");
            const auto& raw=surface.node->m_Mesh->GetMeshRawPositionData();
            for(const auto vertex:surface.pinned)
                Check(glm::distance(glm::vec3(found->geometry->currentWorldPositions[vertex]),
                    glm::vec3(found->model*glm::vec4(raw[vertex*8],raw[vertex*8+1],raw[vertex*8+2],1)))<.001f,
                    "Static Cloth root move reused obsolete world-space pins");
            return found->geometry;
        };
        const auto movedGeometry=verifyPins(moved);
        Check(verifyPins(render(0,false,"static_pin_root_unchanged"))==movedGeometry,
            "Unchanged static Cloth root rebuilt its presentation");
        move.transform.position=original.position;
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(move),"Static Cloth root restoration failed");
        verifyPins(render(0,false,"static_pin_root_restored"));
        std::cout<<"CLOTH_STATIC_PIN_INPUT_PASS unchanged=retained root_change=recomputed restore=preserved\n";
    }
    render(1.0/60,false,"resume");
    for(const auto& s:surfaces)Check(fixture.api.GetClothStatus(s.node->m_EntityGuid).steps>0,"Hanging Cloth resume did not advance");
    nlohmann::json metrics=nlohmann::json::array();
    for(const auto& s:surfaces)metrics.push_back({{"entity",s.node->m_NodeName},{"entityGuid",s.node->m_EntityGuid},{"renderVertices",s.initial.size()},
        {"maximumPinErrorMeters",s.maximumPinError},{"maximumFreeDisplacementMeters",s.maximumDisplacement},
        {"maximumPresentationStretch",s.maximumStretch},{"maximumSolverStretch",s.maximumSolverStretch},
        {"visualEdgeLimitsPassed",s.visualEdgesValid},
        {"worstEdge",s.worstEdge},{"diagnosticFrames",s.diagnosticFrames},
        {"negativeWindMeanZ",s.negativeMean},{"positiveWindMeanZ",s.positiveMean},
        {"windResponseMeters",s.positiveMean-s.negativeMean}});
    std::ofstream(std::filesystem::path(artifactDirectory)/"hanging-cloth-quality.json")<<nlohmann::json{
        {"mode",play?"Play":"EditorPreview"},{"frames",Frames},{"steps",steps},{"surfaces",metrics},{"samples",samples}}.dump(2);
    std::cout<<"[HangingClothQuality] "<<metrics.dump()<<'\n';
    Check(steps>0,"Hanging Cloth never simulated");
    for(const auto& s:surfaces)
    {
        Check(s.diagnosticFrames==0,"Hanging Cloth solver failed: "+s.node->m_NodeName);
        Check(s.maximumPinError<.001f,"Hanging Cloth suspension drifted: "+s.node->m_NodeName);
        Check(s.visualEdgesValid,"Hanging Cloth has visible edge stretching/tearing: "+s.node->m_NodeName);
        Check(s.maximumSolverStretch<1.25f,"Hanging Cloth physical constraints overstretched: "+s.node->m_NodeName);
        Check(s.maximumDisplacement>.002f && s.positiveMean-s.negativeMean>VansTests::ClothMinimumWindResponseMeters,
            "Hanging Cloth did not respond to weather reversal: "+s.node->m_NodeName);
    }
    std::cout<<"HANGING_CLOTH_SCENE_PASS mode="<<(play?"Play":"EditorPreview")<<" instances="<<surfaces.size()<<'\n';
}

void TestClothEditorPlayGpu(VansGraphics::VansVKDevice& device,const std::string& projectRoot,
    const std::string& scenePath,const std::string& artifactDirectory,bool play)
{
    using namespace VansGraphics;
    using namespace Vans::EditorAPI;
    using VansTests::Check;
    VANS_INIT_MAIN_THREAD();VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    VerifyClothCharacterPrefab(projectRoot);
    ClothEditorFrameSource frameSource;
    VansTests::ScenePreviewFixture fixture(device,&frameSource);frameSource.scene=&fixture.scene;
    fixture.Load(projectRoot,scenePath,false,play?RuntimeSceneLoadMode::Runtime:RuntimeSceneLoadMode::Editor);
    std::vector<VansRenderNode*> nodes;
    for(auto* node:fixture.scene.GetOpaqueRenderNodes())
        if(node && node->m_ClothRenderBinding) nodes.push_back(node);
    Check(nodes.size()==2,"Hair+Cloth fixture requires two independent Cloth ModelRenderers");
    auto& world=*fixture.scene.GetRuntimeWorld();
    auto* storage=world.FindStorage<Vans::VansRuntimeClothComponent>(Vans::VansRuntimeComponentType_Cloth);
    Check(storage!=nullptr,"Typed Cloth storage was not created");
    std::vector<Vans::VansComponentHandle> components;
    std::vector<VansEngine::VansClothInstanceHandle> instances;
    std::vector<VansClothRenderBinding*> bindings;
    std::string error;
    for(auto* node:nodes)
    {
        const auto component=world.FindComponentOwnedBy(world.Entities().FindByGuid(node->m_EntityGuid),Vans::VansRuntimeComponentType_Cloth);
        const auto* value=storage->Get(component);Check(value!=nullptr,"Cloth typed component missing");
        ClothAuthoringMesh mesh;
        Check(fixture.api.GetClothAuthoringMesh(node->m_EntityGuid,mesh,error),error);
        Check(mesh.fingerprint==value->config.geometryFingerprint && mesh.positions.size()==525,
            "Formal Cloth fingerprint differs from the actual engine importer");
        Check(value->config.pins.size()==21,"Formal Cloth top edge pins were not imported");
        components.push_back(component);instances.push_back(value->instance);bindings.push_back(node->m_ClothRenderBinding);
        if(!play) Check(fixture.api.SetClothPreview(node->m_EntityGuid,true,true,error),error);
    }
    Check(instances[0]!=instances[1] && bindings[0]!=bindings[1],"Cloth instances share mutable ownership");
    auto view=fixture.camera.CaptureView();
    fixture.camera.DetachTransformPreservingPose();
    view.pose.position=(glm::vec3(nodes[0]->GetTransformMatrix()[3])+glm::vec3(nodes[1]->GetTransformMatrix()[3]))*.5f+glm::vec3(0,1,4.5f);
    view.pose.rotationDegrees={0,-90,0};view.lens.nearClip=.01f;view.lens.fieldOfView=55;
    fixture.camera.ApplyView(view);
    std::vector<std::string> drawNames;
    std::unordered_map<std::string,VansClothRenderBinding*> readbackBindings;
    for(auto* node:nodes) {drawNames.push_back(node->m_NodeName);readbackBindings.emplace(node->m_EntityGuid,node->m_ClothRenderBinding);}
    auto acceptedFrames=std::make_shared<AcceptedClothFrames>();
    VansEngine::VansCharacterControllerNode* controller=nullptr;
    VansAnimationNode* animation=nullptr;
    if(play) for(const auto component:components)
    {
        const auto& config=storage->Get(component)->config;
        if(!config.animationSource) continue;
        auto* actor=fixture.scene.FindObjectByGuid(config.animationSource->entityGuid);
        auto* character=actor?actor->GetComponent<VansScriptCharacterControllerComponent>():nullptr;
        auto* animator=actor?actor->GetComponent<VansScriptAnimationComponent>():nullptr;
        controller=character?character->m_ControllerNode:nullptr;animation=animator?animator->m_AnimNode:nullptr;
    }
    Check(!play || (controller && animation),"Cloth Play fixture requires the actual character controller and animation");
    float gameplayTime=0,travel=0;
    double physicsAccumulator=0;
    glm::vec3 previousActor=controller?Vans::VansTransformStore::Read(controller->GetTransformID()).m_Position:glm::vec3(0);
    const float initialFacingYaw=controller?Vans::VansTransformStore::Read(controller->GetTransformID()).m_Rotation.y:0;
    unsigned capturedFrames=0;
    const auto render=[&](bool close=false,double gameplayDelta=0,double renderDelta=0,bool capture=true)
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        glm::vec3 minimum(1e9f),maximum(-1e9f);
        for(auto* node:nodes)
        {
            if(close && node!=nodes.front())continue;
            const auto& bounds=node->GetWorldBounds();minimum=glm::min(minimum,bounds.aabb.min);maximum=glm::max(maximum,bounds.aabb.max);
            const auto lo=node->m_Mesh->GetLocalBoundsMin(),hi=node->m_Mesh->GetLocalBoundsMax();
            for(unsigned corner=0;corner<8;++corner)
            {
                const auto p=glm::vec3(node->GetTransformMatrix()*glm::vec4(corner&1?hi.x:lo.x,corner&2?hi.y:lo.y,corner&4?hi.z:lo.z,1));
                minimum=glm::min(minimum,p);maximum=glm::max(maximum,p);
            }
        }
        auto camera=fixture.camera.CaptureView();
        camera.pose.position=(minimum+maximum)*.5f+glm::vec3(0,0,glm::length(maximum-minimum)*1.3f+.5f);
        camera.pose.rotationDegrees={0,-90,0};fixture.camera.ApplyView(camera);
        frameSource.gameplayDelta=gameplayDelta;frameSource.renderDelta=renderDelta;
        Check(fixture.renderer.BeginFrame(fixture.camera),"Cloth render preparation failed");
        const auto prepared=VansTests::EvaluateClothReferences(fixture.renderer.GetOpenFrameForDiagnostics()->Scene().cloth);
        for(auto* node:nodes) if(node->m_ClothRenderBinding && readbackBindings.count(node->m_EntityGuid))
            readbackBindings[node->m_EntityGuid]=node->m_ClothRenderBinding;
        const auto ticket=fixture.renderer.SubmitFrame(std::make_unique<ClothEditorOverlay>(close?std::vector<std::string>{nodes.front()->m_NodeName}:drawNames,readbackBindings.size()));
        Check(bool(ticket) && fixture.renderer.WaitForIdle(),"Cloth frame submit failed");
        const auto outcome=fixture.renderer.GetFrameOutcome(ticket.frameId);
        Check(outcome && outcome->status==VansRenderFrameStatus::PresentQueued,"Cloth frame was not presented");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VerifyClothUploads>(readbackBindings,acceptedFrames)),"Cloth GPU geometry verification failed");
        if(capture) Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
            std::filesystem::path(artifactDirectory)/(std::string(close?"cloth_close_":"cloth_frame_")+std::to_string(capturedFrames++)+".ppm"))),"Cloth display readback failed");
        return prepared;
    };
    render();
    nlohmann::json authoringTransforms=nlohmann::json::array();
    const auto matrixJson=[](const glm::mat4& matrix)
    {
        nlohmann::json result=nlohmann::json::array();
        for(int row=0;row<4;++row) result.push_back({matrix[0][row],matrix[1][row],matrix[2][row],matrix[3][row]});
        return result;
    };
    for(std::size_t i=0;i<nodes.size();++i)
    {
        nlohmann::json transform{{"entity",nodes[i]->m_NodeName},{"meshWorld",matrixJson(nodes[i]->GetTransformMatrix())}};
        const auto& config=storage->Get(components[i])->config;
        if(config.animationSource)
        {
            const auto* source=fixture.scene.FindObjectByGuid(config.animationSource->entityGuid);
            transform["sourceWorld"]=matrixJson(Vans::VansTransformStore::Read(source->m_TransformID).GetModelMatrix());
        }
        authoringTransforms.push_back(std::move(transform));
    }
    std::filesystem::create_directories(artifactDirectory);
    std::ofstream(std::filesystem::path(artifactDirectory)/"cloth-authoring-transforms.json")<<authoringTransforms.dump(2);
    std::vector<std::vector<glm::vec4>> initial;
    float maximumDisplacement=0,maximumStretch=1,maximumInitialStretch=1,maximumPresentationStretch=1,maximumCorrection=0,maximumPinRootError=0;
    unsigned firstOverstretch=std::numeric_limits<unsigned>::max(),integrationBudgetFailures=0;
    std::uint64_t totalSteps=0;
    nlohmann::json samples=nlohmann::json::array();
    double minimumCollisionGap=1e9;
    std::uint64_t nearContacts=0;
    float negativeWindMeanZ=0,positiveWindMeanZ=0;
    auto wind=fixture.api.GetWindWeatherSettings();
    wind.directionX=0;wind.directionZ=-1;wind.speedMetersPerSecond=4;
    Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Cloth weather setup rejected");
    const unsigned frameCount=play?480:180,reverseFrame=frameCount/2;
    for(unsigned frame=0;frame<frameCount;++frame)
    {
        VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
        if(frame==reverseFrame)
        {
            wind.directionZ=1;
            Check(fixture.api.ApplyWindWeatherSettings(wind).accepted,"Cloth weather reversal rejected");
        }
        const double delta=(frame%3==0?1.0/24:frame%3==1?1.0/60:1.0/144);
        gameplayTime+=float(delta);
        if(!play && frame==60)
        {
            for(auto* node:nodes) Check(fixture.api.SetClothPreview(node->m_EntityGuid,true,true,error),error);
            frameSource.gameplayDelta=frameSource.renderDelta=0;frameSource.rejectPreparedFrame=true;
            Check(!fixture.renderer.BeginFrame(fixture.camera),"Cloth reset frame was not rejected before RenderThread staging");
        }
        if(play)
        {
            Vans::VansCharacterMotionIntent intent;intent.valid=true;intent.hasFacing=true;
            intent.desiredSpeed=gameplayTime<1 || gameplayTime>8.5f?0:gameplayTime<3?2.0f:6.0f;
            intent.moveInputLocal=gameplayTime<6?glm::vec2(0,1):glm::vec2(1,0);
            intent.movementReferenceYaw=initialFacingYaw;
            intent.desiredFacingYaw=initialFacingYaw+(gameplayTime<6?0:90);
            fixture.scene.UpdatePhysicsTransforms();controller->SetMotionIntent(intent);
            auto* graph=animation->GetController();
            graph->SetFloat("Speed",intent.desiredSpeed/7);graph->SetFloat("Direction",gameplayTime<6?0:-1.5707963f);
            graph->SetInt("MoveState",intent.desiredSpeed==0?0:intent.desiredSpeed>3?2:1);
            fixture.scene.PrepareCharacterLocomotion(float(delta));fixture.scene.UpdateCharControllerTransforms();
            physicsAccumulator+=delta;
            auto& physics=VansEngine::VansPhysicsSystem::GetInstance();
            while(physicsAccumulator>=1.0/60)
            {
                std::lock_guard<std::mutex> lock(physics.GetSimulationMutex());
                auto* native=VansEngine::VansPhysicsNativeAccess::Scene(physics);native->simulate(1.f/60);native->fetchResults(true);
                physicsAccumulator-=1.0/60;
            }
            const auto position=Vans::VansTransformStore::Read(controller->GetTransformID()).m_Position;
            travel+=glm::length(position-previousActor);previousActor=position;
        }
        // One production extraction per submitted frame: rendering must not
        // evaluate animation again at dt=0 after a manually advanced pose.
        const bool close=play && frame%60!=0;
        const auto prepared=render(close,play?delta:0,delta,frame==0 || frame%30==29);
        Check(prepared.size()==2,"Cloth immutable frame extraction incomplete");
        std::unordered_map<std::string,nlohmann::json> presentationQuality;
        if(frame==0) for(const auto& cloth:prepared) initial.push_back(cloth.geometry->currentWorldPositions);
        for(std::size_t i=0;i<prepared.size();++i)
        {
            const auto& cloth=prepared[i];
            Check(cloth.geometry->currentWorldPositions.size()==525 && !cloth.geometry->simulatedVertices.empty(),"Cloth presentation lost original vertices");
            for(std::size_t v=0;v<cloth.geometry->currentWorldPositions.size();++v)
            {
                const auto p=cloth.geometry->currentWorldPositions[v];
                Check(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z),"Cloth produced nonfinite vertices");
                maximumDisplacement=std::max(maximumDisplacement,glm::length(glm::vec3(p-initial[i][v])));
            }
            const auto component=world.FindComponentOwnedBy(world.Entities().FindByGuid(cloth.entityGuid),Vans::VansRuntimeComponentType_Cloth);
            const auto& config=storage->Get(component)->config;
            auto* renderNode=fixture.scene.FindPrimaryRenderNodeByEntityGuid(cloth.entityGuid);
            if(frame==0)
            {
                ClothAuthoringMesh authoring;
                Check(fixture.api.GetClothAuthoringMesh(cloth.entityGuid,authoring,error),error);
                Check(authoring.positions.size()==cloth.geometry->currentWorldPositions.size() &&
                    authoring.worldPositions.size()==cloth.geometry->currentWorldPositions.size() &&
                    authoring.triangles.size()==renderNode->m_Mesh->GetMeshTriangleIndex().size() &&
                    std::equal(authoring.triangles.begin(),authoring.triangles.end(),renderNode->m_Mesh->GetMeshTriangleIndex().begin()),
                    "Cloth authoring surface lost source topology");
                for(std::size_t vertex=0;vertex<authoring.worldPositions.size();++vertex)
                {
                    const auto& p=authoring.worldPositions[vertex];
                    Check(glm::distance(glm::vec3(p.x,p.y,p.z),glm::vec3(cloth.geometry->currentWorldPositions[vertex]))<.001f,
                        "Cloth authoring surface differs from the rendered surface beyond vertex packing precision");
                }
                Check(authoring.collisionSpheres.size()==config.spheres.size() &&
                    authoring.capsuleSpherePairs.size()==config.capsules.size()*2,"Cloth authoring collision surface is incomplete");
            }
            const auto& raw=renderNode->m_Mesh->GetMeshRawPositionData();
            float pinRootError=0;
            // Both fixtures bind their complete pin row to their follow root:
            // the Role uses that same spine bone, the Free panel uses Transform.
            for(const auto& pin:config.pins)
            {
                const auto v=pin.vertex;
                const auto expected=glm::vec3(cloth.model*glm::vec4(raw[v*8],raw[v*8+1],raw[v*8+2],1));
                pinRootError=std::max(pinRootError,glm::distance(expected,glm::vec3(cloth.geometry->currentWorldPositions[v])));
            }
            maximumPinRootError=std::max(maximumPinRootError,pinRootError);
            const auto& triangles=renderNode->m_Mesh->GetMeshTriangleIndex();
            float presentationStretch=1;
            nlohmann::json worstEdge;
            for(std::size_t triangle=0;triangle<triangles.size();triangle+=3) for(unsigned edge=0;edge<3;++edge)
            {
                const auto a=triangles[triangle+edge],b=triangles[triangle+(edge+1)%3];
                const glm::vec3 restA(raw[a*8],raw[a*8+1],raw[a*8+2]),restB(raw[b*8],raw[b*8+1],raw[b*8+2]);
                const auto rest=glm::length(glm::vec3(cloth.model*glm::vec4(restB-restA,0)));
                if(rest<=0)continue;
                const auto ratio=glm::distance(glm::vec3(cloth.geometry->currentWorldPositions[a]),glm::vec3(cloth.geometry->currentWorldPositions[b]))/rest;
                if(ratio>presentationStretch)
                {
                    presentationStretch=ratio;
                    const auto p=cloth.geometry->currentWorldPositions[a],q=cloth.geometry->currentWorldPositions[b];
                    worstEdge={{"vertices",{a,b}},{"worldA",{p.x,p.y,p.z}},{"worldB",{q.x,q.y,q.z}},
                        {"restA",{restA.x,restA.y,restA.z}},{"restB",{restB.x,restB.y,restB.z}}};
                }
            }
            maximumPresentationStretch=std::max(maximumPresentationStretch,presentationStretch);
            presentationQuality[cloth.entityGuid]={{"stretch",presentationStretch},{"pinRootError",pinRootError},{"edge",std::move(worstEdge)}};
            std::vector<glm::vec4> spheres;
            for(const auto& sphere:config.spheres)
            {
                const auto* proxy=fixture.scene.FindObjectByGuid(sphere.entityGuid);
                Check(proxy!=nullptr,"Manual Cloth collision proxy disappeared");
                const auto matrix=Vans::VansTransformStore::Read(proxy->m_TransformID).GetModelMatrix();
                const float scale=std::max({glm::length(glm::vec3(matrix[0])),glm::length(glm::vec3(matrix[1])),glm::length(glm::vec3(matrix[2]))});
                spheres.emplace_back(glm::vec3(matrix[3]),sphere.radius*scale);
            }
            for(const auto& p:cloth.geometry->currentWorldPositions) if(!spheres.empty())
            {
                double gap=1e9;
                for(const auto& sphere:spheres) gap=std::min(gap,glm::length(glm::dvec3(p)-glm::dvec3(sphere))-sphere.w);
                for(const auto& capsule:config.capsules)
                {
                    const auto a=std::find_if(config.spheres.begin(),config.spheres.end(),[&](const auto& sphere){return sphere.id==capsule.sphereA;})-config.spheres.begin();
                    const auto b=std::find_if(config.spheres.begin(),config.spheres.end(),[&](const auto& sphere){return sphere.id==capsule.sphereB;})-config.spheres.begin();
                    gap=std::min(gap,CapsuleGap(glm::vec3(p),spheres.at(a),spheres.at(b)));
                }
                minimumCollisionGap=std::min(minimumCollisionGap,gap-config.settings.thickness);
                if(gap<config.settings.thickness+.005) ++nearContacts;
            }
            if(!config.animationSource && (frame==reverseFrame-1 || frame==frameCount-1))
            {
                float mean=0;for(const auto& p:cloth.geometry->currentWorldPositions) mean+=p.z/cloth.geometry->currentWorldPositions.size();
                (frame==reverseFrame-1?negativeWindMeanZ:positiveWindMeanZ)=mean;
            }
        }
        for(auto* node:nodes)
        {
            const auto status=fixture.api.GetClothStatus(node->m_EntityGuid);
            const float stretch=MeasuredStretch(status.maximumStretchRatio);
            Check(status.configured && status.simulating,"Cloth failed at frame "+std::to_string(frame)+" ("+node->m_NodeName+"): "+status.diagnostic);
            if(!status.diagnostic.empty())
            {
                if(integrationBudgetFailures++==0)
                    std::cout<<"[ClothIntegrationBudget] frame="<<frame<<" entity="<<node->m_NodeName<<" "<<status.diagnostic<<'\n';
            }
            totalSteps+=status.steps;
            maximumStretch=std::max(maximumStretch,stretch);
            maximumCorrection=std::max(maximumCorrection,status.maximumPresentationCorrection);
            if(play && frame>0) Check(fixture.scene.GetClothStatus(node->m_EntityGuid).simulation.resetReason==VansEngine::VansClothResetReason::None,
                "Cloth reset during continuous character movement");
            samples.push_back({{"frame",frame},{"entity",node->m_NodeName},{"steps",status.steps},{"substeps",status.substeps},
                {"stretch",stretch},{"correction",status.maximumPresentationCorrection},{"diagnostic",status.diagnostic},
                {"presentation",presentationQuality.at(node->m_EntityGuid)},
                {"rootWorld",matrixJson(node->GetTransformMatrix())}});
            if(frame==0)maximumInitialStretch=std::max(maximumInitialStretch,stretch);
            if(stretch>=1.25f && firstOverstretch==std::numeric_limits<unsigned>::max())firstOverstretch=frame;
        }
        if(frame==firstOverstretch)
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VansTests::CaptureEditorFrame>(
                std::filesystem::path(artifactDirectory)/("cloth_failure_"+std::to_string(frame)+".ppm"))),"Cloth failure display readback failed");
    }
    Check(totalSteps>0 && maximumDisplacement>.002f,"Cloth did not react to time and weather");
    Check(!play || travel>10,"Cloth Play fixture did not exercise actual character locomotion");
    std::cout<<"[ClothQuality] minCollisionGap="<<minimumCollisionGap<<" nearContacts="<<nearContacts
        <<" windMeanZ="<<negativeWindMeanZ<<" -> "<<positiveWindMeanZ<<'\n';
    std::ofstream(std::filesystem::path(artifactDirectory)/"cloth-quality.json")<<nlohmann::json{
        {"minimumCollisionGap",minimumCollisionGap},{"nearContacts",nearContacts},{"maximumStretchRatio",maximumStretch},
        {"maximumPresentationStretchRatio",maximumPresentationStretch},{"maximumPinRootError",maximumPinRootError},
        {"integrationBudgetFailures",integrationBudgetFailures},
        {"negativeWindMeanZ",negativeWindMeanZ},{"positiveWindMeanZ",positiveWindMeanZ},{"samples",samples}}.dump(2);
    Check(maximumStretch<1.25f && maximumInitialStretch<1.03f,
        "Cloth stretch quality failed: firstFrame="+std::to_string(maximumInitialStretch)+" maximum="+std::to_string(maximumStretch)+
        " firstFailureFrame="+std::to_string(firstOverstretch));
    Check(maximumPresentationStretch<1.25f,"Displayed Cloth stretch exceeded the same quality limit: "+std::to_string(maximumPresentationStretch));
    Check(maximumPinRootError<.001f,"Cloth pins drifted from their authored follow-root reference: "+std::to_string(maximumPinRootError));
    Check(integrationBudgetFailures==0,"Cloth reported integration budget failures: "+std::to_string(integrationBudgetFailures));
    Check(positiveWindMeanZ>negativeWindMeanZ+.05f,"Cloth did not follow the actual weather wind reversal");
    Check(nearContacts>0 && minimumCollisionGap>=-.001,"Manual character collision was not exercised or quantized Cloth penetrated its proxy");
    if(play)
    {
        render(true,0,1.0/30,false);
        for(auto* node:nodes) Check(fixture.api.GetClothStatus(node->m_EntityGuid).steps==0,"Paused Play advanced Cloth ticks");
        std::cout<<"CLOTH_PLAY_PAUSE_PASS steps=0 gpuHistory=verified\n";
    }
    VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
    const auto original=storage->Get(components.front())->config;
    auto edited=original;edited.settings.dragCoefficient=.75f;edited.settings.massPerArea=.3f;
    edited.settings.convergenceFrequencyHz=960;
    RuntimeEntityPreviewChange preview;
    const auto componentGuid=world.GetComponentHeader(components.front())->stableGuid;
    preview.clothComponentEdits.push_back({nodes.front()->m_EntityGuid,componentGuid,Vans::VansWriteClothData(edited)});
    auto rejectedBatch=preview;
    auto invalid=storage->Get(components.back())->config;invalid.settings.massPerArea=0;
    rejectedBatch.clothComponentEdits.push_back({nodes.back()->m_EntityGuid,world.GetComponentHeader(components.back())->stableGuid,Vans::VansWriteClothData(invalid)});
    Check(!fixture.api.ApplyRuntimeEntityPreviewChange(rejectedBatch) && storage->Get(components.front())->config.settings==original.settings,
        "Rejected Cloth batch partially changed its first component");
    Check(fixture.api.ApplyRuntimeEntityPreviewChange(preview),"Cloth response Apply failed");
    Check(storage->Get(components.front())->instance==instances.front() && nodes.front()->m_ClothRenderBinding==bindings.front() &&
        storage->Get(components.front())->config.settings.convergenceFrequencyHz==960,
        "Response edit recreated Cloth simulation or GPU ownership");
    preview.clothComponentEdits.front().data=Vans::VansWriteClothData(original);
    Check(fixture.api.ApplyRuntimeEntityPreviewChange(preview),"Cloth response restoration failed");
    if(!play)
    {
        Check(!original.spheres.empty(),"Cloth structural fixture needs manual collision proxies");
        const auto entityGuid=nodes.front()->m_EntityGuid;
        preview.clothComponentEdits.front().enabled=false;
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(preview),"Cloth disable failed");
        render(false,0,1.0/60,false);
        Check(!fixture.api.GetClothStatus(entityGuid).simulating && storage->Get(components.front())->instance==instances.front(),
            "Disabled Cloth remained in the solver or changed its instance identity");
        preview.clothComponentEdits.front().enabled=true;
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(preview),"Cloth re-enable failed");
        render(false,0,1.0/60,false);
        Check(fixture.api.GetClothStatus(entityGuid).simulating && storage->Get(components.front())->instance==instances.front(),
            "Cloth re-enable did not recover the existing owner");
        Check(bool(original.animationSource),"Cloth dependency fixture needs an animation source");
        RuntimeEntityPreviewChange sourceEnable;
        sourceEnable.componentEnabled.push_back({original.animationSource->entityGuid,original.animationSource->componentGuid,"Animation",false});
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(sourceEnable),"Cloth animation source disable failed");
        render(false,0,1.0/60,false);
        Check(!fixture.api.GetClothStatus(entityGuid).simulating && !fixture.api.GetClothStatus(entityGuid).diagnostic.empty(),
            "Disabled animation source did not freeze Cloth with a diagnostic");
        sourceEnable.componentEnabled.front().enabled=true;
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(sourceEnable),"Cloth animation source restoration failed");
        render(false,0,1.0/60,false);
        Check(fixture.api.GetClothStatus(entityGuid).simulating && fixture.api.GetClothStatus(entityGuid).diagnostic.empty() &&
            storage->Get(components.front())->instance==instances.front(),"Cloth animation source restoration changed ownership or remained unavailable");
        const auto freePosition=Vans::VansTransformStore::Read(nodes.back()->m_TransformID).m_Position;
        RuntimeEntityPreviewChange teleport;teleport.hasTransform=true;
        teleport.transform.entityGuid=nodes.back()->m_EntityGuid;teleport.transform.space=RuntimeTransformSpace::World;
        teleport.transform.position={freePosition.x+2,freePosition.y,freePosition.z};
        teleport.transform.writeRotation=teleport.transform.writeScale=false;
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(teleport),"Cloth teleport setup failed");
        render(false,0,1.0/60,false);
        Check(fixture.scene.GetClothStatus(nodes.back()->m_EntityGuid).simulation.resetReason==VansEngine::VansClothResetReason::Teleported,
            "Cloth teleport did not reset its integration history");
        teleport.transform.position={freePosition.x,freePosition.y,freePosition.z};
        Check(fixture.api.ApplyRuntimeEntityPreviewChange(teleport),"Cloth teleport restoration failed");
        render(false,0,1.0/60,false);
        auto structural=original;structural.spheres.front().radius*=.95f;
        auto structuralBatch=preview;
        structuralBatch.clothComponentEdits.front().data=Vans::VansWriteClothData(structural);
        auto unavailable=storage->Get(components.back())->config;
        unavailable.geometryFingerprint="0000000000000000";
        structuralBatch.clothComponentEdits.push_back({nodes.back()->m_EntityGuid,
            world.GetComponentHeader(components.back())->stableGuid,Vans::VansWriteClothData(unavailable)});
        Check(!fixture.api.ApplyRuntimeEntityPreviewChange(structuralBatch) &&
            storage->Get(components.front())->instance==instances.front() && nodes.front()->m_ClothRenderBinding==bindings.front(),
            "A rejected second topology candidate changed the first active Cloth owner");
        auto conflict=original;conflict.spheres.front().radius=1000;
        Vans::VansSceneClothConfig decodedConflict;
        Check(Vans::VansReadClothData(Vans::VansWriteClothData(conflict),decodedConflict,error),"Pin conflict fixture must pass schema validation first");
        auto conflictPreview=preview;
        conflictPreview.clothComponentEdits.front().data=Vans::VansWriteClothData(conflict);
        Check(!fixture.api.ApplyRuntimeEntityPreviewChange(conflictPreview) &&
            storage->Get(components.front())->instance==instances.front() && nodes.front()->m_ClothRenderBinding==bindings.front(),
            "A resolved pin inside its manual collision proxy was published");

        auto loaded=Vans::VansSceneDocumentLoader::Load(std::filesystem::path(projectRoot)/scenePath);
        Check(bool(loaded),"Cloth authoring document could not be loaded");
        auto& document=*loaded.document;
        Vans::VansSceneEditService edits(document);
        auto root=document.SerializedRootSnapshot();
        auto* entities=Vans::FindObjectField(root,"entities");
        const auto author=std::find_if(entities->arrayItems.begin(),entities->arrayItems.end(),
            [&](const auto& value){return Vans::ReadSerializedStringField(value,"id")==entityGuid;});
        Check(author!=entities->arrayItems.end(),"Cloth authoring entity disappeared");
        const auto proxyGuid=original.spheres.front().entityGuid;
        const auto proxyAuthor=std::find_if(entities->arrayItems.begin(),entities->arrayItems.end(),
            [&](const auto& value){return Vans::ReadSerializedStringField(value,"id")==proxyGuid;});
        Check(proxyAuthor!=entities->arrayItems.end(),"Manual proxy authoring entity disappeared");
        const auto oldProxy=world.Entities().FindByGuid(proxyGuid);
        Check(fixture.api.DestroyRuntimeEntity({proxyGuid}).destroyed,"Manual proxy dependency removal failed");
        render(false,0,1.0/60,false);
        Check(!fixture.api.GetClothStatus(entityGuid).simulating && !fixture.api.GetClothStatus(entityGuid).diagnostic.empty(),
            "Missing collision proxy did not freeze Cloth with a diagnostic");
        RuntimeSceneEntitiesCreateRequest restoreProxy;restoreProxy.sceneEntities.push_back(*proxyAuthor);
        const auto proxyRestored=fixture.api.CreateRuntimeSceneEntities(restoreProxy);
        Check(proxyRestored.created,proxyRestored.message);
        Check(world.Entities().FindByGuid(proxyGuid)!=oldProxy,"Restored collision dependency reused a stale entity generation");
        render(false,0,1.0/60,false);
        Check(fixture.api.GetClothStatus(entityGuid).simulating && fixture.api.GetClothStatus(entityGuid).diagnostic.empty(),
            "Same-GUID collision dependency did not rebuild its resolved binding");
        instances.front()=storage->Get(components.front())->instance;bindings.front()=nodes.front()->m_ClothRenderBinding;
        std::cout<<"CLOTH_LIFECYCLE_PASS disableEnable=preserved animationSource=freezeResume teleport=reset dependencyGeneration=rebound gpuHistory=verified\n";
        auto changedEntity=*author;
        auto* authorComponents=Vans::FindObjectField(changedEntity,"components");
        const auto authorCloth=std::find_if(authorComponents->arrayItems.begin(),authorComponents->arrayItems.end(),
            [](const auto& value){return Vans::ReadSerializedStringField(value,"type")=="Cloth";});
        Check(authorCloth!=authorComponents->arrayItems.end(),"Cloth authoring component disappeared");
        Vans::SetSerializedObjectField(*authorCloth,"data",Vans::VansWriteClothData(structural));
        Check(!Vans::RequiresRuntimeEntityRebuild(*author,changedEntity),"Cloth binding edits still reconstruct the whole entity");
        auto scalarEntity=*author;
        auto* scalarComponents=Vans::FindObjectField(scalarEntity,"components");
        for(auto& component:scalarComponents->arrayItems)
            if(Vans::ReadSerializedStringField(component,"type")=="Cloth")
                Vans::SetSerializedObjectField(component,"data",Vans::VansWriteClothData(edited));
        Check(bool(Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,scalarEntity)) &&
            storage->Get(components.front())->instance==instances.front(),"Authoring scalar Apply changed Cloth ownership");
        render();
        Check(bool(edits.Undo()) && storage->Get(components.front())->instance==instances.front(),"Authoring scalar Undo rebuilt Cloth");
        render();
        Check(bool(edits.Redo()) && storage->Get(components.front())->instance==instances.front(),"Authoring scalar Redo rebuilt Cloth");
        render();
        Check(bool(edits.Undo()),"Authoring scalar fixture restoration failed");
        render();
        const auto documentState=document.CurrentStateId();
        const auto top=fixture.scene.GetTopAS(0);
        auto* lighting=device.GetRayTracingContext().GetGIRegionRadianceAtlas(0);
        {
            ClothDescriptorFailure failure;
            Check(!Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,changedEntity),"Cloth raster candidate allocation failure was ignored");
        }
        Check(clothDescriptorFailures==1 && clothDescriptorCalls>=1 && document.CurrentStateId()==documentState && !edits.CanUndo() &&
            fixture.scene.GetTopAS(0)==top && device.GetRayTracingContext().GetGIRegionRadianceAtlas(0)==lighting &&
            storage->Get(components.front())->instance==instances.front() && nodes.front()->m_ClothRenderBinding==bindings.front(),
            "Cloth raster failure did not retain authoring, history and native/render ownership");
        render();
        const auto refresh=[&]()
        {
            readbackBindings[entityGuid]=nodes.front()->m_ClothRenderBinding;
            acceptedFrames->erase(entityGuid);
            components.front()=world.FindComponentByGuid(componentGuid,Vans::VansRuntimeComponentType_Cloth);
        };
        Check(bool(Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,changedEntity)),"Cloth structural Apply failed");
        Check(storage->Get(components.front())->instance!=instances.front() && fixture.scene.GetTopAS(0)==top &&
            device.GetRayTracingContext().GetGIRegionRadianceAtlas(0)==lighting,
            "Cloth structural Apply failed to replace its owner or rebuilt unrelated RT/GI geometry");
        refresh();render();
        Check(bool(edits.Undo()) && document.CurrentStateId()==documentState &&
            Vans::VansClothBindingsEqual(storage->Get(components.front())->config,original),"Cloth structural Undo failed");
        refresh();render();
        Check(bool(edits.Redo()) && storage->Get(components.front())->config.spheres.front().radius==structural.spheres.front().radius,
            "Cloth structural Redo failed");
        refresh();render();
        Check(bool(edits.Undo()),"Cloth fixture restoration failed");
        refresh();
        auto removedEntity=*author;
        auto* removedComponents=Vans::FindObjectField(removedEntity,"components");
        removedComponents->arrayItems.erase(std::remove_if(removedComponents->arrayItems.begin(),removedComponents->arrayItems.end(),
            [](const auto& value){return Vans::ReadSerializedStringField(value,"type")=="Cloth";}),removedComponents->arrayItems.end());
        {
            const auto beforeRemoval=storage->Get(components.front())->instance;
            const auto removalDocumentState=document.CurrentStateId();
            auto* beforeRemovalBinding=nodes.front()->m_ClothRenderBinding;
            ClothDescriptorFailure failure;
            Check(!Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,removedEntity),
                "Failed GI preparation for Cloth-to-static ownership transition was ignored");
            Check(clothDescriptorFailures==1 && document.CurrentStateId()==removalDocumentState &&
                storage->Get(components.front())->instance==beforeRemoval && nodes.front()->m_ClothRenderBinding==beforeRemovalBinding &&
                fixture.scene.GetTopAS(0)==top && device.GetRayTracingContext().GetGIRegionRadianceAtlas(0)==lighting,
                "Rejected Cloth-to-static transition partially published native, raster, AS, GI or authoring state");
        }
        Check(bool(Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,removedEntity)) && !nodes.front()->m_ClothRenderBinding &&
            !world.FindComponentByGuid(componentGuid,Vans::VansRuntimeComponentType_Cloth).IsValid(),"Cloth component removal failed");
        readbackBindings.erase(entityGuid);acceptedFrames->erase(entityGuid);
        drawNames.erase(std::remove(drawNames.begin(),drawNames.end(),nodes.front()->m_NodeName),drawNames.end());
        render();
        Check(bool(edits.Undo()),"Cloth component removal Undo failed");
        refresh();drawNames.push_back(nodes.front()->m_NodeName);render();
        auto placedEntity=*author;
        auto* placedComponents=Vans::FindObjectField(placedEntity,"components");
        for(auto& component:placedComponents->arrayItems)
            if(Vans::ReadSerializedStringField(component,"type")=="Transform")
            {
                auto* data=Vans::FindObjectField(component,"data");
                auto* position=data?Vans::FindObjectField(*data,"position"):nullptr;
                Check(position && position->arrayItems.size()==3,"Cloth local placement fixture has no position");
                position->arrayItems[0]=Vans::VansSerializedValue::Float(Vans::ReadSerializedNumber(position->arrayItems[0])+5);
            }
        const auto placementBefore=fixture.api.GetRuntimeTransform(entityGuid,RuntimeTransformSpace::Local);
        const auto placementState=document.CurrentStateId();
        const auto placementInstance=storage->Get(components.front())->instance;
        {
            ClothDescriptorFailure failure;
            Check(!Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,placedEntity),"Failed Cloth placement candidate was published");
        }
        const auto placementRejected=fixture.api.GetRuntimeTransform(entityGuid,RuntimeTransformSpace::Local);
        Check(document.CurrentStateId()==placementState && storage->Get(components.front())->instance==placementInstance &&
            placementRejected.position.x==placementBefore.position.x && placementRejected.position.y==placementBefore.position.y &&
            placementRejected.position.z==placementBefore.position.z,"Failed Cloth placement did not restore its canonical local pose and owner");
        render();
        Check(bool(Vans::CommitRuntimeEntityPreview(fixture.api,edits,document,placedEntity)) &&
            storage->Get(components.front())->instance!=placementInstance,"Changed authored Cloth placement did not rebuild reference offsets");
        refresh();
        const auto placedFrame=render();
        const auto placed=std::find_if(placedFrame.begin(),placedFrame.end(),[&](const auto& frame){return frame.entityGuid==entityGuid;});
        Check(placed!=placedFrame.end(),"Placed Cloth frame disappeared");
        const auto& raw=nodes.front()->m_Mesh->GetMeshRawPositionData();
        for(const auto& pin:original.pins)
        {
            const auto v=pin.vertex;
            const auto expected=glm::vec3(placed->model*glm::vec4(raw[v*8],raw[v*8+1],raw[v*8+2],1));
            Check(glm::distance(expected,glm::vec3(placed->geometry->currentWorldPositions[v]))<.001f,"Authored Cloth placement left its pins at the old reference offsets");
        }
        Check(bool(edits.Undo()),"Cloth placement Undo failed");
        refresh();render();
        std::cout<<"CLOTH_AUTHORING_BINDING_PASS scalarHistory=preserved placement=referenceRebound failedPlacement=rolledBack\n";
        std::cout<<"CLOTH_COMPONENT_TRANSACTION_PASS rasterFailure=retained ownershipGiFailure=retained topologyBatch=atomic undoRedo=applied removeRestore=applied\n";
        for(const unsigned slots:{1u,2u}) for(const bool async:{false,true})
        {
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ClothRecordingSettings>(slots,async)),
                "Cloth recording matrix setup failed");
            auto captured=std::make_shared<ClothEditorOverlay::CapturedFrames>();
            std::vector<VansRenderFrameSubmitResult> tickets;
            for(unsigned frame=0;frame<2;++frame)
            {
                frameSource.gameplayDelta=0;frameSource.renderDelta=1.0/60;
                VANS_SET_FRAME_PHASE(VansFramePhase::GameLogic);
                Check(fixture.renderer.BeginFrame(fixture.camera),"Cloth recording matrix preparation failed");
                tickets.push_back(fixture.renderer.SubmitFrame(std::make_unique<ClothEditorOverlay>(drawNames,readbackBindings.size(),captured)));
                Check(bool(tickets.back()),"Cloth recording matrix submit failed");
            }
            Check(fixture.renderer.WaitForIdle() && captured->size()==2,"Cloth recording matrix did not finish both frames");
            for(const auto& ticket:tickets)
            {
                const auto outcome=fixture.renderer.GetFrameOutcome(ticket.frameId);
                Check(outcome && outcome->status==VansRenderFrameStatus::PresentQueued,"Cloth recording matrix rejected a frame");
            }
            for(const auto& frame:captured->front()) (*acceptedFrames)[frame.entityGuid]={frame.historyResetFrame,frame.geometry->currentWorldPositions};
            Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<VerifyClothUploads>(readbackBindings,acceptedFrames)),
                "Cloth recording matrix GPU current/previous mismatch");
        }
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ClothRecordingSettings>(3,false)),"Cloth third-slot rejection failed");
        Check(fixture.renderer.ExecuteRenderThreadTransaction(std::make_unique<ClothRecordingSettings>(1,false)),"Cloth recording restoration failed");
        std::cout<<"CLOTH_RECORDING_MATRIX_PASS slots=1,2 asyncRequested=0,1 rejectedSlots=3 gpuHistory=verified\n";
        for(auto* node:nodes) Check(fixture.api.SetClothPreview(node->m_EntityGuid,false,false,error),error);
        render();
        for(auto* node:nodes) Check(!fixture.api.GetClothStatus(node->m_EntityGuid).simulating,"Editor preview stop kept solving");
    }
    render();
    std::filesystem::create_directories(artifactDirectory);
    std::ofstream evidence(std::filesystem::path(artifactDirectory)/"cloth-editor-play.json");
    evidence<<nlohmann::json{{"mode",play?"Runtime scene in Editor harness":"Editor preview"},
        {"nativeImporterFingerprint",original.geometryFingerprint},{"instances",2},{"frames",frameCount},{"characterTravel",travel},
        {"totalSteps",totalSteps},{"maximumDisplacement",maximumDisplacement},
        {"maximumStretchRatio",maximumStretch},{"maximumPresentationCorrection",maximumCorrection},
        {"minimumCollisionGap",minimumCollisionGap},{"nearContacts",nearContacts},
        {"negativeWindMeanZ",negativeWindMeanZ},{"positiveWindMeanZ",positiveWindMeanZ},
        {"liveResponsePreservedOwnership",true},{"actualGpuGeometryAndHistoryReadback",true},
        {"samples",samples},{"osEditorPlayButton",false}}.dump(2);
    if(!play)
    {
        const auto guid=nodes.front()->m_EntityGuid;
        const auto name=nodes.front()->m_NodeName;
        const auto* retiredNode=nodes.front();
        const auto previousInstances=fixture.scene.GetRayTracingGeometry().slots[0].instanceData.size();
        Check(fixture.scene.DestroyEntity(fixture.scene.FindObjectByGuid(guid)),"Cloth entity destruction failed");
        Check(fixture.scene.GetRayTracingGeometry().MeshIndex(retiredNode)<0 &&
            fixture.scene.GetRayTracingGeometry().slots[0].instanceData.size()==previousInstances,
            "Destroyed Cloth entity left a static rest-mesh ghost in the actual AS topology");
        nodes.erase(nodes.begin());readbackBindings.erase(guid);acceptedFrames->erase(guid);
        drawNames.erase(std::remove(drawNames.begin(),drawNames.end(),name),drawNames.end());
        render();
        std::cout<<"CLOTH_ENTITY_RETIREMENT_PASS native=raster=retired rayTracing=excluded\n";
    }
    std::cout<<"CLOTH_EDITOR_PLAY_PASS mode="<<(play?"PlayDomain":"Editor")<<" displacement="<<maximumDisplacement
        <<" stretch="<<maximumStretch<<" correction="<<maximumCorrection<<'\n';
}
