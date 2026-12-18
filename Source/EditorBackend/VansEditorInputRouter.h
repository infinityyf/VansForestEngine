#pragma once

#include <GLFW/glfw3.h>
#include <cstdint>
#include <deque>

namespace VansGraphics
{
    // 在 ImGui 平台回调链中暂存宿主事件；控件决议后才发布给引擎。
    class VansEditorInputRouter final
    {
    public:
        VansEditorInputRouter() = default;
        VansEditorInputRouter(const VansEditorInputRouter&) = delete;
        VansEditorInputRouter& operator=(const VansEditorInputRouter&) = delete;
        ~VansEditorInputRouter();
        void Initialize(GLFWwindow* window);
        void Shutdown();
        void PrepareFrame();
        void Dispatch();
        void BeforeWindowDestroyed(GLFWwindow* window);

    private:
        enum class Kind { Key, Character, Position, Button, Scroll };
        struct Event
        {
            Kind kind;
            GLFWwindow* window;
            int code = 0, scancode = 0, action = 0, mods = 0;
            double x = 0, y = 0;
            std::uint32_t boundary = 0;
            bool finalized = false;
        };
        void FinalizeLastEvent();
        void Enqueue(Event event);
        static void Key(GLFWwindow*, int, int, int, int);
        static void Character(GLFWwindow*, unsigned int);
        static void Position(GLFWwindow*, double, double);
        static void Button(GLFWwindow*, int, int, int);
        static void Scroll(GLFWwindow*, double, double);

        static VansEditorInputRouter* s_Installed;
        GLFWwindow* m_Window = nullptr;
        GLFWkeyfun m_Key = nullptr;
        GLFWcharfun m_Character = nullptr;
        GLFWcursorposfun m_Position = nullptr;
        GLFWmousebuttonfun m_Button = nullptr;
        GLFWscrollfun m_Scroll = nullptr;
        std::deque<Event> m_Events;
        std::uint32_t m_LastConsumed = 0;
    };
}
