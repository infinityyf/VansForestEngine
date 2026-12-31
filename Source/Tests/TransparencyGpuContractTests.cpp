#include "TransparencyContractTests.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/TransparencyCore/VansTransparencyCaptureLayout.h"
#include "../EngineCore/RenderCore/TransparencyCore/VansTransparencyMath.h"

#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>
#include <string>

namespace
{
using namespace VansGraphics;
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void Require(VkResult value, const char* message) { Check(value == VK_SUCCESS, message); }
std::vector<std::uint32_t> ReadTestShader(const std::filesystem::path& path)
{
    std::ifstream file(path,std::ios::binary|std::ios::ate);Check(file.good(),"Transparency test SPIR-V missing");
    const auto bytes=file.tellg();Check(bytes>0 && static_cast<std::uint64_t>(bytes)%4u==0u,"Transparency test SPIR-V malformed");
    std::vector<std::uint32_t> words(static_cast<std::size_t>(bytes)/4u);
    file.seekg(0);file.read(reinterpret_cast<char*>(words.data()),bytes);Check(file.good(),"Transparency test SPIR-V read failed");
    return words;
}
struct alignas(16) CaseInput
{
    glm::vec4 surfaceC, surfaceT, nearS, nearTau, farS, farTau, background;
    glm::uvec4 keyArgs;
};
struct alignas(16) CaseOutput
{
    glm::vec4 applied, cameraFactored, segmentS, segmentT;
    glm::uvec4 statusAndKey;
    VansTransparencySurfaceRecordGPU record;
    glm::vec4 hairApplied, rainFactored, hairLocalApplied;
};
static_assert(sizeof(CaseInput) == 128 && sizeof(CaseOutput) == 176);
static_assert(offsetof(CaseOutput, record) == 80);

struct Buffer { VkBuffer handle{}; VkDeviceMemory memory{}; void* mapped{}; VkDeviceSize size{}; };
struct Fixture
{
    VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
    VkDebugUtilsMessengerEXT messenger{}; PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    VkDescriptorSetLayout setLayout{}; VkPipelineLayout pipelineLayout{};
    VkShaderModule shader{}; VkPipeline pipeline{}; VkDescriptorPool descriptorPool{};
    VkDescriptorSet set{}; VkCommandPool commandPool{}; VkCommandBuffer command{}; VkFence fence{};
    Buffer input, output;
    std::atomic<unsigned> validationErrors{0};
    std::uint32_t family = 0;

    ~Fixture()
    {
        if (device) vkDeviceWaitIdle(device);
        for (Buffer* buffer : {&input, &output})
        {
            if (buffer->mapped) vkUnmapMemory(device, buffer->memory);
            if (buffer->handle) vkDestroyBuffer(device, buffer->handle, nullptr);
            if (buffer->memory) vkFreeMemory(device, buffer->memory, nullptr);
        }

        if (fence) vkDestroyFence(device, fence, nullptr);
        if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
        if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (shader) vkDestroyShaderModule(device, shader, nullptr);
        if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (messenger) destroyMessenger(instance, messenger, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    static VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void* user)
    {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        {
            ++static_cast<Fixture*>(user)->validationErrors;
            std::cerr << "[Transparency Vulkan] " << data->pMessage << '\n';
        }
        return VK_FALSE;
    }
    void Initialize()
    {
        if (!vulkan_library) vulkan_library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        Check(vulkan_library && LoadVulkanExportedFunction() && LoadVulkanGlobalLevelFunctions(), "Vulkan loader unavailable");
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extension = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = Validation; debug.pUserData = this;
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_2;
        const VkValidationFeatureEnableEXT synchronization=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
        validation.pNext=&debug;validation.enabledValidationFeatureCount=1;validation.pEnabledValidationFeatures=&synchronization;
        const char* extensions[]{extension,VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; create.pNext = &validation;
        create.pApplicationInfo = &app; create.enabledLayerCount = 1; create.ppEnabledLayerNames = &layer;
        create.enabledExtensionCount = 2u; create.ppEnabledExtensionNames = extensions;
        Require(vkCreateInstance(&create, nullptr, &instance), "Vulkan instance failed");
        Check(LoadVulkanInstanceLevelFunctions(instance), "Vulkan instance functions unavailable");
        auto makeMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        Check(makeMessenger && destroyMessenger, "Validation functions unavailable");
        Require(makeMessenger(instance, &debug, nullptr, &messenger), "Validation messenger failed");
        std::uint32_t count = 0;
        Require(vkEnumeratePhysicalDevices(instance, &count, nullptr), "GPU enumeration failed");
        Check(count != 0, "No Vulkan GPU");
        std::vector<VkPhysicalDevice> devices(count);
        Require(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "GPU enumeration failed");
        physical = devices.front();
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        VkPhysicalDeviceShaderAtomicInt64Features atomic64{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES};
        VkPhysicalDeviceFeatures2 capabilities{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        capabilities.pNext = &atomic64;
        const auto queryFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
        Check(queryFeatures != nullptr, "Vulkan capabilities query unavailable");
        queryFeatures(physical, &capabilities);
        std::cout << "TRANSPARENCY_GPU_CAPABILITY device=" << properties.deviceName
            << " maxStorageBufferRange=" << properties.limits.maxStorageBufferRange
            << " maxBoundDescriptorSets=" << properties.limits.maxBoundDescriptorSets
            << " fragmentStoresAndAtomics=" << capabilities.features.fragmentStoresAndAtomics
            << " geometryShader=" << capabilities.features.geometryShader
            << " bufferInt64AtomicsSupported=" << atomic64.shaderBufferInt64Atomics << '\n';
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        const VkQueueFlags required=VK_QUEUE_COMPUTE_BIT;
        while (family < count && (families[family].queueFlags & required)!=required) ++family;
        Check(family < count, "Compute queue unavailable");
        float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family; queueInfo.queueCount = 1; queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1; deviceInfo.pQueueCreateInfos = &queueInfo;
        Require(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "Vulkan device failed");
        Check(LoadVulkanDeviceLevelFunctions(device), "Vulkan device functions unavailable");
        vkGetDeviceQueue(device, family, 0, &queue);
    }
    void Allocate(Buffer& buffer, VkDeviceSize bytes)
    {
        buffer.size = bytes;
        VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        create.size = bytes; create.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        Require(vkCreateBuffer(device, &create, nullptr, &buffer.handle), "Storage buffer failed");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, buffer.handle, &requirements);
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        std::uint32_t type = 0;
        constexpr VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        while (type < memory.memoryTypeCount && (!(requirements.memoryTypeBits & (1u << type)) ||
            (memory.memoryTypes[type].propertyFlags & flags) != flags)) ++type;
        Check(type < memory.memoryTypeCount, "Coherent host storage unavailable");
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = type;
        Require(vkAllocateMemory(device, &allocation, nullptr, &buffer.memory), "Storage memory allocation failed");
        Require(vkBindBufferMemory(device, buffer.handle, buffer.memory, 0), "Storage memory binding failed");
        Require(vkMapMemory(device, buffer.memory, 0, bytes, 0, &buffer.mapped), "Storage mapping failed");
    }


    void Dispatch(std::uint32_t count, const std::filesystem::path& shaderPath,
        std::uint32_t outputBinding = 1u, std::uint32_t selectionPixelCount = 0u,
        const VkDescriptorImageInfo* sampledBackground=nullptr,VkImage sampledImage=VK_NULL_HANDLE,
        std::uint32_t inputBinding=0)
    {
        const auto words=ReadTestShader(shaderPath);
        VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shaderInfo.codeSize = words.size() * 4; shaderInfo.pCode = words.data();
        Require(vkCreateShaderModule(device, &shaderInfo, nullptr, &shader), "Shader module failed");
        std::vector<VkDescriptorSetLayoutBinding> bindings(2);
        for (std::uint32_t i = 0; i < 2; ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        bindings[0].binding = inputBinding;
        bindings[1].binding = outputBinding;
        if(sampledBackground) bindings.push_back({2u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = static_cast<unsigned>(bindings.size()); setInfo.pBindings = bindings.data();
        Require(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "Descriptor layout failed");
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1; layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = 1; layoutInfo.pPushConstantRanges = &push;
        Require(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout), "Pipeline layout failed");
        VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        compute.layout = pipelineLayout;
        compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; compute.stage.module = shader; compute.stage.pName = "main";
        Require(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &pipeline), "Compute pipeline failed");
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2u},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1u}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 1; pool.poolSizeCount = sampledBackground ? 2u : 1u; pool.pPoolSizes = sizes;
        Require(vkCreateDescriptorPool(device, &pool, nullptr, &descriptorPool), "Descriptor pool failed");
        VkDescriptorSetAllocateInfo setAllocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        setAllocation.descriptorPool = descriptorPool; setAllocation.descriptorSetCount = 1; setAllocation.pSetLayouts = &setLayout;
        Require(vkAllocateDescriptorSets(device, &setAllocation, &set), "Descriptor set failed");
        std::array<VkDescriptorBufferInfo, 2> buffers{{{input.handle, 0, input.size}, {output.handle, 0, output.size}}};
        std::vector<VkWriteDescriptorSet> writes(bindings.size());
        for (std::uint32_t i = 0; i < 2; ++i)
        {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = set; writes[i].dstBinding = i;
            writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &buffers[i];
        }
        writes[0].dstBinding = inputBinding;
        writes[1].dstBinding = outputBinding;
        if(sampledBackground)
        {
            writes[2]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[2].dstSet=set;writes[2].dstBinding=2u;
            writes[2].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[2].descriptorCount=1u;
            writes[2].pImageInfo=sampledBackground;
        }

        vkUpdateDescriptorSets(device, static_cast<unsigned>(writes.size()), writes.data(), 0, nullptr);
        VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; commands.queueFamilyIndex = family;
        Require(vkCreateCommandPool(device, &commands, nullptr, &commandPool), "Command pool failed");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = commandPool; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
        Require(vkAllocateCommandBuffers(device, &allocate, &command), "Command buffer failed");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        Require(vkBeginCommandBuffer(command, &begin), "Command begin failed");
        VkMemoryBarrier hostReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        hostReady.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        hostReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 1, &hostReady, 0, nullptr, 0, nullptr);
        if(sampledBackground)
        {
            VkImageMemoryBarrier ready{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            ready.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
            ready.oldLayout=VK_IMAGE_LAYOUT_PREINITIALIZED;ready.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            ready.image=sampledImage;ready.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0u,1u,0u,1u};
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0u,0u,nullptr,0u,nullptr,1u,&ready);
        }
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &set, 0, nullptr);
        const std::uint32_t ranks = selectionPixelCount ? VANS_TRANSPARENCY_FRONT_LAYER_COUNT : 1u;
        const std::uint32_t phases = selectionPixelCount ? 2u : 1u;
        for (std::uint32_t rank = 0; rank < ranks; ++rank)
            for (std::uint32_t phase = 0; phase < phases; ++phase)
            {
                const std::uint32_t params[]{count, rank, phase, selectionPixelCount};
                vkCmdPushConstants(command, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
                vkCmdDispatch(command, (count + 63u) / 64u, 1, 1);
                VkMemoryBarrier selected{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                selected.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                selected.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 1, &selected, 0, nullptr, 0, nullptr);
            }
        VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        readable.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; readable.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            0, 1, &readable, 0, nullptr, 0, nullptr);
        Require(vkEndCommandBuffer(command), "Command end failed");
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Require(vkCreateFence(device, &fenceInfo, nullptr, &fence), "Fence failed");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        Require(vkQueueSubmit(queue, 1, &submit, fence), "Compute submit failed");
        Require(vkWaitForFences(device, 1, &fence, VK_TRUE, 30'000'000'000ull), "Compute wait failed");
    }
};
void Close(glm::vec3 actual, glm::dvec3 expected, const char* message)
{
    for (int c = 0; c < 3; ++c)
        Check(std::isfinite(actual[c]) && std::abs(double(actual[c]) - expected[c]) <=
            3e-5 * std::max({1.0, std::abs(double(actual[c])), std::abs(expected[c])}), message);
}

void TestSceneBackgroundQuery()
{
    struct Input {glm::vec4 source,queryT,prefixS,prefixT,uv,environment;};
    struct Output {glm::vec4 background,composed;};
    static_assert(sizeof(Input)==96 && sizeof(Output)==32);
    Fixture fixture;fixture.Initialize();
    struct Image
    {
        VkDevice device;VkImage image{};VkDeviceMemory memory{};VkImageView view{};VkSampler sampler{};
        ~Image(){if(sampler)vkDestroySampler(device,sampler,nullptr);if(view)vkDestroyImageView(device,view,nullptr);
            if(image)vkDestroyImage(device,image,nullptr);if(memory)vkFreeMemory(device,memory,nullptr);}
    } image{fixture.device};
    VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    create.imageType=VK_IMAGE_TYPE_2D;create.extent={2u,2u,1u};create.format=VK_FORMAT_R32G32B32A32_SFLOAT;
    create.mipLevels=create.arrayLayers=1u;create.samples=VK_SAMPLE_COUNT_1_BIT;
    create.tiling=VK_IMAGE_TILING_LINEAR;create.usage=VK_IMAGE_USAGE_SAMPLED_BIT;create.initialLayout=VK_IMAGE_LAYOUT_PREINITIALIZED;
    Require(vkCreateImage(fixture.device,&create,nullptr,&image.image),"Background image creation failed");
    VkMemoryRequirements requirements;vkGetImageMemoryRequirements(fixture.device,image.image,&requirements);
    VkPhysicalDeviceMemoryProperties memory;vkGetPhysicalDeviceMemoryProperties(fixture.physical,&memory);
    uint32_t type=0u;const auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while(type<memory.memoryTypeCount && (!(requirements.memoryTypeBits&(1u<<type)) || (memory.memoryTypes[type].propertyFlags&flags)!=flags))++type;
    Check(type<memory.memoryTypeCount,"Background host-visible image memory unavailable");
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};allocation.allocationSize=requirements.size;allocation.memoryTypeIndex=type;
    Require(vkAllocateMemory(fixture.device,&allocation,nullptr,&image.memory),"Background image allocation failed");
    Require(vkBindImageMemory(fixture.device,image.image,image.memory,0u),"Background image binding failed");
    const std::array<glm::vec4,4> sky{glm::vec4(.15f,.4f,.8f,1),glm::vec4(100,2,.01f,1),glm::vec4(2,.9f,.1f,1),glm::vec4(.03f,.06f,.3f,1)};
    VkImageSubresource subresource{VK_IMAGE_ASPECT_COLOR_BIT,0u,0u};VkSubresourceLayout mappedLayout;
    const auto getImageLayout=reinterpret_cast<PFN_vkGetImageSubresourceLayout>(vkGetDeviceProcAddr(fixture.device,"vkGetImageSubresourceLayout"));
    Check(getImageLayout!=nullptr,"Image layout query unavailable");getImageLayout(fixture.device,image.image,&subresource,&mappedLayout);
    void* mapped=nullptr;Require(vkMapMemory(fixture.device,image.memory,0u,VK_WHOLE_SIZE,0u,&mapped),"Background image mapping failed");
    for(unsigned y=0;y<2;++y)std::memcpy(static_cast<char*>(mapped)+mappedLayout.offset+y*mappedLayout.rowPitch,sky.data()+y*2u,2u*sizeof(glm::vec4));
    vkUnmapMemory(fixture.device,image.memory);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};view.image=image.image;view.viewType=VK_IMAGE_VIEW_TYPE_2D;
    view.format=create.format;view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0u,1u,0u,1u};
    Require(vkCreateImageView(fixture.device,&view,nullptr,&image.view),"Background view creation failed");
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Require(vkCreateSampler(fixture.device,&sampler,nullptr,&image.sampler),"Background sampler creation failed");
    constexpr unsigned count=257u;std::array<Input,count> cases;
    for(unsigned i=0;i<count;++i)
    {
        auto& q=cases[i];float coverage=i<16u?1.0f:float(i%11u)/10.0f;
        q.source=glm::vec4(coverage*glm::vec3(.01f,.03f,.02f),coverage);
        q.queryT=glm::vec4(coverage*glm::vec3(.9f,.7f,.4f),0.0f);
        q.prefixS=glm::vec4(.02f,.01f,.03f,0.0f);q.prefixT=glm::vec4(.3f,.7f,.1f,0.0f);
        q.uv=glm::vec4((i&1u)?.75f:.25f,(i&2u)?.75f:.25f,0.0f,1.0f);
        q.environment=glm::vec4(.4f,.3f,.2f,0.0f);
        if(i<32u){q.source=glm::vec4(0,0,0,1);q.queryT=glm::vec4(1,1,1,0);if(i<8u){q.prefixT=glm::vec4(i<4u?0.0f:1e-30f);q.prefixS=sky[i%4u];}}
        if(i%7u==6u)q.uv.w=0.0f;
    }
    fixture.Allocate(fixture.input,sizeof(cases));fixture.Allocate(fixture.output,sizeof(Output)*count+64u);
    std::memcpy(fixture.input.mapped,cases.data(),sizeof(cases));std::memset(fixture.output.mapped,0xa5,static_cast<size_t>(fixture.output.size));
    VkDescriptorImageInfo info{image.sampler,image.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    fixture.Dispatch(count,"Source/Tests/Shaders/SceneBackgroundQueryContractcomp.spv",1u,0u,&info,image.image);
    const auto* output=static_cast<const Output*>(fixture.output.mapped);
    unsigned oldRawRejected=0u;
    for(unsigned i=0;i<count;++i)
    {
        const auto& q=cases[i];glm::dvec3 S(q.prefixS),T(q.prefixT),B=glm::dvec3(sky[i%4u]);
        if(q.uv.w<=0.0f)B=S+T*glm::dvec3(q.environment);
        glm::dvec3 local(0.0);for(unsigned c=0;c<3;++c)if(T[c]!=0.0)local[c]=(B[c]-S[c])/T[c];
        const auto expected=S*double(q.source.w)+T*(glm::dvec3(q.source)+glm::dvec3(q.queryT)*local)+(1.0-double(q.source.w))*B;
        Close(glm::vec3(output[i].background),B,"Generic query did not sample actual complete background");
        Close(glm::vec3(output[i].composed),expected,"Background query repeated media or failed at an opaque prefix");
        if(i<32u && q.uv.w>0.0f && glm::length(B-(S+T*glm::dvec3(q.environment)))>.01)++oldRawRejected;
    }
    Check(oldRawRejected>=16u,"Old constant-background negative control was not observable");
    Check(fixture.validationErrors==0u,"Background query Vulkan validation errors");
    std::cout<<"SCENE_BACKGROUND_QUERY_GPU_PASS cases="<<count<<" skyTexels=4 HDR=100 prefixT=0,1e-30,finite oldRawRejected="<<oldRawRejected<<" validationErrors=0\n";
}

void TestScreenRayGeometry()
{
    struct Input {glm::vec4 uv,origin,direction;};
    struct Output {glm::uvec4 visits;glm::vec4 clipping;};
    static_assert(sizeof(Input)==48 && sizeof(Output)==32);
    std::mt19937 generator(0x7312026u);std::uniform_real_distribution<float> value(-1.0f,1.0f),uv(-0.25f,1.25f);
    constexpr unsigned count=1025u;std::vector<Input> cases(count);
    for(unsigned i=0u;i<count;++i)
    {
        auto& q=cases[i];q.uv=glm::vec4(uv(generator),uv(generator),uv(generator),uv(generator));
        q.origin=glm::vec4(value(generator),value(generator),value(generator),0.01f);
        q.direction=glm::vec4(glm::normalize(glm::vec3(value(generator),value(generator),value(generator))),10.0f);
    }
    const std::array<glm::vec4,8> boundaries{glm::vec4(.3,.4,.3,.4),glm::vec4(.1,.4,.9,.4),glm::vec4(.4,.9,.4,.1),
        glm::vec4(-.25,-.25,1.25,1.25),glm::vec4(1.25,1.25,-.25,-.25),glm::vec4(.5,.5,.1,.1),
        glm::vec4(-.25,.4,-.1,.8),glm::vec4(.3,-.25,.3,1.25)};
    for(unsigned i=0;i<boundaries.size();++i)cases[i].uv=boundaries[i];
    Fixture fixture;fixture.Initialize();fixture.Allocate(fixture.input,sizeof(Input)*count);fixture.Allocate(fixture.output,sizeof(Output)*(count+1u));
    std::memcpy(fixture.input.mapped,cases.data(),sizeof(Input)*count);std::memset(fixture.output.mapped,0xa5,static_cast<std::size_t>(fixture.output.size));
    fixture.Dispatch(count,std::filesystem::current_path()/"Source/Tests/Shaders/TransparencyScreenRayContractcomp.spv");
    const auto* output=static_cast<const Output*>(fixture.output.mapped);unsigned visited=0u,clipHits=0u;
    for(unsigned i=0;i<count;++i)
    {
        const auto& q=cases[i];
        // 独立参考枚举全部边界交点，按中点是否位于视锥选择可见区间。
        const float projectionA=100.0f/99.9f,projectionB=-0.1f*projectionA;
        const glm::dvec4 clipOrigin(q.origin.x,q.origin.y,-double(projectionA)*q.origin.z+projectionB,-double(q.origin.z));
        const glm::dvec4 clipDirection(q.direction.x,q.direction.y,-double(projectionA)*q.direction.z,-double(q.direction.z));
        const std::array<glm::dvec4,6> planes{glm::dvec4(1,0,0,1),glm::dvec4(-1,0,0,1),
            glm::dvec4(0,1,0,1),glm::dvec4(0,-1,0,1),glm::dvec4(0,0,1,0),glm::dvec4(0,0,-1,1)};
        std::vector<double> candidates{q.origin.w,q.direction.w};
        for(const auto& boundary:planes)
        {
            const double slope=glm::dot(boundary,clipDirection);
            if(slope!=0.0){const double cut=-glm::dot(boundary,clipOrigin)/slope;if(cut>q.origin.w && cut<q.direction.w)candidates.push_back(cut);}
        }
        std::sort(candidates.begin(),candidates.end());double clipMinimum=q.direction.w,clipMaximum=q.origin.w;
        for(std::size_t interval=1;interval<candidates.size();++interval)
        {
            const glm::dvec4 midpoint=clipOrigin+clipDirection*((candidates[interval-1]+candidates[interval])*0.5);
            bool inside=true;for(const auto& boundary:planes)inside=inside && glm::dot(boundary,midpoint)>=0.0;
            if(inside){clipMinimum=std::min(clipMinimum,candidates[interval-1]);clipMaximum=std::max(clipMaximum,candidates[interval]);}
        }
        const bool clipped=clipMinimum<clipMaximum;
        Check((output[i].clipping.z!=0.0f)==clipped,"GPU projective ray visibility differs from all-boundary interval reference");
        if(clipped)
        {
            Check(std::abs(double(output[i].clipping.x)-clipMinimum)<2e-5*std::max(1.0,std::abs(clipMinimum)) &&
                std::abs(double(output[i].clipping.y)-clipMaximum)<2e-5*std::max(1.0,std::abs(clipMaximum)),"GPU projective ray interval differs");++clipHits;
        }
        // 独立参考逐个裁剪所有像素矩形，再按进入参数排序；不复写 GPU 的 DDA。
        const glm::dvec2 start(double(q.uv.x)*16,double(q.uv.y)*8),delta((double(q.uv.z)-q.uv.x)*16,(double(q.uv.w)-q.uv.y)*8);
        std::vector<std::pair<double,unsigned>> cells;
        if(glm::dot(delta,delta)<1e-20)
        {
            if(start.x>=0 && start.x<16 && start.y>=0 && start.y<8)cells.push_back({0.0,unsigned(std::floor(start.y))*16u+unsigned(std::floor(start.x))});
        }
        else for(unsigned y=0;y<8;++y)for(unsigned x=0;x<16;++x)
        {
            double lo=0.0,hi=1.0;bool inside=true;
            for(unsigned axis=0;axis<2;++axis)
            {
                const double a=axis ? y : x;
                if(std::abs(delta[axis])<1e-8){if(start[axis]<a || start[axis]>=a+1)inside=false;}
                else{const auto left=(a-start[axis])/delta[axis],right=(a+1-start[axis])/delta[axis];lo=std::max(lo,std::min(left,right));hi=std::min(hi,std::max(left,right));}
            }
            if(inside && hi-lo>1e-12)cells.push_back({lo,y*16u+x});
        }
        std::sort(cells.begin(),cells.end());
        if(glm::dot(delta,delta)>=1e-20)
        {
            glm::dvec2 end=start+delta;
            for(unsigned axis=0;axis<2;++axis)if(delta[axis]<0.0 && end[axis]==std::floor(end[axis]))end[axis]-=1e-6;
            if(end.x>=0 && end.x<16 && end.y>=0 && end.y<8)
            {const unsigned pixel=unsigned(std::floor(end.y))*16u+unsigned(std::floor(end.x));if(cells.empty() || cells.back().second!=pixel)cells.push_back({1.0,pixel});}
        }
        std::uint32_t hash=2166136261u;for(const auto& cell:cells)hash=(hash^cell.second)*16777619u;
        if(output[i].visits.x!=cells.size() || output[i].visits.y!=hash)
            std::cerr<<"Screen-ray case="<<i<<" uv="<<q.uv.x<<","<<q.uv.y<<","<<q.uv.z<<","<<q.uv.w<<" actual count="<<output[i].visits.x<<" expected="<<cells.size()<<" hash="<<output[i].visits.y<<" expected="<<hash<<"\n";
        Check(output[i].visits.x==cells.size() && output[i].visits.y==hash,"GPU screen traversal skips, duplicates or reorders a pixel");visited+=output[i].visits.x;
    }
    const auto* bytes=static_cast<const unsigned char*>(fixture.output.mapped);for(std::size_t i=sizeof(Output)*count;i<fixture.output.size;++i)Check(bytes[i]==0xa5,"Screen ray shader overwrote canary");
    Check(fixture.validationErrors==0u,"Screen-ray geometry validation errors");
    std::cout<<"TRANSPARENCY_SCREEN_RAY_GEOMETRY_PASS cases="<<count<<" cells="<<visited<<" projectiveClipHits="<<clipHits<<" viewport=16x8 reference=allPixelRectangleClips+allFrustumBoundaryIntervals validationErrors=0\n";
}

void TestGpuSelection()
{
    constexpr std::uint32_t pixels = 37u;
    constexpr std::array<std::uint32_t, 8> complexities{0u, 1u, 2u, 3u, 4u, 33u, 129u, 513u};
    std::vector<glm::uvec4> candidates;
    std::array<std::vector<VansTransparencyDepthKey>, pixels> reference;
    for (std::uint32_t pixel = 0; pixel < pixels; ++pixel)
        for (std::uint32_t fragment = 0; fragment < complexities[pixel % complexities.size()]; ++fragment)
        {
            float depth = 0.125f + float(fragment % 7u) * 0.0625f;
            if (fragment % 3u == 0u) depth = std::nextafter(depth, 1.0f);
            const auto key = *VansMakeTransparencyDepthKey(depth, fragment + 1u);
            candidates.push_back({key.orderedDepth, key.stableToken, pixel, 0u});
            reference[pixel].push_back(key);
        }
    std::mt19937 generator(0x2018u);
    std::shuffle(candidates.begin(), candidates.end(), generator);
    Fixture fixture; fixture.Initialize();
    fixture.Allocate(fixture.input, candidates.size() * sizeof(glm::uvec4));
    constexpr std::size_t keysBytes = pixels * VANS_TRANSPARENCY_FRONT_LAYER_COUNT * sizeof(VansTransparencyDepthKey);
    fixture.Allocate(fixture.output, keysBytes + 32u);
    std::memcpy(fixture.input.mapped, candidates.data(), candidates.size() * sizeof(glm::uvec4));
    std::memset(fixture.output.mapped, 0xff, keysBytes);
    auto* bytes = static_cast<unsigned char*>(fixture.output.mapped);
    std::memset(bytes + keysBytes, 0xa5, 32u);
    fixture.Dispatch(static_cast<std::uint32_t>(candidates.size()), std::filesystem::current_path() /
        "Source/Tests/Shaders/TransparencySelectionContractcomp.spv", VANS_TRANSPARENCY_BINDING_FRONT_KEYS, pixels);
    const auto* selected = static_cast<const VansTransparencyDepthKey*>(fixture.output.mapped);
    for (std::uint32_t pixel = 0; pixel < pixels; ++pixel)
    {
        std::sort(reference[pixel].begin(), reference[pixel].end());
        for (std::uint32_t rank = 0; rank < VANS_TRANSPARENCY_FRONT_LAYER_COUNT; ++rank)
        {
            const auto expected = rank < reference[pixel].size() ? reference[pixel][rank] : VansTransparencyDepthKey{};
            Check(selected[pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank] == expected,
                "GPU depth/token phases lost a nearest fragment or depended on arrival order");
        }
    }
    for (std::size_t index = keysBytes; index < fixture.output.size; ++index)
        Check(bytes[index] == 0xa5, "GPU selection wrote beyond its key capacity");
    Check(fixture.validationErrors == 0, "GPU selection Vulkan validation errors");
    std::cout << "TRANSPARENCY_GPU_SELECTION_PASS pixels=" << pixels << " candidates=" << candidates.size()
        << " phases=6 maxDepthComplexity=513 validationErrors=0\n";
}
}

namespace
{
void TestTemporalSurfaceReduction()
{
    struct alignas(16) Input { glm::uvec4 args; std::array<VansTransparencySurfaceRecordGPU,64> layers; };
    struct alignas(16) Output { glm::uvec4 geometry,masks; };
    static_assert(sizeof(Input)==16u+64u*48u && sizeof(Output)==32u);
    constexpr std::uint32_t count=1025u;
    std::vector<Input> inputs(count);std::mt19937 random(7183u);
    for(std::uint32_t i=0;i<count;++i)
    {
        auto& input=inputs[i];input.args={i%65u,(i/65u)%9u,0u,0u};
        for(std::uint32_t layer=0;layer<input.args.x;++layer)
        {
            auto& record=input.layers[layer];float depth=float(layer+1u)/65.0f;
            std::memcpy(&record.orderedDepth,&depth,sizeof(depth));
            const float coverage=i<65u ? 0.0f : (i<130u ? 1.0f : float(random()%9u)/8.0f);
            record.radianceBAndCoverage=glm::packHalf2x16({0.0f,coverage});
            record.motionXY=glm::packHalf2x16({float(int(layer)-32)/128.0f,float(int(i%17u)-8)/128.0f});
            record.motionValidityAndPolicy=(random()%5u ? VANS_TRANSPARENCY_MOTION_VALID : 0u)|
                (random()%7u==0u ? VANS_TRANSPARENCY_MOTION_REFRACTIVE : 0u)|
                (random()%11u==0u ? VANS_TRANSPARENCY_MOTION_UNSTABLE : 0u);
        }
    }
    Fixture fixture;fixture.Initialize();fixture.Allocate(fixture.input,inputs.size()*sizeof(Input));
    fixture.Allocate(fixture.output,(count+2u)*sizeof(Output));
    std::memcpy(fixture.input.mapped,inputs.data(),inputs.size()*sizeof(Input));
    std::memset(fixture.output.mapped,0xa5,static_cast<std::size_t>(fixture.output.size));
    fixture.Dispatch(count,std::filesystem::current_path()/"Source/Tests/Shaders/TransparencyTemporalContractcomp.spv");
    const auto* results=static_cast<const Output*>(fixture.output.mapped);
    for(std::uint32_t i=0;i<count;++i)
    {
        const auto& input=inputs[i];double transmission=1.0,best=0.0,reactive=0.0;
        std::uint32_t selected=UINT32_MAX;
        // Independent front-to-back oracle computes each layer's final visible weight.
        for(std::uint32_t layer=0;layer<input.args.x;++layer)
        {
            const auto& record=input.layers[layer];const double alpha=glm::unpackHalf2x16(record.radianceBAndCoverage).y;
            const double weight=transmission*alpha;
            if(weight>best) { best=weight;selected=layer; }
            if(!(record.motionValidityAndPolicy&VANS_TRANSPARENCY_MOTION_VALID)||
                (record.motionValidityAndPolicy&(VANS_TRANSPARENCY_MOTION_REFRACTIVE|VANS_TRANSPARENCY_MOTION_UNSTABLE))) reactive+=weight;
            transmission*=1.0-alpha;
        }
        // A surface wins an exact tie with the original opaque background.
        if(transmission>best || best==0.0) selected=UINT32_MAX;
        float depth=1.0f,weight=static_cast<float>(transmission);std::uint32_t motion=0u,policy=0u;
        if(selected!=UINT32_MAX)
        {
            const auto& record=input.layers[selected];std::memcpy(&depth,&record.orderedDepth,sizeof(depth));
            motion=record.motionXY;policy=record.motionValidityAndPolicy|0x80000000u;weight=static_cast<float>(best);
        }
        float actualDepth,actualWeight,actualCoverage,actualReactive;
        std::memcpy(&actualDepth,&results[i].geometry.x,4);std::memcpy(&actualWeight,&results[i].geometry.z,4);
        std::memcpy(&actualCoverage,&results[i].masks.x,4);std::memcpy(&actualReactive,&results[i].masks.y,4);
        Check(actualDepth==depth && results[i].geometry.y==motion && results[i].geometry.w==policy,
            "Temporal dominant depth/motion/policy differs from independent visible-weight oracle");
        Check(std::abs(actualWeight-weight)<2.0e-6f && std::abs(actualCoverage-float(1.0-transmission))<2.0e-6f &&
            std::abs(actualReactive-float(reactive))<2.0e-6f,"Temporal coverage/reactive or persisted contribution differs");
    }
    const auto* bytes=static_cast<const unsigned char*>(fixture.output.mapped);
    for(std::size_t i=count*sizeof(Output);i<fixture.output.size;++i) Check(bytes[i]==0xa5,"Temporal partial dispatch overwrote guard");
    Check(fixture.validationErrors==0,"Temporal surface Vulkan validation error");
    std::cout<<"TRANSPARENCY_TEMPORAL_REDUCTION_PASS cases=1025 maxLayers=64 persistedSixWords=true oracle=frontToBackVisibleWeights validationErrors=0\n";
}
}

bool RunTransparencyGpuContractTests()
{
    try
    {
      {
        constexpr std::uint32_t count = 4097;
        std::vector<CaseInput> inputs(count);
        std::mt19937 generator(0x5169u);
        std::uniform_real_distribution<float> uniform(0.01f, 0.8f);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            auto& value = inputs[i];
            value.surfaceC = {8 * uniform(generator), uniform(generator), uniform(generator), uniform(generator)};
            value.surfaceT = {uniform(generator), uniform(generator), uniform(generator), value.surfaceC.w};
            const glm::vec3 sigma(uniform(generator), uniform(generator), uniform(generator));
            const glm::vec3 source(uniform(generator), uniform(generator), uniform(generator));
            const float a = uniform(generator), b = 2 + uniform(generator);
            value.nearS = glm::vec4(VansIntegrateConstantMedium(source, sigma, a)->radiance, 0);
            value.farS = glm::vec4(VansIntegrateConstantMedium(source, sigma, b)->radiance, 0);
            value.nearTau = {sigma * a, 0}; value.farTau = {sigma * b, uniform(generator)};
            value.nearTau.w = i%17u == 0u ? 0.0f : -std::log(1.0f-uniform(generator));
            value.background = {3 * uniform(generator), uniform(generator), uniform(generator), b};
            const float depth = i == 0 ? -0.0f : uniform(generator);
            std::uint32_t bits; std::memcpy(&bits, &depth, sizeof(bits));
            value.keyArgs = {bits, i + 1, 0x1234u, 0u};
        }
        inputs[1].nearTau = glm::vec4(20.0f); inputs[1].farTau = glm::vec4(21.0f);
        inputs[2].nearS = glm::vec4(2.0f); inputs[2].farS = glm::vec4(1.0f);
        inputs[3].keyArgs.y = VANS_TRANSPARENCY_EMPTY_KEY;
        inputs[4].keyArgs.x = 0x7fc00000u;
        inputs[5].surfaceC.x = 65505.0f;
        inputs[6].surfaceT.x = 1.01f;
        inputs[7].surfaceT = glm::vec4(1.0f);
        for (std::uint32_t i = 8; i < 12; ++i)
        {
            auto& v = inputs[i];
            v.keyArgs.z |= VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND;
            if (i != 11u) v.keyArgs.z |= VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY;
            const float alpha = i == 8u ? -0.6f : i == 9u ? 0.3f : i == 10u ? 0.0f : 1.4f;
            v.surfaceT = glm::vec4(glm::vec3(1.0f-alpha), alpha);
            if (i == 11u) v.surfaceC.x = -0.25f;
        }
        inputs[12].surfaceC.x = -0.1f;
        inputs[13].surfaceT.w = std::numeric_limits<float>::infinity();
        inputs[14].surfaceC.w = -0.1f;
        inputs[15].surfaceT.w = 65505.0f;
        inputs[16].surfaceT.w = 1.01f;
        inputs[17].nearTau.w = -std::log(1.0f-0.00011f);
        inputs[18].nearTau.w = -std::log(1.0e-7f);
        inputs[19].surfaceC.w = 0.0f;
        Fixture fixture; fixture.Initialize();
        fixture.Allocate(fixture.input, inputs.size() * sizeof(CaseInput));
        fixture.Allocate(fixture.output, (count + 2) * sizeof(CaseOutput));
        std::memcpy(fixture.input.mapped, inputs.data(), inputs.size() * sizeof(CaseInput));
        std::memset(fixture.output.mapped, 0xa5, static_cast<std::size_t>(fixture.output.size));
        // CTest 的 WORKING_DIRECTORY 显式设为源码根；测试 Shader 不属于部署的 EngineAssets。
        const auto shaderPath = std::filesystem::current_path() / "Source/Tests/Shaders/TransparencyContractcomp.spv";
        fixture.Dispatch(count, shaderPath);
        const auto* results = static_cast<const CaseOutput*>(fixture.output.mapped);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const auto& input = inputs[i]; const auto& output = results[i];
            const VansTransmissionOperator surface{glm::dvec3(input.surfaceC), glm::dvec3(input.surfaceT)};
            const VansTransmissionOperator prefix{glm::dvec3(input.nearS), glm::exp(-glm::dvec3(input.nearTau))};
            const VansTransmissionOperator background{glm::dvec3(input.farS), glm::exp(-glm::dvec3(input.farTau))};
            const double hairT = input.surfaceC.w <= 0.0001f ? 1.0 : std::exp(-double(input.nearTau.w));
            const glm::dvec3 hairC = input.surfaceC.w <= 0.0001f ? glm::dvec3(0.0) :
                glm::dvec3(input.farS)/double(input.surfaceC.w)*(1.0-hairT);
            Close(output.hairApplied,hairC+hairT*glm::dvec3(input.background),"GPU Hair mean transport differs");
            Check(std::abs(double(output.hairApplied.w)-hairT) < 2e-6,"GPU Hair FP32 tau transmittance differs");
            const auto localRG = glm::unpackHalf2x16(output.record.radianceRG);
            const auto localBC = glm::unpackHalf2x16(output.record.radianceBAndCoverage);
            const glm::dvec3 localC(localRG.x,localRG.y,localBC.x);
            // 局部记录不依赖相机均值的累计权重，零均值权重也不能把它改成 identity。
            const double localT = std::exp(-double(input.nearTau.w));
            Close(output.hairLocalApplied,localC+localT*glm::dvec3(input.background),
                "GPU local Hair query used camera statistics or lost captured radiance");
            Check(std::abs(double(output.hairLocalApplied.w)-localT) < 2e-6,
                "GPU local Hair query lost FP32 optical depth");
            Close(output.applied, VansApplyTransmission(surface, glm::dvec3(input.background)), "GPU surface transport differs");
            if (i == 0)
            {
                Check(output.applied.w == 0.125f, "Second pane lost the particle behind it");
                Check(std::abs(output.cameraFactored.w - std::pow(1.0 - 1.0/8192.0,512)) < 2e-5,
                    "Packed scalar opacity lost attenuation at low alpha");
            }
            Close(output.cameraFactored, VansApplyTransmission(VansSurfaceInCameraSpace(surface, prefix, input.keyArgs.z),
                VansApplyTransmission(background, glm::dvec3(input.background))), "GPU camera factoring differs");
            Close(output.rainFactored,glm::dvec3(input.surfaceC)*double(input.farTau.w)+
                (glm::dvec3(1)-glm::dvec3(input.surfaceT))*glm::dvec3(input.farS)+
                glm::dvec3(input.surfaceT)*glm::dvec3(input.background),"GPU filtered-Rain world factor differs");
            const auto segment = VansExtractMediaSegment(glm::dvec3(input.nearS), glm::dvec3(input.nearTau),
                glm::dvec3(input.farS), glm::dvec3(input.farTau));
            Check(output.statusAndKey.x == static_cast<std::uint32_t>(segment.status), "GPU media validity differs");
            Close(output.segmentS, segment.transport.radiance, "GPU segment scattering differs");
            Close(output.segmentT, segment.transport.transmittance, "GPU segment transmittance differs");
            float depth; std::memcpy(&depth, &input.keyArgs.x, sizeof(depth));
            const auto key = VansMakeTransparencyDepthKey(depth, input.keyArgs.y);
            Check(output.statusAndKey.y == (key ? 1u : 0u), "GPU depth key validity differs");
            const bool packable = key && i != 5 && i != 6 && (i < 12 || i > 16);
            Check(output.statusAndKey.z == (packable ? 1u : 0u), "GPU packing accepted an invalid/overflowing surface");
            if (packable)
            {
                const auto& record = output.record;
                Check(record.orderedDepth == key->orderedDepth && record.stableToken == key->stableToken &&
                    record.kindAndFlags == input.keyArgs.z && record.payloadIndex == i &&
                    record.motionValidityAndPolicy == 1u && record.mediaPrefixIndex == 0u,
                    "GPU record identity/stride differs from shared CPU ABI");
                Check(glm::unpackHalf2x16(record.motionXY) == glm::vec2(0.25f, -0.125f), "GPU record motion packing differs");
                const auto rg = glm::unpackHalf2x16(record.radianceRG);
                const auto ba = glm::unpackHalf2x16(record.radianceBAndCoverage);
                const auto tr = glm::unpackHalf2x16(record.transmittanceRG);
                const auto tb = glm::unpackHalf2x16(record.transmittanceBAndBlendAlpha);
                const auto closeHalf = [](float actual, float expected)
                {
                    return std::abs(actual - expected) <= 0.0005f * std::max(1.0f, std::abs(expected));
                };
                Check(closeHalf(rg.x, input.surfaceC.x) && closeHalf(rg.y, input.surfaceC.y) &&
                    closeHalf(ba.x, input.surfaceC.z) && closeHalf(ba.y, input.surfaceC.w) &&
                    closeHalf(tr.x, input.surfaceT.x) && closeHalf(tr.y, input.surfaceT.y) &&
                    closeHalf(tb.x, input.surfaceT.z) && closeHalf(tb.y, input.surfaceT.w), "GPU record packed C/T/coverage differs");
                std::uint32_t distanceBits;
                std::memcpy(&distanceBits, &input.background.w, sizeof(distanceBits));
                Check(record.rayDistanceBits == distanceBits, "GPU record ray-distance offset differs");
            }
        }
        const auto* bytes = static_cast<const unsigned char*>(fixture.output.mapped);
        for (std::size_t i = count * sizeof(CaseOutput); i < fixture.output.size; ++i)
            Check(bytes[i] == 0xa5, "Partial GPU workgroup wrote beyond requested count");
        Check(fixture.validationErrors == 0, "Transparency Vulkan validation errors");
      }
        {
            Fixture fixture; fixture.Initialize();
            constexpr std::uint32_t pixels=256;
            fixture.Allocate(fixture.input,pixels*64u);
            fixture.Allocate(fixture.output,pixels*64u);
            fixture.Dispatch(64u*pixels,"Source/Tests/Shaders/TransparencyCompactContractcomp.spv",
                VANS_TRANSPARENCY_BINDING_RECORDS,0u,nullptr,VK_NULL_HANDLE,VANS_TRANSPARENCY_BINDING_METADATA);
            for (std::uint32_t i=0;i<pixels;++i)
            {
                const auto* p=static_cast<const float*>(fixture.output.mapped)+16u*i;
                const float blue=0.25f*(1.f-std::pow(0.96875f,62.f));
                Check(std::abs(p[0]-0.5f)<1e-5f && std::abs(p[1]-0.25f)<1e-5f && std::abs(p[2]-blue)<1e-5f,
                    "Compact capture lost nearest panes, far opacity, or colour under contention");
            }
            Check(fixture.validationErrors==0u,"Compact transparency validation failed");
        }
        TestTemporalSurfaceReduction();
        TestGpuSelection();
        TestScreenRayGeometry();
        TestSceneBackgroundQuery();
        std::cout << "TRANSPARENCY_GPU_CONTRACT_PASS cases=4097 recordBytes=48 validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "TRANSPARENCY_GPU_CONTRACT_FAIL " << error.what() << '\n';
        return false;
    }
}
