#include "TransparencyContractTests.h"
#include "MeshGeometryGpuContractTests.h"
#define VK_NO_PROTOTYPES
#include "../Graphics/Vulkan/VansVKFunctions.h"
#include "../EngineCore/RenderCore/TransparencyCore/VansTransparencyCaptureResources.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKBuffer.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDrawInstanceArena.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKMemoryAllocator.h"
#include "../EngineCore/RenderCore/VulkanCore/VansVKSceneColorSnapshots.h"

#include <cstring>
#include <cmath>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <glm/gtc/packing.hpp>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include "../EngineCore/RenderCore/VansCameraFrameData.h"
#include "../EngineCore/ParticleCore/VansParticleInstanceData.h"
#include "../EngineCore/RenderCore/GeometryCore/VansPolylineMeshBuilder.h"
#include "../EngineCore/RenderCore/GeometryCore/VansRasterBounds.h"
#include "../EngineCore/RenderCore/VansDrawSubmission.h"
#include "../EngineCore/RuntimeCore/VansFramePhase.h"

namespace
{
using namespace VansGraphics;
constexpr std::uint32_t SortGroupsPerTile =
    VANS_TRANSPARENCY_TILE_SIZE * VANS_TRANSPARENCY_TILE_SIZE / VANS_TRANSPARENCY_SORT_GROUP_SIZE;
void Check(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}
struct Command
{
    VansVKDevice& device;
    VansVKCommandBuffer value;
    explicit Command(VansVKDevice& backend) : device(backend)
    {
        CommandBufferCreateParams params{VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        Check(value.CreateVulkanCommandBuffer(device, device.GetGraphicsQueueFamilyIndex(), params), "Capture command allocation failed");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(device.GetLogicDevice(), &fence, nullptr, &value.m_CommandBufferFinishSubmitFence) == VK_SUCCESS,
            "Capture fence allocation failed");
    }
    ~Command()
    {
        device.WaitForDevice();
        if (value.m_CommandBufferFinishSubmitFence)
            vkDestroyFence(device.GetLogicDevice(), value.m_CommandBufferFinishSubmitFence, nullptr);
        value.DestroyVulkanCommandBuffer(device.GetLogicDevice());
    }
};
struct Readback
{
    VkDevice& device;
    VansVKBuffer value;
    explicit Readback(VkDevice& native) : device(native) {}
    ~Readback() { value.DestroyVulkanBuffer(device); }
};

void TestSharedSceneColorSnapshots(VansVKDevice& device)
{
    struct Images
    {
        VkDevice& device;std::array<VansVKImage,4> values;
        ~Images(){for(auto& image:values)image.DestroyVulkanImage(device);}
    } images{device.GetLogicDevice()};
    for(unsigned i=0;i<images.values.size();++i)
        Check(images.values[i].CreateVulkanImage(device.GetLogicDevice(),{5u,3u,1u},VK_FORMAT_R16G16B16A16_SFLOAT,
            i==0u?1u:3u,1u,VK_IMAGE_TYPE_2D,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE),"Snapshot test image allocation failed");
    constexpr VkDeviceSize bytesPerTarget=(15u+2u+1u)*8u;
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(),bytesPerTarget*3u+64u,VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.value.PersistentMap(),"Snapshot readback allocation failed");
    std::memset(readback.value.GetMappedPtr(),0xa5,bytesPerTarget*3u+64u);readback.value.FlushMappedRange(0,bytesPerTarget*3u+64u);
    Command command(device);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Snapshot command begin failed");
    auto& source=images.values[0];const auto native=command.value.GetVKCommandBuffer();
    const auto fill=[&](VkClearColorValue value)
    {
        VkImageMemoryBarrier ready{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        ready.srcAccessMask=source.GetImageLayout()==VK_IMAGE_LAYOUT_UNDEFINED?0u:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        ready.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.oldLayout=source.GetImageLayout();ready.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ready.image=source.GetImage();
        ready.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0u,1u,0u,1u};
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{ready});
        vkCmdClearColorImage(native,source.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&value,1u,&ready.subresourceRange);
        source.SetTrackedImageLayout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    };
    VansVKSceneColorSnapshots snapshots;
    snapshots.BeginFrame();
    fill({{3.0f,2.0f,0.5f,1.0f}});
    snapshots.Record(VansSceneColorSnapshotStage::ViewBackground,source,images.values[1],command.value);
    fill({{7.0f,0.25f,4.0f,1.0f}});
    snapshots.Record(VansSceneColorSnapshotStage::ViewBackground,source,images.values[1],command.value);
    snapshots.Record(VansSceneColorSnapshotStage::RawSurfaceRadiance,source,images.values[2],command.value);
    snapshots.Record(VansSceneColorSnapshotStage::BeforeIndependentSurface,source,images.values[3],command.value);
    bool rejected=false;
    try {snapshots.Record(VansSceneColorSnapshotStage::ViewBackground,source,images.values[2],command.value);}
    catch(const std::logic_error&){rejected=true;}
    Check(rejected,"A published color stage accepted a different target");
    VansFrameSubmitNode access;
    snapshots.AppendRawSurfaceUse(access);
    snapshots.AppendViewBackgroundUse(access);
    Check(access.resources.size() == 2 &&
        access.resources[0].physical.image == images.values[2].GetImage() &&
        access.resources[1].physical.image == images.values[1].GetImage(),
        "The frame graph did not receive the published snapshot identities");
    snapshots.BeginFrame();
    access.resources.clear();
    snapshots.AppendRawSurfaceUse(access);
    snapshots.AppendViewBackgroundUse(access);
    Check(access.resources.empty(), "A new frame reused the previous snapshot publication");
    for(unsigned target=1u;target<4u;++target)
    {
        auto& image=images.values[target];VkImageMemoryBarrier copy{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        copy.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT;copy.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        copy.oldLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;copy.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        copy.srcQueueFamilyIndex=copy.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;copy.image=image.GetImage();
        copy.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0u,3u,0u,1u};
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{copy});
        VkDeviceSize offset=(target-1u)*bytesPerTarget;
        for(unsigned mip=0u;mip<3u;++mip)
        {
            VkBufferImageCopy region{};region.bufferOffset=offset;region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip,0u,1u};
            region.imageExtent={std::max(1u,5u>>mip),std::max(1u,3u>>mip),1u};
            vkCmdCopyImageToBuffer(native,image.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.value.GetNativeBuffer(),1u,&region);
            offset+=region.imageExtent.width*region.imageExtent.height*8u;
        }
        image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
        {native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Snapshot submit failed");
    readback.value.InvalidateMappedRange(0,bytesPerTarget*3u+64u);
    const auto* words=static_cast<const uint32_t*>(readback.value.GetMappedPtr());
    for(unsigned target=0u;target<3u;++target)for(unsigned pixel=0u;pixel<18u;++pixel)
    {
        const auto rg=glm::unpackHalf2x16(words[target*36u+pixel*2u]);const auto ba=glm::unpackHalf2x16(words[target*36u+pixel*2u+1u]);
        Check(rg==(target==0u?glm::vec2(3,2):glm::vec2(7,.25f)) && ba==(target==0u?glm::vec2(.5f,1):glm::vec2(4,1)),
            "Snapshot content was recopied, shared across different stages, or lost a mip");
    }
    const auto* bytes=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    for(auto i=bytesPerTarget*3u;i<bytesPerTarget*3u+64u;++i)Check(bytes[i]==0xa5,"Snapshot readback overrun");
    std::cout<<"SCENE_COLOR_SNAPSHOT_NATIVE_PASS stages=3 repeatedConsumers=2 mips=3 changedTargetRejected=1 oddExtent=5x3 frameGraph=actual reset=pass\n";
}

struct alignas(16) RasterPush
{
    VansTransparencyCaptureParamsGPU frame;
    glm::vec4 material;
    float depth;
    std::uint32_t token, kindAndFlags = 0;
    float blendCoefficient = 1.0f;
};
static_assert(sizeof(RasterPush) == 128);
struct RasterSurface { float depth; std::uint32_t token; glm::vec4 material; std::uint32_t kindAndFlags = 0; float blendCoefficient = 1.0f; };
struct Raster
{
    VansVKDevice& backend;
    VkDevice& device;
    VkImage depth{}; VkDeviceMemory depthMemory{}; VkImageView depthView{};
    VkRenderPass pass{}; VkFramebuffer framebuffer{};
    VkDescriptorSetLayout setLayout{}; VkDescriptorPool pool{}; VkDescriptorSet set{};
    VkPipelineLayout layout{}; VkPipeline graphics{}, allocate{}, scan{}, sort{}, resolve{}, prepareMeasuredWindow{};
    VansVKBuffer resolvedOutput;
    std::array<VkShaderModule, 7> modules{};
    std::uint32_t width, height;
    VansTransparencyCaptureResources* capture = nullptr;
    std::uint32_t frameSlot = 0;
    VkRect2D captureScissor{};
    explicit Raster(VansVKDevice& engine) : backend(engine), device(engine.GetLogicDevice()), width(0), height(0) {}
    void Initialize(VansTransparencyCaptureResources& resources, std::uint32_t slot, VkDeviceSize resolveBytes = 0,
        const char* resolveProgram = "TransparencyPeelContractcomp.spv",
        const char* vertexProgram = "TransparencyRasterContractvert.spv",
        const char* fragmentProgram = "TransparencyRasterContractfrag.spv")
    {
        auto& engine = backend;
        capture = &resources; frameSlot = slot;
        const auto params = *resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK);
        width = params.width; height = params.height;
        captureScissor = {{0, 0}, {width, height}};
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D; image.format = VK_FORMAT_D32_SFLOAT;
        image.extent = {width, height, 1}; image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Check(vkCreateImage(device, &image, nullptr, &depth) == VK_SUCCESS, "Capture test depth image creation failed");
        VkMemoryRequirements required; vkGetImageMemoryRequirements(device, depth, &required);
        VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(engine.GetPhysicalDevice(), &memory);
        std::uint32_t type = 0;
        while (type < memory.memoryTypeCount && (!(required.memoryTypeBits & (1u << type)) ||
            !(memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) ++type;
        Check(type < memory.memoryTypeCount, "Capture test depth memory type unavailable");
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = required.size; allocation.memoryTypeIndex = type;
        Check(vkAllocateMemory(device, &allocation, nullptr, &depthMemory) == VK_SUCCESS &&
            vkBindImageMemory(device, depth, depthMemory, 0) == VK_SUCCESS, "Capture test depth memory failed");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = depth; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        Check(vkCreateImageView(device, &view, nullptr, &depthView) == VK_SUCCESS, "Capture test depth view failed");
        VkAttachmentDescription attachment{};
        attachment.format = image.format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference depthReference{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{}; subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depthReference;
        std::array<VkSubpassDependency, 2> dependencies{};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL; dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        dependencies[1].srcSubpass = 0; dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = dependencies[0].dstStageMask; dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        VkRenderPassCreateInfo renderPass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        renderPass.attachmentCount = 1; renderPass.pAttachments = &attachment;
        renderPass.subpassCount = 1; renderPass.pSubpasses = &subpass;
        renderPass.dependencyCount = 2; renderPass.pDependencies = dependencies.data();
        Check(vkCreateRenderPass(device, &renderPass, nullptr, &pass) == VK_SUCCESS, "Capture test render pass failed");
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = pass; fb.attachmentCount = 1; fb.pAttachments = &depthView;
        fb.width = width; fb.height = height; fb.layers = 1;
        Check(vkCreateFramebuffer(device, &fb, nullptr, &framebuffer) == VK_SUCCESS, "Capture test framebuffer failed");
        constexpr std::array<std::uint32_t, 6> bindings{VANS_TRANSPARENCY_BINDING_FRONT_KEYS,
            VANS_TRANSPARENCY_BINDING_RECORDS, VANS_TRANSPARENCY_BINDING_METADATA, VANS_TRANSPARENCY_BINDING_PARAMETERS, VANS_TRANSPARENCY_RAIN_BINDING_PARAMETERS, VANS_TRANSPARENCY_BINDING_MEASUREMENT};
        constexpr auto outputBindingIndex = bindings.size();
        std::vector<VkDescriptorSetLayoutBinding> declarations(bindings.size() + (resolveBytes ? 1u : 0u));
        for (std::size_t i = 0; i < bindings.size(); ++i)
            declarations[i] = {bindings[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT |
                    (bindings[i]==VANS_TRANSPARENCY_BINDING_RECORDS ? VK_SHADER_STAGE_VERTEX_BIT : 0u), nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        if (resolveBytes) declarations[outputBindingIndex] = {0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u,
            VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        setInfo.bindingCount = static_cast<std::uint32_t>(declarations.size()); setInfo.pBindings = declarations.data();
        Check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout) == VK_SUCCESS, "Capture test descriptor layout failed");
        VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(RasterPush)};
        VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayout.setLayoutCount = 1; pipelineLayout.pSetLayouts = &setLayout;
        pipelineLayout.pushConstantRangeCount = 1; pipelineLayout.pPushConstantRanges = &push;
        Check(vkCreatePipelineLayout(device, &pipelineLayout, nullptr, &layout) == VK_SUCCESS, "Capture test pipeline layout failed");
        VkDescriptorPoolSize descriptorCount{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(declarations.size())};
        VkDescriptorPoolCreateInfo descriptorPool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptorPool.maxSets = 1; descriptorPool.poolSizeCount = 1; descriptorPool.pPoolSizes = &descriptorCount;
        Check(vkCreateDescriptorPool(device, &descriptorPool, nullptr, &pool) == VK_SUCCESS, "Capture test descriptor pool failed");
        VkDescriptorSetAllocateInfo allocateSet{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocateSet.descriptorPool = pool; allocateSet.descriptorSetCount = 1; allocateSet.pSetLayouts = &setLayout;
        Check(vkAllocateDescriptorSets(device, &allocateSet, &set) == VK_SUCCESS, "Capture test descriptor allocation failed");
        constexpr std::array<VansTransparencyCaptureBuffer, bindings.size()> roles{VansTransparencyCaptureBuffer::Keys,
            VansTransparencyCaptureBuffer::Records, VansTransparencyCaptureBuffer::Metadata, VansTransparencyCaptureBuffer::Metadata,
            VansTransparencyCaptureBuffer::Metadata, VansTransparencyCaptureBuffer::Metadata};
        std::array<VkDescriptorBufferInfo, bindings.size() + 1u> bufferInfo{}; std::vector<VkWriteDescriptorSet> writes(declarations.size());
        for (std::size_t i = 0; i < roles.size(); ++i)
        {
            const auto* buffer = resources.GetBuffer(slot, roles[i]);
            if (bindings[i] == VANS_TRANSPARENCY_BINDING_MEASUREMENT && resources.GetMeasurementBuffer())
                buffer = resources.GetMeasurementBuffer();
            bufferInfo[i] = {buffer->GetNativeBuffer(), 0, buffer->GetBufferSize()};
            if (bindings[i] == VANS_TRANSPARENCY_BINDING_PARAMETERS) bufferInfo[i].range = sizeof(VansTransparencyCaptureParamsGPU);
            if(bindings[i]==VANS_TRANSPARENCY_RAIN_BINDING_PARAMETERS)
            {bufferInfo[i].offset=resources.GetLayout()->rainParametersOffsetWords*4u;bufferInfo[i].range=VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS*4u;}
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = set; writes[i].dstBinding = bindings[i];
            writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[i].pBufferInfo = &bufferInfo[i];
        }
        if (resolveBytes)
        {
            Check(resolvedOutput.CreatVulkanBuffer(device, resolveBytes, VK_FORMAT_UNDEFINED,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT), "Peel result allocation failed");
            bufferInfo[outputBindingIndex] = {resolvedOutput.GetNativeBuffer(), 0u, resolveBytes};
            writes[outputBindingIndex] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[outputBindingIndex].dstSet = set; writes[outputBindingIndex].dstBinding = 0u;
            writes[outputBindingIndex].descriptorCount = 1u; writes[outputBindingIndex].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[outputBindingIndex].pBufferInfo = &bufferInfo[outputBindingIndex];
        }
        vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        const auto root = std::filesystem::current_path();
        modules[0] = LoadShader(root / "Source/Tests/Shaders" / vertexProgram);
        modules[1] = LoadShader(root / "Source/Tests/Shaders" / fragmentProgram);
        modules[2] = LoadShader(root / "EngineAssets/Shaders/Transparency/TransparencyAllocatecomp.spv");
        modules[3] = LoadShader(root / "EngineAssets/Shaders/Transparency/TransparencyScancomp.spv");
        modules[4] = LoadShader(root / "EngineAssets/Shaders/Transparency/TransparencySortcomp.spv");
        VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        compute.layout = layout; compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; compute.stage.module = modules[2]; compute.stage.pName = "main";
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &allocate) == VK_SUCCESS,
            "Capture page allocation pipeline failed");
        compute.stage.module = modules[3];
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &scan) == VK_SUCCESS,
            "Capture prefix allocation pipeline failed");
        compute.stage.module = modules[4];
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &sort) == VK_SUCCESS,
            "Capture protected sort pipeline failed");
        if (resources.GetMeasurementBuffer())
        {
            modules[6] = LoadShader(root / "EngineAssets/Shaders/Transparency/TransparencyPrepareMeasuredWindowcomp.spv");
            compute.stage.module = modules[6];
            Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &prepareMeasuredWindow) == VK_SUCCESS,
                "Measured capture window pipeline failed");
        }
        if (resolveBytes)
        {
            modules[5] = LoadShader(root / "Source/Tests/Shaders" / resolveProgram);
            compute.stage.module = modules[5];
            Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &resolve) == VK_SUCCESS,
                "Peel shared resolve pipeline failed");
        }
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        for (std::size_t i = 0; i < 2; ++i)
        {
            stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[i].module = modules[i]; stages[i].pName = "main";
        }
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depthTest{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthTest.depthTestEnable = VK_TRUE; depthTest.depthWriteEnable = VK_FALSE; depthTest.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        const VkDynamicState dynamicValues[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = dynamicValues;
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount = 2; pipeline.pStages = stages.data(); pipeline.pVertexInputState = &vertex;
        pipeline.pInputAssemblyState = &assembly; pipeline.pViewportState = &viewport; pipeline.pRasterizationState = &raster;
        pipeline.pMultisampleState = &samples; pipeline.pDepthStencilState = &depthTest; pipeline.pColorBlendState = &blend;
        pipeline.pDynamicState = &dynamic; pipeline.layout = layout; pipeline.renderPass = pass;
        Check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &graphics) == VK_SUCCESS,
            "Capture raster pipeline failed");
    }
    ~Raster()
    {
        backend.WaitForDevice();
        if (graphics) vkDestroyPipeline(device, graphics, nullptr);
        if (allocate) vkDestroyPipeline(device, allocate, nullptr);
        if (scan) vkDestroyPipeline(device, scan, nullptr);
        if (sort) vkDestroyPipeline(device, sort, nullptr);
        if (resolve) vkDestroyPipeline(device, resolve, nullptr);
        if (prepareMeasuredWindow) vkDestroyPipeline(device, prepareMeasuredWindow, nullptr);
        resolvedOutput.DestroyVulkanBuffer(device);
        for (auto module : modules) if (module) vkDestroyShaderModule(device, module, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (pass) vkDestroyRenderPass(device, pass, nullptr);
        if (depthView) vkDestroyImageView(device, depthView, nullptr);
        if (depth) vkDestroyImage(device, depth, nullptr);
        if (depthMemory) vkFreeMemory(device, depthMemory, nullptr);
    }
    VkShaderModule LoadShader(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        Check(file.good(), "Capture raster shader missing: " + path.string());
        const auto size = static_cast<std::size_t>(file.tellg());
        Check(size && size % 4 == 0, "Capture raster shader malformed");
        std::vector<std::uint32_t> words(size / 4); file.seekg(0);
        file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size));
        Check(file.good(), "Capture raster shader read failed");
        VkShaderModuleCreateInfo create{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; create.codeSize = size; create.pCode = words.data();
        VkShaderModule result{}; Check(vkCreateShaderModule(device, &create, nullptr, &result) == VK_SUCCESS, "Capture raster shader module failed");
        return result;
    }
    void Barrier(VansVKCommandBuffer& command)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {barrier}, {}, {});
    }
    void Draw(VansVKCommandBuffer& command, VansTransparencyCaptureParamsGPU frame,
        const std::vector<RasterSurface>& surfaces)
    {
        if(frame.mode!=VANS_TRANSPARENCY_MODE_MEASURE_RECORDS)
            Check(capture->RecordParameters(frameSlot, frame.mode, frame.rank, command, frame.peelIndex, frame.peelCount), "Capture pass parameter update failed");
        VkClearValue clear{}; clear.depthStencil.depth = 0.625f;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; begin.renderPass = pass; begin.framebuffer = framebuffer;
        begin.renderArea.extent = {width, height}; begin.clearValueCount = 1; begin.pClearValues = &clear;
        const auto native = command.GetVKCommandBuffer();
        vkCmdBeginRenderPass(native, &begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(native, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics);
        vkCmdBindDescriptorSets(native, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        VkViewport viewport{0, 0, float(width), float(height), 0, 1};
        vkCmdSetViewport(native, 0, 1, &viewport); vkCmdSetScissor(native, 0, 1, &captureScissor);
        for (std::size_t index = 0; index < surfaces.size(); ++index)
        {
            const auto& surface = surfaces[(index + frame.mode + frame.rank) % surfaces.size()];
            const RasterPush push{frame, surface.material, surface.depth, surface.token, surface.kindAndFlags, surface.blendCoefficient};
            vkCmdPushConstants(native, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
                0, sizeof(push), &push);
            vkCmdDraw(native, 3, 1, 0, 0);
        }
        vkCmdEndRenderPass(native); Barrier(command);
    }
    void Dispatch(VansVKCommandBuffer& command, VkPipeline pipeline, const void* parameters,
        std::uint32_t parameterBytes, std::uint32_t groups, std::uint32_t rowWidth = 65535u)
    {
        const auto native = command.GetVKCommandBuffer();
        vkCmdBindPipeline(native, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(native, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(native, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
            0, parameterBytes, parameters);
        const auto x = std::min(groups, rowWidth);
        vkCmdDispatch(native, x, (groups + x - 1u) / x, 1);
        Barrier(command);
    }
    void AllocateMarked(VansVKCommandBuffer& command, const VkRect2D* region=nullptr)
    {
        const auto& value=region ? *region : captureScissor;
        const std::array<std::uint32_t,4> bounds{static_cast<std::uint32_t>(value.offset.x),
            static_cast<std::uint32_t>(value.offset.y),value.extent.width,value.extent.height};
        Dispatch(command,allocate,bounds.data(),sizeof(bounds),1u);
    }
    void AllocateProtected(VansVKCommandBuffer& command, const VansTransparencyCaptureResources& resources,
        std::uint32_t rowWidth = 65535u)
    {
        const auto plan = resources.GetProtectedScanPlan();
        Check(plan.has_value(), "Capture prefix plan unavailable");
        for (std::uint32_t i = 0; i < plan->passCount; ++i)
            Dispatch(command, scan, &plan->passes[i].parameters, sizeof(VansTransparencyScanParamsGPU), plan->passes[i].groupCount, rowWidth);
    }
};

void TestSparseWindowPages(VansVKDevice& backend)
{
    auto& device=backend.GetLogicDevice();std::string error;
    constexpr std::uint32_t width=35u,height=35u,poison=0x5a5a5a5au;
    const auto bytes=VkDeviceSize(width)*height*sizeof(glm::uvec4);
    VansTransparencyCaptureResources resources;
    Check(resources.ConfigureAtIdle(backend,{width,height,3u,7u,2u,8u<<20u,false,{0u,0u,true}},error),error);
    Raster raster(backend);raster.Initialize(resources,0u,bytes,"TransparencyPageContractcomp.spv");
    Readback readback(device);
    Check(readback.value.CreatVulkanBuffer(device,bytes+16u,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.value.PersistentMap(),
        "Sparse page readback allocation failed");
    const auto frame=*resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
    VansTransparencyWindowPages counts;counts.pages.assign(9u,VANS_TRANSPARENCY_EMPTY_KEY);counts.activeTiles={0u,2u,8u};
    for(std::uint32_t page=0u;page<counts.activeTiles.size();++page)counts.pages[counts.activeTiles[page]]=page;
    const std::array<VansTransparencyCaptureWindow,2> windows{{{0u,0u,width,height},{7u,3u,28u,32u}}};
#ifdef _DEBUG
    struct PhaseRestore { VansFramePhase saved=g_CurrentFramePhase;~PhaseRestore(){g_CurrentFramePhase=saved;} } phase;
    VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);
#endif
    for(const auto& window:windows)
    {
        Command command(backend);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Sparse page command begin failed");
        const auto native=command.value.GetVKCommandBuffer();
        VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};before.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        before.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{before});
        for(const auto role:{VansTransparencyCaptureBuffer::Keys,VansTransparencyCaptureBuffer::Records,VansTransparencyCaptureBuffer::Metadata})
        {
            const auto* buffer=resources.GetBuffer(0u,role);vkCmdFillBuffer(native,buffer->GetNativeBuffer(),0u,buffer->GetBufferSize(),poison);
        }
        vkCmdFillBuffer(native,raster.resolvedOutput.GetNativeBuffer(),0u,bytes,0xffffffffu);
        Check(resources.RecordHairLightingParameters(0u,window,command.value) &&
            resources.RecordWindowPages(0u,counts,command.value,error),error);
        auto invalid=counts;invalid.pages[1u]=0u;
        Check(!resources.RecordWindowPages(0u,invalid,command.value,error),"Unpublished page alias was accepted");
        const VansTransparencyResolveParamsGPU region{window.x,window.y,window.width,window.height,0u,0u,0u,0u};
        const auto columns=(window.width+7u)/8u,rows=(window.height+7u)/8u;
        raster.Dispatch(command.value,raster.resolve,&region,sizeof(region),columns*rows,columns);
        VkMemoryBarrier copyReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};copyReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        copyReady.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{copyReady});
        VkBufferCopy output{0u,0u,bytes};vkCmdCopyBuffer(native,raster.resolvedOutput.GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&output);
        const std::array<std::pair<const VansVKBuffer*,std::uint64_t>,4> preserved{{
            {resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Keys),0u},
            {resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Records),0u},
            {resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata),std::uint64_t(frame.protectedCountOffset)*4u},
            {resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata),resources.GetLayout()->mediaStatusOffsetWords*4u}}};
        for(std::size_t i=0u;i<preserved.size();++i)
        {
            const VkBufferCopy copy{preserved[i].second,bytes+i*4u,4u};
            vkCmdCopyBuffer(native,preserved[i].first->GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&copy);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host});
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,
            {native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Sparse page submit failed");
        const auto* actual=static_cast<const glm::uvec4*>(readback.value.GetMappedPtr());
        for(std::uint32_t y=0u;y<height;++y)for(std::uint32_t x=0u;x<width;++x)
        {
            const auto page=counts.pages[(y/16u)*3u+x/16u];
            const bool covered=page!=VANS_TRANSPARENCY_EMPTY_KEY && x>=window.x && y>=window.y && x-window.x<window.width && y-window.y<window.height;
            const auto expected=covered ? glm::uvec4(page*256u+(y%16u)*16u+x%16u,x,y,1u) : glm::uvec4(0xffffffffu);
            Check(actual[y*width+x]==expected,"Sparse prefix pixel address differs from independent tile oracle");
        }
        const auto* tail=reinterpret_cast<const std::uint32_t*>(static_cast<const unsigned char*>(readback.value.GetMappedPtr())+bytes);
        for(unsigned i=0u;i<4u;++i)Check(tail[i]==poison,"Publishing window pages changed frozen capture/count/media state");
    }
    std::cout<<"TRANSPARENCY_SPARSE_MEDIA_PAGES_GPU_PASS windows=2 nonaligned=1 edge=35x35 sparseRectangleExceedsPool=1 oracle=independentTiles preservedKeysRecordsCountsStatus=1 badAliasRejected=1\n";
}

constexpr std::uint32_t CaptureRecordPoison = 0x7fc00000u;
void PoisonCaptureRecords(VansTransparencyCaptureResources& resources, std::uint32_t slot, VansVKCommandBuffer& command)
{
    const auto* records=resources.GetBuffer(slot,VansTransparencyCaptureBuffer::Records);
    Check(records!=nullptr,"Poison record pool missing");
    vkCmdFillBuffer(command.GetVKCommandBuffer(),records->GetNativeBuffer(),0u,records->GetBufferSize(),CaptureRecordPoison);
}

void TestDrawArenaCapacity(VansVKDevice& backend)
{
    auto& device=backend.GetLogicDevice();
    VansVKDrawInstanceArena arena;
    Check(!arena.CanUpload(1u),"Uninitialized arena accepted optional expansion");
    Check(arena.Initialize(device,32u),"Capacity boundary arena allocation failed");
    struct Release { VansVKDrawInstanceArena& arena;VkDevice device;~Release(){arena.Destroy(device);} } release{arena,device};
    std::vector<VansDrawInstanceDataGPU> prefix(31u);
    prefix.front().passUser0=17;prefix.back().passUser0=43;
    for(std::uint32_t slot=0u;slot<2u;++slot)
    {
        arena.BeginFrame(slot);
        Check(arena.CanUpload(32u) && !arena.CanUpload(33u),"Frame segment capacity changed");
        const auto base=arena.Upload(prefix);
        Check(base==slot*32u && arena.CanUpload(1u) && !arena.CanUpload(2u),"Optional segmentation can exhaust original draw capacity");
        std::vector<VansDrawInstanceDataGPU> original(1u);original[0].passUser0=101;
        const auto last=arena.Upload(original);
        Check(last==slot*32u+31u && !arena.CanUpload(1u),"Original draw lost its reserved acceptance at capacity boundary");
        const auto* records=static_cast<const VansDrawInstanceDataGPU*>(arena.GetBuffer().GetMappedPtr());
        Check(records[base].passUser0==17 && records[base+30u].passUser0==43 && records[last].passUser0==101,
            "Capacity preflight changed previous or final instance payload");
        const auto full=std::numeric_limits<std::size_t>::max();
        Check(!arena.CanUpload(full),"Capacity preflight wrapped its count");
    }
    std::cout<<"TRANSPARENCY_DRAW_ARENA_CAPACITY_PASS slots=2 originalAtBoundary=1 payloads=1 overflowRejected=1\n";
}

void TestIndexedPrimitiveRanges(VansVKDevice& backend)
{
    auto& device=backend.GetLogicDevice();
    constexpr std::uint32_t triangles=4097u,firstToken=123u,indexPrefix=6u;
    constexpr auto bytes=VkDeviceSize(firstToken+triangles+3u)*sizeof(std::uint32_t);
    VansTransparencyCaptureResources resources;std::string error;
    Check(resources.ConfigureAtIdle(backend,{64u,32u,8u,10000u,1u,8u<<20u},error),error);
    Raster raster(backend);raster.Initialize(resources,0u,bytes,"TransparencyPeelContractcomp.spv",
        "TransparencyDrawRangevert.spv","TransparencyDrawRangefrag.spv");
    std::vector<glm::vec4> positions;
    std::vector<std::uint32_t> indices(indexPrefix,0u);
    for(std::uint32_t i=0u;i<triangles;++i)
    {
        const auto x=-.7f+float(i%5u)*.25f,y=-.6f+float(i%3u)*.5f,size=.025f*float(1u+i%7u);
        positions.insert(positions.end(),{{x,y,.25f,1.f},{x+size,y,.25f,1.f},{x,y+size,.25f,1.f}});
        indices.insert(indices.end(),{i*3u+1u,i*3u+2u,i*3u});
    }
    Readback upload(device),indexBuffer(device),readback(device);
    Check(upload.value.CreatVulkanBuffer(device,positions.size()*sizeof(glm::vec4),VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        upload.value.PersistentMap(),"Range vertex staging allocation failed");
    Check(indexBuffer.value.CreatVulkanBuffer(device,indices.size()*sizeof(std::uint32_t),VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        indexBuffer.value.PersistentMap(),"Range index allocation failed");
    Check(readback.value.CreatVulkanBuffer(device,bytes,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.value.PersistentMap(),"Range readback allocation failed");
    std::memcpy(upload.value.GetMappedPtr(),positions.data(),positions.size()*sizeof(glm::vec4));
    std::memcpy(indexBuffer.value.GetMappedPtr(),indices.data(),indices.size()*sizeof(std::uint32_t));
    const auto* records=resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Records);
    Check(records && records->GetBufferSize()>=upload.value.GetBufferSize(),"Range input exceeds its actual GPU storage");
#ifdef _DEBUG
    struct PhaseRestore { VansFramePhase saved=g_CurrentFramePhase;~PhaseRestore(){g_CurrentFramePhase=saved;} } phase;
    VANS_SET_FRAME_PHASE(VansFramePhase::GPURecord);
#endif
    std::vector<std::uint32_t> reference;
    for(unsigned mode=0u;mode<4u;++mode)
    {
        VansDrawSubmissionList submission;
        for(std::uint32_t offset=0u;offset<triangles;)
        {
            const auto count=mode ? std::min(256u,triangles-offset) : triangles;
            VansDrawPacket packet;packet.pipeline=raster.graphics;packet.pipelineLayout=raster.layout;packet.descriptorSets={raster.set};
            packet.geometry.vertexBuffer=upload.value.GetNativeBuffer();packet.geometry.indexBuffer=indexBuffer.value.GetNativeBuffer();
            packet.geometry.indexCount=count*3u;packet.geometry.firstIndex=indexPrefix+(mode==3u ? 0u : offset*3u);
            submission.batches.push_back({submission.packets.size(),firstToken+(mode==2u ? 0u : offset),1u});
            submission.packets.push_back(std::move(packet));offset+=count;
        }
        std::mt19937 random(0x57D3u);std::shuffle(submission.batches.begin(),submission.batches.end(),random);
        Command command(backend);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Range command begin failed");
        auto native=command.value.GetVKCommandBuffer();
        VkMemoryBarrier previous{VK_STRUCTURE_TYPE_MEMORY_BARRIER};previous.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;previous.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{previous});
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;host.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_INDEX_READ_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,{host});
        VkBufferCopy copy{0u,0u,upload.value.GetBufferSize()};vkCmdCopyBuffer(native,upload.value.GetNativeBuffer(),records->GetNativeBuffer(),1u,&copy);
        vkCmdFillBuffer(native,raster.resolvedOutput.GetNativeBuffer(),0u,bytes,0u);
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{ready});
        VkClearValue clear{};clear.depthStencil.depth=1.f;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=raster.pass;begin.framebuffer=raster.framebuffer;begin.renderArea.extent={64u,32u};begin.clearValueCount=1u;begin.pClearValues=&clear;
        vkCmdBeginRenderPass(native,&begin,VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{0.f,32.f,64.f,-32.f,0.f,1.f};const VkRect2D scissor{{0,0},{64u,32u}};
        vkCmdSetViewport(native,0u,1u,&viewport);vkCmdSetScissor(native,0u,1u,&scissor);
        VansDrawSubmission::Record(command.value,submission,0u,submission.batches.size());
        vkCmdEndRenderPass(native);
        VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};visible.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{visible});
        copy.size=bytes;vkCmdCopyBuffer(native,raster.resolvedOutput.GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&copy);
        visible.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{visible});
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Range submit failed");
        const auto* counts=static_cast<const std::uint32_t*>(readback.value.GetMappedPtr());
        std::vector<std::uint32_t> actual(counts,counts+bytes/sizeof(std::uint32_t));
        if(!mode)
        {
            reference=std::move(actual);
            Check(std::count_if(reference.begin(),reference.end(),[](auto count){return count>0u;})>2000u,
                "Indexed range identity oracle has no visible source geometry");
        }
        else Check((actual==reference)==(mode==1u),"Indexed ranges changed original fragments/tokens or missed a deliberate firstIndex/token defect");
    }
    std::cout<<"TRANSPARENCY_INDEXED_RANGES_GPU_PASS triangles=4097 fullVsChunked=1 shuffled=1 indexPrefix=6 wrongTokenRejected=1 wrongIndexRejected=1 drawSubmission=1\n";
}

void TestRaster(VansVKDevice& device, std::uint32_t pageCapacity, bool empty, std::uint32_t protectedCapacity = 4096u,
    std::uint32_t layerCount = 0u, const VansTransparencyCaptureWindow* window = nullptr, std::uint32_t orderSeed = 0u,
    std::int32_t captureDelta = 0, const VkRect2D* allocationRegion = nullptr)
{
    VansTransparencyCaptureResources resources;
    const VansTransparencyCaptureRequest request{17, 17, pageCapacity, protectedCapacity, 2, 32u << 20u};
    std::string error; Check(resources.ConfigureAtIdle(device, request, error), error);
    const auto frame = *resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK);
    Raster raster(device); raster.Initialize(resources, 0);
    if (window) raster.captureScissor = {{static_cast<std::int32_t>(window->x), static_cast<std::int32_t>(window->y)},
        {window->width, window->height}};
    std::vector<RasterSurface> surfaces;
    const float depths[]{0.125f, 0.25f, 0.25f, std::nextafter(0.25f, 1.0f), 0.5f, 0.75f, 0.9f, 0.375f, 0.0625f, 0.5625f, 0.625f};
    if (!empty) for (std::uint32_t i = 0; i < 11; ++i)
        surfaces.push_back({depths[i], i + 1, {float(i + 1) * 0.1f, 0.2f + float(i) * 0.03f, 0.8f,
            i == 8 ? 0.0f : 0.1f + float(i % 5) * 0.07f}});
    if (layerCount)
    {
        surfaces.clear();
        for (std::uint32_t i = 0; i < layerCount; ++i)
            surfaces.push_back({float((i * 13u) % 33u) * 0.015625f, i + 1u,
                {0.25f, float(i % 17u) * 0.03125f, 0.75f, 0.125f}});
    }
    if (orderSeed)
    {
        for (auto& surface : surfaces) surface.token ^= 0x80000000u;
        std::mt19937 order(orderSeed); std::shuffle(surfaces.begin(),surfaces.end(),order);
    }
    std::array<VkDeviceSize, 3> offsets{}; VkDeviceSize used = 0;
    for (std::size_t role = 0; role < offsets.size(); ++role)
    {
        used = (used + 15u) & ~VkDeviceSize(15u); offsets[role] = used;
        used += resources.GetBuffer(0, static_cast<VansTransparencyCaptureBuffer>(role))->GetBufferSize();
    }
    const VkDeviceSize depthOffset = (used + 15u) & ~VkDeviceSize(15u);
    const VkDeviceSize copiedBytes = depthOffset + 17u * 17u * sizeof(float);
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(), copiedBytes + 64u, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.value.PersistentMap(), "Raster capture readback allocation failed");
    std::memset(readback.value.GetMappedPtr(), 0xa5, static_cast<std::size_t>(copiedBytes + 64u));
    readback.value.FlushMappedRange(0, copiedBytes + 64u);
    Command command(device); Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Raster capture begin failed");
    PoisonCaptureRecords(resources,0u,command.value);
    Check(resources.RecordClear(0, command.value), "Raster capture clear failed");
    raster.Draw(command.value, frame, surfaces);
    const auto native = command.value.GetVKCommandBuffer();
    raster.AllocateMarked(command.value,allocationRegion);
    raster.Draw(command.value, *resources.GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS), surfaces);
    raster.AllocateProtected(command.value, resources);
    auto captured = surfaces;
    if (captureDelta < 0) captured.pop_back();
    if (captureDelta > 0) { auto extra=surfaces.front(); extra.token=0xffffff00u; captured.push_back(extra); }
    raster.Draw(command.value, *resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE), captured);
    raster.Dispatch(command.value, raster.sort, &frame, sizeof(frame), frame.activeTileCapacity * SortGroupsPerTile, 3u);
    std::vector<VkBufferMemoryBarrier> barriers;
    for (std::size_t role = 0; role < offsets.size(); ++role)
    {
        const auto* source = resources.GetBuffer(0, static_cast<VansTransparencyCaptureBuffer>(role));
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = source->GetNativeBuffer(); barrier.size = source->GetBufferSize(); barriers.push_back(barrier);
    }
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, {}, barriers, {});
    for (std::size_t role = 0; role < offsets.size(); ++role)
    {
        const auto* source = resources.GetBuffer(0, static_cast<VansTransparencyCaptureBuffer>(role));
        const VkBufferCopy copy{0, offsets[role], source->GetBufferSize()};
        vkCmdCopyBuffer(native, source->GetNativeBuffer(), readback.value.GetNativeBuffer(), 1, &copy);
    }
    VkImageMemoryBarrier depthReady{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    depthReady.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT; depthReady.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    depthReady.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; depthReady.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    depthReady.srcQueueFamilyIndex = depthReady.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    depthReady.image = raster.depth; depthReady.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {depthReady});
    VkBufferImageCopy depthCopy{}; depthCopy.bufferOffset = depthOffset;
    depthCopy.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}; depthCopy.imageExtent = {17, 17, 1};
    vkCmdCopyImageToBuffer(native, raster.depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.value.GetNativeBuffer(), 1, &depthCopy);
    VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; readable.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; readable.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {readable}, {}, {});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
        {native}, {}, {}, command.value.m_CommandBufferFinishSubmitFence), "Raster capture submit failed");
    readback.value.InvalidateMappedRange(0, copiedBytes + 64u);
    const auto* raw = static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    const auto* metadata = reinterpret_cast<const std::uint32_t*>(raw + offsets[0]);
    const auto* keys = reinterpret_cast<const VansTransparencyDepthKey*>(raw + offsets[1]);
    const auto* records = reinterpret_cast<const VansTransparencySurfaceRecordGPU*>(raw + offsets[2]);
    std::array<std::uint32_t,sizeof(VansTransparencySurfaceRecordGPU)/sizeof(std::uint32_t)> poison;
    poison.fill(CaptureRecordPoison);
    const auto lastParameters = *resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
    Check(std::memcmp(metadata, &lastParameters, sizeof(lastParameters)) == 0, "GPU pass parameter header did not retain its last ordered update");
    if (allocationRegion)
    {
        Check(metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS]!=0u &&
            metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_WRITES]==0u,
            "Invalid allocation window was not rejected before publication");
        for (std::size_t i=0u;i<resources.GetLayout()->keyBytes/sizeof(VansTransparencyDepthKey);++i)
            Check(keys[i]==VansTransparencyDepthKey{} && std::memcmp(&records[i],poison.data(),sizeof(records[i]))==0,
                "Rejected allocation window published a partial record");
        const auto* depth=reinterpret_cast<const float*>(raw+depthOffset);
        for (unsigned index=0u;index<17u*17u;++index) Check(depth[index]==0.625f,"Rejected allocation window modified opaque depth");
        for (auto index=copiedBytes;index<copiedBytes+64u;++index) Check(raw[index]==0xa5,"Rejected allocation window overran readback bounds");
        std::cout << "TRANSPARENCY_ALLOCATION_WINDOW_REJECT_GPU_PASS records=0 poisonPreserved=1\n";
        return;
    }
    if (captureDelta)
    {
        Check(metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS]!=0u &&
            metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS]==0u,
            "Count/Capture mismatch was not rejected as a capture error");
        const auto capacity=resources.GetLayout()->keyBytes/sizeof(VansTransparencyDepthKey);
        for (auto index=capacity-16u;index<capacity;++index)
            Check(keys[index]==VansTransparencyDepthKey{} && std::memcmp(&records[index],poison.data(),sizeof(records[index]))==0,
                "Count/Capture mismatch wrote into unused tail capacity");
        const auto* depth=reinterpret_cast<const float*>(raw+depthOffset);
        for (unsigned index=0u;index<17u*17u;++index) Check(depth[index]==0.625f,"Rejected capture modified opaque depth");
        for (auto index=copiedBytes;index<copiedBytes+64u;++index) Check(raw[index]==0xa5,"Rejected capture overran readback bounds");
        std::cout << "TRANSPARENCY_CAPTURE_COUNT_MISMATCH_GPU_PASS delta=" << captureDelta <<
            " captureError=1 unusedTail=1 opaqueDepthPreserved=1\n";
        return;
    }
    std::array<std::uint32_t, 4> expectedPages;
    expectedPages.fill(VANS_TRANSPARENCY_EMPTY_KEY);
    if (!empty) for (std::uint32_t y = 0; y < 17u; ++y) for (std::uint32_t x = 0; x < 17u; ++x)
    {
        if (window && (x < window->x || y < window->y || x-window->x >= window->width || y-window->y >= window->height)) continue;
        if (std::any_of(surfaces.begin(), surfaces.end(), [&](const auto& surface)
            { return surface.depth <= 0.625f && surface.material.a > 0 && (x+y+surface.token)%5u != 0u; }))
            expectedPages[(y/16u)*2u+x/16u] = 0u;
    }
    std::uint32_t markedPages = 0;
    for (auto& page : expectedPages) if (page != VANS_TRANSPARENCY_EMPTY_KEY)
    {
        page = markedPages < pageCapacity ? markedPages : VANS_TRANSPARENCY_OVERFLOW_PAGE;
        ++markedPages;
    }
    const auto allocatedPages = std::min(markedPages, pageCapacity);
    Check(metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ACTIVE_PAGES] == allocatedPages &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_OVERFLOW_PAGES] == markedPages-allocatedPages &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS] == 0u &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS] == 0u, "Raster sparse allocation/statistics differ");
    const auto keyCount = static_cast<std::size_t>(resources.GetLayout()->keyBytes / sizeof(VansTransparencyDepthKey));
    std::vector<bool> written(keyCount, false); std::uint32_t expectedWrites = 0;
    const auto pixelCount = frame.frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    std::vector<std::vector<RasterSurface>> reference(pixelCount);
    for (std::uint32_t tile = 0; tile < 4; ++tile)
        Check(metadata[VANS_TRANSPARENCY_METADATA_HEADER_WORDS + tile] == expectedPages[tile], "Page assignment depended on draw/arrival order");
    for (std::uint32_t y = 0; y < 17; ++y) for (std::uint32_t x = 0; x < 17; ++x)
    {
        const auto tile = (y / 16u) * 2u + x / 16u;
        if (window && (x < window->x || y < window->y || x-window->x >= window->width || y-window->y >= window->height)) continue;
        if (empty || expectedPages[tile] >= pageCapacity) continue;
        auto& visible = reference[expectedPages[tile] * 256u + (y % 16u) * 16u + x % 16u];
        for (const auto& surface : surfaces)
            if (surface.depth <= 0.625f && surface.material.a > 0 && (x + y + surface.token) % 5u != 0u) visible.push_back(surface);
        std::sort(visible.begin(), visible.end(), [](const auto& a, const auto& b)
            { return *VansMakeTransparencyDepthKey(a.depth, a.token) < *VansMakeTransparencyDepthKey(b.depth, b.token); });
    }
    const auto validateRecord = [&](std::uint32_t index, const RasterSurface& surface)
    {
            const auto& record = records[index];
            const auto expectedKey = *VansMakeTransparencyDepthKey(surface.depth, surface.token);
            Check(keys[index] == expectedKey && record.orderedDepth == expectedKey.orderedDepth &&
                record.stableToken == surface.token && record.payloadIndex == surface.token, "Raster selected key and payload were torn or misordered");
            const auto rg = glm::unpackHalf2x16(record.radianceRG); const auto ba = glm::unpackHalf2x16(record.radianceBAndCoverage);
            const auto tr = glm::unpackHalf2x16(record.transmittanceRG); const auto tb = glm::unpackHalf2x16(record.transmittanceBAndBlendAlpha);
            const glm::vec4 expected = surface.material * glm::vec4(glm::vec3(surface.material.a), 1.0f);
            Check(glm::all(glm::lessThanEqual(glm::abs(glm::vec4(rg, ba) - expected), glm::vec4(0.0005f))) &&
                std::abs(tr.x - (1.0f - surface.material.a)) < 0.0005f &&
                std::abs(tb.y - surface.material.a) < 0.0005f &&
                std::abs(tr.y - tr.x) < 0.0005f && std::abs(tb.x - tr.x) < 0.0005f,
                "Raster C/T/coverage packing differs from the selected surface");
            written[index] = true; ++expectedWrites;
    };
    std::uint32_t requiredProtected = 0, storedProtected = 0, overflowPixels = 0;
    for (std::uint32_t pixel = 0; pixel < pixelCount; ++pixel)
    {
        const auto& visible = reference[pixel];
        const auto count = visible.size() > VANS_TRANSPARENCY_FRONT_LAYER_COUNT
            ? static_cast<std::uint32_t>(visible.size()) - VANS_TRANSPARENCY_FRONT_LAYER_COUNT : 0u;
        Check(metadata[frame.protectedCountOffset + pixel] == count &&
            metadata[frame.protectedCountOffset + pixelCount + pixel] ==
                (pixel < allocatedPages * 256u ? requiredProtected : 0u) &&
            metadata[frame.protectedCountOffset + 2u*pixelCount + pixel] == count,
            "Protected per-pixel count, prefix, or capture cursor differs from the CPU reference");
        if (count > protectedCapacity || requiredProtected > protectedCapacity - count)
        {
            if (count) ++overflowPixels;
        }
        else
        {
            for (std::uint32_t rank = 0; rank < VANS_TRANSPARENCY_FRONT_LAYER_COUNT && rank < visible.size(); ++rank)
                validateRecord(pixel * VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank,visible[rank]);
            for (std::uint32_t rank = 0; rank < count; ++rank)
            {
                validateRecord(frame.frontKeyCapacity + requiredProtected + rank,visible[VANS_TRANSPARENCY_FRONT_LAYER_COUNT + rank]);
                ++storedProtected;
            }
        }
        requiredProtected += count;
    }
    for (std::size_t i = 0; i < keyCount; ++i) if (!written[i])
        Check(keys[i] == VansTransparencyDepthKey{} && std::memcmp(&records[i], poison.data(), sizeof(records[i])) == 0,
            "Raster wrote unused pixel padding or protected capacity");
    Check(metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_WRITES] == expectedWrites,
        "Raster capture wrote a selected record more than once or missed one");
    Check(metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_REQUIRED] == requiredProtected &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_STORED] == storedProtected &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_OVERFLOW_PIXELS] == overflowPixels,
        "Protected capacity silently dropped or partially admitted a pixel");
    const auto* depthValues = reinterpret_cast<const float*>(raw + depthOffset);
    for (std::uint32_t i = 0; i < 17u * 17u; ++i) Check(depthValues[i] == 0.625f, "Transparent capture modified opaque depth");
    for (auto i = copiedBytes; i < copiedBytes + 64u; ++i) Check(raw[i] == 0xa5, "Raster capture overran readback bounds");
    std::cout << "TRANSPARENCY_RASTER_CAPTURE_GPU_PASS capacity=" << pageCapacity << " empty=" << empty
        << " records=" << expectedWrites << " protectedRequired=" << requiredProtected << " protectedStored=" << storedProtected
        << " protectedOverflowPixels=" << overflowPixels << " overflowTiles=" << markedPages-allocatedPages << " opaqueDepthPreserved=1\n";
    if (window) Check(overflowPixels == 0u && markedPages == allocatedPages, "Bounded capture batch lost a protected layer or tile");
}

void TestRasterBatches(VansVKDevice& device)
{
    std::string error;
    const auto windows = VansBuildTransparencyCaptureWindows(17u, 17u, 1u, 1024u, 21u, 256u, error);
    Check(windows.has_value() && windows->size() > 4u, error);
    for (const auto& window : *windows) TestRaster(device, 1u, false, 1024u, 21u, &window);
    std::cout << "TRANSPARENCY_SPATIAL_BATCH_GPU_PASS batches=" << windows->size() << " layers=21 pageCapacity=1 protectedCapacity=1024\n";
}

struct alignas(16) PeelPixelResult
{
    glm::vec4 color;
    glm::uvec4 flags;
    glm::uvec4 tokens;
};
static_assert(sizeof(PeelPixelResult) == 48);

void TestPeeling(VansVKDevice& device, VansTransparencyCaptureResources& resources,
    std::uint32_t layers, std::uint32_t width, std::uint32_t height, std::uint64_t budget,
    const std::vector<float>* hairTaus=nullptr)
{
    const auto pages = ((width+15u)/16u)*((height+15u)/16u);
    const auto peels = (layers+2u)/3u;
    const VansTransparencyCaptureRequest request{width, height, pages, 0u, 2u, budget, true};
    std::string error;
    Check(resources.ConfigureAtIdle(device, request, error), error);
    const auto frame = *resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK);
    const VkDeviceSize outputBytes = VkDeviceSize(peels)*width*height*sizeof(PeelPixelResult);
    Raster raster(device); raster.Initialize(resources, 0u, outputBytes);
    std::vector<RasterSurface> surfaces;
    const float coefficients[]{1.0f, 0.0f, 0.5f, -1.0f};
    for (std::uint32_t i=0u; i<layers; ++i)
    {
        if(hairTaus)
        {
            surfaces.push_back({0.05f+0.01f*float(i),i+1u,{0.03f,0.01f,0.02f,1.0f},VANS_TRANSPARENCY_KIND_HAIR,(*hairTaus)[i]});
            continue;
        }
        const auto k = coefficients[i%4u];
        const auto flags = k == 1.0f ? 0u : VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND | VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY;
        surfaces.push_back({i && i%13u == 0u ? 0.75f : float((i*13u)%33u)*0.015625f,
            i+1u == layers ? UINT32_MAX-1u : i,
            {k < 0.0f ? -0.25f : 0.25f, float(i%17u)*0.03125f, 0.75f, i && i%17u == 0u ? 0.0f : 0.02f}, flags, k});
    }
    const auto metadataBytes = resources.GetBuffer(0u, VansTransparencyCaptureBuffer::Metadata)->GetBufferSize();
    const auto copiedBytes = outputBytes+metadataBytes;
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(), copiedBytes+64u, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.value.PersistentMap(), "Peeling readback allocation failed");
    std::memset(readback.value.GetMappedPtr(), 0xa5, static_cast<std::size_t>(copiedBytes+64u));
    readback.value.FlushMappedRange(0u, copiedBytes+64u);
    Command command(device);
    Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Peel command begin failed");
    PoisonCaptureRecords(resources,0u,command.value);
    Check(resources.RecordClear(0u, command.value), "Peel initial clear failed");
    raster.Draw(command.value, frame, surfaces);
    raster.AllocateMarked(command.value);
    for (std::uint32_t peel=0u; peel<peels; ++peel)
    {
        if (peel) Check(resources.RecordClearSelectionKeys(0u, command.value), "Peel cursor reset failed");
        for (std::uint32_t rank=0u; rank<3u; ++rank)
        {
            raster.Draw(command.value, *resources.GetParameters(VANS_TRANSPARENCY_MODE_SELECT_DEPTH, rank, peel, peels), surfaces);
            raster.Draw(command.value, *resources.GetParameters(VANS_TRANSPARENCY_MODE_SELECT_TOKEN, rank, peel, peels), surfaces);
        }
        raster.Draw(command.value, *resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE, 0u, peel, peels), surfaces);
        const auto native = command.value.GetVKCommandBuffer();
        vkCmdBindPipeline(native, VK_PIPELINE_BIND_POINT_COMPUTE, raster.resolve);
        vkCmdBindDescriptorSets(native, VK_PIPELINE_BIND_POINT_COMPUTE, raster.layout, 0u, 1u, &raster.set, 0u, nullptr);
        const auto resolveStateOffset=static_cast<std::uint32_t>(resources.GetLayout()->resolveStateOffsetWords);
        vkCmdPushConstants(native,raster.layout,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT|VK_SHADER_STAGE_COMPUTE_BIT,0u,sizeof(resolveStateOffset),&resolveStateOffset);
        vkCmdDispatch(native, width, height, 1u);
        raster.Barrier(command.value);
    }
    VkMemoryBarrier transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    transfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {transfer}, {}, {});
    const auto native = command.value.GetVKCommandBuffer();
    const VkBufferCopy outputCopy{0u, 0u, outputBytes};
    vkCmdCopyBuffer(native, raster.resolvedOutput.GetNativeBuffer(), readback.value.GetNativeBuffer(), 1u, &outputCopy);
    const VkBufferCopy metadataCopy{0u, outputBytes, metadataBytes};
    vkCmdCopyBuffer(native, resources.GetBuffer(0u, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer(),
        readback.value.GetNativeBuffer(), 1u, &metadataCopy);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {host}, {}, {});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
        device.GetLogicDevice(), {native}, {}, {}, command.value.m_CommandBufferFinishSubmitFence), "Peel command submit failed");
    readback.value.InvalidateMappedRange(0u, copiedBytes+64u);
    const auto* bytes = static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    const auto* outputs = reinterpret_cast<const PeelPixelResult*>(bytes);
    const auto* metadata = reinterpret_cast<const std::uint32_t*>(bytes+outputBytes);
    std::uint32_t expectedWrites=0u;
    float maximumError=0.0f;
    for (std::uint32_t y=0u; y<height; ++y) for (std::uint32_t x=0u; x<width; ++x)
    {
        std::vector<RasterSurface> visible;
        for (const auto& surface : surfaces)
            if (surface.depth<=0.625f && surface.material.a>0.0f && (x+y+surface.token)%5u != 0u) visible.push_back(surface);
        std::sort(visible.begin(), visible.end(), [](const auto& a,const auto& b)
            {return *VansMakeTransparencyDepthKey(b.depth,b.token) < *VansMakeTransparencyDepthKey(a.depth,a.token);});
        expectedWrites += static_cast<std::uint32_t>(visible.size());
        glm::vec4 expected(0.2f,0.3f,0.4f,0.6f);
        for (std::uint32_t peel=0u; peel<peels; ++peel)
        {
            const auto& output = outputs[(peel*height+y)*width+x];
            const auto first = std::min(std::size_t(peel)*3u, visible.size());
            const auto count = static_cast<std::uint32_t>(std::min(std::size_t(3u), visible.size()-first));
            Check(output.flags.x==count && output.flags.y==(peel+1u==peels ? 1u : 0u) && output.flags.z==peel &&
                output.flags.w==(count ? 1u : 0u), "Peeling range or final-only HDR publication differs");
            for (std::uint32_t i=0u; i<3u; ++i)
            {
                Check(output.tokens[i]==(i<count ? visible[first+i].token : VANS_TRANSPARENCY_EMPTY_KEY),
                    "Peeling lost, repeated or reordered a full depth/token identity");
                if (i>=count) continue;
                const auto& surface = visible[first+i];
                if(hairTaus)
                {
                    const float transmission=std::exp(-surface.blendCoefficient);
                    const float opacity=1.0f-transmission;
                    expected={glm::vec3(0.03f,0.01f,0.02f)*opacity+transmission*glm::vec3(expected),opacity+transmission*expected.a};
                    continue;
                }
                const auto raw = glm::vec3(surface.material)*surface.material.a;
                const auto rg = glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2(raw)));
                const auto ba = glm::unpackHalf2x16(glm::packHalf2x16({raw.b,surface.material.a}));
                const auto ta = glm::unpackHalf2x16(glm::packHalf2x16({1.0f-surface.material.a*surface.blendCoefficient,
                    surface.material.a*surface.blendCoefficient}));
                const auto prefixT = glm::exp(-surface.depth*10.0f*glm::vec3(0.01f,0.03f,0.05f));
                const auto prefixS = glm::vec3(0.03f,0.01f,0.02f)*(glm::vec3(1.0f)-prefixT);
                glm::vec3 c = prefixT*glm::vec3(rg,ba.x);
                if (!(surface.kindAndFlags & VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY)) c+=(1.0f-ta.x)*prefixS;
                expected = {c+ta.x*glm::vec3(expected), ta.y+(1.0f-ta.y)*expected.a};
            }
            const auto delta=glm::abs(expected-output.color);
            maximumError=std::max(maximumError,std::max(std::max(delta.x,delta.y),std::max(delta.z,delta.w)));
            Check(glm::all(glm::lessThanEqual(delta,glm::vec4(0.00005f))), "FP32 peeling differs from the complete sorted reference");
        }
    }
    if(hairTaus)
    {
        double totalTau=0.0;for(float tau:*hairTaus)totalTau+=double(tau);
        const double reference=std::exp(-totalTau);
        float retention=0.0f;std::memcpy(&retention,metadata+resources.GetLayout()->resolveStateOffsetWords+3u,sizeof(retention));
        Check(std::isfinite(retention) && retention>0.0f && std::abs(double(retention)/reference-1.0)<0.0001,
            "Hair retention lost transmission precision before native alpha publication");
        std::cout<<"HAIR_ALPHA_RETENTION_GPU_PASS layers="<<layers<<" tau="<<totalTau<<" retention="<<retention<<" oracle=expOfCompleteDoubleTau"<<"\n";
    }
    Check(metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_WRITES]==expectedWrites &&
        metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS]==0u &&
        metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_PROTECTED_OVERFLOW_PIXELS]==0u &&
        metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS]==0u,
        "Peeling did not capture every admitted surface exactly once");
    for (auto i=copiedBytes; i<copiedBytes+64u; ++i) Check(bytes[i]==0xa5, "Peel readback exceeded its allocation");
    std::cout << "TRANSPARENCY_PEEL_GPU_PASS layers=" << layers << " width=" << width << " height=" << height <<
        " peels=" << peels << " writes=" << expectedWrites << " maxError=" << maximumError << " fp32State=1 finalOnly=1\n";
}

void TestActivePageValidation(VansVKDevice& device)
{
    VansTransparencyCaptureResources resources;
    std::string error;
    Check(resources.ConfigureAtIdle(device, {17u,17u,4u,0u,1u,1u<<20u}, error), error);
    const auto frame=*resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK);
    const auto* metadataBuffer=resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata);
    const auto metadataBytes=metadataBuffer->GetBufferSize();
    const auto copiedBytes=metadataBytes+sizeof(VansTransparencyDepthKey)+sizeof(VansTransparencySurfaceRecordGPU);
    Raster raster(device); raster.Initialize(resources,0u);
    raster.captureScissor={{0,0},{16u,16u}};
    const std::vector<RasterSurface> surfaces{{0.25f,9u,{0.2f,0.4f,0.6f,0.5f}}};
    std::uint32_t expectedWrites=0u;
    for (unsigned y=0u;y<16u;++y) for (unsigned x=0u;x<16u;++x) expectedWrites+=(x+y+9u)%5u!=0u;
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(),copiedBytes+64u,VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.value.PersistentMap(),"Active-page readback allocation failed");
    for (const unsigned fault : {1u,0u,2u,0u,3u,0u})
    {
        std::memset(readback.value.GetMappedPtr(),0xa5,static_cast<std::size_t>(copiedBytes+64u));
        readback.value.FlushMappedRange(0u,copiedBytes+64u);
        Command command(device);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Active-page begin failed");
        Check(resources.RecordClear(0u,command.value),"Active-page clear failed");
        const auto native=command.value.GetVKCommandBuffer();
        const auto corrupt=[&](std::uint32_t offset,std::uint32_t value)
        {
            VkMemoryBarrier writable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            writable.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
            writable.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{writable},{},{});
            vkCmdUpdateBuffer(native,metadataBuffer->GetNativeBuffer(),VkDeviceSize(offset)*4u,4u,&value);
            writable.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            writable.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{writable},{},{});
        };
        raster.Draw(command.value,frame,surfaces);
        raster.AllocateMarked(command.value);
        if (fault==1u) corrupt(VANS_TRANSPARENCY_METADATA_HEADER_WORDS,1u);
        raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS),surfaces);
        raster.AllocateProtected(command.value,resources);
        raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE),surfaces);
        if (fault>=2u) corrupt(frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ACTIVE_PAGES,fault==2u?0u:2u);
        raster.Dispatch(command.value,raster.sort,&frame,sizeof(frame),frame.activeTileCapacity * SortGroupsPerTile,3u);
        VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        readable.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
        readable.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{readable},{},{});
        const std::array<VansTransparencyCaptureBuffer,3> roles{VansTransparencyCaptureBuffer::Metadata,
            VansTransparencyCaptureBuffer::Keys,VansTransparencyCaptureBuffer::Records};
        const std::array<VkDeviceSize,3> sizes{metadataBytes,sizeof(VansTransparencyDepthKey),sizeof(VansTransparencySurfaceRecordGPU)};
        VkDeviceSize destination=0u;
        for (unsigned role=0u;role<roles.size();++role)
        {
            const VkBufferCopy copy{0u,destination,sizes[role]};
            vkCmdCopyBuffer(native,resources.GetBuffer(0u,roles[role])->GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&copy);
            destination+=sizes[role];
        }
        readable.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; readable.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{readable},{},{});
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
            device.GetLogicDevice(),{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Active-page submit failed");
        readback.value.InvalidateMappedRange(0u,copiedBytes+64u);
        const auto* raw=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
        const auto* metadata=reinterpret_cast<const std::uint32_t*>(raw);
        Check((metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS]!=0u)==(fault!=0u) &&
            metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS]==0u &&
            metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_WRITES]==(fault==1u?0u:expectedWrites),
            "Active-page corruption was hidden or same-slot recovery failed");
        if (fault==0u)
        {
            VansTransparencyDepthKey key;
            VansTransparencySurfaceRecordGPU record;
            std::memcpy(&key,raw+metadataBytes,sizeof(key));
            std::memcpy(&record,raw+metadataBytes+sizeof(key),sizeof(record));
            Check(metadata[frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ACTIVE_PAGES]==1u &&
                key==*VansMakeTransparencyDepthKey(0.25f,9u) && record.stableToken==9u && record.mediaPrefixIndex==0u,
                "Active-page recovery did not publish the original single record");
        }
        for (auto index=copiedBytes;index<copiedBytes+64u;++index) Check(raw[index]==0xa5,"Active-page readback guard changed");
    }
    std::cout<<"TRANSPARENCY_ACTIVE_PAGE_VALIDATION_GPU_PASS faults=3 recoveries=3 sameSlot=1 capacity=4 allocated=1\n";
}

void TestProtectedScan(VansVKDevice& device, bool overflow, std::uint32_t activePages=257u)
{
    VansTransparencyCaptureResources resources;
    const VansTransparencyCaptureRequest request{4112u, 16u, 257u, 0u, 1u, 32u << 20u};
    std::string error; Check(resources.ConfigureAtIdle(device, request, error), error);
    const auto frame = *resources.GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS);
    const auto count = frame.frontKeyCapacity / VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    const auto countBytes = VkDeviceSize(count) * sizeof(std::uint32_t);
    const auto* metadataBuffer = resources.GetBuffer(0, VansTransparencyCaptureBuffer::Metadata);
    const auto metadataBytes = metadataBuffer->GetBufferSize();
    Raster raster(device); raster.Initialize(resources, 0);
    const auto plan = resources.GetProtectedScanPlan();
    Check(plan && plan->passCount == 5u, "Three-level protected scan plan is incomplete");
    Readback upload(device.GetLogicDevice()), readback(device.GetLogicDevice());
    Check(activePages<=request.activeTileCapacity && (!overflow || activePages!=0u),"Invalid scan fixture page count");
    const auto activeCount=activePages*256u;
    Check(upload.value.CreatVulkanBuffer(device.GetLogicDevice(), countBytes+4u, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        upload.value.PersistentMap(), "Scan input upload allocation failed");
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(), metadataBytes + 64u, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
        readback.value.PersistentMap(), "Scan output readback allocation failed");
    auto* input = static_cast<std::uint32_t*>(upload.value.GetMappedPtr());
    for (std::uint32_t i = 0; i < count; ++i) input[i] = i<activeCount ? (i * 17u) % 129u : UINT32_MAX;
    input[count]=activePages;
    if (overflow) { input[0] = UINT32_MAX; input[1] = 1u; }
    upload.value.FlushMappedRange(0, countBytes+4u);
    std::memset(readback.value.GetMappedPtr(), 0xa5, static_cast<std::size_t>(metadataBytes + 64u));
    readback.value.FlushMappedRange(0, metadataBytes + 64u);
    Command command(device); Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Scan begin failed");
    Check(resources.RecordClear(0, command.value), "Scan clear failed");
    VkBufferMemoryBarrier writable{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    writable.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; writable.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    writable.srcQueueFamilyIndex = writable.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    writable.buffer = metadataBuffer->GetNativeBuffer(); writable.size = metadataBytes;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {writable}, {});
    const auto native = command.value.GetVKCommandBuffer();
    for (std::uint32_t pass=0u;pass<plan->passCount;++pass)
        if (plan->passes[pass].parameters.operation!=VANS_TRANSPARENCY_SCAN_ADD_PARENT &&
            plan->passes[pass].parameters.sumsOffset!=VANS_TRANSPARENCY_EMPTY_KEY)
            vkCmdFillBuffer(native,metadataBuffer->GetNativeBuffer(),VkDeviceSize(plan->passes[pass].parameters.sumsOffset)*4u,
                VkDeviceSize(plan->passes[pass].groupCount)*4u,0xffffffffu);
    const VkBufferCopy inputCopy{0u, VkDeviceSize(frame.protectedCountOffset) * sizeof(std::uint32_t), countBytes};
    vkCmdCopyBuffer(native, upload.value.GetNativeBuffer(), metadataBuffer->GetNativeBuffer(), 1, &inputCopy);
    const VkBufferCopy pageCopy{countBytes,VkDeviceSize(frame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_ACTIVE_PAGES)*4u,4u};
    vkCmdCopyBuffer(native,upload.value.GetNativeBuffer(),metadataBuffer->GetNativeBuffer(),1u,&pageCopy);
    writable.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; writable.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {}, {writable}, {});
    // Force padded 2D dispatches as well as three scan levels.
    raster.AllocateProtected(command.value, resources, 17u);
    writable.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; writable.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {writable}, {});
    const VkBufferCopy outputCopy{0, 0, metadataBytes};
    vkCmdCopyBuffer(native, metadataBuffer->GetNativeBuffer(), readback.value.GetNativeBuffer(), 1, &outputCopy);
    VkMemoryBarrier hostReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    hostReady.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; hostReady.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {hostReady}, {}, {});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
        {native}, {}, {}, command.value.m_CommandBufferFinishSubmitFence), "Scan submit failed");
    readback.value.InvalidateMappedRange(0, metadataBytes + 64u);
    const auto* raw = static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    const auto* metadata = reinterpret_cast<const std::uint32_t*>(raw);
    std::uint64_t total = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (i>=activeCount)
        {
            Check(metadata[frame.protectedCountOffset+i]==UINT32_MAX &&
                metadata[frame.protectedCountOffset+count+i]==0u && metadata[frame.protectedCountOffset+2u*count+i]==0u,
                "Inactive scan capacity consumed poisoned counts or published a prefix");
            continue;
        }
        const auto protectedCount=input[i]>VANS_TRANSPARENCY_FRONT_LAYER_COUNT ? input[i]-VANS_TRANSPARENCY_FRONT_LAYER_COUNT : 0u;
        Check(metadata[frame.protectedCountOffset + i] == protectedCount &&
            metadata[frame.protectedCountOffset + 2u*count + i] == input[i] &&
            metadata[frame.protectedCountOffset + count + i] == static_cast<std::uint32_t>(std::min(total,std::uint64_t(UINT32_MAX))),
            "Prepared capture countdown/protected prefix differs from the independent CPU reference");
        total += protectedCount;
    }
    Check(metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_PROTECTED_REQUIRED] ==
        static_cast<std::uint32_t>(std::min(total, std::uint64_t(UINT32_MAX))) &&
        (metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS] != 0u) == overflow &&
        metadata[frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS] == 0u,
        "Scan overflow was hidden or reported for a valid prefix");
    for (auto i = metadataBytes; i < metadataBytes + 64u; ++i) Check(raw[i] == 0xa5, "Scan readback guard changed");
    std::cout << "TRANSPARENCY_PROTECTED_SCAN_GPU_PASS pixels=" << count << " activePages=" << activePages << " passes=" << plan->passCount
        << " saturated=" << overflow << " dispatch2D=1\n";
}

void ReadClearedSlots(VansVKDevice& device, VansTransparencyCaptureResources& resources)
{
    const auto* layout = resources.GetLayout();
    const auto bytes = layout->workspaceBytes*resources.GetFrameSlotCount();
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(), bytes + 64u, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        "Capture readback allocation failed");
    Check(readback.value.PersistentMap(), "Capture readback mapping failed");
    std::memset(readback.value.GetMappedPtr(), 0xa5, static_cast<std::size_t>(bytes + 64u));
    readback.value.FlushMappedRange(0, bytes + 64u);
    Command command(device);
    Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Capture command begin failed");
    VkDeviceSize offset = 0;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> sections;
    for (std::uint32_t slot = 0; slot < resources.GetFrameSlotCount(); ++slot)
    {
        VkMemoryBarrier reuse{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        reuse.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        reuse.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{reuse},{},{});
        // 给未清理的对齐区放置哨兵，验证 clear 不越过当前窗口的所有权范围。
        for (std::size_t role = 0; role < VansTransparencyCaptureResources::BufferCount; ++role)
        {
            const auto* source=resources.GetBuffer(slot,static_cast<VansTransparencyCaptureBuffer>(role));
            vkCmdFillBuffer(command.value.GetVKCommandBuffer(),source->GetNativeBuffer(),0,source->GetBufferSize(),0xa5a5a5a5u);
        }
        Check(resources.RecordClear(slot, command.value), "Capture clear failed");
        std::vector<VkBufferMemoryBarrier> barriers;
        for (std::size_t role = 0; role < VansTransparencyCaptureResources::BufferCount; ++role)
        {
            const auto* source = resources.GetBuffer(slot, static_cast<VansTransparencyCaptureBuffer>(role));
            Check(source != nullptr, "Capture buffer missing from a configured slot");
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = source->GetNativeBuffer(); barrier.size = source->GetBufferSize();
            barriers.push_back(barrier);
        }
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, barriers, {});
        for (std::size_t role = 0; role < VansTransparencyCaptureResources::BufferCount; ++role)
        {
            const auto* source = resources.GetBuffer(slot, static_cast<VansTransparencyCaptureBuffer>(role));
            const VkBufferCopy copy{0, offset, source->GetBufferSize()};
            vkCmdCopyBuffer(command.value.GetVKCommandBuffer(), source->GetNativeBuffer(), readback.value.GetNativeBuffer(), 1, &copy);
            if (role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Metadata))
            {
                constexpr auto headerBytes = VANS_TRANSPARENCY_METADATA_HEADER_WORDS * sizeof(std::uint32_t);
                const auto tableBytes = resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK)->metadataStatsOffset * sizeof(std::uint32_t) - headerBytes;
                sections.push_back({headerBytes, 0u});
                sections.push_back({tableBytes, VANS_TRANSPARENCY_EMPTY_KEY});
                sections.push_back({layout->captureMetadataBytes - headerBytes - tableBytes, 0u});
                sections.push_back({layout->rainParametersOffsetWords*4u-layout->captureMetadataBytes,0xa5a5a5a5u});
                sections.push_back({VANS_TRANSPARENCY_RAIN_PARAMETERS_WORDS*4u,0u});
            }
            else sections.push_back({source->GetBufferSize(), role == static_cast<std::size_t>(VansTransparencyCaptureBuffer::Records)
                ? 0xa5a5a5a5u : VANS_TRANSPARENCY_EMPTY_KEY});
            offset += source->GetBufferSize();
        }
    }
    Check(offset == bytes,
        "Physical capture pools differ from the workspace layout");
    VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    readable.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; readable.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {readable}, {}, {});
    Check(command.value.EndCommandBufferRecord(), "Capture command end failed");
    Check(VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(), device.GetLogicDevice(),
        {command.value.GetVKCommandBuffer()}, {}, {}, command.value.m_CommandBufferFinishSubmitFence), "Capture readback submission failed");
    readback.value.InvalidateMappedRange(0, bytes + 64u);
    const auto* data = static_cast<const std::uint32_t*>(readback.value.GetMappedPtr());
    std::size_t word = 0;
    for (const auto& [size, expected] : sections)
        for (std::uint64_t i = 0; i < size / sizeof(std::uint32_t); ++i)
            Check(data[word++] == expected, "Capture clear contents or slot ranges are incorrect");
    const auto* raw = static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    for (auto i = bytes; i < bytes + 64u; ++i) Check(raw[i] == 0xa5, "Capture clear/copy exceeded allocation bounds");
}

void TestImmutableSuffix(VansVKDevice& device, bool depthPeeling)
{
    VansTransparencyCaptureResources resources;
    std::string error;
    constexpr std::uint32_t layers=73u,nodes=2u*layers+5u;
    VansTransparencyCaptureRequest request{64u,16u,1u,depthPeeling ? 0u : 2u,2u,1u<<20u,depthPeeling,{2u,1u,true,0u,nodes},false};
    Check(resources.ConfigureAtIdle(device,request,error),error);
    const auto metadata=resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer();
    request.captureBudgetBytes=resources.GetLayout()->workspaceBytes-1u;
    Check(!resources.ConfigureAtIdle(device,request,error) &&
        resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer()==metadata,
        "Rejected suffix budget replaced live storage");
    constexpr VkDeviceSize outputBytes=(25u+2u*layers)*sizeof(glm::uvec4);
    Raster raster(device); raster.Initialize(resources,0u,outputBytes,"TransparencySuffixContractcomp.spv");
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(),outputBytes+64u,VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        "Suffix result allocation failed");
    Check(readback.value.PersistentMap(),"Suffix result mapping failed");
    std::memset(readback.value.GetMappedPtr(),0xa5,outputBytes+64u);
    readback.value.FlushMappedRange(0u,outputBytes+64u);
    Command command(device);
    Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Suffix command begin failed");
    PoisonCaptureRecords(resources,0u,command.value);
    Check(resources.RecordBeginMediaQueries(0u,command.value) &&
        resources.RecordHairLightingParameters(0u,{16u,0u,16u,16u},command.value) &&
        !resources.RecordHairLightingParameters(0u,{0u,0u,64u,17u},command.value),
        "Hair query region validation or frame status initialization failed");
    std::uint32_t operation=4u;
    raster.Dispatch(command.value,raster.resolve,&operation,sizeof(operation),1u);
    Check(resources.RecordClearSuffix(0u,command.value,{0u,VANS_TRANSPARENCY_EMPTY_KEY,1u,VANS_TRANSPARENCY_EMPTY_KEY}) && resources.RecordClear(0u,command.value) &&
        resources.RecordParameters(0u,VANS_TRANSPARENCY_MODE_CAPTURE,0u,command.value),"Suffix initialization failed");
    operation=0u;
    raster.Dispatch(command.value,raster.resolve,&operation,sizeof(operation),1u);
    operation=2u;
    raster.Dispatch(command.value,raster.resolve,&operation,sizeof(operation),1u);
    // Simulate another spatial window reusing all local capture scratch. The
    // complete cross-window suffix and indexed Glass payload must survive.
    Check((depthPeeling ? resources.RecordClearSelectionKeys(0u,command.value) : resources.RecordClear(0u,command.value)) &&
        resources.RecordParameters(0u,VANS_TRANSPARENCY_MODE_CAPTURE,0u,command.value),"Suffix replay clear failed");
    if (depthPeeling)
    {
        // 生产游标由 Fragment 消费；本 fixture 直接以 Compute 观察，显式补齐该阶段的可见性。
        VkMemoryBarrier observe{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        observe.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        observe.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{observe},{},{});
    }
    operation=1u;
    raster.Dispatch(command.value,raster.resolve,&operation,sizeof(operation),1u);
    operation=5u;
    raster.Dispatch(command.value,raster.resolve,&operation,sizeof(operation),1u);
    VkMemoryBarrier transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; transfer.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    transfer.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{transfer},{},{});
    VkBufferCopy copy{0u,0u,outputBytes};
    const auto native=command.value.GetVKCommandBuffer();
    vkCmdCopyBuffer(native,raster.resolvedOutput.GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&copy);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{host},{},{});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
        device.GetLogicDevice(),{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Suffix command submit failed");
    readback.value.InvalidateMappedRange(0u,outputBytes+64u);
    const auto* values=static_cast<const glm::uvec4*>(readback.value.GetMappedPtr());
    Check(values[19]==glm::uvec4(0u,1u,0u,0u) && values[20]==glm::uvec4(VANS_TRANSPARENCY_MODE_HAIR_MEDIA,16u,0u,16u),
        "Hair query header publication or global media status survival across local clears failed");
    Check(values[0]==glm::uvec4(0u,1u,2u,nodes),"Suffix nearest identities changed across a window clear");
    for (unsigned layer=0u;layer<3u;++layer)
        Check(glm::uintBitsToFloat(values[1u+layer])==glm::vec4((glm::uintBitsToFloat(glm::uvec3(0x3f800001u+layer,0x40000001u,0x40400001u))-glm::vec3(float(layer)))*4.0f,0.0f),"Suffix local radiance or key association changed");
    Check(values[21]==glm::uvec4(layers,layers,layers-1u,1u) &&
        values[22]==glm::uvec4(layers>3u?1u:0u,VANS_TRANSPARENCY_EMPTY_KEY,0u,0u),
        "Complete suffix query, sorted link order or range guard failed");
    Check(values[23u+2u*layers]==glm::uvec4(nodes,nodes,nodes+1u,1u) &&
        values[24u+2u*layers]==glm::uvec4(0u,nodes,VANS_TRANSPARENCY_EMPTY_KEY,0u),
        "Complete suffix duplicate allocation, exact node boundary or explicit overflow rejection failed");
    for (std::uint32_t layer=0u;layer<layers;++layer)
    {
        const auto key=values[23u+2u*layer];
        if (layer>=layers)
        { Check(key==glm::uvec4(VANS_TRANSPARENCY_EMPTY_KEY,VANS_TRANSPARENCY_EMPTY_KEY,0u,0u),
            "Suffix query exposed an inactive logical layer"); continue; }
        Check(key==glm::uvec4(glm::floatBitsToUint(0.25f),layer,1u,0u),
            "Unordered suffix insertion lost a deep full key");
        const auto expected=glm::vec4((glm::uintBitsToFloat(glm::uvec3(0x3f800001u+layer,0x40000001u,0x40400001u))-
            glm::vec3(float(layer)))*4.0f,0.0f);
        Check(glm::uintBitsToFloat(values[24u+2u*layer])==expected,
            "Complete suffix nodes lost FP32 radiance/key association across local clears");
    }
    const auto partialS=glm::uintBitsToFloat(values[14]);
    Check(values[18]==glm::uvec4(0u,1u,2u,0u),
        "A noninvertible Cloud prefix erased a retained suffix identity or used an epsilon inverse");
    const auto partialT=glm::uintBitsToFloat(values[15]);
    Check(glm::length(glm::vec3(partialS)-glm::vec3(1.001f,1.998f,3.003f))<2.0e-6f &&
        std::abs(partialT.x-std::exp(-2.001f))<1.0e-6f && std::abs(partialT.y-std::exp(-2.9985f))<1.0e-6f &&
        std::abs(partialT.z-std::exp(-40.0f))<1.0e-22f,"Cloud prefix flattened saturated tau or lost storage-rounding calibration");
    Check(glm::uintBitsToFloat(values[16])==glm::vec4(3.003f,4.995f,7.007f,1.0f) &&
        std::abs(glm::uintBitsToFloat(values[17]).x-std::exp(-4.002f))<1.0e-7f,
        "Cloud interval exit did not reproduce stored totals");
    Check(values[4].x==1u && values[4].y==1u && values[4].z && values[4].w,
        "Refracted ray accepted self/behind/off-ray/occluded/nonfinite candidates or lost its payload");
    Check(glm::uintBitsToFloat(values[5])==glm::vec4(1.0f,2.0f,3.0f,0.01f) &&
        glm::uintBitsToFloat(values[6])==glm::vec4(0.0f,0.0f,1.0f,10.0f) &&
        glm::uintBitsToFloat(values[7])==glm::vec4(4.0f,5.0f,6.0f,2.0f) &&
        glm::uintBitsToFloat(values[8])==glm::vec4(0.25f,0.75f,1.0f,0.9f),"Glass payload words changed across a window clear");
    Check(values[9].x==0u && glm::uintBitsToFloat(values[9].y)==10.0f && values[10].x==0u,
        "Suffix neighbour alias or out-of-range payload was accepted");
    const auto glassColor=glm::uintBitsToFloat(values[11]);
    Check(std::abs(glassColor.x-0.656f)<1.0e-6f && std::abs(glassColor.y-0.544f)<1.0e-6f &&
        std::abs(glassColor.z-1.46f)<1.0e-6f && glassColor.w==0.8f,
        "Glass screen confidence or coverage was applied twice");
    const auto* bytes=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    for (auto i=outputBytes;i<outputBytes+64u;++i) Check(bytes[i]==0xa5,"Suffix readback exceeded its allocation");
    Check(values[12]==glm::uvec4(23u,glm::floatBitsToUint(20.0f),VANS_TRANSPARENCY_EMPTY_KEY,0u),
        "Sparse suffix page/capture payload cursor aliased or failed to reset");
    Check(values[13].x==VANS_TRANSPARENCY_EMPTY_KEY && values[13].y==1u,"Payload overflow was not rejected and counted");
    std::cout << "TRANSPARENCY_IMMUTABLE_SUFFIX_GPU_PASS entries=" << nodes << " nearestKeys=" << layers << " unorderedInputs=" << layers << " descendingInputs=" << layers << " deepRayAfter32=" << (layers>32u?1u:0u) << " windowClearPreserves=1 rayCases=8 payloadWords=16 sparsePages=2 compactPayload=256 cursorReset=1 overflowRejected=1 fp32LowBits=1 peelClear=" << (depthPeeling ? 1u : 0u) << "\n";
}

void TestCompleteQuery(VansVKDevice& device,bool resident,bool peeling=false,bool exhaustSuffix=false)
{
    constexpr unsigned layers=73u,width=2u;std::string error;
    VansTransparencyCaptureResources resources;
    Check(!peeling || !resident,"Peeling cannot use a resident record query");
    Check(resources.ConfigureAtIdle(device,{width,1u,1u,peeling?0u:160u,2u,1u<<20u,peeling,{1u,1u,false,0u,exhaustSuffix?1u:width*layers},resident},error),error);
    Check(resources.GetLayout()->residentQueries==resident && resources.GetLayout()->suffixEntryCount==(resident?256u:exhaustSuffix?1u:width*layers),
        "Complete query input source does not match its physical storage");
    const auto frame=*resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK);
    constexpr VkDeviceSize bytes=width*150u*sizeof(glm::uvec4);
    Raster raster(device);raster.Initialize(resources,0u,bytes,"TransparencyResidentContractcomp.spv");
    std::vector<RasterSurface> surfaces;
    for(unsigned i=0u;i<layers;++i)
    {
        const float coefficient=i%5u==0u ? -1.0f : i%7u==0u ? 0.0f : 1.0f;
        const auto flags=coefficient!=1.0f ? VANS_TRANSPARENCY_FLAG_ARTISTIC_BLEND|VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY : 0u;
        surfaces.push_back({0.0625f+i*0.00390625f,i,{0.25f+float(i%5u)*0.015625f,0.125f,0.5f,i==17u?1.0f:0.03125f},flags,coefficient});
    }
    std::reverse(surfaces.begin(),surfaces.end());
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(),bytes+64u,VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && readback.value.PersistentMap(),"Resident query readback failed");
    std::memset(readback.value.GetMappedPtr(),0xa5,bytes+64u);readback.value.FlushMappedRange(0u,bytes+64u);
    Command command(device);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Resident query begin failed");
    constexpr std::uint64_t serial=201u;
    Check(resources.RecordBeginFrameStatus(0u,serial,command.value),"Query frame status begin failed");
    PoisonCaptureRecords(resources,0u,command.value);
    Check((resident || resources.RecordClearSuffix(0u,command.value,{0u})) && resources.RecordClear(0u,command.value),
        "Query workspace clear failed");
    std::array<std::uint32_t,3> operation{0u,static_cast<std::uint32_t>(resources.GetLayout()->resolveStateOffsetWords),
        resident?VANS_TRANSPARENCY_QUERY_RESIDENT_RECORDS:VANS_TRANSPARENCY_QUERY_STORED_SUFFIX};
    if(peeling)
    {
        constexpr unsigned peels=20u; // Independent maximum surviving count is 59 after the raster coverage rule.
        for(unsigned phase=0u;phase<2u;++phase)
        {
            if (phase) Check(resources.RecordFrameStatusSnapshot(0u, command.value) &&
                resources.RecordClear(0u, command.value), "Complete query replay clear failed");
            raster.Draw(command.value,frame,surfaces);raster.AllocateMarked(command.value);
            for(unsigned peel=0u;peel<peels;++peel)
            {
                if(peel) Check(resources.RecordClearSelectionKeys(0u,command.value),"Complete query selection clear failed");
                for(unsigned rank=0u;rank<3u;++rank)
                {
                    raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_SELECT_DEPTH,rank,peel,peels),surfaces);
                    raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_SELECT_TOKEN,rank,peel,peels),surfaces);
                }
                raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE,0u,peel,peels),surfaces);
                operation[0]=phase?2u:0u;
                raster.Dispatch(command.value,raster.resolve,operation.data(),sizeof(operation),width);
            }
        }
    }
    else
    {
        raster.Draw(command.value,frame,surfaces);raster.AllocateMarked(command.value);
        raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS),surfaces);
        raster.AllocateProtected(command.value,resources);
        raster.Draw(command.value,*resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE),surfaces);
        raster.Dispatch(command.value,raster.sort,&frame,sizeof(frame),frame.activeTileCapacity * SortGroupsPerTile,3u);
        raster.Dispatch(command.value,raster.resolve,operation.data(),sizeof(operation),width);
    }
    operation[0]=1u;raster.Dispatch(command.value,raster.resolve,operation.data(),sizeof(operation),width);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{ready},{},{});
    const auto native=command.value.GetVKCommandBuffer();VkBufferCopy copy{0u,0u,bytes};
    vkCmdCopyBuffer(native,raster.resolvedOutput.GetNativeBuffer(),readback.value.GetNativeBuffer(),1u,&copy);
    ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{ready},{},{});
    Check(resources.RecordFrameStatus(0u,serial,command.value),"Query frame status finalize failed");
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Resident query submit failed");
    readback.value.InvalidateMappedRange(0u,bytes+64u);const auto* values=static_cast<const glm::uvec4*>(readback.value.GetMappedPtr());
    VansTransparencyFrameStatus status;
    Check(resources.ReadFrameStatus(0u,serial,status,error),error);
    constexpr auto completeNodes=2u*layers-(layers+4u)/5u-layers/5u;
    if(exhaustSuffix)
    {
        Check(status.HasErrors() && status.allocationErrors,
            "Actual suffix node exhaustion did not reject the entire GPU frame");
        // Other workgroups may observe the error and stop before processing.
        Check(status.attemptedSuffixNodes>resources.GetLayout()->suffixEntryCount &&
            status.attemptedSuffixNodes<=(peeling ? width*VANS_TRANSPARENCY_FRONT_LAYER_COUNT : completeNodes),
            "Rejected suffix allocation-attempt count is outside its processed raster bound");
        const auto* guard=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
        for(auto i=bytes;i<bytes+64u;++i) Check(guard[i]==0xa5,"Query exhaustion exceeded the readback allocation");
        std::cout<<"TRANSPARENCY_BOUNDED_SUFFIX_EXHAUST_GPU_PASS capacity=1 frameRejected=1 peeling="<<peeling<<'\n';
        return;
    }
    Check(!status.HasErrors() && status.attemptedSuffixNodes==(resident ? 0u : completeNodes),
        "Successful complete query did not publish its exact suffix allocation count");

    unsigned checked=0u,deep=0u,invalid=0u;
    std::reverse(surfaces.begin(),surfaces.end());
    for(unsigned pixel=0u;pixel<width;++pixel)
    {
        std::vector<RasterSurface> retained;
        for(const auto& source:surfaces) if((pixel+source.token)%5u!=0u) retained.push_back(source);
        const unsigned base=pixel*150u;Check(values[base]==glm::uvec4(retained.size(),1u,1u,0u),"Resident range was not complete or aliased a neighbour");
        const glm::vec3 B=glm::uintBitsToFloat(glm::uvec3(0x3f800001u+pixel,0x40000001u,0x40400001u));
        Check(glm::uintBitsToFloat(values[base+1u])==glm::vec4(B,0.0f),"Resident background lost FP32 low bits");
        for(unsigned layer=0u;layer<retained.size();++layer)
        {
            const auto& candidate=retained[layer];const bool invertible=candidate.token!=71u;
            Check(values[base+2u+2u*layer]==glm::uvec4(glm::floatBitsToUint(candidate.depth),candidate.token,invertible?1u:0u,0u),"Resident query lost a complete key or accepted a noninvertible prefix");
            if(!invertible){++invalid;continue;}
            glm::dvec3 sum(0.0),throughput(1.0),candidateS(0.0),candidateT(1.0);
            for(unsigned k=layer;k<retained.size();++k)
            {
                const auto& source=retained[k];const float distance=source.depth*10.0f;
                glm::dvec3 T=source.token==71u ? glm::dvec3(VANS_TRANSPARENCY_MIN_PREFIX_TRANSMITTANCE) :
                    glm::exp(-double(distance)*glm::dvec3(0.01,0.03,0.05));
                const glm::dvec3 S=source.token==71u ? glm::dvec3(0.3) : glm::dvec3(0.03,0.01,0.02)*(glm::dvec3(1.0)-T);
                const glm::vec3 C=glm::vec3(source.material)*source.material.a;
                const glm::dvec3 surfaceT(glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2(1.0f-source.material.a*source.blendCoefficient))).x);
                glm::dvec3 cameraC=T*glm::dvec3(C);
                if((source.kindAndFlags&VANS_TRANSPARENCY_FLAG_ATTENUATION_ONLY)==0u) cameraC+=(glm::dvec3(1.0)-surfaceT)*S;
                sum+=throughput*cameraC;throughput*=surfaceT;
                if(k==layer){candidateS=S;candidateT=T;}
            }
            const auto expected=(sum+throughput*glm::dvec3(B)-candidateS)/candidateT;
            if(layer==0u)
            {
                const auto primary=glm::uintBitsToFloat(values[base+148u]);
                const auto camera=sum+throughput*glm::dvec3(B);
                for(unsigned c=0u;c<3u;++c) Check(std::abs(double(primary[c])-camera[c])<=3e-5*std::max(1.0,std::abs(camera[c])),
                    "Resident primary output changed the original camera composition");
                Check(primary.a==1.0f,"Resident primary output changed opaque surface alpha");
            }
            const auto actual=glm::uintBitsToFloat(values[base+3u+2u*layer]);
            for(unsigned c=0u;c<3u;++c) Check(std::abs(double(actual[c])-expected[c])<=3e-5*std::max(1.0,std::abs(expected[c])),"Resident suffix differs from independent forward prefix-product reference");
            ++checked;if(layer>=32u)++deep;
        }
        Check(values[base+149u]==glm::uvec4(1u,0u,0u,0u),"Resident query accepted a replay span or failed primary output");
    }
    const auto* raw=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    for(auto i=bytes;i<bytes+64u;++i) Check(raw[i]==0xa5,"Resident query exceeded readback capacity");
    Check(deep>0u && invalid==2u,"Resident fixture did not cover positions beyond 32 and noninvertible keys");
    std::cout<<(peeling?"TRANSPARENCY_PEELED_QUERY_GPU_PASS":resident?"TRANSPARENCY_RESIDENT_QUERY_GPU_PASS":"TRANSPARENCY_STORED_QUERY_GPU_PASS")
        <<" candidates="<<checked<<" beyond32="<<deep<<" noninvertible="<<invalid
        <<" submitted=73 pixels=2 fp32=1 rangeRejected="<<(peeling?0u:1u)<<" resident="<<(resident?1u:0u)<<" peels="<<(peeling?20u:1u)<<"\n";
}

void TestSparseSuffixMapUpload(VansVKDevice& device)
{
    VansTransparencyCaptureResources resources;
    std::string error;
    VansTransparencyCaptureRequest request{4096u,4096u,1u,0u,2u,4u<<20u,false,{2u,1u,false,0u,512u}};
    Check(resources.ConfigureAtIdle(device,request,error),error);
    const auto* layout=resources.GetLayout();
    std::vector<std::uint32_t> pages(static_cast<std::size_t>(layout->tileCount),VANS_TRANSPARENCY_EMPTY_KEY);
    pages.front()=0u; pages.back()=1u;
    const auto bytes=pages.size()*sizeof(std::uint32_t);
    Check(bytes>65536u,"Large suffix map does not exercise multiple update commands");
    Readback readback(device.GetLogicDevice());
    Check(readback.value.CreatVulkanBuffer(device.GetLogicDevice(),bytes+64u,VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
        "Sparse suffix map readback allocation failed");
    Check(readback.value.PersistentMap(),"Sparse suffix map readback mapping failed");
    std::memset(readback.value.GetMappedPtr(),0xa5,bytes+64u);
    readback.value.FlushMappedRange(0u,bytes+64u);
    Command command(device);
    Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Map upload command begin failed");
    auto invalid=pages; invalid.back()=0u;
    Check(!resources.RecordClearSuffix(1u,command.value,invalid),"Duplicate sparse pages were accepted");
    Check(resources.RecordClearSuffix(1u,command.value,pages),"Chunked sparse suffix map upload failed");
    VkMemoryBarrier transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    transfer.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; transfer.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{transfer},{},{});
    VkBufferCopy copy{layout->suffixPageTableOffsetWords*4u,0u,bytes};
    const auto native=command.value.GetVKCommandBuffer();
    vkCmdCopyBuffer(native,resources.GetBuffer(1u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer(),
        readback.value.GetNativeBuffer(),1u,&copy);
    transfer.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; transfer.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{transfer},{},{});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),
        device.GetLogicDevice(),{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Map upload command submit failed");
    readback.value.InvalidateMappedRange(0u,bytes+64u);
    Check(std::memcmp(pages.data(),readback.value.GetMappedPtr(),bytes)==0,"Chunked map upload changed a page or hole");
    const auto* raw=static_cast<const unsigned char*>(readback.value.GetMappedPtr());
    for (auto i=bytes;i<bytes+64u;++i) Check(raw[i]==0xa5,"Map readback exceeded its allocation");
    std::cout << "TRANSPARENCY_SPARSE_SUFFIX_MAP_GPU_PASS tileEntries=65536 updateChunks=4 frameSlot=1 duplicateRejected=1\n";
}

void TestFrameStatusReadback(VansVKDevice& device)
{
    auto& allocator=VansVKMemoryAllocator::Get();
    const auto baseline=allocator.QueryMemorySnapshot().allocationCount;
    VansTransparencyCaptureResources resources;
    VansTransparencyCaptureRequest request{16u,16u,1u,0u,2u,1u<<20u};
    std::string error;
    std::uint64_t sequence=(std::uint64_t(1)<<40u)+37u;
    const auto barrierBeforeWrite=[&](VkCommandBuffer cmd)
    {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0u,1u,&barrier,0u,nullptr,0u,nullptr);
    };
    const std::array<std::array<bool,2>,4> domains{{{{false,false}},{{true,false}},{{false,true}},{{true,true}}}};
    for(const auto& domain:domains)
    {
        const bool media=domain[0],rain=domain[1];
        request.queries.rainKernelSources=rain ? 1u : 0u;
        request.queries.viewMediaPrefixes=media;
        Check(resources.ConfigureAtIdle(device,request,error),error);
        Check(allocator.QueryMemorySnapshot().allocationCount == baseline + 3u &&
            !resources.GetFrameStatusReadback(0u) && !resources.GetFrameStatusReadback(1u),
            "GPU workspace eagerly allocated diagnostic readback");
        const auto frame=resources.GetParameters(VANS_TRANSPARENCY_MODE_DISABLED);
        const auto& layout=*resources.GetLayout();
        Check(layout.workspaceBytes == layout.metadataBytes + layout.keyBytes + layout.recordBytes,
            "Diagnostic feedback was included in the GPU workspace budget");
        const std::array<std::uint64_t,4> offsets{{
            frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS,
            frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_ALLOCATION_ERRORS,
            layout.mediaStatusOffsetWords,
            rain ? layout.rainStateOffsetWords+2u : 0u}};
        std::array<VansTransparencyFrameStatus,2> previousStatus{};
        for(std::uint32_t test=0u;test<14u;++test)
        {
            const auto slot=test%2u;const auto serial=++sequence;
            const auto metadata=resources.GetBuffer(slot,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer();
            Command command(device);
            Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Status command begin failed");
            const auto cmd=command.value.GetVKCommandBuffer();
            Check(!resources.RecordFrameStatus(slot,serial,command.value),"A frame without begin was accepted");
            Check(resources.RecordBeginFrameStatus(slot,serial,command.value),"Status begin failed");
            std::array<std::uint32_t,4> expected{};
            for(std::uint32_t window=0u;window<7u;++window)
            {
                barrierBeforeWrite(cmd);
                for(std::uint32_t field=0u;field<offsets.size();++field)
                {
                    if(!offsets[field]) continue;
                    const bool oneFault=test>=1u && test<=12u && field==(test-1u)%4u && window==((test-1u)/4u)*3u;
                    const auto value=oneFault ? 1u<<(field*4u) : test==13u ? 1u<<(field+window*4u) : 0u;
                    expected[field]|=value;
                    vkCmdFillBuffer(cmd,metadata,offsets[field]*4u,4u,value);
                }
                // 原 Rain 溢出重放是合法路径，不能把 state[1] 当作硬错误。
                if(rain) vkCmdFillBuffer(cmd,metadata,(layout.rainStateOffsetWords+1u)*4u,4u,1u);
                Check(resources.RecordBeginFrameStatus(slot,serial,command.value),"Repeated begin reset or rejected the active frame");
                if (window == 4u && media) Check(resources.RecordFrameStatusSnapshot(slot, command.value) &&
                    resources.RecordBeginMediaQueries(slot, command.value), "Media status reset failed");
                if (window < 6u) Check(resources.RecordFrameStatusSnapshot(slot, command.value) &&
                    resources.RecordClear(slot, command.value), "Window clear/status snapshot failed");
            }
            Check(resources.RecordFrameStatus(slot,serial,command.value),"Final frame status failed");
            Check(!resources.RecordFrameStatus(slot,serial,command.value) &&
                !resources.RecordBeginFrameStatus(slot,serial,command.value) &&
                !resources.RecordFrameStatusSnapshot(slot, command.value),
                "A finalized frame accepted more status writes");
            Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
                {cmd},{},{},command.value.m_CommandBufferFinishSubmitFence),"Status command submit failed");
            VansTransparencyFrameStatus status{};
            Check(resources.ReadFrameStatus(slot,serial,status,error),error);
            
            const std::array<std::uint32_t,4> observed{{status.captureErrors,status.allocationErrors,status.mediaStatus,status.rainStatus}};
            Check(observed==expected,"An early, middle or final window lost a GPU status word");
            Check(status.snapshotCount==7u+std::uint32_t(media),"A local reset was not checkpointed");
            Check(status.frameNumber==serial && status.HasErrors()==(expected!=std::array<std::uint32_t,4>{}),
                "Frame status lost its epoch or hard error");
            if(test)
            {
                const auto otherSlot=slot^1u;
                VansTransparencyFrameStatus other{};
                Check(resources.ReadFrameStatus(otherSlot,previousStatus[otherSlot].frameNumber,other,error) &&
                    std::memcmp(&other,&previousStatus[otherSlot],sizeof(other))==0,
                    "Reusing shared GPU workspace overwrote another frame slot's feedback");
            }
            previousStatus[slot]=status;
            const auto unchanged=status;
            Check(!resources.ReadFrameStatus(slot,serial-1u,status,error) && !error.empty() &&
                status.frameNumber==unchanged.frameNumber && status.captureErrors==unchanged.captureErrors,
                "Stale feedback was accepted or changed the caller output");
            Check(!resources.ReadFrameStatus(2u,serial,status,error),"An invalid slot was redirected");
        }
    }
    const auto frame=resources.GetParameters(VANS_TRANSPARENCY_MODE_DISABLED);
    const auto metadata=resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer();
    for(const bool overflow:{false,true})
    {
        const auto serial=++sequence;
        Command command(device);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Capacity command begin failed");
        const auto cmd=command.value.GetVKCommandBuffer();
        Check(resources.RecordBeginFrameStatus(0u,serial,command.value),"Capacity status begin failed");
        const auto clears=VansTransparencyMaximumFrameStatusSnapshots-(overflow ? 0u : 1u);
        for(std::uint32_t index=0u;index<clears;++index)
        {
            barrierBeforeWrite(cmd);
            vkCmdFillBuffer(cmd,metadata,std::uint64_t(frame->metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS)*4u,
                4u,index==0u ? 0x80000000u : 0u);
            Check(resources.RecordFrameStatusSnapshot(0u, command.value) &&
                resources.RecordClear(0u, command.value), "An in-range snapshot was rejected");
        }
        if(overflow)
            Check(!resources.RecordFrameStatusSnapshot(0u, command.value) && !resources.RecordFrameStatus(0u,serial,command.value),
                "Snapshot exhaustion was silently accepted");
        else Check(resources.RecordFrameStatus(0u,serial,command.value),"The last snapshot did not fit its allocation");
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
            {cmd},{},{},command.value.m_CommandBufferFinishSubmitFence),"Capacity command submit failed");
        VansTransparencyFrameStatus status{};
        if(overflow) Check(!resources.ReadFrameStatus(0u,serial,status,error),"An incomplete capacity frame was accepted");
        else Check(resources.ReadFrameStatus(0u,serial,status,error) &&
            status.snapshotCount==VansTransparencyMaximumFrameStatusSnapshots && status.captureErrors==0x80000000u,
            "The boundary snapshot lost its first error or final header");
    }
    {
        const auto serial=++sequence;
        Command command(device);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Recovery command begin failed");
        const auto cmd=command.value.GetVKCommandBuffer();
        Check(resources.RecordBeginFrameStatus(0u,serial,command.value) &&
            resources.RecordFrameStatusSnapshot(0u, command.value) && resources.RecordClear(0u,command.value) &&
            resources.RecordFrameStatus(0u,serial,command.value),"A valid frame did not recover after snapshot exhaustion");
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
            {cmd},{},{},command.value.m_CommandBufferFinishSubmitFence),"Recovery command submit failed");
        VansTransparencyFrameStatus status{};
        Check(resources.ReadFrameStatus(0u,serial,status,error) && !status.HasErrors() && status.snapshotCount==2u,
            "Snapshot exhaustion contaminated the next frame");
    }
    for(std::uint32_t fault=0u;fault<5u;++fault)
    {
        const auto serial=++sequence;
        Command command(device);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Header fault command begin failed");
        const auto cmd=command.value.GetVKCommandBuffer();
        Check(resources.RecordBeginFrameStatus(0u,serial,command.value) &&
            resources.RecordFrameStatusSnapshot(0u, command.value) && resources.RecordClear(0u,command.value) &&
            resources.RecordFrameStatus(0u,serial,command.value),"Header fault frame was not recorded");
        barrierBeforeWrite(cmd);
        const auto offset=fault<2u ? fault*4u : offsetof(VansTransparencyFrameStatus,snapshotCount);
        const auto value=fault<3u ? 0u : fault==3u ? VansTransparencyMaximumFrameStatusSnapshots+1u : 1u;
        const auto feedback=resources.GetFrameStatusReadback(0u)->GetNativeBuffer();
        vkCmdFillBuffer(cmd,feedback,offset,4u,value);
        VkBufferMemoryBarrier readable{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        readable.srcQueueFamilyIndex=readable.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        readable.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;readable.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        readable.buffer=feedback;readable.size=sizeof(VansTransparencyFrameStatus);
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0u,0u,nullptr,1u,&readable,0u,nullptr);
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(device.GetGraphicsQueue(),device.GetLogicDevice(),
            {cmd},{},{},command.value.m_CommandBufferFinishSubmitFence),"Header fault command submit failed");
        VansTransparencyFrameStatus status{};
        status.frameNumber=707u;status.captureErrors=0x1234u;
        Check(!resources.ReadFrameStatus(0u,serial,status,error) && !error.empty() &&
            status.frameNumber==707u && status.captureErrors==0x1234u,
            "A GPU-corrupted frame tag/count was accepted or changed the caller output");
    }
    auto retained=resources.RetainFrameSlot(0u);
    resources.ShutdownAtIdle();
    Check(allocator.QueryMemorySnapshot().allocationCount==baseline+4u,"Frame feedback escaped its native lease");
    retained.reset();
    Check(allocator.QueryMemorySnapshot().allocationCount==baseline,"Frame status readback leaked");
    std::cout<<"TRANSPARENCY_FRAME_STATUS_READBACK_GPU_PASS configurations=4 frames=56 slots=2 windows=7 snapshotBoundary="
        <<VansTransparencyMaximumFrameStatusSnapshots<<" exhaustionRejected=1 nextFrameRecovered=1 headerCorruptionRejected=5 sharedWorkspace=1 feedbackIsolation=1 leases=4\n";
}

void TestResources(VansVKDevice& device)
{
    auto& allocator = VansVKMemoryAllocator::Get();
    const auto baseline = allocator.QueryMemorySnapshot();
    const auto originalConfig = device.GetTransparencyConfig();
    const auto applied = device.ApplyRenderSettingsAtSafePoint(VansTransparencyConfig{true, 32u});
    Check(applied.accepted && device.GetTransparencyConfig().enabled &&
        allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount,
        "An empty scene could not change transparency strategy without allocating capture pools");
    const auto rejectedConfiguration = device.ApplyRenderSettingsAtSafePoint(VansTransparencyConfig{false, 0u});
    Check(!rejectedConfiguration.accepted && device.GetTransparencyConfig().enabled &&
        device.GetTransparencyConfig().captureBudgetMiB == 32u,
        "Rejected transparency configuration changed the active backend strategy");
    const auto restored = device.ApplyRenderSettingsAtSafePoint(originalConfig);
    Check(restored.accepted, restored.error);
    VansTransparencyCaptureResources resources;
    std::string error;
    VansTransparencyCaptureRequest request{17u, 17u, 0u, 0u, 2u, 0u};
    Check(resources.ConfigureAtIdle(device, request, error), error);
    Check(resources.GetFrameSlotCount() == 2 && resources.GetLayout()->workspaceBytes == 0 &&
        !resources.GetBuffer(0, VansTransparencyCaptureBuffer::Keys), "Empty view allocated GPU capture storage");
    Check(allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount, "Empty capture changed VMA allocations");
    Check(!resources.GetParameters(VANS_TRANSPARENCY_MODE_MARK), "Empty capture exposed dispatch parameters without storage");
    request.activeTileCapacity = 4u; request.protectedRecordCapacity = 9u; request.captureBudgetBytes = 1u << 20u;
    Check(resources.ConfigureAtIdle(device, request, error), error);
    Check(allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount + 3u,
        "Capture did not allocate one three-buffer GPU workspace");
    const auto firstKeys = resources.GetBuffer(0, VansTransparencyCaptureBuffer::Keys)->GetNativeBuffer();
    const auto secondKeys = resources.GetBuffer(1, VansTransparencyCaptureBuffer::Keys)->GetNativeBuffer();
    Check(firstKeys == secondKeys, "Capture duplicated graphics-queue workspace by frame slot");
    for(const auto role:{VansTransparencyCaptureBuffer::Metadata,VansTransparencyCaptureBuffer::Records})
        Check(resources.GetBuffer(0u,role)->GetNativeBuffer()==resources.GetBuffer(1u,role)->GetNativeBuffer(),
            "Capture role did not use the shared workspace");
    const auto validBytes = resources.GetLayout()->workspaceBytes;
    auto rejected = request; rejected.captureBudgetBytes = validBytes - 1u;
    Check(!resources.ConfigureAtIdle(device, rejected, error) && !error.empty() &&
        resources.GetBuffer(0, VansTransparencyCaptureBuffer::Keys)->GetNativeBuffer() == firstKeys,
        "Budget failure changed the published GPU resource set");
    rejected = request; rejected.frameSlotCount = 3;
    Check(!resources.ConfigureAtIdle(device, rejected, error) &&
        resources.GetBuffer(1, VansTransparencyCaptureBuffer::Keys)->GetNativeBuffer() == secondKeys,
        "Unsupported frame count changed the published resources");
    Check(resources.ConfigureAtIdle(device, request, error) &&
        resources.GetBuffer(0, VansTransparencyCaptureBuffer::Keys)->GetNativeBuffer() == firstKeys,
        "Unchanged configuration unnecessarily recreated GPU storage");
    const auto parameters = resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
    Check(parameters && parameters->width == 17u && parameters->tileCount == 4u && parameters->frontKeyCapacity == 3072u &&
        parameters->metadataStatsOffset == VANS_TRANSPARENCY_METADATA_HEADER_WORDS+request.activeTileCapacity+parameters->tileCount &&
        parameters->protectedCountOffset == parameters->metadataStatsOffset+VANS_TRANSPARENCY_METADATA_STATS_WORDS &&
        !resources.GetParameters(VANS_TRANSPARENCY_MODE_COUNT_RECORDS + 1u) &&
        !resources.GetParameters(VANS_TRANSPARENCY_MODE_SELECT_DEPTH, VANS_TRANSPARENCY_FRONT_LAYER_COUNT),
        "Capture parameter ABI or mode/rank rejection is inconsistent with the allocated storage");
    Check(!resources.GetBuffer(2, VansTransparencyCaptureBuffer::Keys) && !resources.RetainFrameSlot(2),
        "Invalid frame slot was silently redirected");
    ReadClearedSlots(device, resources);
    auto retained = resources.RetainFrameSlot(0);
    auto retainedSecond = resources.RetainFrameSlot(1);
    Check(retained.has_value() && retainedSecond.has_value(), "Capture frame native lease acquisition failed");
    resources.ShutdownAtIdle();
    Check(!resources.GetLayout() && resources.GetFrameSlotCount() == 0 &&
        allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount + 3u,
        "Capture leases did not retain shared storage");
    retainedSecond.reset();
    Check(allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount + 3u,
        "Retiring one slot released another slot's shared workspace");
    retained.reset();
    Check(allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount,
        "Capture slot allocations leaked after the last reader retired");
    request.width = 32; request.height = 16; request.activeTileCapacity = 2; request.protectedRecordCapacity = 1;
    Check(resources.ConfigureAtIdle(device, request, error), error);
    ReadClearedSlots(device, resources);
    request.protectedRecordCapacity = 0u;
    Check(resources.ConfigureAtIdle(device, request, error), error);
    const auto fullMetadata = resources.GetBuffer(0u, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer();
    const auto fullMetadataBytes = resources.GetLayout()->metadataBytes;
    const auto fullSlotBytes = resources.GetLayout()->workspaceBytes;
    request.depthPeeling = true;
    request.captureBudgetBytes = fullSlotBytes;
    Check(!resources.ConfigureAtIdle(device, request, error) &&
        resources.GetBuffer(0u, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer() == fullMetadata &&
        resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE)->peelCursorOffset == 0u,
        "Failed peeling-state expansion changed a live full-retention allocation");
    request.captureBudgetBytes = 1u << 20u;
    Check(resources.ConfigureAtIdle(device, request, error) &&
        resources.GetBuffer(0u, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer() != fullMetadata &&
        resources.GetLayout()->metadataBytes > fullMetadataBytes &&
        resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE)->peelCursorOffset != 0u &&
        !resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE, 0u, 1u, 1u) &&
        !resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE, 0u, 0u, 0u),
        "Strategy-only reconfiguration reused an undersized metadata buffer or admitted an invalid peel");
    ReadClearedSlots(device, resources);
    request.depthPeeling = false;
    Check(resources.ConfigureAtIdle(device, request, error) && resources.GetLayout()->metadataBytes == fullMetadataBytes &&
        resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE)->peelCursorOffset == 0u,
        "Returning to complete retention preserved unowned peeling storage");
    ReadClearedSlots(device, resources);
    request.activeTileCapacity = 0; request.protectedRecordCapacity = 0; request.captureBudgetBytes = 0;
    Check(resources.ConfigureAtIdle(device, request, error) &&
        allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount, "Empty transition retained capture storage");
    resources.ShutdownAtIdle(); resources.ShutdownAtIdle();
    Check(allocator.QueryMemorySnapshot().allocationCount == baseline.allocationCount, "Capture double shutdown changed ownership");
    std::cout << "TRANSPARENCY_CAPTURE_RESOURCES_GPU_PASS slots=2 workspaceBuffers=3 clearReadback=4 atomicRejection=3 strategySwitch=2 retainedSlot=3 leaks=0\n";
}

void TestSameFrameMeasurement(VansVKDevice& backend)
{
    constexpr std::uint32_t width=35u,height=19u;
    auto& device=backend.GetLogicDevice();VansTransparencyCaptureResources resources;
    VansTransparencyCaptureRequest request;request.width=width;request.height=height;request.frameSlotCount=2u;
    request.activeTileCapacity=6u;request.protectedRecordCapacity=1024u;request.captureBudgetBytes=1u<<20u;
    request.queries = {6u, 7u, false, 0u, 0u, 4096u};
    request.residentQueries = true;
    std::string error;Check(resources.ConfigureAtIdle(backend,request,error),error);
    Check(resources.ConfigureMeasurementAtIdle(backend,width,height,1u<<20u,error),error);
    constexpr VkDeviceSize pixelResultBytes = 3u * sizeof(glm::uvec4);
    Raster raster(backend);
    raster.Initialize(resources, 0u, width * height * pixelResultBytes);
    constexpr std::uint32_t tileCount = 6u;
    constexpr VkDeviceSize word = sizeof(std::uint32_t);
    constexpr VkDeviceSize resolveResultOffset = 4u * word;
    constexpr VkDeviceSize feedbackBytes = resolveResultOffset + 2u * pixelResultBytes;
    Readback windowFeedback(device);
    Check(windowFeedback.value.CreatVulkanBuffer(device, feedbackBytes, VK_FORMAT_UNDEFINED,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) &&
        windowFeedback.value.PersistentMap(), "Measured window feedback allocation failed");
    const std::vector<RasterSurface> frozen{{.2f,1u,{1.f,.2f,.1f,.5f}},
        {.3f,2u,{.1f,1.f,.2f,.8f},(VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY)},
        {.4f,3u,{.2f,.1f,1.f,.5f},VANS_TRANSPARENCY_KIND_HAIR,.7f},
        {.8f,4u,{1.f,.4f,.1f,.4f}}, {.1f,5u,{.3f,.2f,.7f,0.f},(VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY)},
        {.625f,6u,{.4f,.6f,.8f,.2f},VANS_TRANSPARENCY_KIND_PARTICLE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY}};
    const auto prepareWindow = [&](VansVKCommandBuffer& command, VansTransparencyMeasuredWindowParamsGPU window, std::uint32_t groups)
    {
        raster.Dispatch(command, raster.prepareMeasuredWindow, &window, sizeof(window), groups);
        raster.AllocateProtected(command, resources);
        window.operation = VANS_TRANSPARENCY_WINDOW_DISPATCH;
        raster.Dispatch(command, raster.prepareMeasuredWindow, &window, sizeof(window), 1u);
        VkMemoryBarrier indirectReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        indirectReady.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        indirectReady.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, {indirectReady});
    };
    const auto sortWindow = [&](VansVKCommandBuffer& command, const VansTransparencyMeasuredWindowParamsGPU& window,
        const VansTransparencyCaptureParamsGPU& frame)
    {
        const auto native = command.GetVKCommandBuffer();
        vkCmdBindPipeline(native, VK_PIPELINE_BIND_POINT_COMPUTE, raster.sort);
        vkCmdBindDescriptorSets(native, VK_PIPELINE_BIND_POINT_COMPUTE, raster.layout, 0, 1, &raster.set, 0, nullptr);
        vkCmdPushConstants(native, raster.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
            0, sizeof(frame), &frame);
        vkCmdDispatchIndirect(native, resources.GetMeasurementBuffer()->GetNativeBuffer(), VkDeviceSize(window.indirectOffset) * word);
        raster.Barrier(command);
    };
    const auto selectTiles = [&](VansVKCommandBuffer& command, VansTransparencyMeasuredWindowParamsGPU window)
    {
        window.operation = VANS_TRANSPARENCY_WINDOW_BUDGET_TILES;
        raster.Dispatch(command, raster.prepareMeasuredWindow, &window, sizeof(window), tileCount);
        window.operation = VANS_TRANSPARENCY_WINDOW_CHOOSE_TILES;
        raster.Dispatch(command, raster.prepareMeasuredWindow, &window, sizeof(window), 1u);
    };
    VansTransparencyWindowAdmission baselineAdmission;
    for(unsigned trial=0u;trial<13u;++trial)
    {
        const std::uint32_t slot=trial%2u;const std::uint64_t serial=(1ull<<40u)+trial+1u;
        auto counted=frozen;if(trial==1u)counted.erase(counted.begin());
        if(trial==6u)counted.clear();
        raster.captureScissor=trial==5u ? VkRect2D{{32,16},{3u,3u}} : VkRect2D{{0,0},{width,height}};
        raster.frameSlot = slot;
        Command measurement(backend);
        Check(measurement.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) &&
            resources.RecordMeasurementBegin(slot,serial,7u,measurement.value),"Measurement command begin failed");
        const auto parameters=resources.GetMeasurementParameters();Check(parameters.has_value(),"Measurement parameters unavailable");
        raster.Draw(measurement.value,*parameters,counted);
        if(trial==7u)
        {
            VkMemoryBarrier activityReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};activityReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            activityReady.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            measurement.value.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{activityReady});
            vkCmdFillBuffer(measurement.value.GetVKCommandBuffer(),resources.GetMeasurementBuffer()->GetNativeBuffer(),
                std::uint64_t(parameters->activeTileListOffset)*4u,4u,0x40000000u);
        }
        Check(resources.RecordMeasurementReadback(measurement.value) && measurement.value.EndCommandBufferRecord() &&
            VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,{measurement.value.GetVKCommandBuffer()},{},{},
                measurement.value.m_CommandBufferFinishSubmitFence),"Measurement submit/readback failed");
        VansTransparencyCaptureMeasurement actual;
        if(trial==7u)
        {
            actual.pixelCounts={12345u};
            Check(!resources.ReadMeasurement(slot,serial,actual,error) && actual.pixelCounts==std::vector<std::uint32_t>{12345u},
                "Invalid GPU activity flag was admitted or changed caller state");
            continue;
        }
        Check(resources.ReadMeasurement(slot,serial,actual,error),error);
        std::uint64_t total=0u;std::vector<std::uint32_t> glass(6u);
        for(std::uint32_t y=0u;y<height;++y)for(std::uint32_t x=0u;x<width;++x)
        {
            unsigned count=0u;
            for(const auto& surface:counted)
                if((trial!=5u || (x>=32u && y>=16u)) && surface.depth<=.625f && surface.material.a>0.f && (x+y+surface.token)%5u)
                {++count;if((surface.kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY) != 0u)++glass[(y/16u)*3u+x/16u];}
            const auto tile=(y/16u)*3u+x/16u;
            const auto page=std::lower_bound(actual.activeTiles.begin(),actual.activeTiles.end(),tile);
            const auto observed=page!=actual.activeTiles.end() && *page==tile ?
                actual.pixelCounts[std::size_t(page-actual.activeTiles.begin())*256u+(y%16u)*16u+x%16u] : 0u;
            Check(observed==count,"Production sparse fragment count differs from independent depth/discard oracle");total+=count;
        }
        Check(actual.queryTileCounts==glass,"Measurement Glass demand was coupled to Hair/all-surface count");
        if(trial==5u)Check(actual.activeTiles==std::vector<std::uint32_t>{5u} && actual.pixelCounts.size()==256u,"Odd boundary ROI retained empty full-view measurement pages");
        if(trial==6u)Check(actual.activeTiles.empty() && actual.pixelCounts.empty(),"All-discard measurement retained pixel pages");
        auto preserved=actual;
        Check(!resources.ReadMeasurement(slot^1u,serial,actual,error) && !resources.ReadMeasurement(slot,serial-1u,actual,error) &&
            actual.pixelCounts==preserved.pixelCounts,"A stale measurement was accepted or changed caller state");
        auto coarse=VansTransparencyCaptureWorkload::Build(width,height,{{0u,0u,width,height,7u,true}},error);
        auto workload=coarse->WithMeasurement(std::move(actual),serial,slot,error);Check(workload.has_value(),error);
        auto counts=workload->MeasuredWindowPages({0u,0u,width,height},request.activeTileCapacity,error);Check(counts.has_value(),error);
        Check(counts->records==total,"Measured replay window omitted its source records");
        Command capture(backend);
        Check(capture.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) &&
            resources.RecordBeginFrameStatus(slot,serial,capture.value) && resources.RecordClear(slot,capture.value),
            "Measured Capture setup failed");
        if (trial == 8u)
            raster.captureScissor = {{1, 2}, {width - 1u, height - 2u}};
        const auto& scissor = raster.captureScissor;
        const VansTransparencyCaptureWindow region{static_cast<std::uint32_t>(scissor.offset.x),
            static_cast<std::uint32_t>(scissor.offset.y), scissor.extent.width, scissor.extent.height};
        const auto expectedWindow = workload->MeasuredWindowPages(region, request.activeTileCapacity, error);
        Check(expectedWindow.has_value(), error);
        const bool checkAdmission = trial != 8u;
        auto window = resources.GetMeasuredWindowParameters(region, 2u, 65535u, checkAdmission);
        Check(window.has_value(), "Measured Capture input unavailable");
        if (trial == 9u) window->queryCapacity = 0u;
        if (trial == 10u) window->protectedCapacity = 0u;
        if (trial == 11u) window->pageCapacity = 1u;
        if (trial == 12u)
        {
            vkCmdFillBuffer(capture.value.GetVKCommandBuffer(), resources.GetMeasurementBuffer()->GetNativeBuffer(),
                VkDeviceSize(window->measurementQueryOffset) * word, word, UINT32_MAX);
            VkMemoryBarrier corruptQuery{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            corruptQuery.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            corruptQuery.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            capture.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, {corruptQuery});
        }
        prepareWindow(capture.value, *window, trial == 5u ? 1u : tileCount);
        auto rendered=frozen;if(trial==2u)rendered.erase(rendered.begin());
        if(trial==6u)rendered.clear();
        if(trial==3u)rendered.push_back({.25f,99u,{.5f,.5f,.5f,.5f}});
        const auto frame=*resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        raster.Draw(capture.value,frame,rendered);
        sortWindow(capture.value, *window, frame);
        const auto native = capture.value.GetVKCommandBuffer();
        VkMemoryBarrier copyReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        copyReady.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        copyReady.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        capture.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {copyReady});
        const VkBufferCopy metadataCopies[]{
            {VANS_TRANSPARENCY_METADATA_HEADER_WORDS * word, 0u, tileCount * word},
            {VkDeviceSize(frame.activeTileListOffset) * word, tileCount * word, tileCount * word},
            {VkDeviceSize(frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_ACTIVE_PAGES) * word, 2u * tileCount * word, word}};
        vkCmdCopyBuffer(native, resources.GetBuffer(slot, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer(),
            windowFeedback.value.GetNativeBuffer(), 3u, metadataCopies);
        const VkBufferCopy indirectCopy{VkDeviceSize(window->indirectOffset) * word, (2u * tileCount + 1u) * word, 3u * word};
        vkCmdCopyBuffer(native, resources.GetMeasurementBuffer()->GetNativeBuffer(),
            windowFeedback.value.GetNativeBuffer(), 1u, &indirectCopy);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        capture.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {host});
        Check(resources.RecordFrameStatus(slot,serial,capture.value,checkAdmission) && capture.value.EndCommandBufferRecord() &&
            VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,{capture.value.GetVKCommandBuffer()},{},{},
                capture.value.m_CommandBufferFinishSubmitFence),"Measured Capture submit failed");
        windowFeedback.value.InvalidateMappedRange(0u, feedbackBytes);
        const auto* words = static_cast<const std::uint32_t*>(windowFeedback.value.GetMappedPtr());
        const auto expectedPages = static_cast<std::uint32_t>(expectedWindow->activeTiles.size());
        Check(words[2u * tileCount] == expectedPages, "Measured Capture published the wrong page count");
        std::uint32_t mappedPages = 0u;
        for (std::uint32_t tile = 0u; tile < tileCount; ++tile)
        {
            const auto page = words[tile];
            if (expectedWindow->pages[tile] == VANS_TRANSPARENCY_EMPTY_KEY)
                Check(page == VANS_TRANSPARENCY_EMPTY_KEY, "Empty tile has a Capture page");
            else if (trial == 11u && page == VANS_TRANSPARENCY_EMPTY_KEY)
                continue;
            else
            {
                Check(page < expectedPages && words[tileCount + page] == tile, "Capture page map and inverse disagree");
                ++mappedPages;
            }
        }
        Check(mappedPages == (trial == 11u ? 1u : expectedPages), "Unexpected admitted Capture page count");
        const auto groups = trial >= 9u ? 0u :
            expectedPages * SortGroupsPerTile;
        Check(words[2u * tileCount + 1u] == std::min(groups, 2u) &&
            words[2u * tileCount + 2u] == (groups ? groups / 2u : 1u) &&
            words[2u * tileCount + 3u] == 1u, "Measured Capture produced incorrect indirect sort dimensions");
        VansTransparencyFrameStatus status;Check(resources.ReadFrameStatus(slot,serial,status,error),error);
        Check(status.HasErrors() == ((trial >= 1u && trial <= 3u) || trial >= 9u),
            "Measured Capture rejection or recovery failed");
        const auto expectedAdmission = !checkAdmission ? VANS_TRANSPARENCY_ADMISSION_UNCHECKED :
            trial == 12u ? VANS_TRANSPARENCY_ADMISSION_INVALID :
            trial >= 9u ? VANS_TRANSPARENCY_ADMISSION_OVER_CAPACITY : VANS_TRANSPARENCY_ADMISSION_READY;
        Check(status.admission.status == expectedAdmission, "GPU admission misclassified input or budget");
        if (checkAdmission && trial != 12u)
            Check(status.admission.pages == expectedPages && status.admission.queries == workload->QueryCapacity().maximumQueryRecords &&
                (trial == 11u || status.admission.protectedRecords == workload->ProtectedRecordCountUpperBound()),
                "GPU admission demand disagrees with the independent measured window");
        if (trial == 0u) baselineAdmission = status.admission;
    }

    constexpr std::uint32_t slot = 0u;
    constexpr std::uint64_t serial = (1ull << 40u) + 30u;
    raster.frameSlot = slot;
    raster.captureScissor = {{0, 0}, {width, height}};
    const auto submitResident = [&](std::uint64_t frameNumber, bool rejectQueries)
    {
        Command command(backend);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT), "Resident command begin failed");
        Check(resources.RecordMeasurementBegin(slot, frameNumber, 7u, command.value), "GPU-only Count begin failed");
        raster.Draw(command.value, *resources.GetMeasurementParameters(), frozen);
        Check(resources.RecordBeginFrameStatus(slot, frameNumber, command.value) &&
            resources.RecordClear(slot, command.value), "GPU-only Capture begin failed");
        auto window = resources.GetMeasuredWindowParameters({0u, 0u, width, height}, 2u, 65535u, true);
        Check(window.has_value(), "GPU-only measured window missing");
        if (rejectQueries) window->queryCapacity = 0u;
        else selectTiles(command.value, *window);
        prepareWindow(command.value, *window, tileCount);
        const auto frame = *resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        raster.Draw(command.value, frame, frozen);
        sortWindow(command.value, *window, frame);
        Check(resources.RecordFrameStatus(slot, frameNumber, command.value, true) && command.value.EndCommandBufferRecord() &&
            VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(), device, {command.value.GetVKCommandBuffer()}, {}, {},
                command.value.m_CommandBufferFinishSubmitFence), "GPU-only Count/Capture submit failed");
        VansTransparencyFrameStatus status;
        Check(resources.ReadFrameStatus(slot, frameNumber, status, error), error);
        return status;
    };
    const auto checkResident = [&](const VansTransparencyFrameStatus& status)
    {
        Check(!status.HasErrors() && status.admission.status == VANS_TRANSPARENCY_ADMISSION_READY &&
            status.admission.pages == baselineAdmission.pages && status.admission.protectedRecords == baselineAdmission.protectedRecords &&
            status.admission.queries == baselineAdmission.queries, "GPU-only Count/Capture differs from the measured oracle");
    };
    checkResident(submitResident(serial, false));
    const auto rejected = submitResident(serial + 1u, true);
    Check(rejected.admission.status == VANS_TRANSPARENCY_ADMISSION_OVER_CAPACITY && rejected.HasErrors(),
        "Diagnostic admission without budget selection did not detect query overflow");
    checkResident(submitResident(serial + 2u, false));

    // A farther tile deliberately has the lower tile index. Admission must use
    // measured depth, and the subsequent Capture and Sort use the selected map.
    enum class LimitedPool { Pages, Protected, Queries };
    auto frameNumber = serial + 3u;
    for (const auto pool : {LimitedPool::Pages, LimitedPool::Protected, LimitedPool::Queries})
    {
        Command command(backend);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) &&
            resources.RecordMeasurementBegin(slot, frameNumber++, 7u, command.value),
            "Bounded transparency measurement begin failed");
        const std::vector<RasterSurface> farTile{
            {.42f, 1u, {1.f, .2f, .1f, .5f}, VANS_TRANSPARENCY_KIND_SURFACE | VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY},
            {.48f, 3u, {1.f, .2f, .1f, .5f}}, {.53f, 4u, {1.f, .2f, .1f, .5f}},
            {.6f, 5u, {1.f, .2f, .1f, .5f}}};
        const std::vector<RasterSurface> nearTile{{.2f, 2u, {.1f, 1.f, .2f, .5f}}};
        const auto drawTiles = [&](const VansTransparencyCaptureParamsGPU& frame)
        {
            raster.captureScissor = {{0, 0}, {16u, 16u}};
            raster.Draw(command.value, frame, farTile);
            raster.captureScissor = {{16, 0}, {16u, 16u}};
            raster.Draw(command.value, frame, nearTile);
        };
        drawTiles(*resources.GetMeasurementParameters());
        Check(resources.RecordClear(slot, command.value), "Bounded transparency workspace clear failed");
        auto window = resources.GetMeasuredWindowParameters({0u, 0u, width, height}, 2u, 65535u, true);
        Check(window.has_value(), "Bounded transparency window missing");
        if (pool == LimitedPool::Pages) window->pageCapacity = 1u;
        if (pool == LimitedPool::Protected) window->protectedCapacity = 0u;
        if (pool == LimitedPool::Queries) window->queryCapacity = 0u;
        selectTiles(command.value, *window);
        prepareWindow(command.value, *window, tileCount);
        const auto frame = *resources.GetParameters(VANS_TRANSPARENCY_MODE_CAPTURE);
        drawTiles(frame);
        sortWindow(command.value, *window, frame);
        const auto resolveState = static_cast<std::uint32_t>(resources.GetLayout()->resolveStateOffsetWords);
        raster.Dispatch(command.value, raster.resolve, &resolveState, sizeof(resolveState), width * height, width);

        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {ready});
        const VkBufferCopy copies[]{
            {VANS_TRANSPARENCY_METADATA_HEADER_WORDS * word, 0u, 2u * word},
            {VkDeviceSize(frame.metadataStatsOffset + VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS) * word,
                2u * word, word}};
        vkCmdCopyBuffer(command.value.GetVKCommandBuffer(),
            resources.GetBuffer(slot, VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer(),
            windowFeedback.value.GetNativeBuffer(), 2u, copies);
        const VkBufferCopy pixels[]{
            {0u, resolveResultOffset, pixelResultBytes},
            {16u * pixelResultBytes, resolveResultOffset + pixelResultBytes, pixelResultBytes}};
        vkCmdCopyBuffer(command.value.GetVKCommandBuffer(), raster.resolvedOutput.GetNativeBuffer(),
            windowFeedback.value.GetNativeBuffer(), 2u, pixels);
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {ready});
        Check(command.value.EndCommandBufferRecord() &&
            VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(), device,
                {command.value.GetVKCommandBuffer()}, {}, {}, command.value.m_CommandBufferFinishSubmitFence),
            "Bounded transparency GPU submit failed");
        windowFeedback.value.InvalidateMappedRange(0u, feedbackBytes);
        const auto* result = static_cast<const std::uint32_t*>(windowFeedback.value.GetMappedPtr());
        Check(result[0] == VANS_TRANSPARENCY_EMPTY_KEY && result[1] == 0u && result[2] == 0u,
            "Bounded transparency failed to retain and sort the nearer tile");
        const auto* pixelsResult = reinterpret_cast<const glm::uvec4*>(
            static_cast<const unsigned char*>(windowFeedback.value.GetMappedPtr()) + resolveResultOffset);
        Check(pixelsResult[1].y == 0u && pixelsResult[4].x == 1u && pixelsResult[4].y == 1u &&
            pixelsResult[5].x == 2u && pixelsResult[0] != pixelsResult[3],
            "Bounded transparency did not resolve the nearer layer over the unchanged background");
    }
    std::cout<<"TRANSPARENCY_SAME_FRAME_MEASUREMENT_GPU_PASS oddExtent=35x19 slots=2 depthAlphaOracle=1 glassIsolation=1 "
        "staleFrameSlot=2 negativeCaptureCounts=3 sparseBoundary=1 clippedWindow=1 empty=1 invalidActivity=1 indirectSort=1 "
        "overCapacity=3 invalidAdmission=1 singleSubmitNoHostCount=1 recovery=2 boundedNearTile=3\n";
}

void TestPackedAdmissionRasterOrder(VansVKDevice& backend)
{
    constexpr std::uint32_t tileSize = VANS_TRANSPARENCY_TILE_SIZE;
    constexpr std::uint32_t tileCount = 70u;
    constexpr std::uint32_t tailWidth = 11u;
    constexpr std::uint32_t width = (tileCount - 1u) * tileSize + tailWidth;
    constexpr VkDeviceSize wordSize = sizeof(std::uint32_t);
    constexpr VkDeviceSize bytes = tileCount * wordSize;
    constexpr std::uint32_t selected = 0x80000000u;
    auto& device = backend.GetLogicDevice();
    VansTransparencyCaptureResources resources;
    const VansTransparencyCaptureRequest request{width, tileSize, tileCount, 0u, 1u, 16u << 20u};
    std::string error;
    Check(resources.ConfigureAtIdle(backend, request, error), error);
    Check(resources.ConfigureMeasurementAtIdle(backend, width, tileSize, 1u << 20u, error), error);
    Raster raster(backend);
    raster.Initialize(resources, 0u);
    Readback feedback(device);
    Check(feedback.value.CreatVulkanBuffer(device, bytes, VK_FORMAT_UNDEFINED, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) && feedback.value.PersistentMap(),
        "Packed admission readback allocation failed");
    const std::vector<RasterSurface> surfaces{{.42f, 1u, {1.f, .2f, .1f, .5f}}};
    for (const std::uint32_t first : {31u, 32u})
    {
        Command command(backend);
        Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) &&
            resources.RecordMeasurementBegin(0u, first, 1u, command.value), "Packed admission measurement begin failed");
        for (const auto tile : {first, first + 1u, tileCount - 1u})
        {
            raster.captureScissor = {{static_cast<std::int32_t>(tile * tileSize), 0},
                {tile == tileCount - 1u ? tailWidth : tileSize, tileSize}};
            raster.Draw(command.value, *resources.GetMeasurementParameters(), surfaces);
        }
        Check(resources.RecordClear(0u, command.value), "Packed admission capture clear failed");
        auto window = resources.GetMeasuredWindowParameters({0u, 0u, width, tileSize}, 65535u, 65535u, true, true);
        Check(window.has_value(), "Packed admission window missing");
        // With the alpha mask, 360 records fit a full tile plus the tail. Two full tiles need over 400.
        window->packedRecordCapacity = 360u;
        window->operation = VANS_TRANSPARENCY_WINDOW_BUDGET_TILES;
        raster.Dispatch(command.value, raster.prepareMeasuredWindow, &*window, sizeof(*window), tileCount);
        window->operation = VANS_TRANSPARENCY_WINDOW_CHOOSE_TILES;
        raster.Dispatch(command.value, raster.prepareMeasuredWindow, &*window, sizeof(*window), 1u);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {barrier});
        const VkBufferCopy copy{window->measurementActivityOffset * wordSize, 0u, bytes};
        vkCmdCopyBuffer(command.value.GetVKCommandBuffer(), resources.GetMeasurementBuffer()->GetNativeBuffer(),
            feedback.value.GetNativeBuffer(), 1u, &copy);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        command.value.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, {barrier});
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),
            device, {command.value.GetVKCommandBuffer()}, {}, {}, command.value.m_CommandBufferFinishSubmitFence),
            "Packed admission submit failed");
        feedback.value.InvalidateMappedRange(0u, bytes);
        const auto* activity = static_cast<const std::uint32_t*>(feedback.value.GetMappedPtr());
        for (std::uint32_t tile = 0; tile < tileCount; ++tile)
        {
            Check(((activity[tile] & selected) != 0u) == (tile == first || tile == tileCount - 1u) &&
                (activity[tile] != 0u) == (tile == first || tile == first + 1u || tile == tileCount - 1u),
                "Packed admission did not preserve raster order across sparse tile groups");
        }
    }
    std::cout << "TRANSPARENCY_PACKED_ADMISSION_RASTER_ORDER_GPU_PASS tiles=70 frames=2 partialTail=1\n";
}

void TestRasterCoverageProof(VansVKDevice& backend,unsigned skinVariant)
{
    auto& device=backend.GetLogicDevice();
    VansTransparencyCaptureResources resources;VansTransparencyCaptureRequest request;
    request.width=64;request.height=32;request.activeTileCapacity=8;request.frameSlotCount=1;request.captureBudgetBytes=1u<<20u;
    std::string error;Check(resources.ConfigureAtIdle(backend,request,error),error);
    Raster raster(backend);raster.Initialize(resources,0u);
    struct Owner
    {
        VkDevice device;VkDescriptorPool pool{};VkDescriptorSetLayout set{},emptySet{},skinSet{};VkPipelineLayout layout{};
        VkPipeline pipeline{};std::array<VkShaderModule,2> modules{};
        ~Owner()
        {
            vkDeviceWaitIdle(device);
            if(pipeline) vkDestroyPipeline(device,pipeline,nullptr);
            for(auto module:modules) if(module) vkDestroyShaderModule(device,module,nullptr);
            if(layout) vkDestroyPipelineLayout(device,layout,nullptr);
            if(pool) vkDestroyDescriptorPool(device,pool,nullptr);
            if(set) vkDestroyDescriptorSetLayout(device,set,nullptr);
            if(emptySet) vkDestroyDescriptorSetLayout(device,emptySet,nullptr);
            if(skinSet) vkDestroyDescriptorSetLayout(device,skinSet,nullptr);
        }
    } owner{device};
    constexpr unsigned staticCases=467,skinCases=128,cases=staticCases+skinCases;
    Readback input(device),output(device),skinIds(device),skinWeights(device),skinMatrices(device);
    for(auto* buffer:{&input,&output})
        Check(buffer->value.CreatVulkanBuffer(device,buffer==&input ? cases*8u*sizeof(glm::vec4) : cases*5u*sizeof(unsigned),
            VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            buffer->value.PersistentMap(),"Coverage probe buffer allocation failed");
    const std::array<VkDescriptorSetLayoutBinding,2> bindings{{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}}};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setInfo.bindingCount=2;setInfo.pBindings=bindings.data();
    Check(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&owner.set)==VK_SUCCESS,"Coverage descriptor layout failed");
    setInfo.bindingCount=0;setInfo.pBindings=nullptr;
    Check(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&owner.emptySet)==VK_SUCCESS,"Coverage empty descriptor layout failed");
    const std::array<VkDescriptorSetLayoutBinding,4> skinBindings{{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},{2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}}};
    setInfo.bindingCount=4;setInfo.pBindings=skinBindings.data();
    Check(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&owner.skinSet)==VK_SUCCESS,"Coverage skin descriptor layout failed");
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,6};VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=2;pool.poolSizeCount=1;pool.pPoolSizes=&size;
    Check(vkCreateDescriptorPool(device,&pool,nullptr,&owner.pool)==VK_SUCCESS,"Coverage descriptor pool failed");
    VkDescriptorSet set{};VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=owner.pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&owner.set;
    Check(vkAllocateDescriptorSets(device,&allocate,&set)==VK_SUCCESS,"Coverage descriptor allocation failed");
    const std::array<VkDescriptorBufferInfo,2> buffers{{{output.value.GetNativeBuffer(),0,output.value.GetBufferSize()},{input.value.GetNativeBuffer(),0,input.value.GetBufferSize()}}};
    std::array<VkWriteDescriptorSet,2> writes{};
    for(unsigned i=0;i<2;++i) { writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=set;writes[i].dstBinding=i;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].descriptorCount=1;writes[i].pBufferInfo=&buffers[i]; }
    vkUpdateDescriptorSets(device,2,writes.data(),0,nullptr);
    const std::vector<glm::mat4> bones{
        glm::translate(glm::mat4(1),glm::vec3(.15f,-.12f,.03f))*std::nextafter(1.0f,0.0f),
        glm::rotate(glm::mat4(1),.17f,glm::normalize(glm::vec3(1,2,3)))*std::nextafter(1.0f,2.0f),
        glm::scale(glm::mat4(1),glm::vec3(.85f,1.13f,.95f))*.75f,
        glm::translate(glm::mat4(1),glm::vec3(-.1f,.16f,-.04f))*1.25f};
    double minimumSum=4.0,maximumSum=0.0;
    for(auto* buffer:{&skinIds,&skinWeights,&skinMatrices})
        Check(buffer->value.CreatVulkanBuffer(device,buffer==&skinMatrices ? (bones.size()+1u)*sizeof(glm::mat4) : 36u*sizeof(glm::vec4),
            VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
            buffer->value.PersistentMap(),"Coverage skin buffer allocation failed");
    std::memcpy(skinMatrices.value.GetMappedPtr(),bones.data(),bones.size()*sizeof(glm::mat4));
    static_cast<glm::mat4*>(skinMatrices.value.GetMappedPtr())[bones.size()]=glm::mat4(std::numeric_limits<float>::quiet_NaN());
    for(unsigned v=0;v<36;++v)
    {
        const glm::vec4 weights=(skinVariant ? glm::vec4(.4f,.6f,0,0) : glm::vec4(.13f,.27f,.31f,.29f))*(v%3==0 ? .5f : v%3==1 ? 1.0f : 2.0f);
        static_cast<glm::ivec4*>(skinIds.value.GetMappedPtr())[v]=skinVariant ? glm::ivec4(0,1,4,4) : glm::ivec4(0,1,2,3);
        static_cast<glm::vec4*>(skinWeights.value.GetMappedPtr())[v]=weights;
        const double sum=double(weights.x)+weights.y+weights.z+weights.w;
        minimumSum=std::min(minimumSum,sum);maximumSum=std::max(maximumSum,sum);
    }
    const auto skinBounds=VansRasterSkinningBounds::Build(bones,minimumSum,maximumSum);
    Check(skinBounds.has_value(),"Coverage skin controls did not obtain a bound");
    VkDescriptorSet skinSet{};allocate.pSetLayouts=&owner.skinSet;
    Check(vkAllocateDescriptorSets(device,&allocate,&skinSet)==VK_SUCCESS,"Coverage skin descriptor allocation failed");
    const std::array<VkDescriptorBufferInfo,4> skinBuffers{{{skinIds.value.GetNativeBuffer(),0,skinIds.value.GetBufferSize()},
        {skinMatrices.value.GetNativeBuffer(),0,skinMatrices.value.GetBufferSize()},{skinWeights.value.GetNativeBuffer(),0,skinWeights.value.GetBufferSize()},
        {skinMatrices.value.GetNativeBuffer(),0,skinMatrices.value.GetBufferSize()}}};
    std::array<VkWriteDescriptorSet,4> skinWrites{};
    for(unsigned i=0;i<4;++i) { skinWrites[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};skinWrites[i].dstSet=skinSet;skinWrites[i].dstBinding=i;
        skinWrites[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;skinWrites[i].descriptorCount=1;skinWrites[i].pBufferInfo=&skinBuffers[i]; }
    vkUpdateDescriptorSets(device,4,skinWrites.data(),0,nullptr);
    const std::array<VkDescriptorSetLayout,4> layouts{owner.set,owner.emptySet,owner.emptySet,owner.skinSet};
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT,0,128};VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=4;layout.pSetLayouts=layouts.data();layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&push;
    Check(vkCreatePipelineLayout(device,&layout,nullptr,&owner.layout)==VK_SUCCESS,"Coverage pipeline layout failed");
    const auto root=std::filesystem::current_path()/"Source/Tests/Shaders";
    owner.modules={raster.LoadShader(root/"RasterCoverageProbevert.spv"),raster.LoadShader(root/"RasterCoverageProbefrag.spv")};
    const std::array<VkPipelineShaderStageCreateInfo,2> stages{{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,owner.modules[0],"main",nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,owner.modules[1],"main",nullptr}}};
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo rasterState{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rasterState.lineWidth=1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    const VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dynamic.dynamicStateCount=2;dynamic.pDynamicStates=dynamicStates;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pipeline.stageCount=2;pipeline.pStages=stages.data();pipeline.pVertexInputState=&vertex;pipeline.pInputAssemblyState=&assembly;pipeline.pViewportState=&viewport;pipeline.pRasterizationState=&rasterState;pipeline.pMultisampleState=&samples;pipeline.pDepthStencilState=&depth;pipeline.pColorBlendState=&blend;pipeline.pDynamicState=&dynamic;pipeline.layout=owner.layout;pipeline.renderPass=raster.pass;
    Check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&pipeline,nullptr,&owner.pipeline)==VK_SUCCESS,"Coverage pipeline failed");
    std::array<std::array<glm::mat4,2>,cases> transforms{};
    std::array<std::optional<VansRasterPixelBounds>,cases> coverage{};
    auto* corners=static_cast<glm::vec4*>(input.value.GetMappedPtr());
    std::mt19937 random(0x35b9u);std::uniform_real_distribution<float> unit(-1,1);
    const std::array<glm::vec3,7> translations{{{100,0,-5},{-100,0,-5},{0,100,-5},{0,-100,-5},{0,0,5},{0,0,-200},{0,0,-.02f}}};
    unsigned proved=0;
    for(unsigned i=0;i<cases;++i)
    {
        const bool half=i%2;VansRenderOBB bounds;bounds.center=glm::vec3(.117f,-.083f,.019f);bounds.halfExtent=glm::vec3(i==6 ? .001f : .5f);bounds.valid=true;
        if(i==6) bounds.center=glm::vec3(0);
        const auto translation=i<7 ? translations[i] : i==7 ? glm::vec3(0,0,-3) : i==8 ? glm::vec3(0,0,-.1f) :
            i<103 ? glm::vec3(15*unit(random),10*unit(random),-20*unit(random)) : glm::vec3(2*unit(random),unit(random),-2-8*std::abs(unit(random)));
        auto model=glm::translate(glm::mat4(1),translation);
        if(i>8) { model=glm::rotate(model,unit(random)*3,glm::normalize(glm::vec3(1,2,3)));model=glm::scale(model,glm::vec3(i%2 ? -1.3f : 1.3f,.8f,1.1f));model[1][0]+=.2f; }
        auto view=i>8 ? glm::translate(glm::mat4(1),glm::vec3(.3f,-.2f,.1f)) : glm::mat4(1);
        if(i==463) { bounds.center={1024,2048,4096};bounds.halfExtent=glm::vec3(.125f);model=glm::translate(glm::mat4(1),glm::vec3(-1024,-2048,-4100)); }
        if(i==464) { model=glm::translate(glm::mat4(1),glm::vec3(1.e7f,0,-5));view=glm::translate(glm::mat4(1),glm::vec3(-1.e7f,0,0)); }
        if(i==465) model=glm::scale(glm::mat4(1),glm::vec3(1.e36f));
        if(i==466) model[0][0]=std::numeric_limits<float>::min()*.5f;
        auto projection=glm::perspective(glm::radians(63.f),2.f,.1f,100.f);projection[2][0]+=unit(random)/64;projection[2][1]+=unit(random)/32;
        transforms[i]={model,projection*view};
        const VansRasterBoundsProjector projector(model,view,projection,64,32,.1f,half);
        if(i>=staticCases)
        {
            const auto deformed=skinBounds->Deform({bounds.center-bounds.halfExtent,bounds.center+bounds.halfExtent,12u},half);
            Check(deformed.has_value(),"Coverage skin deformation failed");
            coverage[i]=VansRasterBoundsProjector(model,view,projection,64,32,.1f,false,skinBounds->HomogeneousScaleRange()).Project(*deformed);
        }
        else coverage[i]=i%4>1 ? projector.Project(VansRasterPrimitiveCluster{bounds.center-bounds.halfExtent,bounds.center+bounds.halfExtent,12u}) : projector.Project(bounds);
        const bool empty=coverage[i] && !coverage[i]->width;proved+=empty;
        if(i<7) Check(empty,"Explicit clipped GPU control did not obtain a proof");
        for(unsigned v=0;v<8;++v) corners[i*8+v]=glm::vec4(bounds.center+bounds.halfExtent*glm::vec3(v&1 ? 1 : -1,v&2 ? 1 : -1,v&4 ? 1 : -1),float(half)+float(i>=staticCases ? (skinVariant==2 ? 6 : 2) : 0));
    }
    auto* initial=static_cast<unsigned*>(output.value.GetMappedPtr());
    for(unsigned i=0;i<cases;++i) { initial[i*5]=0;initial[i*5+1]=initial[i*5+2]=UINT32_MAX;initial[i*5+3]=initial[i*5+4]=0; }
    Command command(backend);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Coverage command begin failed");
    const auto native=command.value.GetVKCommandBuffer();VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    command.value.PipelineBarrier(VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{ready});
    VkClearValue clear{};clear.depthStencil.depth=1;VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=raster.pass;begin.framebuffer=raster.framebuffer;begin.renderArea.extent={64,32};begin.clearValueCount=1;begin.pClearValues=&clear;
    vkCmdBeginRenderPass(native,&begin,VK_SUBPASS_CONTENTS_INLINE);vkCmdBindPipeline(native,VK_PIPELINE_BIND_POINT_GRAPHICS,owner.pipeline);vkCmdBindDescriptorSets(native,VK_PIPELINE_BIND_POINT_GRAPHICS,owner.layout,0,1,&set,0,nullptr);
    vkCmdBindDescriptorSets(native,VK_PIPELINE_BIND_POINT_GRAPHICS,owner.layout,3,1,&skinSet,0,nullptr);
    const VkViewport rasterViewport{0,32,64,-32,0,1};const VkRect2D scissor{{0,0},{64,32}};vkCmdSetViewport(native,0,1,&rasterViewport);vkCmdSetScissor(native,0,1,&scissor);
    for(unsigned i=0;i<cases;++i) { vkCmdPushConstants(native,owner.layout,VK_SHADER_STAGE_VERTEX_BIT,0,128,transforms[i].data());vkCmdDraw(native,36,1,0,i); }
    vkCmdEndRenderPass(native);VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};visible.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_HOST_READ_BIT;command.value.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{visible});
    Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Coverage command submit failed");
    const auto* fragments=static_cast<const unsigned*>(output.value.GetMappedPtr());unsigned covered=0,bounded=0,skinVisible=0,skinBounded=0;
    for(unsigned i=0;i<cases;++i)
    {
        const auto* actual=fragments+i*5u;
        if(coverage[i])
        {
            const auto& proof=*coverage[i];
            Check(proof.width || !actual[0],"CPU clipped proof discarded actual GPU fragments");
            if(actual[0])
            {
                Check(actual[1]>=proof.x && actual[2]>=proof.y && actual[3]<proof.x+proof.width && actual[4]<proof.y+proof.height,
                    "Actual Vulkan fragment escaped its conservative pixel rectangle");++bounded;skinBounded+=i>=staticCases;
            }
        }
        covered+=actual[0]!=0;skinVisible+=i>=staticCases && actual[0]!=0;
    }
    Check(fragments[7u*5]>0 && fragments[8u*5]>0 && proved>=7 && covered>300 && bounded>300,"Coverage GPU controls were vacuous");
    Check(skinVisible>90 && skinBounded>90,"Skin coverage GPU controls were vacuous");
    std::cout<<"TRANSPARENCY_SKIN_COVERAGE_GPU_PASS cases="<<skinCases<<" visible="<<skinVisible<<" bounded="<<skinBounded<<" productionSkinning=1 nonUnitWeightSums=1 halfPositions=1 skinVariant="<<skinVariant<<"\n";
    std::cout<<"TRANSPARENCY_CLIPPED_COVERAGE_GPU_PASS cases="<<cases<<" provedEmpty="<<proved<<" rasterVisible="<<covered<<" boundedVisible="<<bounded<<" depthClamp=0 halfPrecision=1 nearStraddleVisible=1 actualFragmentBounds=1\n";
}

void TestParticleMotionVertices(VansVKDevice& backend)
{
    auto& device=backend.GetLogicDevice();
    VansTransparencyCaptureResources resources;VansTransparencyCaptureRequest request;
    request.width=32;request.height=16;request.activeTileCapacity=2;request.frameSlotCount=1;request.captureBudgetBytes=1u<<20u;
    std::string error;Check(resources.ConfigureAtIdle(backend,request,error),error);
    Raster raster(backend);raster.Initialize(resources,0u);
    struct PipelineOwner
    {
        VkDevice device;VkDescriptorPool pool{};std::array<VkDescriptorSetLayout,2> sets{};VkPipelineLayout layout{};
        std::vector<VkPipeline> pipelines;std::vector<VkShaderModule> modules;
        ~PipelineOwner()
        {
            vkDeviceWaitIdle(device);
            for(auto pipeline:pipelines) vkDestroyPipeline(device,pipeline,nullptr);
            for(auto module:modules) vkDestroyShaderModule(device,module,nullptr);
            if(layout) vkDestroyPipelineLayout(device,layout,nullptr);
            if(pool) vkDestroyDescriptorPool(device,pool,nullptr);
            for(auto set:sets) if(set) vkDestroyDescriptorSetLayout(device,set,nullptr);
        }
    } owner{device};
    Readback camera(device),vertices(device),instances(device),history(device),probe(device);
    const auto buffer=[&](Readback& target,VkDeviceSize bytes,VkBufferUsageFlags usage)
    { Check(target.value.CreatVulkanBuffer(device,bytes,VK_FORMAT_UNDEFINED,usage,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) && target.value.PersistentMap(),"Particle motion probe buffer failed"); };
    buffer(camera,sizeof(VansCameraDataGPU),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    buffer(vertices,6u*sizeof(VansPolylineVertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    buffer(instances,sizeof(VansParticleInstanceData),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    buffer(history,256u,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    buffer(probe,32u*16u*sizeof(glm::vec4),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const std::array<VkDescriptorSetLayoutBinding,2> globals{{{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},{45,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}}};
    const std::array<VkDescriptorSetLayoutBinding,2> local{{{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr},{5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}}};
    for(unsigned i=0;i<2;++i)
    {
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};info.bindingCount=2;info.pBindings=i ? local.data() : globals.data();
        Check(vkCreateDescriptorSetLayout(device,&info,nullptr,&owner.sets[i])==VK_SUCCESS,"Particle motion descriptor layout failed");
    }
    const std::array<VkDescriptorPoolSize,2> sizes{{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3}}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=2;pool.poolSizeCount=2;pool.pPoolSizes=sizes.data();
    Check(vkCreateDescriptorPool(device,&pool,nullptr,&owner.pool)==VK_SUCCESS,"Particle motion descriptor pool failed");
    std::array<VkDescriptorSet,2> sets{};VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocation.descriptorPool=owner.pool;allocation.descriptorSetCount=2;allocation.pSetLayouts=owner.sets.data();
    Check(vkAllocateDescriptorSets(device,&allocation,sets.data())==VK_SUCCESS,"Particle motion descriptor sets failed");
    const auto* metadata=resources.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata);
    const std::array<VkDescriptorBufferInfo,4> descriptions{{{camera.value.GetNativeBuffer(),0,sizeof(VansCameraDataGPU)},
        {metadata->GetNativeBuffer(),0,sizeof(VansTransparencyCaptureParamsGPU)}, {history.value.GetNativeBuffer(),0,256u},{probe.value.GetNativeBuffer(),0,probe.value.GetBufferSize()}}};
    std::array<VkWriteDescriptorSet,4> writes{};
    for(unsigned i=0;i<4;++i)
    {
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=sets[i/2];writes[i].dstBinding=i==0 ? 0u : i==1 ? 45u : i==2 ? 4u : 5u;
        writes[i].descriptorType=i==0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].descriptorCount=1;writes[i].pBufferInfo=&descriptions[i];
    }
    vkUpdateDescriptorSets(device,4,writes.data(),0,nullptr);
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,96};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=2;layout.pSetLayouts=owner.sets.data();layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&push;
    Check(vkCreatePipelineLayout(device,&layout,nullptr,&owner.layout)==VK_SUCCESS,"Particle motion pipeline layout failed");
    const auto root=std::filesystem::current_path();owner.modules.push_back(raster.LoadShader(root/"Source/Tests/Shaders/ParticleMotionProbefrag.spv"));
    const std::array<const char*,4> programs{{"Particle/ParticleCapturevert.spv","ParticleCard/ParticleCardCapturevert.spv","ParticleSixWay/ParticleSixWayCapturevert.spv","ParticleRibbon/ParticleRibbonCapturevert.spv"}};
    for(unsigned kind=0;kind<4;++kind)
    {
        owner.modules.push_back(raster.LoadShader(root/"EngineAssets/Shaders"/programs[kind]));
        const std::array<VkPipelineShaderStageCreateInfo,2> stages{{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,owner.modules.back(),"main",nullptr},{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,owner.modules.front(),"main",nullptr}}};
        std::array<VkVertexInputBindingDescription,2> bindings{{{0,16,VK_VERTEX_INPUT_RATE_VERTEX},{1,sizeof(VansParticleInstanceData),VK_VERTEX_INPUT_RATE_INSTANCE}}};
        std::vector<VkVertexInputAttributeDescription> attributes{{0,0,VK_FORMAT_R32G32_SFLOAT,0},{1,0,VK_FORMAT_R32G32_SFLOAT,8},{2,1,VK_FORMAT_R32G32B32_SFLOAT,0},{3,1,VK_FORMAT_R32_SFLOAT,12},{4,1,VK_FORMAT_R32G32B32A32_SFLOAT,16},{5,1,VK_FORMAT_R32_SFLOAT,32},{6,1,VK_FORMAT_R32_SFLOAT,36},{7,1,VK_FORMAT_R32G32_UINT,40}};
        if(kind==3)
        { bindings[0].stride=sizeof(VansPolylineVertex);attributes={{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32A32_SFLOAT,16},{2,0,VK_FORMAT_R32G32_SFLOAT,32}}; }
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};vertex.vertexBindingDescriptionCount=kind==3 ? 1u : 2u;vertex.pVertexBindingDescriptions=bindings.data();vertex.vertexAttributeDescriptionCount=static_cast<unsigned>(attributes.size());vertex.pVertexAttributeDescriptions=attributes.data();
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=viewport.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo rasterState{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rasterState.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        const VkDynamicState dynamics[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dynamic.dynamicStateCount=2;dynamic.pDynamicStates=dynamics;
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pipeline.stageCount=2;pipeline.pStages=stages.data();pipeline.pVertexInputState=&vertex;pipeline.pInputAssemblyState=&assembly;pipeline.pViewportState=&viewport;pipeline.pRasterizationState=&rasterState;pipeline.pMultisampleState=&samples;pipeline.pDepthStencilState=&depth;pipeline.pColorBlendState=&blend;pipeline.pDynamicState=&dynamic;pipeline.layout=owner.layout;pipeline.renderPass=raster.pass;
        VkPipeline result{};Check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&pipeline,nullptr,&result)==VK_SUCCESS,"Production particle motion pipeline failed");owner.pipelines.push_back(result);
    }
    const std::array<glm::vec2,6> quad{{{-.5f,-.5f},{.5f,-.5f},{.5f,.5f},{.5f,.5f},{-.5f,.5f},{-.5f,-.5f}}};
    // Each triangle is drawn separately, allowing the ordinary production VS to
    // consume its exact native vertex ABI without synthetic index or instance assumptions.
    std::uint32_t tested=0,pixels=0;
    for(unsigned kind=0;kind<4;++kind) for(unsigned mode=0;mode<(kind==1 ? 3u : 1u);++mode) for(unsigned scenario=0;scenario<(kind==3 ? 4u : 3u);++scenario)
    {
        VansCameraDataGPU view{};view.viewMatrix=glm::mat4(1);view.lastViewMatrix=glm::mat4(1);
        view.viewProjectionMatrix=view.unjitteredViewProjectionMatrix=glm::mat4(1);
        view.lastUnjitteredViewProjectionMatrix=glm::translate(glm::mat4(1),glm::vec3(-.08f,.04f,0));view.cameraPosition={0,0,2,1};
        VansParticleInstanceData current{},previous{};current.m_WorldPosition={.05f,-.03f,.5f};current.m_Size=1.3f;current.m_Color={1,1,1,1};current.m_Rotation=.17f;
        previous=current;previous.m_WorldPosition={-.07f,.06f,.5f};previous.m_Size=1.1f;previous.m_Rotation=-.1f;
        const auto normal=glm::normalize(glm::vec3(.2f,.7f,.68f));const auto oct=glm::vec2(normal)/(std::abs(normal.x)+std::abs(normal.y)+std::abs(normal.z));current.m_Padding.x=previous.m_Padding.x=glm::packSnorm2x16(oct);
        const unsigned policy=scenario==0 ? 0u : (scenario==1 || scenario==3) ? VANS_TRANSPARENCY_MOTION_VALID : VANS_TRANSPARENCY_MOTION_VALID|VANS_TRANSPARENCY_MOTION_UNSTABLE;
        std::array<std::uint32_t,64> oldWords{};const glm::vec4 oldCamera(0,0,2,1);std::memcpy(oldWords.data(),&oldCamera,16);
        std::array<float,24> constants{};constants[0]=constants[1]=1;constants[2]=float(mode);constants[3]=.1f;constants[4]=1.2f;
        const std::uint32_t draw[]{1u,2u,4u,1u};std::memcpy(reinterpret_cast<std::uint8_t*>(constants.data())+80,draw,16);
        std::array<glm::vec3,6> currentWorld{},previousWorld{};
        const auto world=[&](const VansParticleInstanceData& value,const glm::vec2& local)
        {
            glm::vec3 right(1,0,0),up(0,1,0);
            if(kind==1 && mode)
            {
                const auto unpacked=glm::unpackSnorm2x16(value.m_Padding.x);auto n=glm::normalize(glm::vec3(unpacked,1.0f-std::abs(unpacked.x)-std::abs(unpacked.y)));
                if(mode==2) { up=glm::normalize(glm::vec3(0,1,0)-n*n.y);right=glm::normalize(glm::cross(up,n)); }
                else { right=glm::normalize(glm::cross(n,glm::vec3(0,0,2)-value.m_WorldPosition));up=n; }
            }
            const auto rotation=glm::mat2(std::cos(value.m_Rotation),std::sin(value.m_Rotation),-std::sin(value.m_Rotation),std::cos(value.m_Rotation));auto rotated=rotation*local;
            if(kind==1) { rotated.y+=.1f;rotated.y/=1.2f; }
            return value.m_WorldPosition+value.m_Size*(right*rotated.x+up*rotated.y);
        };
        for(unsigned v=0;v<6;++v) { currentWorld[v]=world(current,quad[v]);previousWorld[v]=world(previous,quad[v]); }
        if(kind==3)
        {
            for(unsigned v=0;v<6;++v) { currentWorld[v]=glm::vec3(quad[v]*1.3f,.5f);previousWorld[v]=currentWorld[v]+glm::vec3(-.12f,.09f,0); }
        }
        std::array<VansPolylineVertex,6> ribbonVertices{};std::array<glm::vec4,6> billboardVertices{};
        // Allocate enough vertices for the ordinary six-vertex draw below.
        for(unsigned v=0;v<6;++v)
        { ribbonVertices[v].position=currentWorld[v];ribbonVertices[v].color={1,1,1,1};billboardVertices[v]={quad[v],0,0}; }
        if(kind==3) for(unsigned v=0;v<6;++v) { const glm::vec4 value(previousWorld[v],float(scenario==3 && (v==0 || v==5) ? 0u : policy));std::memcpy(oldWords.data()+4+v*4,&value,16); }
        else { std::memcpy(oldWords.data()+4,&previous,48);oldWords[16]=policy; }
        camera.value.UpdateMapped(&view,0,sizeof(view));instances.value.UpdateMapped(&current,0,sizeof(current));history.value.UpdateMapped(oldWords.data(),0,sizeof(oldWords));
        vertices.value.UpdateMapped(kind==3 ? static_cast<const void*>(ribbonVertices.data()) : static_cast<const void*>(billboardVertices.data()),0,kind==3 ? sizeof(ribbonVertices) : sizeof(billboardVertices));
        std::fill_n(static_cast<glm::vec4*>(probe.value.GetMappedPtr()),32u*16u,glm::vec4(12345.0f));
        Command command(backend);Check(command.value.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT),"Particle motion command begin failed");
        Check(resources.RecordClear(0u,command.value) && resources.RecordParameters(0u,VANS_TRANSPARENCY_MODE_CAPTURE,0u,command.value),"Particle motion parameters failed");
        const auto native=command.value.GetVKCommandBuffer();VkClearValue clear{};clear.depthStencil.depth=1;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=raster.pass;begin.framebuffer=raster.framebuffer;begin.renderArea.extent={32,16};begin.clearValueCount=1;begin.pClearValues=&clear;
        vkCmdBeginRenderPass(native,&begin,VK_SUBPASS_CONTENTS_INLINE);vkCmdBindPipeline(native,VK_PIPELINE_BIND_POINT_GRAPHICS,owner.pipelines[kind]);vkCmdBindDescriptorSets(native,VK_PIPELINE_BIND_POINT_GRAPHICS,owner.layout,0,2,sets.data(),0,nullptr);
        const VkViewport viewport{0,0,32,16,0,1};const VkRect2D scissor{{0,0},{32,16}};vkCmdSetViewport(native,0,1,&viewport);vkCmdSetScissor(native,0,1,&scissor);
        const VkBuffer vertexBuffers[]{vertices.value.GetNativeBuffer(),instances.value.GetNativeBuffer()};const VkDeviceSize offsets[]{0,0};vkCmdBindVertexBuffers(native,0,kind==3 ? 1u : 2u,vertexBuffers,offsets);
        vkCmdPushConstants(native,owner.layout,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,96,constants.data());vkCmdDraw(native,6,1,0,0);vkCmdEndRenderPass(native);
        VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};visible.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;visible.dstAccessMask=VK_ACCESS_HOST_READ_BIT;command.value.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,{visible});
        Check(command.value.EndCommandBufferRecord() && VansVKCommandBuffer::SubmitCommands(backend.GetGraphicsQueue(),device,{native},{},{},command.value.m_CommandBufferFinishSubmitFence),"Particle motion submit failed");
        const auto* data=static_cast<const glm::vec4*>(probe.value.GetMappedPtr());unsigned found=0;
        for(unsigned y=0;y<16;++y) for(unsigned x=0;x<32;++x)
        {
            const auto actual=data[y*32+x];if(actual.z==12345.0f) continue;
            const glm::vec2 currentClip((float(x)+.5f)/16.0f-1.0f,(float(y)+.5f)/8.0f-1.0f);bool located=false;glm::vec2 expected(0);unsigned expectedPolicy=policy;
            for(unsigned triangle=0;triangle<2 && !located;++triangle)
            {
                const unsigned base=triangle*3;const auto a=glm::vec2(currentWorld[base]);const auto b=glm::vec2(currentWorld[base+1]);const auto c=glm::vec2(currentWorld[base+2]);const glm::mat2 edges(b-a,c-a);
                if(std::abs(glm::determinant(edges))<1e-8f) continue;
                const auto uv=glm::inverse(edges)*(currentClip-a);const float w=1-uv.x-uv.y;if(w<-.0001f || uv.x<-.0001f || uv.y<-.0001f) continue;
                auto prior=previousWorld[base]*w+previousWorld[base+1]*uv.x+previousWorld[base+2]*uv.y;const auto priorClip=view.lastUnjitteredViewProjectionMatrix*glm::vec4(prior,1);
                expected={.5f*(currentClip.x-priorClip.x),-.5f*(currentClip.y-priorClip.y)};
                if(kind==3 && scenario==3 && (triangle==0 ? w : uv.y)>1.0e-6f) expectedPolicy&=~VANS_TRANSPARENCY_MOTION_VALID;
                located=true;
            }
            Check(located,"Production particle covered a pixel outside analytic geometry");if(!(expectedPolicy&VANS_TRANSPARENCY_MOTION_VALID)) expected=glm::vec2(0);
            Check(glm::length(glm::vec2(actual)-expected)<.00005f && actual.z==float(expectedPolicy&1u) && actual.w==float(expectedPolicy&4u),"Production particle motion/validity differs from independent triangle reprojection");++found;
        }
        Check(found>4u,"Particle motion probe was blank");pixels+=found;++tested;
    }
    std::cout<<"PARTICLE_PRODUCTION_MOTION_GPU_PASS cases="<<tested<<" pixels="<<pixels<<" styles=4 cardAlignments=3 birthAndReactive=1 oracle=analyticTriangleReprojection\n";
}

}

bool RunTransparencyCaptureGpuContractTests()
{
    return TestMeshGeometryGpuContract(true, [](VansGraphics::VansVKDevice& device)
    {
        TestDrawArenaCapacity(device);
        TestIndexedPrimitiveRanges(device);
        for(unsigned variant=0;variant<3;++variant) TestRasterCoverageProof(device,variant);
        TestSameFrameMeasurement(device);
        TestPackedAdmissionRasterOrder(device);
        TestParticleMotionVertices(device);
        TestResources(device);
        TestSharedSceneColorSnapshots(device);
        TestSparseWindowPages(device);
        TestFrameStatusReadback(device);
        TestImmutableSuffix(device,false); TestImmutableSuffix(device,true);
        TestSparseSuffixMapUpload(device);
        TestCompleteQuery(device,true);TestCompleteQuery(device,false);TestCompleteQuery(device,false,true);
        TestCompleteQuery(device,false,false,true);TestCompleteQuery(device,false,true,true);
        TestProtectedScan(device, false);
        TestProtectedScan(device, true);
        for (const auto pages : {0u,1u,129u,256u}) TestProtectedScan(device,false,pages);
        TestActivePageValidation(device);
        TestRaster(device, 4u, false);
        TestRaster(device, 2u, false);
        TestRaster(device, 4u, false, 9u);
        TestRaster(device, 4u, false, 0u);
        TestRaster(device, 4u, false, 131072u, 513u);
        TestRaster(device, 4u, true);
        for (unsigned layers=1u;layers<=4u;++layers) TestRaster(device,4u,false,4096u,layers);
        for (const auto layers : {15u,16u,17u,20u,21u,22u,31u,32u,33u})
            TestRaster(device,4u,false,131072u,layers,nullptr,311u);
        const VansTransparencyCaptureWindow oddWindow{3u,7u,12u,9u};
        TestRaster(device,4u,false,131072u,129u,&oddWindow,771u);
        for (const auto invalid : {VkRect2D{{-1,0},{17u,17u}},VkRect2D{{0,0},{0u,17u}},
            VkRect2D{{17,0},{1u,17u}},VkRect2D{{0,0},{18u,17u}},VkRect2D{{0,16},{17u,2u}}})
            TestRaster(device,4u,false,4096u,11u,nullptr,0u,0,&invalid);
        for (const auto seed : {17u,433u,0xffffffffu}) TestRaster(device,4u,false,131072u,129u,nullptr,seed);
        TestRaster(device,4u,false,131072u,21u,nullptr,0u,-1);
        TestRaster(device,4u,false,131072u,21u,nullptr,0u,1);
        TestRasterBatches(device);
        VansTransparencyCaptureResources peeling;
        for(const auto& taus:std::vector<std::vector<float>>{
            {1.272164464f,16.118095398f},
            {16.118095398f,0.961530805f,0.263992995f},
            {0.183292493f,0.970551729f,0.081851855f,16.118095398f}})
            TestPeeling(device,peeling,static_cast<std::uint32_t>(taus.size()),1u,1u,1u<<20u,&taus);
        TestPeeling(device, peeling, 37u, 17u, 17u, 1u << 20u);
        const auto retained=peeling.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer();
        TestPeeling(device, peeling, 3u, 17u, 17u, 1u << 20u);
        Check(peeling.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer()==retained,
            "Changing local peel count replaced a fitting physical pool");
        TestPeeling(device, peeling, 37u, 17u, 17u, 1u << 20u);
        Check(peeling.GetBuffer(0u,VansTransparencyCaptureBuffer::Metadata)->GetNativeBuffer()==retained,
            "Restoring local peel count replaced a fitting physical pool");
        std::cout << "TRANSPARENCY_LOCAL_PEEL_REUSE_GPU_PASS rounds=13,1,13 sameMetadata=1\n";
        VansTransparencyCaptureResources pressure;
        TestPeeling(device, pressure, 513u, 1u, 1u, 160u << 10u);
    });
}
