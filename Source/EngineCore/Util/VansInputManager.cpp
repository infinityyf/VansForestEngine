#include "VansInputManager.h"
#include "VansInputEvents.h"
#include "VansLog.h"
#include "../EventCore/VansEventBus.h"
#include "../RuntimeCore/VansThreadContract.h"
#include "GLFW/glfw3.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace Vans
{
    // -------------------------------------------------------------------------
    // Singleton
    // -------------------------------------------------------------------------
    VansInputManager& VansInputManager::Get()
    {
        static VansInputManager instance;
        return instance;
    }

    VansInputManager::VansInputManager()  = default;
    VansInputManager::~VansInputManager() = default;

    // -------------------------------------------------------------------------
    // Lifecycle
    // -------------------------------------------------------------------------
    void VansInputManager::Initialize(GLFWwindow* window)
    {
        VANS_ASSERT_MAIN_THREAD();
        if (!window) return;
        if (m_CallbackWindow)
        {
            VANS_LOG_WARN("[VansInputManager] Already initialized.");
            return;
        }

        m_CallbackWindow = window;
        SetInputWindow(window);

        // The Editor installs its ImGui chain after these callbacks.
        glfwSetWindowFocusCallback(window, [](GLFWwindow* source, int focused) {
            auto& input = Get();
            if (source == input.m_Window) input.UpdateWindowFocus(focused == GLFW_TRUE);
        });
        glfwSetCharCallback(window, [](GLFWwindow* source, unsigned int codepoint) {
            if (FromWindow(source)) VansEventBus::Get().PublishNow(VansTextInputEvent{codepoint});
        });
        glfwSetKeyCallback(window, [](GLFWwindow* source, int key, int scancode, int action, int mods) {
            auto* input = FromWindow(source);
            if (!input) return;
            // GLFW_REPEAT preserves the original press.
            if (action != GLFW_REPEAT) input->m_KeyStates[key].isDown = action == GLFW_PRESS;
            VansEventBus::Get().PublishNow(VansKeyEvent{key, scancode, action, mods});
        });
        glfwSetCursorPosCallback(window, [](GLFWwindow* source, double x, double y) {
            auto* input = FromWindow(source);
            if (!input) return;
            const double lastX = std::exchange(input->m_MouseX, x);
            const double lastY = std::exchange(input->m_MouseY, y);
            VansEventBus::Get().PublishNow(VansMouseMoveEvent{x, y, x - lastX, y - lastY});
        });
        glfwSetMouseButtonCallback(window, [](GLFWwindow* source, int button, int action, int mods) {
            auto* input = FromWindow(source);
            if (!input) return;
            input->m_MouseButtonStates[button].isDown = action == GLFW_PRESS;
            VansEventBus::Get().PublishNow(VansMouseButtonEvent{button, action, mods});
        });
        glfwSetScrollCallback(window, [](GLFWwindow* source, double x, double y) {
            auto* input = FromWindow(source);
            if (!input) return;
            input->m_ScrollAccumX += x;
            input->m_ScrollAccumY += y;
            VansEventBus::Get().PublishNow(VansMouseScrollEvent{x, y});
        });

        VANS_LOG("[VansInputManager] Initialized.");
    }

    void VansInputManager::Shutdown()
    {
        VANS_ASSERT_MAIN_THREAD();
        if (!m_CallbackWindow) return;

        SetInputWindow(nullptr);
        // Remove callbacks
        glfwSetKeyCallback(m_CallbackWindow, nullptr);
        glfwSetCharCallback(m_CallbackWindow, nullptr);
        glfwSetCursorPosCallback(m_CallbackWindow, nullptr);
        glfwSetMouseButtonCallback(m_CallbackWindow, nullptr);
        glfwSetScrollCallback(m_CallbackWindow, nullptr);
        glfwSetWindowFocusCallback(m_CallbackWindow, nullptr);

        m_KeyStates.clear();
        m_MouseButtonStates.clear();
        m_Gamepads = {};
        m_ActionBindings.clear();
        m_AxisBindings.clear();
        m_CallbackWindow = nullptr;
        m_CursorContext = VansCursorContext::Inactive;
        m_RequestedCursorMode = VansCursorMode::Visible;
        m_EffectiveCursorMode = VansCursorMode::Visible;
        m_WindowFocused = false;

        VANS_LOG("[VansInputManager] Shutdown.");
    }

    void VansInputManager::SetInputWindow(GLFWwindow* window)
    {
        VANS_ASSERT_MAIN_THREAD();
        if (!m_CallbackWindow || m_Window == window) return;
        if (m_Window) ReleaseInput();
        m_Window = window;
        m_WindowFocused = window && glfwGetWindowAttrib(window, GLFW_FOCUSED);
        ApplyCursorMode();
        ResetMouseDelta();
    }

    void VansInputManager::ReleaseInput()
    {
        m_WindowFocused = false;
        ApplyCursorMode();
        VansEventBus::Get().PublishNow(VansInputFocusEvent{false});
        // 上一来源上的按住状态必须结束，事件消费者也应收到释放。
        for (auto& [key, state] : m_KeyStates)
            if (state.isDown)
            {
                state.isDown = false;
                VansEventBus::Get().PublishNow(VansKeyEvent{key, 0, GLFW_RELEASE, 0});
            }
        for (auto& [button, state] : m_MouseButtonStates)
            if (state.isDown)
            {
                state.isDown = false;
                VansEventBus::Get().PublishNow(VansMouseButtonEvent{button, GLFW_RELEASE, 0});
            }
        m_MouseX = m_MouseY = m_MouseDeltaX = m_MouseDeltaY = 0.0;
        m_ScrollDeltaX = m_ScrollDeltaY = m_ScrollAccumX = m_ScrollAccumY = 0.0;
        m_FirstMouseUpdate = true;
        for (auto& gamepad : m_Gamepads)
        {
            for (auto& button : gamepad.buttons) button.isDown = false;
            gamepad.axes.fill(0.0f);
        }
    }

    void VansInputManager::SetCursorContext(VansCursorContext context)
    {
        VANS_ASSERT_MAIN_THREAD();
        m_CursorContext = context;
        ApplyCursorMode();
    }

    void VansInputManager::SetCursorMode(VansCursorMode mode)
    {
        VANS_ASSERT_MAIN_THREAD();
        m_RequestedCursorMode = mode;
        ApplyCursorMode();
    }

    void VansInputManager::ApplyCursorMode()
    {
        if (!m_Window) return;
        const auto effective = ResolveCursorMode(m_RequestedCursorMode, m_CursorContext, m_WindowFocused);
        if (m_EffectiveCursorMode == effective) return;
        const bool captureChanged = (m_EffectiveCursorMode == VansCursorMode::Captured) !=
            (effective == VansCursorMode::Captured);
        const int nativeMode = effective == VansCursorMode::Captured ? GLFW_CURSOR_DISABLED :
            effective == VansCursorMode::Hidden ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL;
        // 先关闭原始输入，再退出捕获；仅显隐切换不改变输入采样。
        if (captureChanged && effective != VansCursorMode::Captured && glfwRawMouseMotionSupported())
            glfwSetInputMode(m_Window, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
        glfwSetInputMode(m_Window, GLFW_CURSOR, nativeMode);
        m_EffectiveCursorMode = effective;
        if (captureChanged && effective == VansCursorMode::Captured && glfwRawMouseMotionSupported())
            glfwSetInputMode(m_Window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        if (captureChanged) ResetMouseDelta();
    }

    void VansInputManager::ResetMouseDelta()
    {
        if (!m_Window) return;
        glfwGetCursorPos(m_Window, &m_MouseX, &m_MouseY);
        m_MouseDeltaX = 0.0;
        m_MouseDeltaY = 0.0;
        m_FirstMouseUpdate = true;
    }

    void VansInputManager::UpdateWindowFocus(bool focused)
    {
        if (m_WindowFocused == focused) return;
        if (!focused)
        {
            ReleaseInput();
            return;
        }
        m_WindowFocused = true;
        VansEventBus::Get().PublishNow(VansInputFocusEvent{true});
        ApplyCursorMode();
        ResetMouseDelta();
    }

    VansInputManager* VansInputManager::FromWindow(GLFWwindow* source)
    {
        // Editor routes the selected viewport after ImGui filters events.
        auto& input = Get();
        if (input.m_Window != source) return nullptr;
        if (!input.m_WindowFocused && input.m_CursorContext == VansCursorContext::Standalone) return nullptr;
        return &input;
    }

    // -------------------------------------------------------------------------
    // Per-frame update — call ONCE at the beginning of each frame
    // -------------------------------------------------------------------------
    void VansInputManager::Update()
    {
        if (!m_CallbackWindow)
            return;

        // 开始输入帧：保存上一帧按住状态，随后 PollEvents/RefreshPolledState 写入当前状态。
        for (auto& [key, state] : m_KeyStates)
        {
            state.wasDown = state.isDown;
        }
        for (auto& [btn, state] : m_MouseButtonStates)
        {
            state.wasDown = state.isDown;
        }
        for (auto& gamepad : m_Gamepads)
            for (auto& button : gamepad.buttons)
                button.wasDown = button.isDown;


		// Update 只开启新输入帧；窗口事件由调用方随后 PollEvents，再统一调用
		// RefreshPolledState。若在 PollEvents 前先读取一次光标位置，普通可见光标
		// 的位移会在第二次刷新时被覆盖为 0，导致编辑器 Play 无法驱动相机。
		m_MouseDeltaX = 0.0;
		m_MouseDeltaY = 0.0;
		m_ScrollDeltaX = 0.0;
		m_ScrollDeltaY = 0.0;
    }

    void VansInputManager::RefreshPolledState(bool pollWindowState)
    {
        if (!m_Window)
            return;

        UpdateWindowFocus(glfwGetWindowAttrib(m_Window, GLFW_FOCUSED) == GLFW_TRUE);
        if (!m_WindowFocused && pollWindowState) return;

        // GLFW callbacks are still the event source for listeners, but polling keeps
        // gameplay input robust if a held key starts before a callback is observed.
        if (pollWindowState)
        {
            for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; ++key)
                m_KeyStates[key].isDown = glfwGetKey(m_Window, key) == GLFW_PRESS;
            for (int button = 0; button <= GLFW_MOUSE_BUTTON_LAST; ++button)
                m_MouseButtonStates[button].isDown = glfwGetMouseButton(m_Window, button) == GLFW_PRESS;
        }

        static_assert(GLFW_GAMEPAD_BUTTON_LAST + 1 == 15);
        static_assert(GLFW_GAMEPAD_AXIS_LAST + 1 == 6);
        for (std::size_t player = 0; player < m_Gamepads.size(); ++player)
        {
            GLFWgamepadstate polled{};
            const int joystick = GLFW_JOYSTICK_1 + static_cast<int>(player);
            auto& gamepad = m_Gamepads[player];
            gamepad.connected = glfwJoystickIsGamepad(joystick) == GLFW_TRUE &&
                glfwGetGamepadState(joystick, &polled) == GLFW_TRUE;
            for (std::size_t button = 0; button < gamepad.buttons.size(); ++button)
                gamepad.buttons[button].isDown = gamepad.connected && m_WindowFocused &&
                    polled.buttons[button] == GLFW_PRESS;
            for (std::size_t axis = 0; axis < gamepad.axes.size(); ++axis)
                gamepad.axes[axis] = gamepad.connected && m_WindowFocused ? polled.axes[axis] : 0.0f;
        }

        // Mouse delta
        if (pollWindowState) glfwGetCursorPos(m_Window, &m_MouseX, &m_MouseY);
        if (!m_FirstMouseUpdate)
        {
            m_MouseDeltaX = m_MouseX - m_LastMouseX;
            m_MouseDeltaY = m_MouseY - m_LastMouseY;
        }
        m_LastMouseX = m_MouseX;
        m_LastMouseY = m_MouseY;
        m_FirstMouseUpdate = false;

        // Scroll — consume accumulated values
        m_ScrollDeltaX = std::exchange(m_ScrollAccumX, 0.0);
        m_ScrollDeltaY = std::exchange(m_ScrollAccumY, 0.0);
    }

    // -------------------------------------------------------------------------
    // Raw Key Queries
    // -------------------------------------------------------------------------
    VansWindowLogicalSize VansInputManager::GetWindowLogicalSize() const
    {
        VANS_ASSERT_MAIN_THREAD();
        VansWindowLogicalSize size;
        if (m_Window && !glfwGetWindowAttrib(m_Window, GLFW_ICONIFIED))
            glfwGetWindowSize(m_Window, &size.width, &size.height);
        return size;
    }

    int VansInputManager::ResolveKeyName(std::string_view name)
    {
        std::string key(name);
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char character) {
            return static_cast<char>(std::toupper(character));
        });
        if (key.size() == 1)
        {
            const char character = key.front();
            if (character >= 'A' && character <= 'Z')
                return GLFW_KEY_A + (character - 'A');
            if (character >= '0' && character <= '9')
                return GLFW_KEY_0 + (character - '0');
        }

        static constexpr std::pair<std::string_view, int> names[] = {
            {"UP", GLFW_KEY_UP}, {"DOWN", GLFW_KEY_DOWN}, {"LEFT", GLFW_KEY_LEFT},
            {"RIGHT", GLFW_KEY_RIGHT}, {"ESC", GLFW_KEY_ESCAPE}, {"ESCAPE", GLFW_KEY_ESCAPE},
            {"ENTER", GLFW_KEY_ENTER}, {"RETURN", GLFW_KEY_ENTER}, {"TAB", GLFW_KEY_TAB},
            {"BACKSPACE", GLFW_KEY_BACKSPACE}, {"SPACE", GLFW_KEY_SPACE},
            {"SHIFT", GLFW_KEY_LEFT_SHIFT}, {"LEFT_SHIFT", GLFW_KEY_LEFT_SHIFT},
            {"RIGHT_SHIFT", GLFW_KEY_RIGHT_SHIFT}, {"LEFT_ALT", GLFW_KEY_LEFT_ALT},
            {"CTRL", GLFW_KEY_LEFT_CONTROL}, {"CONTROL", GLFW_KEY_LEFT_CONTROL},
            {"LEFT_CONTROL", GLFW_KEY_LEFT_CONTROL}, {"RIGHT_CONTROL", GLFW_KEY_RIGHT_CONTROL}
        };
        for (const auto& [label, code] : names)
            if (key == label)
                return code;
        return GLFW_KEY_UNKNOWN;
    }

    KeyState VansInputManager::Key(int code) const
    {
        auto it = m_KeyStates.find(code);
        return it == m_KeyStates.end() ? KeyState{} : it->second;
    }

    // Raw Mouse Queries
    KeyState VansInputManager::Mouse(MouseButton button) const
    {
        auto it = m_MouseButtonStates.find(static_cast<int>(button));
        return it == m_MouseButtonStates.end() ? KeyState{} : it->second;
    }

    void VansInputManager::GetMousePosition(double& outX, double& outY) const
    {
        outX = m_MouseX;
        outY = m_MouseY;
    }

    void VansInputManager::GetMouseDelta(double& outDX, double& outDY) const
    {
        outDX = m_MouseDeltaX;
        outDY = m_MouseDeltaY;
    }

    void VansInputManager::GetScrollDelta(double& outX, double& outY) const
    {
        outX = m_ScrollDeltaX;
        outY = m_ScrollDeltaY;
    }

    bool VansInputManager::IsGamepadConnected(int player) const
    {
        return player >= 0 && player < static_cast<int>(m_Gamepads.size()) &&
            m_WindowFocused && m_Gamepads[static_cast<std::size_t>(player)].connected;
    }

    KeyState VansInputManager::GamepadButton(int player, int button) const
    {
        if (player < 0 || player >= static_cast<int>(m_Gamepads.size()) || button < 0 ||
            button >= static_cast<int>(m_Gamepads[0].buttons.size())) return {};
        return m_Gamepads[player].buttons[button];
    }

    float VansInputManager::GetGamepadAxis(int player, int axis) const
    {
        if (!IsGamepadConnected(player) || axis < 0 ||
            axis >= static_cast<int>(m_Gamepads[0].axes.size())) return 0.0f;
        return m_Gamepads[static_cast<std::size_t>(player)].axes[static_cast<std::size_t>(axis)];
    }

    // -------------------------------------------------------------------------
    // Action / Axis System
    // -------------------------------------------------------------------------
    void VansInputManager::RegisterAction(const std::string& name, int glfwKey)
    {
        m_ActionBindings[name] = glfwKey;
    }

    void VansInputManager::UnregisterAction(const std::string& name)
    {
        m_ActionBindings.erase(name);
    }

    KeyState VansInputManager::Action(const std::string& name) const
    {
        auto it = m_ActionBindings.find(name);
        return it == m_ActionBindings.end() ? KeyState{} : Key(it->second);
    }

    void VansInputManager::RegisterAxis(const std::string& name, int positiveKey, int negativeKey)
    {
        m_AxisBindings[name] = { positiveKey, negativeKey };
    }

    void VansInputManager::UnregisterAxis(const std::string& name)
    {
        m_AxisBindings.erase(name);
    }

    float VansInputManager::GetAxis(const std::string& name) const
    {
        auto it = m_AxisBindings.find(name);
        if (it == m_AxisBindings.end()) return 0.0f;

        return float(Key(it->second.positiveKey).Down()) - float(Key(it->second.negativeKey).Down());
    }
}
