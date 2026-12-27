// Standalone CPU-only Vulkan compute test host. Use a software ICD in the
// launching process. No surfaces, swapchains, RT extensions or native GPUs.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <vulkan/vulkan.h>

static void check(bool ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(what);
}
#define VK_CALL(call) check((call) == VK_SUCCESS, #call)

struct Buffer
{
    uint32_t group, binding, uniform, bytes;
    VkBuffer handle{};
    VkDeviceMemory memory{};
    void *data{};
    VkDescriptorType type() const
    {
        return uniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
};

int main(int argc, char **argv)
try
{
    check(argc == 4, "usage: CpuCompute shader.spv request.bin output.bin");
    std::ifstream code(argv[1], std::ios::binary | std::ios::ate);
    const auto size = code.tellg();
    check(size > 0 && size < 16777216 && size % 4 == 0, "invalid shader");
    std::vector<uint32_t> words(size_t(size) / 4);
    code.seekg(0);
    check(bool(code.read(reinterpret_cast<char *>(words.data()), size)), "shader read failed");
    std::ifstream in(argv[2], std::ios::binary);
    const auto read = [&](void *out, size_t bytes) {
        check(bool(in.read(static_cast<char *>(out), bytes)), "request read failed");
    };
    uint32_t x, y, z, pushBytes, count;
    for (auto *item : {&x, &y, &z, &pushBytes, &count})
        read(item, 4);
    check(x && y && z && x <= 65535 && y <= 65535 && z <= 65535 && pushBytes <= 128 && !(pushBytes % 4) && count &&
              count <= 16,
          "invalid dispatch");
    std::array<uint32_t, 32> push{};
    read(push.data(), pushBytes);
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ForestCpuCompute";
    app.pEngineName = "ForestEngine";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    VkInstance instance{};
    VK_CALL(vkCreateInstance(&create, nullptr, &instance));
    uint32_t n = 0;
    VK_CALL(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    check(n == 1, "must expose exactly one CPU device");
    VkPhysicalDevice cpu{};
    VK_CALL(vkEnumeratePhysicalDevices(instance, &n, &cpu));
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(cpu, &props);
    check(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU, "hardware execution prohibited");
    std::printf("%s %ux%ux%u pc=%u\n", props.deviceName, x, y, z, pushBytes);
    std::fflush(stdout);
    vkGetPhysicalDeviceQueueFamilyProperties(cpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> queues(n);
    vkGetPhysicalDeviceQueueFamilyProperties(cpu, &n, queues.data());
    uint32_t family = 0;
    while (family < n && !(queues[family].queueFlags & VK_QUEUE_COMPUTE_BIT))
        ++family;
    check(family < n, "no compute queue");
    float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = family;
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &q;
    VkPhysicalDeviceFeatures features{};
    features.robustBufferAccess = VK_TRUE;
    dc.pEnabledFeatures = &features;
    VkDevice device{};
    VK_CALL(vkCreateDevice(cpu, &dc, nullptr, &device));
    VkQueue queue{};
    vkGetDeviceQueue(device, family, 0, &queue);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(cpu, &memory);
    std::vector<Buffer> buffers(count);
    std::array<std::vector<VkDescriptorSetLayoutBinding>, 2> groups;
    for (auto &b : buffers)
    {
        for (auto *item : {&b.group, &b.binding, &b.uniform, &b.bytes})
            read(item, 4);
        check(b.group < 2 && b.bytes &&
                  b.bytes <= (b.uniform ? props.limits.maxUniformBufferRange : props.limits.maxStorageBufferRange),
              "buffer range");
        groups[b.group].push_back({b.binding, b.type(), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size = b.bytes;
        bc.usage = b.uniform ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VK_CALL(vkCreateBuffer(device, &bc, nullptr, &b.handle));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.handle, &req);
        const auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t type = 0;
        for (; type < memory.memoryTypeCount; ++type)
            if ((req.memoryTypeBits & (1u << type)) && (memory.memoryTypes[type].propertyFlags & flags) == flags)
                break;
        check(type < memory.memoryTypeCount, "no mapped memory");
        VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ma.allocationSize = req.size;
        ma.memoryTypeIndex = type;
        VK_CALL(vkAllocateMemory(device, &ma, nullptr, &b.memory));
        VK_CALL(vkBindBufferMemory(device, b.handle, b.memory, 0));
        VK_CALL(vkMapMemory(device, b.memory, 0, b.bytes, 0, &b.data));
        read(b.data, b.bytes);
    }
    const uint32_t layoutCount = groups[1].empty() ? 1 : 2;
    VkDescriptorSetLayout layouts[2]{};
    VkDescriptorSet sets[2]{};
    for (uint32_t i = 0; i < layoutCount; ++i)
    {
        VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout.bindingCount = uint32_t(groups[i].size());
        layout.pBindings = groups[i].data();
        VK_CALL(vkCreateDescriptorSetLayout(device, &layout, nullptr, &layouts[i]));
    }
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count},
                                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pc.maxSets = layoutCount;
    pc.poolSizeCount = 2;
    pc.pPoolSizes = sizes;
    VkDescriptorPool pool{};
    VK_CALL(vkCreateDescriptorPool(device, &pc, nullptr, &pool));
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = layoutCount;
    alloc.pSetLayouts = layouts;
    VK_CALL(vkAllocateDescriptorSets(device, &alloc, sets));
    for (const auto &b : buffers)
    {
        VkDescriptorBufferInfo info{b.handle, 0, b.bytes};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = sets[b.group];
        write.dstBinding = b.binding;
        write.descriptorCount = 1;
        write.descriptorType = b.type();
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = layoutCount;
    pl.pSetLayouts = layouts;
    pl.pushConstantRangeCount = pushBytes ? 1 : 0;
    pl.pPushConstantRanges = &range;
    VkPipelineLayout layout{};
    VK_CALL(vkCreatePipelineLayout(device, &pl, nullptr, &layout));
    VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    sm.codeSize = words.size() * 4;
    sm.pCode = words.data();
    VkShaderModule module{};
    VK_CALL(vkCreateShaderModule(device, &sm, nullptr, &module));
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cp.stage.module = module;
    cp.stage.pName = "main";
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.layout = layout;
    VkPipeline pipeline{};
    VK_CALL(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline));
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ci.queueFamilyIndex = family;
    VkCommandPool commands{};
    VK_CALL(vkCreateCommandPool(device, &ci, nullptr, &commands));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = commands;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    VkCommandBuffer cmd{};
    VK_CALL(vkAllocateCommandBuffers(device, &ca, &cmd));
    VkCommandBufferBeginInfo start{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK_CALL(vkBeginCommandBuffer(cmd, &start));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, layoutCount, sets, 0, nullptr);
    if (pushBytes)
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes, push.data());
    vkCmdDispatch(cmd, x, y, z);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
                         nullptr, 0, nullptr);
    VK_CALL(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VK_CALL(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    VK_CALL(vkQueueWaitIdle(queue));
    std::ofstream out(argv[3], std::ios::binary);
    for (auto &b : buffers)
        out.write(static_cast<const char *>(b.data), b.bytes);
    out.close();
    check(bool(out), "output failed");
    vkDestroyCommandPool(device, commands, nullptr);
    vkDestroyPipeline(device, pipeline, nullptr);
    vkDestroyShaderModule(device, module, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyDescriptorPool(device, pool, nullptr);
    for (uint32_t i = 0; i < layoutCount; ++i)
        vkDestroyDescriptorSetLayout(device, layouts[i], nullptr);
    for (auto &b : buffers)
    {
        vkUnmapMemory(device, b.memory);
        vkDestroyBuffer(device, b.handle, nullptr);
        vkFreeMemory(device, b.memory, nullptr);
    }
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
    return 0;
}
catch (const std::exception &error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
