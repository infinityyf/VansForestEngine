#pragma once
#include "../Util/VansCommonUtils.h"

#include "VansRenderFrame.h"
#include "VansRenderThreadTransaction.h"

#include <functional>
#include <memory>
#include <cstdint>
#include <string>
#include <vector>


namespace VansGraphics
{
	// Chosen by the application host. Scene passes do not depend on a window or UI.
	enum class VansPresentationMode { Window, Offscreen };

	struct VansGpuMemorySnapshot
	{
		bool available = false;
		std::uint64_t allocationCount = 0;
		std::uint64_t blockCount = 0;
		std::uint64_t allocationBytes = 0;
		std::uint64_t blockBytes = 0;
		std::uint64_t deviceLocalAllocationBytes = 0;
		std::uint64_t deviceLocalBlockBytes = 0;
	};

    struct VansDisplayCapture
    {
        uint32_t width=0,height=0;
        std::vector<uint8_t> rgb;
    };

	enum GRAPHICS_API
	{
		INVALIDE = 0,
		VULKAN = 1,
	};

	class VansGraphicsDevice
	{
	public:
		GRAPHICS_API m_GraphicsAPI;

	protected:

		uint32_t m_RenderWidth;
		uint32_t m_RenderHeight;

	public :
		virtual ~VansGraphicsDevice() = default;

		//初始化渲染资源
		virtual bool BeforeRendering() = 0;
		virtual void PrepareRenderingFrame() {}
		virtual VansRenderSubmissionPrepareResult PrepareRenderSubmission(
			VansRenderFrameSubmission&)
		{
			return { VansRenderSubmissionPrepareStatus::Ready, {} };
		}

		virtual void Rendering() = 0;
		// True only while the current frame accepts GPU command recording.
		// Window presentation additionally requires an acquired swapchain image.
		virtual bool CanRecordCurrentFrame() const { return true; }
		virtual bool HasWindowPresentation() const { return true; }
		// 当前帧因表面过期而无法呈现时，由帧终态请求宿主走现有 resize 事务。
		virtual bool CurrentFrameRequiresSurfaceResize() const = 0;
		// Device loss is terminal for the current backend; the render outcome
		// must not treat it as a recoverable frame or surface resize.
		virtual bool HasDeviceLost() const = 0;

		virtual void Present() = 0;

		//释放渲染资源
		virtual void AfterRendering() = 0;

		virtual bool WaitForIdle() { return true; }
		// Called on RenderThread after the frame using this resource has been
		// submitted. The backend retires it only after that frame completes.
		virtual void RetireAfterCurrentFrame(std::function<void()> destroy) = 0;

		virtual bool OnWindowResize(uint32_t width, uint32_t height) = 0;

		virtual void BeginUIRenderPass() {}

		virtual void EndUIRenderPass() {}

		virtual void InitializeGpuProfiler() {}
		// 低频诊断：由 RenderThread 在有序事务中读取 backend 管理的内存。
		virtual VansGpuMemorySnapshot QueryGpuMemorySnapshot() const { return {}; }
        virtual bool CaptureGpuMemoryAllocationMap(std::string& json,std::string& error)
        {json.clear();error="GPU allocation-map capture is unavailable on this graphics backend.";return false;}
        virtual bool CaptureFinalDisplay(VansDisplayCapture&,std::string& error)
        {error="Display capture is unavailable on this graphics backend.";return false;}
        virtual bool CaptureGIViews(const std::string&,std::string& error)
        {error="GI view capture is unavailable on this graphics backend.";return false;}
        virtual bool CapturePathTracing(const std::string&, std::string& error)
        {error="Path tracing capture is unavailable on this graphics backend.";return false;}
        virtual bool CaptureSkyLighting(const std::string&, std::string& error)
        { error = "Sky lighting capture is unavailable on this graphics backend."; return false; }

		//获取底层device指针
		virtual void* GetNativeGraphicsDevice() = 0;

		virtual void* GetNativeCommandBuffer() = 0;

		float GetAspectRatio();

		float GetNativeRenderWidth() { return static_cast<float>(m_RenderWidth); }

		float GetNativeRenderHeight() { return static_cast<float>(m_RenderHeight); }

		// Active temporal-upscale backend jitter in pixel space. Off returns false
		// and the camera must use zero jitter rather than a hidden fallback sequence.
		virtual bool GetTemporalUpscaleJitterOffset(
			uint32_t frameIndex,
			float& outPixelX,
			float& outPixelY) { return false; }

		// Material texture LOD bias selected by the active temporal-upscale mode.
		virtual float GetTemporalUpscaleMipBias() const { return 0.0f; }
	};

	class IVansRenderFrameTextureBinding
	{
	public:
		virtual ~IVansRenderFrameTextureBinding() = default;
		// 返回该帧可用的 opaque texture；无资源时返回 null，消费者跳过绘制。
		virtual void* Resolve(VansGraphicsDevice& backend) = 0;
		virtual void Finish(VansGraphicsDevice& backend) {}
	};


}

extern VansGraphics::VansGraphicsDevice* m_GraphicsDevice;
