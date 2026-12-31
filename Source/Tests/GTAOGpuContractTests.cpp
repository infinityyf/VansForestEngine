#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansCameraFrameData.h"
#include "../EngineCore/RenderCore/AmbientOcclusionCore/VansGTAO.h"
#include "../../EngineAssets/Shaders/GTAO/GTAODenoiseWorkLayout.h"
#include <glm/gtc/matrix_transform.hpp>
#include "../EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h"
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>
#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace VansGraphics;
    enum ImageSlot { Position, Normal, Material, Depth, Raw, Edges, Result, ImageCount };
    std::atomic<uint32_t> validationErrors{0};
    VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void*)
    {
        ++validationErrors;
        std::cerr << "[GTAO Vulkan] " << message->pMessage << '\n';
        return VK_FALSE;
    }
    void Require(VkResult result, const char* action)
    {
        if (result != VK_SUCCESS) throw std::runtime_error(std::string(action) + ": " + std::to_string(result));
    }
    void Expect(bool value, const char* message)
    {
        if (!value) throw std::runtime_error(message);
    }
    std::filesystem::path ShaderPath(const char* name)
    {
        auto root = std::filesystem::current_path();
        for (;;)
        {
            const auto relative = std::filesystem::path("EngineAssets/Shaders") / name;
            if (std::filesystem::exists(root / relative)) return root / relative;
            if (std::filesystem::exists(root / "ForestEngine" / relative)) return root / "ForestEngine" / relative;
            if (root == root.root_path()) throw std::runtime_error("GTAO shader not found");
            root = root.parent_path();
        }
    }
    struct Image { VkImage image{}; VkImageView view{}; VkDeviceMemory memory{}; VkFormat format{}; uint32_t components = 4; bool half = false; uint32_t levels = 1; std::array<VkImageView, 5> mipViews{}; };
    struct Buffer { VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped{}; VkDeviceSize size{}; };
    struct Pipeline { VkDescriptorSetLayout setLayout{}; VkPipelineLayout layout{}; VkShaderModule shader{}; VkPipeline pipeline{}; };
    // Run production GTAO SPIR-V with sync validation, odd dimensions and GPU readback.
    struct Fixture
    {
        const uint32_t Width, Height, Count;
        const uint32_t SearchWidth, SearchHeight;
        explicit Fixture(uint32_t width = 17, uint32_t height = 13, bool halfResolution = false)
            : Width(width), Height(height), Count(width * height),
              SearchWidth(halfResolution ? (width + 1) / 2 : width),
              SearchHeight(halfResolution ? (height + 1) / 2 : height) {}
        VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
        uint32_t family = 0; VkDebugUtilsMessengerEXT messenger{};
        PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
        VkCommandPool commands{}; VkCommandBuffer command{}; VkDescriptorPool pool{}; VkSampler sampler{};
        VkQueryPool timestamps{};
        VkDescriptorSetLayout cameraLayout{}; VkDescriptorSet cameraSet{};
        std::array<VkDescriptorSet, 5> depthSets{}; VkDescriptorSet mainSet{}, denoiseSet{};
        std::array<Image, ImageCount> images{};
        std::array<Buffer, 3> buffers{}; // camera, upload, readback
        std::array<Pipeline, 4> pipelines{};
        std::array<bool, 3> halfSurfaceInputs{};
        VkDeviceSize uploadOffset = 0;
        VansCameraDataGPU camera{};
        std::vector<glm::vec4> position, normal, material, raw;
        ~Fixture()
        {
            if (device)
            {
                vkDeviceWaitIdle(device);
                for (auto& p : pipelines)
                {
                    if (p.pipeline) vkDestroyPipeline(device, p.pipeline, nullptr);
                    if (p.layout) vkDestroyPipelineLayout(device, p.layout, nullptr);
                    if (p.shader) vkDestroyShaderModule(device, p.shader, nullptr);
                    if (p.setLayout) vkDestroyDescriptorSetLayout(device, p.setLayout, nullptr);
                }
                if (commands) vkDestroyCommandPool(device, commands, nullptr);
                if (timestamps) vkDestroyQueryPool(device, timestamps, nullptr);
                if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
                if (cameraLayout) vkDestroyDescriptorSetLayout(device, cameraLayout, nullptr);
                if (sampler) vkDestroySampler(device, sampler, nullptr);
                for (auto& i : images)
                {
                    for (auto view : i.mipViews) if (view) vkDestroyImageView(device, view, nullptr);
                    if (i.view) vkDestroyImageView(device, i.view, nullptr);
                    if (i.image) vkDestroyImage(device, i.image, nullptr);
                    if (i.memory) vkFreeMemory(device, i.memory, nullptr);
                }
                for (auto& b : buffers)
                {
                    if (b.mapped) vkUnmapMemory(device, b.memory);
                    if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
                    if (b.memory) vkFreeMemory(device, b.memory, nullptr);
                }
                vkDestroyDevice(device, nullptr);
            }
            if (messenger && destroyMessenger) destroyMessenger(instance, messenger, nullptr);
            if (instance) vkDestroyInstance(instance, nullptr);
        }
        uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags)
        {
            VkPhysicalDeviceMemoryProperties properties;
            vkGetPhysicalDeviceMemoryProperties(physical, &properties);
            for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
                if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
            throw std::runtime_error("Required GPU memory type unavailable");
        }
        void CreateBuffer(uint32_t slot, VkDeviceSize size)
        {
            auto& b = buffers[slot]; b.size = size;
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = size; info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            Require(vkCreateBuffer(device, &info, nullptr, &b.buffer), "create buffer");
            VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, b.buffer, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            Require(vkAllocateMemory(device, &allocation, nullptr, &b.memory), "allocate buffer");
            Require(vkBindBufferMemory(device, b.buffer, b.memory, 0), "bind buffer");
            Require(vkMapMemory(device, b.memory, 0, size, 0, &b.mapped), "map buffer");
            std::memset(b.mapped, 0, size);
        }
        void Begin()
        {
            Require(vkResetCommandPool(device, commands, 0), "reset commands");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            Require(vkBeginCommandBuffer(command, &begin), "begin commands");
            uploadOffset = 0;
            Barrier();
        }
        void Barrier()
        {
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
        void Submit()
        {
            Require(vkEndCommandBuffer(command), "end commands");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
            Require(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "submit");
            Require(vkQueueWaitIdle(queue), "wait GPU");
        }
        void Upload(ImageSlot slot, const std::vector<glm::vec4>& data)
        {
            auto& image = images[slot];
            const auto size = ImageSize(slot);
            const uint32_t count = size.x * size.y;
            const VkDeviceSize bytes = count * image.components * (image.half ? 2u : 4u);
            Expect(data.size() == count && uploadOffset + bytes <= buffers[1].size, "Upload overflow");
            auto* destination = static_cast<uint8_t*>(buffers[1].mapped) + uploadOffset;
            for (uint32_t i = 0; i < count; ++i) for (uint32_t c = 0; c < image.components; ++c)
            {
                if (image.half) reinterpret_cast<uint16_t*>(destination)[i * image.components + c] = glm::packHalf1x16(data[i][c]);
                else reinterpret_cast<float*>(destination)[i * image.components + c] = data[i][c];
            }
            CopyUpload(slot, bytes);
        }
        void CopyUpload(ImageSlot slot, VkDeviceSize bytes, uint32_t mip = 0)
        {
            const auto size = ImageSize(slot);
            VkBufferImageCopy copy{}; copy.bufferOffset = uploadOffset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
            copy.imageExtent = {std::max(1u, size.x >> mip), std::max(1u, size.y >> mip), 1};
            vkCmdCopyBufferToImage(command, buffers[1].buffer, images[slot].image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            uploadOffset = (uploadOffset + bytes + 15u) & ~VkDeviceSize(15u);
        }
        void UploadBytes(ImageSlot slot, const std::vector<uint8_t>& data, uint32_t mip = 0)
        {
            const auto size = ImageSize(slot);
            const auto& image = images[slot];
            const VkDeviceSize bytes = VkDeviceSize(std::max(1u, size.x >> mip)) *
                std::max(1u, size.y >> mip) * image.components * (image.half ? 2u : 4u);
            Expect(data.size() == bytes && uploadOffset + bytes <= buffers[1].size, "Captured input upload size mismatch");
            std::memcpy(static_cast<uint8_t*>(buffers[1].mapped) + uploadOffset, data.data(), data.size());
            CopyUpload(slot, bytes, mip);
        }
        std::vector<uint8_t> Download(ImageSlot slot, uint32_t mip = 0)
        {
            const auto size = ImageSize(slot);
            const uint32_t width = std::max(1u, size.x >> mip), height = std::max(1u, size.y >> mip);
            const auto& image = images[slot];
            Begin();
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1}; copy.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(command, image.image, VK_IMAGE_LAYOUT_GENERAL, buffers[2].buffer, 1, &copy);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
            Submit();
            const size_t bytes = size_t(width) * height * image.components * (image.half ? 2u : 4u);
            const auto* data = static_cast<const uint8_t*>(buffers[2].mapped);
            return {data, data + bytes};
        }
        std::vector<glm::vec4> Read(ImageSlot slot, uint32_t mip = 0)
        {
            const auto size = ImageSize(slot);
            const uint32_t width = std::max(1u, size.x >> mip), height = std::max(1u, size.y >> mip);
            const uint32_t count = width * height;
            const auto data = Download(slot, mip);
            std::vector<glm::vec4> result(count, glm::vec4(0));
            const auto& image = images[slot];
            for (uint32_t i = 0; i < count; ++i) for (uint32_t c = 0; c < image.components; ++c)
                result[i][c] = image.half ? glm::unpackHalf1x16(reinterpret_cast<const uint16_t*>(data.data())[i * image.components + c]) :
                    reinterpret_cast<const float*>(data.data())[i * image.components + c];
            return result;
        }
        VkDescriptorSet Allocate(VkDescriptorSetLayout layout)
        {
            VkDescriptorSet set{};
            VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            info.descriptorPool = pool; info.descriptorSetCount = 1; info.pSetLayouts = &layout;
            Require(vkAllocateDescriptorSets(device, &info, &set), "allocate set"); return set;
        }
        void BindImage(VkDescriptorSet set, uint32_t binding, ImageSlot slot, bool storage = false, VkImageView view = VK_NULL_HANDLE)
        {
            VkDescriptorImageInfo info{sampler, view ? view : images[slot].view, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = binding; write.descriptorCount = 1;
            write.descriptorType = storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &info; vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        void BindBuffer(VkDescriptorSet set, uint32_t binding, uint32_t slot)
        {
            VkDescriptorBufferInfo info{buffers[slot].buffer, 0, buffers[slot].size};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = binding; write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &info;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        void CreatePipeline(uint32_t index, const char* file, const std::vector<VkDescriptorType>& types, uint32_t pushBytes)
        {
            auto& p = pipelines[index];
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (uint32_t i = 0; i < types.size(); ++i) bindings.push_back({i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            layout.bindingCount = uint32_t(bindings.size()); layout.pBindings = bindings.data();
            Require(vkCreateDescriptorSetLayout(device, &layout, nullptr, &p.setLayout), "shader set layout");
            VkDescriptorSetLayout layouts[] = {cameraLayout, p.setLayout};
            VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
            VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pipelineLayout.setLayoutCount = 2; pipelineLayout.pSetLayouts = layouts;
            pipelineLayout.pushConstantRangeCount = pushBytes ? 1u : 0u; pipelineLayout.pPushConstantRanges = pushBytes ? &push : nullptr;
            Require(vkCreatePipelineLayout(device, &pipelineLayout, nullptr, &p.layout), "pipeline layout");
            LoadPipelineShader(index, file);
        }
        void LoadPipelineShader(uint32_t index, const char* file)
        {
            auto& p = pipelines[index];
            std::ifstream stream(ShaderPath(file), std::ios::binary | std::ios::ate);
            Expect(stream.is_open(), "Cannot open shader artifact");
            const size_t size = size_t(stream.tellg()); std::vector<uint32_t> code(size / 4); stream.seekg(0);
            stream.read(reinterpret_cast<char*>(code.data()), size);
            Expect(stream.good() && size % 4 == 0, "Invalid shader artifact");
            VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; shader.codeSize = size; shader.pCode = code.data();
            Require(vkCreateShaderModule(device, &shader, nullptr, &p.shader), "shader module");
            VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            pipeline.layout = p.layout; pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pipeline.stage.module = p.shader; pipeline.stage.pName = "main";
            Require(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &p.pipeline), "compute pipeline");
        }
        // Only called by the opt-in offline benchmark, after its baseline submission retired.
        void ReplaceMainShader(const char* file)
        {
            auto& p = pipelines[1];
            vkDestroyPipeline(device, p.pipeline, nullptr); p.pipeline = VK_NULL_HANDLE;
            vkDestroyShaderModule(device, p.shader, nullptr); p.shader = VK_NULL_HANDLE;
            LoadPipelineShader(1, file);
        }
        void Initialize();
        glm::uvec2 ImageSize(ImageSlot slot) const
        {
            return slot == Raw || slot == Edges ? glm::uvec2(SearchWidth, SearchHeight) : glm::uvec2(Width, Height);
        }
        VansGTAOParameters parameters{};
        void Plane(float depth = 2.0f)
        {
            position.resize(Count); normal.assign(Count, glm::vec4(0, 0, 1, 0));
            material.assign(Count, glm::vec4(0, 1, 1, 0)); raw.assign(SearchWidth * SearchHeight, glm::vec4(1));
            for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
            {
                const glm::vec2 uv = (glm::vec2(x,y) + 0.5f) / glm::vec2(Width,Height);
                const glm::vec4 ray = camera.inverseProjectionMatrix * glm::vec4(uv * glm::vec2(2,-2) + glm::vec2(-1,1),1,1);
                position[y*Width+x] = glm::vec4(glm::vec3(ray) * (depth / -ray.z), depth);
            }
        }
        void Dispatch(uint32_t pipeline, VkDescriptorSet set, uint32_t mip = 0)
        {
            const auto& p = pipelines[pipeline]; const VkDescriptorSet sets[] = {cameraSet,set};
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,p.pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,p.layout,0,2,sets,0,nullptr);
            if (pipeline != 2) vkCmdPushConstants(command,p.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(parameters),&parameters);
            const auto size = ImageSize(pipeline == 0 ? Depth : Raw);
            const uint32_t groupX = pipeline == 2 ? GTAO_DENOISE_GROUP_SIZE_X : 8u;
            const uint32_t groupY = pipeline == 2 ? GTAO_DENOISE_GROUP_SIZE_Y : 8u;
            vkCmdDispatch(command,(std::max(1u,size.x >> mip)+groupX-1)/groupX,
                (std::max(1u,size.y >> mip)+groupY-1)/groupY,1);
            Barrier();
        }
        void Frame()
        {
            std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
            Begin(); Upload(Position,position); Upload(Normal,normal); Upload(Material,material); Barrier();
            for (uint32_t mip = 0; mip < images[Depth].levels; ++mip)
            {
                parameters.sourceMip = int32_t(mip)-1; Dispatch(0,depthSets[mip],mip);
            }
            Dispatch(1,mainSet); Dispatch(2,denoiseSet); Submit();
        }
        std::vector<glm::vec4> Filter()
        {
            Begin(); Upload(Raw,raw); Barrier(); Dispatch(2,denoiseSet); Submit(); return Read(Result);
        }
    };
    void Fixture::Initialize()
    {
        if (!vulkan_library) vulkan_library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!vulkan_library || !LoadVulkanExportedFunction() || !LoadVulkanGlobalLevelFunctions()) throw std::runtime_error("Vulkan loader unavailable");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName = "Forest GTAO GPU Contract"; app.apiVersion = VK_API_VERSION_1_2;
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extensions[] = {"VK_EXT_debug_utils", "VK_EXT_validation_features"};
        VkValidationFeatureEnableEXT sync = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT}; validation.enabledValidationFeatureCount = 1; validation.pEnabledValidationFeatures = &sync;
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT; debug.pfnUserCallback = Validation;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &app; instanceInfo.enabledLayerCount = 1; instanceInfo.ppEnabledLayerNames = &layer;
        instanceInfo.enabledExtensionCount = 2; instanceInfo.ppEnabledExtensionNames = extensions;
        validation.pNext = &debug; instanceInfo.pNext = &validation;
        Require(vkCreateInstance(&instanceInfo, nullptr, &instance), "create instance");
        if (!LoadVulkanInstanceLevelFunctions(instance)) throw std::runtime_error("Vulkan instance functions unavailable");
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        Require(createMessenger(instance, &debug, nullptr, &messenger), "validation messenger");
        uint32_t count = 0; Require(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count); Require(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "read GPUs");
        Expect(!devices.empty(), "No Vulkan GPU"); physical = devices.front();
        VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(physical, &properties);
        std::cout << "GTAO GPU: " << properties.deviceName << '\n';
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count); vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        while (family < count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
        Expect(family < count, "No compute queue");
        float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; queueInfo.queueFamilyIndex = family; queueInfo.queueCount = 1; queueInfo.pQueuePriorities = &priority;
        VkPhysicalDeviceFeatures features{}; features.shaderStorageImageExtendedFormats = VK_TRUE; features.imageCubeArray = VK_TRUE;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; deviceInfo.pEnabledFeatures = &features; deviceInfo.queueCreateInfoCount = 1; deviceInfo.pQueueCreateInfos = &queueInfo;
        Require(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "create device");
        if (!LoadVulkanDeviceLevelFunctions(device)) throw std::runtime_error("Vulkan device functions unavailable");
        vkGetDeviceQueue(device, family, 0, &queue);
        VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; commandPool.queueFamilyIndex = family;
        Require(vkCreateCommandPool(device, &commandPool, nullptr, &commands), "command pool");
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; commandInfo.commandPool = commands; commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; commandInfo.commandBufferCount = 1;
        Require(vkAllocateCommandBuffers(device, &commandInfo, &command), "command buffer");
        const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16}};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 12; poolInfo.poolSizeCount = 3; poolInfo.pPoolSizes = poolSizes;
        Require(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "descriptor pool");
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.maxLod = 5.0f;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Require(vkCreateSampler(device, &samplerInfo, nullptr, &sampler), "sampler");
        CreateBuffer(0, sizeof(camera)); CreateBuffer(1, Count * sizeof(glm::vec4) * 3 + 64); CreateBuffer(2, Count * sizeof(glm::vec4));
        Begin();
        for (uint32_t slot = 0; slot < ImageCount; ++slot)
        {
            auto& image = images[slot];
            image.components = slot == Depth || slot == Edges ? 1u : (slot == Raw || slot == Result ? 2u : 4u);
            image.half = slot == Raw || slot == Result || (slot <= Material && halfSurfaceInputs[slot]);
            image.levels = slot == Depth ? std::min(VansGTAOParameters::MaximumDepthMipLevels,
                1u + uint32_t(std::floor(std::log2(float(std::max(Width, Height)))))) : 1u;
            image.format = image.half
                ? (image.components == 2 ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT)
                : (image.components == 1 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT);
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D; info.format = image.format;
            const auto size = ImageSize(static_cast<ImageSlot>(slot));
            info.extent = {size.x, size.y, 1}; info.mipLevels = image.levels; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
            info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            Require(vkCreateImage(device, &info, nullptr, &image.image), "create image");
            VkMemoryRequirements requirements; vkGetImageMemoryRequirements(device, image.image, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            Require(vkAllocateMemory(device, &allocation, nullptr, &image.memory), "allocate image");
            Require(vkBindImageMemory(device, image.image, image.memory, 0), "bind image");
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = image.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = image.format; view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image.levels, 0, 1};
            Require(vkCreateImageView(device, &view, nullptr, &image.view), "image view");
            if (slot == Depth) for (uint32_t mip = 0; mip < image.levels; ++mip)
            {
                view.subresourceRange.baseMipLevel = mip; view.subresourceRange.levelCount = 1;
                Require(vkCreateImageView(device,&view,nullptr,&image.mipViews[mip]),"depth mip view");
            }
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,image.levels,0,1};
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; barrier.image = image.image; barrier.subresourceRange = view.subresourceRange; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkClearColorValue zero{}; vkCmdClearColorImage(command, image.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &view.subresourceRange);
        }
        Barrier(); Submit();
        VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo cameraInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; cameraInfo.bindingCount = 1; cameraInfo.pBindings = &binding;
        Require(vkCreateDescriptorSetLayout(device,&cameraInfo,nullptr,&cameraLayout),"camera layout");
        cameraSet = Allocate(cameraLayout); BindBuffer(cameraSet,0,0);
        constexpr auto texture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        CreatePipeline(0,"GTAO/Depth/GTAODepthcomp.spv",{texture,texture,storage},sizeof(parameters));
        CreatePipeline(1,"GTAO/Main/GTAOMaincomp.spv",{texture,texture,texture,texture,storage,storage},sizeof(parameters));
        CreatePipeline(2,"GTAO/Denoise/GTAODenoisecomp.spv",{texture,texture,texture,texture,texture,storage},0);
        for (uint32_t mip = 0; mip < images[Depth].levels; ++mip)
        {
            auto set = depthSets[mip] = Allocate(pipelines[0].setLayout);
            BindImage(set,GTAO_DEPTH_POSITION,Position); BindImage(set,GTAO_DEPTH_SOURCE,Depth,false,images[Depth].mipViews[mip > 0 ? mip-1 : 0]);
            BindImage(set,GTAO_DEPTH_RESULT,Depth,true,images[Depth].mipViews[mip]);
        }
        mainSet = Allocate(pipelines[1].setLayout);
        BindImage(mainSet,GTAO_MAIN_NORMAL,Normal); BindImage(mainSet,GTAO_MAIN_MATERIAL,Material);
        BindImage(mainSet,GTAO_MAIN_POSITION,Position); BindImage(mainSet,GTAO_MAIN_DEPTH,Depth);
        BindImage(mainSet,GTAO_MAIN_RAW,Raw,true); BindImage(mainSet,GTAO_MAIN_EDGES,Edges,true);
        denoiseSet = Allocate(pipelines[2].setLayout);
        BindImage(denoiseSet,GTAO_DENOISE_RAW,Raw); BindImage(denoiseSet,GTAO_DENOISE_EDGES,Edges);
        BindImage(denoiseSet,GTAO_DENOISE_NORMAL,Normal); BindImage(denoiseSet,GTAO_DENOISE_MATERIAL,Material);
        BindImage(denoiseSet,GTAO_DENOISE_POSITION,Position); BindImage(denoiseSet,GTAO_DENOISE_RESULT,Result,true);
        camera.viewMatrix = glm::mat4(1); camera.inverseViewMatrix = glm::mat4(1);
        camera.projectionMatrix = glm::perspectiveRH_ZO(glm::radians(30.0f),float(Width)/Height,0.1f,100.0f);
        camera.inverseProjectionMatrix = glm::inverse(camera.projectionMatrix);
        camera.cameraParams = glm::vec4(0.1f,100.0f,30.0f,1.0f);
        camera.screenParams = glm::vec4(Width,Height,1.0f/Width,1.0f/Height);
        parameters.mipCount = int32_t(images[Depth].levels);
        // 仅测试进程允许比较质量档位，生产参数仍由 VansGTAOParameters 唯一定义。
        if (const auto value = std::getenv("FORESTENGINE_GTAO_TEST_SLICES"))
            parameters.sliceCount = std::clamp(std::atoi(value), 1, 32);
        if (const auto value = std::getenv("FORESTENGINE_GTAO_TEST_STEPS"))
            parameters.stepsPerSide = std::clamp(std::atoi(value), 1, 32);
        if (const auto value = std::getenv("FORESTENGINE_GTAO_TEST_MIP_OFFSET"))
            parameters.depthMipSamplingOffset = std::clamp(float(std::atof(value)), 0.0f, 6.0f);
    }

    void SaveVisibility(const char* name, const Fixture& gpu, const std::vector<glm::vec4>& values)
    {
        const char* directory = std::getenv("FORESTENGINE_GTAO_CAPTURE_DIR");
        if (!directory || !*directory) return;
        std::filesystem::create_directories(directory);
        std::ofstream output(std::filesystem::path(directory) / name, std::ios::binary);
        output << "P5\n" << gpu.Width << ' ' << gpu.Height << "\n255\n";
        for (const auto& value : values)
        {
            const auto pixel = static_cast<unsigned char>(std::round(std::clamp(value.x, 0.0f, 1.0f) * 255));
            output.write(reinterpret_cast<const char*>(&pixel), 1);
        }
        Expect(output.good(), "Cannot write GTAO visibility capture");
    }

    void TestTiltedPlanes()
    {
        Fixture gpu(257, 193); gpu.Initialize();
        gpu.camera.projectionMatrix = glm::perspectiveRH_ZO(glm::radians(12.0f), float(gpu.Width)/gpu.Height, 0.1f, 100.0f);
        gpu.camera.inverseProjectionMatrix = glm::inverse(gpu.camera.projectionMatrix);
        gpu.parameters.radiusMeters = 0.25f;
        // 固定两切片以放大正负角度积分误差，避免高档位误差小于 FP16 量化。
        gpu.parameters.sliceCount = 2;
        for (float degrees : {0.0f, 30.0f, 60.0f, 75.0f})
        {
            gpu.Plane();
            const float angle = glm::radians(degrees);
            const glm::vec3 n(std::sin(angle), 0, std::cos(angle));
            for (uint32_t i = 0; i < gpu.Count; ++i)
            {
                const glm::vec3 ray = glm::vec3(gpu.position[i]) / gpu.position[i].w;
                const float depth = -2.0f * n.z / glm::dot(n, ray);
                gpu.position[i] = glm::vec4(ray * depth, depth);
                gpu.normal[i] = glm::vec4(n, 0);
            }
            gpu.Frame();
            const auto raw = gpu.Read(Raw), filtered = gpu.Read(Result);
            double sum = 0, filteredSum = 0, variance = 0;
            uint32_t count = 0, overshoots = 0;
            for (uint32_t y = 24; y + 24 < gpu.Height; ++y)
                for (uint32_t x = 24; x + 24 < gpu.Width; ++x)
                {
                    const auto i = y * gpu.Width + x;
                    Expect(std::isfinite(raw[i].x) && std::isfinite(filtered[i].x), "Tilted plane produced nonfinite AO");
                    sum += raw[i].x; filteredSum += filtered[i].x;
                    variance += (1.0 - filtered[i].x) * (1.0 - filtered[i].x);
                    overshoots += raw[i].x > 1.0f; ++count;
                }
            std::cout << "unoccluded tilt=" << degrees << " rawMean=" << sum/count
                << " filteredMean=" << filteredSum/count << " rmse=" << std::sqrt(variance/count)
                << " rawOvershoots=" << overshoots << '\n';
            Expect(sum/count > 0.99 && sum/count < 1.01, "Unoccluded tilted plane has biased raw visibility");
            Expect(filteredSum/count > 0.99 && std::sqrt(variance/count) < 0.015, "Unoccluded tilted plane retained dark noise");
            if (degrees >= 60) Expect(overshoots > 0, "Raw GTAO clipped the positive angular-estimator error before denoising");
        }
        std::cout << "independent unoccluded tilted-plane reference: PASS\n";
    }

    void TestSpatialQuality()
    {
        Fixture gpu(257, 193); gpu.Initialize(); gpu.Plane();
        // 两个真实相交的平面，包含连续接触阴影、斜视深度和法线边界。
        for (uint32_t i = 0; i < gpu.Count; ++i)
        {
            const glm::vec3 ray = glm::vec3(gpu.position[i]) / gpu.position[i].w;
            const float floorDepth = ray.y < 0.0f ? -0.30f / ray.y : 100.0f;
            const float depth = std::min(2.0f, floorDepth);
            gpu.position[i] = glm::vec4(ray * depth, depth);
            gpu.normal[i] = floorDepth < 2.0f ? glm::vec4(0, 1, 0, 0) : glm::vec4(0, 0, 1, 0);
        }
        gpu.Frame(); const auto filtered = gpu.Read(Result);
        SaveVisibility("contact-raw.pgm", gpu, gpu.Read(Raw));
        SaveVisibility("contact-denoised.pgm", gpu, filtered);
        gpu.parameters.sliceCount = 32; gpu.parameters.stepsPerSide = 32;
        gpu.Frame(); const auto reference = gpu.Read(Result);
        SaveVisibility("contact-reference.pgm", gpu, reference);
        double squaredError = 0, squaredNoise = 0, meanError = 0;
        uint32_t samples = 0;
        for (uint32_t y = 8; y + 8 < gpu.Height; ++y)
            for (uint32_t x = 8; x + 8 < gpu.Width; ++x)
            {
                const uint32_t i = y * gpu.Width + x;
                if (reference[i].x > 0.98f || gpu.normal[i] != gpu.normal[i - gpu.Width]
                    || gpu.normal[i] != gpu.normal[i + gpu.Width]) continue;
                const double error = filtered[i].x - reference[i].x;
                const double neighbours = ((filtered[i-1].x-reference[i-1].x)
                    + (filtered[i+1].x-reference[i+1].x)
                    + (filtered[i-gpu.Width].x-reference[i-gpu.Width].x)
                    + (filtered[i+gpu.Width].x-reference[i+gpu.Width].x)) * 0.25;
                squaredError += error * error;
                squaredNoise += (error - neighbours) * (error - neighbours);
                meanError += error; ++samples;
            }
        Expect(samples > 1000, "Contact quality fixture has no useful AO region");
        std::cout << "contact quality: samples=" << samples << " rmse=" << std::sqrt(squaredError/samples)
            << " spatialNoise=" << std::sqrt(squaredNoise/samples) << " bias=" << meanError/samples << '\n';
        // 沿接触线减去每行均值，隔离颗粒与正常的 AO 渐变；不靠减弱 AO 通过验收。
        // 排除屏幕边界：参考解在边界也因屏外遮挡缺失而变化，不能将其算成噪声。
        // 此处墙深度为 2m，投影搜索半径约 90px，另留 3px 的降噪 halo。
        const uint32_t noiseMargin = uint32_t(std::ceil(gpu.parameters.radiusMeters
            * gpu.camera.projectionMatrix[0][0] * gpu.Width * 0.5f / 2.0f + 1.3f)) + 3;
        Expect(2 * noiseMargin + 32 < gpu.Width, "Noise ROI does not contain enough fully supported pixels");
        double rowVariance = 0;
        for (uint32_t y = 90; y < 145; ++y)
        {
            double sum = 0, sumSquared = 0;
            for (uint32_t x = noiseMargin; x + noiseMargin < gpu.Width; ++x)
            {
                const double value = filtered[y * gpu.Width + x].x;
                sum += value; sumSquared += value * value;
            }
            const double count = gpu.Width - 2 * noiseMargin;
            rowVariance += std::max(0.0, sumSquared/count - (sum/count)*(sum/count));
        }
        const double rowNoise = std::sqrt(rowVariance / 55);
        std::cout << "contact wall row noise=" << rowNoise << '\n';
        Expect(rowNoise < 0.0065, "Contact shadow retained clustered spatial noise");
        Expect(std::sqrt(squaredError/samples) < 0.125 && std::abs(meanError/samples) < 0.085,
            "Denoise weakened contact occlusion relative to the high-sample reference");
    }

    void TestAnalyticContact()
    {
        Fixture gpu(321, 241); gpu.Initialize();
        gpu.camera.projectionMatrix = glm::perspectiveRH_ZO(glm::radians(60.0f), float(gpu.Width)/gpu.Height, 0.1f, 100.0f);
        gpu.camera.inverseProjectionMatrix = glm::inverse(gpu.camera.projectionMatrix);
        gpu.Plane();
        // 独立几何基准：有限硬半径内，一个无限平面遮挡另一平面的余弦半球。
        // 投影到单位圆盘后，遮挡是圆弓面积；不复用 GTAO 的切片或 horizon 公式。
        gpu.parameters.falloffFraction = 0.001f;
        for (uint32_t i = 0; i < gpu.Count; ++i)
        {
            const glm::vec3 ray = glm::vec3(gpu.position[i]) / gpu.position[i].w;
            const float floorDepth = ray.y < 0 ? -0.30f/ray.y : 100.0f;
            const float depth = std::min(2.0f, floorDepth);
            gpu.position[i] = glm::vec4(ray * depth, depth);
            gpu.normal[i] = floorDepth < 2 ? glm::vec4(0,1,0,0) : glm::vec4(0,0,1,0);
        }
        gpu.Frame(); const auto production = gpu.Read(Result);
        gpu.parameters.sliceCount = 32; gpu.parameters.stepsPerSide = 32;
        gpu.Frame(); const auto converged = gpu.Read(Result);
        double error = 0, appliedError = 0, convergedError = 0, nearContact = 0;
        uint32_t count = 0, nearCount = 0;
        for (uint32_t y = 8; y + 8 < gpu.Height; ++y)
            for (uint32_t x = 80; x + 80 < gpu.Width; ++x)
            {
                const uint32_t i = y * gpu.Width + x;
                const double gap = gpu.position[i].y + 0.30;
                if (gpu.normal[i].z != 1 || gap < 0.025 || gap > 0.45) continue;
                const double s = std::clamp(gap / gpu.parameters.radiusMeters, 0.0, 1.0);
                const double expected = 1.0 - (std::acos(s) - s * std::sqrt(1-s*s)) / 3.141592653589793;
                error += std::pow(production[i].x - expected, 2);
                // 默认不透明材质的 Deferred 使用 AO^2；不把低预算 Raw 误当最终合成。
                appliedError += std::pow(production[i].x * production[i].x - expected, 2);
                convergedError += std::pow(converged[i].x - expected, 2); ++count;
                if (gap < 0.07) { nearContact += production[i].x; ++nearCount; }
            }
        Expect(count > 1000 && nearCount > 100, "Analytic contact reference lacks samples");
        std::cout << "analytic finite-radius contact: productionRMSE=" << std::sqrt(error/count)
            << " appliedRMSE=" << std::sqrt(appliedError/count)
            << " convergedRMSE=" << std::sqrt(convergedError/count) << " nearVisibility=" << nearContact/nearCount << '\n';
        Expect(std::sqrt(appliedError/count) < 0.10 && std::sqrt(convergedError/count) < 0.045,
            "GTAO disagrees with independent cosine-weighted finite-radius geometry");
        Expect(nearContact/nearCount > 0.4 && nearContact/nearCount < 0.7,
            "Smoothing removed or over-darkened the contact shadow");
    }

    void TestFusedDenoise()
    {
        for (const auto dimensions : {glm::uvec2(1,1), glm::uvec2(9,7), glm::uvec2(33,25)})
        {
            Fixture gpu(dimensions.x, dimensions.y); gpu.Initialize(); gpu.Plane();
            for (uint32_t i=0; i<gpu.Count; ++i)
            {
                const uint32_t x=i%gpu.Width, y=i/gpu.Width;
                gpu.normal[i]=glm::vec4(glm::normalize(glm::vec3(0.45f*std::sin(float(x)), 0.35f*std::cos(float(y)), 1)),0);
                if (x>gpu.Width/2 && y>gpu.Height/2) gpu.material[i].z=8;
                if (x==gpu.Width-1 && y==gpu.Height-1 && gpu.Count>1) gpu.position[i]=glm::vec4(0);
            }
            gpu.Frame(); const auto packedEdges=gpu.Read(Edges);
            for (uint32_t i=0; i<gpu.Count; ++i)
                gpu.raw[i]=glm::vec4(0.6f+float((i*73)%101)/100.0f, float((i*37)%101)/100.0f,0,0);
            const auto actual=gpu.Filter();
            auto index=[&](int x,int y){return uint32_t(std::clamp(y,0,int(gpu.Height)-1))*gpu.Width+uint32_t(std::clamp(x,0,int(gpu.Width)-1));};
            auto valid=[&](uint32_t i){return gpu.position[i].w>0;};
            auto compatible=[&](uint32_t a,uint32_t b)
            {
                if (!valid(a)||!valid(b)||(gpu.material[a].z==8)!=(gpu.material[b].z==8)) return 0.0f;
                float t=std::clamp(glm::dot(glm::normalize(glm::vec3(gpu.normal[a])),glm::normalize(glm::vec3(gpu.normal[b])))/0.25f,0.0f,1.0f);
                return t*t*(3-2*t);
            };
            std::vector<glm::vec4> edges(gpu.Count);
            std::vector<glm::vec2> values(gpu.Count), next(gpu.Count);
            for (uint32_t i=0;i<gpu.Count;++i)
            {
                int x=int(i%gpu.Width), y=int(i/gpu.Width); uint32_t bits=uint32_t(std::round(packedEdges[i].x));
                edges[i]=glm::vec4((bits>>6)&3,(bits>>4)&3,(bits>>2)&3,bits&3)/3.0f;
                edges[i]*=glm::vec4(compatible(i,index(x-1,y)),compatible(i,index(x+1,y)),compatible(i,index(x,y-1)),compatible(i,index(x,y+1)));
                values[i]=valid(i)?glm::vec2(glm::unpackHalf1x16(glm::packHalf1x16(gpu.raw[i].x)),glm::unpackHalf1x16(glm::packHalf1x16(gpu.raw[i].y))):glm::vec2(1);
            }
            // 标量全图三次执行作为融合/halo/barrier 的独立调度基准，不复用 GPU tile。
            for (int pass=0;pass<3;++pass)
            {
                for (uint32_t i=0;i<gpu.Count;++i)
                {
                    if (!valid(i)) {next[i]=glm::vec2(1);continue;}
                    int x=int(i%gpu.Width),y=int(i/gpu.Width);
                    auto l=index(x-1,y),r=index(x+1,y),t=index(x,y-1),b=index(x,y+1);
                    auto e=edges[i]*glm::vec4(edges[l].y,edges[r].x,edges[t].w,edges[b].z);
                    glm::vec4 d=0.425f*glm::vec4(e.x*edges[l].z+e.z*edges[t].x,e.y*edges[r].z+e.z*edges[t].y,
                        e.x*edges[l].w+e.w*edges[b].x,e.y*edges[r].w+e.w*edges[b].y);
                    const float center=pass==2?1.2f:0.24f;
                    next[i]=(values[i]*center+values[l]*e.x+values[r]*e.y+values[t]*e.z+values[b]*e.w
                        +values[index(x-1,y-1)]*d.x+values[index(x+1,y-1)]*d.y
                        +values[index(x-1,y+1)]*d.z+values[index(x+1,y+1)]*d.w)
                        /(center+e.x+e.y+e.z+e.w+d.x+d.y+d.z+d.w);
                }
                values.swap(next);
            }
            for (uint32_t i=0;i<gpu.Count;++i)
                for (int channel=0;channel<2;++channel)
                    Expect(std::abs(actual[i][channel]-std::clamp(values[i][channel],0.0f,1.0f))<0.001f,
                        "Fused denoise differs from independent full-image passes at a tile/image boundary");
        }
        std::cout << "fused denoise versus three full-image passes, odd sizes and dual channels: PASS\n";
    }

    void TestDistantContact()
    {
        Fixture gpu(1707, 960, true);
        gpu.Initialize();
        gpu.camera.projectionMatrix = glm::perspectiveRH_ZO(glm::radians(45.0f), float(gpu.Width) / gpu.Height, 0.1f, 1000.0f);
        gpu.camera.inverseProjectionMatrix = glm::inverse(gpu.camera.projectionMatrix);
        gpu.camera.cameraParams = glm::vec4(0.1f, 1000.0f, 45.0f, float(gpu.Width) / gpu.Height);
        const glm::vec3 floorNormal = glm::normalize(glm::vec3(0.0f, 1.0f, 0.65f));
        bool passed = true;
        for (float wallDepth : {200.0f, 350.0f})
        {
            gpu.Plane(wallDepth);
            const float floorOffset = glm::dot(floorNormal, glm::vec3(0.0f, -6.0f, -wallDepth));
            for (uint32_t i = 0; i < gpu.Count; ++i)
            {
                const glm::vec3 ray = glm::vec3(gpu.position[i]) / wallDepth;
                const float depth = floorOffset / glm::dot(floorNormal, ray);
                if (depth <= 0.0f || depth >= wallDepth) continue;
                gpu.position[i] = glm::vec4(ray * depth, depth);
                gpu.normal[i] = glm::vec4(floorNormal, 0.0f);
            }
            gpu.Frame();
            const auto filtered = gpu.Read(Result);
            double contactSum = 0.0;
            uint32_t contactCount = 0;
            for (uint32_t y = gpu.Height / 2; y < gpu.Height / 2 + 60; ++y)
                for (uint32_t x = gpu.Width / 2 - 160; x < gpu.Width / 2 + 160; ++x)
                {
                    const auto i = y * gpu.Width + x;
                    if (gpu.normal[i].z != 1.0f) continue;
                    const float gap = glm::dot(floorNormal, glm::vec3(gpu.position[i])) - floorOffset;
                    const float visibility = filtered[i].x;
                    if (gap > 4.0f)
                        Expect(visibility > 0.99f, "Distant GTAO darkened a wall beyond the world radius");
                    if (gap < 0.7f)
                    {
                        contactSum += visibility;
                        ++contactCount;
                    }
                }
            Expect(contactCount >= 640, "Distant contact fixture has too few receiver pixels");
            const double mean = contactSum / contactCount;
            std::cout << "half-resolution distant wall depth=" << wallDepth
                << "m contactVisibility=" << mean << " pixels=" << contactCount << '\n';
            passed = passed && mean < 0.975;
        }
        Expect(passed, "Distant contact was lost during half-resolution GTAO");
    }

    void TestGrassGroundContact()
    {
        // 俯视平面中心露土。只切换邻居材质，在同一份深度上隔离草叶接触项。
        Fixture gpu(97, 97, true);
        gpu.Initialize();
        gpu.camera.viewMatrix = glm::rotate(glm::mat4(1), glm::radians(90.f), glm::vec3(1,0,0));
        gpu.camera.inverseViewMatrix = glm::inverse(gpu.camera.viewMatrix);
        const auto contact = [&](float height, float occluder, glm::vec4 receiver, float range = 2.f)
        {
            gpu.Plane(range);
            for (uint32_t i = 0; i < gpu.Count; ++i)
            {
                const int x = int(i % gpu.Width) - 48, y = int(i / gpu.Width) - 48;
                const bool blade = x*x + y*y > 4;
                const float depth = range - (blade ? height : 0.f);
                const glm::vec3 view = glm::vec3(gpu.position[i]) * (depth / range);
                gpu.position[i] = glm::vec4(glm::mat3(gpu.camera.inverseViewMatrix) * view, depth);
                gpu.normal[i] = glm::vec4(0,1,0,0);
                gpu.material[i] = blade ? glm::vec4(0,1,occluder,0) : receiver;
            }
            gpu.Frame();
            return gpu.Read(Raw)[gpu.SearchWidth * (gpu.SearchHeight / 2) + gpu.SearchWidth / 2].x;
        };
        const glm::vec4 terrain(0.9f,1,1,-1024), soil(0,1,1.125f,0), metal(1,1,1,0);
        const float plain = contact(.018f, 1, terrain);
        const float nearGrass = contact(.018f, 8, terrain);
        Expect(nearGrass < plain - .1f && nearGrass > 0.f, "Grass contact missing on terrain");
        Expect(contact(.018f, 8, soil) == nearGrass, "PBR ground does not match terrain");
        Expect(contact(.018f, 8, metal) == plain, "Ground contact leaked onto metal");
        for (float height : {-.02f, 0.f, .35f})
            Expect(contact(height, 8, soil) == contact(height, 1, soil), "Detached grass darkened the ground");
        Expect(contact(.018f, 8, soil, 14.f) == contact(.018f, 1, soil, 14.f), "Far contact did not fade out");
        std::cout << "Grass ground contact GPU PASS base=" << plain << " contact=" << nearGrass << '\n';
    }

    void TestGrassOcclusionProjection()
    {
        Fixture gpu; gpu.Initialize();
        const uint32_t Width=gpu.Width,Height=gpu.Height,Count=gpu.Count;
        constexpr auto texture=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        gpu.CreatePipeline(3,"../../Source/Tests/Shaders/GTAOGrassOcclusionContractcomp.spv",
            {texture,texture,texture,texture,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},4);
        auto set=gpu.Allocate(gpu.pipelines[3].setLayout);
        gpu.BindImage(set,0,Position);gpu.BindImage(set,1,Material);gpu.BindImage(set,2,Normal);
        gpu.BindImage(set,3,Depth);gpu.BindImage(set,4,Raw,true);
        gpu.camera.viewMatrix=glm::mat4(1);
        gpu.camera.projectionMatrix=glm::perspectiveRH_ZO(glm::radians(60.0f),float(Width)/Height,0.1f,100.0f);
        gpu.camera.inverseProjectionMatrix=glm::inverse(gpu.camera.projectionMatrix);
        gpu.position.assign(Count,glm::vec4(0));gpu.material.assign(Count,glm::vec4(0,0,8,0));
        gpu.normal.assign(Count,glm::vec4(0,0,1,0));
        const uint32_t center=(Height/2)*Width+Width/2;
        auto dispatch=[&](uint32_t mode) {
            // Generate the real GTAO R32 depth input; the dedicated fixture only tests AO.
            gpu.Frame(); gpu.Begin();
            const VkDescriptorSet sets[]={gpu.cameraSet,set};const auto& pipeline=gpu.pipelines[3];
            vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.pipeline);
            vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.layout,0,2,sets,0,nullptr);
            vkCmdPushConstants(gpu.command,pipeline.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,4,&mode);
            vkCmdDispatch(gpu.command,(Width+7)/8,(Height+7)/8,1);gpu.Barrier();gpu.Submit();return gpu.Read(Raw);
        };
        auto open=dispatch(0);Expect(open[center].x==1 && open[center].y==1,"Empty screen must leave both hemispheres open");
        for(uint32_t y=0;y<Height;++y) for(uint32_t x=0;x<Width;++x) {
            const float depth=0.8f;
            const float nx=(float(x)+0.5f)/Width*2-1,ny=1-(float(y)+0.5f)/Height*2;
            gpu.position[y*Width+x]=glm::vec4(nx*depth/gpu.camera.projectionMatrix[0][0],ny*depth/gpu.camera.projectionMatrix[1][1],-depth,depth);
            gpu.material[y*Width+x].z=1;
        }
        auto blocked=dispatch(0);
        Expect(blocked[center].x<0.98f,"Screen occluder must reduce front hemisphere visibility");
        Expect(blocked[center].y>blocked[center].x,"Front and back occlusion must stay independent");
        std::cout<<"Grass AO open="<<open[center].x<<","<<open[center].y<<" blocked="<<blocked[center].x<<","<<blocked[center].y<<'\n';
        for(auto& m:gpu.material) m.z=8;
        auto thin=dispatch(0);Expect(thin[center].x>=blocked[center].x,"Thin grass must not occlude more than opaque geometry");
        for(float depth:{0.61f,0.73f,0.87f,1.0f,1.19f,1.37f,2.1f})
        {
            for(uint32_t y=0;y<Height;++y) for(uint32_t x=0;x<Width;++x)
            {
                float nx=(float(x)+0.5f)/Width*2-1,ny=1-(float(y)+0.5f)/Height*2;
                gpu.position[y*Width+x]=glm::vec4(nx*depth/gpu.camera.projectionMatrix[0][0],ny*depth/gpu.camera.projectionMatrix[1][1],-depth,depth);
            }
            auto ray=dispatch(11)[center];
            if(depth==1.0f || depth>2.0f) Expect(ray.x==0 && ray.y==0,"Grass AO self surface / out-of-range surface falsely blocks");
            else if(depth<1.0f) Expect(ray.x>0.2f && ray.y==0,"Thin foreground missed / blocks reverse hemisphere");
            else Expect(ray.y>0.2f && ray.x==0,"Thin background missed / blocks reverse hemisphere");
        }
        std::cout<<"Grass AO segment crossings, finite thickness, receiver rejection, range: PASS\n";
    }

    std::vector<uint8_t> ReadCapturedBlob(const std::filesystem::path& directory, const nlohmann::json& entry)
    {
        const auto filename = std::filesystem::path(entry.at("file").get<std::string>());
        Expect(filename == filename.filename(), "Captured blob must be local to its bundle");
        std::ifstream input(directory / filename, std::ios::binary | std::ios::ate);
        Expect(input.is_open(), "Cannot open captured input blob");
        const size_t bytes = size_t(input.tellg());
        Expect(bytes == entry.at("bytes").get<size_t>(), "Captured input blob size differs from manifest");
        std::vector<uint8_t> data(bytes); input.seekg(0);
        input.read(reinterpret_cast<char*>(data.data()), std::streamsize(bytes));
        Expect(input.good(), "Cannot read captured input blob");
        return data;
    }

    void BenchmarkCapturedInput(const std::filesystem::path& directory)
    {
        using nlohmann::json;
        std::ifstream input(directory / "benchmark.json");
        Expect(input.is_open(), "Cannot open captured benchmark manifest");
        json bundle; input >> bundle;
        const auto& inputs = bundle.at("inputs");
        const auto& position = inputs.at("positionInput");
        Fixture gpu(position.at("width").get<uint32_t>(), position.at("height").get<uint32_t>(), true);
        const std::array<const char*, 3> surfaceNames{"positionInput", "normalInput", "materialInput"};
        for (size_t slot = 0; slot < surfaceNames.size(); ++slot)
        {
            const auto& surface = inputs.at(surfaceNames[slot]);
            const auto bytes = surface.at("componentBytes").get<uint32_t>();
            Expect(surface.at("width") == gpu.Width && surface.at("height") == gpu.Height &&
                surface.at("components") == 4 && (bytes == 2 || bytes == 4) && surface.at("mips").size() == 1,
                "Unsupported captured surface format or extent");
            gpu.halfSurfaceInputs[slot] = bytes == 2;
        }
        const auto& p = bundle.at("parameters");
        gpu.parameters.radiusMeters = p.at("radiusMeters").get<float>();
        gpu.parameters.falloffFraction = p.at("falloffFraction").get<float>();
        gpu.parameters.sampleDistributionPower = p.at("sampleDistributionPower").get<float>();
        gpu.parameters.depthMipSamplingOffset = p.at("depthMipSamplingOffset").get<float>();
        gpu.parameters.sliceCount = p.at("sliceCount").get<int32_t>();
        gpu.parameters.stepsPerSide = p.at("stepsPerSide").get<int32_t>();
        gpu.parameters.sourceMip = p.at("sourceMip").get<int32_t>();
        gpu.Initialize();
        const auto camera = ReadCapturedBlob(directory, bundle.at("camera"));
        Expect(camera.size() == sizeof(gpu.camera), "Captured camera ABI differs from the current renderer");
        std::memcpy(&gpu.camera, camera.data(), camera.size());
        Expect(gpu.camera.screenParams.x == float(gpu.Width) && gpu.camera.screenParams.y == float(gpu.Height),
            "Captured camera and texture extents differ");
        std::memcpy(gpu.buffers[0].mapped, camera.data(), camera.size());
        gpu.Begin();
        for (size_t slot = 0; slot < surfaceNames.size(); ++slot)
            gpu.UploadBytes(static_cast<ImageSlot>(slot), ReadCapturedBlob(directory, inputs.at(surfaceNames[slot]).at("mips").at(0)));
        gpu.Barrier(); gpu.Submit();
        const auto& depth = inputs.at("depthInput");
        Expect(depth.at("width") == gpu.Width && depth.at("height") == gpu.Height &&
            depth.at("components") == 1 && depth.at("componentBytes") == 4 &&
            depth.at("mips").size() == gpu.images[Depth].levels && p.at("mipCount") == gpu.parameters.mipCount,
            "Captured depth pyramid differs from current GTAO input layout");
        gpu.Begin();
        for (uint32_t mip = 0; mip < gpu.images[Depth].levels; ++mip)
            gpu.UploadBytes(Depth, ReadCapturedBlob(directory, depth.at("mips").at(mip)), mip);
        gpu.Barrier(); gpu.Submit();
        gpu.Begin(); gpu.Dispatch(1, gpu.mainSet); gpu.Submit();
        const auto& references = bundle.at("references");
        const auto raw = ReadCapturedBlob(directory, references.at("rawOutput").at("mips").at(0));
        const auto edges = ReadCapturedBlob(directory, references.at("edgeOutput").at("mips").at(0));
        Expect(std::any_of(raw.begin(), raw.end(), [](uint8_t byte) { return byte != 0; }), "Captured Raw reference is blank");
        Expect(gpu.Download(Raw) == raw, "Standalone GTAO Raw differs from captured dispatch");
        Expect(gpu.Download(Edges) == edges, "Standalone GTAO Edge differs from captured dispatch");
        std::cout << "[GTAOCapturedInput] Exact Raw=" << raw.size() << " Edge=" << edges.size()
            << " sourceFormats=" << position.at("format") << ',' << inputs.at("normalInput").at("format")
            << ',' << inputs.at("materialInput").at("format") << '\n';
        const char* replacement = std::getenv("FORESTENGINE_GTAO_BENCHMARK_MAIN_SHADER");
        if (replacement && *replacement) gpu.ReplaceMainShader(replacement);

        constexpr uint32_t runs = 64;
        VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        query.queryType = VK_QUERY_TYPE_TIMESTAMP; query.queryCount = 2 * runs + 1;
        Require(vkCreateQueryPool(gpu.device, &query, nullptr, &gpu.timestamps), "create captured benchmark timestamp pool");
        VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(gpu.physical, &properties);
        Expect(properties.limits.timestampComputeAndGraphics, "Compute timestamps unavailable");
        gpu.Begin(); vkCmdResetQueryPool(gpu.command, gpu.timestamps, 0, query.queryCount);
        vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 0);
        for (uint32_t run = 0; run < runs; ++run)
        {
            gpu.Dispatch(1, gpu.mainSet);
            vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 2 * run + 1);
            gpu.Dispatch(2, gpu.denoiseSet);
            vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 2 * run + 2);
        }
        gpu.Submit();
        std::array<uint64_t, 2 * runs + 1> times{};
        Require(vkGetQueryPoolResults(gpu.device, gpu.timestamps, 0, query.queryCount, sizeof(times),
            times.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "read captured benchmark timestamps");
        std::vector<double> main, denoise;
        for (uint32_t run = 16; run < runs; ++run)
        {
            main.push_back((times[2 * run + 1] - times[2 * run]) * properties.limits.timestampPeriod / 1e6);
            denoise.push_back((times[2 * run + 2] - times[2 * run + 1]) * properties.limits.timestampPeriod / 1e6);
        }
        std::sort(main.begin(), main.end()); std::sort(denoise.begin(), denoise.end());
        json report{{"capturedEvent", bundle.at("event")}, {"width", gpu.Width}, {"height", gpu.Height},
            {"inputReferenceExact", true}, {"rawBytes", raw.size()}, {"edgeBytes", edges.size()},
            {"warmSamples", main.size()}, {"mainMedianMs", main[main.size() / 2]},
            {"denoiseMedianMs", denoise[denoise.size() / 2]}, {"parameters", p},
            {"mainShaderOverride", replacement ? replacement : ""},
            {"scope", "Fixed real captured inputs, original texture formats, one queue, warm dispatch plus test ordering; not native frame timing"}};
        std::cout << "[GTAOCapturedBenchmark] " << report.dump() << '\n';
        if (const char* filename = std::getenv("FORESTENGINE_GTAO_BENCHMARK_OUTPUT"))
        {
            std::ofstream output(filename); output << report.dump(2) << '\n';
            Expect(output.good(), "Cannot write captured benchmark report");
        }
    }

    void BenchmarkPasses()
    {
        if (!std::getenv("FORESTENGINE_GTAO_BENCHMARK")) return;
        if (const char* directory = std::getenv("FORESTENGINE_GTAO_BENCHMARK_INPUT"))
        {
            BenchmarkCapturedInput(directory);
            return;
        }
        Fixture gpu(1920, 1080, true); gpu.Initialize(); gpu.Plane();
        for (uint32_t y = 0; y < gpu.Height; ++y)
            for (uint32_t x = gpu.Width / 2; x < gpu.Width; ++x) gpu.position[y * gpu.Width + x] *= 0.9f;
        gpu.Frame();
        constexpr uint32_t runs = 64;
        VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        query.queryType = VK_QUERY_TYPE_TIMESTAMP; query.queryCount = 3 * runs + 1;
        Require(vkCreateQueryPool(gpu.device, &query, nullptr, &gpu.timestamps), "create timestamp pool");
        VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(gpu.physical, &properties);
        Expect(properties.limits.timestampComputeAndGraphics, "Compute timestamps unavailable");
        gpu.Begin(); vkCmdResetQueryPool(gpu.command, gpu.timestamps, 0, query.queryCount);
        vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 0);
        for (uint32_t run = 0; run < runs; ++run)
        {
            for (uint32_t mip = 0; mip < gpu.images[Depth].levels; ++mip)
            {
                gpu.parameters.sourceMip = int32_t(mip)-1;
                gpu.Dispatch(0, gpu.depthSets[mip], mip);
            }
            vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 3 * run + 1);
            gpu.Dispatch(1, gpu.mainSet);
            vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 3 * run + 2);
            gpu.Dispatch(2, gpu.denoiseSet);
            vkCmdWriteTimestamp(gpu.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu.timestamps, 3 * run + 3);
        }
        gpu.Submit();
        std::array<uint64_t, 3 * runs + 1> times{};
        Require(vkGetQueryPoolResults(gpu.device, gpu.timestamps, 0, query.queryCount, sizeof(times),
            times.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "read timestamps");
        std::vector<double> depth, main, denoise;
        for (uint32_t run = 16; run < runs; ++run)
        {
            depth.push_back((times[3*run+1]-times[3*run]) * properties.limits.timestampPeriod / 1e6);
            main.push_back((times[3*run+2]-times[3*run+1]) * properties.limits.timestampPeriod / 1e6);
            denoise.push_back((times[3*run+3]-times[3*run+2]) * properties.limits.timestampPeriod / 1e6);
        }
        std::sort(depth.begin(), depth.end()); std::sort(main.begin(), main.end()); std::sort(denoise.begin(), denoise.end());
        std::cout << "1920x1080 half-resolution GPU median (48 warm samples): depth=" << depth[depth.size()/2]
            << " ms main=" << main[main.size()/2]
            << " ms denoise=" << denoise[denoise.size()/2] << " ms\n";
    }
}

bool TestGTAOGpuContract()
{
    try
    {
        validationErrors = 0;
        {
            constexpr uint32_t Width = 17, Height = 13, Count = Width * Height;
            Fixture gpu; gpu.Initialize(); gpu.Plane(); gpu.Frame();
            const auto flat = gpu.Read(Result);
            for (const auto& v : flat) Expect(std::isfinite(v.x) && v.x > 0.96f && v.x <= 1.0f && v.x == v.y,"Unoccluded plane darkened or channels differ");
            for (uint32_t mip = 0; mip < 5; ++mip)
                for (const auto& v : gpu.Read(Depth,mip)) Expect(std::abs(v.x-2.0f)<1e-5f,"Depth prefilter lost constant depth or odd tail");
            std::cout << "plane visibility and all five odd depth mips: PASS\n";
            // A closer wall must occlude its neighbour, while removing it restores white immediately.
            for (uint32_t y=0;y<Height;++y) for (uint32_t x=Width/2+1;x<Width;++x)
                gpu.position[y*Width+x] *= 0.9f;
            gpu.Frame(); const auto contact = gpu.Read(Raw);
            const uint32_t center = (Height/2)*Width+Width/2;
            std::cout << "contact visibility=" << contact[center].x << " flat=" << flat[center].x << '\n';
            Expect(contact[center].x < flat[center].x - 0.05f,"Nearby wall produced no GTAO contact shadow");
            const auto stable = gpu.Read(Result); gpu.Frame(); const auto repeated = gpu.Read(Result);
            for (uint32_t i=0;i<Count;++i) Expect(stable[i]==repeated[i],"Static GTAO changed between identical frames");
            gpu.Plane(); gpu.Frame(); Expect(gpu.Read(Result)[center].x>0.96f,"Removed occluder retained stale AO");
            // Single valid texel in the last odd row/column must survive reduction.
            gpu.position.assign(Count,glm::vec4(0)); gpu.position.back()=glm::vec4(0,0,-2,2); gpu.Frame();
            Expect(std::abs(gpu.Read(Depth,4)[0].x-2.0f)<1e-5f,"Odd border texel was dropped by depth reduction");
            for (const auto& v : gpu.Read(Result)) Expect(std::isfinite(v.x)&&v.x>=0&&v.x<=1,"Invalid background output");
            gpu.position.assign(Count,glm::vec4(0)); gpu.Frame();
            for (const auto& v : gpu.Read(Result)) Expect(v.x==1 && v.y==1,"Background is not unoccluded");
            std::cout << "contact, stable frames, removal, odd-tail and background: PASS\n";
            // The filter may smooth noise within a surface, but may not cross a depth cliff.
            gpu.Plane(); for (uint32_t y=0;y<Height;++y) for (uint32_t x=Width/2+1;x<Width;++x) gpu.position[y*Width+x]*=0.5f;
            gpu.Frame(); for (uint32_t i=0;i<Count;++i) gpu.raw[i]=glm::vec4(i%Width<=Width/2?0.2f:0.9f);
            const auto filtered = gpu.Filter();
            Expect(std::abs(filtered[center].x-0.2f)<0.01f && std::abs(filtered[center+1].x-0.9f)<0.01f,"Denoise crossed a depth edge");
            // Grass front/back meanings stay independent and do not mix with opaque material.
            gpu.Plane(); gpu.material.assign(Count,glm::vec4(0,1,8,0)); gpu.Frame();
            gpu.raw.assign(Count,glm::vec4(0.2f,0.8f,0,0));
            const auto dual = gpu.Filter(); Expect(std::abs(dual[center].x-0.2f)<0.001f && std::abs(dual[center].y-0.8f)<0.001f,"Dual AO channels were merged");
            // 同深度下也必须保留普通/草地语义和硬法线边界。
            gpu.Plane();
            for (uint32_t y=0;y<Height;++y) for (uint32_t x=Width/2+1;x<Width;++x)
                gpu.material[y*Width+x].z = 8;
            gpu.Frame();
            for (uint32_t i=0;i<Count;++i) gpu.raw[i] = i%Width<=Width/2 ? glm::vec4(0.2f) : glm::vec4(0.7f,0.9f,0,0);
            const auto materials = gpu.Filter();
            Expect(std::abs(materials[center].x-0.2f)<0.001f && std::abs(materials[center+1].y-0.9f)<0.001f,
                "Denoise mixed opaque and grass hemispheres");
            gpu.Plane();
            for (uint32_t y=0;y<Height;++y) for (uint32_t x=Width/2+1;x<Width;++x)
                gpu.normal[y*Width+x] = glm::vec4(0,1,0,0);
            gpu.Frame();
            for (uint32_t i=0;i<Count;++i) gpu.raw[i] = glm::vec4(i%Width<=Width/2 ? 0.2f : 0.9f);
            const auto normals = gpu.Filter();
            Expect(std::abs(normals[center].x-0.2f)<0.001f && std::abs(normals[center+1].x-0.9f)<0.001f,
                "Denoise crossed a hard normal edge");
            std::cout << "depth/normal/material edges and independent front/back channels: PASS\n";
        }
        BenchmarkPasses();
        TestGrassOcclusionProjection();
        TestGrassGroundContact();
        TestSpatialQuality();
        TestTiltedPlanes();
        TestAnalyticContact();
        TestFusedDenoise();
        TestDistantContact();
        Expect(validationErrors==0,"GTAO Vulkan validation errors");
        std::cout << "GTAO production GPU contract: PASS\n"; return true;
    }
    catch (const std::exception& error) { std::cerr << "GTAO GPU contract failed: " << error.what() << '\n'; return false; }
}

