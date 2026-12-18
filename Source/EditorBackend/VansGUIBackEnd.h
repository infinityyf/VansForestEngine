#pragma once

#include "../EngineCore/RenderCore/VansGraphicsDevice.h"

struct GLFWwindow;
struct ImDrawData;

// Editor-only presentation boundary; never included by ForestRuntimeCore.
namespace VansGraphics
{
	enum class VansGUIViewportInputMode { None, SceneCommands, Gameplay, GameplayText };
	// Editor 呈现输入的不可变快照。nativeLifetime 保活的是原生分配，
	// 不持有可变的 Scene/纹理对象；消费者仍须覆盖 GPU 最后一次读取。
	struct VansGUITextureInput
	{
		void* image = nullptr;
		void* imageView = nullptr;
		void* sampler = nullptr;
		int layout = 0;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::uint64_t allocationRevision = 0;
		std::shared_ptr<const void> nativeLifetime;
	};

	class VansGUIBackEnd
	{
	public:
		virtual ~VansGUIBackEnd() = default;
		// Main owns the window-system frontend; native renderer resources are
		// created and destroyed by the transactions below on RenderThread.
		virtual void InitBackEnd(VansGraphicsDevice& device, GLFWwindow* window,
			IVansRenderThreadTransactionExecutor& executor) = 0;
		// Main 先关闭平台窗口；各窗口的 GPU 退役经 executor 完成后才销毁原生窗口。
		virtual void DestroyPlatformWindows() = 0;
		// SceneCommands 仅隔离 IME；只有 Gameplay 向运行时发布输入。
		virtual void SetInputViewport(std::uint32_t viewportId, VansGUIViewportInputMode mode) = 0;
		virtual std::unique_ptr<IVansRenderThreadTransaction>
			CreateRenderThreadInitialization() = 0;
		virtual std::unique_ptr<IVansRenderThreadTransaction>
			CreateRenderThreadShutdown() = 0;
		virtual void BeginFrame() = 0;
		virtual std::unique_ptr<IVansRenderFrameOverlay> CaptureDrawData(ImDrawData* drawData) = 0;
		// The preview owner supplies the image behind an ImGui descriptor. The
		// captured overlay uses this identity to declare its actual GPU reads.
		virtual void RegisterTextureResource(void* texture, const VansGUITextureInput& input) = 0;
		virtual void UnregisterTextureResource(void* texture) = 0;
		virtual bool RegisterFrameTextureBinding(void* texture, std::shared_ptr<IVansRenderFrameTextureBinding> binding) = 0;
		virtual void UnregisterFrameTextureBinding(void* texture) = 0;
		// The dedicated preview's second physical target is selected by its frame overlay.
		virtual void ShutdownBackEnd() = 0;
	};
}

extern VansGraphics::VansGUIBackEnd* m_GUIBackEnd;
