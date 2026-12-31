#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansGpuCommands.h"
#include "VansProjectRenderPassRuntime.h"
#include "VansVKDevice.h"
#include "VansVKDescriptorManager.h"
#include "VansTexture.h"
#include "../VansShaderManager.h"
#include "../VansScene.h"
#include "../VansRenderThreadTransaction.h"
#include <spirv_cross/spirv_cross.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>

namespace VansGraphics
{
namespace
{
using Groups = std::array<std::uint32_t, 3>;
struct Format { const char* name; VkFormat vk; spv::ImageFormat spirv; unsigned bytes; };
constexpr Format Formats[] = {
    {"rgba16f", VK_FORMAT_R16G16B16A16_SFLOAT, spv::ImageFormatRgba16f, 8},
    {"rgba32f", VK_FORMAT_R32G32B32A32_SFLOAT, spv::ImageFormatRgba32f, 16},
    {"rgba8", VK_FORMAT_R8G8B8A8_UNORM, spv::ImageFormatRgba8, 4},
    {"r32f", VK_FORMAT_R32_SFLOAT, spv::ImageFormatR32f, 4}
};
bool Fail(std::string& error, const std::string& message) { error = message; return false; }
struct Binding
{
    VkDescriptorSetLayoutBinding layout{};
    std::vector<std::uint8_t> values;
    VansGpuHandle resource;
};

struct Submit final : IVansRenderThreadTransaction
{
    std::function<bool(VansVKDevice&)> record;
    explicit Submit(std::function<bool(VansVKDevice&)> fn) : record(std::move(fn)) {}
    bool RequiresIdle() const override { return false; }
    bool Execute(VansGraphicsDevice& backend) override
    {
        auto* device = dynamic_cast<VansVKDevice*>(&backend);
        return device && record(*device);
    }
};
}

struct VansGpuResource
{
    VansGpuResourceDesc desc;
    const Format* format = nullptr;
    VansTexture* texture = nullptr;
    VansVKBuffer* buffer = nullptr;
    bool initialized = false;
    std::string outputKey;
    std::uint64_t generation = 0;
};
struct VansComputeInstance::Data
{
    std::string name;
    std::uint64_t generation = 0;
    std::weak_ptr<int> world;
    Groups local{};
    std::vector<VansKernelField> fields;
    std::vector<bool> assigned;
    std::map<unsigned, Binding> bindings;
    size_t Find(const std::string& key) const
    {
        size_t result = fields.size();
        for (size_t i = 0; i < fields.size(); ++i)
        {
            const auto& name = fields[i].name;
            if (name != key && name.substr(name.find_last_of('.') + 1) != key) continue;
            if (result != fields.size()) return fields.size();
            result = i;
        }
        return result;
    }
    bool Reflect(const ShaderModuleData& module, const VkPhysicalDeviceLimits& limits, std::string& error)
    {
        using namespace spirv_cross;
        std::vector<std::uint32_t> words(module.m_ShaderSPIRVCode.size() / 4);
        if (words.empty() || words.size() * 4 != module.m_ShaderSPIRVCode.size()) return Fail(error, "Missing compute SPIR-V");
        std::memcpy(words.data(), module.m_ShaderSPIRVCode.data(), words.size() * 4);
        Compiler c(std::move(words));
        const auto resources = c.get_shader_resources(c.get_active_interface_variables());
        if (!resources.push_constant_buffers.empty() || !resources.separate_samplers.empty() ||
            !resources.separate_images.empty() || !resources.atomic_counters.empty() ||
            !resources.acceleration_structures.empty() || !resources.subpass_inputs.empty())
            return Fail(error, "Unsupported compute interface");
        std::uint64_t threads = 1;
        for (unsigned i = 0; i < 3; ++i)
        {
            local[i] = c.get_execution_mode_argument(spv::ExecutionModeLocalSize, i);
            if (!local[i] || local[i] > limits.maxComputeWorkGroupSize[i]) return Fail(error, "Invalid kernel local size");
            threads *= local[i];
        }
        if (threads > limits.maxComputeWorkGroupInvocations) return Fail(error, "Too many invocations per group");
        const auto add = [&](const Resource& resource, VkDescriptorType kind)
        {
            const auto slot = c.get_decoration(resource.id, spv::DecorationBinding);
            const auto& variable = c.get_type(resource.type_id);
            const auto& block = c.get_type(resource.base_type_id);
            if (c.get_decoration(resource.id, spv::DecorationDescriptorSet) ||
                !variable.array.empty() || bindings.count(slot) || resource.name.empty())
                return Fail(error, "Invalid, duplicate or unnamed kernel binding: " + resource.name);
            auto& binding = bindings[slot];
            binding.layout = {slot, kind, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            if (kind == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
            {
                const auto bytes = c.get_declared_struct_size(block);
                if (!bytes || bytes > limits.maxUniformBufferRange) return Fail(error, "Invalid uniform block size");
                binding.values.resize(bytes);
                for (unsigned i = 0; i < block.member_types.size(); ++i)
                {
                    const auto& type = c.get_type(block.member_types[i]);
                    const auto member = c.get_member_name(block.self, i);
                    if (member.empty() || type.width != 32 || type.columns != 1 || type.vecsize > 4 ||
                        type.array.size() > 1 || (!type.array.empty() && !type.array_size_literal[0]))
                        return Fail(error, "Unsupported kernel field " + member);
                    VansKernelField field;
                    field.name = resource.name + "." + member;
                    if (type.basetype == SPIRType::Float)
                        field.type = type.vecsize == 1 ? "float" : "vec" + std::to_string(type.vecsize);
                    else if (type.basetype == SPIRType::Int && type.vecsize == 1) field.type = "int";
                    else if (type.basetype == SPIRType::UInt && type.vecsize == 1) field.type = "uint";
                    else return Fail(error, "Unsupported kernel value " + field.name);
                    field.binding = slot;
                    field.offset = c.type_struct_member_offset(block, i);
                    field.count = type.array.empty() ? 1 : type.array.front();
                    field.stride = type.array.empty() ? type.vecsize * 4 : c.type_struct_member_array_stride(block, i);
                    if (!field.count || field.offset + std::uint64_t(field.count - 1) * field.stride + type.vecsize * 4 > bytes)
                        return Fail(error, "Invalid kernel field range");
                    fields.push_back(std::move(field));
                }
                return true;
            }
            VansKernelField field;
            field.name = resource.name;
            field.binding = slot;
            if (kind == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            {
                const auto flags = c.get_buffer_block_flags(resource.id);
                field.type = "buffer";
                field.read = !flags.get(spv::DecorationNonReadable);
                field.write = !flags.get(spv::DecorationNonWritable);
                if (block.member_types.empty()) return Fail(error, "Empty storage block");
                const auto last = static_cast<unsigned>(block.member_types.size() - 1);
                const auto& tail = c.get_type(block.member_types[last]);
                field.count = static_cast<unsigned>(c.get_declared_struct_size(block));
                if (!tail.array.empty() && tail.array.back() == 0)
                    field.stride = c.type_struct_member_array_stride(block, last);
            }
            else
            {
                const auto& image = variable.image;
                if (image.dim != spv::Dim2D || image.arrayed || image.ms || image.depth ||
                    c.get_type(image.type).basetype != SPIRType::Float) return Fail(error, "Expected floating point image2D");
                const bool storage = kind == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                field.type = storage ? "image2D" : "sampler2D";
                field.read = !storage || !c.has_decoration(resource.id, spv::DecorationNonReadable);
                field.write = storage && !c.has_decoration(resource.id, spv::DecorationNonWritable);
                if (storage)
                {
                    for (const auto& format : Formats) if (format.spirv == image.format) field.format = format.name;
                    if (field.format.empty()) return Fail(error, "Missing or unsupported storage image format");
                }
            }
            fields.push_back(std::move(field));
            return true;
        };
        for (const auto& r : resources.uniform_buffers) if (!add(r, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)) return false;
        for (const auto& r : resources.storage_buffers) if (!add(r, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)) return false;
        for (const auto& r : resources.storage_images) if (!add(r, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)) return false;
        for (const auto& r : resources.sampled_images) if (!add(r, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)) return false;
        for (const auto& f : fields) if (Find(f.name) == fields.size()) return Fail(error, "Ambiguous kernel field " + f.name);
        assigned.resize(fields.size());
        return true;
    }
};

VansComputeInstance::VansComputeInstance(std::shared_ptr<Data> data) : m_Data(std::move(data)) {}
const std::vector<VansKernelField>& VansComputeInstance::Fields() const { return m_Data->fields; }
Groups VansComputeInstance::ThreadGroupSizes() const { return m_Data->local; }
bool VansComputeInstance::Set(const std::string& name, const std::string& type,
    const std::vector<double>& values, std::string& error)
{
    const size_t i = m_Data->Find(name);
    if (m_Data->world.expired() || i == Fields().size()) return Fail(error, "Stale, missing or ambiguous kernel parameter " + name);
    const auto& field = Fields()[i];
    auto& binding = m_Data->bindings.at(field.binding);
    const auto length = type == "vec4" ? 4u : type == "vec3" ? 3u : type == "vec2" ? 2u : 1u;
    if (type != field.type || binding.values.empty() || values.size() != length * field.count)
        return Fail(error, "Kernel value type or length mismatch: " + name);
    for (const auto v : values)
        if (!std::isfinite(v) || std::abs(v) > (std::numeric_limits<float>::max)() ||
            (type == "int" && (v < INT32_MIN || v > INT32_MAX || std::trunc(v) != v)) ||
            (type == "uint" && (v < 0 || v > UINT32_MAX || std::trunc(v) != v)))
            return Fail(error, "Invalid kernel value: " + name);
    for (size_t j = 0; j < values.size(); ++j)
    {
        auto* dst = binding.values.data() + field.offset + (j / length) * field.stride + (j % length) * 4;
        if (type == "int" || type == "uint")
        {
            const auto bits = static_cast<std::uint32_t>(static_cast<std::int64_t>(values[j]));
            std::memcpy(dst, &bits, 4);
        }
        else { const auto value = static_cast<float>(values[j]); std::memcpy(dst, &value, 4); }
    }
    m_Data->assigned[i] = true;
    return true;
}

bool VansComputeInstance::Bind(const std::string& name, VansGpuHandle resource, std::string& error)
{
    const auto i = m_Data->Find(name);
    if (!resource || m_Data->world.expired() || i == Fields().size()) return Fail(error, "Invalid resource or kernel field " + name);
    const auto& field = Fields()[i];
    const auto& d = resource->desc;
    if (field.type == "buffer" ? (!resource->buffer || !d.storage || d.bytes < field.count + field.stride ||
            (field.stride && (d.bytes - field.count) % field.stride != 0)) :
        field.type == "image2D" ? (!resource->texture || !d.storage || d.format != field.format) :
        field.type == "sampler2D" ? (!resource->texture || !d.sampled) : true)
        return Fail(error, "Kernel resource type, format, layout or usage mismatch: " + name);
    m_Data->bindings.at(field.binding).resource = std::move(resource);
    m_Data->assigned[i] = true;
    return true;
}

namespace
{
struct Allocation
{
    VkDevice device;
    std::shared_ptr<VansGpuResource> handle = std::make_shared<VansGpuResource>();
    std::unique_ptr<VansTexture> texture;
    std::unique_ptr<VansVKBuffer> buffer;
    ~Allocation()
    {
        handle->texture = nullptr;
        handle->buffer = nullptr;
        if (buffer) buffer->DestroyVulkanBuffer(device);
    }
};
struct Job
{
    VkDevice device;
    VansFrameSubmitOrchestrator graph;
    VansFrameSubmitNode node;
    VansVKCommandBuffer command;
    std::vector<VansGpuHandle> held;
    VansProjectRenderPassRuntime::ReadableOutput output;
    std::vector<std::unique_ptr<VansVKBuffer>> buffers;
    std::vector<VkDescriptorSet> sets;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::shared_ptr<VansGpuResult> ticket = std::make_shared<VansGpuResult>();
    ~Job()
    {
        graph.Shutdown();
        command.DestroyVulkanCommandBuffer(device);
        if (node.fence) vkDestroyFence(device, node.fence, nullptr);
        auto* manager = VansVKDescriptorManager::GetInstance();
        if (!sets.empty()) manager->DestroyDescriptorSet(sets);
        if (layout) manager->ReleaseDescriptorSetLayout(layout);
        for (auto& buffer : buffers) buffer->DestroyVulkanBuffer(device);
    }
    bool Begin(VansVKDevice& vk, const char* operation, std::string& error)
    {
        device = vk.GetLogicDevice();
        vk.BindResourceSubmission(graph);
        node.name = operation;
        const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        CommandBufferCreateParams params{VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (vkCreateFence(device, &info, nullptr, &node.fence) != VK_SUCCESS ||
            !command.CreateVulkanCommandBuffer(vk, vk.GetGraphicsQueueFamilyIndex(), params) ||
            !command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
            return Fail(error, "Cannot begin GPU resource command");
        node.commandBuffers.push_back(command.GetVKCommandBuffer());
        return true;
    }
    bool Execute(std::string& error)
    {
        if (!command.EndCommandBufferRecord()) return Fail(error, "Cannot end GPU resource command");
        graph.AddNode(node);
        if (!graph.Validate(&error)) return false;
        return graph.Execute() || Fail(error, graph.GetLastError());
    }
    VansVKBuffer* HostBuffer(unsigned bytes, VkBufferUsageFlags usage)
    {
        auto& buffer = buffers.emplace_back(std::make_unique<VansVKBuffer>());
        if (!buffer->CreatVulkanBuffer(device, bytes, VK_FORMAT_UNDEFINED, usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) || !buffer->PersistentMap()) return nullptr;
        return buffer.get();
    }
    void Access(const VansGpuHandle& r, VkPipelineStageFlags stage, VkAccessFlags access, bool write, VkImageLayout layout)
    {
        held.push_back(r);
        VansSubmitResourceAccess entry;
        entry.name = "gpu." + std::to_string(reinterpret_cast<std::uintptr_t>(r.get()));
        entry.image = r->texture || output.image;
        if (output.image) entry.name = r->outputKey;
        entry.physical = output.image ? VansPhysicalResourceIdentity::ForImage(output.image) : entry.image ? VansPhysicalResourceIdentity::ForImage(r->texture->GetImage().GetImage()) :
            VansPhysicalResourceIdentity::ForBuffer(r->buffer->GetNativeBuffer());
        entry.access = access;
        entry.stages = stage;
        entry.write = write;
        entry.layout = layout;
        entry.persistent = true;
        node.resources.push_back(std::move(entry));
    }
    // 所有脚本操作与材质绘制都走图形队列。作用域覆盖先前提交，纹理离开命令时恢复采样布局。
    void Barrier(const VansGpuHandle& r, VkPipelineStageFlags stage, VkAccessFlags access, VkImageLayout layout, bool finish)
    {
        const auto cmd = command.GetVKCommandBuffer();
        const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        const VkAccessFlags rw = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        if (r->buffer)
        {
            VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            b.srcAccessMask = finish ? access : rw;
            b.dstAccessMask = finish ? rw : access;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.buffer = r->buffer->GetNativeBuffer();
            b.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cmd, finish ? stage : all, finish ? all : stage, 0, 0, nullptr, 1, &b, 0, nullptr);
            return;
        }
        const auto base = r->desc.sampled ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = finish ? layout : (r->initialized ? base : VK_IMAGE_LAYOUT_UNDEFINED);
        b.newLayout = finish ? base : layout;
        b.srcAccessMask = finish ? access : (r->initialized ? rw : 0);
        b.dstAccessMask = finish ? rw : access;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.image = output.image ? output.image : r->texture->GetImage().GetImage();
        vkCmdPipelineBarrier(cmd, finish ? stage : all, finish ? all : stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    void Complete(bool wait)
    {
        const VkResult status = wait ? (graph.WaitForCompletion() ? VK_SUCCESS : VK_ERROR_DEVICE_LOST) : graph.PollCompletion();
        if (status == VK_NOT_READY) return;
        if (status != VK_SUCCESS || (ticket->range.size &&
            buffers.back()->InvalidateMappedRange(0, ticket->range.size) != VK_SUCCESS))
        {
            ticket->state = VansGpuResult::State::Failed;
            ticket->error = "GPU command completion or host visibility failed";
            return;
        }
        if (ticket->range.size)
        {
            const auto* first = static_cast<const std::uint8_t*>(buffers.back()->GetMappedPtr());
            ticket->data.assign(first, first + ticket->range.size);
        }
        ticket->state = VansGpuResult::State::Complete;
    }
};
}

struct VansGpuCommands::State
{
    VansScene& scene;
    std::shared_ptr<int> world = std::make_shared<int>();
    std::deque<std::unique_ptr<Job>> pending;
    std::vector<std::unique_ptr<Allocation>> allocations;
    explicit State(VansScene& owner) : scene(owner) {}
    void Collect(bool wait)
    {
        while (!pending.empty())
        {
            auto& job = pending.front();
            job->Complete(wait);
            if (job->ticket->state == VansGpuResult::State::Pending) break;
            pending.pop_front();
        }
        allocations.erase(std::remove_if(allocations.begin(), allocations.end(),
            [](const auto& a) { return a->handle.use_count() == 1; }), allocations.end());
    }
    bool Run(std::function<bool(VansVKDevice&)> fn, std::string& error)
    {
        error.clear();
        auto task = std::make_unique<Submit>([&](VansVKDevice& vk) {
            Collect(false);
            return fn(vk);
        });
        if (scene.ExecuteRenderThreadTransaction(std::move(task))) return true;
        if (error.empty()) error = "Render thread rejected GPU request";
        return false;
    }
    bool Owns(const VansGpuHandle& resource) const
    {
        return std::any_of(allocations.begin(), allocations.end(), [&](const auto& a) { return a->handle == resource; });
    }
};

VansGpuCommands::VansGpuCommands(VansScene& scene) : m_State(std::make_unique<State>(scene)) {}
VansGpuCommands::~VansGpuCommands()
{
    // 场景卸载已有渲染屏障。仅回收本服务尚未轮询的命令，脚本对象不接收任何回调。
    m_State->Collect(true);
}
void VansGpuCommands::Poll()
{
    if (m_State->pending.empty() && std::none_of(m_State->allocations.begin(), m_State->allocations.end(),
        [](const auto& a) { return a->handle.use_count() == 1; })) return;
    std::string error;
    m_State->Run([](VansVKDevice&) { return true; }, error);
}

VansGpuHandle VansGpuCommands::OpenOutput(const std::string& key, std::string& error)
{
    VansGpuHandle result;
    m_State->Run([&](VansVKDevice& vk) {
        const auto view = vk.ProjectRenderPassRuntime().AcquireReadableOutput(key);
        if (!view.image) return Fail(error, "Expected published, readable project color output " + key);
        static constexpr Format r8{"r8", VK_FORMAT_R8_UNORM, spv::ImageFormatR8, 1};
        const Format* format = view.format == r8.vk ? &r8 : nullptr;
        for (const auto& f : Formats) if (f.vk == view.format) format = &f;
        if (!format) return Fail(error, "Unsupported color output format " + key);
        auto a = std::make_unique<Allocation>();
        a->device = vk.GetLogicDevice();
        auto& r = *a->handle;
        r.outputKey = key;
        r.generation = view.generation;
        r.initialized = r.desc.readback = true;
        r.desc.width = view.extent.width;
        r.desc.height = view.extent.height;
        r.format = format;
        r.desc.format = format->name;
        result = a->handle;
        m_State->allocations.push_back(std::move(a));
        return true;
    }, error);
    return result;
}

VansGpuHandle VansGpuCommands::Create(const VansGpuResourceDesc& desc, std::string& error)
{
    VansGpuHandle result;
    m_State->Run([&](VansVKDevice& vk) {
        auto a = std::make_unique<Allocation>();
        a->device = vk.GetLogicDevice();
        auto& r = *a->handle;
        r.desc = desc;
        if (desc.bytes)
        {
            if (desc.width || desc.height || desc.sampled || !desc.storage || desc.bytes % 4 ||
                desc.bytes > vk.GetDeviceProperties().limits.maxStorageBufferRange) return Fail(error, "Invalid storage buffer description");
            a->buffer = std::make_unique<VansVKBuffer>();
            if (!a->buffer->CreatVulkanBuffer(a->device, desc.bytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | (desc.readback ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : 0)))
                return Fail(error, "Storage buffer allocation failed");
            r.buffer = a->buffer.get();
        }
        else
        {
            for (const auto& f : Formats) if (f.name == desc.format) r.format = &f;
            if (!r.format || !desc.width || !desc.height || (!desc.storage && !desc.sampled))
                return Fail(error, "Invalid texture2d description");
            const VkImageUsageFlags usage = (desc.sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0) |
                (desc.storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0) | (desc.readback ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
            VkImageFormatProperties properties{};
            if (vkGetPhysicalDeviceImageFormatProperties(vk.GetPhysicalDevice(), r.format->vk, VK_IMAGE_TYPE_2D,
                VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties) != VK_SUCCESS ||
                desc.width > properties.maxExtent.width || desc.height > properties.maxExtent.height)
                return Fail(error, "Unsupported format, size or image usage");
            a->texture = std::make_unique<VansTexture>();
            if (!a->texture->GetImage().CreateVulkanImage(a->device, {desc.width, desc.height, 1}, r.format->vk, 1, 1,
                VK_IMAGE_TYPE_2D, usage, VK_SAMPLE_COUNT_1_BIT, false, true, desc.sampled, VK_SAMPLER_ADDRESS_MODE_REPEAT,
                false, VK_COMPARE_OP_LESS_OR_EQUAL, VK_IMAGE_VIEW_TYPE_2D)) return Fail(error, "Texture allocation failed");
            r.texture = a->texture.get();
        }
        result = a->handle;
        m_State->allocations.push_back(std::move(a));
        return true;
    }, error);
    return result;
}

VansTexture* VansGpuCommands::SampledTexture(const VansGpuHandle& r, const std::string& semantic) const
{
    return r && m_State->Owns(r) && r->initialized && r->desc.sampled && r->desc.semantic == semantic ? r->texture : nullptr;
}

std::shared_ptr<VansComputeInstance> VansGpuCommands::CreateInstance(const std::string& guid,
    const std::string& kernel, std::string& error)
{
    auto data = std::make_shared<VansComputeInstance::Data>();
    if (!m_State->Run([&](VansVKDevice& vk) {
        auto& manager = VansShaderManager::Get();
        const auto* entry = manager.FindKernel(guid, kernel);
        const auto* shader = entry ? manager.FindComputeShader(entry->name) : nullptr;
        if (!shader || !shader->m_ShaderModuleDataMap.count(VK_SHADER_STAGE_COMPUTE_BIT))
            return Fail(error, "Missing or ambiguous compute kernel " + guid + "/" + kernel);
        data->name = entry->name;
        data->generation = shader->GetShaderBinaryHash();
        data->world = m_State->world;
        try
        {
            return data->Reflect(shader->m_ShaderModuleDataMap.at(VK_SHADER_STAGE_COMPUTE_BIT), vk.GetDeviceProperties().limits, error);
        }
        catch (const std::exception& ex) { return Fail(error, ex.what()); }
    }, error)) return {};
    return std::make_shared<VansComputeInstance>(std::move(data));
}

VansGpuTicket VansGpuCommands::Dispatch(const VansComputeInstance& instance, Groups groups, std::string& error)
{
    const auto& kernel = *instance.m_Data;
    if (kernel.world.lock() != m_State->world) { error = "Stale compute instance"; return {}; }
    VansGpuTicket result;
    m_State->Run([&](VansVKDevice& vk) {
        auto* shader = VansShaderManager::Get().FindComputeShader(kernel.name);
        if (!shader || shader->GetShaderBinaryHash() != kernel.generation) return Fail(error, "Kernel changed, recreate instance");
        const auto limits = vk.GetDeviceProperties().limits;
        for (unsigned i = 0; i < 3; ++i)
            if (!groups[i] || groups[i] > limits.maxComputeWorkGroupCount[i]) return Fail(error, "Invalid dispatch group count");
        if (m_State->pending.size() >= 256) return Fail(error, "GPU command queue full");
        struct Access
        {
            VkAccessFlags mask = 0;
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        };
        std::map<VansGpuHandle, Access> accesses;
        for (size_t i = 0; i < kernel.fields.size(); ++i)
        {
            const auto& f = kernel.fields[i];
            if (!kernel.assigned[i]) return Fail(error, "Missing kernel input " + f.name);
            auto& r = kernel.bindings.at(f.binding).resource;
            if (!r) continue;
            if (!m_State->Owns(r) || (f.read && !r->initialized))
                return Fail(error, "Uninitialized or stale kernel resource " + f.name);
            auto [entry, first] = accesses.try_emplace(r);
            auto& use = entry->second;
            if (!first && ((use.mask & VK_ACCESS_SHADER_WRITE_BIT) || f.write))
                return Fail(error, "Aliased read/write kernel input " + f.name);
            if (f.read) use.mask |= VK_ACCESS_SHADER_READ_BIT;
            if (f.write) use.mask |= VK_ACCESS_SHADER_WRITE_BIT;
            // 同一纹理可能同时作为只读存储图和采样图。所有描述符与屏障共用一个布局。
            if (r->texture && (first || f.type == "image2D"))
                use.layout = f.type == "image2D" ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        auto job = std::make_unique<Job>();
        if (!job->Begin(vk, "ScriptDispatch", error)) return false;
        auto* descriptors = VansVKDescriptorManager::GetInstance();
        std::vector<VkDescriptorSetLayoutBinding> layouts;
        for (const auto& [index, binding] : kernel.bindings) layouts.push_back(binding.layout);
        if (!descriptors->CreateDesciptorSetLayout(layouts, job->layout) ||
            !descriptors->AllocateDescriptorSet({job->layout}, job->sets) ||
            !shader->GetComputePipeline(job->device, {job->layout})) return Fail(error, "Cannot prepare kernel pipeline");
        for (const auto& [index, binding] : kernel.bindings)
        {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = job->sets.front();
            write.dstBinding = index;
            write.descriptorCount = 1;
            write.descriptorType = binding.layout.descriptorType;
            VkDescriptorBufferInfo buffer{};
            VkDescriptorImageInfo image{};
            const auto& r = binding.resource;
            if (!r)
            {
                auto* params = job->HostBuffer(static_cast<unsigned>(binding.values.size()), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
                if (!params) return Fail(error, "Cannot allocate kernel uniform block");
                params->UpdateMapped(binding.values.data(), 0, binding.values.size());
                buffer = {params->GetNativeBuffer(), 0, binding.values.size()};
                write.pBufferInfo = &buffer;
            }
            else if (r->buffer)
            {
                buffer = {r->buffer->GetNativeBuffer(), 0, r->desc.bytes};
                write.pBufferInfo = &buffer;
            }
            else
            {
                const bool sample = write.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                image = {sample ? r->texture->GetImage().GetSampler() : VK_NULL_HANDLE, r->texture->GetImage().GetImageView(),
                    accesses.at(r).layout};
                write.pImageInfo = &image;
            }
            vkUpdateDescriptorSets(job->device, 1, &write, 0, nullptr);
        }
        const auto transition = [&](bool finish)
        {
            for (const auto& [r, use] : accesses)
            {
                if (!finish) job->Access(r, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, use.mask,
                    (use.mask & VK_ACCESS_SHADER_WRITE_BIT) != 0, use.layout);
                job->Barrier(r, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, use.mask, use.layout, finish);
            }
        };
        transition(false);
        job->command.DispatchCompute(*shader, groups[0], groups[1], groups[2], job->sets);
        transition(true);
        if (!job->Execute(error)) return false;
        result = job->ticket;
        m_State->pending.push_back(std::move(job));
        for (auto& a : m_State->allocations)
        {
            auto& r = *a->handle;
            const auto found = accesses.find(a->handle);
            if (found == accesses.end() || !(found->second.mask & VK_ACCESS_SHADER_WRITE_BIT)) continue;
            r.initialized = true;
            if (r.texture)
            {
                r.texture->GetImage().SetTrackedImageLayout(r.desc.sampled ?
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL);
                r.texture->NotifySampledContentChanged();
            }
        }
        return true;
    }, error);
    return result;
}

VansGpuTicket VansGpuCommands::ReadbackAsync(VansGpuHandle r, VansGpuRange range, std::string& error)
{
    VansGpuTicket result;
    m_State->Run([&](VansVKDevice& vk) {
        if (!r || !m_State->Owns(r) || !r->initialized || !r->desc.readback) return Fail(error, "Resource is not readable");
        if (m_State->pending.size() >= 256) return Fail(error, "GPU command queue full");
        const auto& desc = r->desc;
        unsigned pitch = 0;
        if (r->buffer)
        {
            if (range.x || range.y || range.width || range.height || range.offset >= desc.bytes)
                return Fail(error, "Invalid buffer range");
            if (!range.size) range.size = desc.bytes - range.offset;
            if (range.size > desc.bytes - range.offset) return Fail(error, "Buffer readback out of bounds");
        }
        else
        {
            if (range.offset || range.size || range.x >= desc.width || range.y >= desc.height)
                return Fail(error, "Invalid texture range");
            if (!range.width) range.width = desc.width - range.x;
            if (!range.height) range.height = desc.height - range.y;
            if (range.width > desc.width - range.x || range.height > desc.height - range.y ||
                std::uint64_t(range.width) * range.height * r->format->bytes > UINT32_MAX)
                return Fail(error, "Texture readback out of bounds");
            pitch = range.width * r->format->bytes;
            range.size = pitch * range.height;
        }
        auto job = std::make_unique<Job>();
        if (!job->Begin(vk, "ResourceReadback", error)) return false;
        if (!r->outputKey.empty())
        {
            job->output = vk.ProjectRenderPassRuntime().AcquireReadableOutput(r->outputKey);
            if (!job->output.image || r->generation != job->output.generation)
                return Fail(error, "Expired project output " + r->outputKey);
        }
        auto* host = job->HostBuffer(range.size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        if (!host) return Fail(error, "Cannot allocate readback staging");
        job->ticket->range = range;
        job->ticket->format = desc.bytes ? "bytes" : desc.format;
        job->ticket->rowPitch = pitch;
        constexpr auto stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr auto access = VK_ACCESS_TRANSFER_READ_BIT;
        const auto layout = r->buffer ? VK_IMAGE_LAYOUT_UNDEFINED :
            job->output.image ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        job->Access(r, stage, access, false, layout);
        job->node.resources.push_back({"gpu.staging", stage, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            false, true, false, true, VansPhysicalResourceIdentity::ForBuffer(host->GetNativeBuffer())});
        job->Barrier(r, stage, access, layout, false);
        const auto cmd = job->command.GetVKCommandBuffer();
        if (r->buffer)
        {
            const VkBufferCopy copy{range.offset, 0, range.size};
            vkCmdCopyBuffer(cmd, r->buffer->GetNativeBuffer(), host->GetNativeBuffer(), 1, &copy);
        }
        else
        {
            VkBufferImageCopy copy{};
            copy.imageOffset = {int(range.x), int(range.y), 0};
            copy.imageExtent = {range.width, range.height, 1};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            vkCmdCopyImageToBuffer(cmd, job->output.image ? job->output.image : r->texture->GetImage().GetImage(), layout, host->GetNativeBuffer(), 1, &copy);
        }
        job->Barrier(r, stage, access, layout, true);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, stage, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        if (!job->Execute(error)) return false;
        result = job->ticket;
        m_State->pending.push_back(std::move(job));
        return true;
    }, error);
    return result;
}
}
