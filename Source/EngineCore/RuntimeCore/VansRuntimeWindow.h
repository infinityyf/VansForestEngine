#pragma once

#include "../Interfaces/INativeWindowProvider.h"

#include <string>
#include <string_view>

struct GLFWwindow;
struct GLFWmonitor;

namespace Vans
{
	class VansRuntimeWindow final : public VansGraphics::INativeWindowProvider
	{
	public:
		struct FramebufferSize
		{
			int width = 0;
			int height = 0;
		};

		VansRuntimeWindow() = default;
		~VansRuntimeWindow();
		VansRuntimeWindow(const VansRuntimeWindow&) = delete;
		VansRuntimeWindow& operator=(const VansRuntimeWindow&) = delete;

		// GLFW window operations belong to the host main thread.

		bool Create(int width, int height, const char* title, std::string& error, bool standalone = false);
		static bool ValidDisplayRequest(std::string_view mode, int monitor, int width, int height, int refresh);
		bool SetDisplay(std::string_view mode, int monitor, int width, int height, int refresh);
		void Destroy();
		void PollEvents(int foregroundFps = 0, int backgroundFps = -1);
		bool ShouldClose() const;
		void RequestClose();
		FramebufferSize GetFramebufferSize() const;
		bool HasFramebufferResizeRequest() const { return m_ResizeRequested; }
		void RequestFramebufferResize() { m_ResizeRequested = true; }
		void ClearFramebufferResizeRequest() { m_ResizeRequested = false; }
		GLFWwindow* GetGLFWWindow() const { return m_Window; }
		void* GetNativeWindowHandle() const override { return m_Window; }

	private:
		GLFWmonitor* m_Target = nullptr;
		FramebufferSize m_Windowed;
		bool m_Recover = false;
		GLFWwindow* m_Window = nullptr;
		double m_LastPoll = 0;
		bool m_ResizeRequested = false;
	};
}
