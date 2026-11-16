#include "VansVKDevice.h"
#include "VansVKMemoryManager.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"

namespace VansGraphics
{
	namespace
	{
		VkDeviceSize AlignUploadOffset(VkDeviceSize offset)
		{
			constexpr VkDeviceSize kUploadAlignment = 256;
			return (offset + kUploadAlignment - 1) & ~(kUploadAlignment - 1);
		}

		VansVKImageUploadUse PreviousSampledImageUse(VkImageLayout layout, VkPipelineStageFlags shaderStages)
		{
			if (layout == VK_IMAGE_LAYOUT_UNDEFINED)
				return { layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0 };
			if (layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
				return { layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT };
			return { layout, shaderStages, VK_ACCESS_SHADER_READ_BIT };
		}

		void RecordImageUpload(VansVKCommandBuffer& command, VansVKBuffer& source, VansVKImage& image,
			const VkBufferImageCopy* regions, uint32_t regionCount, const VkImageSubresourceRange& range,
			VansVKImageUploadUse before, VansVKImageUploadUse after)
		{
			constexpr auto transferLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			VkImageMemoryBarrier barrier{};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image.GetImage();
			barrier.subresourceRange = range;

			if (before.layout != transferLayout || before.access)
			{
				barrier.oldLayout = before.layout;
				barrier.newLayout = transferLayout;
				barrier.srcAccessMask = before.access;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				command.PipelineBarrier(before.stages, VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, { barrier });
			}

			vkCmdCopyBufferToImage(command.GetVKCommandBuffer(), source.GetNativeBuffer(), image.GetImage(),
				transferLayout, regionCount, regions);

			if (after.layout != transferLayout)
			{
				barrier.oldLayout = transferLayout;
				barrier.newLayout = after.layout;
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = after.access;
				command.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, after.stages, {}, {}, { barrier });
			}
		}

		VkImageSubresourceRange SingleUploadRange(const VkBufferImageCopy& region)
		{
			const auto& subresource = region.imageSubresource;
			return { subresource.aspectMask, subresource.mipLevel, 1, subresource.baseArrayLayer, subresource.layerCount };
		}
	}

	void VansVKDevice::ResetFrameStageUploadAllocator()
	{
		const VkDeviceSize totalSize = m_StageBuffer.GetBufferSize();
		if (IsFrameContextRingActive() && m_ActiveFrameContextSlot != nullptr && m_ConfiguredFramesInFlight > 1)
		{
			m_FrameStageBufferCapacity = totalSize / m_ConfiguredFramesInFlight;
			m_FrameStageBufferBaseOffset = m_FrameStageBufferCapacity * m_ActiveFrameContextSlot->slotIndex;
			m_FrameStageBufferOffset = m_FrameStageBufferBaseOffset;
			return;
		}

		m_FrameStageBufferBaseOffset = 0;
		m_FrameStageBufferCapacity = totalSize;
		m_FrameStageBufferOffset = 0;
	}

	bool VansVKDevice::RecordFrameImageUpload(VansVKImage& image, VansVKCommandBuffer& command,
		const void* data, VkDeviceSize size, VkBufferImageCopy region,
		VansVKImageUploadUse before, VansVKImageUploadUse after)
	{
		if (!data || size == 0 || region.bufferOffset != 0)
			return false;

		const VkDeviceSize offset = AlignUploadOffset(m_FrameStageBufferOffset);
		const VkDeviceSize limit = m_FrameStageBufferBaseOffset + m_FrameStageBufferCapacity;
		if (offset > limit || size > limit - offset)
			return false;

		if (!m_StageBuffer.SetBufferData(data, offset, size))
			return false;

		m_FrameStageBufferOffset = offset + size;
		region.bufferOffset = offset;
		RecordImageUpload(command, m_StageBuffer, image, &region, 1, SingleUploadRange(region), before, after);
		return true;
	}

	bool VansVKDevice::RecordDeviceImageData(VansVKImage& destImage,
		VansVKCommandBuffer& cmd,
		const void* data,
		int dataSize,
		VkOffset3D imageOffset,
		VkExtent3D imageSize,
		int mipLevel,
		int layerLevel,
		VkImageLayout finalLayout,
		VkPipelineStageFlags shaderReadStages)
	{
		if (!data || dataSize <= 0)
			return false;

		VANS_PROFILE_SCOPE("Video::Upload.RecordDeviceImageData", Vans::ProfileCategory::Video);
		const VkBufferImageCopy region{ 0, 0, 0,
			{ destImage.m_ImageAspect, static_cast<uint32_t>(mipLevel), static_cast<uint32_t>(layerLevel), 1 },
			imageOffset, imageSize };
		if (!RecordFrameImageUpload(destImage, cmd, data, static_cast<VkDeviceSize>(dataSize), region,
			PreviousSampledImageUse(destImage.GetImageLayout(), shaderReadStages),
			{ finalLayout, shaderReadStages, VK_ACCESS_SHADER_READ_BIT }))
		{
			VANS_LOG_ERROR("[VansVKDevice] 本帧 staging 上传失败，size=" << dataSize
				<< ", slotCapacity=" << m_FrameStageBufferCapacity);
			return false;
		}
		destImage.SetTrackedImageLayout(finalLayout);
		return true;
	}

	bool VansVKDevice::RecordDeviceImageBufferData(VansVKImage& destImage,
		VansVKCommandBuffer& cmd,
		VansVKBuffer& sourceBuffer,
		VkDeviceSize sourceOffset,
		VkOffset3D imageOffset,
		VkExtent3D imageSize,
		int mipLevel,
		int layerLevel,
		VkImageLayout finalLayout)
	{
		VANS_PROFILE_SCOPE("Video::Upload.RecordDeviceImageBufferData", Vans::ProfileCategory::Video);
		const VkBufferImageCopy region{ sourceOffset, 0, 0,
			{ destImage.m_ImageAspect, static_cast<uint32_t>(mipLevel), static_cast<uint32_t>(layerLevel), 1 },
			imageOffset, imageSize };
		RecordImageUpload(cmd, sourceBuffer, destImage, &region, 1, SingleUploadRange(region),
			PreviousSampledImageUse(destImage.GetImageLayout(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT),
			{ finalLayout, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT });
		destImage.SetTrackedImageLayout(finalLayout);
		return true;
	}

	bool VansVKDevice::SetDeviceBufferData(VansVKBuffer& dest_buffer, void* data, int data_offset, int data_size, VkDeviceSize buffer_offset, VkDeviceSize buffer_size)
	{
		if (!m_StageBuffer.SetBufferData(data, data_offset, data_size))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to stage buffer upload data. size=" << data_size);
			return false;
		}

		if (!m_MaintenanceGraphicsCommandBuffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			return false;
		}

		dest_buffer.SetBufferMemoryBarrier(m_MaintenanceGraphicsCommandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			{
				dest_buffer.m_VansVKBuffer,
				VK_ACCESS_TRANSFER_READ_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED
			}
		);

		VansVKMemoryManager::CopyBufferData(m_MaintenanceGraphicsCommandBuffer, m_StageBuffer, dest_buffer, { { VkDeviceSize(0),buffer_offset, buffer_size } });

		dest_buffer.SetBufferMemoryBarrier(m_MaintenanceGraphicsCommandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			{
				dest_buffer.m_VansVKBuffer,
				VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_ACCESS_TRANSFER_READ_BIT,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED
			}
		);
		if (!m_MaintenanceGraphicsCommandBuffer.EndCommandBufferRecord())
		{
			return false;
		}

		if (!VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue, m_VansVKLogicDevice, { m_MaintenanceGraphicsCommandBuffer.GetVKCommandBuffer() }, {}, {}, m_MaintenanceGraphicsCommandBuffer.m_CommandBufferFinishSubmitFence))
		{
			return false;
		}
		return m_MaintenanceGraphicsCommandBuffer.ResetCommandBuffer(false);
	}

	bool VansVKDevice::SetDeviceImageData(VansVKImage& dest_image, VansVKCommandBuffer& cmd, void* data, int data_offset, int data_size, VkOffset3D image_offset, VkExtent3D image_size, int mip_level, int layer_level)
	{
		return SetDeviceImageData(
			dest_image,
			cmd,
			data,
			data_offset,
			data_size,
			image_offset,
			image_size,
			mip_level,
			layer_level,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	bool VansVKDevice::SetDeviceImageData(VansVKImage& dest_image, VansVKCommandBuffer& cmd, void* data, int data_offset, int data_size, VkOffset3D image_offset, VkExtent3D image_size, int mip_level, int layer_level, VkImageLayout finalLayout)
	{
		if (!m_StageBuffer.SetBufferData(data, data_offset, data_size))
		{
			VANS_LOG_ERROR("[VansVKDevice] Failed to stage image upload data. size=" << data_size);
			return false;
		}

		if (!cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			return false;
		}

        // 首次上传初始化整张图像的布局；后续上传只转换目标 mip/layer，
        // 避免逐层更新把已完成的其他层遗留在 TRANSFER_DST。
        const VkImageLayout originalLayout = dest_image.m_ImageLayout;
        const bool firstUpload = originalLayout == VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageMemoryBarrier uploadBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        uploadBarrier.srcAccessMask = firstUpload ? 0 :
            (originalLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT :
                VK_ACCESS_SHADER_READ_BIT | (originalLayout == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_SHADER_WRITE_BIT : 0));
        uploadBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        uploadBarrier.oldLayout = originalLayout;
        uploadBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        uploadBarrier.srcQueueFamilyIndex = uploadBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        uploadBarrier.image = dest_image.m_VansVKImage;
        uploadBarrier.subresourceRange = firstUpload
            ? VkImageSubresourceRange{dest_image.m_ImageAspect, 0, dest_image.m_ImageCreateInfo.mipLevels,
                0, dest_image.m_ImageCreateInfo.arrayLayers}
            : VkImageSubresourceRange{dest_image.m_ImageAspect, static_cast<uint32_t>(mip_level), 1,
                static_cast<uint32_t>(layer_level), 1};
        cmd.PipelineBarrier(firstUpload ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, {}, {}, {uploadBarrier});

		VkImageSubresourceLayers destination_image_subresource =
		{
			dest_image.m_ImageAspect,
			static_cast<uint32_t>(mip_level),
			static_cast<uint32_t>(layer_level),
			1
		};

		VansVKMemoryManager::CopyBufferToImage(cmd, m_StageBuffer, dest_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			{
				{
					0,
					0,
					0,
					destination_image_subresource,
					image_offset,
					image_size,
				}
			});

        if (finalLayout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
        {
            uploadBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            uploadBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT
                | (finalLayout == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_SHADER_WRITE_BIT : 0);
            uploadBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            uploadBarrier.newLayout = finalLayout;
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                {}, {}, {uploadBarrier});
        }
        // TRANSFER_DST 是上传后立即生成目标层 mip 的暂态；FinalizeUploadedLayer
        // 完成该层后恢复整图 SHADER_READ_ONLY，再允许下一次层上传/采样。
        dest_image.SetTrackedImageLayout(finalLayout);

		if (!cmd.EndCommandBufferRecord())
		{
			return false;
		}

		if (!VansVKCommandBuffer::SubmitCommands(m_VansVKGraphicsQueue, m_VansVKLogicDevice, { cmd.GetVKCommandBuffer() }, {}, {}, cmd.m_CommandBufferFinishSubmitFence))
		{
			return false;
		}
		return cmd.ResetCommandBuffer(false);
	}


	bool VansVKDevice::SubmitTextureMipChainUploadBatch(
		VansVKCommandBuffer& cmd,
		const std::vector<VansTextureMipChainUpload>& uploads)
	{
		if (uploads.empty())
			return true;

		const VkDeviceSize stageCapacity = m_StageBuffer.GetBufferSize();
		if (stageCapacity == 0)
			return false;

		auto submitChunk = [&]() -> bool
		{
			if (!cmd.EndCommandBufferRecord())
				return false;
			if (!VansVKCommandBuffer::SubmitCommands(
				m_VansVKGraphicsQueue,
				m_VansVKLogicDevice,
				{ cmd.GetVKCommandBuffer() },
				{}, {},
				cmd.m_CommandBufferFinishSubmitFence))
			{
				return false;
			}
			return cmd.ResetCommandBuffer(false);
		};

		bool recording = false;
		VkDeviceSize stageOffset = 0;
		std::size_t submittedChunks = 0;
		for (const VansTextureMipChainUpload& upload : uploads)
		{
			if (!upload.destImage || !upload.data || upload.dataSize <= 0 || upload.regions.empty())
				return false;

			const VkDeviceSize alignedOffset = AlignUploadOffset(stageOffset);
			const VkDeviceSize uploadSize = static_cast<VkDeviceSize>(upload.dataSize);
			if (uploadSize > stageCapacity)
			{
				VANS_LOG_ERROR("[TextureBatchUpload] Single cooked texture exceeds staging capacity. size="
					<< upload.dataSize << ", capacity=" << stageCapacity);
				return false;
			}

			if (recording && alignedOffset + uploadSize > stageCapacity)
			{
				if (!submitChunk())
					return false;
				recording = false;
				stageOffset = 0;
				++submittedChunks;
			}

			const VkDeviceSize currentOffset = AlignUploadOffset(stageOffset);
			if (!recording)
			{
				if (!cmd.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
					return false;
				recording = true;
			}

			if (!m_StageBuffer.SetBufferData(upload.data, currentOffset, uploadSize))
				return false;

			VansVKImage& destImage = *upload.destImage;
			const VkImageLayout originalLayout = destImage.GetImageLayout();
			const auto before = originalLayout == VK_IMAGE_LAYOUT_UNDEFINED
				? VansVKImageUploadUse{ originalLayout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0 }
				: VansVKImageUploadUse{ originalLayout, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
					VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
			const auto& imageInfo = destImage.GetImageCreateInfo();
			const VkImageSubresourceRange range{ destImage.m_ImageAspect, 0, imageInfo.mipLevels,
				0, imageInfo.arrayLayers };
			std::vector<VkBufferImageCopy> adjustedRegions = upload.regions;
			for (VkBufferImageCopy& region : adjustedRegions)
				region.bufferOffset += currentOffset;
			RecordImageUpload(cmd, m_StageBuffer, destImage, adjustedRegions.data(),
				static_cast<uint32_t>(adjustedRegions.size()), range, before,
				{ upload.finalLayout, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT });
			destImage.SetTrackedImageLayout(upload.finalLayout);

			stageOffset = currentOffset + uploadSize;
		}

		if (recording)
		{
			if (!submitChunk())
				return false;
			++submittedChunks;
		}

		VANS_LOG("[TextureBatchUpload] Uploaded " << uploads.size()
			<< " cooked textures in " << submittedChunks << " submissions");
		return true;
	}
}
