#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDescriptorManager.h"
#include "../EngineCore/RenderCore/VulkanCore/VansTexture.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/GICore/VansGIInstanceMaterial.h"
#include "../EngineCore/RenderCore/GICore/VansGIScrollingGrid.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeLayout.h"
#include "../EngineCore/RenderCore/VansShaderManager.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/constants.hpp>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
namespace
{
using namespace VansGraphics;
using Record = VansGIReceiverVisibility::Record;
uint32_t errors=0;
void Check(bool value,const char* message)
{
    if (!value)
    {
        std::cerr << "[GIReceiverVisibilityGPU] FAILED: " << message << std::endl;
        throw std::runtime_error(message);
    }
}
VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void*)
{
    if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) { ++errors; std::cerr<<data->pMessage<<std::endl; }
    return VK_FALSE;
}
struct Window : INativeWindowProvider
{
    GLFWwindow* handle=nullptr;
    void* GetNativeWindowHandle() const override { return handle; }
    ~Window() { if(handle) glfwDestroyWindow(handle);glfwTerminate(); }
};
struct Fixture
{
    Window window;
    std::unique_ptr<VansVKDevice> device;
    std::vector<std::unique_ptr<VansVKBuffer>> buffers;
    std::vector<std::unique_ptr<VansTexture>> textures;
    std::vector<VkAccelerationStructureKHR> acceleration;
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    VkDescriptorSetLayout rootLayout{},passLayout{};
    void TestBias();
    void TestLightingContribution();
    void TestResourceOwner();
    void TestScrollingReuse();
    void TestRegionTransition();
    std::vector<VkDescriptorSet> rootSets,passSets;
    VansRayTracingShader* trace{};
    VansComputeShader *prepare{}, *reproject{}, *invalidateShader{};
    VansVKBuffer *bias{}, *current{},*history{},*work{},*states{},*previous{},*info{},*layout{},*anchors{};
    VansVKBuffer* instanceMaterials{};
    static constexpr uint32_t Width=1024,Height=512,CacheWidth=Width/4,CacheHeight=Height/4,Count=CacheWidth*CacheHeight;
    static constexpr VkDeviceSize CacheBytes=16+Count*sizeof(Record);
    struct State { glm::vec4 next{0,0,0,1},published{};glm::uvec4 metadata{1,0,256,0}; };
    std::array<State,512> probeStates{};
    VansSSGIParameters params{};
    glm::mat4 viewProjection{0.0f};
    VkQueryPool timing{};
    double lastGpuMilliseconds = 0.0;
    bool surfaceHistoryValid = false;
    ~Fixture()
    {
        if(!device) return;
        vkDeviceWaitIdle(device->GetLogicDevice());
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(rootSets);descriptors->DestroyDescriptorSet(passSets);
        descriptors->ReleaseDescriptorSetLayout(rootLayout);descriptors->ReleaseDescriptorSetLayout(passLayout);
        for(auto as:acceleration) device->DestroyAccelerationStructure(as);
        textures.clear();
        for(auto& buffer:buffers) buffer->DestroyVulkanBuffer(device->GetLogicDevice());
        buffers.clear();
        std::cout << "[GIReceiverVisibilityGPU] fixture resources released" << std::endl;
        if (timing) vkDestroyQueryPool(device->GetLogicDevice(), timing, nullptr);
        if(messenger) destroyMessenger(device->GetInstance(),messenger,nullptr);
        device.reset(); // shader/pipeline cache 按正式设备关闭顺序释放。
        m_GraphicsDevice=nullptr;
        std::cout << "[GIReceiverVisibilityGPU] device teardown completed" << std::endl;
    }
    VansVKCommandBuffer& Command() { return device->GetImmediateGraphicsCommandBuffer(); }
    void Begin() { Check(Command().BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"begin fixture command"); }
    void End()
    {
        Check(Command().EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device->GetGraphicsQueue(),device->GetLogicDevice(),
            {Command().GetVKCommandBuffer()},{},{},Command().m_CommandBufferFinishSubmitFence) && Command().ResetCommandBuffer(false),"submit fixture command");
    }
    VansVKBuffer* Buffer(VkDeviceSize size,const void* data=nullptr,VkBufferUsageFlags extra=0)
    {
        auto buffer=std::make_unique<VansVKBuffer>();
        Check(buffer->CreatVulkanBuffer(device->GetLogicDevice(),size,VK_FORMAT_R32_UINT,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|
            VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT|extra,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && buffer->PersistentMap(),"fixture buffer allocation");
        std::memset(buffer->GetMappedPtr(),0,size);
        if(data) std::memcpy(buffer->GetMappedPtr(),data,size);
        auto* result=buffer.get();buffers.push_back(std::move(buffer));return result;
    }
    VkDeviceAddress Address(VansVKBuffer* buffer)
    {
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO}; info.buffer=buffer->GetNativeBuffer();
        auto function=reinterpret_cast<PFN_vkGetBufferDeviceAddress>(vkGetDeviceProcAddr(device->GetLogicDevice(),"vkGetBufferDeviceAddress"));
        return function(device->GetLogicDevice(),&info);
    }
    VkAccelerationStructureKHR Build(VkAccelerationStructureTypeKHR type,VkAccelerationStructureGeometryKHR geometry,uint32_t count)
    {
        VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        build.type=type;build.mode=VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;build.geometryCount=1;build.pGeometries=&geometry;
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        vkGetAccelerationStructureBuildSizesKHR(device->GetLogicDevice(),VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,&build,&count,&sizes);
        auto* storage=Buffer(sizes.accelerationStructureSize,nullptr,VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.type=type;create.size=sizes.accelerationStructureSize;create.buffer=storage->GetNativeBuffer();
        VkAccelerationStructureKHR as{};
        Check(vkCreateAccelerationStructureKHR(device->GetLogicDevice(),&create,nullptr,&as)==VK_SUCCESS,"create fixture AS");
        acceleration.push_back(as);
        auto* scratch=Buffer(sizes.buildScratchSize+65536);
        build.scratchData.deviceAddress=(Address(scratch)+65535)&~VkDeviceAddress(65535);
        build.dstAccelerationStructure=as;
        VkAccelerationStructureBuildRangeInfoKHR range{};range.primitiveCount=count;auto* rangePtr=&range;
        Command().BuildAccelerationStructures(&build,&rangePtr);
        Barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR|VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        return as;
    }
    void Barrier(VkPipelineStageFlags a,VkPipelineStageFlags b,VkAccessFlags c,VkAccessFlags d)
    { VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=c;barrier.dstAccessMask=d;Command().PipelineBarrier(a,b,{barrier}); }
    VansTexture* Texture(uint32_t width,uint32_t height,const std::vector<glm::vec4>& data)
    {
        auto texture=std::make_unique<VansTexture>();
        texture->LoadFromMemory(Command(),data.data(),data.size()*sizeof(glm::vec4),width,height,
            VK_FORMAT_R32G32B32A32_SFLOAT,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        auto* result=texture.get();textures.push_back(std::move(texture));return result;
    }
    void BindBuffer(VkDescriptorSet set,uint32_t binding,VansVKBuffer* buffer,uint32_t count=1,VkDescriptorType type=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
    {
        std::vector<VkDescriptorBufferInfo> data(count,{buffer->GetNativeBuffer(),0,buffer->GetBufferSize()});
        VansVKDescriptorManager::GetInstance()->WriteBufferDescriptor(set,binding,type,data);
    }
    void Initialize();
    void BindInput(uint32_t binding, const std::vector<glm::vec4>& pixels)
    {
        auto* texture = Texture(Width, Height, pixels);
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(passSets[0], binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{texture->GetImage().GetSampler(), texture->GetImage().GetImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->CommitDescriptorUpdates();
    }
    void PlaneView(glm::vec2 shift, glm::vec2 oldShift)
    {
        std::vector<glm::vec4> pixels(Width * Height);
        for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
            pixels[y * Width + x] = glm::vec4((float(x) - float(Width)*.5f + shift.x) * .001f, .2f,
                (float(y) - float(Height)*.5f + shift.y) * .001f, 1);
        BindInput(0, pixels);
        std::fill(pixels.begin(), pixels.end(), glm::vec4((oldShift - shift) / glm::vec2(Width, Height), 0, 0));
        BindInput(3, pixels);
        viewProjection = glm::mat4(0.0f);
        viewProjection[0][0] = 2.0f / (.001f * Width);
        viewProjection[2][1] = -2.0f / (.001f * Height);
        viewProjection[3] = glm::vec4((.5f - shift.x) * 2.0f / Width,
            (shift.y - .5f) * 2.0f / Height, .5f, 1.0f);
    }
    void Invalidate(uint32_t frame, bool enabled, const VansGIReceiverInvalidation& invalidation)
    {
        if (!invalidation.Any() || frame == 0u || !enabled) return;
        struct Push { glm::uvec4 frame; VansGIReceiverInvalidation invalidation; } push{
            glm::uvec4(CacheWidth, CacheHeight, frame, enabled ? 1u : 0u), invalidation};
        static_assert(sizeof(Push) == 96);
        Command().EnsureComputeShader(*invalidateShader, {rootLayout, passLayout});
        Command().DispatchCompute(*invalidateShader, (Count + 63) / 64, 1, 1,
            {rootSets[0], passSets[0]}, &push, sizeof(push));
        Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
    void Trace()
    {
        auto* pipeline=trace->GetRayTracingPipeline(device.get(),{rootLayout,passLayout});Check(pipeline!=nullptr,"production occlusion pipeline");
        Command().BindRayTracingPipeline(*pipeline);Command().BindRayTracingDescriptorSets(*pipeline,0,{rootSets[0],passSets[0]});
        Command().TraceRays(*pipeline,VansGIReceiverVisibility::RayBudget,1,1);
    }
    void Snapshot()
    {
        Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_READ_BIT);
        Command().CopyBuffer(current->GetNativeBuffer(),history->GetNativeBuffer(),0,0,CacheBytes);
        Command().CopyBuffer(states->GetNativeBuffer(),previous->GetNativeBuffer(),0,0,sizeof(probeStates));
        Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_HOST_READ_BIT);
    }
    // 阶段控制仅供契约测试隔离贡献；正式管线通过独立调用接入，不提供运行期开关。
    uint32_t Frame(uint32_t frame,bool enabled=true,bool stable=true,
        bool traceRays=true,glm::vec2 jitter=glm::vec2(0),const VansGIReceiverInvalidation& invalidation={})
    {
        Begin();
        vkCmdResetQueryPool(Command().GetVKCommandBuffer(), timing, 0, 2);
        vkCmdWriteTimestamp(Command().GetVKCommandBuffer(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timing, 0);
        Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        Command().FillBuffer(work->GetNativeBuffer(),0,16,0);
        Command().FillBuffer(work->GetNativeBuffer(),16,VansGIReceiverVisibility::WorkBytes-16,0xffffffffu);
        Command().FillBuffer(anchors->GetNativeBuffer(),0,Count*4,0xffffffffu);
        Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        struct Push { glm::uvec4 frame;glm::vec4 jitter; } push{
            glm::uvec4(CacheWidth,CacheHeight,frame,enabled?1:0),
            glm::vec4(jitter,surfaceHistoryValid && !invalidation.Any()?1.f:0.f,0)};
        static_assert(sizeof(Push)==32);
        Invalidate(frame, enabled, invalidation);
        if (stable)
        {
            struct ReprojectPush { glm::uvec4 frame; glm::mat4 matrix; } project{push.frame, viewProjection};
            Command().EnsureComputeShader(*reproject, {rootLayout, passLayout});
            Command().DispatchCompute(*reproject, (Count + 63) / 64, 1, 1,
                {rootSets[0], passSets[0]}, &project, sizeof(project));
            Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        }
        Command().EnsureComputeShader(*prepare,{rootLayout,passLayout});
        Command().DispatchCompute(*prepare,CacheWidth/8,CacheHeight/8,1,{rootSets[0],passSets[0]},&push,sizeof(push));
        Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        if(enabled && traceRays) Trace();
        Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        Snapshot();
        vkCmdWriteTimestamp(Command().GetVKCommandBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timing, 1);
        End();
        uint64_t ticks[2]{};
        Check(vkGetQueryPoolResults(device->GetLogicDevice(), timing, 0, 2, sizeof(ticks), ticks,
            sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS, "receiver GPU timestamp readback");
        lastGpuMilliseconds = double(ticks[1] - ticks[0]) * VansVKDevice::GetTimestampPeriodMs(device->GetPhysicalDevice());
        const auto* counters=static_cast<const uint32_t*>(work->GetMappedPtr());
        const auto rays=counters[1]+std::min(counters[3],VansGIReceiverVisibility::UrgentRays-
            std::min(counters[0],VansGIReceiverVisibility::UrgentRays));
        Check(rays<=VansGIReceiverVisibility::RayBudget,"ray budget overflow");
        const auto* tasks=reinterpret_cast<const glm::uvec2*>(counters+4);
        uint32_t selected=0;
        const uint32_t highEnd=VansGIReceiverVisibility::FairRays+std::min(counters[0],VansGIReceiverVisibility::UrgentRays);
        for(uint32_t lane=0;lane<VansGIReceiverVisibility::RayBudget;++lane)
        {
            const uint32_t index=lane<highEnd?lane:VansGIReceiverVisibility::RayBudget+lane-highEnd;
            if(tasks[index].x!=~0u) ++selected;
        }
        Check(selected==rays,"selected task count differs from shared ray budget accounting");
        return rays;
    }
};
glm::vec4 Surface(glm::vec3 P,glm::vec3 N)
{
    N/=std::abs(N.x)+std::abs(N.y)+std::abs(N.z);glm::vec2 e(N.x,N.z);
    if(N.y<0) e=glm::vec2(1-std::abs(e.y),1-std::abs(e.x))*glm::vec2(e.x>=0?1.f:-1.f,e.y>=0?1.f:-1.f);
    auto oct=glm::uvec2(glm::round((e*.5f+.5f)*255.f));
    return glm::vec4(P,float(oct.x|(oct.y<<8u)|(1u<<16u)));
}
void Fixture::Initialize()
{
    Check(glfwInit()!=0,"GLFW initialize");glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
    window.handle=glfwCreateWindow(64,64,"GI receiver visibility GPU contract",nullptr,nullptr);Check(window.handle!=nullptr,"hidden fixture window");
    device=std::make_unique<VansVKDevice>(VkExtent2D{64,64},&window);Check(device->IsInitialized(),"Vulkan initialize");m_GraphicsDevice=device.get();
    VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    query.queryType = VK_QUERY_TYPE_TIMESTAMP; query.queryCount = 2;
    Check(vkCreateQueryPool(device->GetLogicDevice(), &query, nullptr, &timing) == VK_SUCCESS, "receiver GPU timestamps");
    auto createMessenger=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(device->GetInstance(),"vkCreateDebugUtilsMessengerEXT"));
    destroyMessenger=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(device->GetInstance(),"vkDestroyDebugUtilsMessengerEXT"));
    VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    debug.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;debug.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;debug.pfnUserCallback=Validation;
    if(createMessenger && destroyMessenger)
        Check(createMessenger(device->GetInstance(),&debug,nullptr,&messenger)==VK_SUCCESS,"validation messenger");
    auto& shaders=VansShaderManager::Get();
    shaders.RegisterRayTracingShader("GIReceiverVisibilityTrace","EngineAssets/Shaders/GIReceiverVisibilityTrace");
    shaders.RegisterComputeShader("GIReceiverVisibilityPrepare","EngineAssets/Shaders/GIReceiverVisibilityPrepare",32);
    shaders.RegisterComputeShader("GIReceiverVisibilityReproject","EngineAssets/Shaders/GIReceiverVisibilityReproject",80);
    shaders.RegisterComputeShader("GIReceiverVisibilityInvalidate","EngineAssets/Shaders/GIReceiverVisibilityInvalidate",96);
    shaders.RegisterRayTracingShader("GIReceiverBias","EngineAssets/Shaders/GIReceiverBias");
    Check(shaders.LoadAll(std::filesystem::current_path().generic_string()+"/",
        std::filesystem::current_path()/"Library/Artifacts/Shaders",device->GetLogicDevice()),"production visibility shaders");
    trace=shaders.FindRayTracingShader("GIReceiverVisibilityTrace");prepare=shaders.FindComputeShader("GIReceiverVisibilityPrepare");
    reproject=shaders.FindComputeShader("GIReceiverVisibilityReproject");
    invalidateShader=shaders.FindComputeShader("GIReceiverVisibilityInvalidate");
    Begin();
    std::vector<glm::vec3> vertices;
    std::vector<uint32_t> indices;
    auto quad=[&](glm::vec3 a,glm::vec3 b,glm::vec3 c,glm::vec3 d) { uint32_t n=uint32_t(vertices.size());vertices.insert(vertices.end(),{a,b,c,d});indices.insert(indices.end(),{n,n+1,n+2,n,n+2,n+3}); };
    quad({0,-1,-1},{0,1,-1},{0,1,1},{0,-1,1}); // 有限墙面
    quad({-1,0,3},{1,0,3},{1,0,5},{-1,0,5}); // 单面地板
    quad({-1,0,7},{1,0,7},{1,1,7},{-1,1,7}); // 台阶立面
    quad({-1,1,7},{1,1,7},{1,1,8},{-1,1,8}); // 台阶顶面
    auto* vertex=Buffer(vertices.size()*sizeof(glm::vec3),vertices.data(),VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    auto* index=Buffer(indices.size()*4,indices.data(),VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};geometry.geometryType=VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    // 与 VansMesh::BuildBLAS 一致：必须在不透明 BLAS 上验证实例级裁剪覆盖。
    geometry.flags=VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& triangle=geometry.geometry.triangles;triangle.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    triangle.vertexFormat=VK_FORMAT_R32G32B32_SFLOAT;triangle.vertexStride=sizeof(glm::vec3);triangle.maxVertex=uint32_t(vertices.size()-1);
    triangle.vertexData.deviceAddress=Address(vertex);triangle.indexType=VK_INDEX_TYPE_UINT32;triangle.indexData.deviceAddress=Address(index);
    auto blas=Build(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,geometry,uint32_t(indices.size()/3));
    VkAccelerationStructureDeviceAddressInfoKHR addressInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};addressInfo.accelerationStructure=blas;
    const std::array<GIInstanceMaterialGPU,9> materials={
        GIInstanceMaterialGPU::Resolve(0xffffffffu,false,.5f),
        GIInstanceMaterialGPU::Resolve(0,true,.5f),
        GIInstanceMaterialGPU::Resolve(1,true,.25f),
        GIInstanceMaterialGPU::Resolve(1,true,.75f),
        GIInstanceMaterialGPU::Resolve(0,false,.75f),
        GIInstanceMaterialGPU::Resolve(1,true,.5f),
        GIInstanceMaterialGPU::ResolveCloth(0,false,.5f,true,{.2f,.3f,.4f},.6f),
        GIInstanceMaterialGPU::ResolveCloth(0,true,.75f,true,{1,1,1},1),
        GIInstanceMaterialGPU::ResolveCloth(0,false,.5f,false,{1,1,1},1)};
    Check(materials[0].InstanceFlags()==VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR &&
        materials[1].InstanceFlags()==VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR,
        "opaque and alpha-tested instances must select different traversal paths");
    Check(GIInstanceMaterialGPU::Resolve(0,true,0).InstanceFlags()==VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR,
        "zero alpha cutoff must retain opaque fast path");
    Check(materials[6].InstanceFlags()==VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR,
        "editable opaque Cloth must permit later mask/sidedness changes without TLAS rebuild");
    VkAccelerationStructureInstanceKHR instances[materials.size()]{};
    for(uint32_t i=0;i<materials.size();++i)
    {
        instances[i].transform.matrix[0][0]=instances[i].transform.matrix[1][1]=instances[i].transform.matrix[2][2]=1;
        instances[i].transform.matrix[0][3]=float(i)*5;instances[i].mask=255;
        instances[i].flags=materials[i].InstanceFlags();
        instances[i].accelerationStructureReference=vkGetAccelerationStructureDeviceAddressKHR(device->GetLogicDevice(),&addressInfo);
    }
    auto* instanceBuffer=Buffer(sizeof(instances),instances,VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    geometry={VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};geometry.geometryType=VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.data.deviceAddress=Address(instanceBuffer);
    auto tlas=Build(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,geometry,uint32_t(materials.size()));
    End(); // 纹理上传拥有自己的 immediate command 提交，先完成 AS 构建。
    std::cout << "[GIReceiverVisibilityGPU] AS ready" << std::endl;
    auto* transparent=Texture(1,1,{glm::vec4(0)});
    auto* halfCoverage=Texture(1,1,{glm::vec4(.5f)});
    auto* clothCoverage=Texture(1,1,{glm::vec4(.5f,0,0,0)}); // R 与 A 故意不同。
    std::vector<uint16_t> hitVertices(vertices.size()*14,0); // any-hit 只使用 UV，所有 UV 均为零。
    auto* hitVertex=Buffer(hitVertices.size()*2,hitVertices.data());
    uint32_t modelIds[materials.size()]{};
    auto* model=Buffer(sizeof(modelIds),modelIds);instanceMaterials=Buffer(sizeof(materials),materials.data());
    bias=Buffer(16+Count*32);
    current=Buffer(CacheBytes);history=Buffer(CacheBytes);work=Buffer(VansGIReceiverVisibility::WorkBytes);
    anchors=Buffer(Count*4);
    states=Buffer(sizeof(probeStates),probeStates.data());previous=Buffer(sizeof(probeStates),probeStates.data());
    info=Buffer(sizeof(params));layout=Buffer(1024);
    const auto ah=VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    Check(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom({
        {0,VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,1,VK_SHADER_STAGE_RAYGEN_BIT_KHR,nullptr},
        {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,ah,nullptr},{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,ah,nullptr},
        {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,ah,nullptr},{7,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,ah,nullptr},
        {14,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,ah,nullptr},
        {50,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,3,ah,nullptr}},rootLayout,rootSets),"root descriptors");
    const VkShaderStageFlags stages=VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for(uint32_t i=0;i<4;++i) bindings.push_back({i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stages,nullptr});
    bindings.push_back({4,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,stages,nullptr});
    bindings.push_back({16,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2,stages,nullptr});
    for(uint32_t i:{6u,7u,8u,9u,10u,11u,12u,15u}) bindings.push_back({i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,i==6?GI_PROBE_LAYOUT_BUFFER_COUNT:(i==7||i==8)?kGIMaximumRegionCount:1u,stages,nullptr});
    Check(VansDescriptorSetLayoutFactory::CreateAndAllocate_Custom(bindings,passLayout,passSets),"pass descriptors");
    auto* descriptors=VansVKDescriptorManager::GetInstance();descriptors->BeginDescriptorUpdate();
    VkWriteDescriptorSetAccelerationStructureKHR asInfo{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};asInfo.accelerationStructureCount=1;asInfo.pAccelerationStructures=&tlas;
    VkWriteDescriptorSet asWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};asWrite.pNext=&asInfo;asWrite.dstSet=rootSets[0];asWrite.dstBinding=0;
    asWrite.descriptorCount=1;asWrite.descriptorType=VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;vkUpdateDescriptorSets(device->GetLogicDevice(),1,&asWrite,0,nullptr);
    BindBuffer(rootSets[0],3,hitVertex);BindBuffer(rootSets[0],4,index);BindBuffer(rootSets[0],5,model);BindBuffer(rootSets[0],7,instanceMaterials);
    descriptors->WriteImageDescriptor(rootSets[0],50,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{transparent->GetImage().GetSampler(),transparent->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
         {halfCoverage->GetImage().GetSampler(),halfCoverage->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
         {clothCoverage->GetImage().GetSampler(),clothCoverage->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    BindBuffer(passSets[0],4,info,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);BindBuffer(passSets[0],6,layout,GI_PROBE_LAYOUT_BUFFER_COUNT);BindBuffer(passSets[0],7,states,kGIMaximumRegionCount);
    BindBuffer(passSets[0],8,previous,kGIMaximumRegionCount);BindBuffer(passSets[0],9,history);BindBuffer(passSets[0],10,current);BindBuffer(passSets[0],11,work);
    glm::uvec4 biasMeshLayout[2]={glm::uvec4(28,0,6,10),glm::uvec4(0)};
    BindBuffer(rootSets[0],14,Buffer(sizeof(biasMeshLayout),biasMeshLayout));
    BindBuffer(passSets[0],15,bias);
    BindBuffer(passSets[0],12,anchors);
    std::vector<glm::vec4> image(Width*Height);
    for(uint32_t y=0;y<Height;++y) for(uint32_t x=0;x<Width;++x) image[y*Width+x]=glm::vec4((float(x)-float(Width)*.5f)*.001f,.2f,(float(y)-float(Height)*.5f)*.001f,1);
    auto* position=Texture(Width,Height,image);
    std::fill(image.begin(),image.end(),glm::vec4(0,1,0,0));auto* normal=Texture(Width,Height,image);
    std::fill(image.begin(),image.end(),glm::vec4(0));auto* material=Texture(Width,Height,image);auto* motion=Texture(Width,Height,image);
    const VkDescriptorImageInfo emptySurface{motion->GetImage().GetSampler(),motion->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    descriptors->WriteImageDescriptor(passSets[0],16,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,{emptySurface,emptySurface});
    VansTexture* images[]={position,normal,material,motion};
    for(uint32_t i=0;i<4;++i) descriptors->WriteImageDescriptor(passSets[0],i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{images[i]->GetImage().GetSampler(),images[i]->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->CommitDescriptorUpdates();
    viewProjection[0][0]=2.0f/(.001f*Width);viewProjection[2][1]=-2.0f/(.001f*Height);
    viewProjection[3]=glm::vec4(1.0f/Width,-1.0f/Height,.5f,1.0f);
    std::cout << "[GIReceiverVisibilityGPU] resources ready" << std::endl;
}
void Fixture::TestLightingContribution()
{
    std::ifstream file("Source/Tests/Shaders/GIReceiverLightingcomp.spv",std::ios::binary|std::ios::ate);
    Check(bool(file),"fallback shader artifact");
    const auto bytes=static_cast<size_t>(file.tellg());std::vector<uint32_t> code(bytes/4);
    file.seekg(0);file.read(reinterpret_cast<char*>(code.data()),bytes);
    struct PipelineScope
    {
        VkDevice device{};VkShaderModule module{};VkPipelineLayout layout{};VkPipeline pipeline{};VkImageView opaqueView{};
        ~PipelineScope()
        {
            if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);
            if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
            if(module)vkDestroyShaderModule(device,module,nullptr);
            VansVKImage::DestroyImageView(device,opaqueView);
        }
    } pipeline;
    pipeline.device=device->GetLogicDevice();
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=bytes;module.pCode=code.data();
    Check(vkCreateShaderModule(pipeline.device,&module,nullptr,&pipeline.module)==VK_SUCCESS,"fallback module");
    const VkDescriptorSetLayout layouts[]={rootLayout,passLayout};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layoutInfo.setLayoutCount=2;layoutInfo.pSetLayouts=layouts;
    Check(vkCreatePipelineLayout(pipeline.device,&layoutInfo,nullptr,&pipeline.layout)==VK_SUCCESS,"fallback layout");
    VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};compute.layout=pipeline.layout;
    compute.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,pipeline.module,"main",nullptr};
    Check(vkCreateComputePipelines(pipeline.device,VK_NULL_HANDLE,1,&compute,nullptr,&pipeline.pipeline)==VK_SUCCESS,"fallback pipeline");

    const std::vector<glm::vec4> previewPixels={glm::vec4(.2f,.4f,.6f,0),glm::vec4(.2f,.4f,.6f,-1),
        glm::vec4(.2f,.4f,.6f,1.0f/255.0f),glm::vec4(.2f,.4f,.6f,2)};
    auto* preview=Texture(4,1,previewPixels);
    pipeline.opaqueView=preview->GetImage().CreateLayerMipView(pipeline.device,0,0,
        {VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_ONE});
    Check(pipeline.opaqueView!=VK_NULL_HANDLE,"opaque preview view");
    auto* descriptors=VansVKDescriptorManager::GetInstance();
    descriptors->BeginDescriptorUpdate();
    descriptors->WriteImageDescriptor(passSets[0],2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{preview->GetImage().GetSampler(),pipeline.opaqueView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->WriteImageDescriptor(passSets[0],3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        {{preview->GetImage().GetSampler(),preview->GetImage().GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    descriptors->CommitDescriptorUpdates();

    std::array<State,32> published{};
    std::memcpy(states->GetMappedPtr(),published.data(),sizeof(published));
    auto* records=reinterpret_cast<Record*>(static_cast<char*>(current->GetMappedPtr())+16);
    for(uint32_t i=0;i<12;++i)
    {
        records[i]={};records[i].metadata=glm::uvec4(0,9,255,0);
        for(uint32_t p=0;p<16;++p)records[i].probes[p/4][p%4]=p<8?p:~0u;
    }
    records[1].metadata.w=4; // 保留一个有光的可见 Probe。
    records[2].metadata.w=255;
    records[3].metadata.z=0; // 未知遮挡仍用距离矩。
    records[6].metadata.w=1; // 可见 Probe 的 RGB 为黑，但支持权重非零。
    records[7].metadata.x=1; // 同槽号属于不同区域，不能混用。
    for(uint32_t p=0;p<8;++p) records[7].probes[p/4][p%4]=(1u<<28u)|p;
    for(uint32_t p=0;p<8;++p) records[8].probes[p/4][p%4]=(1u<<28u)|p;
    for(auto& ids:records[11].probes)ids=glm::uvec4(24,25,26,27); // 候选身份不匹配。

    for(uint32_t i=0;i<12;++i)
    {
        const uint32_t snapshot=records[i].metadata.z | (records[i].metadata.w<<16u);
        std::memcpy(&records[i].anchor.w,&snapshot,sizeof(snapshot));
    }
    records[9].anchor.w=0.0f; // 新补测：距离矩估计被实际全遮挡纠正。
    auto* header=static_cast<glm::uvec4*>(current->GetMappedPtr());
    const glm::uvec4 savedHeader=*header;
    *header=glm::uvec4(1u,12u,1u,2u);
    const glm::vec4 treeSurface(1.f,1.f,1.f,float(128u | (128u<<8u) | (11u<<16u)));
    records[0].surface=treeSurface;
    records[0].anchor.z=1.f;
    records[1].anchor.z=2.f;
    for(uint32_t i=12u;i<14u;++i)
    {
        records[i]=records[0];
        records[i].anchor.z=0.f;
        records[i].metadata.w=1u;
    }
    auto close=[](glm::vec4 a,glm::vec4 b){return glm::all(glm::lessThanEqual(glm::abs(a-b),glm::vec4(2e-6f)));};
    for(uint32_t variant=0;variant<3;++variant)
    {
        std::vector<glm::vec4> radiance(32*16),moments(64*32);
        for(uint32_t y=0;y<16;++y)for(uint32_t x=0;x<32;++x)
        {
            uint32_t p=x/8+(y/8)*4;
            radiance[y*32+x]=variant==2||p==0?glm::vec4(0):glm::vec4(float(p),.25f*float(p),.1f,1);
        }
        for(uint32_t y=0;y<32;++y)for(uint32_t x=0;x<64;++x)
        {
            uint32_t p=x/16+(y/16)*4;
            moments[y*64+x]=variant==1?glm::vec4(0):p%2==0?glm::vec4(10,100,0,0):glm::vec4(.1f,.02f,0,0);
        }
        auto* atlas=Texture(32,16,radiance);auto* visibility=Texture(64,32,moments);
        auto atlasView=atlas->GetImage().CreateMipArrayView(device->GetLogicDevice(),0);
        auto visibilityView=visibility->GetImage().CreateMipArrayView(device->GetLogicDevice(),0);
        descriptors->BeginDescriptorUpdate();
        descriptors->WriteImageDescriptor(passSets[0],0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{atlas->GetImage().GetSampler(),atlasView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->WriteImageDescriptor(passSets[0],1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            {{visibility->GetImage().GetSampler(),visibilityView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        descriptors->CommitDescriptorUpdates();
        Begin();Barrier(VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        auto cmd=Command().GetVKCommandBuffer();const VkDescriptorSet sets[]={rootSets[0],passSets[0]};
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.layout,0,2,sets,0,nullptr);vkCmdDispatch(cmd,1,1,1);
        Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);End();
        atlas->GetImage().DestroyImageView(device->GetLogicDevice(),atlasView);
        visibility->GetImage().DestroyImageView(device->GetLogicDevice(),visibilityView);
        const auto* values=static_cast<const glm::vec4*>(work->GetMappedPtr());
        for(uint32_t i=0;i<12;++i)
        {
            auto actual=values[i*4],correction=values[i*4+1],baseline=values[i*4+2];
            if(i==0 || i==8 || i==9 || i==10) Check(close(actual,glm::vec4(0)),"Known occlusion resurrected light");
            if(i==3 || i==4 || i==7 || i==11) Check(close(actual,baseline),"Unknown evidence changed DDGI estimate");
            if(i!=9) Check(close(correction,glm::vec4(0)),"Stable or unknown evidence fabricated a lighting correction");
            if(i==9) Check(close(correction,glm::vec4(-glm::vec3(baseline),0)),"Measured correction differs from previous contribution");
            Check(values[i*4+3].x==(i==4?0.0f:1.0f) && values[i*4+3].y==float(records[i].metadata.z) &&
                values[i*4+3].z==float(records[i].metadata.w),"lighting evaluation mutated visibility context");
            if(i==5)Check(close(actual,glm::vec4(0)),"unpublished probes fabricated light/support");
            Check(std::abs(values[i*4+3].w-(i==5?0.f:1.f))<1e-5f,"Published support confused occlusion or legal black with an unpublished probe");
        }
        if(variant==0)
        {
            Check(close(values[0],glm::vec4(0)) && values[2].x>0,"Known all-blocked record must reject the leaking base estimate");
            const glm::vec3 singleProbe=glm::vec3(2,.5f,.1f)/glm::pi<float>();
            Check(glm::length(glm::vec3(values[4])-singleProbe)<2e-6f,"Single visible probe changed its irradiance");
            Check(values[6*4].w>0 && values[6*4].x==0,"legitimate black irradiance triggered fallback");
            Check(!close(values[1*4],values[1*4+2]),"partial visibility fixture must distinguish baseline from strict sampling");
        }
        if(variant==1)Check(close(values[0],glm::vec4(0)),"baseline distance moments were bypassed");
        if(variant==2)Check(values[2*4].w>0 && values[2*4].x==0,"Visible black published DDGI lost support");
        const auto neighborBlocked=values[12*4+2],neighborVisible=values[13*4+2];
        const auto neighborUnknown=values[14*4+2],neighborBlack=values[15*4+2];
        Check(close(neighborBlocked,glm::vec4(0,0,0,1)) &&
            close(neighborUnknown,glm::vec4(0)) && close(neighborBlack,glm::vec4(0,0,0,1)),
            "Neighbor coverage confused confirmed darkness, legal black, or missing visibility");
        const glm::vec3 expectedNeighbor=variant==0?glm::vec3(2,.5f,.1f)/glm::pi<float>():glm::vec3(0);
        Check(close(neighborVisible,glm::vec4(expectedNeighbor,1)),
            "Neighbor coverage bypassed moments or ignored a confirmed visible probe");
        for(uint32_t i=0;i<4;++i)
        {
            Check(close(values[(12+i)*4],glm::vec4(glm::vec3(previewPixels[i]),1)),"GI RGB preview alpha is not opaque");
            Check(close(values[(12+i)*4+1],previewPixels[i]),"preview changed runtime RGBA metadata");
        }
        Check(close(values[12*4+3],glm::vec4(1,1,0,0)) &&
              close(values[13*4+3],glm::vec4(1,1,1,.25f)) &&
              close(values[14*4+3],glm::vec4(0,0,0,.25f)) && close(values[15*4+3],glm::vec4(0,0,0,.25f)),
            "Alternate receiver bypassed primary occlusion, surface matching, or the material gate");
    }
    *header=savedHeader;
    std::cout<<"[GIReceiverLightingGPU] known/unknown/blocked/black/correction, neighbor coverage, RGB-only preview: PASS"<<std::endl;
}

void Fixture::TestRegionTransition()
{
    const auto saved=params;
    params.screenSize=glm::vec4(Width,Height,1.f/Width,1.f/Height);
    params.regionInfo.x=2;
    params.regions[0].volumeMin=glm::vec4(-1,-1,-1,0);
    params.regions[0].volumeSizeAndBias=glm::vec4(2,2,2,0);
    params.regions[0].gridDimensionsAndPriority=glm::vec4(4,4,4,2);
    params.regions[0].traceParams.z=.5f;
    params.regions[1]=params.regions[0];
    params.regions[1].volumeMin=glm::vec4(-2,-2,-2,0);
    params.regions[1].volumeSizeAndBias=glm::vec4(4,4,4,0);
    params.regions[1].gridDimensionsAndPriority=glm::vec4(2,2,2,1);
    std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    BindInput(0,std::vector<glm::vec4>(Width*Height,glm::vec4(.6f,0,0,1)));
    Frame(0,true,false,false);
    auto* records=reinterpret_cast<Record*>(static_cast<char*>(current->GetMappedPtr())+16);
    uint32_t perRegion[2]{};
    for(uint32_t i=0;i<16;++i)
    {
        const uint32_t key=records[0].probes[i/4][i%4];
        if(key!=~0u && (key>>28u)<2u) ++perRegion[key>>28u];
    }
    std::cout<<"[GIReceiverRegionGPU] candidate counts="<<perRegion[0]<<","<<perRegion[1]<<std::endl;
    Check(perRegion[0]==8 && perRegion[1]==8,"Clipmap blend must cache both eight-probe stencils in the existing 16 slots");
    Frame(0,true,false,true);
    Check(records[0].metadata.z==65535u,"Both region stencils must complete within the existing fair-ray budget");
    Check(records[0].metadata.w==0xaaffu,"Coarse rays must use their own positions: half cross the wall while fine rays stay visible");
    const std::vector<Record> boundary(records,records+Count);
    // Keep the same surface and coarse probes while the fine volume leaves it.
    params.regions[0].volumeMin.x=-1.5f;
    std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    Frame(1,true,false,false);
    Check(records[0].metadata.x==1 && records[0].metadata.z==255u,
        "Coarse visibility must survive becoming the primary region without retracing");
    for(uint32_t i=0;i<8;++i) Check((records[0].probes[i/4][i%4]>>28u)==1u,"Coarse probe key lost region identity");
    params.regions[0].volumeMin.x=-1;
    std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    auto* old=reinterpret_cast<Record*>(static_cast<char*>(history->GetMappedPtr())+16);
    std::memcpy(old,boundary.data(),boundary.size()*sizeof(Record));
    VansGIReceiverInvalidation fine;fine.regions.x=1u;
    Frame(1,true,false,false,glm::vec2(0),fine);
    Check(records[0].metadata.z==0xff00u,"Fine-region invalidation must preserve coarse visibility in the same record");
    params=saved;std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    std::memset(current->GetMappedPtr(),0,CacheBytes);std::memset(history->GetMappedPtr(),0,CacheBytes);
    PlaneView(glm::vec2(0),glm::vec2(0));
    std::cout<<"[GIReceiverRegionGPU] PASS: two stencils, fixed capacity/budget, primary transition reuse and per-region invalidation\n";
}

void Fixture::TestScrollingReuse()
{
    const auto savedParams=params;
    const auto savedStates=probeStates;
    std::array<uint8_t,1024> savedLayout;
    std::memcpy(savedLayout.data(),layout->GetMappedPtr(),savedLayout.size());
    VansGIScrollingGrid grid;std::string error;
    Check(grid.Initialize({8,8,8},.5f,{.499f,0,0},error),error.c_str());
    auto publishLayout=[&]()
    {
        GIResolvedRegion region;
        region.scrolling=true;region.gridDimensions=grid.Dimensions();region.probeCount=grid.ProbeCount();
        region.probeSpacing=grid.Spacing();region.volumeMin=grid.Minimum();region.volumeSize=glm::vec3(grid.Dimensions())*grid.Spacing();
        region.scrollOffset=grid.RingOffset();region.blendCenter=grid.Center();region.normalBias=0;
        const auto packed=BuildGIProbeLayoutGPUData({region},nullptr);
        const auto& packet=packed.state;
        Check(packet.size()*sizeof(glm::uvec4)<=layout->GetBufferSize(),"Scrolling fixture layout overflow");
        std::memcpy(layout->GetMappedPtr(),packet.data(),packet.size()*sizeof(glm::uvec4));
        params.regionInfo.x=1;
        params.regions[0].volumeMin=glm::vec4(region.volumeMin,0);
        params.regions[0].volumeSizeAndBias=glm::vec4(region.volumeSize,0);
        params.regions[0].gridDimensionsAndPriority=glm::vec4(region.gridDimensions,0);
        params.regions[0].traceParams=glm::vec4(4,0,0,0);
        std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    };
    probeStates.fill(State{});
    std::memcpy(states->GetMappedPtr(),probeStates.data(),sizeof(probeStates));
    std::memcpy(previous->GetMappedPtr(),probeStates.data(),sizeof(probeStates));
    std::memset(history->GetMappedPtr(),0,CacheBytes);
    publishLayout();PlaneView(glm::vec2(0),glm::vec2(0));
    for(uint32_t frame=0;frame<8;++frame)Frame(frame);
    Check(Frame(8)==0u,"Scrolling fixture failed to converge before motion");
    auto* records=reinterpret_cast<Record*>(static_cast<char*>(current->GetMappedPtr())+16);
    const std::vector<Record> before(records,records+Count);
    uint32_t frame=9,recycled=0,overlapReceivers=0,enteringRays=0;double gpuMs=0;
    // Millimetre crossings, negative coordinates and reversals retain the same world receivers.
    for(const auto center:{glm::vec3(.501f,0,0),glm::vec3(.499f,0,0),glm::vec3(.501f,0,0),
        glm::vec3(-.001f,-.001f,-.001f),glm::vec3(.001f,.001f,.001f)})
    {
        std::vector<uint32_t> entering;Check(grid.Move(center,entering,error),error.c_str());
        Check(!entering.empty(),"Scrolling fixture did not cross the lattice");recycled+=uint32_t(entering.size());
        publishLayout();Begin();
        Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        for(uint32_t probe:entering)
        {
            const VkDeviceSize offset=VkDeviceSize(probe)*sizeof(State);
            Command().FillBuffer(previous->GetNativeBuffer(),offset,sizeof(State),0);
            // Immediate republication with an identical offset must still be recognized as recycled.
            Command().UpdateBuffer(states->GetNativeBuffer(),offset,sizeof(State),&probeStates[probe]);
        }
        Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);End();
        const uint32_t requested=Frame(frame++,true,true,false);
        // 扩大的预算夹具包含少量覆盖区外表面；滚动后进入覆盖区时应当申请新射线。
        // 重叠区必须保持原来的全部证据，不能用新覆盖区的工作误判为整体失效。
        const auto* counters=static_cast<const uint32_t*>(work->GetMappedPtr());
        const auto* tasks=reinterpret_cast<const glm::uvec2*>(counters+4);
        const uint32_t highEnd=VansGIReceiverVisibility::FairRays+
            std::min(counters[0],VansGIReceiverVisibility::UrgentRays);
        for(uint32_t lane=0;lane<VansGIReceiverVisibility::RayBudget;++lane)
        {
            const uint32_t taskIndex=lane<highEnd?lane:VansGIReceiverVisibility::RayBudget+lane-highEnd;
            const auto& task=tasks[taskIndex];
            if(task.x!=~0u) Check(before[task.x].metadata.z==0u,
                "Clipmap scroll requested rays for unchanged overlapping receivers");
        }
        enteringRays+=requested;
        gpuMs+=lastGpuMilliseconds;
        for(uint32_t i=0;i<Count;++i)
        {
            if(before[i].metadata.z==0u) continue;
            ++overlapReceivers;
            Check(records[i].metadata==before[i].metadata && records[i].surface==before[i].surface &&
                std::memcmp(records[i].probes,before[i].probes,sizeof(Record::probes))==0,
                "Clipmap scroll discarded visibility, changed probe identity or washed trace age in the overlap");
        }
    }
    Check(overlapReceivers>Count*4u && enteringRays>0u,"Scrolling fixture did not cover both overlap and entering surfaces");
    // 逐 Probe 回收仍必须撤销该身份，保留其他真实测量的原点和时间。
    constexpr uint32_t target=(CacheHeight/2)*CacheWidth+CacheWidth/2;
    const uint32_t changed=records[target].probes[0].x;
    static_cast<State*>(previous->GetMappedPtr())[changed].metadata=glm::uvec4(0);
    Frame(frame++,true,true,false);
    uint32_t retained=0;
    for(uint32_t i=0;i<Count;++i)
        for(uint32_t bit=0;bit<16;++bit) if(records[i].metadata.z&(1u<<bit))
        { Check(records[i].probes[bit/4][bit%4]!=changed,"Recycled probe retained stale screen visibility"); ++retained; }
    Check(retained>0,"One recycled probe discarded unaffected screen history");
    std::memset(previous->GetMappedPtr(),0,sizeof(probeStates));
    Frame(frame,true,true,false);
    for(uint32_t i=0;i<Count;++i)Check(records[i].metadata.z==0u,"Full recycle retained stale visibility");
    std::cout<<"[GIReceiverScrollGPU] PASS: five boundary/reversal moves, recycled="<<recycled
        <<", overlapRays=0, enteringRays="<<enteringRays<<", preservedReceivers="<<overlapReceivers<<", retainedBits="<<retained
        <<", scrollGpuMeanMs="<<gpuMs/5.0<<std::endl;
    params=savedParams;probeStates=savedStates;
    std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    std::memcpy(states->GetMappedPtr(),probeStates.data(),sizeof(probeStates));
    std::memcpy(previous->GetMappedPtr(),probeStates.data(),sizeof(probeStates));
    std::memcpy(layout->GetMappedPtr(),savedLayout.data(),savedLayout.size());
}

void Fixture::TestBias()
{
    struct BiasRecord { glm::vec4 surface,limits; };
    const auto saved=params;
    params={};params.screenSize=glm::vec4(Width,Height,0,0);params.regionInfo=glm::vec4(1,0,0,0);
    params.regions[0].volumeMin=glm::vec4(-1.25f,-2,-2,0);
    params.regions[0].volumeSizeAndBias=glm::vec4(4,4,4,.25f);
    params.regions[0].gridDimensionsAndPriority=glm::vec4(8,1,1,0);
    auto* shader=VansShaderManager::Get().FindRayTracingShader("GIReceiverBias");
    auto* pipeline=shader->GetRayTracingPipeline(device.get(),{rootLayout,passLayout});
    Check(pipeline!=nullptr,"production geometry bias pipeline");
    const float gaps[]={.0287428f,.099937f,.24f,.30f,.3125f,.32f};
    double milliseconds=0.0;
    for(float gap:gaps)
    {
        std::vector<glm::vec4> positions(Width*Height),normals(Width*Height,glm::vec4(1,0,0,0));
        for(uint32_t y=0;y<Height;++y) for(uint32_t x=0;x<Width;++x)
            positions[y*Width+x]=glm::vec4(-gap,(float(x)-float(Width)*.5f)*.001f,(float(y)-float(Height)*.5f)*.001f,1);
        BindInput(0,positions);BindInput(1,normals);BindInput(2,std::vector<glm::vec4>(Width*Height,glm::vec4(0)));
        std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
        Begin();
        vkCmdResetQueryPool(Command().GetVKCommandBuffer(),timing,0,2);
        vkCmdWriteTimestamp(Command().GetVKCommandBuffer(),VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,timing,0);
        Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        Command().BindRayTracingPipeline(*pipeline);Command().BindRayTracingDescriptorSets(*pipeline,0,{rootSets[0],passSets[0]});
        Command().TraceRays(*pipeline,CacheWidth,CacheHeight,1);
        Barrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT|VK_ACCESS_SHADER_READ_BIT);
        vkCmdWriteTimestamp(Command().GetVKCommandBuffer(),VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,timing,1);End();
        uint64_t ticks[2]{};
        Check(vkGetQueryPoolResults(device->GetLogicDevice(),timing,0,2,sizeof(ticks),ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)==VK_SUCCESS,"bias timestamps");
        milliseconds+=double(ticks[1]-ticks[0])*VansVKDevice::GetTimestampPeriodMs(device->GetPhysicalDevice());
        auto* values=reinterpret_cast<BiasRecord*>(static_cast<char*>(bias->GetMappedPtr())+16);
        constexpr uint32_t target=(CacheHeight/2)*CacheWidth+CacheWidth/2;
        float expectedDDGI=std::min(.25f,.8f*gap),expectedScreen=std::min(.05f,.8f*gap);
        Check(std::abs(values[target].limits.x-expectedDDGI)<1e-5f && std::abs(values[target].limits.y-expectedScreen)<1e-5f,
            "bias must preserve clear space and clamp the 2.87 cm gap before geometry");
        std::cout<<"[GIReceiverBiasGPU] gap="<<gap<<" ddgi="<<values[target].limits.x<<" screen="<<values[target].limits.y<<std::endl;
        if(gap==gaps[0])
        {
            std::memset(layout->GetMappedPtr(),0,layout->GetBufferSize());
            for(auto& state:probeStates)state={};
            std::memcpy(states->GetMappedPtr(),probeStates.data(),sizeof(probeStates));
            Frame(0,true,false);
            auto* records=reinterpret_cast<Record*>(static_cast<char*>(current->GetMappedPtr())+16);
            Check(records[target].probes[0].x==1u && records[target].probes[0].y==2u,
                "Prepare must choose the cell on the receiver side using measured bias");
            *static_cast<glm::uvec4*>(bias->GetMappedPtr())=glm::uvec4(0);
            Frame(1,true,false);
            Check(records[target].probes[0].x==2u && records[target].probes[0].y==3u,
                "disabled bias module must restore the original candidate query");
        }
    }
    // 侧向法线需要独立净空；前方透明裁剪不应压缩原偏移。
    for(uint32_t variant=0;variant<3;++variant)
    {
        const float gap=.0287428f;
        const float wall=variant==1?5.0f:0.0f;
        params.regions[0].volumeMin.x=wall-1.25f;
        std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
        std::vector<glm::vec4> positions(Width*Height);
        for(uint32_t y=0;y<Height;++y)for(uint32_t x=0;x<Width;++x)
            positions[y*Width+x]=glm::vec4(wall-gap,(float(x)-float(Width)*.5f)*.001f,(float(y)-float(Height)*.5f)*.001f,1);
        BindInput(0,positions);
        BindInput(1,std::vector<glm::vec4>(Width*Height,glm::vec4(glm::normalize(glm::vec3(1,1,0)),0)));
        BindInput(2,std::vector<glm::vec4>(Width*Height,glm::vec4(0,0,variant==2?8:0,0)));
        Begin();Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        Command().BindRayTracingPipeline(*pipeline);Command().BindRayTracingDescriptorSets(*pipeline,0,{rootSets[0],passSets[0]});
        Command().TraceRays(*pipeline,CacheWidth,CacheHeight,1);
        Barrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);End();
        auto value=reinterpret_cast<BiasRecord*>(static_cast<char*>(bias->GetMappedPtr())+16)[(CacheHeight/2)*CacheWidth+CacheWidth/2];
        if(variant==0)Check(std::abs(value.limits.x-.8f*gap)<1e-5f && std::abs(value.limits.y-.8f*gap*std::sqrt(2.0f))<1e-5f,
            "normal and shading offsets must use their own ray directions");
        if(variant==1)Check(value.limits.x==.25f && value.limits.y==.05f,"alpha cutout must preserve both offsets");
        if(variant==2)Check(value.limits.w==0.0f,"vegetation must retain existing bias path");
    }
    params=saved;std::memcpy(info->GetMappedPtr(),&params,sizeof(params));
    std::cout<<"[GIReceiverBiasGPU] moving clearance, smooth boundary, directions, candidate cell, disabled path and vegetation passed; meanMs="<<milliseconds/6.0<<std::endl;
}


}
void Fixture::TestResourceOwner()
{
    VansVKGIReceiverVisibility receiver;
    const auto before = device->QueryGpuMemorySnapshot();
    try
    {
        for (const glm::uvec2 extent : {glm::uvec2(5, 3), glm::uvec2(9, 7)})
        {
            receiver.Initialize(*device, Command(), extent.x, extent.y);
            const auto memory = device->GetGIMemorySnapshot();
            Check(memory.receiver.AllocationBytes() == device->QueryGpuMemorySnapshot().allocationBytes - before.allocationBytes &&
                memory.receiver.bufferCapacityBytes > 0 && memory.receiver.imageAllocationBytes == 0,
                "receiver memory snapshot differs from actual allocations");
            const uint64_t pixels = uint64_t(extent.x) * extent.y;
            Check(receiver.WriteBuffer().GetBufferSize() == 16 + pixels * sizeof(Record) &&
                receiver.PublishedBuffer().GetBufferSize() == receiver.WriteBuffer().GetBufferSize() &&
                receiver.bias.GetBufferSize() == 16 + pixels * 32 &&
                receiver.anchors.GetBufferSize() == pixels * 4 &&
                receiver.work.GetBufferSize() == VansGIReceiverVisibility::WorkBytes,
                "receiver owner changed native buffer capacities");
            Check(receiver.layout && receiver.sets.size() == VansCommandRecordingConfig::MaximumFramesInFlight &&
                receiver.prepareShader == prepare && receiver.reprojectShader == reproject &&
                receiver.invalidateShader == invalidateShader && receiver.state.frame == 0,
                "receiver owner changed descriptor, shader or history initialization");
            uint32_t resourceCount = 0;
            receiver.ForEachMutableBuffer([&](const char*, VkBuffer handle) {
                Check(handle != VK_NULL_HANDLE, "receiver owner omitted a mutable buffer");
                ++resourceCount;
            });
            Check(resourceCount == 5, "receiver submission inventory differs from owned resources");
            // 从真实设备资源读回头尾，确认历史清零仍经生产创建入口执行。
            auto* readback = Buffer(96);
            std::memset(readback->GetMappedPtr(), 0xff, 96);
            Begin();
            Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            uint64_t offset = 0;
            for (const auto* buffer : std::array<const VansVKBuffer*, 3>{&receiver.WriteBuffer(), &receiver.PublishedBuffer(), &receiver.bias})
            {
                Command().CopyBuffer(buffer->GetNativeBuffer(), readback->GetNativeBuffer(), 0, offset, 16);
                Command().CopyBuffer(buffer->GetNativeBuffer(), readback->GetNativeBuffer(), buffer->GetBufferSize()-16, offset+16, 16);
                offset += 32;
            }
            Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
            End();
            const auto* values = static_cast<const uint32_t*>(readback->GetMappedPtr());
            for (uint32_t i = 0; i < 24; ++i) Check(values[i] == 0, "receiver history was not cleared");

            const auto initialWrite = receiver.WriteBuffer().GetNativeBuffer();
            const auto initialHistory = receiver.PublishedBuffer().GetNativeBuffer();
            receiver.state.ResolveRecordedFrame(true);
            Check(receiver.PublishedBuffer().GetNativeBuffer() == initialWrite &&
                receiver.WriteBuffer().GetNativeBuffer() == initialHistory,
                "successful receiver publication did not rotate the existing buffers");
            receiver.state.ResolveRecordedFrame(false);
            Check(receiver.state.frame == 0 && receiver.WriteBuffer().GetNativeBuffer() == initialHistory &&
                receiver.PublishedBuffer().GetNativeBuffer() == initialWrite,
                "failed receiver recording published the write buffer");
            readback->DestroyVulkanBuffer(device->GetLogicDevice());
            receiver.state.frame = 37;
            receiver.Destroy(device->GetLogicDevice());
            receiver.Destroy(device->GetLogicDevice());
            Check(device->GetGIMemorySnapshot().receiver.AllocationBytes() == 0,
                "receiver release retained published memory");
            Check(receiver.state.frame == 0 && receiver.layout == VK_NULL_HANDLE && receiver.sets.empty(),
                "receiver release retained descriptor or frame state");
            receiver.ForEachMutableBuffer([&](const char*, VkBuffer handle) {
                Check(handle == VK_NULL_HANDLE, "receiver release retained a native buffer");
            });
        }
    }
    catch (...)
    {
        device->WaitForDevice();
        receiver.Destroy(device->GetLogicDevice());
        throw;
    }
    const auto after = device->QueryGpuMemorySnapshot();
    Check(after.allocationCount == before.allocationCount && after.allocationBytes == before.allocationBytes,
        "receiver create/release retained native allocations");
    std::cout << "[GIReceiverOwnerGPU] PASS: five buffers, descriptor ownership, clear, resize, repeated release and zero retained allocation" << std::endl;
}

bool TestGIReceiverVisibilityGpuContract()
{
    try
    {
        Fixture gpu;gpu.Initialize();gpu.TestRegionTransition();gpu.TestResourceOwner();
        struct Case { glm::vec3 P,N,Q; bool visible; };
        const std::vector<Case> cases={
            {{-1,0,0},{-1,0,0},{1,0,0},false},{{1,0,0},{1,0,0},{-1,0,0},false},
            {{-1,2,0},{-1,0,0},{1,2,0},true},{{-1,0,2},{-1,0,0},{1,0,2},true},
            {{0,1,4},{0,1,0},{0,-1,4},false},{{0,-1,4},{0,-1,0},{0,1,4},false},
            {{0,0,4},{0,1,0},{0,2,4},true},{{0,0,4},{0,1,0},{0,-2,4},false},
            {{4,0,0},{-1,0,0},{6,0,0},true},{{-1,0,0},{-1,0,0},{-.5f,0,0},true},
            {{0,.5f,6},{0,0,-1},{0,.5f,8},false},{{2,.5f,6},{0,0,-1},{2,.5f,8},true},
            {{0,2,7.5f},{0,1,0},{0,0,7.5f},false},
            {{9,0,0},{-1,0,0},{11,0,0},false}, // alpha .5 >= cutoff .25
            {{14,0,0},{-1,0,0},{16,0,0},true}, // 同 BLAS、同纹理，cutoff .75
            {{19,0,0},{-1,0,0},{21,0,0},false}, // 透明纹理但未启用裁剪：实体阻挡
            {{24,0,0},{-1,0,0},{26,0,0},false}, // alpha 等于 cutoff 时保留
            {{6,0,0},{1,0,0},{4,0,0},true}, // 反面同样执行透明裁剪
            {{29,0,0},{-1,0,0},{31,0,0},false}, // Cloth opacity R == cutoff；A=0 不参与
            {{31,0,0},{1,0,0},{29,0,0},false}, // 双面 Cloth
            {{34,0,0},{-1,0,0},{36,0,0},true}, // Cloth opacity R < cutoff
            {{36,0,0},{1,0,0},{34,0,0},true},
            {{39,0,0},{-1,0,0},{41,0,0},true}, // 单面 Cloth：背面射线穿过
            {{41,0,0},{1,0,0},{39,0,0},false}};
        gpu.params.regions[0].volumeMin=glm::vec4(-.5f,-.5f,-.5f,0);
        gpu.params.regions[0].volumeSizeAndBias=glm::vec4(float(cases.size()),1,1,0);
        gpu.params.regions[0].gridDimensionsAndPriority=glm::vec4(float(cases.size()),1,1,0);
        std::memcpy(gpu.info->GetMappedPtr(),&gpu.params,sizeof(gpu.params));
        auto* records=reinterpret_cast<Record*>(static_cast<char*>(gpu.current->GetMappedPtr())+16);
        auto* tasks=reinterpret_cast<glm::uvec2*>(static_cast<char*>(gpu.work->GetMappedPtr())+16);
        std::memset(gpu.work->GetMappedPtr(),0xff,VansGIReceiverVisibility::WorkBytes);
        for(uint32_t i=0;i<cases.size();++i)
        {
            records[i]={};records[i].surface=Surface(cases[i].P,cases[i].N);records[i].probes[0].x=i;
            gpu.probeStates[i].published=glm::vec4(cases[i].Q-glm::vec3(float(i),0,0),0);tasks[i]=glm::uvec2(i,0);
        }
        std::memcpy(gpu.states->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        gpu.Begin();gpu.Barrier(VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        gpu.Trace();gpu.Barrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);gpu.End();
        for(uint32_t i=0;i<cases.size();++i)
        {
            if(records[i].metadata.z!=1u || ((records[i].metadata.w&1u)!=0u)!=cases[i].visible)
                throw std::runtime_error("HW occlusion mismatch at finite-geometry case "+std::to_string(i));
        }
        std::cout<<"[GIReceiverVisibilityGPU] 24 opaque-BLAS and Cloth coverage/sidedness cases passed\n";
        // 不重建 BLAS/TLAS，仅通过与生产相同的 transfer -> any-hit 顺序改写布料 payload。
        for (uint32_t edit = 0; edit < 2; ++edit)
        {
            const std::array<GIInstanceMaterialGPU, 3> edited{
                GIInstanceMaterialGPU::ResolveCloth(0,true,edit == 0 ? .5f : .75f,true,{1,1,1},1),
                GIInstanceMaterialGPU::ResolveCloth(0,false,.5f,edit == 0,{1,1,1},1),
                GIInstanceMaterialGPU::ResolveCloth(0,edit != 0,.75f,true,{1,1,1},1)};
            const std::array<bool, 6> expected = edit == 0
                ? std::array<bool, 6>{false,false,false,false,false,false}
                : std::array<bool, 6>{true,true,true,false,true,true};
            for (uint32_t i = 0; i < cases.size(); ++i) records[i].metadata = glm::uvec4(0);
            gpu.Begin();
            gpu.Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
            gpu.Command().UpdateBuffer(gpu.instanceMaterials->GetNativeBuffer(),6 * sizeof(GIInstanceMaterialGPU),
                sizeof(edited),edited.data());
            gpu.Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
            gpu.Trace();
            gpu.Barrier(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);gpu.End();
            for (uint32_t i = 0; i < cases.size(); ++i)
                Check(records[i].metadata.z == 1u && ((records[i].metadata.w & 1u) != 0u) ==
                    (i < 18 ? cases[i].visible : expected[i - 18]),
                    "live Cloth coverage/sidedness update or non-Cloth preservation failed");
        }
        std::cout<<"[GIReceiverVisibilityGPU] 48 live-edit cases without AS rebuild passed\n";
        gpu.params.screenSize=glm::vec4(Fixture::Width,Fixture::Height,1.f/Fixture::Width,1.f/Fixture::Height);
        gpu.params.regionInfo=glm::vec4(1,0,0,0);gpu.params.regions[0].volumeMin=glm::vec4(-2,-2,-2,0);
        gpu.params.regions[0].volumeSizeAndBias=glm::vec4(4,4,4,0);gpu.params.regions[0].gridDimensionsAndPriority=glm::vec4(2,2,2,0);
        std::memcpy(gpu.info->GetMappedPtr(),&gpu.params,sizeof(gpu.params));
        for(auto& state:gpu.probeStates) state.published=glm::vec4(0);
        std::memcpy(gpu.states->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        uint32_t total=0;for(uint32_t frame=0;frame<4;++frame) total+=gpu.Frame(frame);
        for(uint32_t i=0;i<Fixture::Count;++i) Check(records[i].metadata.z==255u,"cold-start candidate coverage");
        Check(gpu.Frame(4)==0u,"unchanged surface must reuse visibility");
        // 保存真实 RT 生成的表面与遮挡，后续只改变历史布局或输入视图。
        std::vector<Record> baseline(records, records + Fixture::Count);
        auto* historyRecords = reinterpret_cast<Record*>(static_cast<char*>(gpu.history->GetMappedPtr()) + 16);
        constexpr uint32_t target = (Fixture::CacheHeight/2) * Fixture::CacheWidth + Fixture::CacheWidth/2;
        auto seedHistory = [&]()
        {
            *static_cast<glm::uvec4*>(gpu.history->GetMappedPtr()) = glm::uvec4(1, Fixture::CacheWidth, Fixture::CacheHeight, 0);
            std::memcpy(historyRecords, baseline.data(), baseline.size() * sizeof(Record));
            for (uint32_t i = 0; i < Fixture::Count; ++i) historyRecords[i].metadata.y = 10;
            for (auto& state : gpu.probeStates) state.published = glm::vec4(0);
            std::memcpy(gpu.states->GetMappedPtr(), gpu.probeStates.data(), sizeof(gpu.probeStates));
            std::memcpy(gpu.previous->GetMappedPtr(), gpu.probeStates.data(), sizeof(gpu.probeStates));
        };
        seedHistory();
        VansGIReceiverInvalidation otherRegion;otherRegion.regions.x=2u;
        VansGIReceiverInvalidation thisRegion;thisRegion.regions.x=1u;
        gpu.Frame(20, true, true, false, glm::vec2(0), otherRegion);
        Check(records[target].metadata.z == 255u && records[target].metadata.y == 10u,
            "another region's geometry publication must preserve screen history and its trace age");
        seedHistory();
        gpu.Frame(20, true, true, false, glm::vec2(0), thisRegion);
        Check(records[target].metadata.z == 0u,
            "changed region must not recover stale visibility through stable or neighboring history");
        seedHistory();
        std::cout << "[GIReceiverVisibilityGPU] provider-scoped screen invalidation passed\n";
        // 真实 RT 历史的半数线段经过正 X 区间；局部变化只应撤销这些候选。
        auto* layoutWords=static_cast<glm::uvec4*>(gpu.layout->GetMappedPtr());
        auto regularLayout=[&]()
        {
            std::memset(layoutWords,0,1024);
            layoutWords[0]=glm::uvec4(0,1,5,0);
            layoutWords[5]=glm::floatBitsToUint(glm::vec4(-2,-2,-2,2));
            layoutWords[6]=glm::floatBitsToUint(glm::vec4(4,4,4,0));
            layoutWords[7]=glm::uvec4(2,2,2,0);
            layoutWords[8]=glm::uvec4(0,0,0,8);
        };
        auto expectedMask=[&](bool reversed)
        {
            uint32_t keep=0;
            for(uint32_t i=0;i<8;++i)
                if(((baseline[target].probes[i/4][i%4]&1u)==0u)!=reversed)keep|=1u<<i;
            return keep;
        };
        auto maintain=[&](const VansGIReceiverInvalidation& change)
        {
            gpu.Begin();
            gpu.Barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
            gpu.Invalidate(20,true,change);
            gpu.Barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);
            gpu.End();
        };
        VansGIReceiverInvalidation local;local.regions.y=1;
        local.geometryMin=glm::vec4(.5f,-2,-2,1);local.geometryMax=glm::vec4(1.1f,2,2,0);
        seedHistory();regularLayout();
        gpu.Frame(20,true,true,false,glm::vec2(0),local);
        Check(records[target].metadata.z==expectedMask(false) && records[target].metadata.y==10,
            "local content invalidation must preserve unaltered candidate rays and real trace age through screen search");
        for(bool residency:{false,true})
        {
            seedHistory();regularLayout();
            auto change=local;
            if(residency)
            {
                change.residencyMin=change.geometryMin;change.residencyMax=change.geometryMax;
                change.geometryMin=change.geometryMax=glm::vec4(0);
            }
            maintain(change);
            Check(historyRecords[target].metadata.z==expectedMask(false) &&
                historyRecords[target].metadata.w==(baseline[target].metadata.w&expectedMask(false)) && historyRecords[target].metadata.y==10,
                "geometry and residency bounds must filter screen masks without washing trace age");
        }
        seedHistory();regularLayout();
        auto distantChange=local;distantChange.geometryMin=glm::vec4(100,100,100,1);distantChange.geometryMax=glm::vec4(101,101,101,0);
        gpu.Frame(20,true,true,false,glm::vec2(0),distantChange);
        Check(records[target].metadata.z==255 && records[target].metadata.y==10,
            "publication outside all receiver segments must retain complete history");
        seedHistory();regularLayout();
        historyRecords[target+1]=historyRecords[target];historyRecords[target+1].anchor.y=1;
        distantChange=local;distantChange.geometryMin.y=100;distantChange.geometryMax.y=101;
        maintain(distantChange);
        Check(historyRecords[target].metadata.z==255 && historyRecords[target+1].metadata.z==expectedMask(false),
            "height-corrected terrain query must use conservative vertical bounds without invalidating ordinary surfaces");
        for(bool scrolling:{false,true})
        {
            seedHistory();regularLayout();
            if(scrolling)
            {
                layoutWords[3].w=26;layoutWords[26]=glm::uvec4(1,0,0,1);
            }
            else
            {
                layoutWords[0].x=1;layoutWords[1].z=10;
                for(uint32_t p=0;p<8;++p)
                    layoutWords[10+p*2]=glm::floatBitsToUint(glm::vec4((p&1u)?-1.f:1.f,(p&2u)?1.f:-1.f,(p&4u)?1.f:-1.f,2));
            }
            maintain(local);
            Check(historyRecords[target].metadata.z==expectedMask(true),
                "spatial invalidation must use adaptive positions and scrolling physical identities");
        }
        std::memset(layoutWords,0,1024);
        std::cout << "[GIReceiverVisibilityGPU] spatial content/residency, preserved rays, terrain, adaptive and scrolling invalidation passed\n";
        seedHistory();
        for (uint32_t i = 0; i < 8; ++i)
            historyRecords[target].probes[i / 4][i % 4] = 7u - i;
        historyRecords[target].metadata.w = 0xaau;
        gpu.Frame(20, true, false, false);
        Check(records[target].metadata.z == 255u && records[target].metadata.w == 0x55u,
            "candidate reorder must remap visibility by probe identity");
        seedHistory();
        // A recycled slot can publish immediately at the same relocation offset.
        // Its cleared previous state, rather than offset equality, rejects that identity.
        static_cast<Fixture::State*>(gpu.previous->GetMappedPtr())[0] = {};
        static_cast<Fixture::State*>(gpu.previous->GetMappedPtr())[0].metadata = glm::uvec4(0);
        gpu.Frame(20, true, true, false);
        Check(records[target].metadata.z==254u,"Recycled probe discarded unaffected history or reused its old visibility");
        seedHistory();
        historyRecords[target].metadata.z &= ~128u;
        historyRecords[target].metadata.w &= ~128u;
        gpu.Frame(20, true, false, false);
        Check(records[target].metadata.z == 127u && records[target].metadata.y == 10u,
            "missing candidate must retain known intersection and real trace age");
        Check(gpu.Frame(21, true, false) == 1u && records[target].metadata.z == 255u &&
            records[target].metadata.y == 10u && records[target].surface == baseline[target].surface,
            "partial repair must trace only missing probe from the original anchor without refreshing old age");
        // Oversubscribed stable-surface misses must leave this frame's disocclusion
        // fully repaired. Unselected low-priority work must retain its measured bit.
        seedHistory();
        for(uint32_t i=0;i<Fixture::Count;++i)
        {
            historyRecords[i].metadata.z=1u;
            historyRecords[i].metadata.w&=1u;
        }
        std::vector<glm::vec4> priorSurface(Fixture::Width*Fixture::Height,glm::vec4(0));
        for(uint32_t y=0;y<Fixture::Height*3/4;++y) for(uint32_t x=0;x<Fixture::Width;++x)
            priorSurface[y*Fixture::Width+x]=Surface(glm::vec3((float(x)-float(Fixture::Width)*.5f)*.001f,.2f,(float(y)-float(Fixture::Height)*.5f)*.001f),glm::vec3(0,1,0));
        gpu.BindInput(16,priorSurface);
        gpu.surfaceHistoryValid=true;
        const uint32_t priorityRays=gpu.Frame(20,true,false);
        uint32_t measured=0,unserved=0;
        for(uint32_t i=0;i<Fixture::Count;++i)
        {
            Check((records[i].metadata.z&1u)!=0u && (records[i].metadata.w&1u)==(baseline[i].metadata.w&1u) &&
                records[i].metadata.y==10u && records[i].surface==baseline[i].surface,
                "unselected stable-surface repair discarded known visibility or changed its trace origin/age");
            if(i/Fixture::CacheWidth>=Fixture::CacheHeight*3/4)
                Check(records[i].metadata.z==255u,"stable cache misses starved true disocclusion");
            else if(records[i].metadata.z!=255u) ++unserved;
            for(uint32_t bit=1;bit<8;++bit) measured+=(records[i].metadata.z>>bit)&1u;
        }
        Check(unserved>0 && measured==priorityRays,"oversubscribed priority queues did not honor the actual ray budget");
        seedHistory();
        gpu.Frame(20,true,false,false,glm::vec2(0),thisRegion);
        const auto* priorityCounters=static_cast<const uint32_t*>(gpu.work->GetMappedPtr());
        Check(priorityCounters[2]==0u && priorityCounters[0]>VansGIReceiverVisibility::UrgentRays,
            "geometry invalidation must retain urgent scheduling even on temporally stable surfaces");
        gpu.surfaceHistoryValid=false;
        std::cout << "[GIReceiverVisibilityGPU] disocclusion priority, partial queue truncation and preserved known rays passed\n";
        seedHistory();
        gpu.probeStates[0].published.x = .25f;
        std::memcpy(gpu.states->GetMappedPtr(), gpu.probeStates.data(), sizeof(gpu.probeStates));
        gpu.Frame(20, true, false, false);
        Check(records[target].metadata.z == 254u, "one moved probe must not invalidate the other seven");
        seedHistory();
        historyRecords[target - 1] = historyRecords[target];
        historyRecords[target].metadata.z = 0u;
        historyRecords[target].metadata.w = 0u;
        gpu.Frame(20, true, false, false);
        Check(records[target].metadata.z == 255u && records[target].metadata.y == 10u,
            "3x3 fallback must recover an eligible anchor outside the basic 2x2");
        seedHistory();
        historyRecords[target - 8] = historyRecords[target];
        historyRecords[target].metadata.z = 0;
        gpu.Frame(20, true, true, false);
        Check(records[target].metadata.z == 255u && records[target].surface == baseline[target].surface,
            "forward reprojection must recover a stable world anchor outside the history search neighborhood");
        seedHistory();
        historyRecords[target].surface.y += .1f;
        gpu.Frame(20, true, true, false);
        Check(records[target].metadata.z == 0u, "different plane must reject historical occlusion");
        seedHistory();
        gpu.BindInput(0, std::vector<glm::vec4>(Fixture::Width * Fixture::Height, glm::vec4(0)));
        gpu.Frame(20);
        gpu.PlaneView(glm::vec2(0), glm::vec2(0));
        gpu.Frame(21, true, true, false);
        for (uint32_t i = 0; i < Fixture::Count; ++i)
            Check(records[i].metadata.z == 0u, "Off-screen return resurrected stale visibility without a ray");
        for (uint32_t frame = 22; frame < 25; ++frame) gpu.Frame(frame);
        for (uint32_t i = 0; i < Fixture::Count; ++i)
            Check(records[i].metadata.z == 255u, "Returned receivers did not converge within three repair frames");
        seedHistory();
        gpu.Frame(251, true, true, false);
        for (uint32_t i = 0; i < Fixture::Count; ++i)
            Check(records[i].metadata.z == 0u, "Expired screen evidence survived without actual measurement");
        seedHistory();
        uint32_t movingRays = 0, movingKnown = 0;
        double movingGpuMilliseconds = 0.0;
        glm::vec2 previousShift(0);
        glm::vec2 previousJitter(0);
        for (uint32_t step = 1; step <= 12; ++step)
        {
            glm::vec2 shift(float(step) * .65f, float(step) * -.35f);
            glm::vec2 jitter(step % 2u != 0u ? .375f : -.375f, step % 3u != 0u ? .25f : -.25f);
            gpu.PlaneView(shift - jitter, previousShift - previousJitter);
            gpu.BindInput(3, std::vector<glm::vec4>(Fixture::Width * Fixture::Height,
                glm::vec4((previousShift - shift) / glm::vec2(Fixture::Width, Fixture::Height), 0, 0)));
            movingRays += gpu.Frame(20 + step, true, true, true,
                (previousJitter - jitter) / glm::vec2(Fixture::Width, Fixture::Height));
            movingGpuMilliseconds += gpu.lastGpuMilliseconds;
            for (uint32_t i = 0; i < Fixture::Count; ++i)
            {
                movingKnown += records[i].metadata.z == 255u ? 1u : 0u;
                const auto& record = records[i];
                if (std::abs(record.surface.x) < .0002f) continue;
                for (uint32_t p = 0; p < 8u; ++p)
                {
                    if ((record.metadata.z & (1u << p)) == 0u) continue;
                    uint32_t probe = record.probes[p / 4][p % 4];
                    float probeX = (probe & 1u) != 0u ? 1.0f : -1.0f;
                    bool expectedVisible = record.surface.x * probeX > 0;
                    Check(((record.metadata.w & (1u << p)) != 0u) == expectedVisible,
                        "moving-camera cached bit must match finite-wall visibility at its actual trace origin");
                }
            }
            previousShift = shift;
            previousJitter = jitter;
        }
        Check(movingKnown > Fixture::Count * 10u, "continuous nonzero motion must retain high complete visibility coverage");
        std::cout << "[GIReceiverVisibilityGPU] identity/partial/search/stable-anchor/return/reset/age checks passed; movingRays=" << movingRays
            << ", movingComplete=" << movingKnown << "/" << Fixture::Count * 12u
            << ", movingGpuMeanMs=" << movingGpuMilliseconds / 12.0 << std::endl;
        gpu.PlaneView(glm::vec2(0), glm::vec2(0));
        seedHistory();
        for (uint32_t i = 0; i < Fixture::Count; ++i) historyRecords[i].metadata.y = 0u;
        for(auto& state:gpu.probeStates) ++state.metadata.y;
        std::memcpy(gpu.states->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        Check(gpu.Frame(5)==0u,"lighting update must not invalidate geometry history");
        gpu.probeStates[0].published.x=.25f;std::memcpy(gpu.states->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        Check(gpu.Frame(6)>0u,"published probe origin change must invalidate history");
        Check(gpu.Frame(0)>0u,"camera/geometry reset must reject old history");
        Check(gpu.Frame(1,false)==0u && static_cast<uint32_t*>(gpu.current->GetMappedPtr())[0]==0u,"disabled path must clear visibility override");
        // 当前点已移出有限墙边缘，旧同平面锚点仍全遮挡；必须在当前点重查。
        gpu.params={};gpu.params.regionInfo=glm::vec4(1,1,.75f,0);
        gpu.params.screenSize=glm::vec4(Fixture::Width,Fixture::Height,0,0);
        gpu.params.regions[0].volumeMin=glm::vec4(-1,-1,.9f,0);
        gpu.params.regions[0].volumeSizeAndBias=glm::vec4(2,2,.2f,0);
        gpu.params.regions[0].gridDimensionsAndPriority=glm::vec4(1,1,1,0);
        std::memcpy(gpu.info->GetMappedPtr(),&gpu.params,sizeof(gpu.params));
        std::memset(gpu.layout->GetMappedPtr(),0,gpu.layout->GetBufferSize());
        gpu.probeStates[0].published=glm::vec4(.1f,.4f,.002f,0);
        gpu.probeStates[0].next=glm::vec4(.1f,.4f,.002f,1);
        gpu.probeStates[0].metadata=glm::uvec4(1,0,256,0);
        std::memcpy(gpu.states->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        std::memcpy(gpu.previous->GetMappedPtr(),gpu.probeStates.data(),sizeof(gpu.probeStates));
        gpu.PlaneView(glm::vec2(-3,999.2f),glm::vec2(-3,999.2f));
        std::memset(gpu.history->GetMappedPtr(),0,Fixture::CacheBytes);
        *static_cast<glm::uvec4*>(gpu.history->GetMappedPtr())=glm::uvec4(1,Fixture::CacheWidth,Fixture::CacheHeight,0);
        constexpr uint32_t edgeIndex=(Fixture::CacheHeight/2)*Fixture::CacheWidth+Fixture::CacheWidth/2;
        auto* oldEdge=reinterpret_cast<Record*>(static_cast<char*>(gpu.history->GetMappedPtr())+16)+edgeIndex;
        oldEdge->surface=Surface(glm::vec3(-.001f,.2f,.9992f),glm::vec3(0,1,0));
        oldEdge->surface.w-=float(1u<<16u); // 当前夹具的材质类型为 0。
        oldEdge->anchor=glm::vec4(.001f,0,0,0);oldEdge->metadata=glm::uvec4(0,1,1,0);
        for(auto& ids:oldEdge->probes)ids=glm::uvec4(~0u);oldEdge->probes[0].x=0;
        gpu.Frame(2,true,false);
        auto* newEdge=reinterpret_cast<Record*>(static_cast<char*>(gpu.current->GetMappedPtr())+16)+edgeIndex;
        Check(newEdge->metadata.z==1u && newEdge->metadata.w==1u,
            "Old fully blocked receiver remained black after moving outside the wall edge");
        Check(std::abs(newEdge->surface.z-1.0012f)<1e-5f,"Blocked receiver was retraced from its stale origin");
        std::cout<<"[GIReceiverVisibilityGPU] current receiver crosses occlusion edge: PASS"<<std::endl;

        // 同一有限墙的内部区域：完整一致的邻域证据保留旧真实起点，不能
        // 因半像素移动反复重测。邻域一旦缺项，仍恢复当前点确认。
        gpu.params.regions[0].volumeMin=glm::vec4(-1,-1,-1,0);
        gpu.params.regions[0].volumeSizeAndBias=glm::vec4(2,2,2,0);
        std::memcpy(gpu.info->GetMappedPtr(),&gpu.params,sizeof(gpu.params));
        gpu.PlaneView(glm::vec2(-100,0),glm::vec2(-100,0));
        gpu.Frame(0,true,false);
        const auto blockedOrigin=records[edgeIndex].surface;
        Check(records[edgeIndex].metadata.z==1u && records[edgeIndex].metadata.w==0u,
            "Stable-blocked fixture did not measure actual wall occlusion");
        gpu.PlaneView(glm::vec2(-99.5f,.25f),glm::vec2(-100,0));
        gpu.Frame(1,true,false);
        Check(records[edgeIndex].surface==blockedOrigin && records[edgeIndex].metadata.y==0u,
            "Stable fully blocked interior was remeasured solely because the camera moved");
        historyRecords[edgeIndex+1].metadata.z=0u;
        historyRecords[edgeIndex+1].metadata.w=0u;
        gpu.PlaneView(glm::vec2(-99.5f,.25f),glm::vec2(-99.5f,.25f));
        gpu.Frame(2,true,false);
        Check(std::abs(records[edgeIndex].surface.x+.0975f)<1e-6f && records[edgeIndex].metadata.y==2u,
            "Incomplete blocked neighborhood suppressed necessary current-origin confirmation");
        std::cout<<"[GIReceiverVisibilityGPU] stable blocked interior and incomplete-neighbor confirmation: PASS"<<std::endl;

        gpu.TestScrollingReuse();
        gpu.TestBias();
        gpu.TestLightingContribution();
        Check(errors==0u,"Vulkan validation failed");
        std::cout<<"[GIReceiverVisibilityGPU] cold-start coverage="<<Fixture::Count<<", traced="<<total<<", history/light/origin/reset/budget checks passed\n";
        return true;
    }
    catch(const std::exception& error) { std::cerr<<"[GIReceiverVisibilityGPU] "<<error.what()<<std::endl;return false; }
}
