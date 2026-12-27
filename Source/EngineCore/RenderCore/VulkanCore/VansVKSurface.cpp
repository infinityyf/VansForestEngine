#include "VansVKSurface.h"
#include "../../../Graphics/Vulkan/VansVKFunctions.h"
#include "../../../Graphics/Vulkan/VansStreamlineRuntime.h"
#include "VansVKCommandBuffer.h"
#include "VansVKMemoryManager.h"
#include "../../Util/VansLog.h"
#include <algorithm>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

namespace VansGraphics
{

	template<class T, class Query, class Device, class Handle>
	static bool Enumerate(std::vector<T>& values, Query query, Device device, Handle handle)
	{
		uint32_t count = 0;
		if (query(device, handle, &count, nullptr) != VK_SUCCESS || !count) return false;
		values.resize(count);
		if (query(device, handle, &count, values.data()) != VK_SUCCESS || !count) return false;
		values.resize(count);
		return true;
	}

	VkPresentModeKHR VansVKSurface::SelectPresentMode(const std::vector<VkPresentModeKHR>& modes) const
	{
		const auto supports = [&modes](VkPresentModeKHR mode) {
			return std::find(modes.begin(), modes.end(), mode) != modes.end();
		};
		if (supports(requestedPresentMode)) return requestedPresentMode;
		if (requestedPresentMode == VK_PRESENT_MODE_IMMEDIATE_KHR &&
			VansStreamlineRuntime::Get().IsFrameGenerationAvailable() && supports(VK_PRESENT_MODE_MAILBOX_KHR))
			return VK_PRESENT_MODE_MAILBOX_KHR;
		return VK_PRESENT_MODE_FIFO_KHR;
	}

	VkFormat VansVKSurface::SelectSurfaceFormat(VkPhysicalDevice device) const
	{
		std::vector<VkSurfaceFormatKHR> formats;
		if (!Enumerate(formats, vkGetPhysicalDeviceSurfaceFormatsKHR, device, m_VansVKPresentSurface))
			return VK_FORMAT_UNDEFINED;
		// DLSS-G rejects sRGB backbuffers. Encode to sRGB first, then copy
		// those bytes unchanged to the paired UNORM presentation format.
		const bool generation = VansStreamlineRuntime::Get().IsFrameGenerationAvailable();
		for (auto format : { VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB })
		{
			VkFormatProperties props{};
			vkGetPhysicalDeviceFormatProperties(device, format, &props);
			if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) continue;
			const auto output = !generation ? format : format == VK_FORMAT_R8G8B8A8_SRGB ?
				VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
			for (const auto& candidate : formats)
			{
				if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
					(candidate.format == output || candidate.format == VK_FORMAT_UNDEFINED))
					return output;
			}
		}
		VANS_LOG_WARN("[Vulkan] No compatible presentation format, DLSS-G=" << generation);
		return VK_FORMAT_UNDEFINED;
	}

	bool VansVKSurface::GetVulkanSwapChainImages(VkDevice device, VkFormat format)
	{
		if (!Enumerate(m_VansVKSwapChainImages, vkGetSwapchainImagesKHR, device, m_VansVKSwapChain))
		{
			VANS_LOG_ERROR("Could not enumerate swapchain images.");
			return false;
		}
		const auto images_count = static_cast<uint32_t>(m_VansVKSwapChainImages.size());
		m_VansVKSwapChainImageViews.reserve(images_count);

		// Create an image view for each swapchain image
		for (size_t i = 0; i < images_count; i++)
		{
			VkImageViewCreateInfo createInfo = {};
			createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			createInfo.image = m_VansVKSwapChainImages[i];
			createInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			createInfo.format = format;
			createInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

			VkImageView view = VK_NULL_HANDLE;
			if (vkCreateImageView(device, &createInfo, nullptr, &view) != VK_SUCCESS)
			{
				VANS_LOG_ERROR("Failed to create image view for swapchain image " << i);
				return false;
			}
			m_VansVKSwapChainImageViews.push_back(view);
		}

		m_VansVKImageCount = images_count;
		return true;
	}

	VkResult VansVKSurface::AcquireVulkanSwapChainImage(VkDevice& logical_device, uint32_t& image_index, VkSemaphore& image_acquired_semaphore)
	{
		// Return the exact Vulkan result. The caller may wait on the acquire
		// semaphore only when this call actually acquired an image.
		return VansGraphics::vkAcquireNextImageKHR(
			logical_device,
			m_VansVKSwapChain,
			2000000000,
			image_acquired_semaphore,
			VK_NULL_HANDLE,
			&image_index);
	}

	VkResult VansVKSurface::PresentImage(VkQueue& queue, const std::vector<VkSemaphore>& rendering_semaphores, uint32_t image_index)
	{

		VkPresentInfoKHR present_info =
		{
			 VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
			 nullptr,
			 static_cast<uint32_t>(rendering_semaphores.size()),
			 rendering_semaphores.size() > 0 ? &rendering_semaphores[0] : nullptr,
			 1,
			 &m_VansVKSwapChain,
			 &image_index,
			 nullptr
		};

		return VansGraphics::vkQueuePresentKHR(queue, &present_info);
	}

	void VansVKSurface::RecordSwapChainImageBarrier(
		VansVKCommandBuffer& command_buffer,
		VkPipelineStageFlags src_stage,
		VkPipelineStageFlags dst_stage,
		const ImageTransition& transition)
	{
		VkImageMemoryBarrier image_memory_barrier = {};
		image_memory_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		image_memory_barrier.srcAccessMask = transition.CurrentAccess;
		image_memory_barrier.dstAccessMask = transition.NewAccess;
		image_memory_barrier.oldLayout = transition.CurrentLayout;
		image_memory_barrier.newLayout = transition.NewLayout;
		image_memory_barrier.srcQueueFamilyIndex = transition.CurrentQueueFamily;
		image_memory_barrier.dstQueueFamilyIndex = transition.NewQueueFamily;
		image_memory_barrier.image = transition.Image;
		image_memory_barrier.subresourceRange =
		{
			transition.Aspect,
			0,
			1,
			0,
			1
		};

		command_buffer.PipelineBarrier(src_stage, dst_stage, {}, {}, { image_memory_barrier });
	}

	bool VansVKSurface::DestroyVulkanSwapChain(VkDevice& logical_device)
	{
		// Destroy image views before destroying the swap chain
		for (auto& imageView : m_VansVKSwapChainImageViews)
		{
			if (imageView != VK_NULL_HANDLE)
				VansGraphics::vkDestroyImageView(logical_device, imageView, nullptr);
		}
		m_VansVKSwapChainImageViews.clear();
		m_VansVKSwapChainImages.clear();

		if (m_VansVKSwapChain) 
		{
			VansGraphics::vkDestroySwapchainKHR(logical_device, m_VansVKSwapChain, nullptr);
			m_VansVKSwapChain = VK_NULL_HANDLE;
		}
		m_VansVKImageCount = 0;
		m_VansVKSwapChainImageFormat = VK_FORMAT_UNDEFINED;
		return true;
	}

	bool VansVKSurface::DestroyVulkanPresentSurface(VkInstance& instance)
	{
		if (m_VansVKPresentSurface) 
		{
			VansGraphics::vkDestroySurfaceKHR(instance, m_VansVKPresentSurface, nullptr);
			m_VansVKPresentSurface = VK_NULL_HANDLE;
		}
		return true;
	}

	bool VansVKSurface::CreateVulkanPresentSurface(VkInstance& instance, GLFWwindow* window)
	{
		if (window == nullptr)
		{
			return false;
		}
		VkResult result = VK_ERROR_INITIALIZATION_FAILED;
#if defined(_WIN32)
		VkWin32SurfaceCreateInfoKHR createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
		createInfo.hinstance = GetModuleHandleW(nullptr);
		createInfo.hwnd = glfwGetWin32Window(window);
		if (createInfo.hinstance != nullptr && createInfo.hwnd != nullptr)
		{
			// Use the engine's instance dispatch table. When Streamline is enabled,
			// this is the interposer-backed function loaded by VansVKFunctions.
			result = VansGraphics::vkCreateWin32SurfaceKHR(
				instance, &createInfo, nullptr, &m_VansVKPresentSurface);
		}
#else
		result = glfwCreateWindowSurface(instance, window, nullptr, &m_VansVKPresentSurface);
#endif
		if (result != VK_SUCCESS || m_VansVKPresentSurface == VK_NULL_HANDLE)
		{
			VANS_LOG_ERROR("Could not create presentation surface.");
			return false;
		}

		return true;
	}

	bool VansVKSurface::CreateVulkanSwapChain(VkPhysicalDevice physical, VkDevice device, VkExtent2D framebuffer)
	{
		VkSurfaceCapabilitiesKHR caps{};
		if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, m_VansVKPresentSurface, &caps) != VK_SUCCESS)
		{
			VANS_LOG_ERROR("Could not get the capabilities of the presentation surface.");
			return false;
		}
		VkSwapchainCreateInfoKHR info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
		info.surface = m_VansVKPresentSurface;
		info.imageExtent = caps.currentExtent;
		if (caps.currentExtent.width == UINT32_MAX)
		{
			if (!framebuffer.width || !framebuffer.height) return false;
			info.imageExtent.width = std::clamp(framebuffer.width, caps.minImageExtent.width, caps.maxImageExtent.width);
			info.imageExtent.height = std::clamp(framebuffer.height, caps.minImageExtent.height, caps.maxImageExtent.height);
		}
		if (!info.imageExtent.width || !info.imageExtent.height) return false;

		info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		if ((caps.supportedUsageFlags & info.imageUsage) != info.imageUsage ||
			!(caps.supportedCompositeAlpha & info.compositeAlpha))
		{
			VANS_LOG_ERROR("[Vulkan] Surface needs color attachment, transfer destination and opaque composition");
			return false;
		}
		info.imageFormat = SelectSurfaceFormat(physical);
		if (info.imageFormat == VK_FORMAT_UNDEFINED) return false;
		info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
		info.imageArrayLayers = 1;
		info.minImageCount = caps.minImageCount;
		if (!minimumImages && (!caps.maxImageCount || info.minImageCount < caps.maxImageCount)) ++info.minImageCount;
		info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
			? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
		info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		info.clipped = VK_TRUE;

		std::vector<VkPresentModeKHR> modes;
		if (!Enumerate(modes, vkGetPhysicalDeviceSurfacePresentModesKHR, physical, info.surface))
		{
			VANS_LOG_ERROR("Could not enumerate present modes.");
			return false;
		}
		info.presentMode = SelectPresentMode(modes);
		actualPresentMode = info.presentMode;

		// The caller retired frame work. A create attempt retires oldSwapchain even on failure.
		info.oldSwapchain = m_VansVKSwapChain;
		VkSwapchainKHR created = VK_NULL_HANDLE;
		const auto result = vkCreateSwapchainKHR(device, &info, nullptr, &created);
		DestroyVulkanSwapChain(device);
		if (result != VK_SUCCESS || !created)
		{
			VANS_LOG_ERROR("Could not create a swapchain. VkResult=" << result);
			return false;
		}
		m_VansVKSwapChain = created;
		if (!GetVulkanSwapChainImages(device, info.imageFormat))
		{
			DestroyVulkanSwapChain(device);
			return false;
		}
		m_VansVKSwapChainImageFormat = info.imageFormat;
		m_VansVKSwapChainImageExtent = info.imageExtent;
		const char* name = info.presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "MAILBOX" :
			info.presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "IMMEDIATE" : "FIFO";
		VANS_LOG("[VansVKSurface] Swapchain created. presentMode=" << name << "(" << int(info.presentMode)
			<< ") requestedMode=" << int(requestedPresentMode)
			<< " requestedMinImages=" << info.minImageCount << " actualImages=" << m_VansVKImageCount
			<< " extent=" << info.imageExtent.width << "x" << info.imageExtent.height);
		return true;
	}
}
