#include "VansVKSceneColorSnapshots.h"

#include "VansFrameSubmitOrchestrator.h"
#include "VansVKCommandBuffer.h"
#include "VansVKImage.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
namespace
{
    constexpr auto ConsumerStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

    void RecordPyramid(VansVKImage& source, VkImage sourceImage, VansVKImage& target, VkImage targetImage,
        VansVKCommandBuffer& commandBuffer)
    {
        const VkImageLayout oldSourceLayout = source.GetImageLayout();
        const VkImageLayout oldTargetLayout = target.GetImageLayout();
        const uint32_t mipCount = target.GetImageCreateInfo().mipLevels;
        const VkExtent3D sourceExtent = source.GetImageDimension();

        VkImageMemoryBarrier toCopy[2]{};
        toCopy[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        toCopy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toCopy[0].oldLayout = oldSourceLayout;
        toCopy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toCopy[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[0].image = sourceImage;
        toCopy[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        toCopy[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy[1].srcAccessMask = (oldTargetLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            ? 0
            : (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        toCopy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        // All destination mips are overwritten; a recorded but unsubmitted suffix
        // must not establish the old layout for the next attempt.
        toCopy[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toCopy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toCopy[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy[1].image = targetImage;
        toCopy[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipCount, 0, 1 };

        commandBuffer.PipelineBarrier(
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            {}, {}, { toCopy[0], toCopy[1] });

        VkImageCopy copyRegion{};
        copyRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copyRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copyRegion.extent = sourceExtent;
        commandBuffer.CopyImageRegions(source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { copyRegion });

        int32_t mipWidth = static_cast<int32_t>(sourceExtent.width);
        int32_t mipHeight = static_cast<int32_t>(sourceExtent.height);
        VkImageMemoryBarrier mipBarrier{};
        mipBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        mipBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        mipBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        mipBarrier.image = targetImage;
        mipBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        for (uint32_t mip = 1; mip < mipCount; ++mip)
        {
            mipBarrier.subresourceRange.baseMipLevel = mip - 1;
            mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            mipBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            mipBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            commandBuffer.PipelineBarrier(
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                {}, {}, { mipBarrier });

            const int32_t nextWidth = std::max(1, mipWidth / 2);
            const int32_t nextHeight = std::max(1, mipHeight / 2);
            VkImageBlit blit{};
            blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 1 };
            blit.srcOffsets[1] = { mipWidth, mipHeight, 1 };
            blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1 };
            blit.dstOffsets[1] = { nextWidth, nextHeight, 1 };
            commandBuffer.BlitImageRegions(
                target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                { blit }, VK_FILTER_LINEAR);

            mipBarrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            mipBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            mipBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            mipBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            commandBuffer.PipelineBarrier(
                VK_PIPELINE_STAGE_TRANSFER_BIT, ConsumerStages,
                {}, {}, { mipBarrier });

            mipWidth = nextWidth;
            mipHeight = nextHeight;
        }

        VkImageMemoryBarrier toShader[2]{};
        toShader[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toShader[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toShader[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        toShader[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toShader[0].newLayout = oldSourceLayout;
        toShader[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[0].image = sourceImage;
        toShader[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        toShader[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toShader[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toShader[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        toShader[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toShader[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        toShader[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toShader[1].image = targetImage;
        toShader[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mipCount - 1, 1, 0, 1 };

        commandBuffer.PipelineBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            ConsumerStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            {}, {}, { toShader[0], toShader[1] });

        source.SetTrackedImageLayout(oldSourceLayout);
        target.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    void AppendSnapshotUse(VansFrameSubmitNode& node, const char* name, VkImage image,
        VkPipelineStageFlags readers, bool persistent)
    {
        if (image != VK_NULL_HANDLE)
        {
            node.resources.push_back({name, VK_PIPELINE_STAGE_TRANSFER_BIT | readers,
                VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                true, true, persistent, false, VansPhysicalResourceIdentity::ForImage(image)});
        }
    }
}

void VansVKSceneColorSnapshots::BeginFrame()
{
    m_Publications = {};
}

void VansVKSceneColorSnapshots::Record(VansSceneColorSnapshotStage stage, VansVKImage& source,
    VansVKImage& target, VansVKCommandBuffer& command)
{
    const auto sourceImage = source.GetImage();
    const auto targetImage = target.GetImage();
    auto& published = m_Publications.at(static_cast<std::size_t>(stage));
    if (published.target != VK_NULL_HANDLE)
    {
        if (published.source != sourceImage || published.target != targetImage)
            throw std::logic_error("Scene-color stage changed its published resource within a frame");
        return;
    }
    if (sourceImage == VK_NULL_HANDLE || targetImage == VK_NULL_HANDLE || sourceImage == targetImage)
        throw std::logic_error("Scene-color snapshot requires distinct live source and target images");
    RecordPyramid(source, sourceImage, target, targetImage, command);
    published = {sourceImage, targetImage};
}

void VansVKSceneColorSnapshots::AppendRawSurfaceUse(VansFrameSubmitNode& node) const
{
    const auto& raw = m_Publications[static_cast<std::size_t>(VansSceneColorSnapshotStage::RawSurfaceRadiance)];
    AppendSnapshotUse(node, "OpaqueSceneColor", raw.target, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, true);
}

void VansVKSceneColorSnapshots::AppendViewBackgroundUse(VansFrameSubmitNode& node) const
{
    const auto& background = m_Publications[static_cast<std::size_t>(VansSceneColorSnapshotStage::ViewBackground)];
    AppendSnapshotUse(node, "ViewBackground", background.target, ConsumerStages, false);
}
}
