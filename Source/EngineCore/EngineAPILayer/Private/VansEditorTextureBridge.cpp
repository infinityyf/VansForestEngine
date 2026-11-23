#include "VansEditorTextureBridge.h"
#include "../../../EditorBackend/VansGUIBackEnd.h"
#include "../../RenderCore/VansGraphicsDevice.h"
#include "../../RenderCore/VulkanCore/VansVKImage.h"
#include "../../RuntimeCore/VansThreadContract.h"

#include "backends/imgui_impl_vulkan.h"

#include <mutex>
#include <algorithm>

namespace
{
	std::mutex g_EditorTextureRegistrationMutex;
}

namespace Vans::Editor
{
	EditorAPI::EditorTextureHandle VansEditorTextureBridge::RegisterTexture(
		VansGraphics::VansVKImage& image, void* sampler, void* imageView,
		int imageLayout, std::uint32_t mipLevel)
	{
		if (!sampler || !imageView || !image.GetImage() || m_GUIBackEnd == nullptr ||
			mipLevel >= image.GetImageCreateInfo().mipLevels || mipLevel >= 32)
			return nullptr;
		// 注册与原生资源保活统一在 RenderThread，避免与源分配退役并发。
		VANS_ASSERT_RENDER_THREAD();
		std::lock_guard<std::mutex> lock(g_EditorTextureRegistrationMutex);

		VkDescriptorSet descriptor = ImGui_ImplVulkan_AddTexture(
			reinterpret_cast<VkSampler>(sampler),
			reinterpret_cast<VkImageView>(imageView),
			static_cast<VkImageLayout>(imageLayout));

		if (descriptor == VK_NULL_HANDLE)
			return nullptr;
		EditorAPI::EditorTextureHandle texture =
			reinterpret_cast<EditorAPI::EditorTextureHandle>(descriptor);
		const auto extent = image.GetImageDimension();
		VansGraphics::VansGUITextureInput input;
		input.image = reinterpret_cast<void*>(image.GetImage());
		input.imageView = imageView;
		input.sampler = sampler;
		input.layout = imageLayout;
		input.width = std::max(1u, extent.width >> mipLevel);
		input.height = std::max(1u, extent.height >> mipLevel);
		input.allocationRevision = image.GetAllocationRevision();
		input.nativeLifetime = image.RetainNativeResources();
		m_GUIBackEnd->RegisterTextureResource(texture, input);
		return texture;
	}

	void VansEditorTextureBridge::RemoveTexture(EditorAPI::EditorTextureHandle texture)
	{
		if (!texture)
			return;
		std::lock_guard<std::mutex> lock(g_EditorTextureRegistrationMutex);
		if (m_GUIBackEnd != nullptr)
			m_GUIBackEnd->UnregisterTextureResource(texture);

		ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(texture));
	}
}
