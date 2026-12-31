#define VK_NO_PROTOTYPES
#include "MaterialTestSurface.h"
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/VansCameraFrameData.h"
#include "../EngineCore/RenderCore/VansTemporalProjection.h"
#include "../EngineCore/RenderCore/VansMaterial.h"
#include "../EngineCore/RenderCore/VansRenderSceneSnapshot.h"
#include "../EngineCore/RenderCore/VegetationCore/GrassEnergyLUT.h"
#include "../EngineCore/RenderCore/VegetationCore/VansVegetationSystem.h"
#include "../EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKSSGI.h"
#include "../EngineCore/RenderCore/GICore/VansGIReceiverVisibility.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeAtlasResidency.h"
#include "../EngineCore/RenderCore/GICore/VansGIProbeLayout.h"
#include "../../EngineAssets/Shaders/SSGI/SSGIReconstructSplitPolicy.h"
#include "Shaders/SSGIImportanceSamplingContract.h"
#include <glm/gtc/packing.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
    using namespace VansGraphics;
    using DirectionalStatistics = std::array<uint32_t, VansVKSSGI::DirectionalStatisticsWordCount>;
    constexpr uint32_t Width = 17, Height = 13, Count = Width * Height;
    enum ImageSlot { Position, Motion, Normal, Material, Raw, HistoryA, HistoryB, SurfaceA, SurfaceB, Atrous, GrassEnergy,
        GatherDepth, GatherHiZ, GatherCache, GatherSurface, GatherSky, GatherIrradiance, GatherVisibility, RawHalf,
        ClipmapDirection,ClipmapPreviousDirection,ClipmapFiltered,
        DirectionalCache,DirectionalPrevious,DirectionalSurface,DirectionalIdentity,DirectionalPreviousIdentity,
        DirectionalWorld,DirectionalMoments,DirectionalIrradiance,PartitionCache,PartitionLeaves,
        PartitionGuide,PartitionPreviousGuide,ImageCount };
    std::atomic<uint32_t> validationErrors{0};
    VKAPI_ATTR VkBool32 VKAPI_CALL Validation(VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void*)
    {
        ++validationErrors;
        std::cerr << "[SSGI Vulkan] " << message->pMessage << '\n';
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
            if (root == root.root_path()) throw std::runtime_error("SSGI shader not found");
            root = root.parent_path();
        }
    }
    glm::vec4 PairCode(uint32_t code)
    {
        return glm::vec4(glm::unpackHalf1x16(uint16_t(1024u+code*(1u+SSGI_CLIPMAP_RADIX))));
    }
    template<class Field>
    uint32_t ClipmapCode(Field& field,uint32_t bin,uint32_t pixel,uint32_t pixels)
    {
        const auto pair=glm::packHalf1x16(field[(SSGI_CLIPMAP_DIRECTION_COUNT+bin/8u)*pixels+pixel][bin/2u%4u])-1024u;
        return bin%2u?pair/SSGI_CLIPMAP_RADIX:pair%SSGI_CLIPMAP_RADIX;
    }

    struct Image { VkImage image{}; VkImageView view{}; VkDeviceMemory memory{}; VkFormat format{}; uint32_t components = 4, width = Width, height = Height, mipLevels = 1,layers=1; bool half = false; };
    struct Buffer { VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped{}; VkDeviceSize size{}; };
    struct Pipeline { VkDescriptorSetLayout setLayout{}; VkPipelineLayout layout{}; VkShaderModule shader{}; VkPipeline pipeline{}; };
    // 直接调度正式 Gather / Temporal / A-trous SPIR-V，17x13 同时覆盖越界 workgroup。
    struct Fixture
    {
        VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{};
        uint32_t family = 0; VkDebugUtilsMessengerEXT messenger{};
        PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
        VkCommandPool commands{}; VkCommandBuffer command{}; VkDescriptorPool pool{}; VkSampler sampler{};
        VkSampler grassEnergySampler{};
        VkDescriptorSetLayout cameraLayout{}; VkDescriptorSet cameraSet{};
        std::array<VkDescriptorSet, 2> temporalSets{}, atrousSets{};
        std::array<VkDescriptorSet, 2> gatherSets{};
        VkDescriptorSet clipmapFilterSet{};
        std::array<Image, ImageCount> images{};
        std::array<Buffer, 40> buffers{}; // 33–36 为 GPU 光照历史输入、两个响应槽、待更新状态。
        std::array<Pipeline, 19> pipelines{};
        std::array<VkDescriptorSet,2> lightingHistorySets{};
        VkDeviceSize uploadOffset = 0;
        VansCameraDataGPU camera{};
        std::vector<glm::vec4> position, motion, normal, material, raw;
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
                if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
                if (cameraLayout) vkDestroyDescriptorSetLayout(device, cameraLayout, nullptr);
                if (sampler) vkDestroySampler(device, sampler, nullptr);
                if (grassEnergySampler) vkDestroySampler(device, grassEnergySampler, nullptr);
                for (auto& i : images)
                {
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
        void CreateBuffer(uint32_t slot, VkDeviceSize size,
            VkMemoryPropertyFlags memoryFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        {
            auto& b = buffers[slot]; b.size = size;
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = size; info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            Require(vkCreateBuffer(device, &info, nullptr, &b.buffer), "create buffer");
            VkMemoryRequirements requirements; vkGetBufferMemoryRequirements(device, b.buffer, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, memoryFlags);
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
        void Upload(ImageSlot slot, const std::vector<glm::vec4>& data, uint32_t mip = 0)
        {
            auto& image = images[slot];
            Expect(mip < image.mipLevels, "Upload mip outside image");
            const uint32_t width = std::max(image.width >> mip, 1u), height = std::max(image.height >> mip, 1u);
            const uint32_t count = width * height * image.layers;
            const VkDeviceSize bytes = count * image.components * (image.half ? 2u : 4u);
            Expect(data.size() == count && uploadOffset + bytes <= buffers[2].size, "Upload overflow");
            auto* destination = static_cast<uint8_t*>(buffers[2].mapped) + uploadOffset;
            for (uint32_t i = 0; i < count; ++i) for (uint32_t c = 0; c < image.components; ++c)
            {
                if (image.half) reinterpret_cast<uint16_t*>(destination)[i * image.components + c] = glm::packHalf1x16(data[i][c]);
                else reinterpret_cast<float*>(destination)[i * image.components + c] = data[i][c];
            }
            VkBufferImageCopy copy{}; copy.bufferOffset = uploadOffset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, image.layers}; copy.imageExtent = {width, height, 1};
            vkCmdCopyBufferToImage(command, buffers[2].buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            uploadOffset = (uploadOffset + bytes + 15u) & ~VkDeviceSize(15u);
        }
        VkDeviceSize ReadImageToHost(ImageSlot slot)
        {
            const auto& image = images[slot];
            const uint32_t count=image.width*image.height*image.layers;
            const VkDeviceSize bytes = VkDeviceSize(count)*image.components*(image.half?2u:4u);
            Expect(bytes <= buffers[3].size, "Image readback exceeds fixture staging capacity");
            Begin();
            VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, image.layers}; copy.imageExtent = {image.width, image.height, 1};
            vkCmdCopyImageToBuffer(command, images[slot].image, VK_IMAGE_LAYOUT_GENERAL, buffers[3].buffer, 1, &copy);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
            Submit();
            return bytes;
        }
        std::vector<glm::vec4> Read(ImageSlot slot)
        {
            const auto& image = images[slot];
            const uint32_t count=image.width*image.height*image.layers;
            ReadImageToHost(slot);
            std::vector<glm::vec4> result(count, glm::vec4(0));
            for (uint32_t i = 0; i < count; ++i) for (uint32_t c = 0; c < image.components; ++c)
                result[i][c] = image.half ? glm::unpackHalf1x16(static_cast<uint16_t*>(buffers[3].mapped)[i * image.components + c]) :
                    static_cast<float*>(buffers[3].mapped)[i * image.components + c];
            return result;
        }
        VkDescriptorSet Allocate(VkDescriptorSetLayout layout)
        {
            VkDescriptorSet set{};
            VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            info.descriptorPool = pool; info.descriptorSetCount = 1; info.pSetLayouts = &layout;
            Require(vkAllocateDescriptorSets(device, &info, &set), "allocate set"); return set;
        }
        void BindImage(VkDescriptorSet set, uint32_t binding, ImageSlot slot, bool storage = false, uint32_t count = 1)
        {
            std::vector<VkDescriptorImageInfo> info(count,
                {slot==GrassEnergy?grassEnergySampler:sampler, images[slot].view, VK_IMAGE_LAYOUT_GENERAL});
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = binding; write.descriptorCount = count;
            write.descriptorType = storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = info.data(); vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        void BindBuffer(VkDescriptorSet set, uint32_t binding, uint32_t slot,
            VkDescriptorType type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VkDeviceSize range = VK_WHOLE_SIZE, uint32_t count = 1)
        {
            std::vector<VkDescriptorBufferInfo> info(count, {buffers[slot].buffer, 0,
                range == VK_WHOLE_SIZE ? buffers[slot].size : range});
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set; write.dstBinding = binding; write.descriptorCount = count;
            write.descriptorType = type; write.pBufferInfo = info.data();
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        void BindGIProbeLayout(VkDescriptorSet set,uint32_t binding,uint32_t stateSlot)
        {
            const VkDescriptorBufferInfo info[]={{buffers[stateSlot].buffer,0,buffers[stateSlot].size},
                {buffers[37].buffer,0,buffers[37].size}};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=set;write.dstBinding=binding;write.descriptorCount=GI_PROBE_LAYOUT_BUFFER_COUNT;
            write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;write.pBufferInfo=info;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
        void CreatePipeline(uint32_t index, const char* file, const std::vector<VkDescriptorType>& types, uint32_t pushBytes)
        {
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (uint32_t i = 0; i < types.size(); ++i) bindings.push_back({i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            CreatePipelineBindings(index, file, bindings, pushBytes);
        }
        void CreatePipelineBindings(uint32_t index, const char* file,
            const std::vector<VkDescriptorSetLayoutBinding>& bindings, uint32_t pushBytes = 0,
            bool usesCamera = true)
        {
            auto& p = pipelines[index];
            VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            layout.bindingCount = uint32_t(bindings.size()); layout.pBindings = bindings.data();
            Require(vkCreateDescriptorSetLayout(device, &layout, nullptr, &p.setLayout), "shader set layout");
            VkDescriptorSetLayout layouts[] = {cameraLayout, p.setLayout};
            VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
            VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pipelineLayout.setLayoutCount = usesCamera ? 2u : 1u;
            pipelineLayout.pSetLayouts = usesCamera ? layouts : &p.setLayout;
            pipelineLayout.pushConstantRangeCount = pushBytes ? 1u : 0u; pipelineLayout.pPushConstantRanges = pushBytes ? &push : nullptr;
            Require(vkCreatePipelineLayout(device, &pipelineLayout, nullptr, &p.layout), "pipeline layout");
            std::ifstream stream(ShaderPath(file), std::ios::binary | std::ios::ate);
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
        void Initialize();
        void VerifyGather();
        void VerifyGatherCoverage();
        void VerifyDirectionalGather();
        void VerifyAngularPartition();
        void VerifyClipmapImportanceSampling();
        void VerifyClipmapDirectionMath();
        void VerifyHiZFootprints();
        void VerifyLightingResponse()
        {
            VansSSGIHistory history;
            VansGILightingChanges change;
            change.local=VansGILightingBounds{{-1,-2,-3},{1,2,3}};
            change.changeAmount=1.0f;
            history.NotifyLighting(change,4.0f);
            auto local=RecordLightingHistory(history,3u);
            Expect(local.frameParams.w==2.0f && local.lightingMinimum==glm::vec4(-5,-6,-7,1),
                "Initial GPU lighting response lost gather reach");
            history.ResolveRecordedFrame(true);
            change.local=VansGILightingBounds{{20,30,40},{21,31,41}};
            change.changeAmount=0.125f;
            history.NotifyLighting(change,0.0f);
            local=RecordLightingHistory(history,3u);
            Expect(local.lightingMinimum==glm::vec4(-5,-6,-7,1) &&
                local.lightingMaximum==glm::vec4(21,31,41,5),
                "GPU did not merge local scope with the accepted response");
            history.ResolveRecordedFrame(false);
            const auto retry=RecordLightingHistory(history,3u);
            Expect(retry.lightingMinimum==local.lightingMinimum && retry.lightingMaximum==local.lightingMaximum &&
                retry.frameParams.x==0.0f,"Rejected GPU output replaced accepted history");
            history.ResolveRecordedFrame(true);
            auto retained=RecordLightingHistory(history,1u);
            Expect(retained.frameParams.w==2.0f && retained.lightingMinimum.w==0.125f,
                "Pending probe work extended the previous abrupt weight");
            history.ResolveRecordedFrame(true);
            for(uint32_t i=0u;i<3u;++i)
            {
                const auto drained=RecordLightingHistory(history);
                Expect(drained.frameParams.w==(i<2u?2.0f:0.0f),
                    "GPU history did not retain two accepted frames after Classify demand ended");
                history.ResolveRecordedFrame(true);
            }
        }
        void UploadGatherHiZ()
        {
            // 与硬件深度分开：正式 Hi-Z 查询读取正线性深度及保守 min mip。
            for (uint32_t mip = 0; mip < images[GatherHiZ].mipLevels; ++mip)
            {
                const uint32_t width = std::max(Width >> mip, 1u), height = std::max(Height >> mip, 1u);
                std::vector<glm::vec4> values(width * height, glm::vec4(1e5f));
                for (uint32_t y = 0; y < height; ++y) for (uint32_t x = 0; x < width; ++x)
                    for (uint32_t sy = y * Height / height; sy < ((y + 1) * Height + height - 1) / height; ++sy)
                    for (uint32_t sx = x * Width / width; sx < ((x + 1) * Width + width - 1) / width; ++sx)
                        if (position[sy * Width + sx].w > 0)
                            values[y * width + x].x = std::min(values[y * width + x].x, position[sy * Width + sx].w);
                Upload(GatherHiZ, values, mip);
            }
        }
        void Plane(float angle, float depth = 10.0f)
        {
            position.resize(Count); normal.assign(Count, glm::vec4(0, 0, 1, 0));
            material.assign(Count, glm::vec4(0, 0, 1, 0)); motion.assign(Count, glm::vec4(0)); raw.assign(Count, glm::vec4(1));
            const glm::vec3 n(std::cos(glm::radians(angle)), 0, std::sin(glm::radians(angle)));
            for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
            {
                glm::vec3 ray((float(x) - float(Width / 2)) * 0.001069167f, (float(y) - float(Height / 2)) * 0.001069167f, -1);
                const float z = -depth * n.z / glm::dot(n, ray);
                position[y * Width + x] = glm::vec4(ray * z, z);
            }
        }
        void Frame(uint32_t frame, glm::vec2 jitterDelta = glm::vec2(0))
        {
            VansSSGIHistoryParameters params{}; params.screenSize = glm::vec4(Width, Height, 1.0f / Width, 1.0f / Height);
            params.frameParams = glm::vec4(frame ? 1.0f : 0.0f, jitterDelta, 0);
            Frame(frame % 2u, params);
        }
        void Frame(VansSSGIHistory& history)
        {
            const auto write=history.WriteIndex();
            Frame(write,RecordLightingHistory(history));
            history.ResolveRecordedFrame(true);
        }
        VansSSGIHistoryParameters RecordLightingHistory(VansSSGIHistory& history, uint32_t probePending = 0u)
        {
            if (!lightingHistorySets[0])
            {
                CreateBuffer(33,sizeof(VansSSGIHistoryFrameInput));
                CreateBuffer(34,3u*sizeof(glm::vec4));
                CreateBuffer(35,3u*sizeof(glm::vec4));
                CreateBuffer(36,2u*sizeof(uint32_t));
                std::vector<VkDescriptorSetLayoutBinding> bindings{
                    {0u,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
                };
                for (uint32_t i=1;i<=4;++i)
                    bindings.push_back({i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1u,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
                CreatePipelineBindings(14,"SSGI/SSGIAdvanceLightingcomp.spv",bindings,0,false);
                for(uint32_t i=0;i<2;++i)
                {
                    const auto set=lightingHistorySets[i]=Allocate(pipelines[14].setLayout);
                    BindBuffer(set,0,33);
                    BindBuffer(set,1,35-i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                    BindBuffer(set,2,34+i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                    BindBuffer(set,3,36,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                    BindBuffer(set,4,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
                }
            }
            const auto input=history.PrepareFrame(Width,Height,{},probePending ? 2u : 0u);
            std::memcpy(buffers[33].mapped,&input,sizeof(input));
            static_cast<uint32_t*>(buffers[36].mapped)[1]=probePending;
            Begin();
            const auto& pipeline=pipelines[14];
            const auto set=lightingHistorySets[history.WriteIndex()];
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline.layout,0,1,&set,0,nullptr);
            vkCmdDispatch(command,1,1,1);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                0,1,&host,0,nullptr,0,nullptr);
            Submit();
            VansSSGIHistoryParameters output;
            std::memcpy(&output,buffers[1].mapped,sizeof(output));
            return output;
        }
        void Frame(uint32_t writeIndex, const VansSSGIHistoryParameters& params, bool uploadCurrentRaw = true)
        {
            std::memcpy(buffers[0].mapped, &camera, sizeof(camera)); std::memcpy(buffers[1].mapped, &params, sizeof(params));
            Begin(); Upload(Position, position); Upload(Normal, normal); Upload(Material, material); Upload(Motion, motion); if(uploadCurrentRaw) Upload(Raw, raw); Barrier();
            const VkDescriptorSet sets[] = {cameraSet, temporalSets[writeIndex]};
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[0].pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[0].layout, 0, 2, sets, 0, nullptr);
            vkCmdDispatch(command, (Width + 7) / 8, (Height + 7) / 8, 1); Submit();
        }
        std::vector<glm::vec4> Filter(uint32_t frame, uint32_t step)
        {
            Begin();
            const VkDescriptorSet sets[] = {cameraSet, atrousSets[frame % 2]};
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[1].pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[1].layout, 0, 2, sets, 0, nullptr);
            VansSSGIAtrousPushConstants params{}; params.stepWidth = step; params.normalPower = 24.0f;
            vkCmdPushConstants(command, pipelines[1].layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
            vkCmdDispatch(command, (Width + 7) / 8, (Height + 7) / 8, 1); Submit(); return Read(Atrous);
        }
    };
    void Fixture::Initialize()
    {
        if (!vulkan_library) vulkan_library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!vulkan_library || !LoadVulkanExportedFunction() || !LoadVulkanGlobalLevelFunctions()) throw std::runtime_error("Vulkan loader unavailable");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName = "Forest SSGI GPU Contract"; app.apiVersion = VK_API_VERSION_1_2;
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
        std::cout << "SSGI GPU: " << properties.deviceName << '\n';
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count); vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        while (family < count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
        Expect(family < count, "No compute queue");
        float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; queueInfo.queueFamilyIndex = family; queueInfo.queueCount = 1; queueInfo.pQueuePriorities = &priority;
        VkPhysicalDeviceFeatures features{}; features.shaderStorageImageExtendedFormats = VK_TRUE; features.imageCubeArray = VK_TRUE;
        features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        features.shaderStorageBufferArrayDynamicIndexing = VK_TRUE;
        VkPhysicalDeviceDescriptorIndexingFeatures indexing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
        indexing.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        indexing.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; deviceInfo.pEnabledFeatures = &features; deviceInfo.queueCreateInfoCount = 1; deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.pNext = &indexing;
        Require(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "create device");
        if (!LoadVulkanDeviceLevelFunctions(device)) throw std::runtime_error("Vulkan device functions unavailable");
        vkGetDeviceQueue(device, family, 0, &queue);
        VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; commandPool.queueFamilyIndex = family;
        Require(vkCreateCommandPool(device, &commandPool, nullptr, &commands), "command pool");
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; commandInfo.commandPool = commands; commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; commandInfo.commandBufferCount = 1;
        Require(vkAllocateCommandBuffers(device, &commandInfo, &command), "command buffer");
        const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 256}};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; poolInfo.maxSets = 26; poolInfo.poolSizeCount = 4; poolInfo.pPoolSizes = poolSizes;
        Require(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool), "descriptor pool");
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; samplerInfo.minFilter = samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Require(vkCreateSampler(device, &samplerInfo, nullptr, &sampler), "sampler");
        samplerInfo.minFilter=samplerInfo.magFilter=VK_FILTER_LINEAR;
        Require(vkCreateSampler(device,&samplerInfo,nullptr,&grassEnergySampler),"grass energy sampler");
        CreateBuffer(0, sizeof(camera)); CreateBuffer(1, sizeof(VansSSGIHistoryParameters)); CreateBuffer(2, 1024 * 1024); CreateBuffer(3, Count * sizeof(glm::vec4));
        CreateBuffer(18, sizeof(glm::vec4));
        *static_cast<glm::vec4*>(buffers[18].mapped) = glm::vec4(1, 0, 0, 0);
        Begin();
        for (uint32_t slot = 0; slot < ImageCount; ++slot)
        {
            auto& image = images[slot];
            image.components = 4u;
            image.half = slot == RawHalf || slot == Raw || slot == HistoryA || slot == HistoryB || slot == Atrous || slot == GrassEnergy || slot == GatherCache || slot == GatherSurface || slot==DirectionalCache || slot==DirectionalPrevious || slot==DirectionalSurface || slot==DirectionalWorld || slot==DirectionalIrradiance || slot==PartitionCache;
            image.format = image.half ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT;
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D; info.format = image.format;
            info.extent = {Width, Height, 1}; info.mipLevels = 1; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
            if(slot==RawHalf) info.extent={(Width+1)/2,(Height+1)/2,1};
            if(slot==GatherCache || slot==GatherSurface) info.extent={
                (Width+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE,
                (Height+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE,1};
            if(slot==ClipmapDirection || slot==ClipmapPreviousDirection || slot==ClipmapFiltered)
            {
                info.extent={(Width+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE,
                    (Height+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE,1};
                info.arrayLayers=slot==ClipmapFiltered?SSGI_CLIPMAP_DIRECTION_COUNT:SSGI_CLIPMAP_STATE_LAYERS;
                info.format=image.format=VK_FORMAT_R16G16B16A16_SFLOAT;
                image.half=true;
            }
            if(slot>=DirectionalCache)
            {
                info.extent={(Width+15)/16,(Height+15)/16,1};
                if(slot==DirectionalCache || slot==DirectionalPrevious)info.arrayLayers=64;
                if(slot==PartitionCache || slot==PartitionLeaves)info.arrayLayers=32;
                if(slot==PartitionGuide || slot==PartitionPreviousGuide)
                {
                    info.arrayLayers=16;
                    info.format=image.format=VK_FORMAT_R32_SFLOAT;
                    image.components=1;
                }
                if(slot==DirectionalIdentity || slot==DirectionalPreviousIdentity || slot==PartitionLeaves)
                {info.format=image.format=VK_FORMAT_R32_UINT;image.components=1;}
            }
            if(slot==DirectionalWorld || slot==DirectionalMoments)info.extent={192,192,1};
            if(slot==DirectionalIrradiance)info.extent={112,112,1};
            if(slot==GrassEnergy) info.extent={GrassEnergyLUT::Size,GrassEnergyLUT::Size,1};
            if(slot==GatherSky) { info.extent={1,1,1}; info.arrayLayers=6; info.flags=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT; }
            if(slot==GatherIrradiance) info.extent={16,8,1};
            if(slot==GatherVisibility) info.extent={16,16,1};
            if(slot==GatherHiZ) info.mipLevels=4; // 17x13 -> 8x6 -> 4x3 -> 2x1。
            image.width=info.extent.width; image.height=info.extent.height;
            image.mipLevels=info.mipLevels;
            image.layers=info.arrayLayers;
            info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            Require(vkCreateImage(device, &info, nullptr, &image.image), "create image");
            VkMemoryRequirements requirements; vkGetImageMemoryRequirements(device, image.image, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            Require(vkAllocateMemory(device, &allocation, nullptr, &image.memory), "allocate image");
            Require(vkBindImageMemory(device, image.image, image.memory, 0), "bind image");
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = image.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = image.format; view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if(slot==GatherSky) { view.viewType=VK_IMAGE_VIEW_TYPE_CUBE; view.subresourceRange.layerCount=6; }
            if(slot==GatherIrradiance || slot==GatherVisibility) view.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            if(slot==DirectionalCache || slot==DirectionalPrevious || slot==PartitionCache || slot==PartitionLeaves ||
                slot==PartitionGuide || slot==PartitionPreviousGuide || slot==ClipmapDirection || slot==ClipmapPreviousDirection || slot==ClipmapFiltered)
            {view.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;view.subresourceRange.layerCount=info.arrayLayers;}
            if(slot==DirectionalWorld || slot==DirectionalMoments || slot==DirectionalIrradiance)view.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            view.subresourceRange.levelCount=image.mipLevels;
            Require(vkCreateImageView(device, &view, nullptr, &image.view), "image view");
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; barrier.image = image.image; barrier.subresourceRange = view.subresourceRange; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkClearColorValue zero{}; vkCmdClearColorImage(command, image.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &view.subresourceRange);
        }
        Barrier();
        std::memcpy(buffers[2].mapped,GrassEnergyLUT::Pixels,sizeof(GrassEnergyLUT::Pixels));
        VkBufferImageCopy energyCopy{};
        energyCopy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        energyCopy.imageExtent={GrassEnergyLUT::Size,GrassEnergyLUT::Size,1};
        vkCmdCopyBufferToImage(command,buffers[2].buffer,images[GrassEnergy].image,VK_IMAGE_LAYOUT_GENERAL,1,&energyCopy);
        Barrier();Submit();
        VkDescriptorSetLayoutBinding bindings[]={
            {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {37,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {GLOBAL_BINDING_GRASS_ENERGY_LUT,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        VkDescriptorSetLayoutCreateInfo cameraInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; cameraInfo.bindingCount = 3; cameraInfo.pBindings = bindings;
        Require(vkCreateDescriptorSetLayout(device, &cameraInfo, nullptr, &cameraLayout), "camera set layout");
        cameraSet = Allocate(cameraLayout); BindBuffer(cameraSet, 0, 0);
        BindBuffer(cameraSet, 37, 18);
        BindImage(cameraSet,GLOBAL_BINDING_GRASS_ENERGY_LUT,GrassEnergy);
        constexpr auto texture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        CreatePipeline(0, "SSGITemporal/SSGITemporalcomp.spv", {texture, texture, texture, storage, storage, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, texture, texture, texture, storage}, 0);
        CreatePipeline(1, "SSGIAtrous/SSGIAtrouscomp.spv", {texture, texture, texture, texture, storage}, sizeof(VansSSGIAtrousPushConstants));
        for (uint32_t i = 0; i < 2; ++i)
        {
            auto set = temporalSets[i] = Allocate(pipelines[0].setLayout);
            BindImage(set, SSGI_TEMPORAL_BINDING_POSITION, Position);
            BindImage(set, SSGI_TEMPORAL_BINDING_MOTION_VECTOR, Motion);
            BindImage(set, SSGI_TEMPORAL_BINDING_HISTORY_GI, i ? HistoryA : HistoryB);
            BindImage(set, SSGI_TEMPORAL_BINDING_CURRENT_GI, Raw, true);
            BindImage(set, SSGI_TEMPORAL_BINDING_ACCUMULATED_GI, i ? HistoryB : HistoryA, true);
            BindBuffer(set, SSGI_TEMPORAL_BINDING_INFO_UBO, 1);
            BindImage(set, SSGI_TEMPORAL_BINDING_HISTORY_SURFACE, i ? SurfaceA : SurfaceB);
            BindImage(set, SSGI_TEMPORAL_BINDING_CURRENT_NORMAL, Normal);
            BindImage(set, SSGI_TEMPORAL_BINDING_CURRENT_MATERIAL, Material);
            BindImage(set, SSGI_TEMPORAL_BINDING_OUTPUT_SURFACE, i ? SurfaceB : SurfaceA, true);
            set = atrousSets[i] = Allocate(pipelines[1].setLayout);
            BindImage(set, SSGI_ATROUS_BINDING_INPUT_GI, i ? HistoryB : HistoryA);
            BindImage(set, SSGI_ATROUS_BINDING_NORMAL, Normal);
            BindImage(set, SSGI_ATROUS_BINDING_POSITION, Position);
            BindImage(set, SSGI_ATROUS_BINDING_MATERIAL, Material);
            BindImage(set, SSGI_ATROUS_BINDING_OUTPUT_GI, Atrous, true);
        }
        camera.cameraParams = glm::vec4(0.1f, 1000.0f, 60.0f, 1.0f);
        camera.screenParams = glm::vec4(Width, Height, 1.0f / Width, 1.0f / Height);
        camera.lastViewProjectionMatrix = glm::mat4(1.0f);
        camera.lastViewMatrix = glm::mat4(1.0f);
    }

    void Fixture::VerifyGather()
    {
        // Dispatch both production gather shaders. The odd extent exercises
        // partial cache tiles and full-resolution shared-memory edge loads.
        constexpr auto texture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        constexpr auto buffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        auto bindings = [](std::initializer_list<VkDescriptorSetLayoutBinding> values)
        {
            std::vector<VkDescriptorSetLayoutBinding> result(values);
            for (auto& value : result) value.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            return result;
        };
        CreatePipelineBindings(4, "SSGIProbeCache/SSGIProbeCachecomp.spv", bindings({
            {0,texture,1},{1,texture,1},{2,texture,1},{3,texture,1},{4,texture,1},
            {5,storage,1},{6,storage,1},{7,uniform,1},
            {8,texture,kGIMaximumRegionCount},{9,texture,kGIMaximumRegionCount},{10,buffer,kGIMaximumRegionCount},
            {18,texture,1},{19,texture,1},{20,buffer,GI_PROBE_LAYOUT_BUFFER_COUNT},
            {21,texture,1},{22,texture,1},{23,uniform,1},{24,buffer,1},{30,buffer,1},
            {SSGI_CLIPMAP_STATE_OUTPUT_BINDING,storage,1},{SSGI_CLIPMAP_STATE_HISTORY_BINDING,texture,1},
            {SSGI_CLIPMAP_STATISTICS_BINDING,buffer,1}}));
        CreatePipelineBindings(5, "SSGI/SSGIcomp.spv", bindings({
            {0,texture,1},{2,texture,1},{3,texture,1},{4,texture,1},
            {5,storage,1},{6,uniform,1},{11,texture,1},
            {20,texture,kGIMaximumRegionCount},{21,texture,kGIMaximumRegionCount},{22,buffer,kGIMaximumRegionCount},
            {23,texture,1},{24,texture,1},{25,buffer,GI_PROBE_LAYOUT_BUFFER_COUNT},{26,buffer,1},{27,buffer,1},{28,uniform,1}}));
        CreatePipeline(17,"SSGI/SSGIClipmapFiltercomp.spv",
            {texture,texture,texture,texture,texture,texture,storage,uniform},0);
        CreateBuffer(39,sizeof(uint32_t)*VansVKSSGI::ClipmapStatisticsWordCount);
        CreateBuffer(19, sizeof(VansSSGIParameters));
        CreateBuffer(20, 4096);
        if(!buffers[37].buffer)CreateBuffer(37,16384); // 无自适应布局/接收者记录；常规区域直接读取 UBO。
        CreateBuffer(21, sizeof(glm::vec4) * 6); // 两个已发布 probe，各三行 GPU state。
        // 完整发布与几何贡献资格独立；本夹具的两个开放空间 Probe 均可贡献。
        static_cast<glm::vec4*>(buffers[21].mapped)[0].w = 1.0f;
        static_cast<glm::vec4*>(buffers[21].mapped)[3].w = 1.0f;
        static_cast<glm::uvec4*>(buffers[21].mapped)[2] = glm::uvec4(1, 0, 1, 0);
        static_cast<glm::uvec4*>(buffers[21].mapped)[5] = glm::uvec4(1, 0, 1, 0);
        VansSSGIParameters info{};
        info.screenSize = glm::vec4(Width, Height, 1.0f / Width, 1.0f / Height);
        info.regionInfo = glm::vec4(0, 32, 0.8f, 0);
        std::memcpy(buffers[19].mapped, &info, sizeof(info));
        VansSSGIHistoryParameters history{};
        history.screenSize = info.screenSize;
        std::memcpy(buffers[1].mapped, &history, sizeof(history));
        auto set = gatherSets[0] = Allocate(pipelines[4].setLayout);
        BindImage(set, 0, Normal); BindImage(set, 1, GatherDepth);
        BindImage(set, 2, Position); BindImage(set, 3, Material); BindImage(set, 4, GatherSky);
        BindImage(set, 5, GatherCache, true); BindImage(set, 6, GatherSurface, true);
        BindBuffer(set, 7, 19);
        BindImage(set, 8, GatherIrradiance, false, kGIMaximumRegionCount); BindImage(set, 9, GatherVisibility, false, kGIMaximumRegionCount);
        BindBuffer(set, 10, 21, buffer, VK_WHOLE_SIZE, kGIMaximumRegionCount);
        BindImage(set, 18, HistoryA); BindImage(set, 19, GatherHiZ);
        BindGIProbeLayout(set,20,20);
        BindImage(set, 21, SurfaceA); BindImage(set, 22, Motion); BindBuffer(set, 23, 1);
        BindBuffer(set, 24, 20, buffer); BindBuffer(set, 30, 20, buffer);
        BindImage(set, SSGI_CLIPMAP_STATE_OUTPUT_BINDING, ClipmapDirection, true);
        BindImage(set, SSGI_CLIPMAP_STATE_HISTORY_BINDING, ClipmapPreviousDirection);
        BindBuffer(set,SSGI_CLIPMAP_STATISTICS_BINDING,39,buffer);
        clipmapFilterSet=Allocate(pipelines[17].setLayout);
        BindImage(clipmapFilterSet,0,ClipmapDirection);BindImage(clipmapFilterSet,1,GatherCache);
        BindImage(clipmapFilterSet,2,GatherSurface);BindImage(clipmapFilterSet,3,Position);
        BindImage(clipmapFilterSet,4,Normal);BindImage(clipmapFilterSet,5,Material);
        BindImage(clipmapFilterSet,6,ClipmapFiltered,true);BindBuffer(clipmapFilterSet,7,19);
        set = gatherSets[1] = Allocate(pipelines[5].setLayout);
        BindImage(set, 0, Normal); BindImage(set, 2, ClipmapFiltered);
        BindImage(set, 3, Position); BindImage(set, 4, GatherSky); BindImage(set, 5, Raw, true);
        BindBuffer(set, 6, 19); BindImage(set, 11, Material);
        BindImage(set, 20, GatherIrradiance, false, kGIMaximumRegionCount); BindImage(set, 21, GatherVisibility, false, kGIMaximumRegionCount);
        BindBuffer(set, 22, 21, buffer, VK_WHOLE_SIZE, kGIMaximumRegionCount);
        BindImage(set, 23, GatherCache); BindImage(set, 24, GatherSurface);
        BindGIProbeLayout(set,25,20);
        for (uint32_t binding : {26u,27u}) BindBuffer(set,binding,20,buffer);
        BindBuffer(set,28,1);

        const auto savedCamera = camera;
        camera.viewMatrix = glm::mat4(1);
        camera.projectionMatrix = glm::perspective(glm::radians(60.0f), float(Width) / Height, 0.1f, 1000.0f);
        camera.viewProjectionMatrix = camera.projectionMatrix;
        std::memcpy(buffers[0].mapped, &camera, sizeof(camera));
        std::array<glm::vec3, 6> sky;
        sky.fill(glm::vec3(0.25f, 0.5f, 1.0f));
        auto gather = [&](bool useCache, const std::vector<glm::vec4>* cacheOverride = nullptr,
            const std::vector<glm::vec4>* historySurfaceOverride = nullptr, ImageSlot rawOutput = Raw)
        {
            std::memset(buffers[39].mapped,0,buffers[39].size);
            BindImage(gatherSets[1],5,rawOutput,true);
            Begin();
            Upload(Position, position); Upload(Normal, normal); Upload(Material, material); Upload(Motion, motion);
            if(historySurfaceOverride) Upload(SurfaceA,*historySurfaceOverride);
            std::vector<glm::vec4> depths(Count, glm::vec4(0.5f));
            for (uint32_t i = 0; i < Count; ++i) if (position[i].w <= 0) depths[i].x = 1;
            Upload(GatherDepth, depths);
            UploadGatherHiZ();
            for (uint32_t face = 0; face < 6; ++face)
            {
                // Sky diffuse stores E; callers consume E/pi.
                const auto value = sky[face] * glm::pi<float>();
                VkClearColorValue clear{{value.r, value.g, value.b, 1}};
                VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, face, 1};
                vkCmdClearColorImage(command, images[GatherSky].image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            }
            Barrier();
            auto dispatch = [&](uint32_t pipeline, VkDescriptorSet descriptors, uint32_t x, uint32_t y)
            {
                const VkDescriptorSet sets[] = {cameraSet, descriptors};
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[pipeline].pipeline);
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[pipeline].layout, 0, 2, sets, 0, nullptr);
                vkCmdDispatch(command, x, y, 1);
            };
            dispatch(4,gatherSets[0],(images[GatherCache].width+7)/8,(images[GatherCache].height+7)/8);
            Barrier();
            if (cacheOverride) { Upload(GatherCache, *cacheOverride); Barrier(); }
            if (!useCache)
            {
                VkClearColorValue zero{};
                VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(command, images[GatherCache].image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
                Barrier();
            }
            dispatch(17,clipmapFilterSet,(images[GatherCache].width+1)/2,images[GatherCache].height);
            Barrier();
            dispatch(5, gatherSets[1], (images[rawOutput].width + 7) / 8, (images[rawOutput].height + 7) / 8);
            Barrier();
            VkImageCopy stateCopy{};
            stateCopy.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,SSGI_CLIPMAP_STATE_LAYERS};
            stateCopy.dstSubresource=stateCopy.srcSubresource;
            stateCopy.extent={images[ClipmapDirection].width,images[ClipmapDirection].height,1};
            vkCmdCopyImage(command,images[ClipmapDirection].image,VK_IMAGE_LAYOUT_GENERAL,
                images[ClipmapPreviousDirection].image,VK_IMAGE_LAYOUT_GENERAL,1,&stateCopy);
            Barrier();
            Submit();
            const auto* counters=static_cast<const uint32_t*>(buffers[39].mapped);
            Expect(counters[2]==SSGI_CLIPMAP_RAY_COUNT && counters[3]==SSGI_CLIPMAP_DIRECTION_COUNT &&
                counters[4]==counters[5]*SSGI_CLIPMAP_RAY_COUNT &&
                counters[5]+counters[6]+counters[7]==images[GatherCache].width*images[GatherCache].height &&
                counters[12]<=(counters[5]+counters[6])*SSGI_CLIPMAP_DIRECTION_COUNT,
                "Clipmap GPU sampling counts lost refreshed/retained/background identity or actual ray budget");
            return Read(rawOutput);
        };
        const auto filter=[&]()
        {
            const VkDescriptorSet sets[]={cameraSet,clipmapFilterSet};
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[17].pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[17].layout,0,2,sets,0,nullptr);
            vkCmdDispatch(command,(images[GatherCache].width+1)/2,images[GatherCache].height,1);
            Barrier();
        };
        auto colorMatches = [](glm::vec3 actual, glm::vec3 expected)
        {
            return glm::all(glm::lessThanEqual(glm::abs(actual - expected), glm::vec3(0.004f)));
        };
        Plane(90);
        for (bool useCache : {true, false})
        {
            const auto result = gather(useCache);
            for (const auto& value : result)
                Expect(colorMatches(glm::vec3(value), sky[0]) && value.a == 0,
                    "Gather constant E/pi or cold-history confidence is incorrect");
        }
        position.front().w = position.back().w = 0;
        const auto edge = gather(true);
        Expect(edge.front() == glm::vec4(0) && edge.back() == glm::vec4(0),
            "Gather sky pixels or partial edge tile wrote invalid lighting");
        std::cout << "SSGI production gather constant sky, forced cache miss, cold history and odd edges: PASS\n";

        // 同一世界锚点两相位更新：保留相位必须读真实旧缓存，不能把历史表面有效等同于缓存已填充。
        Plane(90);
        std::vector<glm::vec4> stableHistorySurface(Count);
        for(uint32_t i=0;i<Count;++i)
            stableHistorySurface[i]=glm::vec4(glm::vec3(position[i]),float(128u|(255u<<8u)|(2u<<16u)));
        const auto savedSky=sky;
        gather(true);
        const auto cacheBefore=Read(GatherCache);
        history.frameParams.x=1;history.lightingMaximum.w=4;
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        for(auto& value:sky)value*=2.f;
        gather(true,nullptr,&stableHistorySurface);
        const auto cachePhase0=Read(GatherCache);
        constexpr uint32_t staggerWidth=(Width+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE;
        constexpr uint32_t staggerHeight=(Height+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE;
        for(uint32_t y=0;y<staggerHeight;++y)for(uint32_t x=0;x<staggerWidth;++x)
        {
            const auto i=y*staggerWidth+x;
            Expect(colorMatches(glm::vec3(cachePhase0[i]),glm::vec3(cacheBefore[i])*(((x+y)&1u)?1.f:2.f)),
                "Staggered cache did not preserve the inactive phase or update the active phase");
        }
        history.lightingMaximum.w=5;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&stableHistorySurface);
        for(const auto& value:Read(GatherCache))
            Expect(colorMatches(glm::vec3(value),savedSky[0]*2.f),"Two accepted cache phases did not converge");
        // 同屏锚点换成不同世界表面，非更新相位也必须立即刷新。
        auto displacedHistory=stableHistorySurface;for(auto& value:displacedHistory)value.z+=1.f;
        for(auto& value:sky)value=savedSky[0]*3.f;
        gather(true,nullptr,&displacedHistory);
        for(const auto& value:Read(GatherCache))
            Expect(colorMatches(glm::vec3(value),savedSky[0]*3.f),"Stagger retained another world surface at the same screen anchor");
        normal.assign(Count,glm::vec4(std::sqrt(.75f),0,.5f,0));
        for(auto& value:sky)value=savedSky[0]*5.f;
        gather(true,nullptr,&stableHistorySurface);
        for(const auto& value:Read(GatherCache))
            Expect(colorMatches(glm::vec3(value),savedSky[0]*5.f),"Material normal change was delayed by cache staggering");
        normal.assign(Count,glm::vec4(0,0,1,0));material.assign(Count,glm::vec4(0,0,10,0));
        for(auto& value:sky)value=savedSky[0]*6.f;
        gather(true,nullptr,&stableHistorySurface);
        for(const auto& value:Read(GatherCache))
            Expect(colorMatches(glm::vec3(value),savedSky[0]*6.f),"Material identity change was delayed by cache staggering");
        material.assign(Count,glm::vec4(0,0,1,0));
        history.frameParams.w=1;history.lightingMinimum.w=1;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        for(auto& value:sky)value=savedSky[0]*4.f;
        gather(true,nullptr,&stableHistorySurface);
        for(const auto& value:Read(GatherCache))
            Expect(colorMatches(glm::vec3(value),savedSky[0]*4.f),"Strong light pulse was delayed by cache staggering");
        sky=savedSky;history.frameParams=glm::vec4(0);history.lightingMinimum=history.lightingMaximum=glm::vec4(0);
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        std::cout<<"SSGI staggered cache phases, surface change and strong lighting: PASS\n";

        // 实际M/C历史：保留、照明响应、表面更换、过期和冷帧非有限值。
        Plane(90);
        const uint32_t fieldPixels=images[ClipmapDirection].width*images[ClipmapDirection].height;
        const auto field=[&](glm::vec4 observation,float code)
        {
            std::vector<glm::vec4> result(fieldPixels*SSGI_CLIPMAP_STATE_LAYERS,PairCode(uint32_t(code)));
            std::fill(result.begin(),result.begin()+fieldPixels*SSGI_CLIPMAP_DIRECTION_COUNT,observation);
            return result;
        };
        const auto observed=field(glm::vec4(1,2,3,.5f),17.f);
        Begin();Upload(ClipmapPreviousDirection,observed);Submit();
        history.frameParams=glm::vec4(1,0,0,0);history.lightingMaximum.w=4;history.lightingMinimum=glm::vec4(0);
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&stableHistorySurface);
        const auto retained=Read(ClipmapDirection);
        for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
            for(uint32_t y=0;y<staggerHeight;++y)for(uint32_t x=0;x<staggerWidth;++x)if((x+y)&1u)
            {
                const auto pixel=y*staggerWidth+x;
                Expect(retained[bin*fieldPixels+pixel]==glm::vec4(1,2,3,.5f),"Retained direction changed M/C");
                Expect(ClipmapCode(retained,bin,pixel,fieldPixels)==18.f,"Retained direction did not advance accepted-frame age exactly once");
            }
        history.frameParams.w=1;history.lightingMinimum.w=.125f;
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&stableHistorySurface);
        const auto weakResponse=Read(ClipmapDirection);
        for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
            for(uint32_t y=0;y<staggerHeight;++y)for(uint32_t x=0;x<staggerWidth;++x)if((x+y)&1u)
            {
                const auto pixel=y*staggerWidth+x;
                Expect(weakResponse[bin*fieldPixels+pixel]==glm::vec4(1,2,3,.5f),"Weak lighting event erased geometry-qualified direction history");
                Expect(ClipmapCode(weakResponse,bin,pixel,fieldPixels)==19.f,
                    "Weak lighting advanced the direction clock faster than accepted frames and broke scheduled refresh coverage");
            }
        history.lightingMinimum.w=1.f;
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&stableHistorySurface);
        const auto strongResponse=Read(ClipmapDirection);
        uint32_t fresh=0,carried=0;
        for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
        {
            const auto code=uint32_t(ClipmapCode(strongResponse,bin,0,fieldPixels));
            fresh+=code>=17 && code%17==0;
            carried+=code>=17 && code%17>0 && code%17<=3;
        }
        Expect(fresh==SSGI_CLIPMAP_RAY_COUNT && carried==SSGI_CLIPMAP_DIRECTION_COUNT-SSGI_CLIPMAP_RAY_COUNT,
            "Strong light response changed the forced ray budget or advanced unsampled history beyond accepted frames");
        history.frameParams=glm::vec4(1,0,0,0);history.lightingMinimum=glm::vec4(0);
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&displacedHistory);
        const auto displaced=Read(ClipmapDirection);
        for(uint32_t i=0;i<fieldPixels*SSGI_CLIPMAP_DIRECTION_COUNT;++i)
            Expect(displaced[i]==glm::vec4(0),"Direction history crossed a different world surface");
        Begin();Upload(ClipmapPreviousDirection,field(glm::vec4(1,2,3,.5f),33.f));Submit();
        gather(true,nullptr,&stableHistorySurface);
        const auto expired=Read(ClipmapDirection);
        for(uint32_t i=0;i<fieldPixels*SSGI_CLIPMAP_DIRECTION_COUNT;++i)
            Expect(expired[i]==glm::vec4(0),"Expired direction energy survived a retained cache phase");
        Begin();Upload(ClipmapPreviousDirection,std::vector<glm::vec4>(observed.size(),
            glm::vec4(std::numeric_limits<float>::quiet_NaN())));Submit();
        history.frameParams=glm::vec4(0);
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        gather(true,nullptr,&stableHistorySurface);
        const auto cold=Read(ClipmapDirection);
        for(const auto value:cold)Expect(std::isfinite(value.x)&&std::isfinite(value.y)&&std::isfinite(value.z)&&std::isfinite(value.w),
            "Cold direction cache read poisoned history");
        for(uint32_t i=0;i<fieldPixels*SSGI_CLIPMAP_DIRECTION_COUNT;++i)
            Expect(cold[i]==glm::vec4(0),"Cold direction cache promoted stale radiance");
        Begin();Upload(ClipmapPreviousDirection,field(glm::vec4(0),0.f));Submit();
        history={};history.screenSize=info.screenSize;
        std::memcpy(buffers[1].mapped,&history,sizeof(history));
        std::cout<<"SSGI_CLIPMAP_DIRECTION_HISTORY_PASS retained=1 localResponse=1 disocclusion=1 expiry=1 coldNaN=1\n";

        // 相关的B/C来自同一来源；任意非负过滤权重都必须得到0.75。
        // 分别平均B和C再相乘会错误得到约1，不能用滤波误差容忍它。
        auto correlated=field(glm::vec4(0),17.f);
        std::vector<glm::vec4> baselines(fieldPixels,glm::vec4(1));
        for(uint32_t pixel=0;pixel<fieldPixels;++pixel)
        {
            baselines[pixel]=glm::vec4(glm::vec3((pixel&1u)?3.f:1.f),1);
            for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
                correlated[bin*fieldPixels+pixel].a=(pixel&1u)?.75f:.25f;
        }
        Begin();Upload(GatherCache,baselines);Upload(ClipmapDirection,correlated);Barrier();filter();Submit();
        for(const auto value:Read(ClipmapFiltered))
            Expect(glm::all(glm::lessThan(glm::abs(glm::vec3(value)-glm::vec3(.75f)),glm::vec3(.001f))) && value.a>=.25f && value.a<=.75f,
                "Direction filtering broke correlated baseline/coverage products");
        Begin();Upload(ClipmapDirection,field(glm::vec4(0,0,0,1),17.f));Barrier();filter();Submit();
        for(const auto value:Read(ClipmapFiltered))
            Expect(glm::vec3(value)==glm::vec3(0) && value.a==1.f,"Known black screen direction triggered world fallback");
        Begin();Upload(GatherCache,std::vector<glm::vec4>(fieldPixels,glm::vec4(2,2,2,1)));
        Upload(ClipmapDirection,field(glm::vec4(0),0.f));Barrier();filter();Submit();
        for(const auto value:Read(ClipmapFiltered))
            Expect(glm::vec3(value)==glm::vec3(2) && value.a==0.f,"Missing directional support lost world baseline");
        const auto isolated=[&](glm::vec4 neighbors,float neighborCode)
        {
            auto values=field(neighbors,neighborCode);
            for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
            {
                values[bin*fieldPixels+1]=glm::vec4(32,32,32,1);
                values[(SSGI_CLIPMAP_DIRECTION_COUNT+bin/8u)*fieldPixels+1]=PairCode(17);
            }
            Begin();Upload(GatherCache,std::vector<glm::vec4>(fieldPixels,glm::vec4(1)));
            Upload(ClipmapDirection,values);Barrier();filter();Submit();
            return Read(ClipmapFiltered)[1];
        };
        const auto withMiss=isolated(glm::vec4(0),17.f);
        // 3x2夹具顶部中点，5x5二项式核含边缘复制，中心权重为66/256。
        Expect(std::abs(withMiss.x-(1.f+31.f*66.f/256.f))<.01f && std::abs(withMiss.a-66.f/256.f)<.001f,
            "Known misses were treated as zero-distance geometry and isolated a bright sample");
        Expect(std::abs(isolated(glm::vec4(0,0,0,1),17.f).x-32.f*66.f/256.f)<.001f,
            "Stochastic source distance selected radiance samples on the same receiver plane");
        auto separatedReceiver=position;
        const uint32_t centerAnchor=std::min<uint32_t>(SSGI_CLIPMAP_TILE_SIZE+SSGI_CLIPMAP_ANCHOR_OFFSET,Width-1)+
            std::min<uint32_t>(SSGI_CLIPMAP_ANCHOR_OFFSET,Height-1)*Width;
        for(uint32_t i=0;i<Count;++i)if(i!=centerAnchor)separatedReceiver[i].z+=2.f;
        const auto priorCacheSurface=Read(GatherSurface);
        Begin();Upload(Position,separatedReceiver);Upload(GatherSurface,std::vector<glm::vec4>(fieldPixels,glm::vec4(0,0,1,10)));Submit();
        const auto separatedValue=isolated(glm::vec4(0,0,0,1),17.f);
        std::cout<<"SSGI receiver boundary value="<<separatedValue.x<<" expected=32\n";
        // RGBA16F写入允许32下方一个half ULP；不放宽跨面的照明混合。
        Expect(std::abs(separatedValue.x-32.f)<=.015625f,
            "Directional reuse crossed separated parallel receiver planes");
        Begin();Upload(Position,position);Upload(GatherSurface,priorCacheSurface);Submit();
        Expect(std::abs(isolated(glm::vec4(0),0.f).x-32.f)<=.015625f,
            "Filtering promoted unknown neighbors into measured baseline samples");
        std::cout<<"SSGI_CLIPMAP_DIRECTION_FILTER_PASS correlatedProducts=1 black=1 missing=1 knownMissDistance=1 receiverGeometryBoundary=1 stochasticDistanceIndependent=1\n";

        // Strong angular variation isolates the receiver normal contract.
        // Each 1x1 cube face supplies known E/pi; the tilted material normal
        // samples +X while the unchanged geometric plane samples +Z.
        sky.fill(glm::vec3(1.2f, 2.4f, 4.8f));
        sky[0] = glm::vec3(0.4f, 0.8f, 1.6f);
        const glm::vec4 tilted(std::sqrt(0.75f), 0, 0.5f, 0);
        constexpr uint32_t center = (Height / 2) * Width + Width / 2;
        Plane(90);
        normal.assign(Count, tilted);
        const auto tiltedCache = gather(true)[center];
        const auto tiltedFallback = gather(false)[center];
        Plane(90);
        normal[center] = tilted; // Not a cache anchor: neighbors retain +Z.
        const auto normalDetail = gather(true)[center];
        std::cout << "SSGI normal reference=" << sky[0].r
            << " cache=" << tiltedCache.r << " fallback=" << tiltedFallback.r
            << " subTile=" << normalDetail.r << '\n';
        Expect(colorMatches(glm::vec3(tiltedCache), sky[0]) && colorMatches(glm::vec3(tiltedFallback), sky[0]),
            "Production gather integrates a different normal on screen misses");
        Expect(colorMatches(glm::vec3(normalDetail), sky[0]),
            "Production reconstruction reused lighting integrated for another material normal");

        // 同一平面上的薄叶透射响应也不能从相邻 PBR 锚点传播过来。
        Plane(90);
        normal.assign(Count, tilted);
        material[center].z = 10.0f; // Common.glsl 的 MATERIAL_ID_TREE。
        normal[center].w = 1.0f;
        const glm::vec3 leafReference = glm::mix(sky[0], sky[1], 0.7f);
        const auto leafDetail = gather(true)[center];
        const auto leafFallback = gather(false)[center];
        Expect(colorMatches(glm::vec3(leafDetail), leafReference) && colorMatches(glm::vec3(leafFallback), leafReference),
            "Production reconstruction reused another surface's vegetation response");
        std::cout << "SSGI gather normal detail and coplanar vegetation response: PASS\n";

        // 正式 DDGI 图集同样必须沿 Ns 查询；两个已发布 probe 提供相同方向分布。
        // 每个 8x8 tile 的 Ng 和倾斜 Ns 采样位置分别给定独立 E/pi。
        std::vector<glm::vec4> atlas(128, glm::vec4(sky[1] * glm::pi<float>(), 1));
        for (uint32_t y=0; y<8; ++y) for (uint32_t x=0; x<16; ++x)
            if (x%8>=5) atlas[y*16+x] = glm::vec4(sky[0] * glm::pi<float>(), 1);
        Begin(); Upload(GatherIrradiance, atlas);
        Upload(GatherVisibility, std::vector<glm::vec4>(256, glm::vec4(1000,1000000,0,0)));
        Submit();
        info.regionInfo.x = 1;
        info.regions[0].volumeMin = glm::vec4(-2,-2,-12,2);
        info.regions[0].volumeSizeAndBias = glm::vec4(4,4,4,0.2f);
        info.regions[0].traceParams = glm::vec4(0,0,0,1);
        info.regions[0].gridDimensionsAndPriority = glm::vec4(2,1,1,0);
        std::memcpy(buffers[19].mapped, &info, sizeof(info));
        Plane(90);
        normal.assign(Count, tilted);
        for (bool useCache : {true,false})
            Expect(colorMatches(glm::vec3(gather(useCache)[center]), sky[0]),
                "Production DDGI gather sampled the geometric instead of material normal");
        Plane(90);
        normal[center]=tilted;
        Expect(colorMatches(glm::vec3(gather(true)[center]), sky[0]),
            "Production DDGI reconstruction lost sub-tile normal detail");
        std::cout << "SSGI production DDGI atlas normal direction: PASS\n";
        // 只在末槽提供有效区域，验证扩容后的 UBO、描述符与混合循环均到达第 16 区。
        info.regions[kGIMaximumRegionCount-1] = info.regions[0];
        info.regions[0] = {};
        info.regionInfo.x = float(kGIMaximumRegionCount);
        std::memcpy(buffers[19].mapped, &info, sizeof(info));
        for (bool useCache : {true,false})
            Expect(colorMatches(glm::vec3(gather(useCache)[center]), sky[0]),
                "Production DDGI gather ignored the final region slot");
        info.regions[0] = info.regions[kGIMaximumRegionCount-1];
        info.regions[kGIMaximumRegionCount-1] = {};
        info.regionInfo.x = 1;
        std::memcpy(buffers[19].mapped, &info, sizeof(info));
        raw=gather(true);
        Frame(0);
        // 现行 Temporal 的 3x3 核对 60 度邻居保留 0.5^8 权重，并非无滤波输出。
        // 八个邻居等亮且共面，可独立计算闭式参考；Atrous 的 24 次幂只产生半精度以下变化。
        const glm::vec3 temporalReference=(glm::vec3(raw[center])+glm::vec3(raw[center+1])*(8.0f/256.0f))/(1.0f+8.0f/256.0f);
        const auto temporalDetail=Read(HistoryA)[center];
        const auto atrousDetail=Filter(0,1)[center];
        std::cout << "SSGI normal filter reference=" << temporalReference.r << " temporal=" << temporalDetail.r << " atrous=" << atrousDetail.r << '\n';
        Expect(colorMatches(glm::vec3(temporalDetail),temporalReference) &&
            colorMatches(glm::vec3(atrousDetail),temporalReference),
            "Production gather normal detail differs from the defined spatial filter response");

        // 每个 probe 方向恒定但颜色不同：只改变 Ns 时，Ng 的偏移/朝向/空间权重应完全不变。
        for (uint32_t y=0; y<8; ++y) for (uint32_t x=0; x<16; ++x)
            atlas[y*16+x]=glm::vec4(glm::vec3(x<8?0.3f:0.9f)*glm::pi<float>(),1);
        Begin();Upload(GatherIrradiance,atlas);Submit();
        Plane(90);
        const auto geometricReference=gather(false)[center];
        normal.assign(Count,tilted);
        const auto changedShading=gather(false)[center];
        Expect(colorMatches(glm::vec3(geometricReference),glm::vec3(0.6f)) &&
            changedShading==geometricReference,
            "Material normal changed DDGI geometry bias, facing or spatial candidates");
        std::cout << "SSGI gather-to-filter detail and fixed geometric weights: PASS\n";

        // 缓存、全分辨率回退和时域走正式入口：已确认全遮挡返回零，
        // 不撤销精确遮挡；仅贡献变化加速响应，保留有效表面历史年龄。
        Plane(90);
        const std::array<std::vector<glm::vec4>,2> baseGather={gather(false),gather(true)};
        constexpr uint32_t cacheWidth=(Width+3)/4, cacheHeight=(Height+3)/4;
        using ReceiverRecord=VansGIReceiverVisibility::Record;
        CreateBuffer(22,16+cacheWidth*cacheHeight*sizeof(ReceiverRecord));
        *static_cast<glm::uvec4*>(buffers[22].mapped)=glm::uvec4(1,cacheWidth,cacheHeight,0);
        auto* receivers=reinterpret_cast<ReceiverRecord*>(static_cast<char*>(buffers[22].mapped)+16);
        for(uint32_t y=0;y<cacheHeight;++y) for(uint32_t x=0;x<cacheWidth;++x)
        {
            auto& record=receivers[y*cacheWidth+x];record={};
            const uint32_t pixel=std::min(y*4+2,Height-1)*Width+std::min(x*4+2,Width-1);
            record.surface=glm::vec4(glm::vec3(position[pixel]),float(128u|(255u<<8u)|(2u<<16u)));
            record.anchor.x=glm::length(glm::vec3(position[1]-position[0]));
            for(auto& probes:record.probes)probes=glm::uvec4(~0u);
            record.probes[0]=glm::uvec4(0,1,~0u,~0u);
        }
        BindBuffer(gatherSets[0],24,22,buffer);BindBuffer(gatherSets[1],26,22,buffer);
        for(bool useCache:{true,false})
        {
            raw=gather(useCache);
            for(uint32_t i=0;i<Count;++i)
                Expect(colorMatches(glm::vec3(raw[i]),glm::vec3(baseGather[useCache][i])) &&
                    raw[i].a==0 && glm::length(glm::vec3(raw[i]))>.01f,
                    "Unknown receiver evidence changed base lighting or emitted a correction");
        }
        for(uint32_t frame=0;frame<48;++frame) Frame(frame);
        for(uint32_t i=0;i<cacheWidth*cacheHeight;++i) receivers[i].metadata.z=3;
        history.frameParams.x=1;history.lightingMaximum.w=4;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        auto response=[](float signal){return signal>=0?0.0f:float((uint32_t(std::round(-signal))-1u)>>6u)/15.0f;};
        for(bool useCache:{true,false})
        {
            raw=gather(useCache);
            for(uint32_t i=0;i<Count;++i)
                Expect(colorMatches(glm::vec3(raw[i]),glm::vec3(0)) && response(raw[i].a)==1.0f,
                    "Newly measured all-blocked receiver failed to remove light or report its actual contribution change");
        }
        Frame(48);
        for(const auto& value:Read(HistoryA))
            Expect(colorMatches(glm::vec3(value),glm::vec3(0)) && std::abs(value.a*255.0f-49.0f)<.15f,
                "All-blocked contribution failed to reach temporal GI or reset valid surface age");
        for(uint32_t i=0;i<cacheWidth*cacheHeight;++i) receivers[i].anchor.w=glm::uintBitsToFloat(3u);
        history.frameParams.x=1;history.lightingMaximum.w=4;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        raw=gather(true,nullptr,&stableHistorySurface);
        history.frameParams.x=0;history.lightingMaximum.w=0;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        for(uint32_t i=0;i<Count;++i)
            Expect(colorMatches(glm::vec3(raw[i]),glm::vec3(0)) && raw[i].a==0,
                "Unchanged all-blocked stencil resurrected light or repeatedly emitted a correction");

        // 仍有可见来源时不能回退放行被挡住的高亮 Probe。
        for(uint32_t i=0;i<cacheWidth*cacheHeight;++i) receivers[i].metadata.w=1u;
        for(bool useCache:{true,false})
        {
            raw=gather(useCache);
            for(const auto& value:raw)
                Expect(colorMatches(glm::vec3(value),glm::vec3(.3f)),
                    "Partial receiver occlusion admitted a blocked bright probe");
        }
        for(uint32_t i=0;i<cacheWidth*cacheHeight;++i)
            receivers[i].anchor.w=glm::uintBitsToFloat(3u|(1u<<16u));
        raw=gather(true);
        for(const auto& value:raw)
            Expect(colorMatches(glm::vec3(value),glm::vec3(.3f)) && value.a==0,
                "Unchanged partial occlusion repeatedly emitted a correction");

        // 基础图集本身合法为黑时保持黑色，不能注入天空或人为最低亮度。
        Begin();Upload(GatherIrradiance,std::vector<glm::vec4>(atlas.size(),glm::vec4(0,0,0,1)));Submit();
        for(bool useCache:{true,false})
        {
            raw=gather(useCache);
            for(const auto& value:raw) Expect(value==glm::vec4(0),"Receiver fallback injected energy into legal black GI");
        }
        Begin();Upload(GatherIrradiance,atlas);Submit();

        // 一个纠正锚点只能按其实际插值权重影响邻点，不能以布尔 OR 扩散。
        constexpr uint32_t screenCacheWidth=(Width+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE;
        constexpr uint32_t screenCacheHeight=(Height+SSGI_CLIPMAP_TILE_SIZE-1)/SSGI_CLIPMAP_TILE_SIZE;
        std::vector<glm::vec4> cacheOverride(screenCacheWidth*screenCacheHeight,glm::vec4(1));
        cacheOverride[0].a=-961.0f;
        const auto weighted=gather(true,&cacheOverride);
        constexpr uint32_t correctionAnchor=SSGI_CLIPMAP_ANCHOR_OFFSET;
        constexpr uint32_t correctionStep=SSGI_CLIPMAP_TILE_SIZE/4;
        const auto correctionRow=correctionAnchor*Width+correctionAnchor;
        Expect(response(weighted[correctionRow].a)==1.0f &&
            std::abs(response(weighted[correctionRow+correctionStep].a)-.75f)<.034f &&
            std::abs(response(weighted[correctionRow+2*correctionStep].a)-.5f)<.034f &&
            response(weighted[correctionRow+4*correctionStep].a)==0.0f,
            "Reconstruction spread a weakly weighted correction as full invalidation");
        BindBuffer(gatherSets[0],24,20,buffer);BindBuffer(gatherSets[1],26,20,buffer);
        std::cout << "SSGI receiver zero-support, partial occlusion, legal black, temporal age and weighted reconstruction: PASS\n";
        {
            const auto halfSavedSky=sky;
            auto halfInfo=info;halfInfo.regionInfo.x=0;
            std::memcpy(buffers[19].mapped,&halfInfo,sizeof(halfInfo));
            sky.fill(glm::vec3(.25f,.5f,1.f));
            for(auto set:temporalSets)BindImage(set,SSGI_TEMPORAL_BINDING_CURRENT_GI,RawHalf,true);
            VansSSGIHistory halfOwner;
            auto prepareHalf=[&]()
            {
                const auto write=halfOwner.WriteIndex();
                history=RecordLightingHistory(halfOwner);
                std::memcpy(buffers[1].mapped,&history,sizeof(history));
                BindImage(gatherSets[0],21,write?SurfaceA:SurfaceB);
                return write;
            };
            auto finishHalf=[&](uint32_t write)
            {
                Frame(write,history,false);halfOwner.ResolveRecordedFrame(true);
                return Read(write?HistoryB:HistoryA);
            };
            Plane(90);
            for(uint32_t frame=0;frame<4;++frame)
            {
                const auto write=prepareHalf();
                for(const auto& value:gather(false,nullptr,nullptr,RawHalf))
                    Expect(colorMatches(glm::vec3(value),sky[0]),"Half Raw writer changed constant E/pi or missed an odd edge");
                for(const auto& value:finishHalf(write))
                    Expect(colorMatches(glm::vec3(value),sky[0]),"Joint upsample changed a constant plane");
            }
            halfOwner.Reset();Plane(90);
            const auto planePosition=position;
            constexpr uint32_t thin=5*Width+5,movedThin=5*Width+6;
            for(auto& value:position)value=glm::vec4(0);
            position[thin]=planePosition[thin];
            for(uint32_t frame=0;frame<8;++frame)
            {
                const auto write=prepareHalf();gather(false,nullptr,nullptr,RawHalf);
                const auto result=finishHalf(write);
                for(uint32_t i=0;i<Count;++i)
                    if(i!=thin)Expect(result[i]==glm::vec4(0),"Half GI spread a one-pixel surface into sky");
                if(frame<3)Expect(result[thin]==glm::vec4(0),"Uncovered thin surface was declared valid black history");
                else Expect(colorMatches(glm::vec3(result[thin]),sky[0]) &&
                    (result[thin].a>0 || result[thin].a<=-1.0f),
                    "A one-pixel surface was not covered within four accepted phases or lost matching history");
            }
            position[thin]=glm::vec4(0);position[movedThin]=planePosition[movedThin];
            for(uint32_t frame=0;frame<4;++frame)
            {
                const auto write=prepareHalf();gather(false,nullptr,nullptr,RawHalf);
                const auto result=finishHalf(write);
                Expect(result[thin]==glm::vec4(0),"Moving thin geometry left a GI sky ghost");
                if(frame>=2)Expect(colorMatches(glm::vec3(result[movedThin]),sky[0]),"Moved thin surface did not converge within four phases");
            }
            halfOwner.Reset();Plane(90);
            constexpr uint32_t boundary=8;
            for(uint32_t y=0;y<Height;++y)for(uint32_t x=boundary;x<Width;++x)
            {position[y*Width+x].z-=2.f;position[y*Width+x].w+=2.f;}
            const auto halfWidth=images[RawHalf].width,halfHeight=images[RawHalf].height;
            std::vector<glm::vec4> halfColors(halfWidth*halfHeight);
            for(uint32_t frame=0;frame<4;++frame)
            {
                const auto write=prepareHalf();
                const auto phase=history.lightingMaximum.w>=4?uint32_t(history.lightingMaximum.w)-4u:0u;
                for(uint32_t y=0;y<halfHeight;++y)for(uint32_t x=0;x<halfWidth;++x)
                    halfColors[y*halfWidth+x]=std::min(2*x+(phase&1u),Width-1)<boundary?glm::vec4(1,0,0,0):glm::vec4(0,0,1,0);
                Begin();Upload(RawHalf,halfColors);Submit();
                const auto result=finishHalf(write);
                for(uint32_t y=0;y<Height;++y)for(uint32_t x=0;x<Width;++x)
                    Expect(colorMatches(glm::vec3(result[y*Width+x]),x<boundary?glm::vec3(1,0,0):glm::vec3(0,0,1)),
                        "Joint half GI upsample leaked between separated parallel surfaces");
            }
            VansGILightingChanges pulse;pulse.global=true;pulse.changeAmount=1;
            halfOwner.NotifyLighting(pulse,0);halfOwner.SetProbeLightingInput(true);
            const auto write=prepareHalf();
            std::fill(halfColors.begin(),halfColors.end(),glm::vec4(.5f,.25f,.75f,0));
            Begin();Upload(RawHalf,halfColors);Submit();
            for(const auto& value:finishHalf(write))
                Expect(colorMatches(glm::vec3(value),glm::vec3(.5f,.25f,.75f)),"Half GI delayed a supported strong lighting change");
            for(auto set:temporalSets)BindImage(set,SSGI_TEMPORAL_BINDING_CURRENT_GI,Raw,true);
            BindImage(gatherSets[1],5,Raw,true);BindImage(gatherSets[0],21,SurfaceA);
            sky=halfSavedSky;std::memcpy(buffers[19].mapped,&info,sizeof(info));
            history={};history.screenSize=info.screenSize;
            std::memcpy(buffers[1].mapped,&history,sizeof(history));
            std::cout<<"SSGI half Raw odd extents, four-phase thin coverage, no sky ghost, separated surfaces and lighting: PASS\n";
        }
        camera = savedCamera;
    }

    void Fixture::VerifyGatherCoverage()
    {
        const auto savedCamera = camera;
        constexpr uint32_t anchorX = SSGI_CLIPMAP_TILE_SIZE + SSGI_CLIPMAP_ANCHOR_OFFSET;
        constexpr uint32_t anchorY = SSGI_CLIPMAP_ANCHOR_OFFSET, anchor = anchorY * Width + anchorX;
        constexpr double amplitude = 0.8, planeDepth = 5.0, originZ = -9.95;
        camera.viewMatrix = glm::mat4(1);
        camera.projectionMatrix = glm::perspective(glm::radians(90.0f), float(Width) / Height, 0.1f, 1000.0f);
        // 将接收点放在真实 cache anchor，投影偏移只移动屏幕采样网格。
        camera.projectionMatrix[2][0] = -(2.0f * (anchorX + 0.5f) / Width - 1.0f);
        camera.viewProjectionMatrix = camera.projectionMatrix;
        camera.lastViewProjectionMatrix = camera.projectionMatrix;
        camera.lastViewMatrix = camera.viewMatrix;
        Plane(90);
        normal.assign(Count, glm::vec4(0, 0, -1, 0));
        std::vector<glm::vec4> depths(Count), radiance(Count);
        std::vector<double> angularValue(Count), cosine(Count);
        auto p3 = [](double z) { return (5.0 * z * z * z - 3.0 * z) * 0.5; };
        const auto worldX = [&](double x) { return ((2.0 * x / Width - 1.0) + camera.projectionMatrix[2][0]) * planeDepth / camera.projectionMatrix[0][0]; };
        const auto worldY = [&](double y) { return (1.0 - 2.0 * y / Height) * planeDepth / camera.projectionMatrix[1][1]; };
        const double distance = -planeDepth - originZ;
        for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
        {
            const auto i = y * Width + x;
            position[i] = glm::vec4(worldX(x + 0.5), worldY(y + 0.5), -planeDepth, planeDepth);
            const double r2 = double(position[i].x) * position[i].x + double(position[i].y) * position[i].y + distance * distance;
            cosine[i] = distance / std::sqrt(r2);
            angularValue[i] = p3(cosine[i]);
            radiance[i] = glm::vec4(1.0 + amplitude * angularValue[i], 1.0 - amplitude * angularValue[i], 1, 1);
        }
        position[anchor] = glm::vec4(0, 0, -10, 10);
        normal[anchor] = glm::vec4(0, 0, 1, 0);
        for (uint32_t i = 0; i < Count; ++i)
        {
            const auto clip = camera.projectionMatrix * glm::vec4(glm::vec3(position[i]), 1);
            depths[i] = glm::vec4(clip.z / clip.w);
        }

        // 两个正值角场 1 +/- 0.8 P3 在完整余弦半球上的积分都为 1。
        // 历史图像为逐像素常量，独立面积积分补上它相对连续角场的离散误差。
        // d^2/(pi*r^4) 是平面面积到接收者余弦立体角的 Jacobian；不复制 Hi-Z 或融合公式。
        auto correction = [&](const auto& nodes, const auto& weights)
        {
            double result = 0;
            for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
            {
                const auto i = y * Width + x;
                if (i == anchor) continue;
                const double x0 = worldX(x), x1 = worldX(x + 1), y0 = worldY(y + 1), y1 = worldY(y);
                for (size_t a = 0; a < nodes.size(); ++a) for (size_t b = 0; b < nodes.size(); ++b)
                {
                    const double px = (x0 + x1 + nodes[a] * (x1 - x0)) * 0.5;
                    const double py = (y0 + y1 + nodes[b] * (y1 - y0)) * 0.5;
                    const double r2 = px * px + py * py + distance * distance;
                    result += (angularValue[i] - p3(distance / std::sqrt(r2))) *
                        distance * distance / (glm::pi<double>() * r2 * r2) *
                        weights[a] * weights[b] * (x1 - x0) * (y1 - y0) * 0.25;
                }
            }
            return result;
        };
        const double lowOrder = correction(
            std::array<double, 4>{-0.8611363115940526, -0.3399810435848563, 0.3399810435848563, 0.8611363115940526},
            std::array<double, 4>{0.3478548451374538, 0.6521451548625461, 0.6521451548625461, 0.3478548451374538});
        const double highOrder = correction(
            std::array<double, 8>{-0.9602898564975363, -0.7966664774136267, -0.5255324099163290, -0.1834346424956498,
                0.1834346424956498, 0.5255324099163290, 0.7966664774136267, 0.9602898564975363},
            std::array<double, 8>{0.1012285362903763, 0.2223810344533745, 0.3137066458778873, 0.3626837833783620,
                0.3626837833783620, 0.3137066458778873, 0.2223810344533745, 0.1012285362903763});
        Expect(std::abs(lowOrder - highOrder) < 1e-6, "Screen radiance reference quadrature did not converge");
        const glm::vec3 reference(1.0 + amplitude * highOrder, 1.0 - amplitude * highOrder, 1);
        std::cout << "SSGI coverage reference=" << reference.r << ',' << reference.g << ',' << reference.b
            << " quadratureDelta=" << std::abs(lowOrder - highOrder) << '\n';

        // 使用正式 Temporal writer 生成表面历史，避免测试另写一套打包协议。
        Frame(0);
        const auto historySurface = Read(SurfaceA);
        VansSSGIParameters info{};
        info.screenSize = glm::vec4(Width, Height, 1.0f / Width, 1.0f / Height);
        info.regionInfo = glm::vec4(0, 32, 0.8f, 0);
        std::memcpy(buffers[19].mapped, &info, sizeof(info));
        Begin(); Upload(GatherDepth, depths); UploadGatherHiZ();
        Upload(GatherVisibility, std::vector<glm::vec4>(256, glm::vec4(1000, 1000000, 0, 0)));
        Submit();
        // 独立的矩形 cosine-solid-angle 闭式积分。它只积分 fixture 真正提供的
        // 分段常量方向场：有效屏幕像素为 radiance，无信息方向为现有 E/pi 近似。
        // 完整光场差值仅为能力诊断：当前输入没有缺失方向的 radiance。
        auto solidAnglePrimitive = [distance](double x, double y)
        {
            const double sx = std::sqrt(distance * distance + x * x);
            const double sy = std::sqrt(distance * distance + y * y);
            return (x / sx * std::atan(y / sx) + y / sy * std::atan(x / sy)) /
                (2.0 * glm::pi<double>());
        };
        std::array<double, Count> pixelWeights{};
        for (uint32_t y = 0; y < Height; ++y) for (uint32_t x = 0; x < Width; ++x)
        {
            if (y * Width + x == anchor) continue;
            const double x0 = worldX(x), x1 = worldX(x + 1);
            const double y0 = worldY(y + 1), y1 = worldY(y);
            pixelWeights[y * Width + x] = solidAnglePrimitive(x1, y1) - solidAnglePrimitive(x0, y1) -
                solidAnglePrimitive(x1, y0) + solidAnglePrimitive(x0, y0);
        }
        float maximumTransportError = 0;
        float maximumFullFieldDifference = 0;
        const auto dispatch=[&](uint32_t pipeline,VkDescriptorSet set,uint32_t x,uint32_t y)
        {
            const VkDescriptorSet sets[]={cameraSet,set};
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[pipeline].pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[pipeline].layout,0,2,sets,0,nullptr);
            vkCmdDispatch(command,x,y,1);Barrier();
        };
        for (uint32_t test = 0; test < 10; ++test)
        {
            const bool probe = test >= 5;
            const uint32_t mode = test % 5;
            // 恒亮、冷历史、全部有效表面、上方角帽、其补集。物体和实际光场不随 mask 改变。
            const bool constant = mode == 0;
            const glm::vec3 expected = constant ? glm::vec3(1) : reference;
            info.regionInfo.x = probe ? 1.0f : 0.0f;
            info.regions[0].volumeMin = glm::vec4(-2, -2, -12, 2);
            info.regions[0].volumeSizeAndBias = glm::vec4(4, 4, 4, 0.2f);
            info.regions[0].traceParams = glm::vec4(0, 0, 0, 1);
            info.regions[0].gridDimensionsAndPriority = glm::vec4(2, 1, 1, 0);
            std::memcpy(buffers[19].mapped, &info, sizeof(info));
            auto acceptedSurface = historySurface;
            for (uint32_t i = 0; i < Count; ++i)
                if ((mode == 3 && cosine[i] < 0.8) || (mode == 4 && cosine[i] >= 0.8)) acceptedSurface[i].w = 0;
            // mask只改变命中光源的资格。接收点本身不属于面积积分，且几何始终静止；
            // 把它也清掉会每帧重置方向历史，测到冷启动覆盖而非稳态运输积分。
            acceptedSurface[anchor]=historySurface[anchor];
            VansSSGIHistoryParameters history{};
            history.screenSize = info.screenSize;
            history.frameParams.x = mode == 1 ? 0.0f : 1.0f;
            std::memcpy(buffers[1].mapped, &history, sizeof(history));
            Begin();
            Upload(HistoryA, constant ? std::vector<glm::vec4>(Count, glm::vec4(1)) : radiance);
            Upload(SurfaceA, acceptedSurface);
            Upload(GatherIrradiance, std::vector<glm::vec4>(128, glm::vec4(expected * glm::pi<float>(), 1)));
            for (uint32_t face = 0; face < 6; ++face)
            {
                // DDGI 用例故意提供不同天空，冷历史对照可确认实际读到已发布 probe。
                const glm::vec3 value = (probe ? glm::vec3(0.125f, 0.25f, 0.5f) : expected) * glm::pi<float>();
                VkClearColorValue clear{{value.r, value.g, value.b, 1}};
                VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, face, 1};
                vkCmdClearColorImage(command, images[GatherSky].image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
            }
            Submit();
            Begin();
            Upload(ClipmapDirection,std::vector<glm::vec4>(images[ClipmapDirection].width*images[ClipmapDirection].height*SSGI_CLIPMAP_STATE_LAYERS,glm::vec4(0)));
            Upload(ClipmapPreviousDirection,std::vector<glm::vec4>(images[ClipmapPreviousDirection].width*images[ClipmapPreviousDirection].height*SSGI_CLIPMAP_STATE_LAYERS,glm::vec4(0)));
            Barrier();Submit();
            BindImage(gatherSets[1],5,Raw,true);
            glm::dvec3 sum(0); double coverage = 0;
            constexpr uint32_t warmupFrames=128u,measuredFrames=8192u;
            // 方向历史的连续样本存在时间相关性；增加独立序列长度，保持原积分误差门限。
            for(uint32_t frame=0;frame<warmupFrames+measuredFrames;++frame)
            {
                camera.frameParams.x=float(frame);
                std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
                history.lightingMaximum.w=float(4u+frame%SSGI_CLIPMAP_SAMPLING_PERIOD);
                std::memcpy(buffers[1].mapped,&history,sizeof(history));
                std::memset(buffers[39].mapped,0,buffers[39].size);
                Begin();
                dispatch(4,gatherSets[0],(images[GatherCache].width+7)/8,(images[GatherCache].height+7)/8);
                dispatch(17,clipmapFilterSet,(images[GatherCache].width+1)/2,images[GatherCache].height);
                dispatch(5,gatherSets[1],(Width+7)/8,(Height+7)/8);
                VkImageCopy stateCopy{};
                stateCopy.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,SSGI_CLIPMAP_STATE_LAYERS};
                stateCopy.dstSubresource=stateCopy.srcSubresource;
                stateCopy.extent={images[ClipmapDirection].width,images[ClipmapDirection].height,1};
                vkCmdCopyImage(command,images[ClipmapDirection].image,VK_IMAGE_LAYOUT_GENERAL,
                    images[ClipmapPreviousDirection].image,VK_IMAGE_LAYOUT_GENERAL,1,&stateCopy);
                Barrier();Submit();
                if(frame>=warmupFrames)
                {
                    const auto sample=Read(Raw)[anchor];
                    Expect(sample.a>=0.f && sample.a<=1.f,"Available-field fixture unexpectedly encoded a lighting correction");
                    sum+=glm::dvec3(sample);coverage+=sample.a;
                }
            }
            const glm::vec3 average(sum / double(measuredFrames));
            coverage /= double(measuredFrames);
            glm::dvec3 transportReference(expected);
            double acceptedMeasure = 0;
            if (mode != 1) for (uint32_t i = 0; i < Count; ++i)
            {
                if (acceptedSurface[i].w == 0) continue;
                acceptedMeasure += pixelWeights[i];
                const glm::dvec3 value = constant ? glm::dvec3(1) : glm::dvec3(radiance[i]);
                transportReference += pixelWeights[i] * (value - glm::dvec3(expected));
            }
            const auto transportError = glm::abs(glm::dvec3(average) - transportReference);
            maximumTransportError = std::max(maximumTransportError,
                float(std::max(transportError.r, std::max(transportError.g, transportError.b))));
            std::cout << "SSGI available-field reference=" << transportReference.r << ',' << transportReference.g
                << ',' << transportReference.b << " cosineMeasure=" << acceptedMeasure
                << " error=" << transportError.r << ',' << transportError.g << ',' << transportError.b << '\n';
            const glm::vec3 error = glm::abs(average - expected);
            maximumFullFieldDifference = std::max(maximumFullFieldDifference, std::max(error.r, std::max(error.g, error.b)));
            std::cout << "SSGI coverage source=" << (probe ? "DDGI" : "sky") << " mode=" << mode << " acceptedFraction=" << coverage
                << " mean=" << average.r << ',' << average.g << ',' << average.b
                << " fullFieldDelta=" << error.r << ',' << error.g << ',' << error.b << '\n';
            Expect(mode == 1 ? coverage == 0 : coverage > 0.01 && coverage < 1,
                "Screen coverage fixture did not exercise the intended production history/Hi-Z path");
            Expect(std::abs(coverage - acceptedMeasure) < 0.008,
                "Screen trace lost the fixture's available cosine solid angle");
            if (mode < 2) Expect(std::max(error.r, std::max(error.g, error.b)) < 0.002f,
                "Constant field or cold-history gather changed reference energy");
        }
        // 接收点保持同一表面，仅命中光源的旧位置改变；不能靠全局灯光重置掩盖源运动。
        auto movedSource=historySurface;
        for(uint32_t i=0;i<Count;++i)if(i!=anchor)movedSource[i].x+=4.f;
        const uint32_t fieldPixels=images[ClipmapDirection].width*images[ClipmapDirection].height;
        std::vector<glm::vec4> directions(fieldPixels*SSGI_CLIPMAP_STATE_LAYERS,PairCode(68));
        std::fill(directions.begin(),directions.begin()+fieldPixels*SSGI_CLIPMAP_DIRECTION_COUNT,glm::vec4(32,32,32,1));
        VansSSGIHistoryParameters motionHistory{};motionHistory.screenSize=info.screenSize;
        motionHistory.frameParams.x=1;motionHistory.lightingMaximum.w=5;
        camera.frameParams.x=19;
        std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
        std::memcpy(buffers[1].mapped,&motionHistory,sizeof(motionHistory));
        Begin();Upload(SurfaceA,movedSource);Upload(ClipmapPreviousDirection,directions);Barrier();
        dispatch(4,gatherSets[0],(images[GatherCache].width+7)/8,(images[GatherCache].height+7)/8);
        dispatch(17,clipmapFilterSet,(images[GatherCache].width+1)/2,images[GatherCache].height);
        dispatch(5,gatherSets[1],(Width+7)/8,(Height+7)/8);Submit();
        const auto changed=Read(ClipmapDirection);
        const uint32_t cachePixel=(anchorY/SSGI_CLIPMAP_TILE_SIZE)*images[ClipmapDirection].width+anchorX/SSGI_CLIPMAP_TILE_SIZE;
        uint32_t cleared=0,carried=0;
        for(uint32_t bin=0;bin<SSGI_CLIPMAP_DIRECTION_COUNT;++bin)
        {
            const auto value=changed[bin*fieldPixels+cachePixel];
            const auto code=uint32_t(ClipmapCode(changed,bin,cachePixel,fieldPixels));
            cleared+=value==glm::vec4(0) && code>=17 && code%17==0;
            carried+=value==glm::vec4(32,32,32,1) && code==69;
        }
        Expect(cleared>=3u && carried>0u && Read(Raw)[anchor].a<0.f,
            "Source motion did not replace stale directional lighting and propagate its weighted correction while retaining receiver history");
        std::cout<<"SSGI_CLIPMAP_SOURCE_MOTION_PASS cleared="<<cleared<<" carried="<<carried<<" receiverRetained=1 localCorrection=1\n";
        camera = savedCamera;
        std::cout << "SSGI full-field capability delta=" << maximumFullFieldDifference
            << " validationErrors=" << validationErrors << '\n';
        std::cout << "SSGI available-field maximumError=" << maximumTransportError << '\n';
        Expect(maximumTransportError < 0.008f, "Screen trace lost available directional irradiance");
        std::cout << "SSGI available-field integral and cosine coverage: PASS tolerance=0.008\n";
    }
}

namespace
{
    void Fixture::VerifyDirectionalGather()
    {
        constexpr auto t=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,s=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        constexpr auto u=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,b=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        auto bindings=[](std::initializer_list<VkDescriptorSetLayoutBinding> list)
        {std::vector<VkDescriptorSetLayoutBinding> result(list);for(auto& item:result)item.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;return result;};
        auto producerBindings=bindings({
            {0,t,1},{1,t,1},{2,t,1},{3,t,1},{4,t,1},{5,s,1},{6,s,1},{7,u,1},
            {9,t,kGIMaximumRegionCount},{10,b,kGIMaximumRegionCount},{18,t,1},{19,t,1},{20,b,GI_PROBE_LAYOUT_BUFFER_COUNT},
            {21,t,1},{22,t,1},{23,u,1},{24,b,1},{30,b,1},{31,t,kGIMaximumRegionCount},
            {32,s,1},{33,t,1},{34,t,1},{35,b,1},{36,b,kGIMaximumRegionCount}});
        auto reconstructBindings=bindings({
            {0,t,1},{3,t,1},{4,t,1},{5,s,1},{6,u,1},{11,t,1},{21,t,kGIMaximumRegionCount},
            {22,b,kGIMaximumRegionCount},{23,t,1},{24,t,1},{25,b,GI_PROBE_LAYOUT_BUFFER_COUNT},{26,b,1},{27,b,1},
            {20,t,kGIMaximumRegionCount},{31,t,kGIMaximumRegionCount},{35,b,1},{36,b,kGIMaximumRegionCount}});
        CreatePipelineBindings(6,"SSGIProbeCache/SSGIDirectionalProbeCachecomp.spv",producerBindings);
        CreatePipelineBindings(7,"SSGI/SSGIDirectionalReconstructcomp.spv",reconstructBindings);
        auto compactProducerBindings=producerBindings,compactReconstructBindings=reconstructBindings;
        for(uint32_t binding:{37u,38u})
        {
            compactProducerBindings.push_back({binding,s,1,VK_SHADER_STAGE_COMPUTE_BIT});
            compactReconstructBindings.push_back({binding,t,1,VK_SHADER_STAGE_COMPUTE_BIT});
        }
        CreatePipelineBindings(9,"SSGIProbeCache/SSGIPartitionProbeCachecomp.spv",compactProducerBindings,sizeof(uint32_t));
        auto directBindings=compactReconstructBindings;
        directBindings.push_back({40u,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2u,VK_SHADER_STAGE_COMPUTE_BIT});
        CreatePipelineBindings(10,"SSGI/SSGIPartitionReconstructcomp.spv",directBindings,sizeof(uint32_t));
        CreatePipelineBindings(15,"SSGI/SSGIPartitionIrradianceReconstructcomp.spv",directBindings,sizeof(uint32_t));
        auto splitBindings=compactReconstructBindings;
        splitBindings.push_back({SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,b,1,VK_SHADER_STAGE_COMPUTE_BIT});
        CreatePipelineBindings(12,"SSGI/SSGIPartitionScreenReconstructcomp.spv",splitBindings);
        CreatePipelineBindings(13,"SSGI/SSGIPartitionWorldFallbackReconstructcomp.spv",splitBindings);
        CreateBuffer(23,sizeof(DirectionalStatistics));CreateBuffer(24,48*256);CreateBuffer(25,16384);if(!buffers[37].buffer)CreateBuffer(37,16384);CreateBuffer(26,48*256);
        CreateBuffer(32,VansVKSSGI::SplitReconstructMaskBytes(Width,Height));
        auto producer=Allocate(pipelines[6].setLayout),reconstruct=Allocate(pipelines[7].setLayout);
        BindImage(producer,0,Normal);BindImage(producer,1,GatherDepth);BindImage(producer,2,Position);
        BindImage(producer,3,Material);BindImage(producer,4,GatherSky);BindImage(producer,5,DirectionalCache,true);
        BindImage(producer,6,DirectionalSurface,true);BindBuffer(producer,7,19);
        BindImage(producer,9,GatherVisibility,false,kGIMaximumRegionCount);BindBuffer(producer,10,21,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);
        BindImage(producer,18,HistoryA);BindImage(producer,19,GatherHiZ);BindGIProbeLayout(producer,20,25);
        BindImage(producer,21,SurfaceA);BindImage(producer,22,Motion);BindBuffer(producer,23,1);
        BindBuffer(producer,24,25,b);BindBuffer(producer,30,25,b);BindImage(producer,31,GatherIrradiance,false,kGIMaximumRegionCount);
        BindImage(producer,32,DirectionalIdentity,true);BindImage(producer,33,DirectionalPreviousIdentity);
        BindImage(producer,34,DirectionalPrevious);BindBuffer(producer,35,23,b);BindBuffer(producer,36,24,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);
        BindImage(reconstruct,0,Normal);BindImage(reconstruct,3,Position);BindImage(reconstruct,4,GatherSky);
        BindImage(reconstruct,5,Raw,true);BindBuffer(reconstruct,6,19);BindImage(reconstruct,11,Material);
        BindImage(reconstruct,21,GatherVisibility,false,kGIMaximumRegionCount);BindBuffer(reconstruct,22,21,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);
        BindImage(reconstruct,23,DirectionalCache);BindImage(reconstruct,24,DirectionalSurface);
        BindImage(reconstruct,20,DirectionalIrradiance,false,kGIMaximumRegionCount);
        BindGIProbeLayout(reconstruct,25,25);
        for(uint32_t binding:{26u,27u})BindBuffer(reconstruct,binding,25,b);
        BindImage(reconstruct,31,GatherIrradiance,false,kGIMaximumRegionCount);
        BindBuffer(reconstruct,35,23,b);BindBuffer(reconstruct,36,24,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);
        VansSSGIParameters info{};info.screenSize=glm::vec4(Width,Height,1.f/Width,1.f/Height);info.regionInfo=glm::vec4(0,32,.8f,0);
        info.directionalReconstruction.x=1.f;
        std::memcpy(buffers[19].mapped,&info,sizeof(info));
        VansSSGIHistoryParameters history{};history.screenSize=info.screenSize;std::memcpy(buffers[1].mapped,&history,sizeof(history));
        const auto savedCamera=camera;
        camera.viewMatrix=glm::mat4(1);camera.projectionMatrix=glm::perspective(glm::radians(60.f),float(Width)/Height,.1f,1000.f);
        camera.viewProjectionMatrix=camera.projectionMatrix;std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
        Plane(90);
        auto dispatch=[&](uint32_t pipeline,VkDescriptorSet set,uint32_t x,uint32_t y,uint32_t prepared=0u)
        {
            VkDescriptorSet sets[]={cameraSet,set};vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[pipeline].pipeline);
            vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[pipeline].layout,0,2,sets,0,nullptr);
            if(pipeline==9 || pipeline==10 || pipeline==15)
                vkCmdPushConstants(command,pipelines[pipeline].layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(prepared),&prepared);
            vkCmdDispatch(command,x,y,1);
        };
        const glm::vec3 sky(.25f,.5f,1.f);
        Begin();Upload(Position,position);Upload(Normal,normal);Upload(Material,material);Upload(Motion,motion);
        Upload(GatherDepth,std::vector<glm::vec4>(Count,glm::vec4(.5f)));UploadGatherHiZ();
        // 这里输入真实 L；若路径错误沿用 E/π，常量场数值会差一个 π。
        VkClearColorValue color{{sky.r,sky.g,sky.b,1}};VkImageSubresourceRange cube{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,6};
        vkCmdClearColorImage(command,images[GatherSky].image,VK_IMAGE_LAYOUT_GENERAL,&color,1,&cube);Barrier();
        dispatch(6,producer,(Width+15)/16,(Height+15)/16);Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        for(const auto& value:Read(Raw))Expect(glm::all(glm::lessThan(glm::abs(glm::vec3(value)-sky),glm::vec3(.004f))),
            "Directional gather failed constant-L energy conservation");
        const auto counts=*reinterpret_cast<const DirectionalStatistics*>(buffers[23].mapped);
        Expect(counts[4]==128u && counts[5]==0u && counts[6]==128u && counts[7]==0u && counts[8]==2u && counts[12]==Count && counts[13]==0u,
            "Directional GPU counts do not match executed cold-history sky queries");

        auto compactProducer=Allocate(pipelines[9].setLayout),compactReconstruct=Allocate(pipelines[10].setLayout);
        const VkDescriptorImageInfo weightSlots[]={
            {sampler,images[SurfaceA].view,VK_IMAGE_LAYOUT_GENERAL},
            {sampler,images[SurfaceB].view,VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet weightBinding{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        weightBinding.dstSet=compactReconstruct;weightBinding.dstBinding=40u;
        weightBinding.descriptorCount=2u;weightBinding.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        weightBinding.pImageInfo=weightSlots;
        vkUpdateDescriptorSets(device,1,&weightBinding,0,nullptr);
        auto copyBindings=[&](VkDescriptorSet source,VkDescriptorSet destination,const std::vector<VkDescriptorSetLayoutBinding>& definitions)
        {
            for(const auto& definition:definitions)
            {
                VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};copy.srcSet=source;copy.dstSet=destination;
                copy.srcBinding=copy.dstBinding=definition.binding;copy.descriptorCount=definition.descriptorCount;
                vkUpdateDescriptorSets(device,0,nullptr,1,&copy);
            }
        };
        const auto bindCompactProducer = [&]()
        {
            copyBindings(producer,compactProducer,producerBindings);
            BindImage(compactProducer,5,PartitionGuide,true);
            BindImage(compactProducer,34,PartitionPreviousGuide);
        };
        bindCompactProducer();
        copyBindings(reconstruct,compactReconstruct,reconstructBindings);
        BindImage(compactProducer,37,PartitionCache,true);BindImage(compactProducer,38,PartitionLeaves,true);
        BindImage(compactReconstruct,37,PartitionCache);BindImage(compactReconstruct,38,PartitionLeaves);
        const auto compactOutputDigest = [&]()
        {
            uint64_t digest = 14695981039346656037ull;
            const auto append = [&](const void* data, size_t count)
            {
                const auto* bytes = static_cast<const uint8_t*>(data);
                for(size_t i=0;i<count;++i)
                {
                    digest ^= bytes[i];
                    digest *= 1099511628211ull;
                }
            };
            for(ImageSlot image : {PartitionCache, PartitionLeaves, PartitionGuide, DirectionalIdentity, DirectionalSurface})
            {
                const auto bytes = ReadImageToHost(image);
                append(buffers[3].mapped, static_cast<size_t>(bytes));
            }
            append(buffers[23].mapped, sizeof(DirectionalStatistics));
            return digest;
        };
        const uint32_t compactGroupsX=(Width+VansVKSSGI::DirectionalTileSize/2u+VansVKSSGI::DirectionalTileSize-1u)/VansVKSSGI::DirectionalTileSize;
        const uint32_t compactGroupsY=(Height+7u)/8u;
        const auto splitGroups=VansVKSSGI::SplitReconstructGroups(Width,Height);
        Expect(splitGroups==glm::uvec2(compactGroupsX,compactGroupsY),"Split and direct group coverage differ");
        auto splitScreen=Allocate(pipelines[12].setLayout),splitWorld=Allocate(pipelines[13].setLayout);
        const auto refreshSplitBindings=[&]()
        {
            copyBindings(compactReconstruct,splitScreen,compactReconstructBindings);
            copyBindings(compactReconstruct,splitWorld,compactReconstructBindings);
            BindBuffer(splitScreen,SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,32,b);
            BindBuffer(splitWorld,SSGI_SPLIT_RECONSTRUCT_MASK_BINDING,32,b);
        };
        refreshSplitBindings();
        uint32_t normalCases=0,normalPreparedSlots=0;
        const auto verifyNormal=[&](uint32_t preparedSlot=0u)
        {
            Expect(info.directionalReconstruction.x==1.f,
                "Normal reconstruction was dispatched without the published E/pi mode");
            const auto execute=[&](uint32_t pipeline)
            {
                std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
                Begin();Upload(Raw,std::vector<glm::vec4>(Count,glm::vec4(std::numeric_limits<float>::quiet_NaN())));Barrier();
                dispatch(pipeline,compactReconstruct,compactGroupsX,compactGroupsY,preparedSlot);
                vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            };
            execute(10);
            const auto reference=Read(Raw);
            const auto referenceStats=*static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            execute(15);
            const auto actual=Read(Raw);
            const auto actualStats=*static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            Expect(actualStats==referenceStats,
                "Normal reconstruction changed same-input generic directional statistics");
            const auto orderedHalf=[](float value)
            {const uint32_t bits=glm::packHalf1x16(value);return int((bits&0x8000u)?0x8000u-(bits&0x7fffu):0x8000u+bits);};
            for(uint32_t pixel=0;pixel<Count;++pixel)
            {
                for(uint32_t channel=0;channel<4u;++channel)
                    Expect(std::isfinite(actual[pixel][channel]) && std::isfinite(reference[pixel][channel]),
                        "Normal reconstruction left an unwritten/nonfinite raw pixel");
                for(uint32_t channel=0;channel<3u;++channel)
                    Expect(std::abs(orderedHalf(actual[pixel][channel])-orderedHalf(reference[pixel][channel]))<=1,
                        "Normal reconstruction changed same-input generic RGB beyond one half ULP");
                if(actual[pixel].a<0.f || reference[pixel].a<0.f)
                    Expect(actual[pixel].a==reference[pixel].a,
                        "Normal reconstruction changed an encoded confidence/response bucket");
                else Expect(std::abs(orderedHalf(actual[pixel].a)-orderedHalf(reference[pixel].a))<=1,
                    "Normal reconstruction changed positive confidence beyond one half ULP");
            }
            ++normalCases;
            if(preparedSlot)normalPreparedSlots|=1u<<(preparedSlot-1u);
            return actualStats;
        };
        uint32_t splitCases=0;
        const auto verifySplit=[&](int maskPattern)
        {
            std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
            Begin();Barrier();dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            const auto reference=Read(Raw);
            const auto referenceStats=*static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
            std::memset(buffers[32].mapped,0xff,size_t(buffers[32].size));
            Begin();Upload(Raw,std::vector<glm::vec4>(Count,glm::vec4(std::numeric_limits<float>::quiet_NaN())));Barrier();
            dispatch(12,splitScreen,splitGroups.x,splitGroups.y);Barrier();dispatch(13,splitWorld,splitGroups.x,splitGroups.y);
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            const auto actual=Read(Raw);
            const auto actualStats=*static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            for(uint32_t field:{3u,12u,13u,14u})Expect(actualStats[field]==referenceStats[field],"Split reconstruction double-counted or lost a pixel/statistic");
            const auto orderedHalf=[](float value)
            {const uint32_t bits=glm::packHalf1x16(value);return int((bits&0x8000u)?0x8000u-(bits&0x7fffu):0x8000u+bits);};
            for(uint32_t pixel=0;pixel<Count;++pixel)
            {
                for(uint32_t channel=0;channel<4;++channel)Expect(std::isfinite(actual[pixel][channel])&&std::isfinite(reference[pixel][channel]),"Split reconstruction left an unwritten/nonfinite raw pixel");
                for(uint32_t channel=0;channel<3;++channel)
                    Expect(std::abs(actual[pixel][channel]-reference[pixel][channel])<=.002f ||
                        std::abs(orderedHalf(actual[pixel][channel])-orderedHalf(reference[pixel][channel]))<=1,
                        "Split reconstruction changed same-input direct RGB");
                if(actual[pixel].a<0 || reference[pixel].a<0)
                    Expect(actual[pixel].a==reference[pixel].a,"Split reconstruction changed an encoded confidence/response bucket");
                else Expect(std::abs(orderedHalf(actual[pixel].a)-orderedHalf(reference[pixel].a))<=1,
                    "Split reconstruction changed positive confidence beyond one half ULP");
            }
            const auto* mask=static_cast<const uint32_t*>(buffers[32].mapped);uint32_t masked=0,validCount=0;
            for(uint32_t gy=0;gy<splitGroups.y;++gy)for(uint32_t gx=0;gx<splitGroups.x;++gx)
            for(uint32_t lane=0;lane<SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X*SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_Y;++lane)
            {
                const int x=int(gx*SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X+lane%SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X)-SSGI_SPLIT_RECONSTRUCT_PIXEL_SHIFT_X;
                const uint32_t y=gy*SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_Y+lane/SSGI_SPLIT_RECONSTRUCT_GROUP_SIZE_X;
                const bool inside=x>=0&&x<int(Width)&&y<Height;
                const bool valid=inside&&position[y*Width+uint32_t(x)].w>0&&position[y*Width+uint32_t(x)].w<camera.cameraParams.y;
                const bool bit=(mask[(gy*splitGroups.x+gx)*SSGI_SPLIT_RECONSTRUCT_MASK_WORD_COUNT+lane/32u]&(1u<<(lane%32u)))!=0;
                Expect(!bit||valid,"Split mask retained a border/invalid-pixel bit or a stale group");
                if(valid){++validCount;if(maskPattern>=0)Expect(bit==(maskPattern==1||(maskPattern==2&&x<12)),"Split mask classification differs from the independent plane fixture");}
                masked+=bit?1u:0u;
            }
            Expect(masked==actualStats[14]&&validCount==actualStats[12],"Split mask population/odd group coverage differs from executed statistics");
            ++splitCases;
            if(info.directionalReconstruction.x==1.f)verifyNormal();
        };
        std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
        Begin();Barrier();dispatch(9,compactProducer,2,1);Barrier();dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        for(const auto& value:Read(Raw))Expect(glm::all(glm::lessThan(glm::abs(glm::vec3(value)-sky),glm::vec3(.004f))),
            "Partition reconstruction failed constant-L conservation");
        const auto compactCounts=*reinterpret_cast<const DirectionalStatistics*>(buffers[23].mapped);
        Expect(compactCounts[4]==62u&&compactCounts[5]==0u&&compactCounts[6]==62u&&compactCounts[8]==2u&&compactCounts[12]==Count,
            "Partition counters counted expanded guide cells as independent rays");
        std::cout<<"SSGI compact cold output digest="<<compactOutputDigest()<<'\n';
        const auto splitOriginalSurface=Read(DirectionalSurface);
        const auto savedSurfaceA=Read(SurfaceA),savedSurfaceB=Read(SurfaceB);
        const glm::vec4 invalidProbe(0,1,0,camera.cameraParams.y);
        Begin();
        Upload(DirectionalSurface,std::vector<glm::vec4>(splitOriginalSurface.size(),invalidProbe));
        Upload(SurfaceA,std::vector<glm::vec4>(Count,glm::vec4(1,0,0,0)));
        Upload(SurfaceB,std::vector<glm::vec4>(Count,glm::vec4(-1)));
        Barrier();
        dispatch(9,compactProducer,2,1,1);
        Barrier();Submit();
        for(const auto& surface:Read(DirectionalSurface))
            Expect(surface==invalidProbe,"Cache trace overwrote the prepared uniform surface");
        for(uint32_t slot:{1u,2u})
        {
            std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
            Begin();Barrier();dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY,slot);
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            const auto actual=*static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            Expect(actual[12]==Count && actual[14]==(slot==1u?0u:Count),
                "Direct reconstruction did not use the selected prepared coverage slot");
            const auto normalStats=verifyNormal(slot);
            Expect(normalStats[12]==Count && normalStats[14]==(slot==1u?0u:Count),
                "Normal reconstruction did not consume the same selected prepared coverage slot");
        }
        Begin();Upload(SurfaceA,savedSurfaceA);Upload(SurfaceB,savedSurfaceB);
        Upload(DirectionalSurface,splitOriginalSurface);Barrier();Submit();
        verifySplit(0);
        Begin();Upload(DirectionalSurface,std::vector<glm::vec4>(splitOriginalSurface.size(),glm::vec4(0,1,0,camera.cameraParams.y)));Barrier();Submit();
        verifySplit(1);
        auto mixedSurface=splitOriginalSurface;mixedSurface[0]=glm::vec4(0,1,0,camera.cameraParams.y);
        Begin();Upload(DirectionalSurface,mixedSurface);Barrier();Submit();verifySplit(2);
        Begin();Upload(DirectionalSurface,splitOriginalSurface);Barrier();Submit();
        const auto validCorner=position[0];position[0].w=0;
        Begin();Upload(Position,position);Barrier();Submit();verifySplit(0);
        position[0]=validCorner;Begin();Upload(Position,position);Barrier();Submit();
        const auto leafReadback=Read(PartitionLeaves);
        std::array<std::array<glm::dvec3,31>,2> compactDirections{},compactLight{};
        std::array<std::array<double,31>,2> compactAngles{};
        std::vector<glm::vec4> compactField(64,glm::vec4(0));
        for(uint32_t tap=0;tap<2;++tap)for(uint32_t direction=0;direction<31;++direction)
        {
            const uint32_t packed=glm::floatBitsToUint(leafReadback[direction*2+tap].x),leaf=packed&127u;
            const uint32_t resolution=leaf<16?4:8,index=leaf<16?leaf:leaf-16;
            const double x=(double(index%resolution)+(double((packed>>7)&1023)+.5)/1024)/resolution;
            const double y=2*(double(index/resolution)+(double((packed>>17)&1023)+.5)/1024)/resolution-1;
            const double r=std::sqrt(std::max(0.0,1-y*y));const glm::dvec3 omega(r*std::cos(2*glm::pi<double>()*x),y,r*std::sin(2*glm::pi<double>()*x));
            compactDirections[tap][direction]=omega;compactAngles[tap][direction]=4*glm::pi<double>()/(resolution*resolution);
            compactLight[tap][direction]=glm::dvec3(.2+.8*std::max(omega.x,0.),.1+.6*omega.y*omega.y,.3+.4*std::max(omega.z,0.));
            compactField[direction*2+tap]=glm::vec4(glm::vec3(compactLight[tap][direction]),1);
        }
        for(uint32_t pixel=0;pixel<Count;++pixel)
        {
            const float phase=float(pixel%11)*.21f;
            normal[pixel]=glm::vec4(glm::normalize(glm::vec3(std::sin(phase),std::cos(phase)*.6f,1.f)),0);
        }
        Begin();Upload(Normal,normal);Upload(PartitionCache,compactField);Barrier();
        dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);Submit();
        const auto compactIntegrated=Read(Raw);double compactMaximumError=0;
        verifySplit(-1);
        for(uint32_t pixel=0;pixel<Count;++pixel)
        {
            const double coordinate=(double(pixel%Width)-8)/16,blend=coordinate-std::floor(coordinate);
            const int base=int(std::floor((double(pixel%Width/8*8)-8)/16));glm::dvec3 expected(0);
            for(uint32_t tap=0;tap<2;++tap)
            {
                const uint32_t anchor=uint32_t(std::clamp(base+int(tap),0,1));glm::dvec3 sum(0);double mass=0;
                for(uint32_t direction=0;direction<31;++direction)
                {
                    const double weight=std::max(glm::dot(glm::dvec3(normal[pixel]),compactDirections[anchor][direction]),0.0)*compactAngles[anchor][direction];
                    sum+=compactLight[anchor][direction]*weight;mass+=weight;
                }
                expected+=sum/mass*(tap?blend:1-blend);
            }
            compactMaximumError=std::max(compactMaximumError,glm::length(glm::dvec3(compactIntegrated[pixel])-expected));
        }
        Expect(compactMaximumError<.005,"Partition integration lost per-pixel normals or mixed leaf solid angles");
        for(auto& n:normal)n.w=1;
        material.assign(Count,glm::vec4(0,0,10,0));
        Begin();Upload(Normal,normal);Upload(Material,material);Barrier();
        dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);Submit();
        const auto compactLeafIntegrated=Read(Raw);double compactLeafError=0;
        for(uint32_t pixel=0;pixel<Count;++pixel)
        {
            const double coordinate=(double(pixel%Width)-8)/16,blend=coordinate-std::floor(coordinate);
            const int base=int(std::floor((double(pixel%Width/8*8)-8)/16));glm::dvec3 front(0),back(0);
            for(uint32_t tap=0;tap<2;++tap)
            {
                const uint32_t anchor=uint32_t(std::clamp(base+int(tap),0,1));glm::dvec3 sumFront(0),sumBack(0);double massFront=0,massBack=0;
                for(uint32_t direction=0;direction<31;++direction)
                {
                    const double cosine=glm::dot(glm::dvec3(normal[pixel]),compactDirections[anchor][direction]);
                    const double a=std::max(cosine,0.0)*compactAngles[anchor][direction],b=std::max(-cosine,0.0)*compactAngles[anchor][direction];
                    sumFront+=compactLight[anchor][direction]*a;massFront+=a;
                    sumBack+=compactLight[anchor][direction]*b;massBack+=b;
                }
                front+=sumFront/massFront*(tap?blend:1-blend);back+=sumBack/massBack*(tap?blend:1-blend);
            }
            const auto expected=glm::mix(front,glm::max(front,back),.7);
            compactLeafError=std::max(compactLeafError,glm::length(glm::dvec3(compactLeafIntegrated[pixel])-expected));
        }
        Expect(compactLeafError<.005,"Partition thin leaf lost independently integrated hemispheres");
        verifySplit(-1);
        material.assign(Count,glm::vec4(0,0,1,0));
        Begin();Upload(Material,material);Barrier();Submit();
        Begin();Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(0,0,0,1)));Barrier();
        dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);Submit();
        for(const auto& value:Read(Raw))Expect(glm::vec3(value)==glm::vec3(0),"Known-black partition injected sky");
        verifySplit(-1);
        Begin();Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(.4f)));Barrier();
        dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);Submit();
        for(const auto& value:Read(Raw))
            Expect(std::abs(value.x-.4f)<.001f && value.a==-1793.0f,
                "A mostly available direction was treated as missing or renormalized to full radiance");
        verifySplit(-1);
        std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
        Begin();Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(0)));Barrier();dispatch(10,compactReconstruct,compactGroupsX,compactGroupsY);
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        Expect(static_cast<const uint32_t*>(buffers[23].mapped)[13]==Count,"Unknown partition became known black");
        verifySplit(-1);
        std::cout<<"SSGI_PARTITION_PRODUCTION_GPU_PASS rays=62 constantL=1 perPixelNormals=221 thinLeaf=1 knownBlack=1 unknown=1 maxError="<<compactMaximumError<<" thinLeafError="<<compactLeafError<<'\n';

        // 独立双精度球面角域 oracle，验证相同缓存下不同像素法线分别积分。
        std::array<glm::dvec3,64> directions{},radiance{};std::array<double,64> angles{};
        auto decode=[](double x,double y)
        {
            glm::dvec3 n(x,y,1.-std::abs(x)-std::abs(y));
            if(n.z<0.){const double a=n.x;n.x=(1.-std::abs(n.y))*(a>=0.?1.:-1.);n.y=(1.-std::abs(a))*(n.y>=0.?1.:-1.);}
            return glm::normalize(glm::dvec3(n.x,n.z,n.y));
        };
        auto triangle=[](glm::dvec3 a,glm::dvec3 b,glm::dvec3 c)
        {return 2.*std::atan2(std::abs(glm::dot(a,glm::cross(b,c))),1.+glm::dot(a,b)+glm::dot(b,c)+glm::dot(c,a));};
        std::vector<glm::vec4> field(images[DirectionalCache].width*images[DirectionalCache].height*64);
        double area=0.;
        for(uint32_t i=0;i<64;++i)
        {
            const double x=double(i%8)/4.-1.,y=double(i/8)/4.-1.;
            directions[i]=decode(x+.125,y+.125);
            // 格子恰好沿 oct fold 的一条对角线切开，选择对应三角剖分。
            const auto a=decode(x,y),b0=decode(x+.25,y),c=decode(x+.25,y+.25),d=decode(x,y+.25);
            const bool reverse=(i%8<4)==(i/8<4);
            angles[i]=reverse?triangle(a,b0,d)+triangle(b0,c,d):triangle(a,b0,c)+triangle(a,c,d);area+=angles[i];
            const auto omega=directions[i];radiance[i]=glm::dvec3(.2+.8*std::max(omega.x,0.),.1+.6*omega.y*omega.y,.3+.4*std::max(omega.z,0.));
            for(uint32_t tap=0;tap<2;++tap)field[i*2+tap]=glm::vec4(glm::vec3(radiance[i]),1);
        }
        Expect(std::abs(area-4.*glm::pi<double>())<1e-10,"Directional oracle does not cover the full sphere");
        for(uint32_t i=0;i<Count;++i)
        {
            const float phase=float(i%11)*.21f;
            normal[i]=glm::vec4(glm::normalize(glm::vec3(std::sin(phase),std::cos(phase)*.6f,1.f)),0);
        }
        Begin();Upload(Normal,normal);Upload(DirectionalCache,field);Barrier();
        dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);Submit();const auto integrated=Read(Raw);
        double maximumError=0.;
        for(uint32_t pixel=0;pixel<Count;++pixel)
        {
            glm::dvec3 sum(0);double mass=0.;
            for(uint32_t i=0;i<64;++i){const double weight=std::max(glm::dot(glm::dvec3(normal[pixel]),directions[i]),0.)*angles[i];sum+=radiance[i]*weight;mass+=weight;}
            const auto error=glm::abs(glm::dvec3(integrated[pixel])-sum/mass);
            maximumError=std::max(maximumError,std::max(error.x,std::max(error.y,error.z)));
        }
        Expect(maximumError<.004,"Directional reconstruction reused anchor irradiance instead of per-pixel normal integration");

        Expect(static_cast<const glm::uvec4*>(buffers[25].mapped)[0].y==0u && normalCases>0u,
            "Normal zero-region cases did not exercise the empty world layout");
        // The following full-angular oracle deliberately keeps mode zero on the generic programs.
        const uint32_t normalBeforeAngularReference=normalCases;
        info.directionalReconstruction.x=0.f;std::memcpy(buffers[19].mapped,&info,sizeof(info));
        VansSceneGeometrySnapshot geometry;std::string error;
        Expect(geometry.opaque.Build({{{-3,-3,-10},{3,-3,-10},{-3,3,-10},{0,0,1},0,true},
            {{3,-3,-10},{3,3,-10},{-3,3,-10},{0,0,1},0,true}},error),"Directional world fixture geometry failed");
        GIResolvedRegion domain;domain.mode=GIProbeRegionMode::Adaptive;domain.volumeMin={-4,-4,-16};domain.volumeSize={8,8,8};
        VansGIFixedWorldSettings worldSettings;VansGIProbeLayout layout;
        Expect(layout.BuildFixedWorld(domain,worldSettings,geometry,nullptr,1,error),"Directional fixed-world fixture layout failed");
        std::vector<std::vector<VansGIProbeAtlasResidency::Source>> sources(1);
        for(const auto& p:layout.Positions())sources[0].push_back({glm::vec3(p.positionAndSpacing),true});
        VansGIProbeAtlasResidency pool;
        Expect(pool.Configure(sources,8u*1024u*1024u,1,error,true),"Directional fixed-world fixture pool failed");
        auto packed=BuildGIProbeLayoutGPUData({domain},&layout);auto& packet=packed.state;const auto residency=pool.GPUData();
        packet[4].x=uint32_t(packet.size());packet.insert(packet.end(),residency.begin(),residency.end());
        Expect(packet.size()*16<=buffers[25].size,"Directional fixture layout buffer too small");
        std::memcpy(buffers[25].mapped,packet.data(),packet.size()*16);
        Expect(packed.topology.size()*16u<=buffers[37].size,"Directional topology fixture overflow");
        std::memcpy(buffers[37].mapped,packed.topology.data(),packed.topology.size()*16u);
        auto* states=static_cast<glm::uvec4*>(buffers[26].mapped);
        for(uint32_t slot=0;slot<256;++slot)
        {
            states[slot*3]=glm::uvec4(0,0,0,glm::floatBitsToUint(1.f));
            states[slot*3+2]=glm::uvec4(1,1,400,residency[residency[1].x+slot].y);
        }
        BindBuffer(producer,10,26,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);BindBuffer(reconstruct,22,26,b,VK_WHOLE_SIZE,kGIMaximumRegionCount);
        BindImage(producer,9,DirectionalMoments,false,kGIMaximumRegionCount);BindImage(reconstruct,21,DirectionalMoments,false,kGIMaximumRegionCount);
        BindImage(producer,31,DirectionalWorld,false,kGIMaximumRegionCount);BindImage(reconstruct,31,DirectionalWorld,false,kGIMaximumRegionCount);
        for(uint32_t binding:{24u,30u})BindBuffer(producer,binding,24,b);
        for(uint32_t binding:{26u,27u})BindBuffer(reconstruct,binding,24,b);
        bindCompactProducer();
        for(uint32_t test=0;test<4;++test)
        {
            if(test==3)
            {
                bool invalidated=false;
                for(uint32_t probe=0;probe<layout.Positions().size();++probe)
                    if(glm::vec3(layout.Positions()[probe].positionAndSpacing)==glm::vec3(0,0,-12))
                    {
                        const uint32_t slot=pool.Slot(0,probe);Expect(slot!=VansGIProbeAtlasResidency::Invalid,"Partial fixture source is not resident");
                        states[slot*3+2].x=0;invalidated=true;
                    }
                Expect(invalidated,"Partial fixture has no deliberately cold source");
            }
            std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
            std::vector<glm::vec4> world(192*192);
            for(uint32_t y=0;y<192;++y)for(uint32_t x=0;x<192;++x)
            {
                const auto omega=decode((std::clamp(int(x%12)-1,0,9)+.5)/5.-1.,(std::clamp(int(y%12)-1,0,9)+.5)/5.-1.);
                const glm::vec3 value(.2+.8*std::max(omega.x,0.),.1+.6*omega.y*omega.y,.3+.4*std::max(omega.z,0.));
                world[y*192+x]=glm::vec4(test==3?glm::vec3(.25f):(test?glm::vec3(0):value),test==2?0.f:1.f);
            }
            Begin();Upload(DirectionalWorld,world);Upload(DirectionalMoments,std::vector<glm::vec4>(192*192,glm::vec4(1)));
            Barrier();dispatch(6,producer,(Width+15)/16,(Height+15)/16);Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            const auto result=Read(Raw);const auto* actual=static_cast<const uint32_t*>(buffers[23].mapped);
            Expect(actual[15]==0 && actual[6]==128u,"Directional world query substituted sky or skipped world L");
            Expect(test>=2?(actual[7]==128u && actual[13]==Count):(actual[7]==0u && actual[13]==0u),
                "Directional world query confused known black and unknown angular coverage");
            for(uint32_t pixel=0;pixel<Count;++pixel)
            {
                if(test==3)
                {
                    Expect(result[pixel].x>.001f && result[pixel].x<=.251f,
                        "A cold neighbor discarded readable world L or renormalized missing weight into complete lighting");
                    continue;
                }
                glm::dvec3 expected(0);double mass=0;
                if(test==0)for(uint32_t i=0;i<64;++i)
                {
                    const auto omega=decode((std::floor((double(i%8)+.5)/8.*10.)+.5)/5.-1.,
                        (std::floor((double(i/8)+.5)/8.*10.)+.5)/5.-1.);
                    const glm::dvec3 value(.2+.8*std::max(omega.x,0.),.1+.6*omega.y*omega.y,.3+.4*std::max(omega.z,0.));
                    const double weight=std::max(glm::dot(glm::dvec3(normal[pixel]),directions[i]),0.)*angles[i];
                    expected+=value*weight;mass+=weight;
                }
                if(test==0)expected/=mass;
                const auto delta=glm::abs(glm::dvec3(result[pixel])-expected);
                Expect(std::max(delta.x,std::max(delta.y,delta.z))<.005,"Directional world L disagrees with angular oracle");
            }
            std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
            Begin();Barrier();dispatch(9,compactProducer,(Width+15)/16,(Height+15)/16);
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
            const auto compactWorldCounts = *static_cast<const DirectionalStatistics*>(buffers[23].mapped);
            Expect(compactWorldCounts[4] == 62u && compactWorldCounts[6] == 62u && compactWorldCounts[15] == 0u,
                "Partition world fixture did not exercise world radiance");
            std::cout<<"SSGI compact fixed world "<<test<<" output digest="<<compactOutputDigest()<<'\n';
        }
        // 两侧空间支持的 L 不同：薄叶背面必须重新选择偏移、可见性和 probe 邻居。
        for(uint32_t slot=0;slot<256;++slot)states[slot*3+2].x=1;
        Plane(90);
        for(auto& n:normal)n.w=1.f;
        for(auto& m:material)m.z=10.f;
        std::vector<glm::vec4> twoSidedWorld(192*192,glm::vec4(0,0,0,1));
        for(uint32_t slot=0;slot<256;++slot)
        {
            const uint32_t probe=residency[residency[1].x+slot].x;
            if(probe==VansGIProbeAtlasResidency::Invalid)continue;
            const float value=layout.Positions()[probe].positionAndSpacing.z<-10.f?.8f:.1f;
            const uint32_t tx=(slot%16)*12,ty=(slot/16)*12;
            for(uint32_t y=0;y<12;++y)for(uint32_t x=0;x<12;++x)
                twoSidedWorld[(ty+y)*192+tx+x]=glm::vec4(value,value,value,1);
        }
        Begin();Upload(Position,position);Upload(Normal,normal);Upload(Material,material);Upload(DirectionalWorld,twoSidedWorld);
        Barrier();dispatch(6,producer,(Width+15)/16,(Height+15)/16);Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);Submit();
        const auto leafCached=Read(Raw),leafDirections=Read(DirectionalCache);
        double front=0.,back=0.,frontMass=0.,backMass=0.;
        for(uint32_t i=0;i<64;++i)
        {
            const double a=std::max(directions[i].z,0.)*angles[i],b=std::max(-directions[i].z,0.)*angles[i];
            front+=leafDirections[i*2].r*a;back+=leafDirections[i*2].r*b;frontMass+=a;backMass+=b;
        }
        front/=frontMass;back/=backMass;
        Expect(back>front+.1,"Thin-leaf reverse directions reused the front world-probe stencil");
        const double leafExpected=front+.7*(std::max(front,back)-front);
        const uint32_t center=(Height/2)*Width+Width/2;
        Expect(std::abs(leafCached[center].r-leafExpected)<.02,"Thin-leaf cached reconstruction lost reverse lighting");
        Begin();Upload(DirectionalSurface,std::vector<glm::vec4>(2,glm::vec4(0,1,0,1000)));
        Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);Submit();
        const auto leafFallback=Read(Raw);
        Expect(std::abs(leafFallback[center].r-leafExpected)<.02,"Thin-leaf per-pixel world fallback reused front visibility");
        std::cout<<"SSGI_DIRECTIONAL_THIN_LEAF_GPU_PASS front="<<front<<" back="<<back
            <<" cached="<<leafCached[center].r<<" fallback="<<leafFallback[center].r<<'\n';
        // 无锚点回退显式读取 E/π；前面的同一生产 shader 参数保留完整方向参考。
        std::vector<glm::vec4> irradiance(112*112,glm::vec4(0));
        for(uint32_t slot=0;slot<256;++slot)
        {
            const uint32_t probe=residency[residency[1].x+slot].x;
            if(probe==VansGIProbeAtlasResidency::Invalid)continue;
            const float e=(layout.Positions()[probe].positionAndSpacing.z<-10.f?.8f:.1f)*glm::pi<float>();
            for(uint32_t y=0;y<7;++y)for(uint32_t x=0;x<7;++x)
                irradiance[((slot/16)*7+y)*112+(slot%16)*7+x]=glm::vec4(e,e,e,1);
        }
        Expect(normalCases==normalBeforeAngularReference,
            "Full-angular reference unexpectedly dispatched the normal-mode program");
        info.directionalReconstruction.x=1.f;std::memcpy(buffers[19].mapped,&info,sizeof(info));
        std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
        Begin();Upload(DirectionalIrradiance,irradiance);Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        const auto irradianceResult=Read(Raw);
        Expect(std::abs(irradianceResult[center].r-leafExpected)<.02,"Unsupported-pixel DDGI E/pi fallback lost leaf hemispheres or added world GI twice");
        Expect(static_cast<const uint32_t*>(buffers[23].mapped)[3]==Count,"DDGI E/pi fallback was not counted separately");
        copyBindings(reconstruct,compactReconstruct,reconstructBindings);refreshSplitBindings();verifySplit(1);
        const auto normalInsidePosition=position;
        const auto normalInsideSurface=Read(DirectionalSurface);
        for(auto& value:position)value.x+=32.f;
        Begin();Upload(Position,position);Upload(DirectionalSurface,std::vector<glm::vec4>(normalInsideSurface.size(),invalidProbe));Barrier();Submit();
        const auto outsideStats=verifyNormal();
        Expect(outsideStats[12]==Count && outsideStats[14]==Count && outsideStats[3]==0u,
            "Normal outside-world case did not retain the generic sky fallback");
        position=normalInsidePosition;
        position[0]=glm::vec4(domain.volumeMin,16.f);
        position[1]=position[0];position[1].x=std::nextafter(domain.volumeMin.x,-std::numeric_limits<float>::infinity());
        position[2]=glm::vec4(domain.volumeMin+domain.volumeSize,8.f);
        Begin();Upload(Position,position);Barrier();Submit();
        const auto edgeStats=verifyNormal();
        Expect(edgeStats[12]==Count && edgeStats[14]==Count && edgeStats[3]==Count-1u,
            "Normal world-edge case changed the inclusive E/pi bounds");
        position=normalInsidePosition;
        Begin();Upload(Position,position);Upload(DirectionalSurface,normalInsideSurface);Barrier();Submit();
        const auto unavailableSurface=Read(DirectionalSurface);
        Begin();Upload(DirectionalSurface,std::vector<glm::vec4>(unavailableSurface.size(),glm::vec4(0,0,1,10)));
        Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(0)));
        Barrier();Submit();verifySplit(1);
        Expect(std::abs(Read(Raw)[center].r-leafExpected)<.02,
            "Geometry-matched screen probes with no usable lighting did not fall back to published E/pi");
        Begin();Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(0,0,0,1)));
        Barrier();Submit();verifySplit(0);
        Expect(glm::vec3(Read(Raw)[center])==glm::vec3(0),
            "Known-black screen lighting was incorrectly replaced by world irradiance");
        Begin();Upload(PartitionCache,std::vector<glm::vec4>(64,glm::vec4(.02f,.02f,.02f,.001f)));
        Barrier();Submit();verifySplit(0);
        const auto smallCoverage=Read(Raw)[center];
        Expect(smallCoverage.a==-1089.0f && std::abs(smallCoverage.r-.02f)<.001f,
            "Positive low directional coverage rounded to missing or used the world-only fallback");
        std::vector<glm::vec4> backOnly(128,glm::vec4(0));
        for(uint32_t direction=0;direction<64;++direction)
            if(directions[direction].z<0.0)
                backOnly[2*direction]=backOnly[2*direction+1]=glm::vec4(.3f,.3f,.3f,1.f);
        Begin();Upload(DirectionalCache,backOnly);Barrier();
        dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);Submit();
        const auto backOnlyCoverage=Read(Raw)[center];
        Expect(backOnlyCoverage.a==-1089.0f && std::abs(backOnlyCoverage.r-.21f)<.002f,
            "A thin leaf lost its usable back-only lighting or certified an unknown front");
        Begin();Upload(DirectionalSurface,unavailableSurface);Barrier();Submit();
        std::cout<<"SSGI_SCREEN_LIGHT_AVAILABILITY_GPU_PASS missingUsesPublishedE=1 knownBlack=1 positiveQuantization=1 backOnly=1 split=1\n";
        Begin();Upload(DirectionalIrradiance,std::vector<glm::vec4>(112*112,glm::vec4(0)));Barrier();
        dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);Submit();
        for(const auto& value:Read(Raw))
            Expect(glm::vec3(value)==glm::vec3(0) && value.a>=-1024.0f,
                "Known-black E/pi fallback injected light or lost availability");
        verifySplit(1);
        for(uint32_t slot=0;slot<256;++slot)states[slot*3+2].x=0;
        std::memset(buffers[23].mapped,0,sizeof(DirectionalStatistics));
        Begin();Upload(DirectionalIrradiance,irradiance);Barrier();dispatch(7,reconstruct,(Width+7)/8,(Height+7)/8);
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        for(const auto& value:Read(Raw))
            Expect(glm::vec3(value)==glm::vec3(0) && value.a==-1025.0f,
                "Unpublished E/pi fallback became available light");
        Expect(static_cast<const uint32_t*>(buffers[23].mapped)[13]==Count,"Unpublished E/pi fallback lost its unknown publication state");
        verifySplit(1);
        std::cout<<"SSGI_UNSUPPORTED_IRRADIANCE_GPU_PASS leafSides=1 EdivPi=1 separateCounter=1 knownBlack=1 unpublished=1\n";
        std::cout<<"SSGI_DIRECTIONAL_WORLD_GPU_PASS fixedDirectory=1 generations=1 allScreenMiss=1 directionalL=1 knownBlack=1 unknownCoverage=1 partialRetention=1\n";
        Expect(normalCases>=10u && normalPreparedSlots==3u,
            "Normal same-input cases did not cover both prepared slots and fallback paths");
        std::cout<<"SSGI_IRRADIANCE_RECONSTRUCTION_GPU_PASS sameInputGeneric=1 allStats64B=1 zeroRegion=1 outside=1 inclusiveEdges=1 thinLeaf=1 oddExtent=1 bothPreparedSlots=1 referenceModeGeneric=1 cases="<<normalCases<<'\n';
        std::cout<<"SSGI_SPLIT_RECONSTRUCTION_GPU_PASS sameInputDirect=1 oddExtent=1 staleMaskOverwrite=1 allNoneMixed=1 invalidPixel=1 singleWriterCoverage=1 EdivPi=1 stats64B=1 cases="<<splitCases<<'\n';
        camera=savedCamera;std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
        std::cout<<"SSGI_DIRECTIONAL_GPU_PASS fullSphere64=1 constantL=1 perPixelNormals=221 oddExtent=1 gpuCounters=1 maxError="<<maximumError<<'\n';
    }
}

namespace
{
    void Fixture::VerifyHiZFootprints()
    {
        constexpr uint32_t cases=222;
        CreateBuffer(30,cases*2*sizeof(glm::vec4));CreateBuffer(31,cases*3*sizeof(glm::vec4));
        CreatePipeline(11,"../../Source/Tests/Shaders/SSGIHiZContractcomp.spv",
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},0);
        auto set=Allocate(pipelines[11].setLayout);BindImage(set,0,GatherHiZ);
        BindBuffer(set,1,30,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);BindBuffer(set,2,31,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        const auto savedCamera=camera;camera.viewMatrix=glm::mat4(1);
        camera.projectionMatrix=glm::perspective(glm::radians(60.f),float(Width)/Height,.1f,100.f);
        camera.viewProjectionMatrix=camera.projectionMatrix;std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
        auto* input=static_cast<glm::vec4*>(buffers[30].mapped);std::array<bool,cases> expected{};
        auto viewPoint=[&](glm::vec2 uv,float depth)
        {return glm::vec3((2*uv.x-1)*depth/camera.projectionMatrix[0][0],(1-2*uv.y)*depth/camera.projectionMatrix[1][1],-depth);};
        auto ray=[&](uint32_t index,glm::vec2 a,float za,glm::vec2 b,float zb)
        {
            const auto start=viewPoint(a,za),end=viewPoint(b,zb),delta=end-start;
            input[index*2]=glm::vec4(start,glm::length(delta));input[index*2+1]=glm::vec4(glm::normalize(delta),0);
        };
        for(uint32_t y=0;y<Height;++y)for(uint32_t x=0;x<Width;++x)
        {
            const uint32_t index=y*Width+x;const glm::vec2 target((float(x)+.5f)/Width,(float(y)+.5f)/Height);
            const glm::vec2 offset(target.x<.5f?.2f:-.2f,target.y<.5f?.2f:-.2f);
            ray(index,target+offset,2.f/3.f,target-offset,2.f);
            expected[index]=x==2||x==Width-1||y==2||y==Height-1;
        }
        ray(221,glm::vec2(.25f,.5f/Height),.9f,glm::vec2(.25f,.8f),2.4f);expected[221]=true;
        std::vector<float> depth(Count,100.f);
        for(uint32_t y=0;y<Height;++y)for(uint32_t x=0;x<Width;++x)
            if(x==2||x==Width-1||y==2||y==Height-1)depth[y*Width+x]=1;
        Begin();uint32_t width=Width,height=Height;
        for(uint32_t mip=0;mip<images[GatherHiZ].mipLevels;++mip)
        {
            std::vector<glm::vec4> values;for(float value:depth)values.emplace_back(value);
            Upload(GatherHiZ,values,mip);
            const uint32_t nextWidth=std::max(width/2,1u),nextHeight=std::max(height/2,1u);
            std::vector<float> next(nextWidth*nextHeight,100.f);
            // 独立生成生产 2x2 min 语义的数据；奇数边最后一行不属于高一级已存单元。
            for(uint32_t y=0;y<nextHeight;++y)for(uint32_t x=0;x<nextWidth;++x)
                for(uint32_t dy=0;dy<2;++dy)for(uint32_t dx=0;dx<2;++dx)
                    next[y*nextWidth+x]=std::min(next[y*nextWidth+x],depth[std::min(y*2+dy,height-1)*width+std::min(x*2+dx,width-1)]);
            depth=std::move(next);width=nextWidth;height=nextHeight;
        }
        Barrier();VkDescriptorSet sets[]={cameraSet,set};
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[11].pipeline);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[11].layout,0,2,sets,0,nullptr);
        vkCmdDispatch(command,(cases+63)/64,1,1);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);Submit();
        const auto* output=static_cast<const glm::vec4*>(buffers[31].mapped);uint32_t legacyMismatch=0,hits=0;
        for(uint32_t i=0;i<cases;++i)
        {
            const bool legacy=output[i*3].w>.5f,reference=output[i*3+1].w>.5f,modern=output[i*3+2].w>.5f;
            legacyMismatch+=legacy!=expected[i];hits+=expected[i];
            if(modern!=expected[i]||reference!=expected[i])
                std::cout<<"SSGI_HIZ_DIAGNOSTIC case="<<i<<" expected="<<expected[i]<<" legacy="<<legacy<<" reference="<<reference<<" modern="<<modern<<std::endl;
            Expect(reference==expected[i]&&modern==expected[i],"Hi-Z NPOT traversal disagrees with analytic plane intersection");
            if(modern)Expect(glm::length(glm::vec2(output[i*3+1])-glm::vec2(output[i*3+2]))<.0002f&&std::abs(output[i*3+2].z-1)<.001f,
                "Hi-Z hierarchy changed the first analytic intersection");
        }
        Expect(legacyMismatch>0&&hits>40,"Hi-Z fixture did not expose the previous NPOT footprint mismatch");
        camera=savedCamera;std::memcpy(buffers[0].mapped,&camera,sizeof(camera));
        std::cout<<"SSGI_HIZ_FOOTPRINT_GPU_PASS cases="<<cases<<" analyticHits="<<hits<<" legacyMismatch="<<legacyMismatch<<" hierarchyMatchesMip0=1\n";
    }

    void Fixture::VerifyAngularPartition()
    {
        constexpr uint32_t scenarios=2048,leaves=31;
        CreateBuffer(27,scenarios*16*sizeof(float));
        CreateBuffer(28,scenarios*leaves*sizeof(glm::vec4));
        CreateBuffer(29,scenarios*leaves*sizeof(glm::uvec4));
        auto scores=static_cast<float*>(buffers[27].mapped);
        for(uint32_t scenario=0;scenario<scenarios;++scenario)
            for(uint32_t root=0;root<16;++root)
                scores[scenario*16+root]=scenario%4==0?0.f:scenario%4==3?-1.f:
                    scenario%4==2&&root==0?1000.f:float(root+1);
        CreatePipeline(8,"../../Source/Tests/Shaders/SSGIPartitionContractcomp.spv",
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},0);
        auto set=Allocate(pipelines[8].setLayout);
        for(uint32_t i=0;i<3;++i)BindBuffer(set,i,27+i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        Begin();
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[8].pipeline);
        VkDescriptorSet sets[]={cameraSet,set};
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[8].layout,0,2,sets,0,nullptr);
        vkCmdDispatch(command,scenarios,1,1);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        Submit();
        const auto measure=static_cast<const glm::vec4*>(buffers[28].mapped);
        const auto record=static_cast<const glm::uvec4*>(buffers[29].mapped);
        glm::dvec3 first(0),second(0);const double sphere=4.0*glm::pi<double>();
        double directionalEnergy=0,smallSourceEnergy=0,brdfDirectionalEnergy=0,brdfSmallSourceEnergy=0;
        for(uint32_t scenario=0;scenario<scenarios;++scenario)
        {
            std::array<uint32_t,64> coverage{};std::array<bool,16> split{};
            double area=0,mass=0,linear=0,smallIntegral=0;uint32_t coarse=0,fine=0;
            for(uint32_t lane=0;lane<leaves;++lane)
            {
                const auto r=record[scenario*leaves+lane];const auto m=measure[scenario*leaves+lane];
                Expect(r.y<80 && (r.x&127u)==r.y,"Angular partition packed leaf mismatch");
                const uint32_t resolution=r.y<16?4:8,index=r.y<16?r.y:r.y-16;
                const double x=(double(index%resolution)+(double((r.x>>7)&1023)+.5)/1024)/resolution;
                const double y=2*(double(index/resolution)+(double((r.x>>17)&1023)+.5)/1024)/resolution-1;
                const double radius=std::sqrt(std::max(0.0,1-y*y));
                const glm::dvec3 expected(radius*std::cos(2*glm::pi<double>()*x),y,radius*std::sin(2*glm::pi<double>()*x));
                Expect(glm::length(glm::dvec3(m)-expected)<2e-6,"Angular partition decoded direction differs from independent oracle");
                Expect(std::abs(double(m.w)-sphere/(resolution*resolution))<1e-6,"Angular leaf solid angle is not its domain area");
                area+=m.w;first+=glm::dvec3(m)*double(m.w);second+=glm::dvec3(m)*glm::dvec3(m)*double(m.w);
                const double cosine=std::max(double(m.z),0.0),weight=cosine*m.w;
                mass+=weight;linear+=(.5+.25*m.z)*weight;smallIntegral+=(m.z>.95f?1.0:0.0)*weight;
                if(r.y<16)
                {
                    ++coarse;Expect(r.w==4,"Coarse leaf did not cover four fine cells");
                    for(uint32_t child=0;child<4;++child)++coverage[(r.y/4*2+child/2)*8+r.y%4*2+child%2];
                }
                else
                {
                    ++fine;Expect(r.w==1 && r.z==r.y-16,"Fine leaf coverage mismatch");
                    ++coverage[r.y-16];split[(index/8/2)*4+(index%8/2)]=true;
                }
            }
            Expect(coarse==11&&fine==20&&std::abs(area-sphere)<1e-5,"31 leaves lost complete sphere measure");
            if(scenario<1024u){directionalEnergy+=linear/mass;smallSourceEnergy+=smallIntegral/mass;}
            else{brdfDirectionalEnergy+=linear/mass;brdfSmallSourceEnergy+=smallIntegral/mass;}
            for(auto count:coverage)Expect(count==1,"Angular partition has a gap or overlapping leaf");
            for(uint32_t root=0;root<16;++root)
            {
                const bool expected=scenario>=1024u?root==0||root==1||root==4||root==5||root==8:
                    scenario%4==0||scenario%4==3?root<5:
                    scenario%4==2?root==0||root>=12:root>=11;
                Expect(split[root]==expected,"Angular partition did not refine the five strongest root scores");
            }
        }
        first/=sphere*scenarios;second/=sphere*scenarios;
        Expect(glm::length(first)<.005&&glm::length(second-glm::dvec3(1.0/3.0))<.005,
            "Angular stratified samples have biased sphere moments");
        directionalEnergy/=1024;smallSourceEnergy/=1024;brdfDirectionalEnergy/=1024;brdfSmallSourceEnergy/=1024;
        Expect(std::abs(directionalEnergy-2.0/3.0)<.005&&std::abs(smallSourceEnergy-.0975)<.015,
            "Partition refinement or jitter biased directional and small-source energy");
        Expect(std::abs(brdfDirectionalEnergy-2.0/3.0)<.002&&std::abs(brdfSmallSourceEnergy-.0975)<.005,
            "Black-history importance lost BRDF support or small-source energy");
        std::cout<<"SSGI_PARTITION_GPU_PASS scenarios=2048 leaves=31 coverage=64 solidAngle=4pi topFive=1 packedDirection=1 sphereMoments=1 directionalEnergy="
            <<directionalEnergy<<" smallSourceEnergy="<<smallSourceEnergy<<" blackGuideBRDFEnergy="<<brdfDirectionalEnergy<<" blackGuideSmallSource="<<brdfSmallSourceEnergy<<'\n';
    }
}

namespace
{
    void Fixture::VerifyClipmapDirectionMath()
    {
        struct Result {glm::vec4 lighting;glm::uvec4 flags;};
        CreatePipeline(18,"../../Source/Tests/Shaders/SSGIClipmapDirectionContractcomp.spv",
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},0);
        auto set=Allocate(pipelines[18].setLayout);BindBuffer(set,0,38,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        Begin();const VkDescriptorSet sets[]={cameraSet,set};
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[18].pipeline);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[18].layout,0,2,sets,0,nullptr);
        vkCmdDispatch(command,1,1,1);Barrier();Submit();
        const auto* results=static_cast<const Result*>(buffers[38].mapped);
        for(uint32_t test=0;test<16u;++test)
        {
            const bool known=test==1u||test==2u||test==3u||test==13u||test==14u;
            const auto& r=results[test];
            const glm::vec3 expected=test==2u?glm::vec3(0):test==3u?glm::vec3(2,3.5f,5):glm::vec3(2,3,4);
            Expect(glm::all(glm::lessThan(glm::abs(glm::vec3(r.lighting)-expected),glm::vec3(1e-6f))),
                "Conditional screen composition changed legal black, missing fallback or partial replacement");
            Expect(r.flags.x==uint32_t(known) && r.flags.z==uint32_t(test!=13u),
                "Direction validity accepted corrupt state or confused a tangent-frame axis change");
            const float guide=glm::uintBitsToFloat(r.flags.y);
            Expect(known?guide>=0.f:guide==-1.f,"Unknown directions were promoted to valid zero observations");
            if(test==1u)Expect(guide==0.f,"A screen miss invented a replacement lighting change");
            if(test==2u)Expect(guide>2.f,"Importance sampling ignored a valid black direction replacing bright world light");
            Expect(r.lighting.w<2e-6f,"Cached angular centers differ from independent cosine warp");
            Expect(std::abs(glm::uintBitsToFloat(r.flags.w)-.45f)<1e-6f,
                "Adaptive direction update changed the expected time response when sample probability changed");
        }
        for(uint32_t test=16u;test<20u;++test)
        {
            const auto value=results[test].lighting;
            Expect(glm::all(glm::lessThan(glm::abs(glm::vec3(value)-glm::vec3(0,0,1)),glm::vec3(1e-6f))),
                "Normal-map detail destabilized the geometric angular frame or invalid geometry lost shading support");
            Expect(std::isfinite(value.w) && value.w<.001f,
                "Angular frame selection introduced a hard normal boundary");
        }
        const glm::vec4 bright(8,4,2,1);
        const auto close=[](glm::vec4 a,glm::vec4 b,float tolerance=1e-5f){
            return glm::all(glm::lessThan(glm::abs(a-b),glm::vec4(tolerance)));
        };
        const float excess=glm::dot(glm::vec3(bright),glm::vec3(.2126f,.7152f,.0722f))-.02f;
        const auto isolated=bright*(.125f/excess);
        Expect(close(results[20].lighting,isolated) && close(results[24].lighting,isolated),
            "An isolated or invalidated observation exceeded its rise budget or lost chromaticity");
        Expect(close(results[21].lighting,glm::vec4(.08f,.12f,.05f,.75f)) &&
            close(results[22].lighting,glm::vec4(0,0,0,1)) && close(results[23].lighting,bright),
            "Normal bounce, black occlusion or established HDR lighting was clipped");
        Expect(close(results[25].lighting,bright*((.38f-.75f*.19f)/(.25f*excess))),
            "Clipmap rise bound ignored the retained fraction of the old directional contribution");
        Expect(close(results[26].lighting,bright,.005f),
            "Repeated independent HDR hits did not recover their radiance and coverage");
        std::cout<<"SSGI_CLIPMAP_OBSERVATION_PASS isolated=1 invalidation=1 normal=1 black=1 sustained=1 partial=1 recovery=1\n";
        std::cout<<"SSGI_CLIPMAP_DIRECTION_MATH_PASS knownZero=1 black=1 partial=1 missing=1 corruption=1 age=1 frameAxes=1 cosineCenters=1 geometricFrame=1 continuousSelection=1\n";
    }

    void Fixture::VerifyClipmapImportanceSampling()
    {
        struct Result { glm::vec4 estimates; glm::uvec4 metadata; };
        constexpr uint32_t frames=SSGI_IMPORTANCE_CONTRACT_FRAMES,scenarios=SSGI_IMPORTANCE_CONTRACT_SCENARIOS;
        CreateBuffer(38,sizeof(Result)*frames*scenarios);
        CreatePipeline(16,"../../Source/Tests/Shaders/SSGIImportanceSamplingContractcomp.spv",
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},0);
        auto set=Allocate(pipelines[16].setLayout);
        BindBuffer(set,0,38,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        Begin();
        const VkDescriptorSet sets[]={cameraSet,set};
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[16].pipeline);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[16].layout,0,2,sets,0,nullptr);
        vkCmdDispatch(command,frames/64u,scenarios,1);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        Submit();
        const auto* results=static_cast<const Result*>(buffers[38].mapped);
        const double expected[]={3.25,7.25,7.25,2.5,7.25,7.25,3.25,2.0/3.0};
        for(uint32_t scenario=0;scenario<scenarios;++scenario)
        {
            double sum=0,sum2=0,base=0,base2=0;
            for(uint32_t frame=0;frame<frames;++frame)
            {
                const auto& result=results[scenario*frames+frame];
                const auto m=result.metadata;const auto e=result.estimates;
                Expect(m.x==0xffffu && m.y==0u && m.z>=1u && m.w<=SSGI_CLIPMAP_MAX_STRATUM_BINS,
                    "Clipmap guide lost disjoint exhaustive nonempty hemisphere strata");
                if(!(e.z==1.0f && std::isfinite(e.x) && std::isfinite(e.y) && e.w<2e-5f))
                    std::cerr<<"Importance sample scenario="<<scenario<<" frame="<<frame
                        <<" guided="<<e.x<<" cosine="<<e.y<<" measure="<<e.z<<" angularError="<<e.w<<'\n';
                Expect(e.z==1.0f && std::isfinite(e.x) && std::isfinite(e.y) && e.w<2e-5f,
                    "Clipmap guide lost normalized measure, finite energy or its cosine-domain frame");
                sum+=e.x;sum2+=double(e.x)*e.x;base+=e.y;base2+=double(e.y)*e.y;
            }
            const double mean=sum/frames,variance=std::max(0.0,sum2/frames-mean*mean);
            const double baseMean=base/frames,baseVariance=std::max(0.0,base2/frames-baseMean*baseMean);
            Expect(std::abs(mean-expected[scenario])<.03,"Clipmap guided sampling changed the independent analytic integral");
            if(scenario==0u || scenario==6u)Expect(variance<1e-12,"Directional guide made constant fallback flicker");
            if(scenario==1u)Expect(variance<baseVariance*.05,"Directional history did not reduce small-source variance at equal ray count");
            std::cout<<"SSGI_CLIPMAP_IMPORTANCE scenario="<<scenario<<" mean="<<mean<<" expected="<<expected[scenario]
                <<" variance="<<variance<<" cosineVariance="<<baseVariance<<'\n';
        }
    }
}

bool TestSSGIGpuContract()
{
    try
    {
        validationErrors = 0;
        {
            Fixture gpu; gpu.Initialize();
            gpu.VerifyLightingResponse();
            gpu.VerifyAngularPartition();
            gpu.VerifyClipmapImportanceSampling();
            gpu.VerifyClipmapDirectionMath();
            gpu.VerifyHiZFootprints();
            gpu.VerifyGather();
            gpu.VerifyDirectionalGather();
            constexpr uint32_t center = (Height / 2) * Width + Width / 2;
            // 一个缓存块偶尔命中高亮时，历史裁剪不能将整块历史拉向当前离群样本。
            // 完整周期的输入均值已知；直接调度正式 Shader 验证长期能量，而非仅检查变平滑。
            gpu.Plane(90.0f);
            double sparseEnergy = 0.0;
            for (uint32_t frame = 0; frame < 512; ++frame)
            {
                const float value = frame % 32u == 31u ? 4.0f : 0.2f;
                gpu.raw.assign(Count, glm::vec4(value, value, value, 1.0f));
                gpu.Frame(frame);
                if (frame >= 256u)
                    sparseEnergy += gpu.Read(frame % 2 ? HistoryB : HistoryA)[center].x;
            }
            const double sparseMean = sparseEnergy / 256.0;
            std::cout << "sparse sample mean=" << sparseMean << " expected=0.31875\n";
            Expect(std::abs(sparseMean - 0.31875) < 0.015,
                "Temporal clipping amplifies sparse high-energy cache samples");
            // 真实持续高亮应保留 HDR 能量与颜色；显式灯光重置不能留下旧亮度。
            gpu.Plane(90.0f);
            const glm::vec3 bright(16.0f, 4.0f, 1.0f);
            for (uint32_t frame = 0; frame < 160; ++frame)
            {
                gpu.raw.assign(Count, glm::vec4(frame < 64 ? glm::vec3(0.2f) : bright, 1.0f));
                gpu.Frame(frame);
            }
            const glm::vec3 brightResult(gpu.Read(HistoryB)[center]);
            Expect(glm::all(glm::lessThan(glm::abs(brightResult - bright) / bright, glm::vec3(0.035f))),
                "Sustained HDR illumination lost energy or color");
            gpu.raw.assign(Count, glm::vec4(0.05f, 0.1f, 0.2f, 1.0f));
            gpu.Frame(0);
            Expect(glm::length(glm::vec3(gpu.Read(HistoryA)[center]) - glm::vec3(0.05f, 0.1f, 0.2f)) < 0.001f,
                "Lighting reset retained stale bright history");
            std::cout << "sustained HDR color and immediate lighting reset: PASS\n";
            // Alpha/confidence 独立性，以及完整 40 帧真实图像 ping-pong。
            for (float confidence : {0.0f, 0.25f, 1.0f})
            {
                gpu.Plane(3.0f);
                float maxTailError = 0;
                for (uint32_t frame = 0; frame < 40; ++frame)
                {
                    const float value = frame % 2 ? 1.4f : 0.6f;
                    gpu.raw.assign(Count, glm::vec4(value, value, value, confidence)); gpu.Frame(frame);
                    const auto result = gpu.Read(frame % 2 ? HistoryB : HistoryA);
                    Expect(std::abs(result[center].a * 255.0f - float(frame + 1)) < 0.15f, "Confidence altered temporal history length");
                    if (frame >= 20) maxTailError = std::max(maxTailError, std::abs(result[center].x - 1.0f));
                }
                Expect(maxTailError < 0.1f, "Spatially correlated GI noise did not accumulate");
                std::cout << "confidence=" << confidence << " history=40 maxTailError=" << maxTailError << '\n';
            }
            // 稳定表面的贡献纠正仅改变 blend；邻近零响应像素及历史年龄不重置。
            gpu.Plane(90.0f);
            gpu.raw.assign(Count,glm::vec4(10,10,10,.25f));
            for(uint32_t frame=0;frame<48;++frame)gpu.Frame(frame);
            gpu.raw.assign(Count,glm::vec4(1,1,1,.25f));
            gpu.raw[center-3].a=-float(1+16+15*64); // confidence 16/63，response 1。
            gpu.raw[center+3].a=-float(1+16+1*64);  // response 1/15，不是布尔硬拒绝。
            gpu.Frame(48);
            const auto corrected=gpu.Read(HistoryA);
            Expect(std::abs(corrected[center-3].x-1.0f)<.002f,"Significant measured correction retained old bright light");
            Expect(corrected[center+3].x>9.0f && corrected[center+3].x<9.5f,"Small contribution correction became a hard reset");
            for(auto i:{center-3,center,center+3})
                Expect(std::abs(corrected[i].a*255.0f-49.0f)<.15f,"Lighting correction reset valid surface history age");
            Expect(std::abs(corrected[center].x-9.505f)<.008f,"Local correction invalidated an unrelated pixel");
            gpu.raw.assign(Count,glm::vec4(1,1,1,.25f));gpu.Frame(49);
            Expect(std::abs(gpu.Read(HistoryB)[center-3].a*255.0f-50.0f)<.15f,"Stable corrected surface failed to retain accumulation");
            std::cout<<"weighted local contribution response preserves surface history: PASS\n";
            // 同一采样图案在 90/30/5/3/1 度平面上的降噪响应应一致。
            std::vector<glm::vec4> reference, referenceFiltered;
            for (float angle : {90.0f, 30.0f, 5.0f, 3.0f, 1.0f})
            {
                gpu.Plane(angle);
                for (uint32_t i = 0; i < Count; ++i) gpu.raw[i] = glm::vec4(((i % Width) / 4) % 2 ? 1.4f : 0.6f);
                gpu.Frame(0); auto result = gpu.Read(HistoryA); auto filtered = gpu.Filter(0, 2);
                if (reference.empty()) { reference = result; referenceFiltered = filtered; }
                for (uint32_t i = 0; i < Count; ++i)
                {
                    Expect(std::abs(result[i].x - reference[i].x) < 0.004f, "Temporal filter rejects a grazing coplanar neighbor");
                    Expect(std::abs(filtered[i].x - referenceFiltered[i].x) < 0.004f, "A-trous rejects a grazing coplanar neighbor");
                }
                std::cout << "coplanar angle=" << angle << " temporal=" << result[center].x << " atrous=" << filtered[center].x << '\n';
            }
            // 近距离导数很小，材质法线与几何法线不同，不能退回材质法线判共面。
            gpu.Plane(1.0f, 0.3f);
            for (uint32_t i = 0; i < Count; ++i) gpu.raw[i] = glm::vec4(((i % Width) / 4) % 2 ? 1.4f : 0.6f);
            gpu.Frame(0);
            auto close = gpu.Read(HistoryA);
            Expect(std::abs(close[center].x - reference[center].x) < 0.004f, "Submillimeter derivatives lost the geometric normal");
            // 真实深度断层和不同材质不能因斜率适应而串色，step=1/2 都验证。
            for (bool materialEdge : {false, true})
            {
                gpu.Plane(3.0f);
                for (uint32_t i = 0; i < Count; ++i)
                {
                    const bool right = i % Width >= Width / 2;
                    gpu.raw[i] = glm::vec4(right ? 8.0f : 0.0f);
                    if (right && materialEdge) gpu.material[i].z = 2;
                    if (right && !materialEdge) { gpu.position[i].x += 1.0f; }
                }
                gpu.Frame(0);
                for (uint32_t step : {1u, 2u})
                {
                    auto edge = gpu.Filter(0, step);
                    for (uint32_t i = 0; i < Count; ++i)
                        Expect(std::abs(edge[i].x - gpu.raw[i].x) < 0.01f, "Spatial filter leaks through depth/material boundary");
                }
            }
            // 用正式 Surface 输出生成历史，随后验证有方向的 jitter UV 偏移。
            gpu.Plane(90.0f); gpu.Frame(0);
            std::vector<glm::vec4> history(Count);
            for (uint32_t i = 0; i < Count; ++i) history[i] = glm::vec4(float(i % Width + 1) * 0.1f, 1, 1, 20.0f / 255.0f);
            gpu.Begin(); gpu.Upload(HistoryA, history); gpu.Submit();
            gpu.Frame(1, glm::vec2(1.0f / Width, -1.0f / Height));
            auto jitter = gpu.Read(HistoryB);
            const float expectedJitter = glm::mix(float(Width / 2 + 2) * 0.1f, 1.0f, 1.0f / 21.0f);
            Expect(std::abs(jitter[center].x - expectedJitter) < 0.003f, "Jitter history UV has incorrect sign or scale");
            Expect(std::abs(jitter[center].a * 255.0f - 21.0f) < 0.1f, "Valid jittered history was rejected");
            // 相机前进只改变 view-Z；世界表面历史仍应有效。
            for (auto& p : gpu.position) p.w += 2;
            gpu.Frame(2);
            Expect(std::abs(gpu.Read(HistoryA)[center].a * 255.0f - 22.0f) < 0.1f, "Camera depth change incorrectly resets world surface history");
            for (auto& p : gpu.position) p.z += 1;
            gpu.Frame(3);
            Expect(std::abs(gpu.Read(HistoryB)[center].a * 255.0f - 1.0f) < 0.01f, "Disoccluded surface accepted history");
            gpu.material.assign(Count, glm::vec4(0, 0, 2, 0)); gpu.Frame(4);
            Expect(std::abs(gpu.Read(HistoryA)[center].a * 255.0f - 1.0f) < 0.01f, "Changed material accepted history");
            gpu.normal.assign(Count, glm::vec4(0, 1, 0, 0)); gpu.Frame(5);
            Expect(std::abs(gpu.Read(HistoryB)[center].a * 255.0f - 1.0f) < 0.01f, "Changed normal accepted history");
            // -Y 的 oct 折叠必须使用 sign-not-zero，连续两帧应保留历史。
            gpu.normal.assign(Count, glm::vec4(0, -1, 0, 0)); gpu.Frame(0); gpu.Frame(1);
            Expect(std::abs(gpu.Read(HistoryB)[center].a * 255.0f - 2.0f) < 0.01f, "Negative-axis oct normal failed to round-trip");
            gpu.Frame(0);
            Expect(std::abs(gpu.Read(HistoryA)[center].a * 255.0f - 1.0f) < 0.01f, "Explicit history reset was ignored");
            gpu.position.assign(Count, glm::vec4(0)); gpu.normal.assign(Count, glm::vec4(0)); gpu.Frame(1);
            const auto sky = gpu.Read(HistoryB); const auto surface = gpu.Read(SurfaceB);
            for (uint32_t i = 0; i < Count; ++i) Expect(sky[i] == glm::vec4(0) && surface[i] == glm::vec4(0), "Sky history was not cleared");
            std::cout << "edges, near geometry, jitter, camera motion, disocclusion, material, normal, reset, sky: PASS\n";

            // 用 Raw 的实际缺测编码运行正式 Temporal 和 À-trous。有效零光照仍能更新历史。
            constexpr float unavailable = -1025.0f;
            gpu.Plane(90.0f); gpu.Frame(0);
            gpu.raw.assign(Count, glm::vec4(0, 0, 0, unavailable));
            for (uint32_t frame = 1; frame <= 8; ++frame)
            {
                for (auto& point : gpu.position) point.w += 0.1f;
                gpu.Frame(frame);
                const auto value = gpu.Read(frame % 2 ? HistoryB : HistoryA)[center];
                Expect(value.x == 1.0f && value.a == -float(frame),
                    "Missing GI replaced a matched surface or renewed its hold lifetime");
            }
            gpu.Frame(9);
            Expect(gpu.Read(HistoryB)[center] == glm::vec4(0) && gpu.Read(SurfaceB)[center].w != 0.0f,
                "Expired GI persisted or removed valid geometry for screen reprojection");
            gpu.Plane(90.0f); gpu.Frame(0);
            gpu.raw[center] = glm::vec4(0, 0, 0, unavailable);
            gpu.Frame(0);
            Expect(gpu.Filter(0,1)[center].x == 1.0f,
                "A missing sample darkened measured neighbors in spatial reconstruction");
            gpu.raw.assign(Count, glm::vec4(0));
            gpu.Frame(1);
            const auto knownBlack = gpu.Read(HistoryB)[center];
            Expect(knownBlack.x < 0.75f && knownBlack.a > 0.0f,
                "A measured black surface was held as unknown lighting");
            gpu.raw.assign(Count, glm::vec4(0, 0, 0, unavailable));
            for (auto& point : gpu.position) point.z += 1.0f;
            gpu.Frame(2);
            Expect(gpu.Read(HistoryA)[center] == glm::vec4(0),
                "Newly revealed surface inherited unrelated illumination during a GI gap");
            std::cout << "SSGI_MOTION_AVAILABILITY_GPU_PASS hold=8 expiry=1 knownBlack=1 disocclusion=1 spatial=1\n";

            const float nan = std::numeric_limits<float>::quiet_NaN();
            const float inf = std::numeric_limits<float>::infinity();
            gpu.Plane(90.0f);
            gpu.raw[center] = glm::vec4(nan, 1, 1, 1);
            gpu.raw[center+1] = glm::vec4(1, 1, 1, -inf);
            gpu.raw[center-1] = glm::vec4(inf, 1, 1, 1);
            gpu.Frame(0);
            for(const auto& value:gpu.Read(HistoryA))
                Expect(glm::vec3(value)==glm::vec3(1), "Nonfinite Raw GI contaminated valid lighting");
            auto damagedHistory=gpu.Read(HistoryA);
            damagedHistory[center].x=nan;
            damagedHistory[center+1].a=-inf;
            damagedHistory[center-1].z=inf;
            gpu.Begin();gpu.Upload(HistoryA,damagedHistory);gpu.Submit();
            gpu.raw.assign(Count,glm::vec4(1));
            gpu.Frame(1);
            for(const auto& value:gpu.Filter(1,1))
                Expect(glm::vec3(value)==glm::vec3(1), "Nonfinite history GI leaked into the filtered result");
            std::cout << "SSGI_NONFINITE_GPU_PASS rawNaN=1 rawInf=1 packedSignal=1 historyChannels=3\n";

            gpu.Plane(90.0f);
            gpu.Frame(0);
            const glm::vec3 measuredColor(.5f,.25f,.125f);
            std::vector<glm::vec4> sparseHistory(Count,glm::vec4(.125f,.25f,.5f,0));
            sparseHistory[center+1]=glm::vec4(measuredColor,1.0f/255.0f);
            gpu.Begin();gpu.Upload(HistoryA,sparseHistory);gpu.Submit();
            const auto firstSpatial=gpu.Filter(0,1);
            Expect(glm::vec3(firstSpatial[center])==measuredColor && firstSpatial[0]==glm::vec4(0),
                "An unavailable center contributed to the spatial numerator or generated a highlight");
            gpu.Begin();gpu.Upload(HistoryB,firstSpatial);gpu.Submit();
            for(const auto& value:gpu.Filter(1,2))
                Expect(value==glm::vec4(0) || glm::vec3(value)==measuredColor,
                    "Second A-trous pass amplified sparse valid lighting");

            gpu.normal[center+1]=glm::vec4(std::sqrt(.75f),0,.5f,0);
            gpu.Begin();gpu.Upload(ImageSlot::Normal,gpu.normal);gpu.Upload(HistoryA,sparseHistory);gpu.Submit();
            Expect(gpu.Filter(0,1)[center]==glm::vec4(0),
                "Subthreshold spatial weight left a nonzero invalid center for the next pass");
            std::cout << "SSGI_SPATIAL_SUPPORT_GPU_PASS missingNumerator=1 twoPass=1 subthreshold=1\n";

            // 通过原生 owner 上传正式参数和实际 A/B 图像，验证改灯不再清除表面或重启槽位。
            VansSSGIHistory lightingHistory;
            auto latest=[&]() { return gpu.Read(lightingHistory.WriteIndex() ? HistoryA : HistoryB); };
            gpu.Plane(90.0f); gpu.raw.assign(Count,glm::vec4(10,10,10,1));
            for(uint32_t i=0;i<48;++i) gpu.Frame(lightingHistory);
            VansGILightingChanges local;
            local.local=VansGILightingBounds{{-100,-100,-100},{-.001f,100,100}};
            lightingHistory.NotifyLighting(local,0); lightingHistory.SetProbeLightingInput(true);
            gpu.raw.assign(Count,glm::vec4(1)); gpu.Frame(lightingHistory);
            const auto localResult=latest();
            Expect(std::abs(localResult[center-3].x-1.0f)<.002f,"Local light-off retained stale irradiance");
            Expect(std::abs(localResult[center+3].x-9.64f)<.02f,"Local light change altered unrelated temporal weights");
            Expect(std::abs(localResult[center-3].a*255.0f-49.0f)<.15f &&
                std::abs(localResult[center+3].a*255.0f-49.0f)<.15f,"Light response destroyed valid history identity");

            VansGILightingChanges global; global.global=true;
            lightingHistory.Reset(); gpu.raw.assign(Count,glm::vec4(.02f,.02f,.02f,1));
            for(uint32_t i=0;i<48;++i) gpu.Frame(lightingHistory);
            lightingHistory.NotifyLighting(global,0); lightingHistory.SetProbeLightingInput(true);
            gpu.raw.assign(Count,glm::vec4(16,16,16,1)); gpu.Frame(lightingHistory);
            Expect(glm::length(glm::vec3(latest()[center])-glm::vec3(16))<.02f,"New bright lighting was held by old history");
            lightingHistory.NotifyLighting(global,0);
            gpu.raw.assign(Count,glm::vec4(0,0,0,1)); gpu.Frame(lightingHistory);
            Expect(glm::length(glm::vec3(latest()[center]))<.001f,"Light-off left a temporal afterglow");
            for(const auto color:{glm::vec3(2,0,0),glm::vec3(0,0,2)})
            {
                lightingHistory.NotifyLighting(global,0); gpu.raw.assign(Count,glm::vec4(color,1)); gpu.Frame(lightingHistory);
                Expect(glm::length(glm::vec3(latest()[center])-color)<.01f,"Chromatic change failed to respond");
            }

            // 使用正式光源分类器产生连续变化权重，而非测试直接指定 Shader 参数。
            VansRenderLightFrameData lightFrame;
            VansDirectionalLightGPU sun{}; sun.m_Color=glm::vec3(1); sun.m_Intensity=1; sun.m_Direction=glm::vec3(0,1,0);
            lightFrame.directionalLights.push_back(sun);
            VansGILightingChangeTracker lightTracker; lightTracker.Update(lightFrame);
            auto continuousChange=[&]()
            {
                lightFrame.directionalLights[0].m_Intensity+=.001f;
                const auto changed=lightTracker.Update(lightFrame);
                Expect(changed.global && changed.changeAmount>0.0f && changed.changeAmount<.125f,"Continuous light input did not produce a bounded response");
                lightingHistory.NotifyLighting(changed,0); lightingHistory.SetProbeLightingInput(true);
            };
            lightingHistory.Reset(); float continuousNoise=0.0f;
            for(uint32_t frame=0;frame<120;++frame)
            {
                continuousChange();
                const float value=frame%2u ? 1.4f:.6f;
                gpu.raw.assign(Count,glm::vec4(value,value,value,1)); gpu.Frame(lightingHistory);
                const auto valueAfter=latest()[center];
                Expect(std::abs(valueAfter.a*255.0f-float(frame+1))<.2f,"Continuous changes restarted history age");
                if(frame>=40) continuousNoise=std::max(continuousNoise,std::abs(valueAfter.x-1.0f));
            }
            Expect(continuousNoise<.12f,"Continuous lighting failed to accumulate correlated sample noise");
            lightingHistory.Reset(); float rampLag=0.0f;
            for(uint32_t frame=0;frame<140;++frame)
            {
                continuousChange();
                const float value=1.0f+.02f*float(frame);
                gpu.raw.assign(Count,glm::vec4(value,value,value,1)); gpu.Frame(lightingHistory);
                rampLag=std::max(rampLag,std::abs(latest()[center].x-value));
            }
            Expect(rampLag<.18f,"Continuous light ramp accumulated excessive temporal lag");
            lightingHistory.Reset(); double activeSparseEnergy=0.0;
            for(uint32_t frame=0;frame<512;++frame)
            {
                continuousChange();
                const float value=frame%32u==31u?4.0f:.2f;
                gpu.raw.assign(Count,glm::vec4(value,value,value,1)); gpu.Frame(lightingHistory);
                if(frame>=256) activeSparseEnergy+=latest()[center].x;
            }
            const double activeSparseMean=activeSparseEnergy/256.0;
            Expect(std::abs(activeSparseMean-.31875)<.015,"Lighting response amplified rare HDR samples");
            const auto cancelledWrite=lightingHistory.WriteIndex();
            gpu.Frame(cancelledWrite,gpu.RecordLightingHistory(lightingHistory));
            lightingHistory.ResolveRecordedFrame(false);
            gpu.raw.assign(Count,glm::vec4(.07f,.09f,.11f,1)); gpu.Frame(lightingHistory);
            Expect(glm::length(glm::vec3(latest()[center])-glm::vec3(.07f,.09f,.11f))<.001f &&
                std::abs(latest()[center].a*255.0f-1.0f)<.01f,"Untrusted submission reused a partially written history");
            std::cout<<"SSGI lighting local/static, on/off/color, continuous noise="<<continuousNoise
                <<" ramp lag="<<rampLag<<" active sparse mean="<<activeSparseMean<<" and failed submission recovery: PASS\n";
            gpu.VerifyGatherCoverage();
            // 直接核验第五行历史ABI及像素最小响应，避免只在CPU赋值而GPU未消费。
            gpu.Plane(90);
            gpu.raw.assign(Count,glm::vec4(1));gpu.Frame(0);
            gpu.Begin();gpu.Upload(HistoryA,std::vector<glm::vec4>(Count,glm::vec4(.5f,.5f,.5f,1)));gpu.Submit();
            VansSSGIHistoryParameters policy{};
            policy.screenSize=glm::vec4(Width,Height,1.f/Width,1.f/Height);policy.frameParams.x=1;
            gpu.Frame(1,policy);const float withoutPolicy=gpu.Read(HistoryB)[center].x;
            policy.temporalPolicy.x=SSGI_CLIPMAP_TEMPORAL_MIN_WEIGHT;
            gpu.Frame(1,policy);const auto withPolicy=gpu.Read(HistoryB)[center];
            Expect(std::abs(withoutPolicy-.52f)<.001f && std::abs(withPolicy.x-.55f)<.001f && withPolicy.a==1.f,
                "Clipmap temporal minimum weight was ignored or reset the accepted surface age");
            std::cout<<"SSGI_CLIPMAP_TEMPORAL_POLICY_PASS baseline="<<withoutPolicy<<" clipmap="<<withPolicy.x<<" age=255\n";
        }
        // CPU 上传路径必须在透视/正交及相机变换下提取同一 jitter。
        for (bool orthographic : {false, true})
        {
            const glm::mat4 projection = orthographic ? glm::ortho(-10.0f, 10.0f, -6.0f, 6.0f, 0.1f, 1000.0f) : glm::perspective(glm::radians(60.0f), 1.6f, 0.1f, 1000.0f);
            const glm::mat4 view = glm::lookAt(glm::vec3(3, 4, 5), glm::vec3(1, 0, -1), glm::vec3(0, 1, 0));
            const glm::vec2 offset(0.001f, -0.002f);
            const glm::vec2 extracted = ExtractTemporalJitterUV(ApplyClipSpaceJitter(projection, offset) * view, projection * view);
            Expect(glm::length(extracted - offset * glm::vec2(0.5f, -0.5f)) < 1e-6f, "CPU jitter extraction failed");
        }
        Expect(validationErrors == 0, "SSGI Vulkan validation reported errors");
        std::cout << "SSGI_GPU_CONTRACT_PASS validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "SSGI_GPU_CONTRACT_FAIL: " << error.what() << '\n'; return false;
    }
}

// Grass 与 SSGI 共用图像夹具，测试入口独立，不更改原 SSGI 用例。
bool TestGrassLightingGpuContract()
{
    try {
        {
            VansMaterialManager materials;
            VansMaterial grass; ForestTests::InitSurface(grass, "Grass");
            Expect(grass.m_Grass->m_GrassParams.indirectDiffuseStrength==1.0f,"Grass indirect default must preserve unit lighting");
            Expect(grass.m_Grass->m_GrassParams.rootAoStrength == 0.f && grass.m_Grass->m_GrassParams.rootAoFalloff == 1.f,
                "Existing grass must keep height AO disabled");
            Expect(materials.ApplyMaterialParameter(grass,"rootAoStrength",0.65f)
                && materials.ApplyMaterialParameter(grass,"rootAoFalloff",1.4f)
                && grass.m_Grass->m_GrassParams.rootAoStrength == 0.65f && grass.m_Grass->m_GrassParams.rootAoFalloff == 1.4f
                && grass.m_Grass->m_GrassParams.aoStrength == 1.f, "Grass root AO must preserve texture strength");
            Expect(!materials.ApplyMaterialParameter(grass,"rootAoStrength",-1.f)
                && !materials.ApplyMaterialParameter(grass,"rootAoFalloff",0.f)
                && grass.m_Grass->m_GrassParams.rootAoStrength == .65f && grass.m_Grass->m_GrassParams.rootAoFalloff == 1.4f,
                "Rejected grass input changed active root AO");
            Expect(materials.ApplyMaterialParameter(grass,"indirectDiffuseStrength",0.35f)
                && grass.m_Grass->m_GrassParams.indirectDiffuseStrength==0.35f
                && grass.m_Grass->m_GrassParams.transmissionStrength==0.5f
                && grass.m_Grass->m_GrassParams.normalStrength==1.0f,"Grass indirect parameter affects unrelated material controls");
            Expect(!materials.ApplyMaterialParameter(grass,"indirectDiffuseStrength",-1.0f)
                && !materials.ApplyMaterialParameter(grass,"indirectDiffuseStrength",3.0f)
                && grass.m_Grass->m_GrassParams.indirectDiffuseStrength == 0.35f,
                "Grass range validation must preserve the previous value");
            std::cout<<"Grass indirect material parameter default, runtime edit, bounds, isolation: PASS\n";
        }
        validationErrors=0;
        {
            Fixture gpu;gpu.Initialize();
            constexpr auto texture=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            gpu.CreatePipeline(2,"../../Source/Tests/Shaders/GrassLightingContractcomp.spv",
                {texture,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},4);
            auto set=gpu.Allocate(gpu.pipelines[2].setLayout);
            gpu.BindImage(set,0,ImageSlot::Normal);gpu.BindImage(set,1,Raw,true);
            gpu.camera.viewMatrix=glm::mat4(1);
            gpu.camera.projectionMatrix=glm::perspective(glm::radians(60.0f),float(Width)/Height,0.1f,100.0f);
            gpu.normal.assign(Count,glm::vec4(0,0,1,0));
            const uint32_t center=(Height/2)*Width+Width/2;
            auto dispatch=[&](uint32_t mode) {
                std::memcpy(gpu.buffers[0].mapped,&gpu.camera,sizeof(gpu.camera));
                gpu.Begin();gpu.Upload(ImageSlot::Normal,gpu.normal);gpu.Barrier();
                VkDescriptorSet sets[]={gpu.cameraSet,set};auto& p=gpu.pipelines[2];
                vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_COMPUTE,p.pipeline);
                vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_COMPUTE,p.layout,0,2,sets,0,nullptr);
                vkCmdPushConstants(gpu.command,p.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,4,&mode);
                vkCmdDispatch(gpu.command,(Width+7)/8,(Height+7)/8,1);gpu.Submit();return gpu.Read(Raw);
            };
            auto normals=dispatch(5);
            for(uint32_t x=0;x<Width;++x) {
                glm::vec3 expected(0.3f,0.4f,std::sqrt(0.75f));
                if(x%6==2) expected.x=-expected.x;
                if(x%6==3) expected.y=-expected.y;
                if(x%6==4) expected=glm::vec3(0,0,1);
                if(x%6==5) expected=-expected;
                const auto sample=normals[(Height/2)*Width+x];
                Expect(glm::length(glm::vec3(sample)-expected)<0.002f && std::abs(sample.w-1.0f)<0.002f,
                    "Grass pixel normal fails screen-handedness / mirrored-UV / backface / degenerate-UV contract");
            }
            std::cout<<"Grass normal screen flip, mirrored U/V, neutral degenerate UV, backside, unit length: PASS\n";
            for(const auto& n:dispatch(6)) Expect(std::abs(n.x)<0.002f && std::abs(n.y)<0.002f && std::abs(n.z-1.0f)<0.002f,
                "Grass normal is not perpendicular to scaled/sheared/mirrored deformation tangents");
            std::cout<<"Grass inverse-transpose nonuniform scale, shear, mirror: PASS\n";
            auto front=dispatch(1),back=dispatch(2),opaqueBack=dispatch(3),sweep=dispatch(4);
            Expect(back[center].x>0 && opaqueBack[center].x==0,"Backlight requires transmission");
            for(const auto& pixel:sweep) for(int c=0;c<4;++c) Expect(std::isfinite(pixel[c]) && pixel[c]>=0,"Grass BSDF produces invalid grazing/opposition values");
            Expect(front[center].w>0,"Grass must retain front specular reflection");
            Expect(back[center].w==0,"Backlight must not create front surface reflection");
            std::cout<<"Grass back transmission="<<back[center].x<<" front specular="<<front[center].w<<'\n';
            float maxFurnace=0,maxDifference=0;
            for(uint32_t mode:{7u,8u,9u}) for(const auto& sample:dispatch(mode))
            {
                maxFurnace=std::max(maxFurnace,sample.x);
                maxDifference=std::max(maxDifference,std::abs(sample.x-sample.y));
                Expect(std::isfinite(sample.x) && sample.x<=1.004f && sample.y<=1.001f,"Grass white furnace creates energy");
                Expect(std::abs(sample.x-sample.y)<0.004f,"Grass direct / ambient integration mismatch");
                Expect(std::abs(sample.z-sample.w)<0.004f,"Grass specular LUT differs from actual GGX integral");
            }
            for(const auto& sample:dispatch(10))
                Expect(std::isfinite(sample.x) && sample.x<0.002f && sample.y<0.002f,"Grass LUT endpoints wrap or are discontinuous");
            std::cout<<"Grass white furnace max="<<maxFurnace<<" direct/ambient difference="<<maxDifference<<" LUT endpoints: PASS\n";
        }
        Expect(validationErrors==0,"Grass Vulkan validation errors");
        std::cout<<"GRASS_LIGHTING_GPU_CONTRACT_PASS validationErrors=0\n";return true;
    } catch(const std::exception& e) {std::cerr<<"GRASS_LIGHTING_GPU_CONTRACT_FAIL: "<<e.what()<<'\n';return false;}
}

bool TestGrassWorksetGpuContract()
{
    try
    {
        validationErrors = 0;
        {
            Fixture gpu;
            gpu.Initialize();
            constexpr uint32_t capacity = 256, boneCount = 3;
            const std::vector<GrassInstanceRange> ranges{ {192, 1, 64}, {0, 65, 128} };
            const auto groups = BuildGrassWorkgroups(capacity, ranges);
            std::vector<GrassInstance> instances(capacity);
            std::vector<GrassBone> bones(capacity * boneCount);
            std::vector<glm::mat4> matrices(capacity * boneCount * 2u, glm::mat4(9.0f));
            std::vector<uint32_t> flags(capacity, 1u), indices(capacity * 2u, UINT32_MAX);
            std::array<uint32_t, 2> counts{};
            std::vector<bool> active(capacity, false), occupiedBones(capacity * boneCount, false);
            for (auto& bone : bones)
                bone = {glm::vec4(999.0f), glm::vec4(777.0f), glm::vec4(555.0f)};
            for (const auto& range : ranges)
                for (uint32_t local = 0; local < range.instanceCount; ++local)
                {
                    const auto instance = range.baseInstance + local;
                    active[instance] = true;
                    instances[instance].modelMatrix[3] = glm::vec4(float(instance) * .01f, 0, -5, 1);
                    for (uint32_t bone = 0; bone < boneCount; ++bone)
                    {
                        const auto address = range.baseInstance * boneCount + bone * range.capacity + local;
                        occupiedBones[address] = true;
                        const auto position = glm::vec3(instances[instance].modelMatrix[3]) + glm::vec3(0, .5f * bone, 0);
                        bones[address] = {glm::vec4(position, 1), glm::vec4(position, 0), glm::vec4(0, .5f, 0, 0)};
                    }
                }
            flags[3] = 0u;
            const void* payloads[] = {instances.data(), bones.data(), matrices.data(),
                flags.data(), groups.data(), counts.data(), indices.data()};
            const size_t bytes[] = {instances.size()*sizeof(GrassInstance), bones.size()*sizeof(GrassBone),
                matrices.size()*sizeof(glm::mat4), flags.size()*sizeof(uint32_t),
                groups.size()*sizeof(GrassWorkgroupGPU), sizeof(counts), indices.size()*sizeof(uint32_t)};
            for (uint32_t index = 0; index < 7; ++index)
            {
                gpu.CreateBuffer(4u + index, bytes[index]);
                std::memcpy(gpu.buffers[4u + index].mapped, payloads[index], bytes[index]);
            }
            gpu.camera.cameraPosition = glm::vec4(0);
            gpu.camera.unjitteredViewProjectionMatrix = glm::mat4(1);
            std::memcpy(gpu.buffers[0].mapped, &gpu.camera, sizeof(gpu.camera));
            constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            constexpr auto texture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            gpu.CreatePipeline(2, "GrassBoneSim/GrassBoneSimcomp.spv",
                {storage, storage, storage, storage, storage}, sizeof(GrassSimPushConstants));
            gpu.CreatePipeline(3, "GrassCull/GrassCullcomp.spv",
                {storage, storage, storage, storage, texture, texture, storage}, sizeof(GrassCullPushConstants));
            const auto simSet = gpu.Allocate(gpu.pipelines[2].setLayout);
            const auto cullSet = gpu.Allocate(gpu.pipelines[3].setLayout);
            gpu.BindBuffer(simSet, VEG_SIM_BINDING_INSTANCE_DATA, 4, storage);
            gpu.BindBuffer(simSet, VEG_SIM_BINDING_BONE_DATA, 5, storage);
            gpu.BindBuffer(simSet, VEG_SIM_BINDING_BONE_MATRICES, 6, storage);
            gpu.BindBuffer(simSet, VEG_SIM_BINDING_VISIBILITY_FLAGS, 7, storage);
            gpu.BindBuffer(simSet, VEG_SIM_BINDING_WORKGROUPS, 8, storage);
            gpu.BindBuffer(cullSet, VEG_CULL_BINDING_INSTANCE_DATA, 4, storage);
            gpu.BindBuffer(cullSet, VEG_CULL_BINDING_VISIBILITY, 7, storage);
            gpu.BindBuffer(cullSet, VEG_CULL_BINDING_VISIBLE_COUNT, 9, storage);
            gpu.BindBuffer(cullSet, VEG_CULL_BINDING_VISIBLE_INDICES, 10, storage);
            gpu.BindImage(cullSet, VEG_CULL_BINDING_HIZ, ImageSlot::Normal);
            gpu.BindBuffer(cullSet, VEG_CULL_BINDING_WORKGROUPS, 8, storage);
            const auto submitRead = [&] {
                VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(gpu.command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
                gpu.Submit();
            };
            const auto dispatch = [&](uint32_t pipeline, VkDescriptorSet set, const void* constants, uint32_t size,
                uint32_t count) {
                const auto& p = gpu.pipelines[pipeline];
                const VkDescriptorSet sets[] = {gpu.cameraSet, set};
                vkCmdBindPipeline(gpu.command, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
                vkCmdBindDescriptorSets(gpu.command, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 2, sets, 0, nullptr);
                vkCmdPushConstants(gpu.command, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, size, constants);
                vkCmdDispatch(gpu.command, count, 1, 1);
            };
            GrassSimPushConstants sim{};
            sim.deltaTime = 1.f/60; sim.stiffness = 21; sim.damping = .87f; sim.softness = .43f;
            const Vans::VansWindSample gustWind{{-.6f,0.f,.8f},2.75f,0.,.25f,4.67f,{1.,0.,-2.}};
            sim.velocityX = -.6f * 2.75f; sim.velocityZ = .8f * 2.75f;
            sim.gust = gustWind.HorizontalHarmonics(sim.deltaTime);
            sim.grassHeight = 1;
            sim.lodFullDist = .5f; sim.lodFadeDist = 1; sim.cullVisibilityEnabled = 1; sim.boneCount = boneCount;
            gpu.Begin();
            dispatch(2, simSet, &sim, sizeof(sim), static_cast<uint32_t>(groups.size()));
            submitRead();
            const auto* output = static_cast<const glm::mat4*>(gpu.buffers[6].mapped);
            for (uint32_t instance = 0; instance < capacity; ++instance)
                for (uint32_t bone = 0; bone < boneCount; ++bone)
                {
                    const auto index = instance * boneCount + bone;
                    const bool updated = active[instance] && instance != 3u;
                    Expect(output[index + capacity * boneCount] == glm::mat4(9.0f), "Grass initial history changed");
                    if (updated)
                    {
                        Expect(output[index] != glm::mat4(9.0f), "Sparse grass instance did not produce a draw matrix");
                        for (uint32_t column = 0; column < 4; ++column)
                            for (uint32_t row = 0; row < 4; ++row)
                                Expect(std::isfinite(output[index][column][row]), "Sparse grass matrix is not finite");
                    }
                    else Expect(output[index] == glm::mat4(9.0f), "Grass sim touched an inactive or culled instance");
                }
            const std::vector<glm::mat4> previous(output, output + capacity * boneCount);
            static_cast<uint32_t*>(gpu.buffers[7].mapped)[3] = 1u;
            sim.lodFullDist = 100; sim.lodFadeDist = 200;
            gpu.Begin();
            dispatch(2, simSet, &sim, sizeof(sim), static_cast<uint32_t>(groups.size()));
            submitRead();
            for (uint32_t instance = 0; instance < capacity; ++instance)
                for (uint32_t bone = 0; bone < boneCount; ++bone)
                {
                    const auto index = instance * boneCount + bone;
                    if (active[instance])
                    {
                        Expect(output[index + capacity * boneCount] == previous[index], "Grass reentry lost its last simulated motion history");
                        for (uint32_t column = 0; column < 4; ++column)
                            for (uint32_t row = 0; row < 4; ++row)
                                Expect(std::isfinite(output[index][column][row]), "Sparse Verlet update is not finite");
                    }
                    else Expect(output[index] == glm::mat4(9.0f), "Sparse Verlet update touched a pool hole");
                }
            const auto* outputBones = static_cast<const GrassBone*>(gpu.buffers[5].mapped);
            for (uint32_t address = 0; address < bones.size(); ++address)
                if (!occupiedBones[address])
                    Expect(std::memcmp(outputBones + address, bones.data() + address, sizeof(GrassBone)) == 0,
                        "Sparse Verlet update overwrote another page's reserved bone state");
            // The first dispatch froze all roots at z=-5. The second integrates one step.
            const auto air=gustWind.VelocityAt({0.f,0.f,-5.f},gustWind.timeSeconds);
            const float factor=.65f*(.7f+.3f*sim.softness)*.5f*sim.deltaTime*sim.deltaTime;
            const glm::vec3 expectedSegment=.5f*glm::normalize(glm::vec3(
                air[0]*factor, .5f-.0098f*sim.deltaTime*sim.deltaTime, air[2]*factor));
            const auto firstSegment=glm::vec3(outputBones[ranges[1].capacity].position-outputBones[0].position);
            Expect(glm::length(firstSegment-expectedSegment)<2.e-6f,
                "Grass root wind differs from weather or uses the wrong coordinate space");
            std::memset(gpu.buffers[7].mapped, 0, bytes[3]);
            GrassCullPushConstants cull{};
            cull.cullDistance = -1; cull.instanceCount = capacity; cull.subBladeCount = 2; cull.shadowEnabled = 1;
            cull.lodCount = 1;
            gpu.Begin();
            dispatch(3, cullSet, &cull, sizeof(cull), 1);
            cull.workgroupOffset = 1;
            dispatch(3, cullSet, &cull, sizeof(cull), 2);
            submitRead();
            const auto* outputCounts = static_cast<const uint32_t*>(gpu.buffers[9].mapped);
            const auto* outputIndices = static_cast<const uint32_t*>(gpu.buffers[10].mapped);
            const auto* outputFlags = static_cast<const uint32_t*>(gpu.buffers[7].mapped);
            Expect(outputCounts[0] == 132 && outputCounts[1] == 132, "Sparse cull or split dispatch produced the wrong indirect instance count");
            for (uint32_t view = 0; view < 2; ++view)
            {
                std::vector<uint32_t> visits(capacity, 0);
                for (uint32_t index = 0; index < 66; ++index)
                {
                    const auto instance = outputIndices[view * capacity + index];
                    Expect(instance < capacity, "Sparse cull wrote an invalid draw index");
                    ++visits[instance];
                }
                for (uint32_t instance = 0; instance < capacity; ++instance)
                    Expect(visits[instance] == (active[instance] ? 1u : 0u) &&
                        outputFlags[instance] == (active[instance] ? 1u : 0u),
                        "Sparse cull skipped, repeated or included a pool hole");
            }

            // Grow and relocate both pages using the production copy regions.
            // Current/history bases differ between pool owners; unchanged Verlet
            // state must survive before the next real simulation dispatch.
            constexpr uint32_t grownCapacity = 384;
            const std::vector<GrassInstanceRange> relocated{ {0, 1, 128}, {256, 65, 128} };
            const auto relocatedGroups = BuildGrassWorkgroups(grownCapacity, relocated);
            const size_t grownBytes[] = {grownCapacity*boneCount*sizeof(GrassBone),
                grownCapacity*boneCount*2u*sizeof(glm::mat4),
                grownCapacity*sizeof(GrassInstance), relocatedGroups.size()*sizeof(GrassWorkgroupGPU),
                grownCapacity*sizeof(uint32_t)};
            for (uint32_t index=0; index<5; ++index) gpu.CreateBuffer(12u+index,grownBytes[index]);
            std::vector<GrassInstance> relocatedInstances(grownCapacity);
            std::vector<glm::mat4> sentinels(grownCapacity*boneCount*2u,glm::mat4(11.0f));
            std::memcpy(gpu.buffers[13].mapped,sentinels.data(),grownBytes[1]);
            const std::vector<glm::mat4> sourceMatrices(output,output+capacity*boneCount*2u);
            const std::vector<GrassBone> sourceBones(outputBones,outputBones+capacity*boneCount);
            gpu.Begin();
            for (uint32_t page=0; page<ranges.size(); ++page)
            {
                for (uint32_t local=0;local<ranges[page].instanceCount;++local)
                    relocatedInstances[relocated[page].baseInstance+local]=instances[ranges[page].baseInstance+local];
                for (const auto& region:BuildGrassStateCopyRegions(capacity,grownCapacity,boneCount,ranges[page],relocated[page]))
                {
                    const bool boneState = region.buffer == GrassStateBuffer::Bones;
                    const uint32_t sourceSlot = boneState ? 5u : 6u;
                    const uint32_t destinationSlot = boneState ? 12u : 13u;
                    const VkDeviceSize stride = boneState ? sizeof(GrassBone) : sizeof(glm::mat4);
                    const VkBufferCopy copy{region.sourceElement*stride,region.destinationElement*stride,region.elementCount*stride};
                    vkCmdCopyBuffer(gpu.command,gpu.buffers[sourceSlot].buffer,gpu.buffers[destinationSlot].buffer,1,&copy);
                }
            }
            VkMemoryBarrier copyHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            copyHost.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;copyHost.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(gpu.command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                0,1,&copyHost,0,nullptr,0,nullptr);
            gpu.Submit();
            const auto* relocatedMatrices=static_cast<const glm::mat4*>(gpu.buffers[13].mapped);
            const auto* relocatedBones=static_cast<const GrassBone*>(gpu.buffers[12].mapped);
            for (uint32_t page=0;page<ranges.size();++page)
            {
                const auto& from=ranges[page];const auto& to=relocated[page];
                for (uint32_t bone=0;bone<boneCount;++bone)
                    Expect(std::memcmp(relocatedBones+to.baseInstance*boneCount+bone*to.capacity,
                        sourceBones.data()+from.baseInstance*boneCount+bone*from.capacity,
                        from.instanceCount*sizeof(GrassBone))==0,
                        "Grass pool replacement reset persistent Verlet state");
                for (uint32_t local=0;local<from.instanceCount;++local)
                {
                    const uint32_t oldInstance=from.baseInstance+local,newInstance=to.baseInstance+local;
                    for (uint32_t history=0;history<2;++history)
                        for (uint32_t bone=0;bone<boneCount;++bone)
                            Expect(relocatedMatrices[(history*grownCapacity+newInstance)*boneCount+bone]==
                                sourceMatrices[(history*capacity+oldInstance)*boneCount+bone],
                                "Grass pool growth or relocation lost current/history matrices");
                }
            }
            std::memcpy(gpu.buffers[14].mapped,relocatedInstances.data(),grownBytes[2]);
            std::memcpy(gpu.buffers[15].mapped,relocatedGroups.data(),grownBytes[3]);
            std::fill_n(static_cast<uint32_t*>(gpu.buffers[16].mapped),grownCapacity,1u);
            gpu.BindBuffer(simSet,VEG_SIM_BINDING_INSTANCE_DATA,14,storage);
            gpu.BindBuffer(simSet,VEG_SIM_BINDING_BONE_DATA,12,storage);
            gpu.BindBuffer(simSet,VEG_SIM_BINDING_BONE_MATRICES,13,storage);
            gpu.BindBuffer(simSet,VEG_SIM_BINDING_VISIBILITY_FLAGS,16,storage);
            gpu.BindBuffer(simSet,VEG_SIM_BINDING_WORKGROUPS,15,storage);
            gpu.Begin();
            dispatch(2,simSet,&sim,sizeof(sim),static_cast<uint32_t>(relocatedGroups.size()));
            submitRead();
            for (uint32_t page=0;page<ranges.size();++page)
                for (uint32_t local=0;local<ranges[page].instanceCount;++local)
                    for (uint32_t bone=0;bone<boneCount;++bone)
                        Expect(relocatedMatrices[(grownCapacity+relocated[page].baseInstance+local)*boneCount+bone]==
                            sourceMatrices[(ranges[page].baseInstance+local)*boneCount+bone],
                            "Simulation after pool replacement reset motion history");
            Expect(relocatedMatrices[128u*boneCount]==glm::mat4(11.0f),
                "Simulation after pool replacement touched a capacity hole");

            // Update only the larger page in the same physical arena. Verify
            // every untouched byte, including neighbouring bone planes and
            // both current/history matrix blocks, against the previous state.
            const auto pageUpload=BuildGrassPageUploadLayout(grownCapacity,boneCount,relocated[1]);
            Expect(pageUpload.byteCount==65u*(sizeof(GrassInstance)+boneCount*(sizeof(GrassBone)+2u*sizeof(glm::mat4))),
                "Grass local staging included the whole pool or reserved page holes");
            std::vector<uint8_t> payload(static_cast<size_t>(pageUpload.byteCount),0);
            std::vector<GrassInstance> edited(65);
            std::vector<GrassBone> editedBones(65u*boneCount);
            std::vector<glm::mat4> resetMatrices(65u*boneCount*2u,glm::mat4(1));
            for (uint32_t local=0;local<65;++local)
            {
                edited[local]=relocatedInstances[256u+local];
                edited[local].randomSeed+=7u;
                for (uint32_t bone=0;bone<boneCount;++bone)
                    editedBones[bone*65u+local]=relocatedBones[256u*boneCount+bone*128u+local];
            }
            std::memcpy(payload.data(),edited.data(),edited.size()*sizeof(GrassInstance));
            std::memcpy(payload.data()+pageUpload.boneOffset,editedBones.data(),editedBones.size()*sizeof(GrassBone));
            std::memcpy(payload.data()+pageUpload.matrixOffset,resetMatrices.data(),resetMatrices.size()*sizeof(glm::mat4));
            std::memcpy(gpu.buffers[2].mapped,payload.data(),payload.size());
            const auto destinationSlot=[](GrassStateBuffer buffer) {
                return buffer==GrassStateBuffer::Bones?12u:buffer==GrassStateBuffer::Matrices?13u:14u;
            };
            std::array<std::vector<uint8_t>,3> expected;
            for (uint32_t slot=12;slot<15;++slot)
            {
                const auto* begin=static_cast<const uint8_t*>(gpu.buffers[slot].mapped);
                expected[slot-12].assign(begin,begin+gpu.buffers[slot].size);
            }
            gpu.Begin();
            for (const auto& region:pageUpload.regions)
            {
                const auto slot=destinationSlot(region.buffer);
                Expect(region.sourceOffset+region.byteCount<=payload.size() &&
                    region.destinationOffset+region.byteCount<=expected[slot-12].size(),
                    "Grass local upload exceeded its staging or destination buffer");
                std::memcpy(expected[slot-12].data()+region.destinationOffset,
                    payload.data()+region.sourceOffset,static_cast<size_t>(region.byteCount));
                const VkBufferCopy copy{region.sourceOffset,region.destinationOffset,region.byteCount};
                vkCmdCopyBuffer(gpu.command,gpu.buffers[2].buffer,gpu.buffers[slot].buffer,1,&copy);
            }
            vkCmdPipelineBarrier(gpu.command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                0,1,&copyHost,0,nullptr,0,nullptr);
            gpu.Submit();
            for (uint32_t slot=12;slot<15;++slot)
                Expect(std::memcmp(gpu.buffers[slot].mapped,expected[slot-12].data(),expected[slot-12].size())==0,
                    "Grass local update corrupted an unchanged page, reserved bone plane or history block");
            gpu.Begin();
            dispatch(2,simSet,&sim,sizeof(sim),static_cast<uint32_t>(relocatedGroups.size()));
            submitRead();
            for (uint32_t local=0;local<65;++local)
                for (uint32_t bone=0;bone<boneCount;++bone)
                    Expect(relocatedMatrices[(grownCapacity+256u+local)*boneCount+bone]==glm::mat4(1),
                        "Grass simulation after local upload used another page's motion history");
        }
        Expect(validationErrors == 0, "Grass workset Vulkan validation errors");
        std::cout << "GRASS_WORKSET_GPU_CONTRACT_PASS sparsePages=2 tailThreads=1 reentry=1 splitDispatch=1 poolGrowth=1 statePreservation=1 localPageUpload=1 validationErrors=0\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "GRASS_WORKSET_GPU_CONTRACT_FAIL: " << error.what() << '\n';
        return false;
    }
}
