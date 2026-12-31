#include "VansPathPrimary.h"
#include "../VansShaderManager.h"
#include "../VansRenderSceneSnapshot.h"
#include "../VansDrawSubmission.h"
#include "../VulkanCore/VansMesh.h"
#include "../VulkanCore/VansVKCommandBuffer.h"

namespace VansGraphics
{
void VansPathGBuffer::Prepare(VkDevice& device, GlobalStateData state, const VansRenderOpaqueDrawInput& input,
    const VansGraphicsShader* source, VansDrawPacket& packet)
{
    if (!(mode & Reuse) || !source || source->GetPipelineProgramDesc().graphicsState.cullMode != VK_CULL_MODE_BACK_BIT || input.instanceData.vertexFeatureMask ||
        input.instanceData.passUser0 || packet.geometry.firstIndex || packet.geometry.vertexBase) return;
    const auto range = draws.equal_range(input.instanceData.transformIndex);
    const Entry* match = nullptr;
    for (auto i = range.first; i != range.second; ++i)
    {
        const auto& item = i->second;
        if (item.mesh != input.mesh || item.material != input.instanceData.materialIndex ||
            item.indices != packet.geometry.indexCount) continue;
        if (match) return;
        match = &item;
    }
    if (!match) return;
    const auto& binding = shader->PublishDrawBinding(*input.mesh,input.resourceBinding->layouts);
    const auto& native = shader->PrepareNativeDrawBinding(device,binding,state);
    packet.pipeline = native.pipeline;
    packet.pipelineLayout = native.pipelineLayout;
    packet.pipelineHash = native.pipelineHash;
    packet.instanceData.passUser0 = static_cast<int>(match->instance);
}

void VansPathGBuffer::Reset(VansVKCommandBuffer& command)
{
    const auto stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    command.PipelineBarrier(stages,VK_PIPELINE_STAGE_TRANSFER_BIT,{barrier});
    command.FillBuffer(queue.GetNativeBuffer(),0,8,0);
    command.FillBuffer(queue.GetNativeBuffer(),8,8,1);
    command.FillBuffer(queue.GetNativeBuffer(),16,HeaderBytes-16,0);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,stages,{barrier});
}

void VansPathPrimary::Append(unsigned indices, glm::vec3 center, glm::vec3 radius)
{
    batches.push_back({indices,center,radius});
    ++instances;
}

bool VansPathPrimary::Create(VkDevice& device, VkExtent2D extent, unsigned terrainTiles)
{
    size = extent;
    tiles = terrainTiles;
    shader = VansShaderManager::Get().LoadBuiltInGraphicsInstance(MakePathPrimaryShaderEntry(),device);
    const VkExtent3D shape{size.width,size.height,1};
    if (!shader || !visibility.CreateVulkanImage(device,shape,VK_FORMAT_R32G32_UINT,1,1,VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,VK_SAMPLE_COUNT_1_BIT) ||
        !depth.CreateVulkanImage(device,shape,VK_FORMAT_D32_SFLOAT,1,1,VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_SAMPLE_COUNT_1_BIT)) return false;
    std::vector<VkAttachmentDescription> attachments{
        {0,VK_FORMAT_R32G32_UINT,VK_SAMPLE_COUNT_1_BIT,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {0,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_DONT_CARE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference z{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    std::vector<SubpassParameters> steps(1);
    steps.front().PipelineType = VK_PIPELINE_BIND_POINT_GRAPHICS;
    steps.front().ColorAttachments = {{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    steps.front().DepthStencilAttachment = &z;
    constexpr auto stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto writes = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    std::vector<VkSubpassDependency> dependencies{
        {VK_SUBPASS_EXTERNAL,0,stages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,stages,
            writes | VK_ACCESS_SHADER_READ_BIT,writes | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,0},
        {0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,0}};
    pass.CreateRenderPass(device,attachments,steps,dependencies,size);
    auto renderPass = pass.GetRenderPass();
    if (!renderPass) return false;
    target.CreateFrameBuffer(device,renderPass,{visibility.GetImageView(),depth.GetImageView()},shape);
    return target.GetFrameBuffer() != VK_NULL_HANDLE;
}

bool VansPathPrimary::Record(VansVKCommandBuffer& command, VkDescriptorSetLayout layout, VkDescriptorSet set,
    const glm::mat4& vp, glm::vec4 eye, glm::vec2 jitter, const PTInstanceGPU* objects)
{
    GlobalStateData state;
    state.currentRenderPass = pass.GetRenderPass();
    state.viewport = {0,0,float(size.width),float(size.height),0.f,1.f};
    state.scissor = {{0,0},size};
    auto* pipeline = command.EnsureGraphicsShader(*shader,state,{layout});
    if (!pipeline) return false;
    VkClearValue clear[2]{};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = state.currentRenderPass;
    begin.framebuffer = target.GetFrameBuffer();
    begin.renderArea = state.scissor;
    begin.clearValueCount = 2;
    begin.pClearValues = clear;
    struct Constants { glm::mat4 matrix; glm::vec2 offset; unsigned count, padding; glm::vec4 eye; };
    static_assert(sizeof(Constants)==96);
    const Constants data{vp,2.f*jitter/glm::vec2(size.width,size.height),instances,size.width,eye};
    constexpr VkPipelineStageFlags use = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    VkMemoryBarrier clearLayers{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    clearLayers.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    clearLayers.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    command.PipelineBarrier(use,VK_PIPELINE_STAGE_TRANSFER_BIT,{clearLayers});
    command.FillBuffer(layers.GetNativeBuffer(),0,layers.GetBufferSize(),0);
    std::swap(clearLayers.srcAccessMask,clearLayers.dstAccessMask);
    command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,{clearLayers});
    command.BeginRenderPass(begin,VK_SUBPASS_CONTENTS_INLINE);
    command.SetViewport(0,{state.viewport});
    command.SetScissor(0,{state.scissor});
    command.BindGraphicsPipeline(*pipeline);
    command.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS,*shader,0,{set},{});
    command.UpdatePushConstants(*pipeline,VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(data),&data);
    const auto visible = [&](unsigned i)
    {
        const auto& item = batches[i];
        // Only reject rigid mesh bounds. Never cull by the camera near/far range.
        if (item.radius.x<0.f) return true;
        const auto clip = glm::transpose(vp*objects[i].objectToWorld);
        const auto center = glm::vec4(item.center,1.f);
        for (unsigned j=0;j<2;++j)
        {
            const glm::vec4 w = (1.f+std::abs(data.offset[j])+.002f)*clip[3];
            for (const glm::vec4 plane : {w+clip[j],w-clip[j]})
                if (glm::dot(plane,center)+glm::dot(glm::abs(glm::vec3(plane)),item.radius)<-.01f) return false;
        }
        return true;
    };
    unsigned first = 0, count = 0;
    for (unsigned i=0;i<instances;++i)
    {
        if (!visible(i)) continue;
        if (count && (i!=first+count || batches[first].indices!=batches[i].indices))
        {
            command.Draw(batches[first].indices,count,0,first);
            count = 0;
        }
        if (!count) first = i;
        ++count;
    }
    if (count) command.Draw(batches[first].indices,count,0,first);
    if (tiles) command.Draw(36,tiles,0,instances);
    command.EndRenderPass();
    VkMemoryBarrier consume{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    consume.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    consume.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    command.PipelineBarrier(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,{consume});
    return true;
}

void VansPathPrimary::Destroy(VkDevice& device)
{
    shader.reset();
    if (target.GetFrameBuffer()) target.DestroyFrameBuffer(device);
    if (pass.GetRenderPass()) pass.DestroyRenderPass(device);
    layers.DestroyVulkanBuffer(device);
    visibility.DestroyVulkanImage(device);
    depth.DestroyVulkanImage(device);
}
}
