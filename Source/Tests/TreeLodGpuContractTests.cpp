#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKImage.h"
#include "../EngineCore/RenderCore/VegetationCore/VansVegetationSystem.h"
#include "../EngineCore/RenderCore/BRDFData/VansLight.h"
#include "../EngineCore/Interfaces/INativeWindowProvider.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <cstring>
#include <crtdbg.h>

namespace
{
using namespace VansGraphics;
void Require(bool value,const char* message){if(!value){std::cerr<<"[TreeLodGPU] "<<message<<'\n';throw std::runtime_error(message);}}
uint32_t validationErrors=0;
VKAPI_ATTR VkBool32 VKAPI_CALL OnValidation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* message,void*)
{
    if(severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT){++validationErrors;std::cerr<<message->pMessage<<'\n';}
    return VK_FALSE;
}
struct Window final:INativeWindowProvider
{
    GLFWwindow* handle=nullptr;
    void* GetNativeWindowHandle()const override{return handle;}
    ~Window(){if(handle)glfwDestroyWindow(handle);glfwTerminate();}
};
struct Resources
{
    VkDevice device;
	std::array<VansVKBuffer,7> buffers;
    VansVKImage image;
    VkDescriptorPool pool=VK_NULL_HANDLE;
    std::array<VkDescriptorSetLayout,2> layouts{};
    VkPipelineLayout pipelineLayout=VK_NULL_HANDLE;
    VkShaderModule shader=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkCommandPool commands=VK_NULL_HANDLE;
    ~Resources(){
        vkDeviceWaitIdle(device);
        if(commands)vkDestroyCommandPool(device,commands,nullptr);
        if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);
        if(shader)vkDestroyShaderModule(device,shader,nullptr);
        if(pipelineLayout)vkDestroyPipelineLayout(device,pipelineLayout,nullptr);
        if(pool)vkDestroyDescriptorPool(device,pool,nullptr);
        for(auto layout:layouts)if(layout)vkDestroyDescriptorSetLayout(device,layout,nullptr);
        image.DestroyVulkanImage(device);
        for(auto& buffer:buffers)buffer.DestroyVulkanBuffer(device);
    }
};
}

bool RunTreeLodGpuContractTests()
{
    try {
        _CrtSetReportMode(_CRT_ASSERT,_CRTDBG_MODE_FILE);_CrtSetReportFile(_CRT_ASSERT,_CRTDBG_FILE_STDERR);
        validationErrors=0;Window window;
        Require(glfwInit()==GLFW_TRUE,"GLFW failed");glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
        window.handle=glfwCreateWindow(64,64,"Tree LOD GPU contract",nullptr,nullptr);Require(window.handle,"Window failed");
        auto device=std::make_unique<VansVKDevice>(VkExtent2D{64,64},&window);Require(device->IsInitialized(),"Vulkan device failed");
        const auto instance=device->GetInstance();
        const auto create=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT"));
        const auto destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT"));
        struct Messenger{VkInstance instance;PFN_vkDestroyDebugUtilsMessengerEXT destroy;VkDebugUtilsMessengerEXT handle{};
            ~Messenger(){if(handle)destroy(instance,handle,nullptr);}} messenger{instance,destroy};
        VkDebugUtilsMessengerCreateInfoEXT message{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        message.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        message.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        message.pfnUserCallback=OnValidation;
        if(create && destroy)
            Require(create(instance,&message,nullptr,&messenger.handle)==VK_SUCCESS,"Validation messenger failed");
        {
            Resources r{device->GetLogicDevice()};
            constexpr uint32_t count=6,lods=3;
            constexpr uint32_t batchCapacity = 131;
            struct Camera {glm::vec4 position{},direction{};std::array<glm::mat4,13> matrices;glm::vec4 screen{},frame{},params{};} camera;
            for(auto& matrix:camera.matrices)matrix=glm::mat4(1);
            camera.matrices[1]=glm::perspectiveRH_ZO(glm::radians(60.f),1.f,.1f,2000.f);
            camera.matrices[4]=camera.matrices[1];
            camera.matrices[11]=camera.matrices[1];
            std::array<TreeInstanceGPU,batchCapacity> trees{};
            const std::array<float,count> distances{10,80,250,1000,63,500};
            for(uint32_t i=0;i<count;++i){trees[i].modelMatrix=glm::translate(glm::mat4(1),glm::vec3(i==5?10000.f:0.f,0,-distances[i]));
                trees[i].boundsSphere=glm::vec4(glm::vec3(trees[i].modelMatrix[3]),1);
                trees[i].staticBoundsSphere=trees[i].boundsSphere;}
            constexpr uint32_t firstFarList=lods*3;
            std::array<uint32_t,firstFarList+1> counts{};
            std::array<uint32_t,batchCapacity*(firstFarList+1)> indices{};
            std::array<TreeLodStateGPU,batchCapacity> lodStates{};
            std::array<TreeSpeciesCullInfo,lods> infos{};
            for(uint32_t i=0;i<lods;++i)infos[i]={i*count,count,{0,0}};
            VansRenderLightFrameData lightFrame;
            lightFrame.prepared=true;
            lightFrame.punctualShadowMapWidth=1;
            VansDirectionalLightGPU sun{};
            sun.m_Intensity=1.0f;
            lightFrame.directionalLights.push_back(sun);
            std::vector<std::uint8_t> lightPayload(VansLightManager::GetLightBufferPayloadSize(), 0xcd);
            Require(VansLightManager::BuildRenderLightBufferPayload(
                lightFrame, {}, {}, lightPayload.data(), lightPayload.size()), "Light payload failed");
			const void* data[]={&camera,trees.data(),counts.data(),indices.data(),infos.data(),lightPayload.data(),lodStates.data()};
			const size_t sizes[]={sizeof(camera),sizeof(trees),sizeof(counts),sizeof(indices),sizeof(infos),lightPayload.size(),sizeof(lodStates)};
			for(size_t i=0;i<7;++i){
                Require(r.buffers[i].CreatVulkanBuffer(r.device,sizes[i],VK_FORMAT_R32_UINT,i==0?VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT:VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),"GPU buffer allocation failed");
                Require(r.buffers[i].SetBufferData(data[i],0,sizes[i]),"GPU buffer upload failed");
            }
            constexpr uint32_t depthMips = 5;
            Require(r.image.CreateVulkanImage(r.device,{16,16,1},VK_FORMAT_R32_SFLOAT,depthMips,1,VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_SAMPLE_COUNT_1_BIT,false,false,true),"Hi-Z fixture allocation failed");
            std::array<VkDescriptorSetLayoutBinding,2> globalBindings{{
                {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}}};
			std::array<VkDescriptorSetLayoutBinding,6> bindings{};
			for(uint32_t i=0;i<6;++i)bindings[i]={i,i==4?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
            VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};layout.bindingCount=globalBindings.size();layout.pBindings=globalBindings.data();
            Require(vkCreateDescriptorSetLayout(r.device,&layout,nullptr,&r.layouts[0])==VK_SUCCESS,"Camera layout failed");
			layout.bindingCount=6;layout.pBindings=bindings.data();Require(vkCreateDescriptorSetLayout(r.device,&layout,nullptr,&r.layouts[1])==VK_SUCCESS,"Tree layout failed");
			const VkDescriptorPoolSize poolSizes[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,6},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1}};
            VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=2;pool.poolSizeCount=3;pool.pPoolSizes=poolSizes;
            Require(vkCreateDescriptorPool(r.device,&pool,nullptr,&r.pool)==VK_SUCCESS,"Descriptor pool failed");
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=r.pool;allocate.descriptorSetCount=2;allocate.pSetLayouts=r.layouts.data();
            std::array<VkDescriptorSet,2> sets{};Require(vkAllocateDescriptorSets(r.device,&allocate,sets.data())==VK_SUCCESS,"Descriptor sets failed");
			for(size_t i=0;i<7;++i){VkDescriptorBufferInfo buffer{r.buffers[i].GetNativeBuffer(),0,sizes[i]};
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=sets[i==0||i==5?0:1];write.dstBinding=i==5?1:uint32_t(i==0?0:i-1);write.descriptorCount=1;
                write.descriptorType=i==0?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;write.pBufferInfo=&buffer;vkUpdateDescriptorSets(r.device,1,&write,0,nullptr);}
            VkDescriptorImageInfo image{r.image.GetSampler(),r.image.GetImageView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet imageWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};imageWrite.dstSet=sets[1];imageWrite.dstBinding=4;imageWrite.descriptorCount=1;
            imageWrite.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;imageWrite.pImageInfo=&image;vkUpdateDescriptorSets(r.device,1,&imageWrite,0,nullptr);
            VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(TreeCullPushConstants)};
            VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pl.setLayoutCount=2;pl.pSetLayouts=r.layouts.data();pl.pushConstantRangeCount=1;pl.pPushConstantRanges=&push;
            Require(vkCreatePipelineLayout(r.device,&pl,nullptr,&r.pipelineLayout)==VK_SUCCESS,"Pipeline layout failed");
            std::ifstream input("EngineAssets/Shaders/TreeCull/TreeCullcomp.spv",std::ios::binary|std::ios::ate);Require(bool(input),"Run from the engine source root");
            std::vector<uint32_t> code(size_t(input.tellg())/4);input.seekg(0);input.read(reinterpret_cast<char*>(code.data()),code.size()*4);
            VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=code.size()*4;module.pCode=code.data();
            Require(vkCreateShaderModule(r.device,&module,nullptr,&r.shader)==VK_SUCCESS,"Tree shader failed");
            VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};pipeline.layout=r.pipelineLayout;
            pipeline.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,r.shader,"main",nullptr};
            Require(vkCreateComputePipelines(r.device,VK_NULL_HANDLE,1,&pipeline,nullptr,&r.pipeline)==VK_SUCCESS,"Tree compute pipeline failed");
            VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};cp.queueFamilyIndex=device->GetGraphicsQueueFamilyIndex();cp.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            Require(vkCreateCommandPool(r.device,&cp,nullptr,&r.commands)==VK_SUCCESS,"Command pool failed");
            VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=r.commands;ca.commandBufferCount=1;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            VkCommandBuffer command{};Require(vkAllocateCommandBuffers(r.device,&ca,&command)==VK_SUCCESS,"Command buffer failed");
            TreeCullPushConstants pc{};pc.billboardMaximumScreenHeight=240;pc.billboardRadiusRatio=1;pc.shadowDistance=120;pc.instanceCount=count;pc.lodCount=lods;pc.lodMidDistance=60;pc.lodFarDistance=180;pc.hysteresis=.1f;pc.cullingEnabled=1;pc.shadowCascadeCount=2;
            bool first=true;
            const auto dispatch=[&](){
                counts.fill(0);Require(r.buffers[2].SetBufferData(counts.data(),0,sizeof(counts)),"Count reset failed");
                vkResetCommandBuffer(command,0);VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};Require(vkBeginCommandBuffer(command,&begin)==VK_SUCCESS,"Begin failed");
                if (first)
                {
                    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.image = r.image.GetImage();
                    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,depthMips,0,1};
                    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,0,nullptr,0,nullptr,1,&barrier);
                    const VkClearColorValue occluder{{1.0f,0.0f,0.0f,0.0f}};
                    vkCmdClearColorImage(command,barrier.image,barrier.newLayout,&occluder,1,&barrier.subresourceRange);
                    barrier.oldLayout = barrier.newLayout;
                    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,0,nullptr,0,nullptr,1,&barrier);
                    first = false;
                }
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
                vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,r.pipeline);vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,r.pipelineLayout,0,2,sets.data(),0,nullptr);
                vkCmdPushConstants(command,r.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(pc),&pc);
                vkCmdDispatch(command,(pc.instanceCount + 63u) / 64u,1,1);
                ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&ready,0,nullptr,0,nullptr);
                Require(vkEndCommandBuffer(command)==VK_SUCCESS,"End failed");VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
                Require(vkQueueSubmit(device->GetGraphicsQueue(),1,&submit,VK_NULL_HANDLE)==VK_SUCCESS && vkQueueWaitIdle(device->GetGraphicsQueue())==VK_SUCCESS,"Dispatch failed");
                for(auto& buffer:r.buffers)buffer.InvalidateMappedRange(0,buffer.GetBufferSize());
                std::memcpy(counts.data(),r.buffers[2].GetMappedPtr(),sizeof(counts));
            };
            dispatch();
            Require(counts==decltype(counts){2,1,2,2,1,0,2,1,0},"Near/mid/far bins, frustum or shadow grouping mismatch");
            const auto withoutHistory = counts;
            pc.hizEnabled = 1;
            pc.hizMipCount = depthMips;
            camera.frame.x = 1.0f;
            Require(r.buffers[0].SetBufferData(&camera,0,sizeof(camera)),"Hi-Z camera upload failed");
            dispatch();
            Require(counts[0] < withoutHistory[0],"Stable Hi-Z did not reject an occluded tree");
            camera.frame.w = 1.0f;
            Require(r.buffers[0].SetBufferData(&camera,0,sizeof(camera)),"Camera cut upload failed");
            dispatch();
            Require(counts == withoutHistory,"A discarded camera history changed main or shadow admission");
            pc.hizEnabled = 0;
			const auto* gpuLods=static_cast<const TreeLodStateGPU*>(r.buffers[6].GetMappedPtr());
			Require(gpuLods[3].quality.x==2,"1000m tree disappeared instead of using LOD2");
			lodStates[4].quality.x=1;Require(r.buffers[6].SetBufferData(lodStates.data(),0,sizeof(lodStates)),"LOD state upload failed");dispatch();
			Require(counts[0]==1 && counts[1]==2 && gpuLods[4].quality.x==1,"Distance boundary hysteresis failed");
            pc.cullingEnabled=0;dispatch();Require(counts[0]+counts[1]+counts[2]==count,"Disabled frustum culling dropped trees");
            sun.m_ShadowMatrix[0]=glm::orthoRH_NO(-10.f,10.f,-10.f,10.f,.1f,100.f);
            sun.m_ShadowMatrix[1]=glm::orthoRH_NO(-10.f,10.f,-10.f,10.f,100.f,1200.f);
            lightFrame.directionalLights[0]=sun;
            Require(VansLightManager::BuildRenderLightBufferPayload(
                lightFrame, {}, {}, lightPayload.data(), lightPayload.size()) &&
                r.buffers[5].SetBufferData(lightPayload.data(),0,lightPayload.size()),
                "Cascade light upload failed");
			lodStates.fill(TreeLodStateGPU{});
			Require(r.buffers[6].SetBufferData(lodStates.data(),0,sizeof(lodStates)),"Tree LOD reset failed");
            pc.shadowDistance=1200;pc.shadowViewValid=1;pc.cullingEnabled=1;dispatch();
            // Billboard LOD2 contributes static LOD1 geometry to the shadow lists.
            Require(counts==decltype(counts){2,1,2,2,1,0,0,2,0},
                "Per-cascade shadow candidate counts mismatch");
            auto* gpuIndices=static_cast<const uint32_t*>(r.buffers[3].GetMappedPtr());
            const auto cascadeIds=[&](uint32_t cascade){
                std::vector<uint32_t> ids;
                for(uint32_t lod=0;lod<lods;++lod)
                    for(uint32_t slot=0;slot<counts[(cascade+1u)*lods+lod];++slot)
                        ids.push_back(gpuIndices[(cascade+1u)*count*lods+lod*count+slot]);
                std::sort(ids.begin(),ids.end());
                return ids;
            };
            Require(cascadeIds(0)==std::vector<uint32_t>({0,1,4}) &&
                cascadeIds(1)==std::vector<uint32_t>({2,3}),
                "Per-cascade shadow lists selected incorrect trees");
            sun.m_ShadowMatrix[2]=glm::orthoRH_NO(-60.f,60.f,-10.f,10.f,.1f,600.f);
            sun.m_CascadeTexelSize=glm::vec4(1.f);
            lightFrame.directionalLights[0]=sun;
            Require(VansLightManager::BuildRenderLightBufferPayload(lightFrame, {}, {}, lightPayload.data(), lightPayload.size()) &&
                r.buffers[5].SetBufferData(lightPayload.data(),0,lightPayload.size()),
                "Far cascade light upload failed");
            trees[4].staticBoundsSphere.w=.25f;
            trees[5].modelMatrix[3]=glm::vec4(40,0,-50,1);
            trees[5].boundsSphere=trees[5].staticBoundsSphere=glm::vec4(40,0,-50,1);
            Require(r.buffers[1].SetBufferData(trees.data(),0,sizeof(trees)), "Far tree upload failed");
            pc.maximumRenderDistance=100.f;
            pc.shadowDistance=249.5f;
            pc.farShadowCascadeMask=1u<<2u;
            dispatch();
            const auto farIds=[&](uint32_t list){
                const auto* start=gpuIndices+list*count;
                std::vector<uint32_t> ids(start,start+counts[list]);
                std::sort(ids.begin(),ids.end());
                return ids;
            };
            Require(counts[0]+counts[1]+counts[2]==3, "Far casters entered the main draw list");
            Require(farIds(firstFarList)==std::vector<uint32_t>({0,1,2,5}),
                "Far lists lost an off-screen or beyond-main-range caster, or retained a sub-texel caster");
            Require(gpuLods[2].quality.x == 2 && gpuLods[2].quality.z >= 42u,
                "A shadow-only tree selected a main-view billboard atlas tile");
            pc.maximumRenderDistance=300.f;
            pc.shadowDistance=251.f;
            dispatch();
            Require(cascadeIds(1)==std::vector<uint32_t>({2}) &&
                farIds(firstFarList)==std::vector<uint32_t>({0,1,5}),
                "The far billboard list must exclude the tree reused from the last mesh cascade");
            Require(gpuLods[2].quality.z < 42u && gpuLods[2].quality.w >= 42u,
                "Re-admitted billboard retained an atlas tile from before it was culled");
            pc.farShadowCascadeMask=0;
            dispatch();
            Require(counts[firstFarList]==0, "Disabled far cascade retained a tree draw list");
            pc.shadowCascadeCount=0;dispatch();
            Require(counts[3]==0 && counts[4]==0 && counts[5]==0 &&
                counts[6]==0 && counts[7]==0 && counts[8]==0 &&
                counts[firstFarList]==0,
                "Disabled tree shadows generated cascade lists");

            const auto setView = [&](uint32_t index, float elevation, float azimuth, const glm::mat4& model)
            {
                const float e = glm::radians(elevation);
                const float a = glm::radians(azimuth);
                const glm::vec3 local(glm::sin(a) * glm::cos(e), glm::sin(e), glm::cos(a) * glm::cos(e));
                const glm::vec3 position = -400.f * glm::normalize(glm::mat3(model) * local);
                trees[index].modelMatrix = model;
                trees[index].modelMatrix[3] = glm::vec4(position, 1.f);
                trees[index].boundsSphere = trees[index].staticBoundsSphere = glm::vec4(position, 1.f);
            };
            const glm::mat4 identity(1.f);
            glm::mat4 mirroredAndSheared(1.f);
            mirroredAndSheared[0] = glm::vec4(-1.5f, 0.f, .2f, 0.f);
            mirroredAndSheared[1] = glm::vec4(.4f, .8f, 0.f, 0.f);
            setView(0, -46.f, -137.f, identity);
            setView(1, -16.f, 68.f, mirroredAndSheared);
            setView(2, 14.f, 338.f, identity);
            setView(3, 16.f, -67.f, identity);
            setView(4, 76.f, 0.f, identity);
            setView(5, -76.f, 0.f, identity);
            pc.cullingEnabled = 0;
            pc.billboardMaximumScreenHeight = 1.e6f;
            lodStates.fill(TreeLodStateGPU{});
            Require(r.buffers[1].SetBufferData(trees.data(), 0, sizeof(trees)) &&
                r.buffers[6].SetBufferData(lodStates.data(), 0, sizeof(lodStates)), "Billboard atlas setup failed");
            dispatch();
            const std::array<uint32_t, count> expectedTiles{5, 10, 16, 31, 40, 41};
            for (uint32_t i = 0; i < count; ++i)
                Require(gpuLods[i].quality.z == expectedTiles[i], "Billboard atlas tile selection changed");

            setView(0, 0.f, 24.f, identity);
            setView(1, 0.f, 28.f, identity);
            lodStates[0].quality = lodStates[1].quality = glm::uvec4(2, 2, 16, 16);
            Require(r.buffers[1].SetBufferData(trees.data(), 0, sizeof(trees)) &&
                r.buffers[6].SetBufferData(lodStates.data(), 0, sizeof(lodStates)), "Billboard hysteresis setup failed");
            dispatch();
            Require(gpuLods[0].quality.z == 16 && gpuLods[1].quality.z == 17,
                "Billboard hysteresis changed near an azimuth boundary");

            // Two complete workgroups and a partial one share the same lists.
            const std::array<glm::vec3, 5> positions{{
                {0,0,-10}, {0,0,-80}, {0,0,-250}, {40,0,-50}, {400,0,-50}}};
            std::array<std::vector<uint32_t>, firstFarList+1> expected;
            for (uint32_t i = 0; i < batchCapacity; ++i)
            {
                const uint32_t kind = i % positions.size();
                trees[i].modelMatrix = glm::translate(identity, positions[kind]);
                trees[i].boundsSphere = trees[i].staticBoundsSphere = glm::vec4(positions[kind], 1.0f);
                if (kind < lods)
                    expected[kind].push_back(i);
                if (kind == 0u)
                    expected[3].push_back(i);
                if (kind == 1u || kind == 2u)
                    expected[7].push_back(i);
                if (kind == 0u || kind == 3u)
                    expected[firstFarList].push_back(i);
            }
            sun.m_ShadowMatrix[0] = glm::orthoRH_NO(-10.f,10.f,-10.f,10.f,.1f,30.f);
            sun.m_ShadowMatrix[1] = glm::orthoRH_NO(-10.f,10.f,-10.f,10.f,30.f,300.f);
            sun.m_ShadowMatrix[2] = glm::orthoRH_NO(-300.f,300.f,-10.f,10.f,.1f,300.f);
            lightFrame.directionalLights[0] = sun;
            pc.instanceCount = batchCapacity;
            pc.cullingEnabled = 1;
            pc.shadowCascadeCount = 2;
            pc.farShadowCascadeMask = 1u << 2u;
            pc.shadowDistance = pc.maximumRenderDistance = 300.0f;
            pc.billboardMaximumScreenHeight = 240.0f;
            for (uint32_t lod = 0; lod < lods; ++lod)
                infos[lod] = {lod * batchCapacity, batchCapacity, {0,0}};
            lodStates.fill(TreeLodStateGPU{});
            Require(VansLightManager::BuildRenderLightBufferPayload(lightFrame, {}, {}, lightPayload.data(), lightPayload.size()) &&
                r.buffers[5].SetBufferData(lightPayload.data(),0,lightPayload.size()) &&
                r.buffers[1].SetBufferData(trees.data(),0,sizeof(trees)) &&
                r.buffers[4].SetBufferData(infos.data(),0,sizeof(infos)) &&
                r.buffers[6].SetBufferData(lodStates.data(),0,sizeof(lodStates)), "Multi-workgroup setup failed");
            dispatch();
            for (uint32_t list = 0; list < counts.size(); ++list)
            {
                if (counts[list] != expected[list].size())
                    throw std::runtime_error("Multi-workgroup list count differs in bin " +
                        std::to_string(list) + " (actual " + std::to_string(counts[list]) +
                        ", expected " + std::to_string(expected[list].size()) + ")");
                const auto* firstIndex = gpuIndices + list * batchCapacity;
                std::vector<uint32_t> actual(firstIndex, firstIndex + counts[list]);
                std::sort(actual.begin(), actual.end());
                Require(actual == expected[list], "Multi-workgroup list membership differs");
            }
            std::cout<<"[TreeLodGPU] PASS: distance bins, atlas views, hysteresis, Hi-Z cut, independent cascade shadow lists, multi-workgroup membership\n";
        }
        Require(validationErrors==0,"Vulkan validation reported errors");return true;
    }catch(const std::exception& exception){std::cerr<<"[TreeLodGPU] "<<exception.what()<<'\n';return false;}
}
