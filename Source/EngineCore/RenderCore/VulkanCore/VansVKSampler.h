#pragma once
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"
#include <cstdint>
#include <vector>


namespace VansGraphics
{
	class VansVKSampler
	{
	public:
		VkSampler m_Sampler;

        // 相同完整状态共用引用；成功创建后必须由 DestroySampler 在退役时配对释放。
		static bool CreateSampler(
			VkDevice&				logical_device,
			VkSampler&				sampler,
			VkFilter                magFilter = VK_FILTER_LINEAR,
			VkFilter                minFilter = VK_FILTER_LINEAR,
			VkSamplerMipmapMode     mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
			VkSamplerAddressMode    addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			VkSamplerAddressMode    addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			VkSamplerAddressMode    addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
			float                   mipLodBias = 0,
			VkBool32                anisotropyEnable = false,
			float                   maxAnisotropy = 4,
			VkBool32                compareEnable = false,
			VkCompareOp             compareOp = VK_COMPARE_OP_ALWAYS,
			float                   minLod = 0,
			float                   maxLod = 8,
			VkBorderColor           borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
			VkBool32                unnormalizedCoordinates = false
		);

		static void DestroySampler(VkDevice& logical_device, VkSampler& sampler);
        // 同配置图像共享采样器；每次成功创建均须在图像退役后调用 DestroySampler。
		static bool CreateImageSampler(VkDevice& device, VkSampler& sampler,
			VkSamplerAddressMode addressMode, std::uint32_t mipLevels,
			bool comparison = false, VkCompareOp compareOp = VK_COMPARE_OP_NEVER);
	};
}



