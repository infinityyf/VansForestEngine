#include "VansEditorInputRouter.h"
#include "../EngineCore/Util/VansInputManager.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/Util/VansProfiler.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <stdexcept>

namespace VansGraphics
{
    VansEditorInputRouter* VansEditorInputRouter::s_Installed = nullptr;

    VansEditorInputRouter::~VansEditorInputRouter() { Shutdown(); }

    void VansEditorInputRouter::Initialize(GLFWwindow* window)
    {
        VANS_ASSERT_MAIN_THREAD();
        if (m_Window || s_Installed || !window || !ImGui::GetCurrentContext())
            throw std::logic_error("Editor input router requires one initialized host/context");
        m_Window = window;
        s_Installed = this;
        m_Key = glfwSetKeyCallback(window, Key);
        m_Character = glfwSetCharCallback(window, Character);
        m_Position = glfwSetCursorPosCallback(window, Position);
        m_Button = glfwSetMouseButtonCallback(window, Button);
        m_Scroll = glfwSetScrollCallback(window, Scroll);
        Vans::VansInputManager::Get().SetInputWindow(nullptr);
    }

    void VansEditorInputRouter::Shutdown()
    {
        if (!m_Window) return;
        VANS_ASSERT_MAIN_THREAD();
        // ImGui GLFW backend 先恢复本路由，再由本路由恢复引擎原回调。
        Vans::VansInputManager::Get().SetInputWindow(nullptr);
        glfwSetKeyCallback(m_Window, m_Key);
        glfwSetCharCallback(m_Window, m_Character);
        glfwSetCursorPosCallback(m_Window, m_Position);
        glfwSetMouseButtonCallback(m_Window, m_Button);
        glfwSetScrollCallback(m_Window, m_Scroll);
        m_Window = nullptr;
        s_Installed = nullptr;
        m_Events.clear();
        m_LastConsumed = 0;
    }

    void VansEditorInputRouter::FinalizeLastEvent()
    {
        if (!m_Events.empty() && !m_Events.back().finalized)
        {
            // GLFW 链在 AddInputEvent 之前调用我们；下一个回调/Dispatch 时封闭其事件范围。
            m_Events.back().boundary = ImGui::GetCurrentContext()->InputEventsNextEventId - 1;
            m_Events.back().finalized = true;
        }
    }

    void VansEditorInputRouter::Enqueue(Event event)
    {
        FinalizeLastEvent();
        m_Events.push_back(event);
    }

    void VansEditorInputRouter::PrepareFrame()
    {
        VANS_ASSERT_MAIN_THREAD();
        if (m_Window) FinalizeLastEvent();
    }

    void VansEditorInputRouter::Key(GLFWwindow* window, int key, int scancode, int action, int mods)
    {
        s_Installed->Enqueue({Kind::Key, window, key, scancode, action, mods});
    }

    void VansEditorInputRouter::Character(GLFWwindow* window, unsigned int codepoint)
    {
        if (codepoint <= 0x10ffff)
            s_Installed->Enqueue({Kind::Character, window, static_cast<int>(codepoint)});
    }

    void VansEditorInputRouter::Position(GLFWwindow* window, double x, double y)
    {
        Event event{Kind::Position, window}; event.x = x; event.y = y;
        s_Installed->Enqueue(event);
    }

    void VansEditorInputRouter::Button(GLFWwindow* window, int button, int action, int mods)
    {
        Event event{Kind::Button, window, button, 0, action, mods};
        glfwGetCursorPos(window, &event.x, &event.y);
        s_Installed->Enqueue(event);
    }

    void VansEditorInputRouter::Scroll(GLFWwindow* window, double x, double y)
    {
        Event event{Kind::Scroll, window}; event.x = x; event.y = y;
        s_Installed->Enqueue(event);
    }

    void VansEditorInputRouter::BeforeWindowDestroyed(GLFWwindow* window)
    {
        VANS_ASSERT_MAIN_THREAD();
        auto& input = Vans::VansInputManager::Get();
        if (input.GetInputWindow() == window) input.SetInputWindow(nullptr);
        m_Events.erase(std::remove_if(m_Events.begin(), m_Events.end(),
            [window](const Event& event) { return event.window == window; }), m_Events.end());
    }

    void VansEditorInputRouter::Dispatch()
    {
        VANS_PROFILE_SCOPE("Editor::DispatchNativeInput", Vans::ProfileCategory::Editor);
        VANS_ASSERT_MAIN_THREAD();
        if (!m_Window) return;
        FinalizeLastEvent();
        // 保留 SDK trickle：按 ImGui 本帧实际消费的事件边界发布，不能提前重放后续按下/释放。
        for (const auto& event : ImGui::GetCurrentContext()->InputEventsTrail)
            m_LastConsumed = std::max(m_LastConsumed, event.EventId);
        auto& input = Vans::VansInputManager::Get();
        while (!m_Events.empty() && m_Events.front().boundary <= m_LastConsumed)
        {
            const auto event = m_Events.front();
            m_Events.pop_front();
            if (event.window != input.GetInputWindow()) continue;
            switch (event.kind)
            {
            case Kind::Key:
                if (m_Key && (event.action != GLFW_REPEAT || input.Key(event.code).Down()))
                    m_Key(event.window, event.code, event.scancode, event.action, event.mods);
                break;
            case Kind::Character:
                if (m_Character) m_Character(event.window, static_cast<unsigned int>(event.code));
                break;
            case Kind::Position:
                if (m_Position) m_Position(event.window, event.x, event.y);
                break;
            case Kind::Button:
                if (m_Position) m_Position(event.window, event.x, event.y);
                if (m_Button) m_Button(event.window, event.code, event.action, event.mods);
                break;
            case Kind::Scroll:
                if (m_Scroll) m_Scroll(event.window, event.x, event.y);
                break;
            }
        }
        // 不从 GLFW 再读回已被控件拦截/尚未被 ImGui 消费的键鼠状态。
        input.RefreshPolledState(false);
    }
}
