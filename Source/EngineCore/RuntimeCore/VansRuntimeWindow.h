#pragma once

#include "../Interfaces/INativeWindowProvider.h"

#include <string>

struct GLFWwindow;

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

		bool Create(int width, int height, const char* title, std::string& error);
		void Destroy();
		void PollEvents();
		void WaitEventsTimeout(double seconds);
		bool ShouldClose() const;
		void RequestClose();
		FramebufferSize GetFramebufferSize() const;
		bool HasFramebufferResizeRequest() const { return m_ResizeRequested; }
		void RequestFramebufferResize() { m_ResizeRequested = true; }
		void ClearFramebufferResizeRequest() { m_ResizeRequested = false; }
		GLFWwindow* GetGLFWWindow() const { return m_Window; }
		void* GetNativeWindowHandle() const override { return m_Window; }

	private:
		static void ErrorCallback(int error, const char* description);
		static void FramebufferResizeCallback(GLFWwindow* window, int, int);

		static void WindowIconifyCallback(GLFWwindow* window, int);
		GLFWwindow* m_Window = nullptr;
		bool m_ResizeRequested = false;
	};
}
