#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansTexture.h"
#include <glm/gtc/packing.hpp>
#include "VansVKDevice.h"
#include "VansVKCommandBuffer.h"
#include "../../AssetCore/Importers/VansTextureCooker.h"
#include "../../AssetCore/VansTextureResidentMip.h"
#include "../../IOCore/VansReadFile.h"
#include "../../Util/VansLog.h"
#include "../../Util/VansProfiler.h"
#include <atomic>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <mutex>
#include <unordered_map>

#include <../../STBImge/stb_image.h>

namespace VansGraphics
{
	bool VansRgba8Image::IsValid() const
	{
		if (width <= 0 || height <= 0)
			return false;
		const std::uint64_t expectedSize =
			static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4u;
		return expectedSize == pixels.size();
	}

	namespace
	{
		std::atomic<std::uint64_t> g_TextureUploadFailures{ 0 };

		void RecordTextureUploadFailure()
		{
			g_TextureUploadFailures.fetch_add(1, std::memory_order_relaxed);
		}

		bool ReadStbImageFile(const std::string& path, std::string& bytes)
		{
			return !Vans::VansReadAll(path, bytes, (std::numeric_limits<int>::max)()) && !bytes.empty();
		}

		bool RetainCookedRgba8Mip0(
			const Vans::VansCookedTextureData& cooked,
            Vans::VansColorEncoding encoding, VansRgba8Image& image)
		{
			image = {};
			if (cooked.format != Vans::VansCookedTextureFormat::RGBA8 || cooked.mips.empty())
				return false;

			const Vans::VansCookedTextureMip& mip = cooked.mips.front();
			const std::uint64_t expectedSize =
				static_cast<std::uint64_t>(mip.width) * static_cast<std::uint64_t>(mip.height) * 4u;
			if (mip.width == 0 || mip.height == 0 || mip.size != expectedSize ||
				mip.offset > cooked.data.size() || mip.size > cooked.data.size() - mip.offset)
			{
				return false;
			}

			image.encoding = encoding;
			image.width = static_cast<int>(mip.width);
			image.height = static_cast<int>(mip.height);
			image.pixels.assign(
				cooked.data.begin() + static_cast<std::size_t>(mip.offset),
				cooked.data.begin() + static_cast<std::size_t>(mip.offset + mip.size));
			return image.IsValid();
		}

	}

	bool VansTexture::ResolveCookedTextureFormat(
		Vans::VansCookedTextureFormat cookedFormat,
		bool isSRGB,
		bool useCompress,
		int importChannel,
		VkFormat& result)
	{
		const auto expected = Vans::VansTextureArtifact::SelectFormat(
			importChannel, isSRGB, useCompress, cookedFormat == Vans::VansCookedTextureFormat::BC1);
		if (cookedFormat != expected)
			return false;
		switch (cookedFormat)
		{
		case Vans::VansCookedTextureFormat::BC1:
			result = isSRGB ? VK_FORMAT_BC1_RGB_SRGB_BLOCK : VK_FORMAT_BC1_RGB_UNORM_BLOCK;
			return true;
		case Vans::VansCookedTextureFormat::BC4:
			result = VK_FORMAT_BC4_UNORM_BLOCK;
			return true;
		case Vans::VansCookedTextureFormat::BC5:
			result = VK_FORMAT_BC5_UNORM_BLOCK;
			return true;
		case Vans::VansCookedTextureFormat::BC3:
			result = isSRGB ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
			return true;
		case Vans::VansCookedTextureFormat::RGBA8:
			result = isSRGB ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
			return true;
		case Vans::VansCookedTextureFormat::R8:
			result = isSRGB ? VK_FORMAT_R8_SRGB : VK_FORMAT_R8_UNORM;
			return true;
		case Vans::VansCookedTextureFormat::RG8:
			result = isSRGB ? VK_FORMAT_R8G8_SRGB : VK_FORMAT_R8G8_UNORM;
			return true;
		default:
			return false;
		}
	}

	// =====================================================================
	// 静态工具函数
	// =====================================================================

	static std::vector<uint8_t> DownsampleSourceMip(
		const void* source, int width, int height, int channels, int bytesPerChannel)
	{
		const int nextWidth = std::max(1, width / 2);
		const int nextHeight = std::max(1, height / 2);
		std::vector<uint8_t> output(static_cast<size_t>(nextWidth) * nextHeight *
			channels * bytesPerChannel);
		const auto* input = static_cast<const uint8_t*>(source);
		for (int y = 0; y < nextHeight; ++y)
		{
			for (int x = 0; x < nextWidth; ++x)
			{
				for (int channel = 0; channel < channels; ++channel)
				{
					const size_t outOffset =
						(static_cast<size_t>(y) * nextWidth + x) * channels * bytesPerChannel +
						channel * bytesPerChannel;
					const auto sampleOffset = [&](int sx, int sy) {
						return (static_cast<size_t>(std::min(sy, height - 1)) * width +
							std::min(sx, width - 1)) * channels * bytesPerChannel +
							channel * bytesPerChannel;
					};
					const size_t offsets[4] = {
						sampleOffset(x * 2, y * 2), sampleOffset(x * 2 + 1, y * 2),
						sampleOffset(x * 2, y * 2 + 1), sampleOffset(x * 2 + 1, y * 2 + 1)
					};
					if (bytesPerChannel == 1)
					{
						const unsigned sum = input[offsets[0]] + input[offsets[1]] +
							input[offsets[2]] + input[offsets[3]];
						output[outOffset] = static_cast<uint8_t>(sum >> 2);
					}
					else if (bytesPerChannel == 2)
					{
						unsigned sum = 0;
						for (size_t offset : offsets)
						{
							uint16_t value = 0;
							std::memcpy(&value, input + offset, sizeof(value));
							sum += value;
						}
						const uint16_t value = static_cast<uint16_t>(sum >> 2);
						std::memcpy(output.data() + outOffset, &value, sizeof(value));
					}
					else
					{
						float sum = 0.0f;
						for (size_t offset : offsets)
						{
							float value = 0.0f;
							std::memcpy(&value, input + offset, sizeof(value));
							sum += value;
						}
						const float value = sum * 0.25f;
						std::memcpy(output.data() + outOffset, &value, sizeof(value));
					}
				}
			}
		}
		return output;
	}

	struct RGBA8LayerUploadView
	{
		const uint8_t* pixels = nullptr;
		int width = 0;
		int height = 0;
		std::vector<uint8_t> resizedPixels;
	};

    static RGBA8LayerUploadView PrepareRGBA8LayerUpload(
        const uint8_t* sourcePixels, int sourceWidth, int sourceHeight,
        int targetWidth, int targetHeight, Vans::VansColorEncoding sourceEncoding,
        Vans::VansColorEncoding targetEncoding, VkFilter filter)
    {
        RGBA8LayerUploadView upload{};
        upload.pixels = sourcePixels;
        upload.width = targetWidth;
        upload.height = targetHeight;
        if (sourceWidth == targetWidth && sourceHeight == targetHeight && sourceEncoding == targetEncoding)
            return upload;

        upload.resizedPixels.resize(size_t(targetWidth) * targetHeight * 4);
        const float scaleX = float(sourceWidth) / float(targetWidth);
        const float scaleY = float(sourceHeight) / float(targetHeight);
        const auto sample = [&](int x, int y, size_t channel)
        {
            x = std::clamp(x, 0, sourceWidth - 1);
            y = std::clamp(y, 0, sourceHeight - 1);
            return Vans::DecodeColor8(sourcePixels[(size_t(y) * sourceWidth + x) * 4 + channel],
                channel == 3 ? Vans::VansColorEncoding::Linear : sourceEncoding);
        };
        for (int y = 0; y < targetHeight; ++y) for (int x = 0; x < targetWidth; ++x)
        {
            auto* target = upload.resizedPixels.data() + (size_t(y) * targetWidth + x) * 4;
            if (filter == VK_FILTER_NEAREST)
            {
                // 线性数据 LUT 保留其明确选择的最近邻策略与原有采样位置。
                const int sx = std::min(int(x * scaleX), sourceWidth - 1);
                const int sy = std::min(int(y * scaleY), sourceHeight - 1);
                if (sourceEncoding == targetEncoding)
                    std::memcpy(target, sourcePixels + (size_t(sy) * sourceWidth + sx) * 4, 4);
                else for (size_t c = 0; c < 4; ++c)
                    target[c] = Vans::EncodeColor8(sample(sx, sy, c), c == 3 ? Vans::VansColorEncoding::Linear : targetEncoding);
                continue;
            }
            // 与 GPU blit 的像素中心和边界夹取一致；先解码 RGB，过滤后再编码。
            const float sx = (float(x) + .5f) * scaleX - .5f;
            const float sy = (float(y) + .5f) * scaleY - .5f;
            const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
            const float tx = sx - float(x0), ty = sy - float(y0);
            for (size_t c = 0; c < 4; ++c)
            {
                const float top = sample(x0,y0,c)*(1-tx) + sample(x0+1,y0,c)*tx;
                const float bottom = sample(x0,y0+1,c)*(1-tx) + sample(x0+1,y0+1,c)*tx;
                target[c] = Vans::EncodeColor8(top*(1-ty) + bottom*ty,
                    c == 3 ? Vans::VansColorEncoding::Linear : targetEncoding);
            }
        }
        upload.pixels = upload.resizedPixels.data();
        return upload;
    }

	// =====================================================================
	// VansTexture 实现
	// =====================================================================

    struct VansTextureContentPublication final
    {
        std::mutex mutex;
        bool alive=true;
        std::uint64_t next=1;
        std::unordered_map<std::uint64_t,std::function<void()>> observers;
    };

    VansTexture::VansTexture() : m_TextureType(TEXTURE_2D), m_ContentPublication(std::make_shared<VansTextureContentPublication>()) {}
    VansTextureContentSubscription::VansTextureContentSubscription(std::shared_ptr<VansTextureContentPublication> publication,std::uint64_t token)
        :m_Publication(std::move(publication)),m_Token(token) {}
    VansTextureContentSubscription::~VansTextureContentSubscription()
    { std::lock_guard<std::mutex> lock(m_Publication->mutex);m_Publication->observers.erase(m_Token); }
    std::unique_ptr<VansTextureContentSubscription> VansTexture::ObserveSampledContent(std::function<void()> observer)
    {
        std::lock_guard<std::mutex> lock(m_ContentPublication->mutex);
        const auto token=m_ContentPublication->next++;m_ContentPublication->observers.emplace(token,std::move(observer));
        return std::unique_ptr<VansTextureContentSubscription>(new VansTextureContentSubscription(m_ContentPublication,token));
    }
    void VansTexture::NotifySampledContentChanged()
    {
        std::vector<std::function<void()>> callbacks;
        {std::lock_guard<std::mutex> lock(m_ContentPublication->mutex);if(!m_ContentPublication->alive)return;
         for(const auto& observer:m_ContentPublication->observers)callbacks.push_back(observer.second);}
        for(const auto& callback:callbacks)callback();
    }

	VansTexture::~VansTexture()
	{
        {std::lock_guard<std::mutex> lock(m_ContentPublication->mutex);
         m_ContentPublication->alive=false;m_ContentPublication->observers.clear();}
		if (m_SampledReference)
			m_SampledReference->m_Texture = nullptr;
		// 空纹理可在设备创建前或显式释放后析构，不应再访问全局设备指针。
		if (!m_Image.HasResources()) return;
		m_Image.DestroyVulkanImage(*(VkDevice*)m_GraphicsDevice->GetNativeGraphicsDevice());
	}

	std::shared_ptr<const VansTextureReference> VansTexture::GetSampledReference()
	{
		if (!m_SampledReference)
		{
			m_SampledReference = std::make_shared<VansTextureReference>();
			m_SampledReference->m_Texture = this;
		}
		return m_SampledReference;
	}

	void VansTexture::ExchangeStreamedImage(VansVKImage& candidate)
	{
		std::swap(m_Image, candidate);
		const auto extent = m_Image.GetImageDimension();
		m_TextureWidth = static_cast<int>(extent.width);
		m_TextureHeight = static_cast<int>(extent.height);
		m_TextureSlice = static_cast<int>(extent.depth);
	}

	std::uint64_t VansTexture::GetUploadFailureCount()
	{
		return g_TextureUploadFailures.load(std::memory_order_relaxed);
	}

	void VansTexture::ResetUploadFailureCount()
	{
		g_TextureUploadFailures.store(0, std::memory_order_relaxed);
	}

	// ----- 格式选择 -----

	VkFormat VansTexture::ChooseFormat(int channel, TexturePrecision precision, bool isSRGB)
	{
		static const VkFormat formats8_unorm[] = { VK_FORMAT_UNDEFINED, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM };
		static const VkFormat formats8_srgb[]  = { VK_FORMAT_UNDEFINED, VK_FORMAT_R8_SRGB,  VK_FORMAT_R8G8_SRGB,  VK_FORMAT_R8G8B8_SRGB,  VK_FORMAT_R8G8B8A8_SRGB  };
		static const VkFormat formats16[] = { VK_FORMAT_UNDEFINED, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM };
		static const VkFormat formats16f[] = { VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT };
		static const VkFormat formats32[] = { VK_FORMAT_UNDEFINED, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };

		if (channel < 1 || channel > 4) return VK_FORMAT_UNDEFINED;

		switch (precision)
		{
		case HIGH_PRES_32: return formats32[channel];
		case HDR_PRES_16:  return formats16f[channel];
		case MID_PRES_16:  return formats16[channel];
		case LOW_PRES_8:
		default:           return isSRGB ? formats8_srgb[channel] : formats8_unorm[channel];
		}
	}

	int VansTexture::CalculateMipLevels(int width, int height, bool generateMip)
	{
		if (!generateMip)
		{
			return 1;
		}

		return 1 + static_cast<int>(std::floor(std::log2(std::max(width, height))));
	}

	// ----- 文件读取 -----

	void* VansTexture::ReadTextureFile(const std::string& texture_path, TexturePrecision texture_precision, int& bytes_per_channel, int& width, int& height, int& num_components, int import_channel)
	{
		std::string bytes;
		if (!ReadStbImageFile(texture_path, bytes))
			return nullptr;
		const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
		const int size = static_cast<int>(bytes.size());
		if (import_channel < 1 || import_channel > 4)
			return nullptr;
		const int decodedChannels = import_channel < 3 ? 4 : import_channel;
		void* pixels = nullptr;
		switch (texture_precision)
		{
		case HIGH_PRES_32:
		case HDR_PRES_16:
			bytes_per_channel = 4;
			pixels = stbi_loadf_from_memory(data, size, &width, &height, &num_components, decodedChannels);
			break;
		case MID_PRES_16:
			bytes_per_channel = 2;
			pixels = stbi_load_16_from_memory(data, size, &width, &height, &num_components, decodedChannels);
			break;
		default:
			bytes_per_channel = 1;
			pixels = stbi_load_from_memory(data, size, &width, &height, &num_components, decodedChannels);
			break;
		}
		if (pixels && decodedChannels != import_channel)
		{
			auto* dst = static_cast<std::uint8_t*>(pixels);
			const auto stride = size_t(import_channel) * bytes_per_channel;
			for (size_t i = 1; i < size_t(width) * height; ++i)
				std::memcpy(dst + i * stride, dst + i * decodedChannels * bytes_per_channel, stride);
		}
		return pixels;
	}

	// ----- 通用辅助方法 -----

	bool VansTexture::SubmitAndWait(VansVKCommandBuffer& command_buffer, VkQueue queue, VkDevice device)
	{
		if (!command_buffer.EndCommandBufferRecord())
		{
			VANS_LOG_ERROR("[VansTexture] Failed to end texture upload command buffer.");
			return false;
		}
		// Upload/initial-layout work is consumed immediately by the next render
		// pass.  Wait before resetting this one-time command buffer so the image
		// transition is complete on the GPU, not only in m_ImageLayout tracking.
		if (!VansVKCommandBuffer::SubmitCommands(queue, device, { command_buffer.GetVKCommandBuffer() }, {}, {}, command_buffer.m_CommandBufferFinishSubmitFence, true))
		{
			VANS_LOG_ERROR("[VansTexture] Failed to submit texture upload command buffer.");
			return false;
		}
		if (!command_buffer.ResetCommandBuffer(false))
		{
			VANS_LOG_ERROR("[VansTexture] Failed to reset texture upload command buffer.");
			return false;
		}
		return true;
	}

	void VansTexture::GenerateMipmaps(VansVKCommandBuffer& command_buffer, int width, int height, int mipLevels)
	{
		GenerateMipmapsForLayer(
			command_buffer,
			width,
			height,
			mipLevels,
			0,
			VK_IMAGE_LAYOUT_UNDEFINED,
			0,
			VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
	}

	// ----- mip 链生成 -----

	void VansTexture::GenerateMipmapsForLayer(VansVKCommandBuffer& command_buffer, int width, int height, int mipLevels, int layerIndex)
	{
		GenerateMipmapsForLayer(
			command_buffer,
			width,
			height,
			mipLevels,
			layerIndex,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VK_ACCESS_SHADER_READ_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	}

	void VansTexture::GenerateMipmapsForLayer(
		VansVKCommandBuffer& command_buffer,
		int width,
		int height,
		int mipLevels,
		int layerIndex,
		VkImageLayout targetMipInitialLayout,
		VkAccessFlags targetMipInitialAccessMask,
		VkPipelineStageFlags targetMipInitialStage)
	{
		VkImageMemoryBarrier barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.image = m_Image.GetImage();
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.subresourceRange.aspectMask = m_Image.GetImageAspect();
		barrier.subresourceRange.baseArrayLayer = (uint32_t)layerIndex;
		barrier.subresourceRange.layerCount = 1;
		barrier.subresourceRange.levelCount = 1;

		int32_t mipW = width, mipH = height;

		for (int i = 1; i < mipLevels; ++i)
		{
			// mip i-1：TRANSFER_DST → TRANSFER_SRC（为本次 blit 提供源数据）
			barrier.subresourceRange.baseMipLevel = i - 1;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			command_buffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				{}, {}, { barrier });

			// mip i：按调用方声明的初始布局转换为 TRANSFER_DST，作为本次 blit 目标。
			barrier.subresourceRange.baseMipLevel = i;
			barrier.oldLayout = targetMipInitialLayout;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.srcAccessMask = targetMipInitialAccessMask;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			command_buffer.PipelineBarrier(
				targetMipInitialStage,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				{}, {}, { barrier });

			int32_t dstW = std::max(1, mipW / 2);
			int32_t dstH = std::max(1, mipH / 2);

			VkImageBlit blit{};
			blit.srcSubresource = { m_Image.GetImageAspect(), (uint32_t)(i - 1), (uint32_t)layerIndex, 1 };
			blit.srcOffsets[0] = { 0, 0, 0 };
			blit.srcOffsets[1] = { mipW, mipH, 1 };
			blit.dstSubresource = { m_Image.GetImageAspect(), (uint32_t)i, (uint32_t)layerIndex, 1 };
			blit.dstOffsets[0] = { 0, 0, 0 };
			blit.dstOffsets[1] = { dstW, dstH, 1 };

			command_buffer.BlitImageRegions(
				m_Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				{ blit }, VK_FILTER_LINEAR);

			// mip i-1：blit 完成后转回 SHADER_READ_ONLY，可被后续帧采样
			barrier.subresourceRange.baseMipLevel = i - 1;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			command_buffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				{}, {}, { barrier });

			mipW = dstW;
			mipH = dstH;
		}

		// 最后一级 mip 作为 blit 目标，从 TRANSFER_DST → SHADER_READ_ONLY
		barrier.subresourceRange.baseMipLevel = mipLevels - 1;
		barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		command_buffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			{}, {}, { barrier });
		m_Image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	void VansTexture::FinalizeUploadedLayer(VansVKCommandBuffer& command_buffer, int width, int height, int layerIndex)
	{
		const int mipLevels = static_cast<int>(m_Image.GetImageCreateInfo().mipLevels);
		if (mipLevels > 1)
		{
			GenerateMipmapsForLayer(command_buffer, width, height, mipLevels, layerIndex);
			return;
		}

		VkImageMemoryBarrier toShaderRead{};
		toShaderRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		toShaderRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		toShaderRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		toShaderRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		toShaderRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		toShaderRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShaderRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toShaderRead.image = m_Image.GetImage();
		toShaderRead.subresourceRange = { m_Image.GetImageAspect(), 0, 1u, static_cast<uint32_t>(layerIndex), 1u };
		command_buffer.PipelineBarrier(
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			{}, {}, { toShaderRead });
		m_Image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	bool VansTexture::UploadRawTexture(VansVKCommandBuffer& command_buffer, const void* data, size_t dataSize,
		int width, int height, VkFormat format, int levels, VkSamplerAddressMode addressMode,
		VkImageUsageFlags additionalUsage)
	{
		auto* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (!vkDevice || !data || !dataSize || dataSize > (std::numeric_limits<int>::max)() ||
			width <= 0 || height <= 0 || format == VK_FORMAT_UNDEFINED || levels <= 0)
		{
			RecordTextureUploadFailure();
			return false;
		}
		VkDevice device = vkDevice->GetLogicDevice();
		VkQueue queue = vkDevice->GetGraphicsQueue();
		VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | additionalUsage;
		if (levels > 1)
			usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		VkExtent3D extent = { uint32_t(width), uint32_t(height), 1 };
		if (!m_Image.CreateVulkanImage(device, extent, format, levels, 1,
			VK_IMAGE_TYPE_2D, usage, VK_SAMPLE_COUNT_1_BIT, false, true, true, addressMode))
		{
			RecordTextureUploadFailure();
			return false;
		}

		//上传mip 0
		VkOffset3D offset = { 0, 0, 0 };
		if (!vkDevice->SetDeviceImageData(m_Image, command_buffer, const_cast<void*>(data), 0, static_cast<int>(dataSize), offset, extent, 0, 0,
			levels > 1
				? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
				: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Uncompressed texture upload failed.");
			return false;
		}

		if (levels == 1)
		{
			m_Image.SetTrackedImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			return true;
		}
		if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Failed to begin texture mip/final layout command buffer.");
			return false;
		}

		GenerateMipmaps(command_buffer, width, height, levels);
		if (!SubmitAndWait(command_buffer, queue, device))
		{
			RecordTextureUploadFailure();
			return false;
		}
		return true;
	}

	// =====================================================================
	// 公开接口
	// =====================================================================

	bool VansTexture::LoadTexture(VansVKCommandBuffer& commandBuffer, const TextureLoadDesc& loadDesc)
	{
		m_RetainedRgba8Image = {};
		m_CookedImageFile.reset();
		if (loadDesc.precision == LOW_PRES_8)
		{
			auto* device = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
			VansTextureMipChainUpload upload;
			std::vector<std::uint8_t> storage;
			if (!device || !TryPrepareMipChainUpload(*device, loadDesc, upload, storage))
			{
				RecordTextureUploadFailure();
				VANS_LOG_ERROR("Cannot prepare texture: " << loadDesc.path);
				return false;
			}
			if (device->SubmitTextureMipChainUploadBatch(commandBuffer, { std::move(upload) }))
				return true;
			m_Image.DestroyVulkanImage(device->GetLogicDevice());
			m_CookedImageFile.reset();
			m_RetainedRgba8Image = {};
			m_TextureWidth = m_TextureHeight = 0;
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Texture mip chain upload failed: " << loadDesc.path);
			return false;
		}
		if (loadDesc.retainRgba8Pixels || !loadDesc.cookedPath.empty() || loadDesc.cookedFile ||
			loadDesc.importChannel < 1 || loadDesc.importChannel > 4)
		{
			VANS_LOG_ERROR("Invalid high precision texture request: " << loadDesc.path);
			return false;
		}

		int width = 0, height = 0, num_components = 0, bytes_per_channel = 1;
		std::unique_ptr<void, decltype(&stbi_image_free)> pixel_data(ReadTextureFile(
			loadDesc.path,
			loadDesc.precision,
			bytes_per_channel,
			width,
			height,
			num_components,
			loadDesc.importChannel), stbi_image_free);

		if (!pixel_data || width <= 0 || height <= 0 || num_components <= 0)
		{
			VANS_LOG_ERROR("Could not read image!");
			return false;
		}

		num_components = loadDesc.importChannel;
		std::vector<uint8_t> residentPixels;
		const void* uploadPixels = pixel_data.get();
		const std::uint32_t firstMip = Vans::SelectTextureResidentMip(
			static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
			loadDesc.maxResidentDimension);
		for (std::uint32_t mip = 0; mip < firstMip; ++mip)
		{
			residentPixels = DownsampleSourceMip(uploadPixels, width, height,
				num_components, bytes_per_channel);
			uploadPixels = residentPixels.data();
			width = std::max(1, width / 2);
			height = std::max(1, height / 2);
		}

		m_TextureWidth = width;
		m_TextureHeight = height;

		// Decode/downsample HDR as floats, then encode the selected GPU format.
		// HDR_PRES_16 must not pass through stb's clamped RGBA8 loader or average
		// half bit patterns as uint16 values during resident-mip downsampling.
		std::vector<std::uint16_t> halfPixels;
		if (loadDesc.precision == HDR_PRES_16)
		{
			if (bytes_per_channel != 4) { return false; }
			const auto count=static_cast<size_t>(width)*height*num_components;
			const auto* source=static_cast<const float*>(uploadPixels);
			halfPixels.resize(count);
			for (size_t i=0;i<count;++i)
			{
				if (!std::isfinite(source[i]))
				{ VANS_LOG_ERROR("Non-finite HDR texture sample: " << loadDesc.path); return false; }
				halfPixels[i]=glm::packHalf1x16(std::clamp(source[i],-65504.0f,65504.0f));
			}
			uploadPixels=halfPixels.data(); bytes_per_channel=2;
		}

		return UploadRawTexture(commandBuffer, uploadPixels, size_t(width) * height * num_components * bytes_per_channel,
			width, height, ChooseFormat(num_components, loadDesc.precision, loadDesc.isSRGB),
			CalculateMipLevels(width, height, loadDesc.needMip), loadDesc.addressMode);
	}

	static bool ReadTextureMipChain(const VansTexture::TextureLoadDesc& desc,
		Vans::VansCookedTextureData& cooked, std::string& error)
	{
		if (desc.cookedFile)
			return Vans::VansTextureCooker::LoadArtifact(desc.cookedFile, desc.cookedPath, cooked, error, desc.maxResidentDimension);
		if (!desc.cookedPath.empty())
			return Vans::VansTextureCooker::LoadArtifact(desc.cookedPath, cooked, error, desc.maxResidentDimension);

		std::string bytes;
		if (!ReadStbImageFile(desc.path, bytes))
		{
			error = "Cannot read source image";
			return false;
		}
		Vans::VansTextureAssetImportSettings settings;
		settings.linear = !desc.isSRGB;
		settings.compressed = desc.useCompress;
		settings.mipmapped = desc.needMip;
		settings.channelCount = desc.importChannel;
		settings.maxResidentDimension = desc.maxResidentDimension;
		settings.mips = desc.mips;
		return Vans::VansTextureCooker::EncodeSource(bytes, settings, cooked, error);
	}

	bool VansTexture::TryPrepareMipChainUpload(
		VansVKDevice& vkDevice,
		const TextureLoadDesc& loadDesc,
		VansTextureMipChainUpload& upload,
		std::vector<std::uint8_t>& uploadStorage,
		VansVKImageCreationOptions imageOptions)
	{
		if (loadDesc.precision != LOW_PRES_8)
			return false;

		Vans::VansCookedTextureData cooked;
		std::string error;
		if (!ReadTextureMipChain(loadDesc, cooked, error))
		{
			VANS_LOG_WARN("[VansTexture] " << error << " (" << loadDesc.path << ")");
			return false;
		}
		VkFormat format = VK_FORMAT_UNDEFINED;
		if (!ResolveCookedTextureFormat(cooked.format, loadDesc.isSRGB,
			loadDesc.useCompress, loadDesc.importChannel, format) ||
			cooked.width == 0 || cooked.height == 0 || cooked.mips.empty() || cooked.data.empty() ||
			cooked.data.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
		{
			return false;
		}
		if (loadDesc.retainRgba8Pixels &&
			!RetainCookedRgba8Mip0(cooked,
                loadDesc.isSRGB ? Vans::VansColorEncoding::SRGB : Vans::VansColorEncoding::Linear, m_RetainedRgba8Image))
		{
			return false;
		}

		VkDevice device = vkDevice.GetLogicDevice();
		const VkExtent3D extent = { cooked.width, cooked.height, 1 };
		if (!m_Image.CreateVulkanImage(
			device,
			extent,
			format,
			static_cast<uint32_t>(cooked.mips.size()),
			1,
			VK_IMAGE_TYPE_2D,
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			VK_SAMPLE_COUNT_1_BIT,
			false,
			true,
			true,
			loadDesc.addressMode, false, VK_COMPARE_OP_LESS_OR_EQUAL, VK_IMAGE_VIEW_TYPE_MAX_ENUM, imageOptions))
		{
			return false;
		}

		const auto label = loadDesc.cookedPath.empty() ? "Texture/Source/" + loadDesc.path
		                                                : "Texture/Cooked/" + loadDesc.cookedPath;
		m_Image.SetAllocationDiagnosticName(label.c_str());
		std::vector<VkBufferImageCopy> regions;
		regions.reserve(cooked.mips.size());
		for (std::size_t mipIndex = 0; mipIndex < cooked.mips.size(); ++mipIndex)
		{
			const Vans::VansCookedTextureMip& mip = cooked.mips[mipIndex];
			VkBufferImageCopy region{};
			region.bufferOffset = static_cast<VkDeviceSize>(mip.offset);
			region.bufferRowLength = 0;
			region.bufferImageHeight = 0;
			region.imageSubresource = {
				VK_IMAGE_ASPECT_COLOR_BIT,
				static_cast<uint32_t>(mipIndex),
				0,
				1
			};
			region.imageOffset = { 0, 0, 0 };
			region.imageExtent = { mip.width, mip.height, 1 };
			regions.push_back(region);
		}

		uploadStorage = std::move(cooked.data);
		upload.destImage = &m_Image;
		upload.data = uploadStorage.data();
		upload.dataSize = static_cast<int>(uploadStorage.size());
		upload.regions = std::move(regions);
		upload.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		m_TextureWidth = static_cast<int>(cooked.width);
		m_TextureHeight = static_cast<int>(cooked.height);
		m_CookedImageFile = loadDesc.cookedFile ? std::make_optional(loadDesc.cookedFile.Metadata()) : std::nullopt;
		return true;
	}

	std::uint64_t VansTexture::LoadCubeTexture(VansVKCommandBuffer& command_buffer, std::string texture_parent_path, bool isSRGB, std::uint32_t maxResidentDimension)
	{
		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		VkDevice device = vkDevice->GetLogicDevice();
		VkQueue queue = vkDevice->GetGraphicsQueue();

		const char* faceNames[] = { "/Right.hdr", "/Left.hdr", "/Top.hdr", "/Bottom.hdr", "/Front.hdr", "/Back.hdr" };
		bool imageCreated = false;
        uint64_t contentHash = 14695981039346656037ull;
        bool sourceHDR = false;
        int sourceCubeWidth = 0, sourceCubeHeight = 0;
        int cubeWidth = 0, cubeHeight = 0;

		for (int face = 0; face < 6; ++face)
		{
			std::string path = texture_parent_path + faceNames[face];
			int width = 0, height = 0, num_components = 0;
            std::string bytes;
            if (!ReadStbImageFile(path, bytes))
                throw std::runtime_error("Cannot read cubemap face: " + path);
            const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
            const int size = static_cast<int>(bytes.size());
            const bool hdr = stbi_is_hdr_from_memory(data, size) != 0;
            std::unique_ptr<void, void(*)(void*)> pixels(hdr
                ? static_cast<void*>(stbi_loadf_from_memory(data, size, &width, &height, &num_components, 4))
                : static_cast<void*>(stbi_load_from_memory(data, size, &width, &height, &num_components, 4)), stbi_image_free);
            if (!pixels || width <= 0 || height <= 0 || width != height ||
                (imageCreated && (hdr != sourceHDR || width != sourceCubeWidth || height != sourceCubeHeight)))
                throw std::runtime_error("Cubemap faces must be readable, square, equal-size and have consistent precision: " + path);
            sourceHDR = hdr; sourceCubeWidth = width; sourceCubeHeight = height;
            num_components = 4;
            std::vector<uint8_t> residentPixels;
            const void* residentSource = pixels.get();
            const std::uint32_t firstMip = Vans::SelectTextureResidentMip(
                static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                maxResidentDimension);
            for (std::uint32_t mip = 0; mip < firstMip; ++mip)
            {
                residentPixels = DownsampleSourceMip(residentSource, width, height, 4,
                    hdr ? sizeof(float) : sizeof(uint8_t));
                residentSource = residentPixels.data();
                width = std::max(1, width / 2);
                height = std::max(1, height / 2);
            }
            cubeWidth = width; cubeHeight = height;
            std::vector<uint16_t> linearHalf;
            const void* uploadPixels = residentSource;
            if (hdr)
            {
                const auto* linearBytes = static_cast<const uint8_t*>(residentSource);
                linearHalf.resize(size_t(width) * height * 4u);
                for (size_t component = 0; component < linearHalf.size(); ++component)
                {
                    float value = 0.0f;
                    std::memcpy(&value, linearBytes + component * sizeof(float), sizeof(float));
                    if (!std::isfinite(value) || std::abs(value) > 65504.0f)
                        throw std::runtime_error("Cubemap radiance exceeds finite RGBA16F range: " + path);
                    linearHalf[component] = glm::packHalf1x16(value);
                }
                uploadPixels = linearHalf.data();
            }
            const size_t dataSize = size_t(width) * height * 4u * (hdr ? sizeof(uint16_t) : sizeof(uint8_t));
            const auto* content = static_cast<const uint8_t*>(uploadPixels);
            for (size_t byte = 0; byte < dataSize; ++byte)
            { contentHash ^= content[byte]; contentHash *= 1099511628211ull; }
            if (dataSize > static_cast<size_t>((std::numeric_limits<int>::max)()))
                throw std::runtime_error("Cubemap face exceeds upload size limit: " + path);

			if (!imageCreated)
			{
				VkExtent3D extent = { (uint32_t)width, (uint32_t)height, 1 };
				VkFormat format = hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : ChooseFormat(num_components, LOW_PRES_8, isSRGB);
				m_Image.CreateVulkanImage(device, extent, format, CalculateMipLevels(width, height, true), 1,
					VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
					VK_SAMPLE_COUNT_1_BIT, true, true, true);
				imageCreated = true;
			}

			VkOffset3D offset = { 0, 0, 0 };
			VkExtent3D extent = { (uint32_t)width, (uint32_t)height, 1 };
			if (!vkDevice->SetDeviceImageData(m_Image, command_buffer, const_cast<void*>(uploadPixels), 0, static_cast<int>(dataSize), offset, extent, 0, face))
			{
				RecordTextureUploadFailure();
				VANS_LOG_ERROR("Cube texture upload failed at face " << face << ": " << path);
				throw std::runtime_error("Cubemap upload failed: " + path);
			}

			if (face == 0)
			{
				m_TextureWidth = width;
				m_TextureHeight = height;
			}
		}

		// 静态天空提供完整辐射 mip 链，供 IBL 按积分样本的立体角过滤。
		if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Cube texture final layout command buffer begin failed: " << texture_parent_path);
			throw std::runtime_error("Cubemap layout transition failed: " + texture_parent_path);
		}
		m_Image.SetImageMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			{
				m_Image.GetImage(),
				VK_ACCESS_SHADER_READ_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT,
				m_Image.GetImageLayout(),
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED,
				m_Image.GetImageAspect()
			});
		for (int face = 0; face < 6; ++face)
			GenerateMipmapsForLayer(command_buffer, cubeWidth, cubeHeight,
				static_cast<int>(m_Image.GetImageCreateInfo().mipLevels), face,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT);
		m_Image.SetImageMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			{ m_Image.GetImage(), VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
			  VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
			  VK_QUEUE_FAMILY_IGNORED, m_Image.GetImageAspect() });
		if (!SubmitAndWait(command_buffer, queue, device))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Cube texture final layout submit failed: " << texture_parent_path);
            throw std::runtime_error("Cubemap layout submit failed: " + texture_parent_path);
		}
	    return contentHash;
	}

	void VansTexture::LoadFromMemory(VansVKCommandBuffer& command_buffer,
		const void* data, size_t dataSize,
		int width, int height, VkFormat format,
		VkSamplerAddressMode addressMode, VkImageUsageFlags additionalUsage)
	{
		m_TextureWidth = width;
		m_TextureHeight = height;
		m_TextureSlice = 1;
		if (!UploadRawTexture(command_buffer, data, dataSize, width, height, format, 1, addressMode, additionalUsage))
		{
			VANS_LOG_ERROR("Texture memory upload failed.");
		}
	}

	void VansTexture::InitTextureArray(VansVKCommandBuffer& command_buffer,
		int width, int height, int layerCount, VkFormat format,
		bool generateMip, VkSamplerAddressMode addressMode)
	{
		m_TextureWidth = width;
		m_TextureHeight = height;
		m_TextureSlice = layerCount;

		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		VkDevice device = vkDevice->GetLogicDevice();
		VkQueue queue = vkDevice->GetGraphicsQueue();

		int mipLevels = CalculateMipLevels(width, height, generateMip);

		// 创建 2D 贴图数组：VK_IMAGE_TYPE_2D + layer_num > 1 → VK_IMAGE_VIEW_TYPE_2D_ARRAY
		// TRANSFER_SRC_BIT：BlitImageRegions 将已上传的 mip 0 逐级下采样时需要读源
		VkExtent3D extent = { (uint32_t)width, (uint32_t)height, 1 };
		m_Image.CreateVulkanImage(device, extent, format, mipLevels, (uint32_t)layerCount,
			VK_IMAGE_TYPE_2D,
			VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_SAMPLE_COUNT_1_BIT, false, true, true, addressMode);

		// 将所有层从 UNDEFINED → SHADER_READ_ONLY_OPTIMAL
		if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Texture array initial layout command buffer begin failed.");
			return;
		}
		m_Image.SetImageMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			{
				m_Image.GetImage(),
				VK_ACCESS_NONE,
				VK_ACCESS_SHADER_READ_BIT,
				m_Image.GetImageLayout(),
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED,
				m_Image.GetImageAspect()
			});
		if (!SubmitAndWait(command_buffer, queue, device))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Texture array initial layout submit failed.");
		}
	}

    bool VansTexture::LoadTextureLayer(VansVKCommandBuffer& command_buffer,
        const std::string& texturePath, int layerIndex, bool isSRGB)
    {
        int width=0, height=0, channels=0, bytesPerChannel=0;
        void* pixels=ReadTextureFile(texturePath, LOW_PRES_8, bytesPerChannel, width, height, channels, 4);
        if (!pixels) return false;
        const bool uploaded=UpdateArrayLayerFromPixels(command_buffer,
            static_cast<const uint8_t*>(pixels), width, height, layerIndex,
            isSRGB ? Vans::VansColorEncoding::SRGB : Vans::VansColorEncoding::Linear, VK_FILTER_NEAREST);
        stbi_image_free(pixels);
        return uploaded;
    }

	// ===========================================================================
	// UpdateArrayLayerFromPixels — 每帧将视频帧 CPU 像素写入贴图数组指定层
	// 与 LoadTextureLayer 相同流程，但直接接收像素指针而无需读取文件。
	// ===========================================================================
	bool VansTexture::UpdateArrayLayerFromPixels(VansVKCommandBuffer& command_buffer,
		const uint8_t* pixels, int srcW, int srcH, int layerIndex,
        Vans::VansColorEncoding sourceEncoding, VkFilter filter)
	{
		if (!pixels || srcW <= 0 || srcH <= 0 || layerIndex < 0 || layerIndex >= m_TextureSlice ||
            (filter != VK_FILTER_NEAREST && filter != VK_FILTER_LINEAR) ||
            (m_Image.GetImageCreateInfo().format != VK_FORMAT_R8G8B8A8_UNORM &&
             m_Image.GetImageCreateInfo().format != VK_FORMAT_R8G8B8A8_SRGB))
		{
			VANS_LOG_ERROR("[VansTexture] UpdateArrayLayerFromPixels: 参数无效 layer=" << layerIndex);
			return false;
		}

		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (!vkDevice) return false;

		RGBA8LayerUploadView upload{};
		{
			VANS_PROFILE_SCOPE("RectLightEmissive::ResizeCPU", Vans::ProfileCategory::Video);
			upload = PrepareRGBA8LayerUpload(pixels, srcW, srcH, m_TextureWidth, m_TextureHeight,
                sourceEncoding, m_Image.GetImageCreateInfo().format == VK_FORMAT_R8G8B8A8_SRGB ? Vans::VansColorEncoding::SRGB : Vans::VansColorEncoding::Linear, filter);
		}

		size_t dataSize = size_t(upload.width) * upload.height * 4;
		VkExtent3D extent = { (uint32_t)upload.width, (uint32_t)upload.height, 1 };
		VkOffset3D zeroOffset = { 0, 0, 0 };
		// SetDeviceImageData 上传 mip 0，并通过 fence 同步等待
		if (!vkDevice->SetDeviceImageData(m_Image, command_buffer,
			const_cast<uint8_t*>(upload.pixels), 0, (int)dataSize, zeroOffset, extent, 0, layerIndex,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("[VansTexture] UpdateArrayLayerFromPixels: GPU upload failed layer=" << layerIndex);
			return false;
		}

		// 重新生成该层的完整 mip 链（与 LoadTextureLayer 逻辑完全一致）
		{
			VkQueue queue = vkDevice->GetGraphicsQueue();
			VkDevice device = vkDevice->GetLogicDevice();

			if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
			{
				RecordTextureUploadFailure();
				VANS_LOG_ERROR("[VansTexture] UpdateArrayLayerFromPixels: mip/final layout command buffer begin failed layer=" << layerIndex);
				return false;
			}
			FinalizeUploadedLayer(command_buffer, upload.width, upload.height, layerIndex);
			if (!SubmitAndWait(command_buffer, queue, device))
			{
				RecordTextureUploadFailure();
				VANS_LOG_ERROR("[VansTexture] UpdateArrayLayerFromPixels: mip/final layout submit failed layer=" << layerIndex);
				return false;
			}
		}

		return true;
	}

	// ===========================================================================
	// RecordArrayLayerUploadFromPixels — 录制贴图数组层更新，合并进当前帧提交
	// 与立即上传共用颜色转换、过滤和 mip 链生成。
	// ===========================================================================
	bool VansTexture::RecordArrayLayerUploadFromPixels(VansVKCommandBuffer& command_buffer,
		const uint8_t* pixels, int srcW, int srcH, int layerIndex,
        Vans::VansColorEncoding sourceEncoding, VkFilter filter)
	{
		if (!pixels || srcW <= 0 || srcH <= 0 || layerIndex < 0 || layerIndex >= m_TextureSlice ||
            (filter != VK_FILTER_NEAREST && filter != VK_FILTER_LINEAR) ||
            (m_Image.GetImageCreateInfo().format != VK_FORMAT_R8G8B8A8_UNORM &&
             m_Image.GetImageCreateInfo().format != VK_FORMAT_R8G8B8A8_SRGB))
		{
			VANS_LOG_ERROR("[VansTexture] RecordArrayLayerUploadFromPixels: 参数无效 layer=" << layerIndex);
			return false;
		}

		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (!vkDevice) return false;

		// 颜色与线性数据由调用方显式声明，不根据上传时机选择不同的过滤结果。
		RGBA8LayerUploadView upload = PrepareRGBA8LayerUpload(
			pixels, srcW, srcH, m_TextureWidth, m_TextureHeight,
            sourceEncoding, m_Image.GetImageCreateInfo().format == VK_FORMAT_R8G8B8A8_SRGB ? Vans::VansColorEncoding::SRGB : Vans::VansColorEncoding::Linear, filter);

		size_t dataSize = size_t(upload.width) * upload.height * 4;
		VkExtent3D extent = { (uint32_t)upload.width, (uint32_t)upload.height, 1 };
		VkOffset3D zeroOffset = { 0, 0, 0 };
		{
			VANS_PROFILE_SCOPE("RectLightVideo::UploadArrayLayer", Vans::ProfileCategory::Video);
			if (!vkDevice->RecordDeviceImageData(m_Image, command_buffer,
				upload.pixels, static_cast<int>(dataSize), zeroOffset, extent,
				0, layerIndex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
			{
				RecordTextureUploadFailure();
				return false;
			}
		}

		FinalizeUploadedLayer(command_buffer, upload.width, upload.height, layerIndex);

		return true;
	}

	// ===========================================================================
	// RecordArrayLayerCopyFromTexture — 从 GPU 视频纹理直接写入贴图数组层
	// 避免 RectLight 视频路径对同一帧像素进行第二次 CPU staging 上传。
	// ===========================================================================
	bool VansTexture::RecordArrayLayerCopyFromTexture(VansVKCommandBuffer& command_buffer,
		VansTexture* sourceTexture, int layerIndex)
	{
		if (!sourceTexture || layerIndex < 0 || layerIndex >= m_TextureSlice ||
			sourceTexture->GetWidth() <= 0 || sourceTexture->GetHeight() <= 0)
		{
			VANS_LOG_ERROR("[VansTexture] RecordArrayLayerCopyFromTexture: 参数无效 layer=" << layerIndex);
			return false;
		}

		VansVKImage& sourceImage = sourceTexture->GetImage();
        if ((sourceImage.GetImageCreateInfo().usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0 ||
            (m_Image.GetImageCreateInfo().usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0)
            return false;
		const int sourceW = sourceTexture->GetWidth();
		const int sourceH = sourceTexture->GetHeight();
		const VkImageLayout sourceOriginalLayout = sourceImage.GetImageLayout();
		const VkImageLayout targetOriginalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		{
			VANS_PROFILE_SCOPE("RectLightVideo::GpuCopy.SetupBarriers", Vans::ProfileCategory::Video);
			VkImageMemoryBarrier sourceToTransfer{};
			sourceToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			sourceToTransfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			sourceToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			sourceToTransfer.oldLayout = sourceOriginalLayout;
			sourceToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			sourceToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			sourceToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			sourceToTransfer.image = sourceImage.GetImage();
			sourceToTransfer.subresourceRange = { sourceImage.GetImageAspect(), 0, 1u, 0, 1u };

			VkImageMemoryBarrier targetToTransfer{};
			targetToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			targetToTransfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			targetToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			targetToTransfer.oldLayout = targetOriginalLayout;
			targetToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			targetToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			targetToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			targetToTransfer.image = m_Image.GetImage();
			targetToTransfer.subresourceRange = { m_Image.GetImageAspect(), 0, 1u, static_cast<uint32_t>(layerIndex), 1u };

			command_buffer.PipelineBarrier(
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				{}, {}, { sourceToTransfer, targetToTransfer });
		}

		if (sourceW == m_TextureWidth && sourceH == m_TextureHeight &&
            sourceImage.GetImageCreateInfo().format == m_Image.GetImageCreateInfo().format)
		{
			VANS_PROFILE_SCOPE("RectLightVideo::GpuCopy.CopyImage", Vans::ProfileCategory::Video);
			VkImageCopy copyRegion{};
			copyRegion.srcSubresource = { sourceImage.GetImageAspect(), 0, 0, 1 };
			copyRegion.srcOffset = { 0, 0, 0 };
			copyRegion.dstSubresource = { m_Image.GetImageAspect(), 0, static_cast<uint32_t>(layerIndex), 1 };
			copyRegion.dstOffset = { 0, 0, 0 };
			copyRegion.extent = { static_cast<uint32_t>(m_TextureWidth), static_cast<uint32_t>(m_TextureHeight), 1u };
			command_buffer.CopyImageRegions(sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { copyRegion });
		}
		else
		{
			VANS_PROFILE_SCOPE("RectLightVideo::GpuCopy.BlitScale", Vans::ProfileCategory::Video);
			VkImageBlit blitRegion{};
			blitRegion.srcSubresource = { sourceImage.GetImageAspect(), 0, 0, 1 };
			blitRegion.srcOffsets[0] = { 0, 0, 0 };
			blitRegion.srcOffsets[1] = { sourceW, sourceH, 1 };
			blitRegion.dstSubresource = { m_Image.GetImageAspect(), 0, static_cast<uint32_t>(layerIndex), 1 };
			blitRegion.dstOffsets[0] = { 0, 0, 0 };
			blitRegion.dstOffsets[1] = { m_TextureWidth, m_TextureHeight, 1 };
			command_buffer.BlitImageRegions(sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				m_Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { blitRegion }, VK_FILTER_LINEAR);
		}

		{
			VANS_PROFILE_SCOPE("RectLightVideo::GpuCopy.RestoreSource", Vans::ProfileCategory::Video);
			VkImageMemoryBarrier sourceToOriginal{};
			sourceToOriginal.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			sourceToOriginal.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			sourceToOriginal.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			sourceToOriginal.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			sourceToOriginal.newLayout = sourceOriginalLayout;
			sourceToOriginal.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			sourceToOriginal.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			sourceToOriginal.image = sourceImage.GetImage();
			sourceToOriginal.subresourceRange = { sourceImage.GetImageAspect(), 0, 1u, 0, 1u };

			command_buffer.PipelineBarrier(
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				{}, {}, { sourceToOriginal });
			sourceImage.SetTrackedImageLayout(sourceOriginalLayout);
		}

		FinalizeUploadedLayer(command_buffer, m_TextureWidth, m_TextureHeight, layerIndex);
		return true;
	}

	bool VansTexture::InitTextureWithoutData(VansVKCommandBuffer& command_buffer, int width, int height, int slice, VkFormat format, VkImageViewType viewType, bool generateMip, bool enableRandomWrite, VkSamplerAddressMode addressMode, uint32_t mipLevelLimit, const char* origin)
	{
		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		const bool isArray = viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY;
		const bool is3D = viewType == VK_IMAGE_VIEW_TYPE_3D;
		const bool isCube = viewType == VK_IMAGE_VIEW_TYPE_CUBE;
		if (!vkDevice || width <= 0 || height <= 0 || slice <= 0 ||
			(!is3D && !isCube && !isArray && viewType != VK_IMAGE_VIEW_TYPE_2D) ||
			(!is3D && !isArray && slice != 1) || (isCube && width != height))
		{
			RecordTextureUploadFailure();
			return false;
		}
		m_TextureWidth = width;
		m_TextureHeight = height;
		m_TextureSlice = slice;

		VkDevice device = vkDevice->GetLogicDevice();
		VkQueue queue = vkDevice->GetGraphicsQueue();

		int mipLevels = CalculateMipLevels(is3D ? (std::max)(width, slice) : width, height, generateMip);
        if (mipLevelLimit != 0)
            mipLevels = static_cast<int>((std::min)(static_cast<uint32_t>(mipLevels), mipLevelLimit));

		VkExtent3D extent = { (uint32_t)width, (uint32_t)height, is3D ? (uint32_t)slice : 1u };
		if (!m_Image.CreateVulkanImage(device, extent, format, mipLevels, isArray ? uint32_t(slice) : 1u,
			is3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_SAMPLE_COUNT_1_BIT, isCube, true, true, addressMode, false, VK_COMPARE_OP_LESS_OR_EQUAL, viewType, {}, origin))
		{
			RecordTextureUploadFailure();
			return false;
		}

		VkImageLayout targetLayout = enableRandomWrite ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("InitTextureWithoutData: initial layout command buffer begin failed.");
			return false;
		}
		m_Image.SetImageMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
			{
				m_Image.GetImage(),
				VK_ACCESS_NONE,
				VK_ACCESS_NONE,
				m_Image.GetImageLayout(),
				targetLayout,
				VK_QUEUE_FAMILY_IGNORED,
				VK_QUEUE_FAMILY_IGNORED,
				m_Image.GetImageAspect()
			});
		if (!SubmitAndWait(command_buffer, queue, device))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("InitTextureWithoutData: initial layout submit failed.");
			return false;
		}
		return true;
	}

	bool VansTexture::InitCubeTextureArray(VansVKCommandBuffer& command_buffer,
		int width, int height, int cubeCount, int numComponents,
		bool generateMip, TexturePrecision texturePrecision, VkSamplerAddressMode addressMode)
	{
		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (!vkDevice || width <= 0 || height != width || cubeCount <= 0
			|| uint32_t(cubeCount) > vkDevice->GetDeviceProperties().limits.maxImageArrayLayers / 6u)
			return false;
		m_TextureType = TEXTURE_CUBE;
		m_TextureWidth = width;
		m_TextureHeight = height;
		m_TextureSlice = std::max(cubeCount, 1) * 6;

		VkDevice device = vkDevice->GetLogicDevice();
		VkQueue queue = vkDevice->GetGraphicsQueue();
		const VkFormat format = ChooseFormat(numComponents, texturePrecision);
		const int mipLevels = CalculateMipLevels(width, height, generateMip);
		const VkExtent3D extent = { (uint32_t)width, (uint32_t)height, 1u };

		if (!m_Image.CreateVulkanImage(device, extent, format, mipLevels,
			(uint32_t)std::max(cubeCount, 1), VK_IMAGE_TYPE_2D,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
			VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			VK_SAMPLE_COUNT_1_BIT, true, true, true, addressMode, false,
			VK_COMPARE_OP_LESS_OR_EQUAL, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY))
		{
			RecordTextureUploadFailure();
			return false;
		}

		if (!command_buffer.BeginCommandBufferRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Cube texture array initial layout command buffer begin failed.");
			return false;
		}
		m_Image.SetImageMemoryBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
			VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
			{ m_Image.GetImage(), VK_ACCESS_NONE, VK_ACCESS_NONE,
			  m_Image.GetImageLayout(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			  VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
			  m_Image.GetImageAspect() });
		if (!SubmitAndWait(command_buffer, queue, device))
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("Cube texture array initial layout submit failed.");
			return false;
		}
		return true;
	}

	bool VansTexture::LoadTexture3DFromSlices(VansVKCommandBuffer& command_buffer,
		const std::string& slicePathFormat, int sliceCount,
		int importChannel, VkSamplerAddressMode addressMode)
	{
		if (sliceCount <= 0 || importChannel < 1 || importChannel > 4)
		{
			VANS_LOG_ERROR("LoadTexture3DFromSlices: 参数无效, sliceCount=" << sliceCount << ", importChannel=" << importChannel);
			return false;
		}

		VansVKDevice* vkDevice = dynamic_cast<VansVKDevice*>(m_GraphicsDevice);
		if (vkDevice == nullptr)
		{
			VANS_LOG_ERROR("LoadTexture3DFromSlices: Vulkan 设备无效");
			return false;
		}

		auto makeSlicePath = [&slicePathFormat](int sliceIndex) -> std::string
		{
			char pathBuffer[1024] = {};
			std::snprintf(pathBuffer, sizeof(pathBuffer), slicePathFormat.c_str(), sliceIndex);
			return std::string(pathBuffer);
		};

		int width = 0;
		int height = 0;
		int numComponents = 0;
		int bytesPerChannel = 0;
		std::string firstPath = makeSlicePath(0);
		auto* firstPixels = static_cast<stbi_uc*>(ReadTextureFile(
			firstPath, LOW_PRES_8, bytesPerChannel, width, height, numComponents, importChannel));
		if (firstPixels == nullptr || width <= 0 || height <= 0)
		{
			VANS_LOG_ERROR("LoadTexture3DFromSlices: 无法读取首张切片: " << firstPath);
			if (firstPixels != nullptr) stbi_image_free(firstPixels);
			return false;
		}

		VANS_LOG("Load 3D Texture Slices: " << slicePathFormat << ", size=" << width << "x" << height << "x" << sliceCount);
		InitTextureWithoutData(command_buffer, width, height, sliceCount,
			ChooseFormat(importChannel, LOW_PRES_8), VK_IMAGE_VIEW_TYPE_3D, false, false, addressMode);

		auto uploadSlice = [&](const stbi_uc* pixels, int sliceIndex) -> bool
		{
			VkOffset3D imageOffset = { 0, 0, sliceIndex };
			VkExtent3D imageExtent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1u };
			const int dataSize = width * height * importChannel;
			return vkDevice->SetDeviceImageData(m_Image, command_buffer,
				(void*)pixels, 0, dataSize, imageOffset, imageExtent, 0, 0);
		};

		bool success = uploadSlice(firstPixels, 0);
		stbi_image_free(firstPixels);

		for (int sliceIndex = 1; success && sliceIndex < sliceCount; ++sliceIndex)
		{
			int sliceWidth = 0;
			int sliceHeight = 0;
			int sliceComponents = 0;
			std::string slicePath = makeSlicePath(sliceIndex);
			auto* pixels = static_cast<stbi_uc*>(ReadTextureFile(
				slicePath, LOW_PRES_8, bytesPerChannel, sliceWidth, sliceHeight, sliceComponents, importChannel));
			if (pixels == nullptr)
			{
				VANS_LOG_ERROR("LoadTexture3DFromSlices: 无法读取切片: " << slicePath);
				success = false;
				break;
			}

			if (sliceWidth != width || sliceHeight != height)
			{
				VANS_LOG_ERROR("LoadTexture3DFromSlices: 切片尺寸不一致: " << slicePath
					<< ", expected=" << width << "x" << height
					<< ", actual=" << sliceWidth << "x" << sliceHeight);
				stbi_image_free(pixels);
				success = false;
				break;
			}

			success = uploadSlice(pixels, sliceIndex);
			stbi_image_free(pixels);
		}

		if (!success)
		{
			RecordTextureUploadFailure();
			VANS_LOG_ERROR("LoadTexture3DFromSlices: 3D 纹理切片上传失败: " << slicePathFormat);
		}
		return success;
	}
}
