#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "VansVKSampler.h"
#include "../../Util/VansLog.h"
#include <iostream>
#include <algorithm>
#include <mutex>
#include <tuple>

namespace
{
    struct VansSamplerEntry
    {
        VkDevice device;
        VkSamplerCreateInfo state;
        VkSampler handle;
        size_t references;
    };
    auto SamplerStateKey(const VkSamplerCreateInfo& state)
    {
        return std::tie(state.magFilter,state.minFilter,state.mipmapMode,
            state.addressModeU,state.addressModeV,state.addressModeW,state.mipLodBias,
            state.anisotropyEnable,state.maxAnisotropy,state.compareEnable,state.compareOp,
            state.minLod,state.maxLod,state.borderColor,state.unnormalizedCoordinates);
    }
    // 两个创建入口共用一个所有权表，最后引用退役时立即销毁，不保留闲置项。
    std::mutex samplerMutex;
    std::vector<VansSamplerEntry> samplers;
}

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

    std::lock_guard<std::mutex> lock(samplerMutex);
    const auto existing=std::find_if(samplers.begin(),samplers.end(),[&](const auto& entry)
    {return entry.device==logical_device && SamplerStateKey(entry.state)==SamplerStateKey(sampler_create_info);});
    if(existing!=samplers.end())
    {++existing->references;sampler=existing->handle;return true;}
    VkResult result = VansGraphics::vkCreateSampler(logical_device, &sampler_create_info, nullptr, &sampler);
	if (VK_SUCCESS != result)
	{
		VANS_LOG_ERROR("Could not create sampler.");
		return false;
	}
    samplers.push_back({logical_device,sampler_create_info,sampler,1});
	return true;
}

void VansGraphics::VansVKSampler::DestroySampler(VkDevice& logical_device, VkSampler& sampler)
{
	if (VK_NULL_HANDLE != sampler)
	{
        std::lock_guard<std::mutex> lock(samplerMutex);
        const auto shared=std::find_if(samplers.begin(),samplers.end(),[&](const auto& entry)
        {return entry.device==logical_device && entry.handle==sampler;});
        if(shared!=samplers.end())
        {
            if(--shared->references==0)
            {
                VansGraphics::vkDestroySampler(logical_device,sampler,nullptr);
                samplers.erase(shared);
            }
        }
        else VansGraphics::vkDestroySampler(logical_device,sampler,nullptr);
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
