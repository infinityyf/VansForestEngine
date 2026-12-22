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
        constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const bool inPlace = sourceImage == targetImage;
        const auto count = target.GetImageCreateInfo().mipLevels;
        const auto extent = source.GetImageDimension();
        const auto original = source.GetImageLayout();
        auto barrier = [](VkImage image, uint32_t base, uint32_t levels, VkImageLayout from, VkImageLayout to,
                          VkAccessFlags previous, VkAccessFlags next)
        {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.image = image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, levels, 0, 1};
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.srcAccessMask = previous;
            b.dstAccessMask = next;
            b.oldLayout = from;
            b.newLayout = to;
            return b;
        };

        // Raw lighting owns mip 0. Only the levels rebuilt here may be discarded on a retry.
        const uint32_t first = inPlace ? 1u : 0u;
        constexpr auto prior = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        if (count == first)
        {
            commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ConsumerStages, {}, {},
                {barrier(sourceImage, 0, 1, original, read, prior, VK_ACCESS_SHADER_READ_BIT)});
            source.SetTrackedImageLayout(read);
            return;
        }
        commandBuffer.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, transfer, {}, {}, {
            barrier(sourceImage, 0, 1, original, src, prior, VK_ACCESS_TRANSFER_READ_BIT),
            barrier(targetImage, first, count-first, VK_IMAGE_LAYOUT_UNDEFINED, dst, prior, VK_ACCESS_TRANSFER_WRITE_BIT)});
        if (!inPlace)
        {
            VkImageCopy copy{};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.extent = extent;
            commandBuffer.CopyImageRegions(source, src, target, dst, {copy});
        }

        VkOffset3D size{int32_t(extent.width), int32_t(extent.height), 1};
        for (uint32_t mip = 1; mip < count; ++mip)
        {
            if (mip > first)
                commandBuffer.PipelineBarrier(transfer, transfer, {}, {}, {
                    barrier(targetImage, mip-1, 1, dst, src, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)});
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip-1, 0, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
            blit.srcOffsets[1] = size;
            size = {std::max(1, size.x/2), std::max(1, size.y/2), 1};
            blit.dstOffsets[1] = size;
            commandBuffer.BlitImageRegions(target, src, target, dst, {blit}, VK_FILTER_LINEAR);
        }

        std::vector<VkImageMemoryBarrier> ready;
        if (!inPlace)
            ready.push_back(barrier(sourceImage, 0, 1, src, original, VK_ACCESS_TRANSFER_READ_BIT, prior));
        if (count > 1)
            ready.push_back(barrier(targetImage, 0, count-1, src, read, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT));
        ready.push_back(barrier(targetImage, count-1, 1, dst, read, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT));
        commandBuffer.PipelineBarrier(transfer, ConsumerStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, {}, {}, ready);
        source.SetTrackedImageLayout(original);
        target.SetTrackedImageLayout(read);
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
    if (sourceImage == VK_NULL_HANDLE || targetImage == VK_NULL_HANDLE ||
        (sourceImage == targetImage) != (stage == VansSceneColorSnapshotStage::RawSurfaceRadiance))
        throw std::logic_error("Invalid image ownership for scene-color stage");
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
