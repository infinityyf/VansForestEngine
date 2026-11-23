#include "VansRuntimeWindow.h"

#include "../Util/VansLog.h"

#include "GLFW/glfw3.h"

namespace Vans
{
	namespace
	{
		VansRuntimeWindow* g_WindowOwner = nullptr;
	}
	VansRuntimeWindow::~VansRuntimeWindow()
	{
		Destroy();
	}

	bool VansRuntimeWindow::Create(int width, int height, const char* title, std::string& error)
	{
		error.clear();
		if (m_Window)
			return true;

		if (g_WindowOwner)
		{
			error = "A native window is already owned by this process";
			return false;
		}
		if (width <= 0 || height <= 0)
		{
			error = "Native window dimensions must be positive";
			return false;
		}
		glfwSetErrorCallback(ErrorCallback);
		if (!glfwInit())
		{
			glfwSetErrorCallback(nullptr);
			error = "glfwInit failed";
			return false;
		}
		g_WindowOwner = this;

		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		m_Window = glfwCreateWindow(width, height, title ? title : "ForestGame", nullptr, nullptr);
		if (!m_Window)
		{
			error = "glfwCreateWindow failed";
			Destroy();
			return false;
		}

		glfwSetWindowUserPointer(m_Window, this);
		glfwSetFramebufferSizeCallback(m_Window, FramebufferResizeCallback);
		glfwSetWindowIconifyCallback(m_Window, WindowIconifyCallback);
		return true;
	}

	void VansRuntimeWindow::Destroy()
	{
		if (m_Window)
		{
			glfwDestroyWindow(m_Window);
			m_Window = nullptr;
		}
		m_ResizeRequested = false;
		if (g_WindowOwner == this)
		{
			glfwTerminate();
			glfwSetErrorCallback(nullptr);
			g_WindowOwner = nullptr;
		}
	}

	void VansRuntimeWindow::PollEvents()
	{
		if (m_Window)
			glfwPollEvents();
	}

	void VansRuntimeWindow::WaitEventsTimeout(double seconds)
	{
		if (m_Window)
			glfwWaitEventsTimeout(seconds);
	}

	bool VansRuntimeWindow::ShouldClose() const
	{
		return m_Window && glfwWindowShouldClose(m_Window);
	}

	void VansRuntimeWindow::RequestClose()
	{
		if (m_Window)
			glfwSetWindowShouldClose(m_Window, true);
	}

	VansRuntimeWindow::FramebufferSize VansRuntimeWindow::GetFramebufferSize() const
	{
		FramebufferSize size;
		if (m_Window && !glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED))
			glfwGetFramebufferSize(m_Window, &size.width, &size.height);
		return size;
	}

	void VansRuntimeWindow::ErrorCallback(int error, const char* description)
	{
		VANS_LOG_ERROR("[RuntimeWindow] GLFW error " << error << ": " << (description ? description : ""));
	}

	void VansRuntimeWindow::FramebufferResizeCallback(GLFWwindow* window, int, int)
	{
		if (auto* runtimeWindow = static_cast<VansRuntimeWindow*>(glfwGetWindowUserPointer(window)))
			runtimeWindow->RequestFramebufferResize();
	}

	void VansRuntimeWindow::WindowIconifyCallback(GLFWwindow* window, int)
	{
		if (auto* runtimeWindow = static_cast<VansRuntimeWindow*>(glfwGetWindowUserPointer(window)))
			runtimeWindow->RequestFramebufferResize();
	}
}
