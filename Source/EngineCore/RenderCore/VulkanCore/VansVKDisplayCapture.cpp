#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKDevice.h"
#include <glm/gtc/packing.hpp>
#include <cmath>
#include <stdexcept>

namespace VansGraphics
{
bool VansVKDevice::CaptureFinalDisplay(VansDisplayCapture& capture,std::string& error)
{
    capture={};error.clear();
    try
    {
        // 仅由显式诊断事务调用；读回发生在性能采样之后，不进入普通渲染帧。
        if(!WaitForIdle())throw std::runtime_error("Display capture could not retire submitted frames.");
        auto& image=GetFinalDisplayImage();const auto info=image.GetImageCreateInfo();
        if(info.format!=VK_FORMAT_R16G16B16A16_SFLOAT)
            throw std::runtime_error("Display capture requires the final RGBA16F display target.");
        const auto bytes=VkDeviceSize(info.extent.width)*info.extent.height*8;
        struct Readback
        {
            VkDevice device;VansVKBuffer buffer;
            ~Readback(){buffer.DestroyVulkanBuffer(device);}
        } readback{GetLogicDevice()};
        if(!readback.buffer.CreatVulkanBuffer(GetLogicDevice(),bytes,VK_FORMAT_R16_UINT,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)||!readback.buffer.PersistentMap())
            throw std::runtime_error("Display capture readback allocation failed.");
        auto& command=GetImmediateGraphicsCommandBuffer();
        if(!command.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
            throw std::runtime_error("Display capture command begin failed.");
        const auto layout=image.GetImageLayout();
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;barrier.oldLayout=layout;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=image.GetImage();barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        command.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,{},{},{barrier});
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent=info.extent;
        vkCmdCopyImageToBuffer(command.GetVKCommandBuffer(),image.GetImage(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            readback.buffer.GetNativeBuffer(),1,&copy);
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;barrier.newLayout=layout;
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,{host},{},{barrier});
        if(!command.EndCommandBufferRecord()||!VansVKCommandBuffer::SubmitCommands(GetGraphicsQueue(),GetLogicDevice(),
            {command.GetVKCommandBuffer()},{},{},command.m_CommandBufferFinishSubmitFence)||!command.ResetCommandBuffer(false))
            throw std::runtime_error("Display capture submission failed.");
        readback.buffer.InvalidateMappedRange(0,bytes);
        capture.width=info.extent.width;capture.height=info.extent.height;
        capture.rgb.resize(size_t(capture.width)*capture.height*3);
        const auto* pixels=static_cast<const uint16_t*>(readback.buffer.GetMappedPtr());
        for(size_t pixel=0;pixel<capture.rgb.size()/3;++pixel)for(size_t channel=0;channel<3;++channel)
        {
            const float value=glm::unpackHalf1x16(pixels[pixel*4+channel]);
            if(!std::isfinite(value))throw std::runtime_error("Final display contains nonfinite pixels.");
            capture.rgb[pixel*3+channel]=uint8_t(std::lround(glm::clamp(value,0.f,1.f)*255.f));
        }
        return true;
    }
    catch(const std::exception& exception){capture={};error=exception.what();return false;}
}
}
