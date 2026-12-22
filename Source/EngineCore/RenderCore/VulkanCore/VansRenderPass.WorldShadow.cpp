#include "VansRenderPass.h"
#include "VansVKCommandBuffer.h"
#include "VansVKDescriptorManager.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../Util/VansLog.h"
#include <stdexcept>

namespace VansGraphics
{
    bool VansRenderPassManager::EnsureWorldShadowResources()
    {
        if (m_WorldShadowImage.GetImage()!=VK_NULL_HANDLE) return true;
        const auto size=m_WorldShadowResolution;
        if (!m_WorldShadowImage.CreateVulkanImage(m_LogicDevice,{size,size,1},VK_FORMAT_D32_SFLOAT,1,2,
            VK_IMAGE_TYPE_2D,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_SAMPLE_COUNT_1_BIT,false,false,true,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,true))
            throw std::runtime_error("World shadow depth allocation failed");
        std::vector<VkAttachmentDescription> attachments{{0,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,
            VK_ATTACHMENT_LOAD_OP_LOAD,VK_ATTACHMENT_STORE_OP_STORE,VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
        VkAttachmentReference depth{0,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        std::vector<SubpassParameters> subpasses{{VK_PIPELINE_BIND_POINT_GRAPHICS,{},{},{},&depth,{}}};
        std::vector<VkSubpassDependency> dependencies{
            {VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,0},
            {0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,0}};
        m_WorldShadowPass.CreateRenderPass(m_LogicDevice,attachments,subpasses,dependencies,{size,size});
        m_WorldShadowPass.m_FrameBuffers.resize(2);
        for (uint32_t layer=0;layer<2;++layer)
        {
            auto& view=m_WorldShadowLayerViews[layer];view=m_WorldShadowImage.CreateLayerMipView(m_LogicDevice,layer,0,{},VK_IMAGE_ASPECT_DEPTH_BIT);
            m_WorldShadowPass.m_FrameBuffers[layer].CreateFrameBuffer(m_LogicDevice,m_WorldShadowPass.m_RenderPass,{view},{size,size,1});
        }
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        if (!descriptors->CreateDesciptorSetLayout({{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr}},m_WorldShadowCastLayout) ||
            !descriptors->AllocateDescriptorSet(std::vector<VkDescriptorSetLayout>(VansCommandRecordingConfig::MaximumFramesInFlight,m_WorldShadowCastLayout),
                m_WorldShadowCastSets,VansDescriptorLifetimeRole::PassPersistent))
            throw std::runtime_error("World shadow view descriptors failed");
        descriptors->BeginDescriptorUpdate();
        const VansWorldShadowData noShadow{};
        for (uint32_t slot=0;slot<VansCommandRecordingConfig::MaximumFramesInFlight;++slot)
        {
            for (auto* buffer:{&m_WorldShadowCastBuffers[slot],&m_WorldShadowSampleBuffers[slot]})
                if (!buffer->CreatVulkanBuffer(m_LogicDevice,sizeof(VansWorldShadowData),VK_FORMAT_UNDEFINED,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
                    throw std::runtime_error("World shadow view upload allocation failed");
            if (!m_WorldShadowSampleBuffers[slot].SetBufferData(&noShadow,0,sizeof(noShadow)))
                throw std::runtime_error("World shadow sample initialization failed");
            descriptors->WriteBufferDescriptor(m_WorldShadowCastSets[slot],0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                {{m_WorldShadowCastBuffers[slot].GetNativeBuffer(),0,sizeof(VansWorldShadowData)}});
        }
        descriptors->CommitDescriptorUpdates();++m_WorldShadowGeneration;
        m_WorldShadowImage.SetAllocationDiagnosticName("RenderTarget/Shadow/WorldCache");
        VANS_LOG("[WorldShadow] allocated " << size << "x" << size << " D32 layers=2 logicalBytes=" << size*size*8ull);
        return true;
    }
    void VansRenderPassManager::WriteWorldShadowData(uint32_t slot,const VansWorldShadowData& build,const VansWorldShadowData& sample)
    {
        m_WorldShadowBuildData=build;
        if (!m_WorldShadowCastBuffers.at(slot).SetBufferData(&build,0,sizeof(build)) ||
            !m_WorldShadowSampleBuffers.at(slot).SetBufferData(&sample,0,sizeof(sample)))
            throw std::runtime_error("World shadow view upload failed");
    }
    bool VansRenderPassManager::PrepareWorldShadowImage(VansVKCommandBuffer& command)
    {
        if (m_WorldShadowInitialized) return false;
        const auto image=m_WorldShadowImage.GetImage();
        m_WorldShadowImage.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            {image,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_DEPTH_BIT});
        VkClearDepthStencilValue clear{1.f,0};VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,2};
        vkCmdClearDepthStencilImage(command.GetVKCommandBuffer(),image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&clear,1,&range);
        m_WorldShadowImage.SetImageMemoryBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            {image,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,VK_IMAGE_ASPECT_DEPTH_BIT});
        m_WorldShadowInitialized=true;return true;
    }
    void VansRenderPassManager::DiscardWorldShadowImage()
    { m_WorldShadowInitialized=false;m_WorldShadowImage.SetTrackedImageLayout(VK_IMAGE_LAYOUT_UNDEFINED); }
    void VansRenderPassManager::BeginWorldShadowTile(VansVKCommandBuffer& command,GlobalStateData& state,uint32_t layer,uint32_t tile)
    {
        BeginRenderPass(m_WorldShadowPass,command,state,layer);
        const auto tileSize=m_WorldShadowResolution/VansWorldShadowCache::TileSide;
        VkRect2D rect{{int32_t(tile%VansWorldShadowCache::TileSide*tileSize),int32_t(tile/VansWorldShadowCache::TileSide*tileSize)},{tileSize,tileSize}};
        state.scissor=rect;command.SetScissor(0,{rect});
        VkClearAttachment clear{};clear.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;clear.clearValue.depthStencil={1.f,0};
        VkClearRect clearRect{rect,0,1};vkCmdClearAttachments(command.GetVKCommandBuffer(),1,&clear,1,&clearRect);
    }
    void VansRenderPassManager::DestroyWorldShadowResources()
    {
        auto* descriptors=VansVKDescriptorManager::GetInstance();
        descriptors->DestroyDescriptorSet(m_WorldShadowCastSets);descriptors->ReleaseDescriptorSetLayout(m_WorldShadowCastLayout);
        for (uint32_t slot=0;slot<VansCommandRecordingConfig::MaximumFramesInFlight;++slot)
        {m_WorldShadowCastBuffers[slot].DestroyVulkanBuffer(m_LogicDevice);m_WorldShadowSampleBuffers[slot].DestroyVulkanBuffer(m_LogicDevice);}
        m_WorldShadowPass.DestroyRenderPass(m_LogicDevice);
        for (auto& view:m_WorldShadowLayerViews) VansVKImage::DestroyImageView(m_LogicDevice,view);
        m_WorldShadowImage.DestroyVulkanImage(m_LogicDevice);m_WorldShadowInitialized=false;
    }
}
