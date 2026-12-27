#pragma once
#include <vector>
#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"

#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include "VansVKImage.h"

namespace VansGraphics
{
	class VansVKCommandBuffer;

	class VansVKSurface
	{
		friend class VansVKDevice;
		VkFormat SelectSurfaceFormat(VkPhysicalDevice device) const;
		bool GetVulkanSwapChainImages(VkDevice device, VkFormat format);
	public:
		bool minimumImages = false;
		VkPresentModeKHR requestedPresentMode = VK_PRESENT_MODE_MAILBOX_KHR;
		VkPresentModeKHR actualPresentMode = VK_PRESENT_MODE_FIFO_KHR;
		VkPresentModeKHR SelectPresentMode(const std::vector<VkPresentModeKHR>& modes) const;
		bool CreateVulkanPresentSurface(VkInstance& instance, GLFWwindow* window);

		bool CreateVulkanSwapChain(VkPhysicalDevice physical, VkDevice device, VkExtent2D framebuffer);

		VkResult AcquireVulkanSwapChainImage(VkDevice& logical_device, uint32_t& image_index, VkSemaphore& acquire_image_semaphore);

		VkResult PresentImage(VkQueue& queue, const std::vector<VkSemaphore>& rendering_semaphores, uint32_t image_index);

		void RecordSwapChainImageBarrier(
			VansVKCommandBuffer& command_buffer,
			VkPipelineStageFlags src_stage,
			VkPipelineStageFlags dst_stage,
			const ImageTransition& transition);

		bool DestroyVulkanSwapChain(VkDevice& logical_device);

		bool DestroyVulkanPresentSurface(VkInstance& instance);

		VkImage GetSwapChainImage(uint32_t index){return m_VansVKSwapChainImages[index]; }

		VkImageView GetSwapChainImageView(uint32_t index){return m_VansVKSwapChainImageViews[index]; }

		uint32_t m_VansVKImageCount = 0;

		VkExtent2D m_VansVKSwapChainImageExtent{};

		VkFormat m_VansVKSwapChainImageFormat = VK_FORMAT_UNDEFINED;

	private:
		VkSwapchainKHR m_VansVKSwapChain = VK_NULL_HANDLE;

		VkSurfaceKHR m_VansVKPresentSurface = VK_NULL_HANDLE;

		std::vector<VkImage> m_VansVKSwapChainImages;

		std::vector<VkImageView> m_VansVKSwapChainImageViews;

	};
}
