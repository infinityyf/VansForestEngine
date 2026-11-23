#pragma once

#if defined _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#elif defined __linux

#endif
#include "vulkan/vulkan.h"

#include "../../EngineCore/RenderCore/VulkanCore/VansVKDevice.h"
#include "../VansGUIBackEnd.h"
#include "../VansEditorInputMethod.h"
#include "../VansEditorInputRouter.h"
#include "imgui.h"

#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace VansGraphics
{
	class VansGUIVulkanSurface;
	struct VansGUIVulkanViewport final
	{
		VansGUIVulkanViewport();
		~VansGUIVulkanViewport();
		// 不指向 Main 可删除/改写的 ImGuiViewport；帧包只持有这个稳定渲染端。
		ImGuiViewport rendererViewport;
		std::unique_ptr<VansGUIVulkanSurface> surface;
	};
	class VansGraphicsGUIBackEnd : public VansGUIBackEnd
	{
	private:
		friend struct VansGUIVulkanPresentationTestAccess;
		class RendererInitializationTransaction;
		class RendererShutdownTransaction;
		class ViewportInitializationTransaction;
		class ViewportShutdownTransaction;
		static void CreatePlatformRenderer(ImGuiViewport* viewport);
		static void DestroyPlatformRenderer(ImGuiViewport* viewport);
		void ApplyInputViewport();

		bool InitializeRendererOnRenderThread(VansGraphicsDevice& backend);
		bool ShutdownRendererOnRenderThread();

		std::shared_ptr<VansGUIVulkanViewport> m_MainViewport;
		std::unordered_map<ImGuiID, std::shared_ptr<VansGUIVulkanViewport>> m_Viewports;
		IVansRenderThreadTransactionExecutor* m_Executor = nullptr;
		ImGuiID m_InputViewportId = 0;
		VansGUIViewportInputMode m_InputMode = VansGUIViewportInputMode::None;
		VansEditorInputMethod m_InputMethod;
		VansEditorInputRouter m_InputRouter;
		VansVKDevice* m_VkDevice = nullptr;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorPool m_ImGUIPool = VK_NULL_HANDLE;
		bool m_PlatformInitialized = false;
		bool m_RendererInitialized = false;
		std::mutex m_FrameTextureMutex;
		std::unordered_map<void*, VansGUITextureInput> m_TextureResources;
		std::unordered_map<void*, std::shared_ptr<IVansRenderFrameTextureBinding>> m_FrameTextureBindings;
		std::unordered_set<void*> m_FrameTextureBindingsPendingRemoval;
	public:
		VansGraphicsGUIBackEnd();
		~VansGraphicsGUIBackEnd() override;
		void InitBackEnd(VansGraphicsDevice& device, GLFWwindow* window,
			IVansRenderThreadTransactionExecutor& executor) override;
		void DestroyPlatformWindows() override;
		void SetInputViewport(std::uint32_t viewportId, VansGUIViewportInputMode mode) override;
		std::unique_ptr<IVansRenderThreadTransaction>
			CreateRenderThreadInitialization() override;
		std::unique_ptr<IVansRenderThreadTransaction>
			CreateRenderThreadShutdown() override;
		void BeginFrame() override;
		std::unique_ptr<IVansRenderFrameOverlay> CaptureDrawData(ImDrawData* drawData) override;
		void RegisterTextureResource(void* texture, const VansGUITextureInput& input) override;
		void UnregisterTextureResource(void* texture) override;
		bool RegisterFrameTextureBinding(void* texture, std::shared_ptr<IVansRenderFrameTextureBinding> binding) override;
		void UnregisterFrameTextureBinding(void* texture) override;
		void ShutdownBackEnd() override;
	};
	
}
