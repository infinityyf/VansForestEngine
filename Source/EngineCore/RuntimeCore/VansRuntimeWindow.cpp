#include "VansRuntimeWindow.h"

#include "../Util/VansLog.h"
#include <algorithm>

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

	bool VansRuntimeWindow::Create(int width, int height, const char* title, std::string& error, bool standalone)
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
		glfwSetErrorCallback([](int code, const char* text) {
			VANS_LOG_ERROR("[RuntimeWindow] GLFW error " << code << ": " << (text ? text : ""));
		});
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

		m_Windowed = {width, height};
		auto resized = [](GLFWwindow*, auto...) { g_WindowOwner->RequestFramebufferResize(); };
		glfwSetFramebufferSizeCallback(m_Window, resized);
		glfwSetWindowSizeCallback(m_Window, resized);
		glfwSetWindowContentScaleCallback(m_Window, resized);
		glfwSetWindowIconifyCallback(m_Window, resized);
		if (standalone)
			glfwSetMonitorCallback([](GLFWmonitor* monitor, int event) {
				auto& owner = *g_WindowOwner;
				if (event != GLFW_DISCONNECTED || (owner.m_Target && owner.m_Target != monitor)) return;
				if (!owner.m_Target)
				{
					// A window moved by the user may still be visible on another monitor.
					int x, y, count;
					glfwGetWindowPos(owner.m_Window, &x, &y);
					auto connected = glfwGetMonitors(&count);
					for (int i = 0; i < count; ++i)
					{
						int left, top, width, height;
						glfwGetMonitorWorkarea(connected[i], &left, &top, &width, &height);
						if (x >= left && x < left + width && y >= top && y < top + height) return;
					}
				}
				owner.m_Target = nullptr;
				owner.m_Recover = true;
			});
		return true;
	}

	void VansRuntimeWindow::Destroy()
	{
		if (m_Window)
		{
			glfwDestroyWindow(m_Window);
			m_Window = nullptr;
		}
		m_Target = nullptr;
		m_Recover = false;
		m_ResizeRequested = false;
		m_LastPoll = 0;
		if (g_WindowOwner == this)
		{
			glfwTerminate();
			glfwSetErrorCallback(nullptr);
			g_WindowOwner = nullptr;
		}
	}

	void VansRuntimeWindow::PollEvents(int foregroundFps, int backgroundFps)
	{
		if (!m_Window) return;
		glfwPollEvents();
		// Only the standalone host paces frames. GPU/present time already counts towards the deadline.
		while (backgroundFps >= 0 && m_LastPoll > 0 && !ShouldClose())
		{
			int cap = foregroundFps;
			if (!glfwGetWindowAttrib(m_Window, GLFW_FOCUSED) && backgroundFps)
				cap = cap ? std::min(cap, backgroundFps) : backgroundFps;
			const auto size = GetFramebufferSize();
			if (size.width <= 0 || size.height <= 0)
			{
				// A delayed restore can leave a visible window with an empty client area.
				if (m_ResizeRequested && glfwGetWindowAttrib(m_Window, GLFW_VISIBLE) &&
					!glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED))
					m_Recover = true;
				cap = cap ? std::min(cap, 10) : 10;
			}
			if (!cap) break;
			const double remaining = m_LastPoll + 1.0 / cap - glfwGetTime();
			if (remaining <= 0) break;
			glfwWaitEventsTimeout(remaining);
		}
		m_LastPoll = glfwGetTime();
		// GLFW completes automatic full-screen detachment before recovery on the main thread.
		if (m_Recover && glfwGetPrimaryMonitor())
			SetDisplay("windowed", 0, 0, 0, 0);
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

	bool VansRuntimeWindow::ValidDisplayRequest(std::string_view mode, int monitor, int width, int height, int refresh)
	{
		return (mode == "fullscreen" || mode == "borderless" || mode == "windowed") && monitor >= 0 &&
			width >= 0 && height >= 0 && (width == 0) == (height == 0) && refresh >= 0 &&
			(mode == "fullscreen" || !refresh);
	}

	bool VansRuntimeWindow::SetDisplay(std::string_view mode, int monitor, int width, int height, int refresh)
	{
		if (!m_Window || !ValidDisplayRequest(mode, monitor, width, height, refresh))
			return false;
		const bool fullscreen = mode == "fullscreen", borderless = mode == "borderless";
		int count = 0;
		auto monitors = glfwGetMonitors(&count);
		if (!monitors || monitor >= count) return false;
		auto target = monitors[monitor];
		if (fullscreen)
		{
			const auto current = glfwGetVideoMode(target);
			if (!current) return false;
			if (!width)
			{
				width = current->width;
				height = current->height;
			}
			if (!refresh && width == current->width && height == current->height)
				refresh = current->refreshRate;
			const auto modes = glfwGetVideoModes(target, &count);
			int rate = 0;
			for (int i = 0; modes && i < count; ++i)
				if (modes[i].width == width && modes[i].height == height &&
					(!refresh || modes[i].refreshRate == refresh))
					rate = std::max(rate, modes[i].refreshRate);
			if (!rate) return false;
			refresh = rate;
		}

		glfwGetError(nullptr);
		if (glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED)) glfwRestoreWindow(m_Window);
		if (!glfwGetWindowMonitor(m_Window) && glfwGetWindowAttrib(m_Window, GLFW_DECORATED) && !m_Recover)
			glfwGetWindowSize(m_Window, &m_Windowed.width, &m_Windowed.height);
		m_Recover = true;
		if (fullscreen)
		{
			glfwSetWindowMonitor(m_Window, target, 0, 0, width, height, refresh);
			const auto active = glfwGetVideoMode(target);
			if (!active || active->width != width || active->height != height || active->refreshRate != refresh)
				return false;
		}
		else
		{
			int x, y, w, h;
			if (glfwGetWindowMonitor(m_Window))
			{
				glfwGetMonitorPos(target, &x, &y);
				glfwSetWindowMonitor(m_Window, nullptr, x, y, m_Windowed.width, m_Windowed.height, GLFW_DONT_CARE);
			}
			glfwSetWindowAttrib(m_Window, GLFW_DECORATED, !borderless);
			if (borderless)
			{
				glfwGetMonitorPos(target, &x, &y);
				const auto desktop = glfwGetVideoMode(target);
				if (!desktop) return false;
				width = desktop->width;
				height = desktop->height;
			}
			else
			{
				glfwGetMonitorWorkarea(target, &x, &y, &w, &h);
				if (w <= 0 || h <= 0) return false;
				int left, top, right, bottom;
				glfwGetWindowFrameSize(m_Window, &left, &top, &right, &bottom);
				width = std::clamp(width ? width : m_Windowed.width, 1, std::max(1, w - left - right));
				height = std::clamp(height ? height : m_Windowed.height, 1, std::max(1, h - top - bottom));
				x += (w - width + left - right) / 2;
				y += (h - height + top - bottom) / 2;
			}
			glfwSetWindowMonitor(m_Window, nullptr, x, y, width, height, GLFW_DONT_CARE);
		}
		RequestFramebufferResize();
		m_Target = fullscreen || borderless ? target : nullptr;
		m_Recover = glfwGetError(nullptr) != GLFW_NO_ERROR || glfwGetWindowMonitor(m_Window) != (fullscreen ? target : nullptr);
		return !m_Recover;
	}
}
