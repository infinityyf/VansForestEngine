#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansRenderPass.h"

namespace VansGraphics
{
bool VansRenderPassManager::HasTemporalSurfaceTargets(VkExtent2D extent,std::uint32_t slots) const
{
    return slots!=0 && slots==m_TemporalSurfaceTargetCount &&
        extent.width==m_TemporalSurfaceExtent.width && extent.height==m_TemporalSurfaceExtent.height;
}
void VansRenderPassManager::DestroyTemporalSurfaceTargetsAtIdle()
{
    for(auto& target:m_TemporalSurfaceTargets)
    {
        if(!target) continue;
        for(auto* image:{&target->depth,&target->motion,&target->coverage,&target->reactive})
            image->DestroyVulkanImage(m_LogicDevice);
        target.reset();
    }
    m_TemporalSurfaceExtent={};m_TemporalSurfaceTargetCount=0;
}
bool VansRenderPassManager::ConfigureTemporalSurfaceTargetsAtIdle(VkExtent2D extent,std::uint32_t slots)
{
    if(HasTemporalSurfaceTargets(extent,slots)) return true;
    if(!extent.width || !extent.height || !slots || slots>m_TemporalSurfaceTargets.size() || !m_LogicDevice) return false;
    std::array<std::unique_ptr<TemporalSurfaceTargets>,VansCommandRecordingConfig::MaximumFramesInFlight> candidate;
    bool created=true;
    for(std::uint32_t slot=0;slot<slots && created;++slot)
    {
        auto& target=candidate[slot]=std::make_unique<TemporalSurfaceTargets>();
        const auto create=[&](VansVKImage& image,VkFormat format)
        {
            return image.CreateVulkanImage(m_LogicDevice,{extent.width,extent.height,1u},format,1,1,VK_IMAGE_TYPE_2D,
                VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_SAMPLE_COUNT_1_BIT,false,false,true);
        };
        created=create(target->depth,VK_FORMAT_R32_SFLOAT) && create(target->motion,VK_FORMAT_R16G16_SFLOAT) &&
            create(target->coverage,VK_FORMAT_R16_SFLOAT) && create(target->reactive,VK_FORMAT_R16_SFLOAT);
    }
    if(!created)
    {
        for(auto& target:candidate) if(target)
            for(auto* image:{&target->depth,&target->motion,&target->coverage,&target->reactive}) image->DestroyVulkanImage(m_LogicDevice);
        return false;
    }
    DestroyTemporalSurfaceTargetsAtIdle();
    m_TemporalSurfaceTargets=std::move(candidate);m_TemporalSurfaceExtent=extent;m_TemporalSurfaceTargetCount=slots;
    return true;
}
}
