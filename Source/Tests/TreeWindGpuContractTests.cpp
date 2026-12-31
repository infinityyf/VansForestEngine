#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansMesh.h"
#include "../EngineCore/RenderCore/VegetationCore/VansVegetationSystem.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/AssetCore/Importers/VansVegetationWindReader.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#include "TreeShadowGpuContractTests.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtc/type_ptr.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <set>
#include <fstream>
#include <iomanip>

namespace
{
using namespace VansGraphics;
void Check(bool value,const std::string& message) {if(!value)throw std::runtime_error(message);}
unsigned errors=0;
VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* message,void*)
{
    if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {++errors;std::cerr<<message->pMessage<<'\n';}
    return VK_FALSE;
}
struct Window:INativeWindowProvider
{
    GLFWwindow* handle=nullptr;
    void* GetNativeWindowHandle() const override {return handle;}
    ~Window(){if(handle)glfwDestroyWindow(handle);glfwTerminate();}
};
struct State {glm::vec4 angle{0.f},velocity{0.f};glm::mat4 model{1.f};};
struct Pose {glm::mat4 current{1.f},previous{1.f};};
struct Leaf {Vans::VansVegetationWindVertex wind;glm::vec4 position;};
struct LeafPC {glm::vec4 wind,clock{};float phase=0;uint32_t count=0;uint32_t padding[2]{};};
static_assert(sizeof(State)==96&&sizeof(Pose)==128&&sizeof(Leaf)==144&&sizeof(LeafPC)==48);
struct Resources
{
    VkDevice device;
    std::array<VansVKBuffer,9> buffers;
    std::array<VkDescriptorSetLayout,2> layouts{};
    VkQueryPool timings=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets;
    ~Resources(){
        vkDeviceWaitIdle(device);
        auto* manager=VansVKDescriptorManager::GetInstance();manager->DestroyDescriptorSet(sets);
        for(auto& layout:layouts)manager->ReleaseDescriptorSetLayout(layout);
        for(auto& buffer:buffers)buffer.DestroyVulkanBuffer(device);
        if(timings)vkDestroyQueryPool(device,timings,nullptr);
    }
};

void VerifySharedWindVertices(VansVKDevice& device,const std::string& sourcePath)
{
    auto mesh=std::make_unique<VansMesh>(true,false);
    auto native=device.GetLogicDevice();auto queue=device.GetGraphicsQueue();
    mesh->LoadMultiMesh(native,queue,nullptr,sourcePath,true,false,true,1.f,{}, {},false,false);
    VansMesh* part=nullptr;
    for(auto* candidate:mesh->m_SubMeshes)if(!candidate->GetVegetationWindData().Empty()){part=candidate;break;}
    Check(part,"Wind buffer sharing fixture has no wind mesh");
    const auto& records=part->GetVegetationWindData().vertices;
    const size_t bytes=records.size()*sizeof(records[0]);
    // 模拟同一帧尚未退役的 16 次批次替换，静态流只能上传一次。
    std::vector<TreeDrawConfigGPU> retired(16);
    for(auto& batch:retired)batch.windVertexBuffer=part->CaptureVegetationWindVertexBuffer(native);
    const auto oldHandle=retired[0].windVertexBuffer->GetNativeBuffer();
    for(const auto& batch:retired)
        Check(batch.windVertexBuffer==retired[0].windVertexBuffer,"Batch rebuild duplicated immutable wind vertices");
    const auto verifyBytes=[&](const std::shared_ptr<const VansVKBuffer>& buffer) {
        Check(buffer->GetBufferSize()==bytes && buffer->GetMappedPtr() &&
            std::memcmp(buffer->GetMappedPtr(),records.data(),bytes)==0,"Shared wind vertex bytes changed");
    };
    verifyBytes(retired[0].windVertexBuffer);
    const auto revision=part->GetGeometryContentRevision();
    part->NotifyGeometryContentChanged();
    auto current=part->CaptureVegetationWindVertexBuffer(native);
    Check(part->GetGeometryContentRevision()!=revision && current->GetNativeBuffer()!=oldHandle,
        "Geometry invalidation reused a submitted wind allocation");
    verifyBytes(current);verifyBytes(retired[0].windVertexBuffer);
    const std::weak_ptr<const VansVKBuffer> oldLifetime=retired[0].windVertexBuffer,newLifetime=current;
    mesh.reset();
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(native,oldHandle,&requirements);
    Check(!oldLifetime.expired() && !newLifetime.expired() && requirements.size>=bytes,
        "Mesh destruction freed wind data still retained by batches");
    retired.clear();Check(oldLifetime.expired(),"Retired wind allocation leaked");
    current.reset();Check(newLifetime.expired(),"Current wind allocation leaked");
    std::cout<<"TREE_WIND_VERTEX_SHARING_PASS batches=16 uniqueStaticBuffers=1 bytes="<<bytes
        <<" reloadSnapshot=preserved meshLifetime=preserved\n";
}
}

bool RunTreeWindGpuContractTests(const std::string& sourcePath,const std::string& artifactDirectory)
{
    using namespace VansGraphics;
    try
    {
        errors=0;
        Vans::VansVegetationWindData data;std::string error;
        Check(Vans::ReadVegetationWindGlb(sourcePath,data,error)&&!data.Empty(),error);
        Assimp::Importer importer;
        const auto* source=importer.ReadFile(sourcePath,aiProcess_Triangulate|aiProcess_FlipUVs);
        Check(source&&source->mNumMeshes>0,"Source geometry failed");
        std::vector<glm::vec3> positions(data.vertices.size());std::vector<bool> present(data.vertices.size());
        for(unsigned m=0;m<source->mNumMeshes;++m) {
            const auto* mesh=source->mMeshes[m];Check(mesh->HasTextureCoords(1),"Missing wind record IDs");
            for(unsigned i=0;i<mesh->mNumVertices;++i) {
                const auto index=uint32_t(mesh->mTextureCoords[1][i].x);Check(index<positions.size(),"Record identity out of range");
                const auto p=mesh->mVertices[i];positions[index]={p.x,p.y,p.z};present[index]=true;
            }
        }
        std::vector<Leaf> leaves;std::set<float> seeds;
        for(size_t i=0;i<data.vertices.size()&&leaves.size()<32;++i) {
            const auto& v=data.vertices[i];
            if(present[i]&&v.motion[2]>.5f&&v.mask[2]>.75f&&seeds.insert(v.mask[1]).second)
                leaves.push_back({v,glm::vec4(positions[i],1)});
        }
        const auto tipCount=leaves.size();Check(tipCount>8,"Source lacks enough independently baked leaves");
        for(size_t i=0;i<data.vertices.size()&&leaves.size()<tipCount+32;++i) {
            const auto& v=data.vertices[i];
            if(present[i]&&v.motion[2]>.5f&&v.mask[2]==0.f)leaves.push_back({v,glm::vec4(positions[i],1)});
        }
        Check(leaves.size()>tipCount,"Source has no fixed leaf attachment vertices");
        Window window;Check(glfwInit()==GLFW_TRUE,"GLFW failed");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
        window.handle=glfwCreateWindow(64,64,"Tree wind GPU contract",nullptr,nullptr);Check(window.handle,"Hidden window failed");
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{64,64},&window);Check(device->IsInitialized(),"Vulkan failed");
        m_GraphicsDevice=device.get();
        const auto create=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(device->GetInstance(),"vkCreateDebugUtilsMessengerEXT"));
        const auto destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(device->GetInstance(),"vkDestroyDebugUtilsMessengerEXT"));
        struct Messenger {
            VkInstance instance;PFN_vkDestroyDebugUtilsMessengerEXT destroy;VkDebugUtilsMessengerEXT handle{};
            ~Messenger(){if(handle)destroy(instance,handle,nullptr);}
        } messenger{device->GetInstance(),destroy};
        if(create&&destroy) {
            VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            info.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            info.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
            info.pfnUserCallback=Validation;Check(create(messenger.instance,&info,nullptr,&messenger.handle)==VK_SUCCESS,"Validation setup failed");
        }
        VerifySharedWindVertices(*device,sourcePath);
        {
            Resources r{device->GetLogicDevice()};
            auto& shaders=VansShaderManager::Get();
            shaders.RegisterComputeShader("TreeWindContract","EngineAssets/Shaders/TreeWind",sizeof(TreeWindPushConstants));
            shaders.RegisterComputeShader("TreeLeafContract","Source/Tests/Shaders/TreeWindLeafContract",sizeof(LeafPC));
            Check(shaders.LoadAll(std::filesystem::current_path().generic_string()+"/",
                std::filesystem::current_path()/"Library/Artifacts/Shaders",r.device),"Wind production/test shader compile failed");
            std::array<TreeInstanceGPU,2> instances{};instances[1].randomSeed=32767;
            std::vector<State> states(data.bones.size()*instances.size());std::vector<Pose> poses(states.size());
            for(size_t i=0;i<states.size();++i)states[i].model=glm::inverse(glm::make_mat4(data.bones[i%data.bones.size()].inverseBind.data()));
            std::vector<glm::vec4> output(leaves.size(),glm::vec4(0));
            const std::array<glm::uvec2,2> work{{{0,0},{1,1}}};
            const std::array<TreeLodStateGPU,2> lods{};
            const std::array<TreeWindOwnerGPU,2> owners{};
            const std::array<const void*,9> bytes{instances.data(),data.bones.data(),states.data(),poses.data(),leaves.data(),output.data(),work.data(),lods.data(),owners.data()};
            const std::array<size_t,9> sizes{sizeof(instances),data.bones.size()*sizeof(data.bones[0]),states.size()*sizeof(State),
                poses.size()*sizeof(Pose),leaves.size()*sizeof(Leaf),output.size()*sizeof(glm::vec4),sizeof(work),sizeof(lods),sizeof(owners)};
            for(size_t i=0;i<r.buffers.size();++i) {
                Check(r.buffers[i].CreatVulkanBuffer(r.device,sizes[i],VK_FORMAT_R32_SFLOAT,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)&&r.buffers[i].PersistentMap(),"Wind buffer allocation failed");
                Check(r.buffers[i].SetBufferData(bytes[i],0,int(sizes[i])),"Wind data upload failed");
            }
            auto* descriptors=VansVKDescriptorManager::GetInstance();std::vector<VkDescriptorSet> sets;
            VansDescriptorSetLayoutFactory::CreateAndAllocate_VegetationTreeWind(r.layouts[0],sets,1);r.sets.push_back(sets.at(0));
            const std::vector<VkDescriptorSetLayoutBinding> bindings{
                {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
            Check(descriptors->CreateDesciptorSetLayout(bindings,r.layouts[1])&&descriptors->AllocateDescriptorSet({r.layouts[1]},sets),"Leaf descriptors failed");
            r.sets.push_back(sets.at(0));descriptors->BeginDescriptorUpdate();
            for(uint32_t i=0;i<4;++i)descriptors->WriteBufferDescriptor(r.sets[0],i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{r.buffers[i].GetNativeBuffer(),0,sizes[i]}});
            for(uint32_t i=4;i<7;++i)descriptors->WriteBufferDescriptor(r.sets[0],i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{r.buffers[i+2].GetNativeBuffer(),0,sizes[i+2]}});
            for(uint32_t i=0;i<2;++i)descriptors->WriteBufferDescriptor(r.sets[1],i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{{r.buffers[i+4].GetNativeBuffer(),0,sizes[i+4]}});
            descriptors->CommitDescriptorUpdates();
            auto& command=device->GetImmediateGraphicsCommandBuffer();
            uint32_t dispatchSerial=0;
            const auto dispatch=[&](unsigned pipeline,const void* pc,uint32_t size,bool forceSerial=false) {
                Check(command.ResetCommandBuffer(false)&&command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Wind command begin failed");
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{ready});
                auto* shader=shaders.FindComputeShader(pipeline==0?"TreeWindContract":"TreeLeafContract");Check(shader,"Wind shader missing");
                command.EnsureComputeShader(*shader,{r.layouts[pipeline]});
                if(pipeline==0) {
                    auto windPC=*static_cast<const TreeWindPushConstants*>(pc);
                    windPC.frameSerial=++dispatchSerial;
                    windPC.cooperative=!forceSerial&&TreeWindUseCooperative(windPC.boneCount,windPC.instanceCount)?1u:0u;
                    command.DispatchCompute(*shader,TreeWindDispatchGroups(windPC.instanceCount,windPC.cooperative!=0),1,1,{r.sets[pipeline]},&windPC,size);
                }
                else command.DispatchCompute(*shader,1,1,1,{r.sets[pipeline]},pc,size);
                VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
                command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
                Check(command.EndCommandBufferRecord(),"Wind command end failed");const auto native=command.GetVKCommandBuffer();
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&native;
                Check(vkQueueSubmit(device->GetGraphicsQueue(),1,&submit,VK_NULL_HANDLE)==VK_SUCCESS&&vkQueueWaitIdle(device->GetGraphicsQueue())==VK_SUCCESS,"Wind submit failed");
            };
            Vans::VansWindSample wind;wind.direction={1,0,0};
            // Two small trees ten metres apart, sampled at the same height.
            auto separated=instances;
            separated[1].modelMatrix[3]=glm::vec4(6.f,0.f,8.f,1.f);
            Check(r.buffers[0].SetBufferData(separated.data(),0,int(sizes[0])),"Wind probe upload failed");
            float gustError=0.f;
            glm::vec2 lastFlow[2]{};
            bool firstSample=true;
            for (float intensity : {0.f, .25f, 1.f})
            {
                Vans::VansWindSample sample{{.6f,0.f,.8f},5.55f,0.,intensity,4.67f,
                    {287712.,0.,383616.}};
                glm::vec2 upstream{};
                for(unsigned tick=0;tick<2;++tick)
                {
                    const auto field=VansVegetationWindRuntime{}.Update(sample,1.f/60);
                    TreeWindPushConstants pc;
                    pc.gust=field.gust;pc.directionSpeed=field.directionSpeed;pc.phase=field.phase;
                    pc.phaseDelta=field.phaseDelta;pc.deltaTime=1.f/60;
                    pc.boneCount=uint32_t(data.bones.size());pc.instanceCount=2;
                    dispatch(0,&pc,sizeof(pc),tick==1);
                    const auto* result=static_cast<const TreeWindOwnerGPU*>(r.buffers[8].GetMappedPtr());
                    for(unsigned tree=0;tree<2;++tree)
                    {
                        const auto p=separated[tree].modelMatrix[3];
                        const auto expected=sample.VelocityAt({p.x,p.y,p.z},sample.timeSeconds);
                        const auto v=result[tree].velocity;
                        const float difference=glm::length(glm::vec2(v)-glm::vec2(expected[0],expected[2]));
                        Check(difference<.0001f,"Tree wind diverged from weather at the same root");
                        Check(glm::vec2(v.z,v.w)==(firstSample?glm::vec2(v):lastFlow[tree]),
                            "Leaf history did not follow its tree slot");
                        gustError=std::max(gustError,difference);
                        lastFlow[tree]=glm::vec2(v);
                    }
                    firstSample=false;
                    if(!tick)upstream=lastFlow[0];
                    else Check(glm::length(lastFlow[1]-upstream)<.0001f,"Gust failed to travel with the wind");
                    sample.advectionMeters[0]+=6.;sample.advectionMeters[2]+=8.;
                }
            }
            Check(r.buffers[0].SetBufferData(instances.data(),0,int(sizes[0])),"Wind probe restore failed");
            const auto resetOwners=[&] {
                Check(r.buffers[8].SetBufferData(owners.data(),0,int(sizes[8])),"Wind history reset failed");
            };
            resetOwners();
            std::cout<<"TREE_WIND_GUST_PASS distance=10 history=1 maxVelocityError="<<gustError<<'\n';
            Vans::VansWindSample edit{{1.f,0.f,0.f},5.55f,0.,.25f,4.67f};
            VansVegetationWindRuntime editResponse;
            const auto oldLength=editResponse.Update(edit,1.f/60).gust.inverseLength;
            edit.turbulenceLengthMeters=20.f;
            Check(editResponse.Update(edit,1.f/60).gust.inverseLength==oldLength,"Live wind edit popped");
            for(unsigned tick=0; tick<20; ++tick)editResponse.Update(edit,1.f/60);
            Check(editResponse.Update(edit,1.f/60).gust.inverseLength==.05f,"Wind scale edit never settled");
            edit.turbulenceLengthMeters=.02f;
            edit.speedMetersPerSecond=100.f;
            const auto unresolved=edit.HorizontalHarmonics(1.f/60);
            for(float gain:unresolved.gain)Check(gain==0.f,"Unresolvable turbulence was not filtered");
            VansVegetationWindRuntime response;
            // 长时间运行后变速只改变相位导数，不允许用新频率乘历史时间。
            wind.speedMetersPerSecond=2.f;const auto oldPhase=response.Update(wind,1000.f).phase;
            wind.speedMetersPerSecond=32.f;const auto changed=response.Update(wind,1.f/60);
            Check(glm::length(changed.phase-oldPhase)<.04f,"Wind speed edit jumped the integrated phase");
            const auto paused=response.Update(wind,0.f);
            Check(paused.phase==changed.phase&&paused.phaseDelta==glm::vec4(0),"Paused tree clock advanced");
            for(unsigned c=0;c<4;++c)Check(changed.phase[c]>=oldPhase[c],"Tree phase moved backwards");
            for(float speed:{0.f,2.5f,8.f,16.f,32.f,100.f}) {
                VansVegetationWindRuntime a,b;wind.speedMetersPerSecond=speed;
                VansVegetationWindFrame af,bf;
                for(unsigned i=0;i<120;++i)af=a.Update(wind,1.f/60);
                for(unsigned i=0;i<60;++i)bf=b.Update(wind,1.f/30);
                Check(glm::length(af.phase-bf.phase)<1.e-5f,"Constant-wind phase depends on frame rate");
                std::cout<<"TREE_WIND_CLOCK speed="<<speed<<" rates="<<af.phase.x/2<<','<<af.phase.y/2<<','<<af.phase.z/2<<','<<af.phase.w/2<<'\n';
            }
            response={};
            float branchMotion=0.f,instanceDifference=0.f,jointError=0.f,executionDifference=0.f;
            for(unsigned frame=0;frame<900;++frame) {
                wind.speedMetersPerSecond=frame<360?8.f:0.f;
                const auto field=response.Update(wind,1.f/60);
                TreeWindPushConstants pc;pc.gust=field.gust;pc.directionSpeed=field.directionSpeed;pc.phase=field.phase;pc.phaseDelta=field.phaseDelta;
                pc.deltaTime=1.f/60;pc.boneCount=uint32_t(data.bones.size());pc.instanceCount=2;
                std::vector<State> beforeStates;std::vector<Pose> beforePoses;
                std::array<TreeWindOwnerGPU,2> beforeOwners{};
                if(frame==300) {
                    std::memcpy(beforeOwners.data(),r.buffers[8].GetMappedPtr(),sizeof(beforeOwners));
                    const auto* s=static_cast<const State*>(r.buffers[2].GetMappedPtr());beforeStates.assign(s,s+states.size());
                    const auto* p=static_cast<const Pose*>(r.buffers[3].GetMappedPtr());beforePoses.assign(p,p+poses.size());
                }
                dispatch(0,&pc,sizeof(pc));
                if(frame==300) {
                    const auto* gpuStates=static_cast<const State*>(r.buffers[2].GetMappedPtr());const std::vector<State> cooperativeStates(gpuStates,gpuStates+states.size());
                    const auto* gpuPoses=static_cast<const Pose*>(r.buffers[3].GetMappedPtr());const std::vector<Pose> cooperativePoses(gpuPoses,gpuPoses+poses.size());
                    Check(r.buffers[2].SetBufferData(beforeStates.data(),0,int(sizes[2]))&&r.buffers[3].SetBufferData(beforePoses.data(),0,int(sizes[3])),"Execution equivalence reset failed");
                    Check(r.buffers[8].SetBufferData(beforeOwners.data(),0,int(sizes[8])),"Owner replay reset failed");
                    --dispatchSerial; // Replay the same logical frame on the serial path.
                    dispatch(0,&pc,sizeof(pc),true);
                    gpuStates=static_cast<const State*>(r.buffers[2].GetMappedPtr());gpuPoses=static_cast<const Pose*>(r.buffers[3].GetMappedPtr());
                    for(size_t i=0;i<states.size();++i) {
                        executionDifference=std::max(executionDifference,glm::length(glm::vec3(gpuStates[i].angle-cooperativeStates[i].angle)));
                        for(unsigned c=0;c<4;++c)for(unsigned row=0;row<4;++row)
                            executionDifference=std::max(executionDifference,std::abs(gpuPoses[i].current[c][row]-cooperativePoses[i].current[c][row]));
                    }
                    Check(executionDifference<1.e-4f,"Cooperative wind execution changed pose or dynamics");
                    std::cout<<"TREE_WIND_EXECUTION_EQUIVALENCE_PASS maximumPoseElementDifference="<<executionDifference<<'\n';
                }
                const auto* gpu=static_cast<const State*>(r.buffers[2].GetMappedPtr());
                for(size_t i=0;i<states.size();++i) {
                    const auto& bone=data.bones[i%data.bones.size()];const float angle=glm::length(glm::vec3(gpu[i].angle));
                    Check(std::isfinite(angle)&&angle<=bone.response[2]+1.e-5f,"Wind bone became non-finite or exceeded its baked angle budget");
                    if(bone.hierarchy[0]<0)Check(angle==0,"Tree root moved");
                    else {
                        const size_t base=(i/data.bones.size())*data.bones.size();
                        const auto parent=size_t(bone.hierarchy[0]);
                        const auto expected=gpu[base+parent].model*glm::vec4(
                            bone.restLocal[12],bone.restLocal[13],bone.restLocal[14],1);
                        const auto difference=glm::length(glm::vec3(expected-gpu[i].model[3]));
                        Check(std::isfinite(difference)&&difference<1.e-4f,"Child branch detached from its current parent joint");
                        jointError=std::max(jointError,difference);
                    }
                    if(frame<360)branchMotion=std::max(branchMotion,angle);
                    if(frame==899)Check(angle<.001f,"Branch did not settle after wind stopped");
                }
                if(frame==300)for(size_t b=0;b<data.bones.size();++b)
                    instanceDifference=std::max(instanceDifference,glm::length(glm::vec3(gpu[b].angle-gpu[b+data.bones.size()].angle)));
            }
            Check(branchMotion>1.e-4f&&instanceDifference>1.e-5f,"Branches or stable instance phase did not move independently");
            float leafMotion=0.f,radiusError=0.f;response={};wind.speedMetersPerSecond=8.f;
            for(unsigned frame=0;frame<96;++frame) {
                const auto field=response.Update(wind,1.f/24);
                LeafPC pc;pc.wind=field.directionSpeed;pc.clock=field.phase;pc.count=uint32_t(leaves.size());dispatch(1,&pc,sizeof(pc));
                const auto* gpu=static_cast<const glm::vec4*>(r.buffers[5].GetMappedPtr());
                for(size_t i=0;i<leaves.size();++i) {
                    const auto rest=glm::vec3(leaves[i].position),p=glm::vec3(gpu[i]);const auto& v=leaves[i].wind;
                    Check(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z),"Leaf became non-finite");
                    const auto pivot=glm::vec3(v.pivotLength[0],v.pivotLength[1],v.pivotLength[2]);
                    radiusError=std::max(radiusError,std::abs(glm::length(p-pivot)-glm::length(rest-pivot)));
                    if(i>=tipCount)Check(p==rest,"Leaf attachment vertex moved locally");
                    else leafMotion=std::max(leafMotion,glm::length(p-rest));
                }
            }
            Check(leafMotion>1.e-4f&&radiusError<2.e-5f,"Leaf ripple was absent or stretched its pivot radius");
            std::vector<glm::vec3> reference;
            float slowFrameError=0;
            for(unsigned fps:{60u,5u})
            {
                response={};resetOwners();wind.speedMetersPerSecond=16.f;
                Check(r.buffers[2].SetBufferData(states.data(),0,int(sizes[2]))&&r.buffers[3].SetBufferData(poses.data(),0,int(sizes[3])),"Slow-frame reset failed");
                for(unsigned frame=0;frame<12*fps;++frame)
                {
                    const float dt=1.f/fps;const auto field=response.Update(wind,dt);
                    TreeWindPushConstants pc;pc.gust=field.gust;pc.directionSpeed=field.directionSpeed;pc.phase=field.phase;pc.phaseDelta=field.phaseDelta;
                    pc.deltaTime=dt;pc.boneCount=uint32_t(data.bones.size());pc.instanceCount=2;
                    dispatch(0,&pc,sizeof(pc));
                    if(fps==60&&(frame+1)%12!=0)continue;
                    const auto* gpu=static_cast<const State*>(r.buffers[2].GetMappedPtr());
                    for(size_t b=0;b<data.bones.size();++b) {
                        const auto q=glm::vec3(gpu[b].angle);
                        if(fps==60)reference.push_back(q);
                        else if(data.bones[b].response[2]>0)
                            slowFrameError=std::max(slowFrameError,glm::length(q-reference[frame*data.bones.size()+b])/data.bones[b].response[2]);
                    }
                }
            }
            Check(slowFrameError<.02f,"5 FPS lost simulation time or departed from 60 FPS trajectory");
            std::cout<<"TREE_WIND_SLOW_FRAME_PASS fps=5,60 maximumAngleErrorFractionOfBudget="<<slowFrameError<<'\n';
            if(!artifactDirectory.empty())
            {
                const auto artifacts=std::filesystem::path(artifactDirectory);
                Check(!std::filesystem::exists(artifacts),"Use a fresh wind response artifact directory");
                std::filesystem::create_directories(artifacts);
                std::ofstream tracks(artifacts/"tracks.csv"),metrics(artifacts/"metrics.csv");
                tracks<<std::setprecision(9)<<"speed,frame,time,phase_trunk,phase_branch,phase_rock,phase_ripple,trunk_x,trunk_y,trunk_z,branch_x,branch_y,branch_z,leaf_x,leaf_y,leaf_z\n";
                metrics<<std::setprecision(9)<<"speed,trunk_rms_rad,branch_rms_rad,leaf_rms_m,maximum_joint_error_m,maximum_radius_error_m\n";
                std::array<size_t,2> representative{};std::array<float,2> largest{};
                for(size_t i=0;i<data.bones.size();++i) {
                    const auto& b=data.bones[i];const unsigned role=b.hierarchy[1]==1&&b.hierarchy[2]==0?0:1;
                    if(b.response[2]>largest[role]){largest[role]=b.response[2];representative[role]=i;}
                }
                Check(largest[0]>0&&largest[1]>0,"Response fixture requires movable trunk and branches");
                double previousTrunk=0,previousBranch=0,previousLeaf=0;
                for(float speed:{0.f,2.5f,4.f,8.f,16.f,32.f})
                {
                    response={};resetOwners();wind.speedMetersPerSecond=speed;
                    Check(r.buffers[2].SetBufferData(states.data(),0,int(sizes[2]))&&r.buffers[3].SetBufferData(poses.data(),0,int(sizes[3])),"Wind sweep reset failed");
                    std::vector<glm::dvec3> sum(data.bones.size()+tipCount),square(sum);
                    unsigned samples=0;float joint=0,radius=0;
                    for(unsigned frame=0;frame<2700;++frame)
                    {
                        const auto field=response.Update(wind,1.f/60);
                        TreeWindPushConstants pc;pc.gust=field.gust;pc.directionSpeed=field.directionSpeed;pc.phase=field.phase;pc.phaseDelta=field.phaseDelta;
                        pc.deltaTime=1.f/60;pc.boneCount=uint32_t(data.bones.size());pc.instanceCount=2;
                        dispatch(0,&pc,sizeof(pc));
                        LeafPC lp;lp.wind=field.directionSpeed;lp.clock=field.phase;lp.count=uint32_t(leaves.size());dispatch(1,&lp,sizeof(lp));
                        const auto* gpu=static_cast<const State*>(r.buffers[2].GetMappedPtr());
                        const auto* leaf=static_cast<const glm::vec4*>(r.buffers[5].GetMappedPtr());
                        for(size_t i=0;i<data.bones.size();++i) {
                            const auto& b=data.bones[i];const auto angle=glm::vec3(gpu[i].angle);
                            Check(std::isfinite(glm::length(angle))&&glm::length(angle)<=b.response[2]+1.e-5f,"Speed sweep exceeded baked angle budget");
                            if(b.hierarchy[0]<0)Check(angle==glm::vec3(0),"Speed sweep moved tree root");
                            else {
                                const auto expected=gpu[size_t(b.hierarchy[0])].model*glm::vec4(b.restLocal[12],b.restLocal[13],b.restLocal[14],1);
                                joint=std::max(joint,glm::length(glm::vec3(expected-gpu[i].model[3])));
                            }
                            if(frame>=900){const glm::dvec3 q(angle);sum[i]+=q;square[i]+=q*q;}
                        }
                        for(size_t i=0;i<leaves.size();++i) {
                            const auto& v=leaves[i].wind;const auto rest=glm::vec3(leaves[i].position),p=glm::vec3(leaf[i]);
                            const glm::vec3 pivot(v.pivotLength[0],v.pivotLength[1],v.pivotLength[2]);
                            Check(std::isfinite(glm::length(p)),"Speed sweep produced invalid leaf");
                            radius=std::max(radius,std::abs(glm::length(p-pivot)-glm::length(rest-pivot)));
                            if(i>=tipCount)Check(p==rest,"Speed sweep moved a local leaf anchor");
                            else if(frame>=900){const glm::dvec3 q(p-rest);sum[data.bones.size()+i]+=q;square[data.bones.size()+i]+=q*q;}
                        }
                        if(frame>=900) {
                            ++samples;
                            tracks<<speed<<','<<frame<<','<<float(frame+1)/60;
                            for(unsigned c=0;c<4;++c)tracks<<','<<field.phase[c];
                            for(auto i:representative)for(unsigned c=0;c<3;++c)tracks<<','<<gpu[i].angle[c];
                            for(unsigned c=0;c<3;++c)tracks<<','<<leaf[0][c]-leaves[0].position[c];
                            tracks<<'\n';
                        }
                    }
                    std::array<double,3> variance{};std::array<unsigned,3> counts{};
                    for(size_t i=0;i<sum.size();++i) {
                        if(i<data.bones.size()&&data.bones[i].response[2]==0)continue;
                        const unsigned role=i>=data.bones.size()?2:(data.bones[i].hierarchy[1]==1&&data.bones[i].hierarchy[2]==0?0:1);
                        const auto mean=sum[i]/double(samples),v=glm::max(square[i]/double(samples)-mean*mean,glm::dvec3(0));
                        variance[role]+=v.x+v.y+v.z;++counts[role];
                    }
                    for(unsigned c=0;c<3;++c)variance[c]=std::sqrt(variance[c]/std::max(counts[c],1u));
                    Check(joint<1.e-4f&&radius<2.e-5f,"Speed sweep detached a joint or stretched a leaf");
                    if(speed>0)Check(variance[0]>previousTrunk&&variance[1]>previousBranch&&variance[2]>previousLeaf,"Trunk/branch/leaf fluctuation did not increase with wind speed");
                    previousTrunk=variance[0];previousBranch=variance[1];previousLeaf=variance[2];
                    metrics<<speed<<','<<variance[0]<<','<<variance[1]<<','<<variance[2]<<','<<joint<<','<<radius<<'\n';metrics.flush();
                    std::cout<<"TREE_WIND_SPEED_RESPONSE speed="<<speed<<" trunkRms="<<variance[0]<<" branchRms="<<variance[1]<<" leafRms="<<variance[2]<<'\n';
                }
                Check(bool(tracks)&&bool(metrics),"Wind response evidence write failed");
                // 单独计量不同批次规模的生产 compute，不把 CPU submit/wait 当作 GPU 耗时。
                constexpr unsigned count=4096,repeats=32;
                std::vector<TreeInstanceGPU> many(count);
                std::vector<State> manyStates(count*data.bones.size());std::vector<Pose> manyPoses(manyStates.size());
                for(unsigned i=0;i<count;++i) {
                    many[i].modelMatrix[3]=glm::vec4(float(i%32)*8,0,float(i/32)*8,1);many[i].randomSeed=i*2654435761u;
                    for(size_t b=0;b<data.bones.size();++b)manyStates[i*data.bones.size()+b].model=glm::inverse(glm::make_mat4(data.bones[b].inverseBind.data()));
                }
                std::vector<glm::uvec2> manyWork(count);
                for(uint32_t i=0;i<count;++i)manyWork[i]={i,i};
                std::vector<TreeLodStateGPU> manyLods(count);
                std::vector<TreeWindOwnerGPU> manyOwners(count);
                const std::array<unsigned,6> indices{0,2,3,6,7,8};
                const std::array<const void*,6> input{many.data(),manyStates.data(),manyPoses.data(),manyWork.data(),manyLods.data(),manyOwners.data()};
                const std::array<size_t,6> bytes{many.size()*sizeof(many[0]),manyStates.size()*sizeof(manyStates[0]),manyPoses.size()*sizeof(manyPoses[0]),manyWork.size()*sizeof(manyWork[0]),manyLods.size()*sizeof(manyLods[0]),manyOwners.size()*sizeof(manyOwners[0])};
                for(unsigned i=0;i<indices.size();++i) {
                    auto& buffer=r.buffers[indices[i]];buffer.DestroyVulkanBuffer(r.device);
                    Check(buffer.CreatVulkanBuffer(r.device,bytes[i],VK_FORMAT_R32_SFLOAT,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)&&buffer.PersistentMap()&&
                        buffer.SetBufferData(input[i],0,int(bytes[i])),"Benchmark allocation failed");
                }
                descriptors->BeginDescriptorUpdate();
                for(unsigned i=0;i<indices.size();++i)descriptors->WriteBufferDescriptor(r.sets[0],indices[i]>=6?indices[i]-2:indices[i],VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    {{r.buffers[indices[i]].GetNativeBuffer(),0,bytes[i]}});
                descriptors->CommitDescriptorUpdates();
                VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(device->GetPhysicalDevice(),&properties);
                uint32_t families=0;vkGetPhysicalDeviceQueueFamilyProperties(device->GetPhysicalDevice(),&families,nullptr);
                std::vector<VkQueueFamilyProperties> familyProperties(families);vkGetPhysicalDeviceQueueFamilyProperties(device->GetPhysicalDevice(),&families,familyProperties.data());
                const auto validBits=familyProperties[device->GetGraphicsQueueFamilyIndex()].timestampValidBits;
                Check(validBits>0,"Graphics queue does not support timestamps");
                VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};query.queryType=VK_QUERY_TYPE_TIMESTAMP;query.queryCount=2;
                Check(vkCreateQueryPool(r.device,&query,nullptr,&r.timings)==VK_SUCCESS,"Wind benchmark query pool failed");
                std::ofstream benchmark(artifacts/"benchmark.csv");benchmark<<std::setprecision(9)<<"sample,instances,bones_per_instance,delta_seconds,repeats,gpu_microseconds_per_dispatch,cooperative\n";
                std::ofstream(artifacts/"benchmark_device.txt")<<properties.deviceName<<"\ndriver="<<properties.driverVersion<<"\ntimestampPeriodNs="<<properties.limits.timestampPeriod<<"\ntimestampValidBits="<<validBits<<'\n';
                response={};wind.speedMetersPerSecond=16;
                wind.turbulenceIntensity=.25f;wind.turbulenceLengthMeters=4.67f;
                auto* shader=shaders.FindComputeShader("TreeWindContract");
                for(unsigned activeCount:{1u,16u,64u,256u,1024u,4096u})
                {
                for(unsigned mode=0;mode<=(data.bones.size()<=256?1u:0u);++mode)
                {
                for(unsigned sample=0;sample<25;++sample) {
                    Check(command.ResetCommandBuffer(false)&&command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Benchmark command begin failed");
                    command.EnsureComputeShader(*shader,{r.layouts[0]});vkCmdResetQueryPool(command.GetVKCommandBuffer(),r.timings,0,2);
                    vkCmdWriteTimestamp(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,r.timings,0);
                    for(unsigned iteration=0;iteration<repeats;++iteration) {
                        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT;
                        barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{barrier});
                        wind.advectionMeters[0]+=wind.speedMetersPerSecond/60.;
                        const auto field=response.Update(wind,1.f/60);TreeWindPushConstants pc;
                        pc.gust=field.gust;pc.directionSpeed=field.directionSpeed;pc.phase=field.phase;pc.phaseDelta=field.phaseDelta;
                        pc.deltaTime=1.f/60;pc.boneCount=uint32_t(data.bones.size());pc.instanceCount=activeCount;
                        pc.cooperative=mode;
                        pc.frameSerial=++dispatchSerial;
                        command.DispatchCompute(*shader,TreeWindDispatchGroups(activeCount,mode!=0),1,1,{r.sets[0]},&pc,sizeof(pc));
                    }
                    vkCmdWriteTimestamp(command.GetVKCommandBuffer(),VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,r.timings,1);
                    Check(command.EndCommandBufferRecord(),"Benchmark command end failed");const auto native=command.GetVKCommandBuffer();
                    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&native;
                    Check(vkQueueSubmit(device->GetGraphicsQueue(),1,&submit,VK_NULL_HANDLE)==VK_SUCCESS&&vkQueueWaitIdle(device->GetGraphicsQueue())==VK_SUCCESS,"Benchmark submit failed");
                    uint64_t stamps[2]{};Check(vkGetQueryPoolResults(r.device,r.timings,0,2,sizeof(stamps),stamps,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT)==VK_SUCCESS,"Benchmark timestamps unavailable");
                    const auto mask=validBits==64?~uint64_t(0):(uint64_t(1)<<validBits)-1;
                    const double us=double((stamps[1]-stamps[0])&mask)*properties.limits.timestampPeriod/1000/repeats;
                    if(sample>=5)benchmark<<sample-5<<','<<activeCount<<','<<data.bones.size()<<','<<1.f/60<<','<<repeats<<','<<us<<','<<mode<<'\n';
                }
                }
                }
                Check(bool(benchmark),"Wind benchmark evidence write failed");
                std::cout<<"TREE_WIND_BENCHMARK_PASS instances="<<count<<" bones="<<data.bones.size()<<" samples=20\n";
            }
            std::cout<<"TREE_WIND_GPU_PASS branchAngle="<<branchMotion<<" instanceDifference="<<instanceDifference
                <<" leafMotion="<<leafMotion<<" radiusError="<<radiusError<<" jointError="<<jointError<<"\n";
            VerifyTreeShadowGpu(*device);
        }
        Check(errors==0,"Vulkan validation errors occurred");m_GraphicsDevice=nullptr;return true;
    }
    catch(const std::exception& e) {m_GraphicsDevice=nullptr;std::cerr<<"TREE_WIND_GPU_FAIL: "<<e.what()<<'\n';return false;}
}
