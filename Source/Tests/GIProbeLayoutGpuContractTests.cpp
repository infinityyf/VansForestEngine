#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeLayout.h"
#include "../EngineCore/RenderCore/GICore/VansGIScrollingGrid.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeAtlasResidency.h"
#include <algorithm>
#include <limits>
#include <iomanip>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <map>
#include <set>
#include <glm/gtc/packing.hpp>
#include "../EngineCore/RenderCore/GICore/VansGIProbeWork.h"
#include "../../EngineAssets/Shaders/GI/GIProbeAtlasLayout.h"
#include "../../EngineAssets/Shaders/Common/TileLightLayout.h"
#include "../EngineCore/RenderCore/BRDFData/VansLight.h"
#include "../EngineCore/RenderCore/AtmosphereCore/VansAtmosphereTypes.h"
#include <stdexcept>

namespace
{
    using namespace VansGraphics;
    uint32_t validationErrors = 0;
    void BuildQuery(VansTriangleGeometryQuery& query, std::vector<VansGeometryTriangle> triangles)
    {
        std::string error;
        if (!query.Build(std::move(triangles), error)) throw std::runtime_error(error);
    }
    void Require(VkResult result, const char* operation)
    {
        if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
    }
    VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void*)
    {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        {
            ++validationErrors;
            std::cerr << "[GIProbeLayoutGPU validation] " << message->pMessage << '\n';
        }
        return VK_FALSE;
    }

    struct GPU
    {
        VkInstance instance = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        uint32_t queueFamily = 0;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkShaderModule shader = VK_NULL_HANDLE;
        VkCommandPool commands = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
        PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger = nullptr;
        std::array<VkBuffer, 12> buffers{};
        VkDeviceSize topologyBytes=0;
        uint32_t layoutBinding=0;
        std::array<VkDeviceMemory, 12> memories{};
        std::array<VkImage, 3> images{};
        std::array<VkDeviceMemory, 3> imageMemories{};
        std::array<VkImageView, 3> imageViews{};
        VkSampler sampler = VK_NULL_HANDLE;
        ~GPU()
        {
            if (device)
            {
                vkDeviceWaitIdle(device);
                if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
                if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
                if (shader) vkDestroyShaderModule(device, shader, nullptr);
                if (commands) vkDestroyCommandPool(device, commands, nullptr);
                if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
                if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
                if (sampler) vkDestroySampler(device, sampler, nullptr);
                for (size_t i = 0; i < images.size(); ++i)
                {
                    if (imageViews[i]) vkDestroyImageView(device, imageViews[i], nullptr);
                    if (images[i]) vkDestroyImage(device, images[i], nullptr);
                    if (imageMemories[i]) vkFreeMemory(device, imageMemories[i], nullptr);
                }
                for (size_t i = 0; i < buffers.size(); ++i)
                {
                    if (buffers[i]) vkDestroyBuffer(device, buffers[i], nullptr);
                    if (memories[i]) vkFreeMemory(device, memories[i], nullptr);
                }
                vkDestroyDevice(device, nullptr);
            }
            if (messenger && destroyMessenger) destroyMessenger(instance, messenger, nullptr);
            if (instance) vkDestroyInstance(instance, nullptr);
        }
        void Buffer(size_t slot, VkDeviceSize size, const void* data)
        {
            if(slot==11u)topologyBytes=size;
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = size; info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            Require(vkCreateBuffer(device, &info, nullptr, &buffers[slot]), "create buffer");
            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(device, buffers[slot], &requirements);
            VkPhysicalDeviceMemoryProperties properties;
            vkGetPhysicalDeviceMemoryProperties(physical, &properties);
            uint32_t type = ~0u;
            constexpr VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
                if ((requirements.memoryTypeBits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags)
                { type = i; break; }
            if (type == ~0u) throw std::runtime_error("Host-visible coherent memory unavailable");
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = type;
            Require(vkAllocateMemory(device, &allocation, nullptr, &memories[slot]), "allocate buffer memory");
            Require(vkBindBufferMemory(device, buffers[slot], memories[slot], 0), "bind buffer memory");
            void* mapped = nullptr;
            Require(vkMapMemory(device, memories[slot], 0, size, 0, &mapped), "map upload");
            if (data) std::memcpy(mapped, data, size); else std::memset(mapped, 0xff, size);
            vkUnmapMemory(device, memories[slot]);
        }
    };

    struct alignas(16) QueryResult
    {
        glm::uvec4 metadata;
        glm::vec4 minimumAndSpacing;
        std::array<uint32_t, 8> corners;
        std::array<glm::vec4, 8> positions;
        glm::vec4 samplePositionAndLeaf;
        std::array<float, 8> weights;
    };
    static_assert(sizeof(QueryResult) == 240);
    std::filesystem::path ShaderPath()
    {
        auto root = std::filesystem::current_path();
        const auto relative = std::filesystem::path("Source/Tests/Fixtures/GIProbe/GIProbeLayoutContractcomp.spv");
        for (;;)
        {
            if (std::filesystem::exists(root / relative)) return root / relative;
            if (std::filesystem::exists(root / "ForestEngine" / relative)) return root / "ForestEngine" / relative;
            if (root == root.root_path()) break;
            root = root.parent_path();
        }
        throw std::runtime_error("GI layout contract shader not found");
    }
    std::filesystem::path EngineShaderPath(const std::filesystem::path& relative)
    {
        const auto fixtureDirectory = ShaderPath().parent_path();
        return (fixtureDirectory / "../../../../EngineAssets/Shaders" / relative).lexically_normal();
    }
    void InitializeGPU(GPU& gpu)
    {
        if (!vulkan_library) vulkan_library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!vulkan_library || !LoadVulkanExportedFunction() || !LoadVulkanGlobalLevelFunctions())
            throw std::runtime_error("Vulkan loader unavailable");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Forest GI Layout GPU Contract"; app.apiVersion = VK_API_VERSION_1_2;
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extensions[] = {"VK_EXT_debug_utils", "VK_EXT_validation_features"};
        VkValidationFeatureEnableEXT sync = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
        validation.enabledValidationFeatureCount = 1; validation.pEnabledValidationFeatures = &sync;
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        debug.pfnUserCallback = Validation;
        VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance.pApplicationInfo = &app; instance.enabledLayerCount = 1; instance.ppEnabledLayerNames = &layer;
        instance.enabledExtensionCount = 2; instance.ppEnabledExtensionNames = extensions;
        validation.pNext = &debug; instance.pNext = &validation;
        Require(vkCreateInstance(&instance, nullptr, &gpu.instance), "create instance");
        if (!LoadVulkanInstanceLevelFunctions(gpu.instance)) throw std::runtime_error("Vulkan instance functions unavailable");
        auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(gpu.instance, "vkCreateDebugUtilsMessengerEXT"));
        gpu.destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(gpu.instance, "vkDestroyDebugUtilsMessengerEXT"));
        Require(createMessenger(gpu.instance, &debug, nullptr, &gpu.messenger), "create validation messenger");
        uint32_t count = 0;
        Require(vkEnumeratePhysicalDevices(gpu.instance, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count);
        Require(vkEnumeratePhysicalDevices(gpu.instance, &count, devices.data()), "read GPUs");
        if (devices.empty()) throw std::runtime_error("No Vulkan GPU");
        gpu.physical = devices.front();
        vkGetPhysicalDeviceQueueFamilyProperties(gpu.physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu.physical, &count, families.data());
        while (gpu.queueFamily < count && !(families[gpu.queueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++gpu.queueFamily;
        if (gpu.queueFamily == count) throw std::runtime_error("No compute queue");
        float priority = 1.0f;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = gpu.queueFamily; queue.queueCount = 1; queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        VkPhysicalDevice16BitStorageFeatures storage{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
        storage.storageBuffer16BitAccess = VK_TRUE;
        device.pNext = &storage;
        VkPhysicalDeviceFeatures features{}; features.shaderStorageImageExtendedFormats = VK_TRUE;
        device.pEnabledFeatures = &features;
        device.queueCreateInfoCount = 1; device.pQueueCreateInfos = &queue;
        Require(vkCreateDevice(gpu.physical, &device, nullptr, &gpu.device), "create device");
        if (!LoadVulkanDeviceLevelFunctions(gpu.device)) throw std::runtime_error("Vulkan device functions unavailable");
        vkGetDeviceQueue(gpu.device, gpu.queueFamily, 0, &gpu.queue);


    }
    void CreateCompute(GPU& gpu, VkDescriptorSet& set, const std::vector<VkDeviceSize>& sizes,
        const std::filesystem::path& shaderPath, uint32_t pushBytes,
        const std::vector<VkDescriptorImageInfo>& textures = {},
        const std::vector<uint32_t>& storageImages = {},
        uint32_t uniformBinding = ~0u, VkDeviceSize uniformBytes = sizeof(glm::vec4))
    {
        std::vector<VkDescriptorSetLayoutBinding> layoutBindings(sizes.size() + textures.size());
        for (size_t i = 0; i < sizes.size(); ++i)
            layoutBindings[i] = {uint32_t(i), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        if(gpu.topologyBytes)layoutBindings[gpu.layoutBinding].descriptorCount=GI_PROBE_LAYOUT_BUFFER_COUNT;
        for (uint32_t binding : storageImages)
            layoutBindings[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        for (size_t i = 0; i < textures.size(); ++i)
            layoutBindings[sizes.size() + i] = {uint32_t(sizes.size() + i), VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        if (uniformBinding != ~0u) layoutBindings.push_back({uniformBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setLayout.bindingCount = uint32_t(layoutBindings.size()); setLayout.pBindings = layoutBindings.data();
        Require(vkCreateDescriptorSetLayout(gpu.device, &setLayout, nullptr, &gpu.setLayout), "create descriptor layout");
        const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, uint32_t(sizes.size())+(gpu.topologyBytes?1u:0u)},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, std::max(1u,uint32_t(textures.size()))},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, std::max(1u,uint32_t(storageImages.size()))},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 1; pool.poolSizeCount = uniformBinding != ~0u ? 4u : (storageImages.empty() ? (textures.empty() ? 1u : 2u) : 3u); pool.pPoolSizes = poolSizes;
        Require(vkCreateDescriptorPool(gpu.device, &pool, nullptr, &gpu.pool), "create descriptor pool");
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = gpu.pool; allocation.descriptorSetCount = 1; allocation.pSetLayouts = &gpu.setLayout;

        Require(vkAllocateDescriptorSets(gpu.device, &allocation, &set), "allocate descriptor set");
        std::vector<VkDescriptorBufferInfo> bufferInfo(sizes.size());
        std::vector<VkWriteDescriptorSet> writes(sizes.size());
        std::vector<VkDescriptorImageInfo> storageInfo(storageImages.size());
        for (size_t i = 0; i < writes.size(); ++i)
        {
            const auto found = std::find(storageImages.begin(), storageImages.end(), uint32_t(i));
            if (found != storageImages.end())
            {
                size_t slot = size_t(found - storageImages.begin());
                storageInfo[slot] = {VK_NULL_HANDLE, gpu.imageViews[slot], VK_IMAGE_LAYOUT_GENERAL};
                writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                writes[i].dstSet = set; writes[i].dstBinding = uint32_t(i); writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[i].pImageInfo = &storageInfo[slot];
                continue;
            }
            bufferInfo[i] = {gpu.buffers[i], 0, sizes[i]};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set; writes[i].dstBinding = uint32_t(i); writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[i].pBufferInfo = &bufferInfo[i];
        }
        const VkDescriptorBufferInfo layoutInfos[]={{gpu.buffers[gpu.layoutBinding],0,sizes[gpu.layoutBinding]},
            {gpu.buffers[11],0,gpu.topologyBytes}};
        if(gpu.topologyBytes)
        {
            writes[gpu.layoutBinding].descriptorCount=GI_PROBE_LAYOUT_BUFFER_COUNT;
            writes[gpu.layoutBinding].pBufferInfo=layoutInfos;
        }
        for (size_t i = 0; i < textures.size(); ++i)
        {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = uint32_t(sizes.size() + i); write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &textures[i];
            writes.push_back(write);
        }
        VkDescriptorBufferInfo uniformInfo{gpu.buffers[8], 0, uniformBytes};
        if (uniformBinding != ~0u)
        {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = uniformBinding; write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &uniformInfo;
            writes.push_back(write);
        }
        vkUpdateDescriptorSets(gpu.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
        std::ifstream file(shaderPath, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error("Cannot read contract SPIR-V: " + shaderPath.string());
        const size_t byteCount = size_t(file.tellg());
        if (!byteCount || byteCount % 4) throw std::runtime_error("Invalid contract SPIR-V length");
        std::vector<uint32_t> code(byteCount / 4);
        file.seekg(0); file.read(reinterpret_cast<char*>(code.data()), byteCount);
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shader.codeSize = byteCount; shader.pCode = code.data();
        Require(vkCreateShaderModule(gpu.device, &shader, nullptr, &gpu.shader), "create shader module");
        VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0u, pushBytes};
        pipelineLayout.pushConstantRangeCount = pushBytes ? 1u : 0u;
        pipelineLayout.pPushConstantRanges = pushBytes ? &push : nullptr;
        pipelineLayout.setLayoutCount = 1; pipelineLayout.pSetLayouts = &gpu.setLayout;
        Require(vkCreatePipelineLayout(gpu.device, &pipelineLayout, nullptr, &gpu.pipelineLayout), "create pipeline layout");
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.layout = gpu.pipelineLayout; pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pipeline.stage.module = gpu.shader; pipeline.stage.pName = "main";
        Require(vkCreateComputePipelines(gpu.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &gpu.pipeline), "create compute pipeline");
    }
    std::vector<QueryResult> Dispatch(const VansGIProbeLayoutGPUData& packed, const std::vector<glm::vec4>& queries,
        std::vector<glm::uvec4>* writtenLayout=nullptr)
    {
        GPU gpu;
        InitializeGPU(gpu);
        const auto& packet=packed.state;
        gpu.Buffer(11,packed.topology.size()*16u,packed.topology.data());
        const std::array<VkDeviceSize, 3> sizes = {packet.size() * sizeof(glm::uvec4),
            queries.size() * sizeof(glm::vec4), queries.size() * sizeof(QueryResult)};
        gpu.Buffer(0, sizes[0], packet.data()); gpu.Buffer(1, sizes[1], queries.data()); gpu.Buffer(2, sizes[2], nullptr);
        VkDescriptorSet set;
        CreateCompute(gpu, set, std::vector<VkDeviceSize>(sizes.begin(), sizes.end()), ShaderPath(), 0u);
        VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        commands.queueFamilyIndex = gpu.queueFamily;
        Require(vkCreateCommandPool(gpu.device, &commands, nullptr, &gpu.commands), "create command pool");
        VkCommandBufferAllocateInfo commandAllocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandAllocation.commandPool = gpu.commands; commandAllocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; commandAllocation.commandBufferCount = 1;
        VkCommandBuffer command;
        Require(vkAllocateCommandBuffers(gpu.device, &commandAllocation, &command), "allocate command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        Require(vkBeginCommandBuffer(command, &begin), "begin commands");
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(command, uint32_t((queries.size() + 63u) / 64u), 1, 1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        Require(vkEndCommandBuffer(command), "end commands");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        Require(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE), "submit queries");
        Require(vkQueueWaitIdle(gpu.queue), "wait queries");
        void* mapped;
        Require(vkMapMemory(gpu.device, gpu.memories[2], 0, sizes[2], 0, &mapped), "map results");

        std::vector<QueryResult> result(queries.size());
        std::memcpy(result.data(), mapped, size_t(sizes[2]));
        vkUnmapMemory(gpu.device, gpu.memories[2]);
        if(writtenLayout)
        {
            Require(vkMapMemory(gpu.device,gpu.memories[0],0,sizes[0],0,&mapped),"map dependency layout");
            writtenLayout->resize(packet.size());std::memcpy(writtenLayout->data(),mapped,size_t(sizes[0]));
            vkUnmapMemory(gpu.device,gpu.memories[0]);
        }
        return result;
    }
    // 独立几何判定：直接检查所有叶盒，不调用 CPU 或 GPU 的树寻址函数。
    // 两侧共用由整数格点生成的世界边界，避免 lo + spacing 的二次舍入产生缝隙。
    uint32_t Oracle(const VansGIProbeLayout& layout, uint32_t regionIndex, glm::vec3 point, float minimumSpacing)
    {
        if (regionIndex >= layout.Regions().size() || glm::any(glm::isnan(point)) || glm::any(glm::isinf(point))) return GIInvalidAddress;
        const auto& region = layout.Regions()[regionIndex];
        const glm::vec3 origin(region.volumeMinAndRootSpacing), maximum = origin + glm::vec3(region.volumeSizeAndBias);
        if (glm::any(glm::lessThan(point, origin)) || glm::any(glm::greaterThan(point, maximum))) return GIInvalidAddress;
        for (uint32_t i = 0; i < layout.Leaves().size(); ++i)
        {
            const auto& leaf = layout.Leaves()[i];
            if (leaf.metadata.x != regionIndex) continue;
            bool inside = true;
            for (int axis = 0; axis < 3; ++axis)
            {
                const auto lattice = std::llround((double(leaf.minimumAndSpacing[axis]) - origin[axis]) / minimumSpacing);
                const auto units = int64_t(1) << (region.metadata.x - leaf.metadata.y);
                const float upper = float(double(origin[axis]) + double(lattice + units) * minimumSpacing);
                inside &= point[axis] >= leaf.minimumAndSpacing[axis] &&
                    (point[axis] < upper || (point[axis] == maximum[axis] && point[axis] <= upper));
            }
            if (inside) return i;
        }
        return GIInvalidAddress;
    }
    uint32_t SelectRegion(const std::vector<GIResolvedRegion>& regions, glm::vec3 point)
    {
        if (glm::any(glm::isnan(point)) || glm::any(glm::isinf(point))) return GIInvalidAddress;
        uint32_t best = GIInvalidAddress;
        float bestPriority = -std::numeric_limits<float>::max(), bestWeight = -1;
        for (uint32_t i = 0; i < regions.size(); ++i)
        {
            const auto& r = regions[i];
            if (glm::any(glm::lessThan(point, r.volumeMin)) || glm::any(glm::greaterThan(point, r.volumeMin + r.volumeSize))) continue;
            const auto edge = glm::min(point - r.volumeMin, r.volumeMin + r.volumeSize - point);
            const float distance = std::min(edge.x, std::min(edge.y, edge.z));
            const float weight = r.volumeFadeDistance > 0 ? glm::clamp(distance / r.volumeFadeDistance, 0.0f, 1.0f) : 1.0f;
            if (r.priority > bestPriority || (r.priority == bestPriority && weight > bestWeight))
            { best = i; bestPriority = r.priority; bestWeight = weight; }
        }
        return best;
    }
    struct SamplingAtlas
    {
        uint32_t tile = 0, width = 0, height = 0, channels = 0, layers = 1;
        std::vector<glm::vec4> texels;
        std::vector<uint16_t> halfTexels;
        void Set(size_t index, uint32_t channel, float value)
        {
            if (channels == 4u)
            {
                const auto half = glm::packHalf1x16(value);
                halfTexels[index * channels + channel] = half;
                value = glm::unpackHalf1x16(half);
            }
            texels[index][channel] = value;
        }
        SamplingAtlas(uint32_t count, bool visibility, bool layered=false)
        {
            tile = visibility ? GI_VISIBILITY_OCTA_RES : GI_IRRADIANCE_OCTA_RES; channels = visibility ? 2u : 4u;
            const uint32_t columns=layered?16u:32u,rows=layered?16u:(count+31u)/32u;
            width=columns*tile;height=rows*tile;layers=layered?(count+255u)/256u:1u;
            texels.resize(size_t(width) * height * layers, glm::vec4(0));
            if (!visibility) halfTexels.resize(texels.size() * channels, 0u);
            for (uint32_t probe = 0; probe < count; ++probe)
            for (uint32_t y = 0; y < tile; ++y) for (uint32_t x = 0; x < tile; ++x)
            {
                const float u = (float(x) - 1.0f) / float(tile - 3u), v = (float(y) - 1.0f) / float(tile - 3u);
                glm::vec4 value;
                if (visibility)
                {
                    const float mean = 0.06f + float(probe % 9u) * 0.07f + u * 0.03f + v * 0.02f;
                    value = {mean, mean * mean + 0.012f + float(probe % 5u) * 0.011f, 0, 0};
                }
                else value = {0.2f + float(probe % 13u) * 0.09f + u * 0.16f,
                    0.25f + float(probe % 7u) * 0.13f + v * 0.21f, 0.5f + float(probe % 5u) * 0.11f + u * v * 0.08f,
                    probe % 17u ? 0.3f + float(probe % 4u) * 0.17f + u * 0.05f : 0.0f};
                const uint32_t local=probe%(columns*rows),layer=probe/(columns*rows);
                const size_t index = (size_t(layer)*height+(local/columns)*tile+y)*width+(local%columns)*tile+x;
                for (uint32_t channel = 0; channel < channels; ++channel)
                {
                    Set(index, channel, value[channel]);
                }
            }
        }
        glm::dvec4 Sample(uint32_t probe, glm::dvec3 direction) const
        {
            direction /= std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z);
            glm::dvec2 oct(direction.x, direction.z);
            if (direction.y < 0.0) oct = glm::dvec2((1.0 - std::abs(oct.y)) * (oct.x >= 0 ? 1.0 : -1.0),
                (1.0 - std::abs(oct.x)) * (oct.y >= 0 ? 1.0 : -1.0));
            const auto coordinate = (oct * 0.5 + 0.5) * double(tile - 2u) + 0.5;
            const glm::uvec2 lower(glm::floor(coordinate)); const auto fraction = coordinate - glm::floor(coordinate);
            glm::dvec4 result(0);
            for (uint32_t y = 0; y < 2; ++y) for (uint32_t x = 0; x < 2; ++x)
            {
                const uint32_t columns=width/tile,rows=height/tile,local=probe%(columns*rows),layer=probe/(columns*rows);
                const size_t index = (size_t(layer)*height+(local/columns)*tile+lower.y+y)*width+(local%columns)*tile+lower.x+x;
                result += glm::dvec4(texels[index]) * (x ? fraction.x : 1.0 - fraction.x) * (y ? fraction.y : 1.0 - fraction.y);
            }
            return result;
        }
    };
    struct alignas(16) SamplingState { glm::vec4 relocation{0,0,0,1}, distance{0}; glm::uvec4 metadata{0}; };
    struct alignas(16) SamplingQuery { glm::vec4 positionAndWeight, normalAndBias; };
    static_assert(sizeof(SamplingState) == 48 && sizeof(SamplingQuery) == 32);
    void CreateSkyCube(GPU& gpu, uint32_t slot)
    {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D; info.format = slot == 0 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT;
        info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        info.extent = {1, 1, 1}; info.mipLevels = 1; info.arrayLayers = 6;
        info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        Require(vkCreateImage(gpu.device, &info, nullptr, &gpu.images[slot]), "create sampling atlas");
        VkMemoryRequirements required; vkGetImageMemoryRequirements(gpu.device, gpu.images[slot], &required);
        VkPhysicalDeviceMemoryProperties properties; vkGetPhysicalDeviceMemoryProperties(gpu.physical, &properties);
        uint32_t memoryType = ~0u;
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((required.memoryTypeBits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            { memoryType = i; break; }
        if (memoryType == ~0u) throw std::runtime_error("No device-local atlas memory");
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = required.size; allocation.memoryTypeIndex = memoryType;
        Require(vkAllocateMemory(gpu.device, &allocation, nullptr, &gpu.imageMemories[slot]), "allocate atlas memory");
        Require(vkBindImageMemory(gpu.device, gpu.images[slot], gpu.imageMemories[slot], 0), "bind atlas memory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = gpu.images[slot]; view.viewType = VK_IMAGE_VIEW_TYPE_CUBE; view.format = info.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
        Require(vkCreateImageView(gpu.device, &view, nullptr, &gpu.imageViews[slot]), "create atlas view");
    }
    void CreateSamplingImage(GPU& gpu, uint32_t slot, const SamplingAtlas& atlas)
    {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        // 与生产图集保持一致，距离矩不能用半精度纹理模拟 RG32F。
        info.imageType = VK_IMAGE_TYPE_2D; info.format = atlas.channels == 4u ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R32G32_SFLOAT;
        info.extent = {atlas.width, atlas.height, 1}; info.mipLevels = 1;info.arrayLayers=atlas.layers;
        info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        Require(vkCreateImage(gpu.device, &info, nullptr, &gpu.images[slot]), "create sampling atlas");
        VkMemoryRequirements required; vkGetImageMemoryRequirements(gpu.device, gpu.images[slot], &required);
        VkPhysicalDeviceMemoryProperties properties; vkGetPhysicalDeviceMemoryProperties(gpu.physical, &properties);
        uint32_t memoryType = ~0u;
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((required.memoryTypeBits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            { memoryType = i; break; }
        if (memoryType == ~0u) throw std::runtime_error("No device-local atlas memory");
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = required.size; allocation.memoryTypeIndex = memoryType;
        Require(vkAllocateMemory(gpu.device, &allocation, nullptr, &gpu.imageMemories[slot]), "allocate atlas memory");
        Require(vkBindImageMemory(gpu.device, gpu.images[slot], gpu.imageMemories[slot], 0), "bind atlas memory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = gpu.images[slot]; view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; view.format = info.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, atlas.layers};
        Require(vkCreateImageView(gpu.device, &view, nullptr, &gpu.imageViews[slot]), "create atlas view");
        if (atlas.channels == 4u)
            gpu.Buffer(4u + slot, atlas.halfTexels.size() * sizeof(uint16_t), atlas.halfTexels.data());
        else
        {
            std::vector<glm::vec2> moments;
            moments.reserve(atlas.texels.size());
            for (const auto& value : atlas.texels) moments.emplace_back(value);
            gpu.Buffer(4u + slot, moments.size() * sizeof(glm::vec2), moments.data());
        }
    }
    std::vector<glm::vec4> DispatchSampling(const VansGIProbeLayout& layout, const GIResolvedRegion& region,
        const std::vector<SamplingQuery>& queries, const std::vector<SamplingState>& states, const SamplingAtlas& irradiance, const SamplingAtlas& visibility, int mode = 0)
    {
        GPU gpu; InitializeGPU(gpu);
        const auto packed = BuildGIProbeLayoutGPUData({region}, &layout);
        const auto& packet=packed.state;
        gpu.Buffer(11,packed.topology.size()*16u,packed.topology.data());
        const std::vector<VkDeviceSize> sizes = {packet.size() * 16u, queries.size() * sizeof(SamplingQuery),
            queries.size() * sizeof(glm::vec4), states.size() * sizeof(SamplingState)};
        gpu.Buffer(0, sizes[0], packet.data()); gpu.Buffer(1, sizes[1], queries.data());
        gpu.Buffer(2, sizes[2], nullptr); gpu.Buffer(3, sizes[3], states.data());
        CreateSamplingImage(gpu, 0, irradiance); CreateSamplingImage(gpu, 1, visibility);
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR; sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Require(vkCreateSampler(gpu.device, &sampler, nullptr, &gpu.sampler), "create atlas sampler");
        const std::vector<VkDescriptorImageInfo> textures = {
            {gpu.sampler, gpu.imageViews[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {gpu.sampler, gpu.imageViews[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkDescriptorSet set;
        CreateCompute(gpu, set, sizes, ShaderPath().parent_path() / "GIProbeSamplingContractcomp.spv", sizeof(mode), textures);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = gpu.queueFamily;
        Require(vkCreateCommandPool(gpu.device, &pool, nullptr, &gpu.commands), "create sampling command pool");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = gpu.commands; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
        VkCommandBuffer command; Require(vkAllocateCommandBuffers(gpu.device, &allocate, &command), "allocate sampling commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        Require(vkBeginCommandBuffer(command, &begin), "begin sampling commands");
        for (uint32_t slot = 0; slot < 2; ++slot)
        {
            const auto& atlas = slot ? visibility : irradiance;
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.image = gpu.images[slot]; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, atlas.layers};
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, atlas.layers}; copy.imageExtent = {atlas.width, atlas.height, 1};
            vkCmdCopyBufferToImage(command, gpu.buffers[4u + slot], gpu.images[slot], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(command, gpu.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mode), &mode);
        vkCmdDispatch(command, uint32_t((queries.size() + 63u) / 64u), 1, 1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        Require(vkEndCommandBuffer(command), "end sampling commands");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        Require(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE), "submit sampling");
        Require(vkQueueWaitIdle(gpu.queue), "wait sampling");
        void* mapped; Require(vkMapMemory(gpu.device, gpu.memories[2], 0, sizes[2], 0, &mapped), "map sampling result");
        std::vector<glm::vec4> results(queries.size()); std::memcpy(results.data(), mapped, sizes[2]);
        vkUnmapMemory(gpu.device, gpu.memories[2]); return results;
    }
    glm::dvec4 SamplingReference(const VansGIProbeLayout& layout, const SamplingQuery& query, float minimumSpacing,
        const std::vector<SamplingState>& states, const SamplingAtlas& irradiance, const SamplingAtlas& visibility, bool applyStencil)
    {
        const glm::vec3 world(query.positionAndWeight), normal(query.normalAndBias);
        if (glm::any(glm::isnan(world)) || glm::any(glm::isinf(world)) || glm::any(glm::isnan(normal))) return glm::dvec4(0);
        const auto& region = layout.Regions()[0]; const glm::vec3 minimum(region.volumeMinAndRootSpacing);
        const auto maximum = minimum + glm::vec3(region.volumeSizeAndBias);
        if (glm::any(glm::lessThan(world, minimum)) || glm::any(glm::greaterThan(world, maximum))) return glm::dvec4(0);
        const auto sample = glm::clamp(world + normal * (std::max)(query.normalAndBias.w, 0.0f), minimum, maximum);
        const auto leafIndex = Oracle(layout, 0, sample, minimumSpacing);
        const GIProbeLayoutCell* selected = leafIndex == GIInvalidAddress ? nullptr : &layout.Leaves()[leafIndex];
        const auto hasSources = [&](const GIProbeLayoutCell& cell, bool published)
        {
            const auto fraction = glm::clamp((glm::dvec3(sample) - glm::dvec3(cell.minimumAndSpacing)) / double(cell.minimumAndSpacing.w), glm::dvec3(0), glm::dvec3(1));
            for (uint32_t slot=0; slot<8; ++slot)
            {
                const uint32_t probe = cell.probes[slot];
                if (probe == GIInvalidAddress || (published && states[probe].metadata.x != 1u)) continue;
                double weight = 0;
                for (uint32_t corner=0; corner<8; ++corner)
                {
                    const auto blend = glm::mix(1.0-fraction, fraction, glm::dvec3(corner&1u,(corner>>1u)&1u,(corner>>2u)&1u));
                    weight += blend.x*blend.y*blend.z * (cell.metadata.w == GIInvalidAddress ? double(corner==slot) : layout.Stencils()[cell.metadata.w].weights[slot*8u+corner]);
                }
                if (weight > 0) return true;
            }
            return false;
        };
        if (!selected || !hasSources(*selected, false))
        {
            selected = nullptr;
            for (const auto& cell : layout.ParentCells())
            {
                const auto lo = glm::vec3(cell.minimumAndSpacing), hi = lo + cell.minimumAndSpacing.w;
                if (glm::any(glm::lessThan(sample,lo))) continue;
                bool outside = false;
                for (int axis=0;axis<3;++axis)
                    outside |= sample[axis] >= hi[axis] && !(sample[axis] == maximum[axis] && hi[axis] >= maximum[axis]);
                if (outside || !hasSources(cell,true)) continue;
                if (!selected || cell.minimumAndSpacing.w < selected->minimumAndSpacing.w) selected = &cell;
            }
        }
        if (!selected) return glm::dvec4(0);
        const auto& leaf = *selected;
        const auto fraction = glm::clamp((glm::dvec3(sample) - glm::dvec3(leaf.minimumAndSpacing)) / double(leaf.minimumAndSpacing.w), glm::dvec3(0), glm::dvec3(1));
        glm::dvec3 sum(0); double weightSum = 0;
        for (uint32_t slot = 0; slot < 8; ++slot)
        {
            const auto probe = leaf.probes[slot];
            if (probe == GIInvalidAddress || states[probe].metadata.x != 1u || states[probe].relocation.w <= 0.0f) continue;
            double weight = 0;
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const auto blend = glm::mix(1.0 - fraction, fraction, glm::dvec3(corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u));
                const double coefficient = !applyStencil || leaf.metadata.w == GIInvalidAddress ? double(corner == slot) :
                    layout.Stencils()[leaf.metadata.w].weights[slot * 8u + corner];
                weight += blend.x * blend.y * blend.z * coefficient;
            }
            const auto value = irradiance.Sample(probe, glm::dvec3(normal));
            if (weight <= 0.0) continue;
            const auto position = layout.Positions()[probe].positionAndSpacing;
            const auto delta = glm::dvec3(sample) - glm::dvec3(glm::vec3(position) + glm::vec3(states[probe].distance));
            const double distance = glm::length(delta);
            const auto direction = distance > 0.0 ? delta / distance : -glm::dvec3(normal);
            const auto surfaceToProbe = glm::dvec3(glm::vec3(position) + glm::vec3(states[probe].distance)) - glm::dvec3(world);
            const double surfaceDistance = glm::length(surfaceToProbe);
            const double surfaceCosine = surfaceDistance > 0.0 ? glm::dot(surfaceToProbe / surfaceDistance, glm::dvec3(normal)) : 1.0;
            const double facing = std::clamp(surfaceCosine * 0.5 + 0.5, 0.0, 1.0);
            const double spatialWeight = weight;
            weight = facing * facing;
            const auto moments = visibility.Sample(probe, direction);
            const double deltaDistance = (std::max)(distance / (double(position.w)*std::sqrt(3.0)) - moments.x, 0.0);
            if (deltaDistance > 0.0)
            {
                const double variance = (std::max)(moments.y - moments.x * moments.x,
                    (std::max)(moments.y, moments.x * moments.x) * 1e-6);
                const double probability = variance / (variance + deltaDistance * deltaDistance);
                weight *= probability * probability;
            }
            if (weight > 0.0)
            {
                weight = (std::max)(weight, 1e-6);
                weight *= (std::min)(1.0, weight * weight * 25.0);
            }
            weight *= spatialWeight;
            sum += glm::max(glm::dvec3(value), glm::dvec3(0)) * weight; weightSum += weight;
        }
        return glm::dvec4(weightSum > 0.0 ? sum / weightSum * double(query.positionAndWeight.w) * 0.31830988618 : glm::dvec3(0), weightSum);
    }
    void RunParentFallbackCase()
    {
        GIProbeRegionDesc description; description.mode = GIProbeRegionMode::Adaptive; description.center = {0,-8,0}; description.gridDimensions = {4,2,4};
        description.overrideGridDimensions = true; description.probeSpacing = 4;
        const auto region = ResolveGIRegion(description);
        VansSceneGeometrySnapshot geometry;
        BuildQuery(geometry.opaque, {
            {{-32,-9.25f,-32},{-32,-9.25f,32},{32,-9.25f,32}},
            {{-32,-9.25f,-32},{32,-9.25f,32},{32,-9.25f,-32}},
            {{.75f,-15,-32},{.75f,4,32},{.75f,-15,32},{1,0,0}},
            {{.75f,-15,-32},{.75f,4,-32},{.75f,4,32},{1,0,0}}});
        GIProbePlacementSettings settings;
        VansGIProbeLayout layout; std::string error;
        if (!layout.Build({region}, settings, geometry, nullptr, error)) throw std::runtime_error(error);
        const uint32_t count = uint32_t(layout.Positions().size());
        SamplingAtlas irradiance(count,false), visibility(count,true);
        std::vector<SamplingState> states(count);
        const auto tile = [](SamplingAtlas& atlas, uint32_t probe, glm::vec4 value)
        {
            for (uint32_t y=0;y<atlas.tile;++y) for (uint32_t x=0;x<atlas.tile;++x)
            {
                const size_t index = size_t((probe/32u)*atlas.tile+y)*atlas.width+(probe%32u)*atlas.tile+x;
                for (uint32_t channel=0;channel<atlas.channels;++channel)
                atlas.Set(index, channel, value[channel]);
            }
        };
        for (uint32_t i=0;i<count;++i)
        {
            const auto& p=layout.Positions()[i]; states[i].metadata.x=1;
            tile(irradiance,i,p.metadata.z ? glm::vec4(p.positionAndSpacing.w,1,0,1) : glm::vec4(0,0,2,1));
            tile(visibility,i,{100,10000,0,0});
        }
        // The visibility bias may pass a nearby probe; the real surface's facing
        // must stay front-facing (or back-facing) on either side of that crossing.
        std::vector<SamplingQuery> facingQueries;
        states[0].distance=glm::vec4(.07f,-.06f,.03f,0);
        const auto origin=glm::vec3(layout.Positions()[0].positionAndSpacing)+glm::vec3(states[0].distance);
        for(int axis=0;axis<3;++axis)for(float sign:{-1.f,1.f})
        {
            glm::vec3 normal(0);normal[axis]=sign;
            for(float bias:{0.f,.1f,.14999f,.15f,.15001f,.2f,.3f})
            {
                facingQueries.push_back({glm::vec4(origin-normal*.15f,1),glm::vec4(normal,bias)});
                facingQueries.push_back({glm::vec4(origin+normal*.15f,1),glm::vec4(normal,bias)});
            }
        }
        const auto facingResults=DispatchSampling(layout,region,facingQueries,states,irradiance,visibility,2);
        for(size_t i=0;i<facingResults.size();++i)
            if(!std::isfinite(facingResults[i].w) || std::abs(facingResults[i].w-(i%2?0.f:1.f))>1e-5f)
                throw std::runtime_error("Receiver bias flipped the real surface facing at query "+std::to_string(i));
        states[0].distance=glm::vec4(0);
        std::cout<<"[GIReceiverFacingGPU] PASS: "<<facingResults.size()<<" front/back queries, six normals, bias crossing and published relocation\n";
        glm::vec3 miss(0); uint32_t nearest=GIInvalidAddress, ancestor=GIInvalidAddress;
        for (uint32_t n=0;n<layout.Nodes().size();++n)
        {
            const auto& node=layout.Nodes()[n];
            if (node.IsBranch() || node.LeafAddress()!=GIInvalidAddress || node.lighting.x==GIInvalidAddress) continue;
            uint32_t parent=node.lighting.y;
            while (parent!=GIInvalidAddress && layout.Nodes()[parent].lighting.x==GIInvalidAddress) parent=layout.Nodes()[parent].lighting.y;
            if (parent==GIInvalidAddress) continue;
            nearest=node.lighting.x; ancestor=layout.Nodes()[parent].lighting.x;
            const auto& c=layout.ParentCells()[nearest]; miss=glm::vec3(c.minimumAndSpacing)+c.minimumAndSpacing.w*.5f;
            if (std::any_of(c.probes.begin(),c.probes.end(),[](uint32_t p){return p!=GIInvalidAddress;})) break;
            nearest=GIInvalidAddress;
        }
        if (nearest==GIInvalidAddress) throw std::runtime_error("Parent fallback fixture has no nested empty cell");
        glm::vec3 hit(0); bool foundHit=false;
        for (const auto& cell:layout.Leaves())
            if (std::any_of(cell.probes.begin(),cell.probes.end(),[](uint32_t p){return p!=GIInvalidAddress;}))
            { hit=glm::vec3(cell.minimumAndSpacing)+cell.minimumAndSpacing.w*.5f;foundHit=true;break; }
        if (!foundHit || layout.LocateLeaf(0,miss)!=GIInvalidAddress) throw std::runtime_error("Invalid parent miss fixture");
        const std::vector<SamplingQuery> queries={
            {glm::vec4(miss,1),{0,1,0,0}}, {glm::vec4(hit,1),{0,1,0,0}},
            {glm::vec4(region.volumeMin-1.0f,1),{0,1,0,0}}};
        const auto expect = [](glm::vec4 value,glm::vec3 radiance,const char* message)
        { if (glm::length(glm::vec3(value)-radiance*.31830988618f)>.0001f) throw std::runtime_error(message); };
        auto result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        expect(result[0],{layout.ParentCells()[nearest].minimumAndSpacing.w,1,0},"miss did not select nearest independently stored parent");
        expect(result[1],{0,0,2},"parent replaced an existing leaf hit");
        expect(result[2],{0,0,0},"parent lookup escaped the GI volume");
        for (uint32_t p:layout.ParentCells()[nearest].probes) if(p!=GIInvalidAddress) states[p].metadata.x=0;
        result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        expect(result[0],{layout.ParentCells()[ancestor].minimumAndSpacing.w,1,0},"unpublished parent did not ascend to ready ancestor");
        for (uint32_t i=0;i<count;++i) states[i].metadata.x=layout.Positions()[i].metadata.z ? 0u:1u;
        result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        expect(result[0],{0,0,0},"exhausted parent search did not preserve the old miss result");
        for (uint32_t i=0;i<count;++i)
        { states[i].metadata.x=1u; if (!layout.Positions()[i].metadata.z) tile(irradiance,i,{0,0,0,1}); }
        result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        expect(result[1],{0,0,0},"valid black leaf incorrectly fell back to a bright parent");
        if (result[1].w<=0) throw std::runtime_error("Black leaf fixture has no valid support");
        for (uint32_t i=0;i<count;++i) if (!layout.Positions()[i].metadata.z) states[i].metadata.x=0;
        result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        if (result[1]!=glm::vec4(0)) throw std::runtime_error("Existing unpublished leaf incorrectly used a parent");
        for (uint32_t i=0;i<count;++i) if (!layout.Positions()[i].metadata.z)
        { states[i].metadata.x=1; tile(irradiance,i,{0,0,2,1}); tile(visibility,i,{0,0,0,0}); }
        result=DispatchSampling(layout,region,queries,states,irradiance,visibility);
        if (result[1]!=glm::vec4(0)) throw std::runtime_error("Fully occluded leaf bypassed visibility through a parent");
        std::cout << "[GIParentFallbackGPU] PASS: nearest real parent, ready ancestor, exhausted miss, outside volume, original leaf hit, valid black, unpublished leaf and fully occluded leaf\n";
    }
    bool RunSamplingCase(const char* label, float spacing, glm::vec3 offset,bool layered=false)
    {
        GIProbeRegionDesc description; description.mode = GIProbeRegionMode::Adaptive; description.center = offset + glm::vec3(0,-8,0);
        description.gridDimensions = {4,2,4}; description.overrideGridDimensions = true; description.probeSpacing = 4;
        const auto region = ResolveGIRegion(description);
        std::vector<VansGeometryTriangle> triangles = {
            {{-32,-9.25f,-32},{-32,-9.25f,32},{32,-9.25f,32}},
            {{-32,-9.25f,-32},{32,-9.25f,32},{32,-9.25f,-32}},
            {{0.75f,-15,-32},{0.75f,4,32},{0.75f,-15,32},{1,0,0}},
            {{0.75f,-15,-32},{0.75f,4,-32},{0.75f,4,32},{1,0,0}}};
        for (auto& t : triangles) { t.a += offset; t.b += offset; t.c += offset; }
        VansSceneGeometrySnapshot geometry; BuildQuery(geometry.opaque, std::move(triangles));
        GIProbePlacementSettings settings;  settings.minProbeSpacing = spacing;
        VansGIProbeLayout layout; std::string error;
        if (!layout.Build({region}, settings, geometry, nullptr, error)) throw std::runtime_error(error);
        const uint32_t probeCount = uint32_t(layout.Positions().size());
        SamplingAtlas irradiance(probeCount, false,layered), visibility(probeCount, true,layered);
        std::vector<SamplingState> states(probeCount);
        for (uint32_t i = 0; i < probeCount; ++i)
        {
            const float reach = layout.Positions()[i].positionAndSpacing.w * 0.04f;
            states[i].relocation = glm::vec4(glm::vec3(int(i % 3u) - 1, int((i / 3u) % 3u) - 1, int((i / 9u) % 3u) - 1) * reach,
                i % 19u ? 0.15f + float(i % 7u) * 0.12f : 0.0f);
            states[i].distance = glm::vec4(glm::vec3(states[i].relocation),0.0f);
            states[i].metadata = glm::uvec4(i % 11u ? 1u : 0u, 0, 0, 0);
        }
        // 恒定距离矩的解析夹具：沿接收距离连续扫描，不能在偏置阈值处突然切换。
        // 此性质独立于 CPU 镜像公式，旧公式即使与 CPU 完全相同也必须失败。
        std::vector<SamplingQuery> visibilityQueries;
        for (float scale : {0.1f, 1.0f, 10.0f})
            for (uint32_t i = 0; i <= 20000u; ++i)
                visibilityQueries.push_back({glm::vec4(scale, 1.005f * scale * scale,
                    (0.5f + float(i) * 0.0001f) * scale, 0.5f * scale), glm::vec4(0, 1, 0, .25f * scale)});
        const auto visibilityResults = DispatchSampling(layout, region, visibilityQueries, states, irradiance, visibility, 1);
        float maximumJump = 0.0f;
        for (size_t i = 0; i < visibilityResults.size(); ++i)
        {
            const float value = visibilityResults[i].x;
            if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
                throw std::runtime_error("DDGI visibility outside probability range");
            if (i % 20001u)
            {
                if (value > visibilityResults[i - 1].x + 1e-6f)
                    throw std::runtime_error("DDGI visibility is not monotone in receiver distance");
                maximumJump = (std::max)(maximumJump, std::abs(value - visibilityResults[i - 1].x));
            }
        }
        std::cout << "[GIProbeVisibilityGPU] maxAdjacentJump=" << maximumJump << " step=0.0001*scale\n";
        if (maximumJump > 0.003f) throw std::runtime_error("DDGI visibility has a hard distance cutoff");
        for (size_t i = 0; i < 20001u; ++i)
            if (std::abs(visibilityResults[i].x - visibilityResults[i + 20001u].x) > 0.001f ||
                std::abs(visibilityResults[i].x - visibilityResults[i + 40002u].x) > 0.001f)
                throw std::runtime_error("DDGI visibility changes under uniform scene scaling");
        std::vector<SamplingQuery> queries;
        std::vector<size_t> pairs;
        const auto add = [&](glm::vec3 sample, uint32_t variant)
        {
            const auto normal = glm::normalize(glm::vec3(variant % 3u ? 0.31f : 0.77f, 0.91f, -0.27f));
            const float bias = variant % 2u ? 0.1f : 0.25f;
            queries.push_back({glm::vec4(sample - normal * (std::max)(bias, 0.0f), variant % 2u ? 0.73f : 0.91f), glm::vec4(normal, bias)});
        };
        const uint32_t stride = (std::max)(1u, uint32_t(layout.Leaves().size() / 128u));
        for (uint32_t i = 0; i < layout.Leaves().size(); i += stride)
        {
            const auto& leaf = layout.Leaves()[i];
            add(glm::vec3(leaf.minimumAndSpacing) + leaf.minimumAndSpacing.w * 0.5f, i);
            for (uint32_t face = 0; face < 6; ++face)
            {
                if (layout.CoarseNeighbors()[i][face] == GIInvalidAddress) continue;
                auto point = glm::vec3(leaf.minimumAndSpacing) + leaf.minimumAndSpacing.w * 0.5f;
                point[face / 2u] = leaf.minimumAndSpacing[face / 2u] + ((face & 1u) ? leaf.minimumAndSpacing.w : 0.0f);
                pairs.push_back(queries.size());
                auto lower = point, upper = point;
                lower[face / 2u] -= spacing * 0.0001f; upper[face / 2u] += spacing * 0.0001f;
                add(lower, i); add(point, i); add(upper, i);
            }
        }
        queries.push_back({glm::vec4(region.volumeMin - 1.0f, 1), glm::vec4(0,1,0,0.25f)});
        queries.push_back({glm::vec4(NAN,0,0,1), glm::vec4(0,1,0,0.25f)});
        const auto results = DispatchSampling(layout, region, queries, states, irradiance, visibility);
        // 改变尚未追踪的目标偏移，不应改变已经发布图集的查询结果。
        for(auto& state:states) state.relocation += glm::vec4(spacing*.2f,spacing*.1f,-spacing*.2f,0.0f);
        const auto pendingResults = DispatchSampling(layout, region, queries, states, irradiance, visibility);
        for(size_t i=0;i<results.size();++i)
            if(glm::length(results[i]-pendingResults[i])>1e-6f)
                throw std::runtime_error("pending relocation changed the published irradiance query");
        SamplingAtlas constantIrradiance(probeCount, false), lowVisibility(probeCount, true);
        const auto fillAtlas = [](SamplingAtlas& atlas, glm::vec4 value)
        {
            for (size_t texel = 0; texel < atlas.texels.size(); ++texel)
                for (uint32_t channel = 0; channel < atlas.channels; ++channel)
                {
                    atlas.Set(texel, channel, value[channel]);
                }
        };
        fillAtlas(constantIrradiance, {1, 2, .5f, 1});
        fillAtlas(lowVisibility, {.001f, .00000101f, 0, 0});
        const auto constantResults = DispatchSampling(layout, region, queries, states, constantIrradiance, lowVisibility);
        uint32_t smallWeightChecks = 0;
        for (size_t i = 0; i < constantResults.size(); ++i)
        {
            const auto& result = constantResults[i];
            if (result.w <= 0.0f) continue;
            const auto expectedConstant = glm::vec3(1, 2, .5f) * queries[i].positionAndWeight.w * 0.31830988618f;
            if (glm::length(glm::vec3(result) - expectedConstant) > .0001f)
                throw std::runtime_error("Small DDGI visibility introduced a black normalization cutoff");
            if (result.w < 1e-5f) ++smallWeightChecks;
        }
        if (smallWeightChecks < 10u) throw std::runtime_error("Low-visibility fixture has insufficient coverage");
        std::cout << "[GIProbeSamplingGPU] constant energy with tiny weights checks=" << smallWeightChecks << '\n';
        uint32_t mismatches = 0, sensitive = 0, lit = 0, dark = 0, boundaryChecks = 0;
        double maximumError = 0, maximumBoundaryError = 0;
        std::vector<glm::dvec4> expected;
        for (size_t i = 0; i < queries.size(); ++i)
        {
            expected.push_back(SamplingReference(layout, queries[i], spacing, states, irradiance, visibility, true));
            const auto alternate = SamplingReference(layout, queries[i], spacing, states, irradiance, visibility, false);
            sensitive += glm::length(expected.back() - alternate) > 0.01;
            lit += glm::length(glm::dvec3(expected.back())) > 0.01; dark += glm::length(glm::dvec3(expected.back())) == 0;
            for (uint32_t channel = 0; channel < 4; ++channel)
            {
                const double difference = std::abs(double(results[i][channel]) - expected.back()[channel]);
                maximumError = (std::max)(maximumError, difference);
                if (!std::isfinite(results[i][channel]) || difference > 0.003)
                {
                    if (mismatches++ < 8) std::cerr << "[GIProbeSamplingGPU] mismatch query=" << i << " channel=" << channel
                        << " GPU=" << results[i][channel] << " CPU=" << expected.back()[channel] << '\n';
                }
            }
        }
        for (size_t first : pairs)
        {
            const auto sampleLeaf = [&](size_t index)
            {
                const auto& query = queries[index];
                const auto point = glm::clamp(glm::vec3(query.positionAndWeight) + glm::vec3(query.normalAndBias) *
                    (std::max)(query.normalAndBias.w, 0.0f), region.volumeMin, region.volumeMin + region.volumeSize);
                return Oracle(layout, 0, point, spacing);
            };
            const auto lowerLeaf = sampleLeaf(first), upperLeaf = sampleLeaf(first + 2);
            if (lowerLeaf == GIInvalidAddress || upperLeaf == GIInvalidAddress || lowerLeaf == upperLeaf) continue;
            // 这里验证跨层 stencil；独立的连续距离扫描另行约束 visibility 公式。
            const auto oracleChange = expected[first + 2] - expected[first];
            const double error = glm::length(glm::dvec4(results[first + 2] - results[first]) - oracleChange);
            maximumBoundaryError = (std::max)(maximumBoundaryError, error);
            mismatches += error > 0.004; ++boundaryChecks;
        }
        if (sensitive < 10u || lit < 10u || !dark || boundaryChecks < 10u) ++mismatches;
        std::cout << "[GIProbeSamplingGPU] " << (mismatches || validationErrors ? "FAIL " : "PASS ") << label
            << " queries=" << queries.size() << " probes=" << probeCount << " lit=" << lit << " dark=" << dark
            << " stencilSensitive=" << sensitive << " boundaryChecks=" << boundaryChecks << " maxError=" << maximumError
            << " maxBoundaryError=" << maximumBoundaryError << " mismatches=" << mismatches << " validationErrors=" << validationErrors << '\n';
        return mismatches == 0 && validationErrors == 0;
    }
    void VerifyDemandNodeUnionGPU(const VansGIProbeLayout& layout,
        const VansGIProbeLayoutGPUData& packed,float minimumSpacing)
    {
        // Independent reference: expand every original request from CPU topology,
        // without node aggregation or min/max range reduction.
        std::vector<uint32_t> leafNodes;
        for(uint32_t node=0;node<layout.Nodes().size();++node)
            if(layout.Nodes()[node].LeafAddress()!=GIInvalidAddress)leafNodes.push_back(node);
        if(leafNodes.size()<2)throw std::runtime_error("Demand union fixture needs multiple leaves");
        constexpr uint32_t requestCount=4096;
        std::vector<glm::uvec4> requests(requestCount);
        GPU gpu;InitializeGPU(gpu);
        const auto& packet=packed.state;
        gpu.Buffer(11,packed.topology.size()*16u,packed.topology.data());
        const std::vector<VkDeviceSize> sizes{packet.size()*sizeof(glm::uvec4),requests.size()*sizeof(glm::uvec4),
            layout.Nodes().size()*sizeof(uint32_t),layout.Positions().size()*sizeof(uint32_t)};
        gpu.Buffer(0,sizes[0],packet.data());gpu.Buffer(1,sizes[1],requests.data());
        gpu.Buffer(2,sizes[2],nullptr);gpu.Buffer(3,sizes[3],nullptr);
        VkDescriptorSet set;
        CreateCompute(gpu,set,sizes,ShaderPath().parent_path()/"GIProbeDemandNodesContractcomp.spv",sizeof(float));
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex=gpu.queueFamily;pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"create demand commands");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool=gpu.commands;allocate.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;allocate.commandBufferCount=1;
        VkCommandBuffer command;Require(vkAllocateCommandBuffers(gpu.device,&allocate,&command),"allocate demand command");
        for(uint32_t round=0;round<2;++round)
        {
            std::vector<uint32_t> expected(layout.Positions().size(),0),expectedLevels(layout.Nodes().size(),0);
            const auto addCell=[&](uint32_t cell,uint32_t roles)
            {
                if(cell==GIInvalidAddress)return;
                const auto& record=(cell&GILeafAddressBit)?layout.ParentCells().at(cell&~GILeafAddressBit):layout.Leaves().at(cell);
                for(uint32_t probe:record.probes)if(probe!=GIInvalidAddress)expected.at(probe)|=roles;
            };
            const auto originalRequest=[&](uint32_t first,float desired)
            {
                uint32_t node=first,leaf=layout.Nodes()[first].LeafAddress(),cell=leaf;bool target=false;
                for(uint32_t depth=0;depth<=layout.Regions()[0].metadata.x+1u;++depth)
                {
                    if(cell!=GIInvalidAddress)
                    {
                        const auto& record=(cell&GILeafAddressBit)?layout.ParentCells().at(cell&~GILeafAddressBit):layout.Leaves().at(cell);
                        const bool reaches=record.minimumAndSpacing.w+1e-6f>=desired;
                        addCell(cell,2u|(reaches?1u:0u));target|=reaches;
                    }
                    if(node==GIInvalidAddress)break;
                    const auto lighting=layout.Nodes()[node].lighting;
                    if(lighting.y==GIInvalidAddress && lighting.z!=0u)addCell(GILeafAddressBit|(lighting.z-1u),3u);
                    cell=lighting.x==GIInvalidAddress?GIInvalidAddress:GILeafAddressBit|lighting.x;node=lighting.y;
                }
                if(!target)addCell(leaf,3u);
            };
            const size_t half=leafNodes.size()/2u;
            for(uint32_t i=0;i<requestCount;++i)
            {
                const uint32_t node=leafNodes[(i*37u)%half+round*half];
                uint32_t levels=0u;
                switch(node%6u)
                {
                case 0:levels=1u;break;
                case 1:levels=2u;break;
                case 2:levels=1u<<5u;break;
                case 3:levels=1u<<31u;break;
                case 4:levels=(i&1u)?5u:2u;break;
                default:break;
                }
                const float direct=std::ldexp(minimumSpacing,33);
                requests[i]={node,levels,glm::floatBitsToUint(direct),0u};expectedLevels[node]|=levels;
                if(levels==0u)originalRequest(node,direct);
                else for(uint32_t level=0;level<32;++level)if(levels&(1u<<level))
                    originalRequest(node,std::ldexp(minimumSpacing,int(level)));
            }
            void* mapped=nullptr;
            Require(vkMapMemory(gpu.device,gpu.memories[1],0,sizes[1],0,&mapped),"map demand requests");
            std::memcpy(mapped,requests.data(),size_t(sizes[1]));vkUnmapMemory(gpu.device,gpu.memories[1]);
            if(round)Require(vkResetCommandBuffer(command,0),"reset demand command");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            Require(vkBeginCommandBuffer(command,&begin),"begin demand command");
            vkCmdFillBuffer(command,gpu.buffers[2],0,sizes[2],0u);vkCmdFillBuffer(command,gpu.buffers[3],0,sizes[3],0u);
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
            vkCmdPushConstants(command,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(float),&minimumSpacing);
            vkCmdDispatch(command,requestCount/64u,1,1);
            ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&ready,0,nullptr,0,nullptr);
            Require(vkEndCommandBuffer(command),"end demand command");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
            Require(vkQueueSubmit(gpu.queue,1,&submit,VK_NULL_HANDLE),"submit demand command");
            Require(vkQueueWaitIdle(gpu.queue),"wait demand union");
            for(size_t binding:{2u,3u})
            {
                const auto& reference=binding==2u?expectedLevels:expected;
                Require(vkMapMemory(gpu.device,gpu.memories[binding],0,sizes[binding],0,&mapped),"map demand union");
                const auto* actual=static_cast<const uint32_t*>(mapped);
                const bool equal=std::equal(reference.begin(),reference.end(),actual);vkUnmapMemory(gpu.device,gpu.memories[binding]);
                if(!equal)throw std::runtime_error("Global demand union/reset differs from original requests at binding "+std::to_string(binding));
            }
        }
        if(validationErrors)throw std::runtime_error("Global demand union Vulkan validation error");
        std::cout<<"[GIDemandNodeUnionGPU] PASS requests=4096 groups=64 frames=2 exactTargetPinUnion=1 reset=1 directFallback=1 validationErrors=0\n";
    }
    bool RunCase(const char* label, float spacing, glm::vec3 offset, bool sparse, bool mixed = false, bool uniformFirst = false,uint32_t fixedLevels=0)
    {
        // 不要求设备保留 subnormal；零点附近使用正常浮点数，其余边界严格使用相邻 ULP。
        const auto adjacentFloat = [spacing](float value, float towards)
        { return value == 0.0f ? std::copysign(spacing * std::numeric_limits<float>::epsilon(), towards) : std::nextafter(value, towards); };
        std::vector<GIResolvedRegion> regions;
        for (uint32_t i = 0; i < 3; ++i)
        {
            GIProbeRegionDesc r;
            r.mode = sparse && !(mixed && i == (uniformFirst ? 0u : 1u)) ? GIProbeRegionMode::Adaptive : GIProbeRegionMode::RegularGrid;
            r.center = offset + glm::vec3(i == 1 ? 4.5f : 0, -8, i == 2 ? 3.125f : 0);
            r.stableId = 40 + i; r.probeSpacing = 4; r.gridDimensions = {4,2,4}; r.overrideGridDimensions = true;
            r.priority = i == 2 ? 3.0f : 0; r.volumeFadeDistance = i == 1 ? 0 : 2;
            regions.push_back(ResolveGIRegion(r));
        }
        std::vector<VansGeometryTriangle> triangles = {
            {{-32,-9.25f,-32},{-32,-9.25f,32},{32,-9.25f,32}},
            {{-32,-9.25f,-32},{32,-9.25f,32},{32,-9.25f,-32}},
            {{0.75f,-15,-32},{0.75f,4,32},{0.75f,-15,32},{1,0,0}},
            {{0.75f,-15,-32},{0.75f,4,-32},{0.75f,4,32},{1,0,0}}};
        for (auto& t : triangles) { t.a += offset; t.b += offset; t.c += offset; }
        VansSceneGeometrySnapshot geometry; BuildQuery(geometry.opaque, std::move(triangles));
        GIProbePlacementSettings settings;  settings.minProbeSpacing = spacing;
        VansGIProbeLayout layout; std::string error;
        if(fixedLevels)
        {
            regions.resize(1);VansGIFixedWorldSettings fixed;
            fixed.minProbeSpacing=spacing;fixed.levelCount=fixedLevels;
            if(!layout.BuildFixedWorld(regions.front(),fixed,geometry,nullptr,9,error))throw std::runtime_error(error);
        }
        else if (sparse && !layout.Build(regions, settings, geometry, nullptr, error)) throw std::runtime_error(error);
        const auto packet = BuildGIProbeLayoutGPUData(regions, sparse ? &layout : nullptr);
        if(fixedLevels)VerifyDemandNodeUnionGPU(layout,packet,spacing);
        std::mt19937 random(20260908); std::uniform_real_distribution<float> unit(-0.05f, 1.05f);
        std::vector<glm::vec4> queries;
        for (uint32_t r = 0; r < regions.size(); ++r)
        {
            for (uint32_t n = 0; n < 2048; ++n)
                queries.emplace_back(regions[r].volumeMin + glm::vec3(unit(random), unit(random), unit(random)) * regions[r].volumeSize, float(r));
            for (uint32_t corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 p = regions[r].volumeMin + glm::vec3(corner&1u, (corner>>1u)&1u, (corner>>2u)&1u) * regions[r].volumeSize;
                queries.emplace_back(p, float(r));
                for (int axis = 0; axis < 3; ++axis) for (float towards : {-INFINITY, INFINITY})
                { auto q = p; q[axis] = adjacentFloat(q[axis], towards); queries.emplace_back(q, float(r)); }
            }
        }
        for (const auto& leaf : layout.Leaves())
        {
            const auto p = glm::vec3(leaf.minimumAndSpacing) + glm::vec3(leaf.minimumAndSpacing.w * 0.5f);
            queries.emplace_back(p, float(leaf.metadata.x));
            for (int axis = 0; axis < 3; ++axis)
            {
                auto q = p; q[axis] = leaf.minimumAndSpacing[axis]; queries.emplace_back(q, float(leaf.metadata.x));
                for (float towards : {-INFINITY, INFINITY})
                { auto adjacent = q; adjacent[axis] = adjacentFloat(adjacent[axis], towards); queries.emplace_back(adjacent, float(leaf.metadata.x)); }
            }
        }
        std::vector<size_t> transitionPairs;
        for (uint32_t leafIndex = 0; leafIndex < layout.Leaves().size(); ++leafIndex)
        for (uint32_t face = 0; face < 6; ++face)
        {
            if (layout.CoarseNeighbors()[leafIndex][face] == GIInvalidAddress) continue;
            const auto& leaf = layout.Leaves()[leafIndex]; const uint32_t r = leaf.metadata.x;
            const auto origin = regions[r].volumeMin; glm::vec3 p = glm::vec3(leaf.minimumAndSpacing) + leaf.minimumAndSpacing.w * 0.5f;
            const uint32_t axis = face / 2u;
            const float units = float(std::llround((double(leaf.minimumAndSpacing[axis]) - origin[axis]) / spacing)) +
                ((face & 1u) ? float(std::llround(double(leaf.minimumAndSpacing.w) / spacing)) : 0.0f);
            p[axis] = std::fma(units, spacing, origin[axis]);
            while (queries.size() % 3u) queries.emplace_back(p, float(r));
            transitionPairs.push_back(queries.size());
            auto lower = p, upper = p;
            lower[axis] = adjacentFloat(p[axis], -INFINITY); upper[axis] = adjacentFloat(p[axis], INFINITY);
            queries.emplace_back(lower, float(r)); queries.emplace_back(p, float(r)); queries.emplace_back(upper, float(r));
        }
        queries.emplace_back(NAN, 0, 0, 0);
        queries.emplace_back(0, INFINITY, 0, 0);
        queries.emplace_back(0, 0, -INFINITY, 0);
        queries.emplace_back(regions[0].center, 999.0f);
        const auto results = Dispatch(packet, queries);
        uint32_t mismatches = 0, cpuMismatches = 0, invalidLeaves = 0;
        uint64_t checkedCorners = 0, movedToAnotherLeaf = 0, sampleChecks = 0, checkedWeights = 0;
        for (size_t i = 0; i < queries.size(); ++i)
        {
            const auto& result = results[i]; const uint32_t r = uint32_t(queries[i].w);
            const bool adaptive = r < regions.size() && IsAdaptiveGIRegion(regions[r]);
            const uint32_t leaf = adaptive ? Oracle(layout, r, glm::vec3(queries[i]), spacing) : GIInvalidAddress;
            bool match = result.metadata.x == leaf && result.metadata.y == SelectRegion(regions, glm::vec3(queries[i])) && result.metadata.w == uint32_t(adaptive);
            glm::vec3 expectedSample(0.0f); uint32_t expectedSampleLeaf = GIInvalidAddress;
            if (adaptive && !glm::any(glm::isnan(glm::vec3(queries[i]))) && !glm::any(glm::isinf(glm::vec3(queries[i]))))
            {
                const auto& region = regions[r]; const glm::vec3 point(queries[i]);
                const glm::vec3 maximum = region.volumeMin + region.volumeSize;
                if (glm::all(glm::greaterThanEqual(point, region.volumeMin)) && glm::all(glm::lessThanEqual(point, maximum)))
                {
                    glm::vec3 normal(0.0f); normal[(i / 3u) % 3u] = ((i / 9u) & 1u) == 0u ? 1.0f : -1.0f;
                    const float bias = float((i / 18u) % 4u) * 0.25f;
                    // 独立使用设置给定的最小间距，不从 GPU packet 反推期望值。
                    expectedSample = glm::clamp(point + normal * (std::max)(bias, 0.0f), region.volumeMin, maximum);
                    expectedSampleLeaf = Oracle(layout, r, expectedSample, spacing);
                    ++sampleChecks;
                    if (leaf != GIInvalidAddress && expectedSampleLeaf != GIInvalidAddress && leaf != expectedSampleLeaf) ++movedToAnotherLeaf;
                }
            }
            match &= glm::vec3(result.samplePositionAndLeaf) == expectedSample && glm::floatBitsToUint(result.samplePositionAndLeaf.w) == expectedSampleLeaf;
            if (adaptive && layout.LocateLeaf(r, glm::vec3(queries[i])) != leaf) ++cpuMismatches;
            if (leaf == GIInvalidAddress) { ++invalidLeaves; match &= result.metadata.z == 0; }
            else if (result.metadata.x == leaf)
            {
                const auto& expected = layout.Leaves()[leaf]; uint32_t valid = 0;
                match &= result.minimumAndSpacing == expected.minimumAndSpacing;
                const auto fraction = glm::clamp((glm::dvec3(queries[i]) - glm::dvec3(expected.minimumAndSpacing)) /
                    double(expected.minimumAndSpacing.w), glm::dvec3(0), glm::dvec3(1));
                for (uint32_t c = 0; c < 8; ++c)
                {
                    double expectedWeight = 0;
                    for (uint32_t corner = 0; corner < 8; ++corner)
                    {
                        const auto blend = glm::mix(1.0 - fraction, fraction,
                            glm::dvec3(corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u));
                        const double coefficient = expected.metadata.w == GIInvalidAddress ? double(c == corner) :
                            layout.Stencils()[expected.metadata.w].weights[c * 8u + corner];
                        expectedWeight += coefficient * blend.x * blend.y * blend.z;
                    }
                    match &= std::isfinite(result.weights[c]) && std::abs(result.weights[c] - expectedWeight) < 0.000003;
                    ++checkedWeights;
                    const uint32_t global = expected.probes[c];
                    if (global == GIInvalidAddress) { match &= result.corners[c] == GIInvalidAddress; continue; }
                    ++valid; ++checkedCorners;
                    match &= result.corners[c] == global - layout.Regions()[r].metadata.z &&
                        result.positions[c] == layout.Positions()[global].positionAndSpacing;
                }
                match &= result.metadata.z == valid;
            }
            if (!match && mismatches++ < 12)
                std::cerr << std::setprecision(10) << "[GIProbeLayoutGPU] " << label << " query=" << i << " region=" << r
                    << " p=" << queries[i].x << ',' << queries[i].y << ',' << queries[i].z << " expectedLeaf=" << leaf
                    << " actualLeaf=" << result.metadata.x << '\n';
        }
        uint32_t oldDiscontinuities = 0, continuousPairs = 0, continuousWeightPairs = 0;
        double maximumWeightJump = 0.0;
        float maximumOldJump = 0.0f, maximumNewJump = 0.0f;
        for (size_t first : transitionPairs)
        {
            const glm::vec3 a(queries[first]), b(queries[first + 2]);
            const uint32_t r = uint32_t(queries[first].w);
            const auto la = Oracle(layout, r, a, spacing), lb = Oracle(layout, r, b, spacing);
            if (la == GIInvalidAddress || lb == GIInvalidAddress || la == lb) continue;
            glm::vec3 normal(0.0f); normal[(first / 3u) % 3u] = ((first / 9u) & 1u) == 0u ? 1.0f : -1.0f;
            const float bias = float((first / 18u) % 4u) * 0.25f;
            const auto oldPosition = [&](glm::vec3 point, uint32_t leaf) {
                const auto cell = layout.Leaves()[leaf].minimumAndSpacing;
                return glm::clamp(point + normal * (std::max)(bias, cell.w * 0.35f), glm::vec3(cell), glm::vec3(cell) + cell.w);
            };
            const float oldJump = glm::length(oldPosition(a, la) - oldPosition(b, lb));
            const float newJump = glm::length(glm::vec3(results[first].samplePositionAndLeaf) - glm::vec3(results[first + 2].samplePositionAndLeaf));
            const float tolerance = 8.0f * std::numeric_limits<float>::epsilon() * (std::max)(1.0f, glm::length(a));
            if (newJump > glm::length(a - b) + tolerance) ++mismatches;
            maximumOldJump = (std::max)(maximumOldJump, oldJump); maximumNewJump = (std::max)(maximumNewJump, newJump);
            // 两侧查询来自不同叶；比较真实源地址的权重，不仅比较查到的几何位置。
            std::map<uint32_t, double> weights;
            for (uint32_t slot = 0; slot < 8; ++slot)
            {
                if (results[first].corners[slot] != GIInvalidAddress)
                    weights[results[first].corners[slot]] += results[first].weights[slot];
                if (results[first + 2].corners[slot] != GIInvalidAddress)
                    weights[results[first + 2].corners[slot]] -= results[first + 2].weights[slot];
            }
            const double weightTolerance = 0.00001 + glm::length(glm::dvec3(a) - glm::dvec3(b)) / spacing * 4.0;
            for (const auto& [probe, difference] : weights)
            {
                maximumWeightJump = (std::max)(maximumWeightJump, std::abs(difference));
                if (std::abs(difference) > weightTolerance) ++mismatches;
            }
            ++continuousWeightPairs;
            oldDiscontinuities += oldJump > glm::length(a - b) + (std::max)(tolerance, spacing * 0.01f);
            ++continuousPairs;
        }
        if (sparse && (continuousPairs == 0 || oldDiscontinuities == 0)) ++mismatches;
        std::cout << "[GIProbeLayoutGPU] " << (mismatches || validationErrors ? "FAIL " : "PASS ") << label
            << " queries=" << queries.size() << " probes=" << layout.Positions().size() << " leaves=" << layout.Leaves().size()
            << " checkedCorners=" << checkedCorners << " emptyOrOutside=" << invalidLeaves << " mismatches=" << mismatches
            << " sampleChecks=" << sampleChecks << " offsetCrossedLeaves=" << movedToAnotherLeaf
            << " transitionPairs=" << continuousPairs << " oldDiscontinuities=" << oldDiscontinuities
            << " maxOldJump=" << maximumOldJump << " maxNewJump=" << maximumNewJump
            << " checkedWeights=" << checkedWeights << " continuousWeightPairs=" << continuousWeightPairs << " maxWeightJump=" << maximumWeightJump
            << " cpuMismatches=" << cpuMismatches << " validationErrors=" << validationErrors << '\n';
        return mismatches == 0 && cpuMismatches == 0 && validationErrors == 0;
    }
}
namespace
{
    bool RunScrollingGPU()
    {
        VansGIScrollingGrid grid;
        std::string error;
        if (!grid.Initialize({9,10,11}, 0.75f, {-4.1f,-7.7f,2.1f}, error)) throw std::runtime_error(error);
        const std::array<glm::vec3,6> centers = {glm::vec3(-4.1f,-7.7f,2.1f), glm::vec3(-3.1f,-6.7f,1.1f),
            glm::vec3(-8.1f,-10.7f,-0.1f), glm::vec3(70,-99,30), glm::vec3(0.7499f,0,0), glm::vec3(0.7501f,0,0)};
        uint64_t samples = 0, corners = 0;
        float previousFade = 0, fadeJump = 0;
        for (uint32_t frame = 0; frame < centers.size(); ++frame)
        {
            std::vector<uint32_t> entering;
            if (!grid.Move(centers[frame], entering, error)) throw std::runtime_error(error);
            GIResolvedRegion region;
            region.scrolling = true; region.worldOnly = true; region.scrollOffset = grid.RingOffset(); region.blendCenter = grid.Center();
            region.volumeMin = grid.Minimum(); region.volumeSize = glm::vec3(grid.Dimensions())*grid.Spacing();
            region.gridDimensions = grid.Dimensions(); region.probeSpacing = grid.Spacing(); region.probeCount = grid.ProbeCount();
            region.volumeFadeDistance = 0.75f;
            std::vector<glm::vec4> queries;
            for (uint32_t id = 0; id < grid.ProbeCount(); ++id)
            {
                queries.emplace_back(grid.Position(id), 0.0f);
                queries.emplace_back(grid.Position(id) + glm::vec3(.2f,.37f,-.13f), 0.0f);
            }
            queries.emplace_back(-.85f,0,0,0); // 同一个接收点跨越离散滚动边界。
            const auto results = Dispatch(BuildGIProbeLayoutGPUData({region}, nullptr), queries);
            for (size_t query = 0; query < queries.size(); ++query)
            {
                const auto& value = results[query]; const glm::vec3 point(queries[query]);
                const auto expectedSample = glm::clamp(point, grid.Minimum()+0.5f*grid.Spacing(),
                    grid.Minimum()+(glm::vec3(grid.Dimensions())-0.5f)*grid.Spacing());
                const bool inside = glm::all(glm::greaterThanEqual(point,grid.BlendMinimum())) &&
                    glm::all(glm::lessThanEqual(point,grid.BlendMinimum()+grid.BlendSize()));
                if (value.metadata != glm::uvec4(GIInvalidAddress,inside?0u:GIInvalidAddress,8u,2u) ||
                    glm::length(glm::vec3(value.samplePositionAndLeaf)-expectedSample)>0.0001f ||
                    glm::length(glm::vec3(value.minimumAndSpacing)-grid.BlendMinimum())>0.0001f)
                    throw std::runtime_error("GPU scrolling bounds or envelope differ from CPU world grid");
                glm::vec3 reconstructed(0); float weightSum=0;
                for (uint32_t i=0;i<8;++i)
                {
                    const uint32_t id=value.corners[i];
                    if (id>=grid.ProbeCount() || glm::length(glm::vec3(value.positions[i])-grid.Position(id))>0.0001f ||
                        value.positions[i].w>0.0001f || value.weights[i]<0.0f)
                        throw std::runtime_error("GPU receiver candidates and ray origins disagree on recycled physical slots");
                    reconstructed+=glm::vec3(value.positions[i])*value.weights[i]; weightSum+=value.weights[i]; ++corners;
                }
                if (std::abs(weightSum-1.0f)>0.00001f || glm::length(reconstructed-expectedSample)>0.0001f)
                    throw std::runtime_error("GPU scrolling interpolation changed a linear world-space lighting field");
                const auto edge=glm::min(point-grid.BlendMinimum(),grid.BlendMinimum()+grid.BlendSize()-point);
                const float t=glm::clamp(std::min(edge.x,std::min(edge.y,edge.z))/region.volumeFadeDistance,0.0f,1.0f);
                if (std::abs(value.samplePositionAndLeaf.w-t*t*(3.0f-2.0f*t))>0.00001f)
                    throw std::runtime_error("GPU scrolling fade does not follow continuous camera envelope");
                ++samples;
            }
            if (frame==4) previousFade=results.back().samplePositionAndLeaf.w;
            if (frame==5) fadeJump=std::abs(results.back().samplePositionAndLeaf.w-previousFade);
        }
        if (fadeJump>0.001f) throw std::runtime_error("GPU scrolling one cell snaps fade to a new boundary");
        std::cout << "[GIProbeLayoutGPU] scrolling samples=" << samples << " corners=" << corners
            << " singleCellFadeJump=" << fadeJump << " validationErrors=" << validationErrors << '\n';
        return validationErrors==0;
    }
}
namespace
{
    std::vector<uint8_t> PackGIWork(const std::vector<glm::uvec4>& scheduling,const std::vector<glm::vec4>& lighting, glm::uvec4 arena=glm::uvec4(0,0,1,0))
    {
        if(scheduling.empty() || lighting.size()+1!=scheduling.size()) throw std::runtime_error("Invalid GI work fixture");
        std::vector<uint8_t> bytes(sizeof(GIProbeWorkHeader)+lighting.size()*sizeof(GIProbeWorkEntry));
        GIProbeWorkHeader header{};header.dispatch=scheduling[0];header.arena=arena;
        std::memcpy(bytes.data(),&header,sizeof(header));
        for(size_t i=0;i<lighting.size();++i)
        {
            const auto& item=scheduling[i+1];const auto& light=lighting[i];
            GIProbeWorkEntry entry{item,glm::floatBitsToUint(light)};
            std::memcpy(bytes.data()+sizeof(GIProbeWorkHeader)+i*sizeof(entry),&entry,sizeof(entry));
        }
        return bytes;
    }
}

namespace
{
    void RunFixedDistanceLayersGPU()
    {
        GIResolvedRegion domain;domain.mode=GIProbeRegionMode::Adaptive;
        domain.volumeMin={-4,-12,-4};domain.volumeSize={8,8,8};
        VansSceneGeometrySnapshot geometry;
        BuildQuery(geometry.opaque,{
            {{-4,-9.25f,-4},{-4,-9.25f,4},{4,-9.25f,4}},
            {{-4,-9.25f,-4},{4,-9.25f,4},{4,-9.25f,-4}},
            {{.75f,-12,-4},{.75f,-4,4},{.75f,-12,4},{1,0,0}},
            {{.75f,-12,-4},{.75f,-4,-4},{.75f,-4,4},{1,0,0}}});
        VansGIFixedWorldSettings settings;VansGIProbeLayout layout;std::string error;
        if(!layout.BuildFixedWorld(domain,settings,geometry,nullptr,19,error))throw std::runtime_error(error);
        const auto originalLayout = layout;
        if (!layout.RebindFixedWorldEpoch(20, error) || originalLayout.WorldKeys().front().sceneEpoch != 19 ||
            layout.WorldKeys().front().sceneEpoch != 20 || layout.Leaves().data() != originalLayout.Leaves().data())
            throw std::runtime_error("Fixed-world GPU fixture could not reuse immutable layout with isolated epoch");
        const auto leaf=std::find_if(layout.Leaves().begin(),layout.Leaves().end(),[](const auto& cell)
            {return cell.minimumAndSpacing.w==.5f;});
        if(leaf==layout.Leaves().end())throw std::runtime_error("Distance-layer fixture has no minimum-spacing cell");
        const glm::vec3 point=glm::vec3(leaf->minimumAndSpacing)+.25f;
        std::vector<std::vector<VansGIProbeAtlasResidency::Source>> sources(1);
        for(const auto& p:layout.Positions())sources[0].push_back({glm::vec3(p.positionAndSpacing),true});
        VansGIProbeAtlasResidency pool;
        if(!pool.Configure(sources,256u*1024u*1024u,256,error,true))throw std::runtime_error(error);
        if(pool.Placed(0).size()!=sources[0].size())throw std::runtime_error("Distance-layer fixture is not completely resident");
        auto packed=BuildGIProbeLayoutGPUData({domain},&layout);
        auto& packet=packed.state;
        const uint32_t directory=uint32_t(packet.size());packet[4].x=directory;
        const auto residency=pool.GPUData();packet.insert(packet.end(),residency.begin(),residency.end());
        const auto positions=layout.Positions();
        const uint32_t viewWord=directory+residency[2].z+4u;
        QueryResult transition{};
        for(float level:{0.f,.25f,.5f,.75f,.9999f,1.f,1.25f,1.5f,1.9999f,2.f,2.5f,3.f})
        {
            const float distance=8.f*std::exp2(level);
            packet[viewWord]=glm::floatBitsToUint(glm::vec4(point+glm::vec3(distance,0,0),.5f));
            const auto result=Dispatch(packed,{glm::vec4(point,-4.f)}).front();
            const float actualLevel=std::clamp(std::log2(distance/8.f),0.f,3.f);
            const float fine=.5f*std::exp2(std::floor(actualLevel));
            const float fraction=actualLevel-std::floor(actualLevel),weight=fraction*fraction*(3.f-2.f*fraction);
            if(std::abs(result.minimumAndSpacing.x-fine)>1e-5f ||
                std::abs(result.minimumAndSpacing.z-weight)>1e-4f ||
                (weight>0.f && std::abs(result.minimumAndSpacing.y-fine*2.f)>1e-5f))
                throw std::runtime_error("Fixed-world distance layers or continuous adjacent blend disagrees with independent oracle");
            for(uint32_t tap=0;tap<8;++tap)
                if(result.corners[tap]!=GIInvalidAddress && result.weights[tap]>0.f &&
                    glm::length(glm::vec3(positions[result.corners[tap]].positionAndSpacing)-glm::vec3(result.positions[tap]))>1e-6f)
                    throw std::runtime_error("Camera LOD changed a precomputed world position");
            if(level==.5f)transition=result;
        }
        // 一个未驻留细层角点必须退到完整父层，不能继续把它当成完整细层或放大剩余权重。
        packet[viewWord]=glm::floatBitsToUint(glm::vec4(point+glm::vec3(8.f*std::sqrt(2.f),0,0),.5f));
        const uint32_t missing=transition.corners[0];
        if(missing==GIInvalidAddress)throw std::runtime_error("Distance-layer fixture has no weighted corner");
        packet[directory+residency[0].x+missing/4u][missing%4u]=GIInvalidAddress;
        const auto fallback=Dispatch(packed,{glm::vec4(point,-4.f)}).front();
        if(fallback.minimumAndSpacing.x<1.f || fallback.minimumAndSpacing.z!=0.f)
            throw std::runtime_error("Incomplete fine stencil did not select a complete coarse fallback");
        packet[directory+residency[0].x+missing/4u][missing%4u]=pool.Slot(0,missing);
        packet[viewWord]=glm::floatBitsToUint(glm::vec4(point+glm::vec3(8,0,0),.5f));
        const uint32_t dependencies=directory+residency[2].w;
        std::vector<glm::uvec4> registered;
        const auto dependencyResult=Dispatch(packed,{glm::vec4(point,-5.f),glm::vec4(point,-5.f)},&registered);
        std::set<uint32_t> expected,actual;
        for(uint32_t i=0;i<8;++i)
        {
            if(dependencyResult.front().corners[i]!=GIInvalidAddress && dependencyResult.front().weights[i]>0.f)
                expected.insert(dependencyResult.front().corners[i]);
        }
        std::cout<<"[GITransportRequestsGPU] registered="<<registered[dependencies].x<<" expectedUnique="<<expected.size()
            <<" overflow="<<registered[dependencies].w<<'\n';
        if(expected.size()<2 || registered[dependencies].x!=expected.size() || registered[dependencies].w!=0u)
            throw std::runtime_error("Concurrent transport support requests were not deduplicated");
        for(uint32_t i=0;i<registered[dependencies].x;++i)actual.insert(registered[dependencies+1u+i/4u][i%4u]);
        if(actual!=expected)throw std::runtime_error("Transport support request keys differ from sampled neighbors");
        const uint32_t limited=uint32_t(expected.size()/2u);
        packet[dependencies].y=limited;
        Dispatch(packed,{glm::vec4(point,-5.f),glm::vec4(point,-5.f)},&registered);
        if(registered[dependencies].x!=expected.size() || registered[dependencies].w!=expected.size()-limited ||
            registered[dependencies+1u+limited/4u][limited%4u]!=GIInvalidAddress)
            throw std::runtime_error("Transport request overflow was not bounded or accounted");
        std::cout<<"[GITransportRequestsGPU] PASS concurrentDedup=1 actualKeys=1 boundedOverflow=1\n";
        std::cout<<"[GIFixedDistanceLayersGPU] PASS levels=12 adjacentBlend=1 immutablePositions=1 coldFineFallback=1 reusedLayoutNewEpoch=1 validationErrors="
            <<validationErrors<<'\n';
    }
}

bool TestGIProbeLayoutGpuContract()
{
    try
    {
        validationErrors = 0;
        RunFixedDistanceLayersGPU();
        {
            const std::vector<glm::vec4> probes{
                {0,0,50,-1}, {10.5f,0,50,-1}, {11.1f,0,50,-1},
                {-10.5f,0,50,-1}, {-11.1f,0,50,-1}, {0,10.5f,50,-1},
                {0,11.1f,50,-1}, {0,-10.5f,50,-1}, {0,-11.1f,50,-1},
                {0,0,-0.5f,-1}, {0,0,-2,-1}, {0,0,100.5f,-1}, {0,0,102,-1}};
            const std::array<bool,13> visible{true,true,false,true,false,true,false,true,false,true,false,true,false};
            VansGIProbeLayoutGPUData empty;
            empty.state.resize(5,glm::uvec4(0));
            const auto results=Dispatch(empty,probes);
            for(size_t i=0;i<results.size();++i)
            {
                const auto expectedCategory=visible[i]?0u:6u;
                if(results[i].metadata!=glm::uvec4(visible[i]?1u:0u,expectedCategory,expectedCategory*32u+12u,1u))
                    throw std::runtime_error("GI queue view/support/age priority mismatch at probe "+std::to_string(i));
            }
            std::cout << "[GIQueuePolicyGPU] PASS: far view, six support planes, visible cold priority, age before distance\n";
            std::vector<glm::vec4> surfaces;
            for(float mode:{-2.0f,-3.0f})for(const auto normal:{glm::vec3(1,0,0),glm::vec3(-1,0,0),
                glm::vec3(0,1,0),glm::vec3(0,-1,0),glm::vec3(0,0,1),glm::vec3(0,0,-1)})
                surfaces.emplace_back(normal,mode);
            const auto tangents=Dispatch(empty,surfaces);
            for(size_t i=0;i<tangents.size();++i)
            {
                const auto geometric=glm::vec3(surfaces[i]);
                const auto tangent=glm::normalize(glm::cross(std::abs(geometric.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0),geometric));
                const auto expectedFallback=surfaces[i].w < -2.5f ? .6f*tangent+.8f*geometric : geometric;
                if(glm::length(glm::vec3(tangents[i].minimumAndSpacing)-geometric)>1e-5f ||
                    std::abs(tangents[i].minimumAndSpacing.w-.01f)>1e-5f ||
                    glm::length(glm::vec3(tangents[i].samplePositionAndLeaf)-expectedFallback)>1e-5f)
                    throw std::runtime_error("GI surface derivative crossed a hard edge or replaced a valid geometric normal");
            }
            std::cout << "[GISurfaceDerivativeGPU] PASS: six orientations, adjoining wall rejected, material-normal tilt preserved, degenerate fallback\n";
        }
        bool passed = RunScrollingGPU();
        passed = RunCase("regular_off", 0.5f, glm::vec3(0), false) && passed;
        passed = RunCase("adaptive_0.5", 0.5f, glm::vec3(0), true) && passed;
        passed = RunCase("mixed_uniform_adaptive", 0.5f, glm::vec3(0), true, true) && passed;
        passed = RunCase("mixed_uniform_first", 0.5f, glm::vec3(0), true, true, true) && passed;
        passed = RunCase("adaptive_0.3", 0.3f, glm::vec3(0), true) && passed;
        passed = RunCase("offset_0.125", 0.125f, {1024.25f, -64.5f, -256.375f}, true) && passed;
        passed = RunCase("fixed_world_3_levels",0.5f,glm::vec3(0),true,false,false,3) && passed;
        passed = RunCase("fixed_world_4_levels",0.5f,glm::vec3(0),true,false,false,4) && passed;
        return passed;
    }
    catch (const std::exception& error) { std::cerr << "[GIProbeLayoutGPU] FAIL: " << error.what() << '\n'; return false; }
}
bool TestGIProbeSamplingGpuContract()
{
    try
    {
        validationErrors = 0;
        RunParentFallbackCase();
        bool passed = RunSamplingCase("directional_0.5", 0.5f, glm::vec3(0));
        passed = RunSamplingCase("directional_0.3", 0.3f, glm::vec3(0)) && passed;
        passed = RunSamplingCase("directional_offset_0.125", 0.125f, {128.25f,-64.5f,-96.375f}) && passed;
        passed = RunSamplingCase("layered_16x16",0.3f,glm::vec3(0),true) && passed;
        return passed && validationErrors == 0;
    }
    catch (const std::exception& error) { std::cerr << "[GIProbeSamplingGPU] FAIL: " << error.what() << '\n'; return false; }
}
namespace
{
    glm::dvec3 RegressionOctahedralDirection(uint32_t ray, uint32_t rays)
    {
        const uint32_t size = uint32_t(std::sqrt(double(rays)));
        const double u = 2.0 * (double(ray % size) + .5) / double(size) - 1.0;
        const double v = 2.0 * (double(ray / size) + .5) / double(size) - 1.0;
        const double y = 1.0 - std::abs(u) - std::abs(v);
        return glm::normalize(y >= 0 ? glm::dvec3(u, y, v) :
            glm::dvec3(std::copysign(1.0 - std::abs(v), u), y, std::copysign(1.0 - std::abs(u), v)));
    }

    // 完整发布不因 relocation 中断；实体内部禁止贡献，逃出后恢复，薄片不误判。
    // 命中来自解析射线/平面相交，状态与反馈由正式 GPU shader 计算。
    void RunGIProbePublicationRegression()
    {
        GPU gpu; InitializeGPU(gpu);
        constexpr uint32_t floorCount = 128, workCount = 132, stateCount = 133, rays = 400;
        std::vector<SamplingState> states(stateCount);
        states.back().relocation = {3,4,5,.75f}; states.back().distance = {6,7,8,9};
        states.back().metadata = {1,10,11,12};
        const auto untouched = states.back();
        std::vector<float> hitT(workCount*rays,-1.0f);
        std::vector<glm::uvec2> normals(workCount*rays);
        const auto facing = [](float sign) {
            return glm::uvec2(glm::packHalf2x16({0,1}),glm::packHalf2x16({0,sign}));
        };
        std::vector<glm::uvec4> work(workCount+1u);
        work[0] = {workCount,rays,0,1};
        std::vector<glm::vec4> workLighting(workCount,glm::vec4(0));
        auto packedWork=PackGIWork(work,workLighting);
        std::vector<glm::uvec4> layout(10u,glm::uvec4(0)), topology(stateCount*2u,glm::uvec4(0));
        layout[0] = {1,1,5,0}; layout[8]={0,1,0,stateCount};
        for(uint32_t i=0;i<stateCount;++i) topology[i*2u]=glm::floatBitsToUint(glm::vec4(0,0,0,.5f));
        gpu.layoutBinding=4;
        gpu.Buffer(11,topology.size()*sizeof(glm::uvec4),topology.data());
        const std::vector<VkDeviceSize> sizes={hitT.size()*4u,normals.size()*8u,states.size()*sizeof(SamplingState),
            packedWork.size(),layout.size()*16u,workCount*sizeof(GIProbeFeedback)};
        gpu.Buffer(0,sizes[0],hitT.data()); gpu.Buffer(1,sizes[1],normals.data()); gpu.Buffer(2,sizes[2],states.data());
        gpu.Buffer(3,sizes[3],packedWork.data()); gpu.Buffer(4,sizes[4],layout.data()); gpu.Buffer(5,sizes[5],nullptr);
        VkDescriptorSet set;
        CreateCompute(gpu,set,sizes,EngineShaderPath("GIProbeState/GIProbeStatecomp.spv"),112u);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex=gpu.queueFamily; pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"publication command pool");
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool=gpu.commands;allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;allocation.commandBufferCount=1;
        VkCommandBuffer command;Require(vkAllocateCommandBuffers(gpu.device,&allocation,&command),"publication command");
        std::array<glm::vec4,7> constants={glm::vec4(.5f,.5f,.5f,0),glm::vec4(41,41,39,rays),
            glm::vec4(0),glm::vec4(0),glm::vec4(1,2,8,0),glm::vec4(.97f,.95f,12,2),glm::vec4(300,0,0,0)};
        uint32_t movingPublications=0;
        for(uint32_t iteration=0;iteration<32;++iteration)
        {
            const auto before=states;
            std::fill(hitT.begin(),hitT.end(),-1.0f);
            std::fill(normals.begin(),normals.end(),facing(1.0f));
            for(uint32_t probe=0;probe<workCount;++probe)
            {
                work[probe+1] = {probe,glm::floatBitsToUint(iteration%2?10.0f:.016f),iteration,iteration?0u:GIWorkResetGeometry};
                for(uint32_t ray=0;ray<rays;++ray)
                {
                    const auto index=probe*rays+ray;
                    if(probe<floorCount)
                    {
                        const double heights[]={.01,.025,.05,.35};
                        const auto direction=RegressionOctahedralDirection(ray,rays);
                        const double distance=direction.y<0?-(heights[probe%4]+states[probe].relocation.y)/direction.y:301.0;
                        if(distance>=.001 && distance<=300.0)hitT[index]=float(distance);
                    }
                    else if(probe==128 && ray<2) // 一背面、一正面、其余 miss，探针位于开放空间。
                    { hitT[index]=10.0f; normals[index]=facing(ray?1.0f:-1.0f); }
                    else if(probe==129 && iteration<16) // 前半段位于实体内，后半段逃出，更新和发布均继续。
                    { hitT[index]=.01f; normals[index]=facing(-1.0f); }
                    else if(probe==131) // 薄片的命中不提供封闭实体背面证据。
                    { hitT[index]=.01f; normals[index]=facing(0.0f); }
                }
            }
            packedWork=PackGIWork(work,workLighting);
            for(size_t slot:{0u,1u,3u})
            {
                const void* input=slot==0?static_cast<void*>(hitT.data()):slot==1?static_cast<void*>(normals.data()):static_cast<void*>(packedWork.data());
                void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[slot],0,sizes[slot],0,&mapped),"publication upload");
                std::memcpy(mapped,input,size_t(sizes[slot]));vkUnmapMemory(gpu.device,gpu.memories[slot]);
            }
            Require(vkResetCommandBuffer(command,0),"publication reset");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};Require(vkBeginCommandBuffer(command,&begin),"publication begin");
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
            vkCmdPushConstants(command,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,112,constants.data());
            vkCmdDispatch(command,workCount,1,1);
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0,1,&barrier,0,nullptr,0,nullptr);
            Require(vkEndCommandBuffer(command),"publication end");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
            Require(vkQueueSubmit(gpu.queue,1,&submit,VK_NULL_HANDLE),"publication submit");Require(vkQueueWaitIdle(gpu.queue),"publication wait");
            std::vector<GIProbeFeedback> feedback(workCount);
            for(size_t slot:{2u,5u})
            {
                void* destination=slot==2?static_cast<void*>(states.data()):static_cast<void*>(feedback.data());
                void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[slot],0,sizes[slot],0,&mapped),"publication readback");
                std::memcpy(destination,mapped,size_t(sizes[slot]));vkUnmapMemory(gpu.device,gpu.memories[slot]);
            }
            if(std::memcmp(&states.back(),&untouched,sizeof(untouched)))throw std::runtime_error("publication touched unscheduled state");
            for(uint32_t probe=0;probe<workCount;++probe)
            {
                if(states[probe].metadata.x!=1u||feedback[probe].status!=GIProbeComplete||
                    states[probe].relocation.w!=(probe==129 && iteration<16 ? 0.0f : 1.0f)||states[probe].metadata.z!=rays)
                    throw std::runtime_error("placed probe lost publication during relocation or backface hits");
                if(probe==129 && (states[probe].metadata.w!=(iteration<16?rays:0u) || std::abs(states[probe].distance.w-(iteration<16?1.0f:0.0f))>2e-6f))
                    throw std::runtime_error("backface diagnostic was lost while preserving publication");
                if(glm::vec3(states[probe].distance)!=glm::vec3(before[probe].relocation))
                    throw std::runtime_error("published atlas origin differs from actual ray origin");
                const float movement = glm::length(glm::vec3(states[probe].relocation) - glm::vec3(states[probe].distance));
                if (probe == 128 && movement > 1e-6f)
                    throw std::runtime_error("Distant backface moved a probe in open space");
                if (probe < floorCount && movement > .001f)
                {
                    ++movingPublications;
                    if (iteration >= 24u) throw std::runtime_error("Static plane relocation did not converge");
                }
                if (glm::length(glm::vec3(states[probe].relocation)) > .5f * .45001f)
                    throw std::runtime_error("Relocation exceeded spatial bound");
            }
        }
        if(!movingPublications)throw std::runtime_error("publication fixture did not exercise moving probes");
        std::cout<<"[GIProbePublicationGPU] 131 placed probes x32 updates, published=131/131 each update; moving publications="
            <<movingPublications<<"; sparse distant backfaces, solid interior, sky, atlas origin and untouched state PASS\n";
    }
}


bool TestGIProbePublicationGpuContract()
{
    try { validationErrors=0; RunGIProbePublicationRegression(); return validationErrors==0; }
    catch(const std::exception& error) { std::cerr<<"[GIProbePublicationGPU] FAIL: "<<error.what()<<'\n'; return false; }
}

bool TestGIProbeFeedbackGpuContract()
{
    try
    {
        validationErrors = 0;
        for(bool world : {false,true})
        {
            GPU gpu; InitializeGPU(gpu);
            struct alignas(16) State { glm::vec4 relocation, distance; glm::uvec4 metadata; };
            static_assert(sizeof(State) == 48);
            std::array<State,4> states{};
            states[0] = {{0,0,0,0.9375f}, {1,1,1,0}, {1,0,15,8}};
            states[3] = {{3,4,5,0.75f}, {6,7,8,9}, {1,10,11,12}};
            const State untouched = states[3];
            std::vector<float> positions(1200, 0.05f); // 小于 0.1 × spacing 的局部间隙。
            std::vector<glm::uvec2> normals(1200);
            std::vector<glm::uvec2> radiance(1200);
            const auto half = [](glm::vec4 value) {
                return glm::uvec2(glm::packHalf2x16(glm::vec2(value)), glm::packHalf2x16(glm::vec2(value.z,value.w)));
            };
            for (uint32_t ray=0; ray<1200; ++ray)
            {
                normals[ray]=half({0,1,0,ray>=400 && ray<800 ? 1.0f : -1.0f});
                radiance[ray]=half({1,2,3,1});
            }
            std::vector<glm::uvec4> work = {{3,400,0,1},
                {0,glm::floatBitsToUint(1.0f),3,0}, {1,0,7,0}, {2,0,8,0}};
            std::vector<glm::vec4> workLighting(3,glm::vec4(0));
            auto packedWork=PackGIWork(work,workLighting);
            std::vector<glm::uvec4> layout(10,glm::uvec4(0)), topology(8,glm::uvec4(0));
            layout[0]={1,1,5,0}; layout[8]={0,1,0,4};
            for (uint32_t probe=0; probe<4; ++probe) topology[probe*2]=glm::floatBitsToUint(glm::vec4(0,0,0,1));
            gpu.layoutBinding=4;
            gpu.Buffer(11,topology.size()*sizeof(glm::uvec4),topology.data());
            const std::vector<VkDeviceSize> sizes={positions.size()*4u,normals.size()*8u,sizeof(states),
                packedWork.size(),layout.size()*16u,3u*sizeof(GIProbeFeedback),radiance.size()*8u};
            gpu.Buffer(0,sizes[0],positions.data()); gpu.Buffer(1,sizes[1],normals.data());
            gpu.Buffer(2,sizes[2],states.data()); gpu.Buffer(3,sizes[3],packedWork.data()); gpu.Buffer(4,sizes[4],layout.data());
            gpu.Buffer(5,sizes[5],nullptr); gpu.Buffer(6,sizes[6],radiance.data());gpu.Buffer(7,sizes[5],nullptr);
            VkDescriptorSet set;
            const auto shaderPath=EngineShaderPath(
                world ? "GIWorld/GIWorldStatecomp.spv" : "GIProbeState/GIProbeStatecomp.spv");
            CreateCompute(gpu,set,sizes,shaderPath,112u);
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.queueFamilyIndex=gpu.queueFamily; pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"feedback command pool");
            VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocation.commandPool=gpu.commands; allocation.commandBufferCount=1; allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            VkCommandBuffer command; Require(vkAllocateCommandBuffers(gpu.device,&allocation,&command),"feedback command");
            const std::array<glm::vec4,7> constants={glm::vec4(1,1,1,0),glm::vec4(4,1,1,400),
                glm::vec4(0,2,16,0),glm::vec4(0),glm::vec4(0),glm::vec4(0),glm::vec4(10,0,0,0)};
            const auto read = [&](size_t slot, void* destination, size_t bytes) {
                void* memory; Require(vkMapMemory(gpu.device,gpu.memories[slot],0,bytes,0,&memory),"feedback map read");
                std::memcpy(destination,memory,bytes); vkUnmapMemory(gpu.device,gpu.memories[slot]);
            };
            const auto upload = [&](size_t slot, const void* source, size_t bytes) {
                void* memory; Require(vkMapMemory(gpu.device,gpu.memories[slot],0,bytes,0,&memory),"feedback map update");
                std::memcpy(memory,source,bytes); vkUnmapMemory(gpu.device,gpu.memories[slot]);
            };
            const uint32_t qualityBegin=world?33u:3u;
            for (uint32_t phase=0; phase<qualityBegin+4u; ++phase)
            {
                const bool quality=phase>=qualityBegin;
                const uint32_t qualityStep=quality?phase-qualityBegin:0u;
                const bool startup=quality&&(qualityStep==0u||qualityStep==3u);
                const uint32_t failureReasons[]={GIProbeHeightBudget,GIProbeVoxelPage,GIProbeVoxelBudget,GIProbeVoxelCoverage,GIProbePrimaryFailureMask};
                const uint32_t primaryFailure=world && phase>=2 && phase<7?failureReasons[phase-2]:world&&phase==17?uint32_t(GIProbeVoxelPage):0u;
                const uint32_t primaryLightingFailure=world && phase>=24 && phase<29?failureReasons[phase-24]:world&&phase==29?uint32_t(GIProbeVoxelBudget):
                    world&&quality&&qualityStep==1u?uint32_t(GIProbeVoxelPage):0u;
                const uint32_t auxiliaryFailure=world&&phase==29?uint32_t(GIProbeVoxelPage):world && phase>=7 && phase<12?failureReasons[phase-7]:world&&(phase==15||phase==16||phase==18||phase==19||phase==21||phase==23)?uint32_t(GIProbeVoxelBudget):0u;
                const bool combined=world && phase==12;
                const uint32_t failure=primaryFailure | primaryLightingFailure | (auxiliaryFailure<<4u) |
                    (combined?uint32_t(GIProbeVoxelPage|GIProbeHeightBudget|GIProbeScatterVoxelBudget|GIProbeScatterVoxelCoverage):0u);
                if(world&&phase==19)states[1].relocation.x+=.1f;
                if(world&&phase==21)states[1].metadata=glm::uvec4(0u);
                if(quality&&qualityStep==3u)states[1].relocation.x+=.1f;
                const auto retained=states;
                if((world&&phase>=15)||quality)upload(2,states.data(),sizeof(states));
                if (phase)
                {
                    work[0]={1,400,0,1}; work[1]={1,0,8+phase,phase==(world?14u:2u)?0u:GIWorkResetGeometry};
                    if(world&&phase>=15)work[1].w=phase==18?GIWorkResetGeometry:0u;
                    if(quality)work[1].w=startup?(GIWorkResetGeometry|8u):0u;
                    packedWork=PackGIWork(work,workLighting);
                    upload(3,packedWork.data(),sizes[3]);
                    for (auto& normal:normals) normal=half({0,1,0,1});
                    if(world && phase>=31 && phase<=32)
                        for(auto& normal:normals)normal=half({0,1,0,phase==31?-2.0f:-3.0f});
                    upload(1,normals.data(),sizes[1]);
                    std::fill(positions.begin(), positions.end(), 2.0f);
                    if(primaryFailure)positions[17]=-2.0f-float(primaryFailure);
                    std::fill(radiance.begin(),radiance.end(),half({1,2,3,1}));
                    if(auxiliaryFailure)radiance[255]=half({1,2,3,-float(auxiliaryFailure<<4u)});
                    if(primaryLightingFailure)radiance[254]=half({1,2,3,-float(primaryLightingFailure)});
                    if(combined)
                    {
                        positions[17]=-2.0f-float(GIProbeVoxelPage);positions[35]=-2.0f-float(GIProbeHeightBudget);
                        radiance[40]=half({1,2,3,-float(GIProbeScatterVoxelBudget)});radiance[255]=half({1,2,3,-float(GIProbeScatterVoxelCoverage)});
                    }
                    upload(0,positions.data(),sizes[0]);
                    upload(6,radiance.data(),sizes[6]);
                }
                Require(vkResetCommandBuffer(command,0),"reset feedback command");
                VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                Require(vkBeginCommandBuffer(command,&begin),"begin feedback command");
                VkMemoryBarrier previous{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                previous.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                previous.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&previous,0,nullptr,0,nullptr);
                vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
                vkCmdPushConstants(command,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,112,constants.data());
                vkCmdDispatch(command,work[0].x,1,1);
                VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,
                    0,1,&barrier,0,nullptr,0,nullptr);
                VkBufferCopy copy{0,0,work[0].x*sizeof(GIProbeFeedback)};
                vkCmdCopyBuffer(command,gpu.buffers[5],gpu.buffers[7],1,&copy);
                barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
                Require(vkEndCommandBuffer(command),"end feedback command");
                VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence;
                Require(vkCreateFence(gpu.device,&fenceInfo,nullptr,&fence),"feedback fence");
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount=1; submit.pCommandBuffers=&command;
                Require(vkQueueSubmit(gpu.queue,1,&submit,fence),"submit feedback");
                Require(vkWaitForFences(gpu.device,1,&fence,VK_TRUE,UINT64_MAX),"wait feedback completion");
                vkDestroyFence(gpu.device,fence,nullptr);
                std::array<GIProbeFeedback,3> feedback{};
                read(7,feedback.data(),sizeof(feedback)); read(2,states.data(),sizeof(states));
                if (std::memcmp(&states[3],&untouched,sizeof(State))) throw std::runtime_error("feedback changed untouched physical probe");
                if (!phase)
                {
                    for (uint32_t i=0;i<3;++i)
                    {
                        if (feedback[i].probeIndex!=i || feedback[i].status!=GIProbeComplete ||
                            feedback[i].directionCount!=((work[1+i].w&8u)!=0u?100u:work[0].y) || feedback[i].originSeed!=work[1+i].z ||
                            states[i].metadata.x!=1u || states[i].relocation.w!=(i==1?1.0f:0.0f) ||
                            states[i].metadata.w!=(i==1?0u:400u))
                            throw std::runtime_error("complete update publication or packed ray offset mismatch");
                    }
                }
                else if(quality)
                {
                    if(failure)
                    {
                        if(feedback[0].status!=failure || std::memcmp(states.data(),retained.data(),sizeof(states)) || states[1].metadata.z!=100u)
                            throw std::runtime_error("Failed upgraded lighting changed the published 100-direction sphere");
                    }
                    else if(feedback[0].status!=(GIProbeComplete|(startup?GIProbeStartup:0u)) ||
                        states[1].metadata.x!=1u || states[1].metadata.z!=(startup?100u:400u))
                        throw std::runtime_error("Startup, upgrade recovery or relocation lost published angular quality");
                }
                else if(world && phase>=31)
                {
                    const float expected=phase==31?0.0f:1.0f;
                    if(feedback[0].status!=GIProbeComplete || states[1].metadata.x!=1u ||
                        states[1].relocation.w!=expected || std::abs(states[1].distance.w-(1.0f-expected))>1e-5f)
                        throw std::runtime_error("Terrain closed backface and voxel thin backface classification were conflated");
                }
                else if(failure)
                {
                    if(feedback[0].probeIndex!=1 || feedback[0].status!=failure || feedback[0].originSeed!=work[1].z ||
                        std::memcmp(states.data(),retained.data(),sizeof(states)))
                        throw std::runtime_error("World failure reason lost identity or overwrote published state");
                }
                else if (feedback[0].probeIndex!=1 || feedback[0].status!=GIProbeComplete || states[1].metadata.x!=1 ||
                    states[1].metadata.z!=400u || std::abs(states[1].relocation.w-1.0f)>1e-6f)
                    throw std::runtime_error("complete publication lost its actual direction count or geometry qualification");
            }
        }
        std::cout<<"[GIProbeFeedbackGPU] "<<(validationErrors?"FAIL":"PASS")
            <<" production hardware/world state shaders, complete 100/400 direction quality, upgrade-failure retention/recovery and relocation; backface/reset/primary/auxiliary failure contracts; validationErrors="
            <<validationErrors<<'\n';
        return validationErrors==0;
    }
    catch (const std::exception& error) { std::cerr<<"[GIProbeFeedbackGPU] FAIL: "<<error.what()<<'\n'; return false; }
}

namespace
{
    struct alignas(16) RectGeometryQuery
    {
        VansRectLightGPU light;
        glm::vec4 position;
        glm::vec4 normal;
    };
    struct alignas(16) RectGeometryResult
    {
        glm::vec4 geometry;
        glm::uvec4 rectTile;
        glm::uvec4 spotTile;
        glm::uvec4 pointTile;
        glm::vec4 ltcComparison;
    };
    static_assert(sizeof(RectGeometryQuery)==128 && sizeof(RectGeometryResult)==80);

    // 独立面积求积：不使用球面边积分、半球裁剪或生产方向映射。
    double RectAreaReference(const RectGeometryQuery& query, uint32_t resolution)
    {
        const auto& light=query.light;
        const glm::dvec3 center(light.m_Position),right(light.m_Right),up(light.m_Up);
        const glm::dvec3 emitterNormal(light.m_Normal),position(query.position),normal(query.normal);
        const double stepX=2.0*light.m_HalfWidth/resolution,stepY=2.0*light.m_HalfHeight/resolution;
        double sum=0.0;
        for (uint32_t y=0;y<resolution;++y) for (uint32_t x=0;x<resolution;++x)
        {
            const auto source=center+right*(-double(light.m_HalfWidth)+(double(x)+.5)*stepX)+
                up*(-double(light.m_HalfHeight)+(double(y)+.5)*stepY);
            const auto delta=source-position;
            const double squared=glm::dot(delta,delta);
            const auto direction=delta/std::sqrt(squared);
            const double receiver=std::max(glm::dot(normal,direction),0.0);
            const double emitting=glm::dot(emitterNormal,-direction);
            const double sourceCosine=light.m_TwoSided>.5f?std::abs(emitting):std::max(emitting,0.0);
            sum+=receiver*sourceCosine/squared;
        }
        return sum*stepX*stepY/std::acos(-1.0);
    }

    void RunRectLightGeometryGPURegression()
    {
        std::vector<RectGeometryQuery> queries;
        std::vector<std::string> names;
        auto append=[&](const char* name,const VansRectLight& author,glm::vec3 position,glm::vec3 normal)
        {
            VansRectLightGPU light{};
            if (!VansLightManager::BuildPreparedRectLight(author,light))
                throw std::runtime_error(std::string("Rect test author rejected: ")+name);
            queries.push_back({light,glm::vec4(position,0),glm::vec4(glm::normalize(normal),0)});
            names.emplace_back(name);
        };
        VansRectLight base{}; base.m_LuminousFluxLumens=1000; base.m_Range=1000000;
        base.m_HalfWidth=base.m_HalfHeight=1;
        append("front",base,{0,0,2},{0,0,-1});
        append("receiver-back",base,{0,0,2},{0,0,1});
        append("emitter-back",base,{0,0,-2},{0,0,1});
        append("horizon-cross",base,{.25f,0,2},{1,0,-.08f});
        append("grazing",base,{0,0,2},{1,0,-.0001f});
        auto two=base; two.m_TwoSided=1;
        const size_t twoFront=queries.size(); append("two-sided-front",two,{0,0,2},{0,0,-1});
        const size_t twoBack=queries.size(); append("two-sided-back",two,{0,0,-2},{0,0,1});
        auto nearbyPanel=base; nearbyPanel.m_HalfWidth=nearbyPanel.m_HalfHeight=5;
        append("large-near",nearbyPanel,{0,0,.1f},{0,0,-1});
        auto rotated=base; rotated.m_Right={.8f,.6f,0}; rotated.m_Up={-.6f,.8f,0};
        append("rotated",rotated,{.2f,-.3f,2.5f},{-.1f,.15f,-1});
        auto distantPanel=base; distantPanel.m_HalfWidth=distantPanel.m_HalfHeight=.1f;
        const size_t farFirst=queries.size(); append("far-distance-a",distantPanel,{0,0,5},{0,0,-1});
        const size_t farSecond=queries.size(); append("far-distance-b",distantPanel,{0,0,10},{0,0,-1});
        auto area=distantPanel; area.m_HalfWidth=area.m_HalfHeight=.2f;
        const size_t areaLarger=queries.size(); append("same-flux-larger",area,{0,0,10},{0,0,-1});
        auto scale=distantPanel; scale.m_WorldScale={2,2};
        const size_t scaled=queries.size(); append("same-flux-scaled",scale,{0,0,10},{0,0,-1});
        auto limited=base; limited.m_Range=4;
        append("range-window",limited,{0,0,2},{0,0,-1});
        append("range-boundary",limited,{0,0,4},{0,0,-1});
        append("outside-range",limited,{0,0,5},{0,0,-1});

        // Empty, sparse (crossing 32-bit word boundaries), and completely full tiles.
        // The same test exercises the last uploaded Point/Spot/Rect index without overflow.
        std::array<uint32_t,4*TILE_LIGHT_HEADER_WORD_COUNT> headers{};
        std::array<uint32_t,4*TILE_LIGHT_WORDS_PER_TILE> indices{};
        std::array<std::array<glm::uvec4,3>,4> expected{};
        const uint32_t capacities[]={LIGHT_MAX_POINT_COUNT,LIGHT_MAX_SPOT_COUNT,LIGHT_MAX_RECT_COUNT};
        const uint32_t wordOffsets[]={0,TILE_LIGHT_POINT_WORDS,TILE_LIGHT_POINT_WORDS+TILE_LIGHT_SPOT_WORDS};
        for (uint32_t tile=0;tile<4;++tile)
            for (uint32_t type=0;type<3;++type)
            {
                const uint32_t offset=tile*TILE_LIGHT_WORDS_PER_TILE+wordOffsets[type];
                headers[tile*TILE_LIGHT_HEADER_WORD_COUNT+2*type]=offset;
                auto& summary=expected[tile][type]; summary={0,UINT32_MAX,0,0};
                for (uint32_t light=0;light<capacities[type];++light)
                {
                    const bool sparse=light==0||light==31||light==32||light==63||light==64||light==93||light==127||
                        light==255||light==256||light==470||light==471||light==511;
                    // 第四格对应 DemoHall2 的 471 盏面光；另保留满 512 位及跨 word 稀疏覆盖。
                    if (tile==0 || (tile==1 && !sparse) || (tile==3 && light>=471)) continue;
                    indices[offset+light/32] |= 1u<<(light%32);
                    ++summary.x; summary.y=light; summary.z+=light;
                }
                headers[tile*TILE_LIGHT_HEADER_WORD_COUNT+2*type+1]=summary.x;
            }
        GPU gpu; InitializeGPU(gpu);
        std::vector<VkDeviceSize> sizes(11,sizeof(glm::uvec4));
        sizes[0]=queries.size()*sizeof(RectGeometryQuery);
        sizes[1]=queries.size()*sizeof(RectGeometryResult);
        sizes[9]=sizeof(headers); sizes[10]=sizeof(indices);
        for (size_t slot=0;slot<sizes.size();++slot)
        {
            const void* input=slot==0?static_cast<const void*>(queries.data()):
                slot==9?static_cast<const void*>(headers.data()):slot==10?static_cast<const void*>(indices.data()):nullptr;
            gpu.Buffer(slot,sizes[slot],input);
        }
        VkDescriptorSet set;
        const auto shader=ShaderPath().parent_path().parent_path()/"RectLighting/RectLightGeometryContractcomp.spv";
        CreateCompute(gpu,set,sizes,shader,sizeof(uint32_t));
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pool.queueFamilyIndex=gpu.queueFamily;
        Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"Rect command pool");
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool=gpu.commands; allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocation.commandBufferCount=1;
        VkCommandBuffer command;Require(vkAllocateCommandBuffers(gpu.device,&allocation,&command),"Rect command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};Require(vkBeginCommandBuffer(command,&begin),"Rect begin");
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
        const uint32_t count=uint32_t(queries.size());
        vkCmdPushConstants(command,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(count),&count);
        vkCmdDispatch(command,(count+63)/64,1,1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        Require(vkEndCommandBuffer(command),"Rect end");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
        Require(vkQueueSubmit(gpu.queue,1,&submit,VK_NULL_HANDLE),"Rect submit");Require(vkQueueWaitIdle(gpu.queue),"Rect wait");
        void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[1],0,sizes[1],0,&mapped),"Rect readback");
        std::vector<RectGeometryResult> results(count);std::memcpy(results.data(),mapped,size_t(sizes[1]));vkUnmapMemory(gpu.device,gpu.memories[1]);
        double maximumRelativeError=0.0;
        for (uint32_t i=0;i<count;++i)
        {
            if (results[i].ltcComparison.x>3e-6f || results[i].ltcComparison.y!=16.0f)
                throw std::runtime_error("Optimized LTC differs from exact clipped polygon oracle: "+names[i]);
            const double reference=RectAreaReference(queries[i],1024);
            const double coarse=RectAreaReference(queries[i],512);
            if (std::abs(reference-coarse)>std::max(3e-7,reference*.001))
                throw std::runtime_error("Rect independent area reference has not converged: "+names[i]);
            const auto value=results[i].geometry;
            const double error=std::abs(double(value.x)-reference);
            maximumRelativeError=std::max(maximumRelativeError,error/std::max(reference,1e-6));
            if (!std::isfinite(value.x) || error>std::max(2e-6,reference*.003))
                throw std::runtime_error("Rect shared geometry disagrees with area integral: "+names[i]+" GPU="+std::to_string(value.x)+" area="+std::to_string(reference));
            const glm::dvec3 delta=glm::dvec3(queries[i].light.m_Position)-glm::dvec3(queries[i].position);
            const double distance=glm::length(delta),range=queries[i].light.m_Range;
            const double window=std::pow(std::max(1.0-std::pow(distance/range,4.0),0.0),2.0);
            if (std::abs(value.y-window)>2e-6 || std::abs(double(value.z)-double(queries[i].light.m_Intensity)*reference*window)>
                std::max(2e-6,double(queries[i].light.m_Intensity)*reference*window*.003) || std::abs(value.w-value.x)>3e-6)
                throw std::runtime_error("Rect LTC identity, radiance or range response failed: "+names[i]);
            if (results[i].rectTile!=expected[i%4][2] || results[i].spotTile!=expected[i%4][1] ||
                results[i].pointTile!=expected[i%4][0])
                throw std::runtime_error("Tile masks omitted, duplicated or reordered an intersecting light");
        }
        if (std::abs(results[farSecond].geometry.z/results[farFirst].geometry.z-.25f)>.0015f ||
            std::abs(results[areaLarger].geometry.z/results[farSecond].geometry.z-1.0f)>.003f ||
            std::abs(results[scaled].geometry.z-results[areaLarger].geometry.z)>1e-6f ||
            std::abs(results[twoFront].geometry.z+results[twoBack].geometry.z-results[0].geometry.z)>1e-6f)
            throw std::runtime_error("Rect distance, total-flux, transform scale or two-sided conservation failed");
        std::cout<<"[RectLightGeometryGPU] PASS cases="<<count<<" areaReference=1024x1024 maxRelativeError="<<maximumRelativeError
            <<" distanceSquared=1 fixedFluxArea=1 worldScale=1 twoSidedPower=1 horizonClip=1 tileRect512=1 tileRect471=1 tileSpot128=1 validationErrors="<<validationErrors<<'\n';
    }

    void RunTileLightCullingGPURegression()
    {
        struct alignas(16) Query { glm::mat4 projection; glm::vec4 sphere,clipRange,tile; };
        struct alignas(16) Result { glm::vec4 bounds; glm::uvec4 flags; };
        static_assert(sizeof(Query)==112 && sizeof(Result)==32);
        std::vector<Query> queries;
        std::vector<glm::vec2> projectedReceivers;
        std::mt19937 random(20261120);
        std::uniform_real_distribution<float> unit(0.0f,1.0f);
        uint32_t nearCrossings=0,orthographic=0,behindCenters=0;
        // Independent witnesses: choose real points inside spheres and project those
        // points directly. Their screen tile must retain the corresponding light.
        for (uint32_t attempt=0;queries.size()<4096 && attempt<1000000;++attempt)
        {
            Query q{};
            const float n=attempt%2 ? .1f : 1.0f, f=300.0f;
            q.projection=glm::mat4(0.0f);
            const bool ortho=attempt%4==0;
            if (ortho)
            {
                q.projection[0][0]=.05f; q.projection[1][1]=-.08f;
                q.projection[2][2]=-1.0f/(f-n); q.projection[3][2]=-n/(f-n);
                q.projection[3][3]=1;
                q.projection[3][0]=(unit(random)-.5f)*.4f;
                q.projection[3][1]=(unit(random)-.5f)*.4f;
            }
            else
            {
                q.projection[0][0]=.8f; q.projection[1][1]=-1.4f;
                q.projection[2][2]=-f/(f-n); q.projection[2][3]=-1;
                q.projection[3][2]=-f*n/(f-n);
                q.projection[2][0]=(unit(random)-.5f)*.4f;
                q.projection[2][1]=(unit(random)-.5f)*.4f;
            }
            const float radius=.05f+unit(random)*60.0f;
            q.sphere={ (unit(random)-.5f)*120.0f,(unit(random)-.5f)*100.0f,
                (unit(random)-.7f)*150.0f,radius };
            glm::vec3 sample{unit(random)*2-1,unit(random)*2-1,unit(random)*2-1};
            if (glm::dot(sample,sample)>1.0f) continue;
            const glm::vec3 receiver=glm::vec3(q.sphere)+sample*radius;
            if (-receiver.z<n || -receiver.z>f) continue;
            const glm::vec4 clip=q.projection*glm::vec4(receiver,1.0f);
            const glm::vec2 ndc=glm::vec2(clip)/clip.w;
            if (std::abs(ndc.x)>1 || std::abs(ndc.y)>1) continue;
            // Use the actual negative-height Vulkan viewport convention, including
            // partial edge tiles in a non-multiple-of-eight render resolution.
            const glm::vec2 screen(1707,961);
            const glm::vec2 pixel=(glm::vec2(ndc.x,-ndc.y)*.5f+.5f)*screen;
            const glm::vec2 tile=glm::floor(pixel/8.0f);
            q.tile={-1+tile.x*16/screen.x,-1+(tile.x+1)*16/screen.x,
                1-(tile.y+1)*16/screen.y,1-tile.y*16/screen.y};
            q.clipRange={n,f,0,0};
            queries.push_back(q); projectedReceivers.push_back(ndc);
            nearCrossings+=(-q.sphere.z-radius<n); orthographic+=ortho;
            behindCenters+=(q.sphere.z>=0);
        }
        if (queries.size()!=4096 || !nearCrossings || !orthographic || !behindCenters)
            throw std::runtime_error("Tile light geometric witnesses did not cover the requested cases");
        const auto perspectiveQuery=*std::find_if(queries.begin(),queries.end(),
            [](const Query& q){return q.projection[3][3]==0.0f;});
        // 发片片元可能处于任意屏幕位置和可见深度；列表不接收 opaque depth，
        // 不能把近处不透明接收面对应的深度范围用于剔除透明/体积的灯。
        const auto appendScreenReceiver=[&](const glm::vec2& pixel,float depth,const glm::vec3& centerOffset,float radius)
        {
            auto q=perspectiveQuery;
            q.projection[2][2]=-300.0f/299.9f;q.projection[3][2]=-30.0f/299.9f;
            const glm::vec2 screen(1707,961);
            const glm::vec2 ndc{2.0f*pixel.x/screen.x-1.0f,1.0f-2.0f*pixel.y/screen.y};
            const glm::vec3 receiver{(ndc.x+q.projection[2][0])*depth/q.projection[0][0],
                (ndc.y+q.projection[2][1])*depth/q.projection[1][1],-depth};
            q.sphere=glm::vec4(receiver+centerOffset,radius);q.clipRange={.1f,300,0,0};
            const glm::vec2 tile=glm::floor(pixel/8.0f);
            q.tile={-1+tile.x*16/screen.x,-1+(tile.x+1)*16/screen.x,
                1-(tile.y+1)*16/screen.y,1-tile.y*16/screen.y};
            if (glm::length(centerOffset)>=radius)
                throw std::runtime_error("Hair tile witness must lie inside its light support sphere");
            queries.push_back(q);projectedReceivers.push_back(ndc);
        };
        const std::size_t randomWitnesses=queries.size();
        for (const glm::vec2 pixel : {glm::vec2(.5f,.5f),glm::vec2(1706.5f,.5f),
            glm::vec2(.5f,960.5f),glm::vec2(1706.5f,960.5f),glm::vec2(7.5f,7.5f),glm::vec2(8.5f,8.5f)})
        {
            appendScreenReceiver(pixel,15.0f,{1.95f,0,0},2.0f);
            appendScreenReceiver(pixel,150.0f,{0,0,0},.25f);
        }
        appendScreenReceiver({853.5f,480.5f},.1002f,{0,0,.06f},.1f);
        appendScreenReceiver({853.5f,480.5f},299.9f,{0,0,-.2f},.5f);
        const auto deterministicWitnesses=queries.size()-randomWitnesses;
        // A near-plane crossing is not automatically full screen. The first two
        // spheres lie wholly beside the view; the other two lie outside its depth.
        for (const glm::vec4 sphere : {glm::vec4(5,0,.2f,.5f),glm::vec4(-5,0,.2f,.5f),
            glm::vec4(0,0,5,1),glm::vec4(0,0,-305,1)})
        {
            auto q=perspectiveQuery; q.sphere=sphere;
            q.clipRange={.1f,300,0,0};q.tile={-1,1,-1,1};queries.push_back(q);
        }
        GPU gpu; InitializeGPU(gpu);
        const std::vector<VkDeviceSize> sizes={queries.size()*sizeof(Query),queries.size()*sizeof(Result)};
        gpu.Buffer(0,sizes[0],queries.data()); gpu.Buffer(1,sizes[1],nullptr);
        VkDescriptorSet set;
        CreateCompute(gpu,set,sizes,ShaderPath().parent_path().parent_path()/"RectLighting/TileLightCullingContractcomp.spv",sizeof(uint32_t));
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pool.queueFamilyIndex=gpu.queueFamily;
        Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"tile command pool");
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool=gpu.commands; allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocation.commandBufferCount=1;
        VkCommandBuffer command;Require(vkAllocateCommandBuffers(gpu.device,&allocation,&command),"tile command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};Require(vkBeginCommandBuffer(command,&begin),"tile begin");
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
        const uint32_t count=uint32_t(queries.size());
        vkCmdPushConstants(command,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(count),&count);
        vkCmdDispatch(command,(count+63)/64,1,1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        Require(vkEndCommandBuffer(command),"tile end");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
        Require(vkQueueSubmit(gpu.queue,1,&submit,VK_NULL_HANDLE),"tile submit");Require(vkQueueWaitIdle(gpu.queue),"tile wait");
        void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[1],0,sizes[1],0,&mapped),"tile readback");
        std::vector<Result> results(count);std::memcpy(results.data(),mapped,size_t(sizes[1]));vkUnmapMemory(gpu.device,gpu.memories[1]);
        for (uint32_t i=0;i<count;++i)
        {
            if (i>=projectedReceivers.size())
            {
                const uint32_t expectedValid=(i-projectedReceivers.size())<2 ? 1u : 0u;
                if (results[i].flags.x!=expectedValid || results[i].flags.y!=0)
                    throw std::runtime_error("Tile culling retained a wholly offscreen/depth-culled sphere");
                continue;
            }
            const auto b=results[i].bounds; const auto p=projectedReceivers[i];
            if (results[i].flags.x!=1 || results[i].flags.y!=1 || !std::isfinite(b.x) ||
                p.x<b.x-2e-5f || p.x>b.y+2e-5f || p.y<b.z-2e-5f || p.y>b.w+2e-5f)
                throw std::runtime_error("Tile culling excluded an actual illuminated receiver at case "+std::to_string(i));
        }
        std::cout<<"[TileLightCullingGPU] PASS witnesses="<<projectedReceivers.size()<<" rejectionCases=4 nearCrossings="<<nearCrossings
            <<" orthographic="<<orthographic<<" behindCameraCenters="<<behindCenters
            <<" hairViewportEdgeDepthWitnesses="<<deterministicWitnesses<<" validationErrors="<<validationErrors<<'\n';
    }
}

// Production E/L/normalized-moment integration, including borders and atomic failure retention.
bool TestGIProbeIntegrationGpuContract()
{
    try
    {
        validationErrors = 0;
        RunRectLightGeometryGPURegression();
        RunTileLightCullingGPURegression();
        for (bool world : {false, true})
        for (bool sparse : {false, true})
        for (float spacing : {0.5f, 1000.0f})
        for (uint32_t rays : {100u, 400u})
        {
            GPU gpu; InitializeGPU(gpu);
            const uint32_t probeCount = 3;
            constexpr uint32_t scratchPrefix=11;
            std::vector<float> hitT(scratchPrefix+rays * 2u, 300.0f);
            std::vector<glm::uvec2> radiance(scratchPrefix+rays * 2u);
            const auto packed = glm::uvec2(glm::packHalf2x16({1.0f,2.0f}), glm::packHalf2x16({0.5f,1.0f}));
            std::fill(radiance.begin(),radiance.end(),packed);
            std::array<SamplingState,3> states{};
            std::vector<glm::uvec4> work={{2,rays,0,sparse ? 1u : 0u},
                {0,glm::floatBitsToUint(.1f),0,0},{2,glm::floatBitsToUint(.1f),5,0}};
            std::vector<glm::vec4> workLighting(2,glm::vec4(1,1,.1f,.1f));
            auto packedWork=PackGIWork(work,workLighting,{scratchPrefix,0,0,0});
            std::array<glm::uvec4,10> layout{};
            std::array<glm::uvec4,6> topology{};
            layout[0] = {sparse ? 1u : 0u, 1, 5, 0}; layout[8] = {0, 1, 0, 3};
            for (uint32_t i = 0; i < 3; ++i)
            {
                topology[i * 2] = glm::floatBitsToUint(glm::vec4(0, 0, 0, spacing));
                // 模拟比规则网格更大的跨层支持区，验证 GPU 确实读取 CPU 范围。
                topology[1 + i * 2].y = glm::floatBitsToUint(spacing * 3.0f);
            }
            gpu.layoutBinding=6;
            gpu.Buffer(11,sizeof(topology),topology.data());
            std::vector<VkDeviceSize> sizes={hitT.size()*4u,0,radiance.size()*8u,0,sizeof(states),packedWork.size(),sizeof(layout)};
            gpu.Buffer(0,sizes[0],hitT.data()); gpu.Buffer(2,sizes[2],radiance.data());
            gpu.Buffer(4,sizes[4],states.data()); gpu.Buffer(5,sizes[5],packedWork.data()); gpu.Buffer(6,sizes[6],layout.data());
            // 非零前缀保护各区域复用的散射临时空间；前面的哨兵不得被 Atlas 读取。
            constexpr uint32_t scatterPrefix=scratchPrefix;
            std::vector<glm::vec4> scatter(scatterPrefix+rays*2u,glm::vec4(0));
            for(uint32_t i=0;i<scatterPrefix;++i)scatter[i]=glm::vec4(10000);
            sizes.push_back(0); // binding 7 is the directional radiance storage image.
            if(world){sizes.push_back(scatter.size()*sizeof(glm::vec4));gpu.Buffer(8,sizes[8],scatter.data());}
            const auto upload=[&](size_t slot,const void* source,size_t bytes){
                void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[slot],0,bytes,0,&mapped),"component upload");
                std::memcpy(mapped,source,bytes);vkUnmapMemory(gpu.device,gpu.memories[slot]);
            };
            const std::array<uint32_t,3> tile={GI_VISIBILITY_OCTA_RES,GI_IRRADIANCE_OCTA_RES,GI_RADIANCE_OCTA_RES};
            for (size_t slot=0;slot<3;++slot)
            {
                VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
                info.imageType=VK_IMAGE_TYPE_2D; info.format=slot==0?VK_FORMAT_R32G32_SFLOAT:VK_FORMAT_R16G16B16A16_SFLOAT;
                info.extent={tile[slot]*probeCount,tile[slot],1}; info.mipLevels=info.arrayLayers=1;
                info.samples=VK_SAMPLE_COUNT_1_BIT; info.tiling=VK_IMAGE_TILING_OPTIMAL;
                info.usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                Require(vkCreateImage(gpu.device,&info,nullptr,&gpu.images[slot]),"integration image");
                VkMemoryRequirements requirement; vkGetImageMemoryRequirements(gpu.device,gpu.images[slot],&requirement);
                VkPhysicalDeviceMemoryProperties properties; vkGetPhysicalDeviceMemoryProperties(gpu.physical,&properties);
                uint32_t type=0; while(type<properties.memoryTypeCount && !(requirement.memoryTypeBits&(1u<<type))) ++type;
                if(type==properties.memoryTypeCount) throw std::runtime_error("integration memory type");
                VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                allocation.allocationSize=requirement.size; allocation.memoryTypeIndex=type;
                Require(vkAllocateMemory(gpu.device,&allocation,nullptr,&gpu.imageMemories[slot]),"integration image memory");
                Require(vkBindImageMemory(gpu.device,gpu.images[slot],gpu.imageMemories[slot],0),"integration image bind");
                VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                view.image=gpu.images[slot];view.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;view.format=info.format;
                view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                Require(vkCreateImageView(gpu.device,&view,nullptr,&gpu.imageViews[slot]),"integration image view");
            }
            constexpr VkDeviceSize readBytes=(12u*12u+7u*7u+12u*12u)*3u*8u;
            gpu.Buffer(9,readBytes,nullptr);
            VkDescriptorSet set;
            const auto shaderPath = EngineShaderPath(
                world ? "GIWorld/GIWorldAtlascomp.spv" : "GIVisibilityUpdate/GIVisibilityUpdatecomp.spv");
            CreateCompute(gpu, set, sizes, shaderPath, 112u, {}, {1u, 3u, 7u});
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex=gpu.queueFamily;
            pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            Require(vkCreateCommandPool(gpu.device,&pool,nullptr,&gpu.commands),"integration command pool");
            VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocation.commandPool=gpu.commands;allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;allocation.commandBufferCount=1;
            VkCommandBuffer cmd;Require(vkAllocateCommandBuffers(gpu.device,&allocation,&cmd),"integration command");
            std::array<glm::vec4,7> constants={glm::vec4(spacing,spacing,spacing,0),glm::vec4(3,1,1,float(rays)),glm::vec4(0),
                glm::vec4(0),glm::vec4(1,2,8,0),glm::vec4(12,0,0,0),glm::vec4(300,0,0,0)};
            auto dispatchAtlas=[&](bool initialize)
            {
                Require(vkResetCommandBuffer(cmd,0),"integration reset");
                VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};Require(vkBeginCommandBuffer(cmd,&begin),"integration begin");
                if(initialize)
                {
                    for(size_t slot=0;slot<3;++slot)
                    {
                        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
                        barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                        barrier.image=gpu.images[slot];barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
                        VkClearColorValue clear{};clear.float32[0]=clear.float32[1]=clear.float32[2]=clear.float32[3]=.125f;
                        vkCmdClearColorImage(cmd,gpu.images[slot],VK_IMAGE_LAYOUT_GENERAL,&clear,1,&barrier.subresourceRange);
                    }
                }
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipeline);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,gpu.pipelineLayout,0,1,&set,0,nullptr);
                vkCmdPushConstants(cmd,gpu.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,112,constants.data());
                vkCmdDispatch(cmd,1,2,1); // 覆盖跨二维 dispatch 的工作索引。
                ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&ready,0,nullptr,0,nullptr);
                VkDeviceSize offset=0;
                for(size_t slot=0;slot<3;++slot)
                {
                    VkBufferImageCopy copy{};copy.bufferOffset=offset;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                    copy.imageExtent={tile[slot]*probeCount,tile[slot],1};
                    vkCmdCopyImageToBuffer(cmd,gpu.images[slot],VK_IMAGE_LAYOUT_GENERAL,gpu.buffers[9],1,&copy);
                    offset+=uint64_t(tile[slot])*tile[slot]*probeCount*8u;
                }
                ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&ready,0,nullptr,0,nullptr);
                Require(vkEndCommandBuffer(cmd),"integration end");
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
                Require(vkQueueSubmit(gpu.queue,1,&submit,VK_NULL_HANDLE),"integration submit");Require(vkQueueWaitIdle(gpu.queue),"integration wait");
                void* mapped;Require(vkMapMemory(gpu.device,gpu.memories[9],0,readBytes,0,&mapped),"integration readback");
                std::vector<uint8_t> data(readBytes);std::memcpy(data.data(),mapped,size_t(readBytes));vkUnmapMemory(gpu.device,gpu.memories[9]);
                return data;
            };

            std::vector<uint8_t> previous;
            constexpr double pi=3.14159265358979323846;
            // Independent solid angle for an octahedral cell, including the equator fold.
            const auto solidAngle=[&](uint32_t ray)
            {
                const int side=int(std::sqrt(double(rays))),x=ray%side,y=ray/side;
                const auto vertex=[&](int i,int j)
                {
                    const double u=2.0*i/side-1.0,v=2.0*j/side-1.0,h=1.0-std::abs(u)-std::abs(v);
                    return glm::normalize(h>=0?glm::dvec3(u,h,v):
                        glm::dvec3(std::copysign(1.0-std::abs(v),u),h,std::copysign(1.0-std::abs(u),v)));
                };
                const auto a=vertex(x,y),b=vertex(x+1,y),c=vertex(x+1,y+1),d=vertex(x,y+1);
                const auto area=[](glm::dvec3 p,glm::dvec3 q,glm::dvec3 r)
                {
                    return 2.0*std::atan2(std::abs(glm::dot(p,glm::cross(q,r))),
                        1.0+glm::dot(p,q)+glm::dot(q,r)+glm::dot(r,p));
                };
                return (x<side/2)==(y<side/2)?area(a,b,d)+area(b,c,d):area(a,b,c)+area(a,c,d);
            };
            for(uint32_t phase=0;phase<13;++phase)
            {
                for(uint32_t entry=0;entry<2;++entry)for(uint32_t ray=0;ray<rays;++ray)
                {
                    const auto d=RegressionOctahedralDirection(ray,rays);
                    double v=phase==0?1:phase==1?2:phase==2?1+glm::dot(d,glm::dvec3(.25,.5,.125)):
                        phase==3?(std::abs(d.y)<1e-8?.5:d.y>0?1:0):phase==4||phase==8?0:phase==5?3:phase==6?4:phase==7?5:1;
                    float coverage=phase==8?0.0f:phase==9?.5f:1.0f;
                    radiance[scratchPrefix+entry*rays+ray]={glm::packHalf2x16({float(v),float(v*2)}),glm::packHalf2x16({float(v*.5),coverage})};
                    hitT[scratchPrefix+entry*rays+ray]=spacing*std::sqrt(3.0f)*(phase==0?.4f:phase==5?.9f:.25f);
                    if(world)scatter[scatterPrefix+entry*rays+ray]=
                        glm::vec4((phase==4||phase==8)?glm::vec3(0):glm::vec3(.25,.5,.125),0);
                }
                if(world&&phase==6)hitT.back()=-2.0f-float(GIProbeVoxelPage);
                if(world&&phase==7)radiance.back().y=glm::packHalf2x16({2.5f,-float(GIProbeScatterVoxelBudget)});
                work[1].w=work[2].w=phase==5?2u:phase==10?4u:0u;
                packedWork=PackGIWork(work,workLighting,{scratchPrefix,0,0,0});
                if(phase==12)
                {
                    // Only work item zero has a targeted emitter. Analytic integral in +Y,
                    // with an occluded second sample, neither adding a distance observation.
                    const glm::uvec4 samples[]={
                        {glm::packHalf2x16({0,1}),glm::packHalf2x16({0,3}),glm::packHalf2x16({.25f,.5f}),glm::packHalf2x16({.125f,63})},
                        {glm::packHalf2x16({0,-1}),glm::packHalf2x16({0,2}),0,glm::packHalf2x16({0,95})}};
                    std::memcpy(packedWork.data()+sizeof(GIProbeWorkHeader)+offsetof(GIProbeWorkEntry,emitters),samples,sizeof(samples));
                }
                upload(0,hitT.data(),sizes[0]);upload(2,radiance.data(),sizes[2]);upload(5,packedWork.data(),sizes[5]);
                if(world)upload(8,scatter.data(),sizes[8]);
                const auto data=dispatchAtlas(phase==0);
                size_t offset=0;
                for(uint32_t slot=0;slot<3;++slot)
                {
                    const uint32_t size=tile[slot],interior=size-2,width=size*probeCount;
                    const auto texel=[&](const std::vector<uint8_t>& pixels,uint32_t probe,uint32_t x,uint32_t y){
                        glm::dvec4 value(0);const size_t at=offset+(size_t(y)*width+probe*size+x)*8;
                        if(slot==0){glm::vec2 v;std::memcpy(&v,pixels.data()+at,8);value=glm::dvec4(v,0,0);}
                        else {std::array<uint16_t,4> v;std::memcpy(v.data(),pixels.data()+at,8);
                            for(int c=0;c<4;++c)value[c]=glm::unpackHalf1x16(v[c]);}
                        return value;
                    };
                    for(uint32_t probe=0;probe<3;++probe)for(uint32_t y=0;y<size;++y)for(uint32_t x=0;x<size;++x)
                    {
                        const auto actual=texel(data,probe,x,y);
                        const bool retained=probe==1||phase==10||(world&&probe==2&&(phase==6||phase==7))||(slot==0&&phase==5);
                        if(retained)
                        {
                            const auto expected=phase==0?glm::dvec4(.125):texel(previous,probe,x,y);
                            const int channels=slot==0?2:4;
                            for(int c=0;c<channels;++c)if(actual[c]!=expected[c])throw std::runtime_error("Untouched, deferred, reused geometry or failed estimate was overwritten");
                            continue;
                        }
                        uint32_t sx=std::clamp(x,1u,size-2),sy=std::clamp(y,1u,size-2);
                        const bool bx=x==0||x==size-1,by=y==0||y==size-1;
                        if(bx&&by){sx=size-1-sx;sy=size-1-sy;}else if(bx)sy=size-1-sy;else if(by)sx=size-1-sx;
                        if(bx||by)
                        {
                            const auto source=texel(data,probe,sx,sy);
                            if(actual!=source)throw std::runtime_error("Octahedral mirrored border differs from its interior");
                        }
                        if(slot==0)
                        {
                            const double mean=phase==0?.4:.25;
                            if(std::abs(actual.x-mean)>2e-6||std::abs(actual.y-mean*mean)>2e-6)
                                throw std::runtime_error("Visibility moments are not normalized or retained stale geometry");
                            continue;
                        }
                        const auto n=RegressionOctahedralDirection((sy-1)*interior+sx-1,interior*interior);
                        double expected=phase==0?1:phase==1?2:phase==2?1+(slot==1?2.0/3.0:23.0/24.0)*glm::dot(n,glm::dvec3(.25,.5,.125)):
                            phase==3?(slot==1?.5*(1+n.y):-1):phase==4||phase==8?0:phase==5?3:phase==6?4:phase==7?5:1;
                        if(world&&phase!=4&&phase!=8)expected+=.25;
                        if(expected>=0)
                        {
                            const double tolerance=phase==2?(slot==1?.015:rays==100?.055:.015):phase==3?.04:.006;
                            if(phase==12 && probe==0)
                            {
                                const auto kernel=[&](double cosine)
                                {
                                    return slot==1 ? std::max(0.0,cosine) :
                                        std::pow(std::clamp((cosine-.75)*4.0,0.0,1.0),4.0);
                                };
                                double sum=0;
                                for(uint32_t i=0;i<rays;++i)
                                    sum+=kernel(glm::dot(n,RegressionOctahedralDirection(i,rays)))*solidAngle(i);
                                expected+=.25*kernel(n.y)/sum;
                            }
                            const auto desired=glm::dvec3(expected,expected*2,expected*.5)*(slot==1?pi:1.0);
                            if(glm::any(glm::greaterThan(glm::abs(glm::dvec3(actual)-desired),glm::dvec3(tolerance*(slot==1?pi:1.0))+glm::abs(desired)*.0011)))
                                throw std::runtime_error("E/L analytic constant, linear, hemisphere, black or immediate light response failed: phase="+std::to_string(phase)+" slot="+std::to_string(slot)+" actual="+std::to_string(actual.x)+" expected="+std::to_string(desired.x));
                        }
                        const double alpha=slot==1?1:phase==8?0:phase==9?.5:1;
                        if(std::abs(actual.w-alpha)>.001)throw std::runtime_error("Missing transport coverage changed radiance normalization or publication");
                    }
                    offset+=size_t(size)*size*probeCount*8;
                }
                previous=data;
            }
            std::cout<<"[GIProbeIntegrationGPU] world="<<world<<" sparse="<<sparse<<" spacing="<<spacing<<" rays="<<rays
                <<" PASS: E=piL, directional L, targeted emitter, linear/hemisphere, black, immediate response, normalized moments, coverage, query-failure retention, reuse/defer, mirrored borders\n";
        }
        std::cout<<"[GIProbeIntegrationGPU] validationErrors="<<validationErrors<<'\n';
        return validationErrors==0;
    }
    catch(const std::exception& error){std::cerr<<"[GIProbeIntegrationGPU] FAIL: "<<error.what()<<'\n';return false;}
}

namespace
{
// 真实 GPU 消费场景有效光与未缩放大气光，覆盖派生月光／未绑定天体的补光回退。
void RunSceneAtmosphereLightingGPURegression()
{
    constexpr float inverseFourPi = 0.07957747154594767f;
    constexpr VkDeviceSize resultBytes = sizeof(glm::vec4) * 4;
    for (uint32_t bindingCase = 0; bindingCase < 4; ++bindingCase)
    for (const float scale : {1.0f, 0.5f, 0.0f})
    {
        VansDirectionalLight source{};
        source.m_Direction = glm::normalize(glm::vec3(0.3f,
            bindingCase == 1 ? -0.9f : 0.9f, 0.1f));
        source.m_Color = glm::vec3(0.8f, 0.7f, 0.6f);
        source.m_Intensity = 4.0f;
        source.m_SceneDirectScale = scale;
        VansLightManager lights;
        if (!lights.AddDirectionalLight(source))
            throw std::runtime_error("Scene/atmosphere directional light preparation rejected");
        const auto prepared = lights.PrepareDirectionalLighting();
        if (prepared.sceneLights.size() != 1)
            throw std::runtime_error("Zero direct contribution must preserve the source light identity");
        const auto& scene = prepared.sceneLights.front();
        const auto& celestial = prepared.mainCelestial;
        const std::array<glm::vec4, 2> sceneInput = {{
            glm::vec4(scene.m_Direction, 0.0f),
            glm::vec4(scene.m_Color, scene.m_Intensity)
        }};
        VansAtmosphereFrameParamsGPU atmosphere{};
        atmosphere.lighting.preparedMainLightDirectionAndValidity =
            glm::vec4(celestial.direction, bindingCase == 3 ? 0.0f : 1.0f);
        atmosphere.lighting.preparedMainLightColorAndIntensity =
            glm::vec4(celestial.color, celestial.intensity);
        if (bindingCase < 2)
        {
            auto& body = atmosphere.lighting.celestialBodies[0];
            body.directionAndValidity = glm::vec4(source.m_Direction, 1.0f);
            body.topOfAtmosphereIrradiance = glm::vec4(source.m_Color * source.m_Intensity, 0.0f);
        }

        GPU gpu; InitializeGPU(gpu);
        gpu.Buffer(0, resultBytes, nullptr);
        gpu.Buffer(1, sizeof(sceneInput), sceneInput.data());
        gpu.Buffer(8, sizeof(atmosphere), &atmosphere);
        VkDescriptorSet set;
        CreateCompute(gpu, set, {resultBytes, sizeof(sceneInput)},
            ShaderPath().parent_path().parent_path() / "SkyLighting/SceneAtmosphereLightingContractcomp.spv",
            0u, {}, {}, 21u, sizeof(atmosphere));
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = gpu.queueFamily;
        Require(vkCreateCommandPool(gpu.device, &pool, nullptr, &gpu.commands), "create atmosphere light commands");
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool = gpu.commands; allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocation.commandBufferCount = 1;
        VkCommandBuffer command;
        Require(vkAllocateCommandBuffers(gpu.device, &allocation, &command), "allocate atmosphere light commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        Require(vkBeginCommandBuffer(command, &begin), "begin atmosphere light commands");
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(command, 1, 1, 1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            0, 1, &barrier, 0, nullptr, 0, nullptr);
        Require(vkEndCommandBuffer(command), "end atmosphere light commands");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        Require(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE), "submit atmosphere light contract");
        Require(vkQueueWaitIdle(gpu.queue), "wait atmosphere light contract");
        std::array<glm::vec4, 4> result;
        void* mapped = nullptr;
        Require(vkMapMemory(gpu.device, gpu.memories[0], 0, resultBytes, 0, &mapped), "read atmosphere light contract");
        std::memcpy(result.data(), mapped, sizeof(result));
        vkUnmapMemory(gpu.device, gpu.memories[0]);

        const glm::vec3 celestialEnergy = celestial.color * celestial.intensity;
        const std::array<glm::vec4, 4> expected = {{
            glm::vec4(celestialEnergy * scale, 1.0f),
            glm::vec4(bindingCase == 3 ? glm::vec3(0.0f) : celestialEnergy * inverseFourPi,
                bindingCase == 3 ? 0.0f : 1.0f),
            bindingCase == 0 ? glm::vec4(source.m_Color * source.m_Intensity, 1.0f) : glm::vec4(0.0f),
            glm::vec4(celestial.color, celestial.intensity)
        }};
        for (size_t row = 0; row < result.size(); ++row)
        for (uint32_t channel = 0; channel < 4; ++channel)
        {
            const float tolerance = 0.00001f * std::max(1.0f, std::abs(expected[row][channel]));
            if (!std::isfinite(result[row][channel]) ||
                std::abs(result[row][channel] - expected[row][channel]) > tolerance)
                throw std::runtime_error("Scene/atmosphere GPU separation mismatch: binding=" +
                    std::to_string(bindingCase) + " scale=" + std::to_string(scale) +
                    " row=" + std::to_string(row) + " channel=" + std::to_string(channel));
        }
    }
    std::cout << "[SceneAtmosphereLightingGPU] PASS: direct 1/0.5/0, bound sun, derived moon mismatch, unbound and invalid main\n";
}
}

// 真实 GPU 运行公共天空采样接口；oracle 由恒定球面 L 的解析积分 E=pi*L 给出。
bool TestSkyLightingGpuContract()
{
    try
    {
        validationErrors = 0;
        struct SkyCase
        {
            float skyIntensity;
            bool enabled;
            float expectedScale;
        };
        const std::array<SkyCase, 7> cases = {{
            {0.0f, true, 0.0f}, {0.5f, true, 0.5f}, {1.0f, true, 1.0f},
            {2.0f, true, 2.0f}, {1.06f, true, 1.06f},
            {1.0f, false, 0.0f}, {0.5f, false, 0.0f}
        }};
        for (const auto& skyCase : cases)
        for (const glm::vec3 radiance : {glm::vec3(0.2f, 0.4f, 0.6f), glm::vec3(248.0f, 238.0f, 213.0f)})
        {
            const auto frame = BuildSkyLightingFrame(skyCase.skyIntensity, skyCase.enabled);
            const float intensity = skyCase.expectedScale;
            if (frame.intensity != skyCase.skyIntensity || frame.radianceScale != intensity)
                throw std::runtime_error("Shared environment must apply author intensity once");
            GPU gpu; InitializeGPU(gpu);
            gpu.Buffer(0, sizeof(glm::vec4) * 4, nullptr);
            const glm::vec4 parameters(frame.radianceScale, 0, 0, 0);
            gpu.Buffer(8, sizeof(parameters), &parameters);
            std::vector<VkDescriptorImageInfo> textures;
            VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
            sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            Require(vkCreateSampler(gpu.device, &sampler, nullptr, &gpu.sampler), "create sky sampler");
            for (uint32_t i = 0; i < 3; ++i)
            {
                CreateSkyCube(gpu, i);
                textures.push_back({gpu.sampler, gpu.imageViews[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            }
            VkDescriptorSet set;
            CreateCompute(gpu, set, {sizeof(glm::vec4) * 4}, ShaderPath().parent_path().parent_path() /
                "SkyLighting/SkyLightingContractcomp.spv", 0u, textures, {}, 37u);
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = gpu.queueFamily;
            Require(vkCreateCommandPool(gpu.device, &pool, nullptr, &gpu.commands), "create sky commands");
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool = gpu.commands; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
            VkCommandBuffer command; Require(vkAllocateCommandBuffers(gpu.device, &allocate, &command), "allocate sky commands");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            Require(vkBeginCommandBuffer(command, &begin), "begin sky commands");
            for (uint32_t slot = 0; slot < 3; ++slot)
            {
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.image = gpu.images[slot]; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
                const glm::vec3 value = radiance * (slot == 1u ? 3.14159265358979323846f : 1.0f);
                const VkClearColorValue color{{value.x, value.y, value.z, 1.0f}};
                vkCmdClearColorImage(command, gpu.images[slot], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &barrier.subresourceRange);
                barrier.oldLayout = barrier.newLayout; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            }
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, gpu.pipelineLayout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(command, 1, 1, 1);
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
            Require(vkEndCommandBuffer(command), "end sky commands");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
            Require(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE), "submit sky sampling");
            Require(vkQueueWaitIdle(gpu.queue), "wait sky sampling");
            void* mapped;
            Require(vkMapMemory(gpu.device, gpu.memories[0], 0, sizeof(glm::vec4) * 4, 0, &mapped), "read sky sampling");
            std::array<glm::vec4, 4> result;
            std::memcpy(result.data(), mapped, sizeof(result)); vkUnmapMemory(gpu.device, gpu.memories[0]);
            for (size_t source = 0; source < result.size(); ++source)
                for (uint32_t channel = 0; channel < 3; ++channel)
                {
                    const float expected = radiance[channel] * intensity;
                    // RGBA16F 上传允许一个 half ULP；卷积输出仍按 RGBA32F 精度验证。
                    const float tolerance = source == 0 ? intensity * std::exp2(std::floor(std::log2(radiance[channel])) - 10.0f) + 0.00001f :
                        0.0001f * std::max(1.0f, expected);
                    if (!std::isfinite(result[source][channel]) || std::abs(result[source][channel] - expected) > tolerance)
                        throw std::runtime_error("Sky energy mismatch: source=" + std::to_string(source) +
                            " expected=" + std::to_string(expected) + " actual=" + std::to_string(result[source][channel]));
                }
        }
        RunSceneAtmosphereLightingGPURegression();
        if (validationErrors) throw std::runtime_error("Sky sampling validation errors");
        std::cout << "[SkyLightingGPU] PASS: 4 source interfaces, " << cases.size()
            << " intensity/enable cases, LDR/HDR, validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error) { std::cerr << "[SkyLightingGPU] FAIL: " << error.what() << '\n'; return false; }
}
