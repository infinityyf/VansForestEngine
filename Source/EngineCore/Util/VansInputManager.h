#pragma once
#include "VansCursorMode.h"
#include <unordered_map>
#include <string>
#include <string_view>
#include <array>

struct GLFWwindow;

namespace Vans
{
    // Mouse button identifiers (mirrors GLFW values)
    enum class MouseButton : int
    {
        Left   = 0,
        Right  = 1,
        Middle = 2,
        Button4 = 3,
        Button5 = 4,
        Button6 = 5,
        Button7 = 6,
        Button8 = 7
    };

    struct VansWindowLogicalSize
    {
        int width = 0;
        int height = 0;
    };

    // Key state for frame-based queries
    struct KeyState
    {
        bool isDown      = false;   // Currently held
        bool wasDown     = false;   // Held last frame
        bool Down() const { return isDown; }
        bool Pressed() const { return isDown && !wasDown; }
        bool Released() const { return !isDown && wasDown; }
    };

    // Axis binding: map a name to positive/negative keys
    struct InputAxis
    {
        int         positiveKey;
        int         negativeKey;
    };

    //----------------------------------------------------------------------
    // VansInputManager — Centralized input system
    //
    // Usage:
    //   1. Call Initialize(window) once after GLFW window creation
    //   2. Call Update() once per frame BEFORE any input queries
    //   3. Query state with Key(code).Down() / Pressed() / Released() etc.
    //   4. Optionally register named actions/axes for gameplay input
    //   5. Call Shutdown() on cleanup
    //----------------------------------------------------------------------
    class VansInputManager
    {
    public:
        // Singleton access
        static VansInputManager& Get();

        // Lifecycle
        void Initialize(GLFWwindow* window);
        void Shutdown();
        // 宿主选择本帧输入来源。回调安装窗口不变；外部窗口事件须由宿主回调链转发。
        // nullptr 暂停输入。切换前释放按键/光标，不能把旧窗口状态带到新窗口。
        void SetInputWindow(GLFWwindow* window);
        GLFWwindow* GetInputWindow() const { return m_Window; }

        // 请求状态与宿主/焦点约束后的生效状态分别查询。修改仅允许主线程。
        void SetCursorMode(VansCursorMode mode);
        VansCursorMode GetCursorMode() const { return m_RequestedCursorMode; }
        VansCursorMode GetEffectiveCursorMode() const { return m_EffectiveCursorMode; }
        void SetCursorContext(VansCursorContext context);

        // Call once per frame at the start of the update loop
        void Update();
        // 宿主已筛选/排序原生事件时关闭窗口轮询，避免重新读回被拦截的键鼠；手柄仍轮询。
        void RefreshPolledState(bool pollWindowState = true);

        // Snapshot for the current input frame. Unknown bindings return an idle button.
        KeyState Key(int code) const;
        KeyState Mouse(MouseButton button) const;

        /// Mouse position in logical client coordinates
        void GetMousePosition(double& outX, double& outY) const;

        /// Mouse movement delta since last frame
        void GetMouseDelta(double& outDX, double& outDY) const;

        /// Mouse scroll delta this frame
        void GetScrollDelta(double& outX, double& outY) const;

        // Standard gamepad state uses GLFW's cross-platform button/axis order.
        // Player index is zero-based. Focus loss/disconnection clears down
        // and axis values; a formerly held button emits one release edge.
        bool IsGamepadConnected(int player) const;
        KeyState GamepadButton(int player, int button) const;
        float GetGamepadAxis(int player, int axis) const;

        // -------- Action / Axis System --------

        /// Register a named action bound to a GLFW key code
        void RegisterAction(const std::string& name, int glfwKey);

        /// Unregister a named action
        void UnregisterAction(const std::string& name);

        KeyState Action(const std::string& name) const;

        /// Register a named axis with positive/negative keys. Returns -1, 0, or 1.
        void RegisterAxis(const std::string& name, int positiveKey, int negativeKey);

        /// Unregister a named axis
        void UnregisterAxis(const std::string& name);

        /// Get axis value: -1.0, 0.0, or 1.0
        float GetAxis(const std::string& name) const;

        // -------- Utility --------

        bool IsWindowFocused() const { return m_WindowFocused; }
        VansWindowLogicalSize GetWindowLogicalSize() const;
        static int ResolveKeyName(std::string_view name);

    private:
        VansInputManager();
        ~VansInputManager();

        VansInputManager(const VansInputManager&) = delete;
        VansInputManager& operator=(const VansInputManager&) = delete;

        static VansInputManager* FromWindow(GLFWwindow* source);
        void ApplyCursorMode();
        void ResetMouseDelta();
        void UpdateWindowFocus(bool focused);
        void ReleaseInput();

    private:
        GLFWwindow* m_Window = nullptr;
        GLFWwindow* m_CallbackWindow = nullptr;

        // Key states: glfwKey -> state
        std::unordered_map<int, KeyState> m_KeyStates;

        // Mouse button states
        std::unordered_map<int, KeyState> m_MouseButtonStates;

        // Mouse position
        double m_MouseX     = 0.0;
        double m_MouseY     = 0.0;
        double m_LastMouseX  = 0.0;
        double m_LastMouseY  = 0.0;
        double m_MouseDeltaX = 0.0;
        double m_MouseDeltaY = 0.0;
        bool   m_FirstMouseUpdate = true;
        VansCursorContext m_CursorContext = VansCursorContext::Inactive;
        VansCursorMode m_RequestedCursorMode = VansCursorMode::Visible;
        VansCursorMode m_EffectiveCursorMode = VansCursorMode::Visible;
        bool m_WindowFocused = false;

        // Scroll
        double m_ScrollDeltaX = 0.0;
        double m_ScrollDeltaY = 0.0;
        double m_ScrollAccumX = 0.0;
        double m_ScrollAccumY = 0.0;

        struct GamepadState
        {
            bool connected = false;
            std::array<KeyState, 15> buttons{};
            std::array<float, 6> axes{};
        };
        std::array<GamepadState, 16> m_Gamepads{};

        // Action bindings
        std::unordered_map<std::string, int> m_ActionBindings;

        // Axis bindings
        std::unordered_map<std::string, InputAxis> m_AxisBindings;

    };
}
