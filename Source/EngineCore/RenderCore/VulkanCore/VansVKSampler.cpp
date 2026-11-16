#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKSampler.h"
#include "../../Util/VansLog.h"
#include <iostream>

bool VansGraphics::VansVKSampler::CreateSampler(
	VkDevice&				logical_device,
	VkSampler&				sampler,
	VkFilter                magFilter,
	VkFilter                minFilter,
	VkSamplerMipmapMode     mipmapMode,
	VkSamplerAddressMode    addressModeU,
	VkSamplerAddressMode    addressModeV,
	VkSamplerAddressMode    addressModeW,
	float                   mipLodBias,
	VkBool32                anisotropyEnable,
	float                   maxAnisotropy,
	VkBool32                compareEnable,
	VkCompareOp             compareOp,
	float                   minLod,
	float                   maxLod,
	VkBorderColor           borderColor,
	VkBool32                unnormalizedCoordinates
)
{
	VkSamplerCreateInfo sampler_create_info =
	{
		 VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		 nullptr,
		 0,
		 magFilter,
		 minFilter,
		 mipmapMode,
		 addressModeU,
		 addressModeV,
		 addressModeW,
		 mipLodBias,
		 anisotropyEnable,
		 maxAnisotropy,
		 compareEnable,
		 compareOp,
		 minLod,
		 maxLod,
		 borderColor,
		 unnormalizedCoordinates,
	};

	VkResult result = VansGraphics::vkCreateSampler(logical_device, &sampler_create_info, nullptr, &sampler);
	if (VK_SUCCESS != result)
	{
		VANS_LOG_ERROR("Could not create sampler.");
		return false;
	}
	return true;
}

void VansGraphics::VansVKSampler::DestroySampler(VkDevice& logical_device, VkSampler& sampler)
{
	if (VK_NULL_HANDLE != sampler)
	{
		VansGraphics::vkDestroySampler(logical_device, sampler, nullptr);
		sampler = VK_NULL_HANDLE;
	}
}

bool VansGraphics::VansVKSampler::CreateImageSampler(VkDevice& device, VkSampler& sampler,
	VkSamplerAddressMode addressMode, std::uint32_t mipLevels, bool comparison, VkCompareOp compareOp)
{
	if (!mipLevels)
		return false;
	return CreateSampler(device, sampler, VK_FILTER_LINEAR, VK_FILTER_LINEAR,
		VK_SAMPLER_MIPMAP_MODE_LINEAR, addressMode, addressMode, addressMode,
		0.0f, VK_FALSE, 0.0f, comparison ? VK_TRUE : VK_FALSE,
		comparison ? compareOp : VK_COMPARE_OP_NEVER, 0.0f, static_cast<float>(mipLevels - 1),
		VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK, VK_FALSE);
}
