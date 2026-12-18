#include "../EngineCore/Util/VansInputManager.h"
#include "../EngineCore/Util/VansInputEvents.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include "../EngineCore/RuntimeUI/Public/VansUIViewport.h"
#include "../EditorBackend/VansEditorInputMethod.h"
#include "../EngineCore/ScriptCore/VansScriptContext.h"
#include "../EngineCore/ScriptCore/VansLuaFileReader.h"
#include "../EngineCore/ProjectSystem/VansProjectConfig.h"
#include "../EngineCore/ScriptCore/VansLuaScriptInspectorService.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "../EngineCore/RuntimeCore/VansRuntimeWindow.h"
#include "../EngineCore/VansTimer.h"
#include <thread>
#include "GLFW/glfw3.h"
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include "GLFW/glfw3native.h"
#include <imm.h>
#endif
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
bool Check(bool value, const char* message)
{
    if (!value) std::cerr << "[CursorContract] " << message << '\n';
    return value;
}

bool RunLua(lua_State* state, const char* script)
{
    if (luaL_dostring(state, script) == LUA_OK) return true;
    std::cerr << "[CursorContract] " << lua_tostring(state, -1) << '\n';
    lua_pop(state, 1);
    return false;
}
}

bool RunCursorContractTests()
{
    using namespace Vans;
    VANS_INIT_MAIN_THREAD();
    const VansCursorMode modes[] = { VansCursorMode::Visible, VansCursorMode::Hidden, VansCursorMode::Captured };
    for (auto requested : modes)
    {
        if (!Check(ResolveCursorMode(requested, VansCursorContext::Inactive, true) == VansCursorMode::Visible,
            "Inactive host must remain visible")) return false;
        if (!Check(ResolveCursorMode(requested, VansCursorContext::Standalone, false) == VansCursorMode::Visible,
            "Unfocused host must release cursor")) return false;
        if (!Check(ResolveCursorMode(requested, VansCursorContext::Standalone, true) == requested,
            "Standalone must support all modes")) return false;
    }
    if (!Check(ResolveCursorMode(VansCursorMode::Hidden, VansCursorContext::Viewport, true) == VansCursorMode::Hidden &&
        ResolveCursorMode(VansCursorMode::Captured, VansCursorContext::Viewport, true) == VansCursorMode::Visible,
        "Editor viewport must hide without allowing capture")) return false;

    auto& input = VansInputManager::Get();
    VansScriptContext scripts;
    scripts.SetActiveProjectRoot(std::filesystem::current_path().string());
    scripts.VansScriptSetup();
    if (!RunLua(scripts.GetLuaState(), R"lua(
        assert(not vans.request_exit() and not vans.input.is_focused())
        assert(type(vans.audio.get_output_devices()) == "table" and not vans.audio.set_output_device(""))
        local i = vans.input
        assert(not i.is_key_pressed("W") and not i.is_mouse_button_released("LEFT"))
        assert(not i.is_gamepad_button_down("A", -1) and not pcall(i.is_gamepad_button_down, "INVALID"))
        assert(i.set_mouse_capture == nil and i.is_mouse_captured == nil)
        for _, mode in ipairs({'visible','hidden','captured'}) do
            i.set_cursor_mode(mode)
            assert(i.get_cursor_mode() == mode)
            assert(i.get_effective_cursor_mode() == 'visible')
        end
        for _, mode in ipairs({'game','ui','lock','normal','HIDDEN','',true,1,{}}) do
            assert(not pcall(i.set_cursor_mode, mode))
            assert(i.get_cursor_mode() == 'captured')
        end
        assert(not pcall(i.set_cursor_mode))
    )lua")) return false;

    {
        VansLuaScriptComponent script;
        auto* state = scripts.GetLuaState();
        lua_newtable(state);
        script.m_InstanceRef = luaL_ref(state, LUA_REGISTRYINDEX);
        if (!RunLua(state, "return function(self, e) contact = e end")) return false;
        script.m_CollisionEnterRef = luaL_ref(state, LUA_REGISTRYINDEX);
        script.m_IsValid = true;
        script.m_State = VansLuaScriptState::Active;
        VansEngine::VansPhysicsContactEvent event;
        event.nameA = "A";
        event.nameB = "B";
        event.transformID_A = 7;
        event.contactNormal.y = 1;
        script.CallOnContact(event, false);
        if (!RunLua(state, "assert(contact.other_name == 'B' and contact.contact_normal.y == 1)")) return false;
        script.CallOnContact(event, true);
        if (!RunLua(state, "assert(contact.other_transform_id == 7 and contact.contact_normal.y == -1)")) return false;
        script.Teardown();
        script.CallOnContact(event, false);
        if (!RunLua(state, "assert(contact.other_name == 'A')")) return false;
    }

    // Inspector 执行顶层脚本时只能检查字段，不能改变运行时的请求。
    const auto fixture = std::filesystem::temp_directory_path() /
        ("ForestCursorInspector_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".lua");
    {
        std::ofstream file(fixture);
        file << "vans.input.set_cursor_mode('hidden')\n"
            "assert(vans.input.get_cursor_mode() == 'visible')\n"
            "assert(vans.input.get_effective_cursor_mode() == 'visible')\n"
            "return { Probe = { __fields = {} } }\n";
    }
    const auto inspected = VansLuaScriptInspectorService::BuildDefaultFieldData(
        fixture.parent_path(), {}, fixture.filename().string(), "Probe");
    std::filesystem::remove(fixture);
    if (!Check(inspected.success && input.GetCursorMode() == VansCursorMode::Captured,
        "Inspector cursor stubs must be available and isolated")) return false;

    {
        std::ofstream file(fixture, std::ios::binary);
        file << "\xef\xbb\xbf#!/usr/bin/env lua\r\n"
            "local name, resolved = ...\r\n"
            "return VALUE or name or 42, resolved\r\n";
    }
    lua_State* state = scripts.GetLuaState();
    const std::string fixtureName = fixture.generic_u8string();
    lua_pushlstring(state, fixtureName.data(), fixtureName.size());
    lua_setglobal(state, "__forest_test_lua_path");
    const bool scriptReads = RunLua(state, R"lua(
        local path = __forest_test_lua_path
        local missing, problem = loadfile(path .. '.missing')
        assert(missing == nil and type(problem) == 'string')
        local invalid, invalidProblem = loadfile(path .. string.char(255))
        assert(invalid == nil and type(invalidProblem) == 'string')
        assert(loadfile(path, 'b') == nil)
        local chunk = assert(loadfile(path, 't', { VALUE = 19 }))
        assert(chunk() == 19 and debug.getinfo(chunk, 'S').source == '@' .. path)
        assert(dofile(path) == 42)
        local previous = package.path
        package.path = path .. '.missing;' .. path
        assert(package.searchpath('forest_test_lua_module', package.path) == path)
        local name, resolved = require('forest_test_lua_module')
        assert(name == 'forest_test_lua_module' and resolved == path)
        assert(require('forest_test_lua_module') == name)
        package.loaded.forest_test_lua_module = nil
        package.path = previous
        __forest_test_lua_path = nil
    )lua");
    std::filesystem::remove(fixture);
    if (!Check(scriptReads, "Lua file readers must preserve package search, chunk source, mode and environment"))
        return false;

    scripts.ClearTrackedModules();
    if (!Check(input.GetCursorMode() == VansCursorMode::Visible, "Scene script teardown must reset cursor")) return false;
    std::cout << "Cursor contracts passed: modes, host policy, Lua validation, inspector isolation, teardown\n";
    return true;
}

bool RunInputWindowContractTests(bool editorOnly)
{
    using namespace Vans;
    VANS_INIT_MAIN_THREAD();
    if (!editorOnly)
    {
        VansRuntimeWindow native;
        std::string error;
        if (!Check(native.Create(400, 240, "Forest display contract", error, true) &&
            !native.SetDisplay("fullscreen", 999, 0, 0, 0) && !native.SetDisplay("windowed", 0, 400, 0, 0) &&
            native.SetDisplay("borderless", 0, 0, 0, 0), "Mode selection failed")) return false;
        auto callback = glfwSetMonitorCallback(nullptr);
        auto* primary = glfwGetPrimaryMonitor();
        if (!Check(callback && primary, "Missing monitor callback")) return false;
        callback(primary, GLFW_DISCONNECTED);
        native.PollEvents();
        int x, y, left, top, width, height;
        glfwGetMonitorWorkarea(primary, &left, &top, &width, &height);
        glfwGetWindowPos(native.GetGLFWWindow(), &x, &y);
        if (!Check(glfwGetWindowAttrib(native.GetGLFWWindow(), GLFW_DECORATED) &&
            x >= left && x < left + width && y >= top && y < top + height,
            "Disconnect callback must restore a visible decorated window")) return false;
        VansScriptContext player([&] { native.RequestClose(); });
        player.VansScriptSetup();
        using VansGraphics::VansTimer;
        VansTimer::Reset();
        VansTimer::SetTimePaused(false);
        VansTimer::Update(2.0);
        glfwIconifyWindow(native.GetGLFWWindow());
        native.PollEvents(0, 30);
        VansTimer::Update(2.0);
        if (!Check(native.GetFramebufferSize().width == 0 && VansTimer::GetDeltaTime() > 0 &&
            RunLua(player.GetLuaState(), "assert(vans.time_seconds() > 0)"), "Minimized script clock stopped")) return false;
        glfwRestoreWindow(native.GetGLFWWindow());
        native.PollEvents(0, 30);
        if (!Check(native.GetFramebufferSize().width > 0, "Window failed to restore")) return false;
        const auto previous = VansTimer::GetFrameTime();
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        VansTimer::Update(0.01);
        if (!Check(VansTimer::GetDeltaTime() == 0 && VansTimer::GetFrameTime() == previous,
            "A discontinuity advanced game time")) return false;
        VansTimer::SetTimePaused(true);
        if (!RunLua(player.GetLuaState(), "assert(vans.request_exit() and vans.request_exit())") ||
            !Check(native.ShouldClose(), "Lua close request did not reach the player")) return false;
        std::cout << "PLAYER_LIFECYCLE_PASS minimized_clock=1 restore=1 gap=0 repeated_close=1\n";
    }
    if (!Check(glfwInit() == GLFW_TRUE, "GLFW initialization failed")) return false;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    auto* window = glfwCreateWindow(400, 240, "Forest cursor contract", nullptr, nullptr);
    auto* other = glfwCreateWindow(200, 120, "Forest cursor focus contract", nullptr, nullptr);
    if (!window || !other)
    {
        if (other) glfwDestroyWindow(other);
        if (window) glfwDestroyWindow(window);
        glfwTerminate();
        return Check(false, "GLFW window creation failed");
    }
    auto& input = VansInputManager::Get();
    input.Initialize(window);
    ImGui::CreateContext();
    ImGui_ImplGlfw_InitForOther(window, true);
    struct Cleanup
    {
        GLFWwindow* window;
        GLFWwindow* other;
        ~Cleanup()
        {
            ImGui_ImplGlfw_Shutdown();
            ImGui::DestroyContext();
            VansInputManager::Get().Shutdown();
            glfwDestroyWindow(other);
            glfwDestroyWindow(window);
            glfwTerminate();
        }
    } cleanup{ window, other };
    glfwShowWindow(window);
    glfwFocusWindow(window);
    glfwPollEvents();
    input.RefreshPolledState();
    if (!Check(glfwGetWindowAttrib(window, GLFW_FOCUSED) == GLFW_TRUE, "Test window must receive focus")) return false;
    const auto moveCursor = [&](GLFWwindow* target, double x, double y)
    {
        glfwSetCursorPos(target, x, y);
        for (int attempt = 0; attempt < 50; ++attempt)
        {
            glfwPollEvents();
            double actualX, actualY;
            glfwGetCursorPos(target, &actualX, &actualY);
            if (std::abs(actualX-x) < .01 && std::abs(actualY-y) < .01)
            {
                input.RefreshPolledState();
                return true;
            }
            glfwWaitEventsTimeout(.01);
        }
        return Check(false, "Native cursor did not reach the requested client position");
    };
    if (editorOnly)
    {
        // 与 Editor 平台后端一致：所有窗口通过同一 ImGui 回调链转发，输入来源单独选择。
        glfwShowWindow(other);
        ImGui_ImplGlfw_SetCallbacksChainForAllWindows(true);
        glfwSetKeyCallback(other, ImGui_ImplGlfw_KeyCallback);
        glfwSetCursorPosCallback(other, ImGui_ImplGlfw_CursorPosCallback);
        glfwSetMouseButtonCallback(other, ImGui_ImplGlfw_MouseButtonCallback);
        glfwSetScrollCallback(other, ImGui_ImplGlfw_ScrollCallback);
        glfwSetWindowFocusCallback(other, ImGui_ImplGlfw_WindowFocusCallback);
        input.SetCursorContext(VansCursorContext::Viewport);
        input.SetInputWindow(other);
        glfwFocusWindow(other);glfwPollEvents();input.RefreshPolledState();
        if (!Check(input.GetInputWindow()==other && glfwGetWindowAttrib(other,GLFW_FOCUSED)==GLFW_TRUE,
            "Detached input window must be selected and focused")) return false;
        const auto sourceSize=input.GetWindowLogicalSize();
        if (!Check(sourceSize.width==200 && sourceSize.height==120,"Window-size query still targets main")) return false;
        input.SetCursorMode(VansCursorMode::Hidden);
        if (!Check(glfwGetInputMode(other,GLFW_CURSOR)==GLFW_CURSOR_HIDDEN &&
            glfwGetInputMode(window,GLFW_CURSOR)==GLFW_CURSOR_NORMAL,"Hidden cursor must move to selected viewport only")) return false;
        input.SetCursorMode(VansCursorMode::Captured);
        if (!Check(glfwGetInputMode(other,GLFW_CURSOR)==GLFW_CURSOR_NORMAL &&
            input.GetEffectiveCursorMode()==VansCursorMode::Visible,"Detached Editor must retain Viewport capture policy")) return false;
        input.SetCursorMode(VansCursorMode::Visible);
        if (!moveCursor(other, 50, 40)) return false;
        double mouseX, mouseY, viewX, viewY;
        input.GetMousePosition(mouseX, mouseY);
        VansRuntime::VansUIViewport uiInput;
        uiInput.SetOutputSize(800,400);
        uiInput.SetSceneViewport(10,20,160,80);
        uiInput.TransformMouseToView(mouseX,mouseY,viewX,viewY);
        if (!Check(std::abs(viewX-200)<.01 && std::abs(viewY-100)<.01,
            "Detached client mouse must map into the actual runtime UI viewport"))
        {
            std::cerr << "[EditorInputNative] raw=" << mouseX << ',' << mouseY
                << " mapped=" << viewX << ',' << viewY
                << " focused=" << glfwGetWindowAttrib(other,GLFW_FOCUSED) << '\n';
            return false;
        }
    #ifdef _WIN32
        const auto readImeContext = [](GLFWwindow* source)
        {
            const auto hwnd = glfwGetWin32Window(source);
            const auto context = ImmGetContext(hwnd);
            if (context) ImmReleaseContext(hwnd, context);
            return context;
        };
        const auto mainIme = readImeContext(window);
        const auto otherIme = readImeContext(other);
        const auto keyboardLayout = GetKeyboardLayout(0);
        if (!Check(mainIme && otherIme, "Native IME fixture requires the default window contexts")) return false;
        const auto originalImeOpen = ImmGetOpenStatus(otherIme);
        VansGraphics::VansEditorInputMethod inputMethod;
        inputMethod.SetNonTextWindow(other);
        inputMethod.SetNonTextWindow(other);
        if (!Check(!readImeContext(other) && readImeContext(window) == mainIme,
            "Gameplay must detach IME only from its own native window")) return false;
        INPUT nativeKey{};
        nativeKey.type = INPUT_KEYBOARD;
        nativeKey.ki.wVk = 'K';
        input.Update();
        if (!Check(SendInput(1, &nativeKey, sizeof(nativeKey)) == 1, "Native key injection failed")) return false;
        struct ReleaseKey
        {
            INPUT event;
            bool held = true;
            void Release()
            {
                if (!held) return;
                event.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &event, sizeof(event));
                held = false;
            }
            ~ReleaseKey() { Release(); }
        } releaseKey{nativeKey};
        for (int attempt = 0; attempt < 50 && !input.Key(GLFW_KEY_K).Pressed(); ++attempt)
        {
            glfwWaitEventsTimeout(.01);
            input.RefreshPolledState();
        }
        if (!Check(input.Key(GLFW_KEY_K).Pressed(), "Gameplay key must reach GLFW without changing the keyboard layout")) return false;
        input.Update();
        releaseKey.Release();
        for (int attempt = 0; attempt < 50 && !input.Key(GLFW_KEY_K).Released(); ++attempt)
        {
            glfwWaitEventsTimeout(.01);
            input.RefreshPolledState();
        }
        if (!Check(input.Key(GLFW_KEY_K).Released(), "Native gameplay key release was lost")) return false;
        inputMethod.SetNonTextWindow(window);
        if (!Check(readImeContext(other) == otherIme && !readImeContext(window),
            "Rebinding must restore the exact previous IME context")) return false;
        inputMethod.BeforeWindowDestroyed(other);
        if (!Check(!readImeContext(window), "Destroying another window must not change the active association")) return false;
        inputMethod.BeforeWindowDestroyed(window);
        if (!Check(readImeContext(window) == mainIme && readImeContext(other) == otherIme &&
            GetKeyboardLayout(0) == keyboardLayout && ImmGetOpenStatus(otherIme) == originalImeOpen,
            "Retirement must restore contexts without changing layout or shared IME state")) return false;
        std::cout << "EDITOR_IME_PASS native_key=1 native_release=1 exact_context_restore=1 layout_unchanged=1 shared_state_unchanged=1\n";
        unsigned keyDown=0,keyRelease=0,mouseRelease=0,foreignKey=0;
        auto keyEvents=VansEventBus::Get().Subscribe<VansKeyEvent>([&](const VansKeyEvent& event)
        {
            if (event.key==GLFW_KEY_W && event.action==GLFW_PRESS)++keyDown;
            if (event.key==GLFW_KEY_W && event.action==GLFW_RELEASE)++keyRelease;
            if (event.key==GLFW_KEY_A)++foreignKey;
        },VansEventLane::Input,0);
        auto mouseEvents=VansEventBus::Get().Subscribe<VansMouseButtonEvent>([&](const VansMouseButtonEvent& event)
        {if(event.button==GLFW_MOUSE_BUTTON_LEFT && event.action==GLFW_RELEASE)++mouseRelease;},VansEventLane::Input,0);
        input.Update();
        const auto keyParam=[](UINT key) {return LPARAM(1|(MapVirtualKeyW(key,MAPVK_VK_TO_VSC)<<16));};
        SendMessageW(glfwGetWin32Window(other),WM_KEYDOWN,'W',keyParam('W'));
        SendMessageW(glfwGetWin32Window(other),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(50,40));
        SendMessageW(glfwGetWin32Window(other),WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        SendMessageW(glfwGetWin32Window(window),WM_KEYDOWN,'A',keyParam('A'));
        input.RefreshPolledState();
        double scrollX=0,scrollY=0,nextDx=0,nextDy=0;
        input.GetScrollDelta(scrollX,scrollY);
        if (!Check(input.Key(GLFW_KEY_W).Pressed() && !input.Key(GLFW_KEY_A).Down() &&
            input.Mouse(MouseButton::Left).Pressed() && scrollY==1 && keyDown==1 && foreignKey==0,
            "Detached key/button/scroll events or source filtering failed")) return false;
        input.Update();input.SetInputWindow(window);
        input.GetMouseDelta(nextDx,nextDy);input.GetScrollDelta(scrollX,scrollY);
        if (!Check(input.Key(GLFW_KEY_W).Released() && input.Mouse(MouseButton::Left).Released() &&
            keyRelease==1 && mouseRelease==1 && nextDx==0 && nextDy==0 && scrollY==0,
            "Rebinding must release previous states/events and clear deltas")) return false;
        SendMessageW(glfwGetWin32Window(other),WM_KEYUP,'W',keyParam('W')|LPARAM(0xC0000000));
        SendMessageW(glfwGetWin32Window(other),WM_LBUTTONUP,0,MAKELPARAM(50,40));
        SendMessageW(glfwGetWin32Window(window),WM_KEYUP,'A',keyParam('A')|LPARAM(0xC0000000));
        input.Update();glfwFocusWindow(window);glfwPollEvents();
        SendMessageW(glfwGetWin32Window(window),WM_KEYDOWN,'D',keyParam('D'));
        input.RefreshPolledState();
        if (!Check(input.Key(GLFW_KEY_D).Pressed(),"Main callback chain was lost after rebinding")) return false;
        input.Update();
        input.SetInputWindow(nullptr);
        if (!Check(input.Key(GLFW_KEY_D).Released(),"Removing the input source must release its held key")) return false;
        input.Update();
        if (!Check(!input.Key(GLFW_KEY_D).Released(),"An absent source must still advance release edges each frame")) return false;
        SendMessageW(glfwGetWin32Window(window),WM_KEYUP,'D',keyParam('D')|LPARAM(0xC0000000));
    #endif
        input.SetInputWindow(other);input.SetInputWindow(nullptr);
        if (!Check(!input.GetInputWindow() && input.GetEffectiveCursorMode()==VansCursorMode::Visible,
            "Retired viewport must not remain an input/cursor target")) return false;
        input.RefreshPolledState();
        input.SetInputWindow(window);
        std::cout << "EDITOR_NATIVE_INPUT_PASS keyboard=1 mouse=1 scroll=1 source_filter=1 ui_coordinates=1 rebind_release=1 viewport_cursor_policy=1\n";
        return true;
    }
    input.SetCursorContext(VansCursorContext::Standalone);
    glfwSetCursorPos(window, 100, 100);
    glfwPollEvents();
#ifdef _WIN32
    // Wait for the restored test window to retire before checking system cursor visibility.
    const auto hwnd = glfwGetWin32Window(window);
    POINT target{100,100};
    ClientToScreen(hwnd, &target);
    for (int attempt = 0; attempt < 60 && WindowFromPoint(target) != hwnd; ++attempt)
        glfwWaitEventsTimeout(.01);
    if (!Check(WindowFromPoint(target) == hwnd, "Cursor target is covered")) return false;
    glfwSetCursorPos(window, 100, 100);
#endif
    VansScriptContext scripts;
    scripts.SetActiveProjectRoot(std::filesystem::current_path().string());
    scripts.VansScriptSetup();
    const char* modes[] = { "visible", "hidden", "captured" };
    const int nativeModes[] = { GLFW_CURSOR_NORMAL, GLFW_CURSOR_HIDDEN, GLFW_CURSOR_DISABLED };
    for (int from = 0; from < 3; ++from)
        for (int to = 0; to < 3; ++to)
        {
            input.SetCursorMode(static_cast<VansCursorMode>(from));
            const auto code = std::string("vans.input.set_cursor_mode('") + modes[to] +
                "'); assert(vans.input.get_effective_cursor_mode() == '" + modes[to] + "')";
            if (!RunLua(scripts.GetLuaState(), code.c_str())) return false;
            if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == nativeModes[to], "Lua must set real GLFW mode")) return false;
#ifdef _WIN32
            glfwPollEvents();
            CURSORINFO cursorInfo{};
            bool cursorRead = false;
            DWORD cursorError = 0;
            // Windows 系统光标由合成器异步发布，等待可见状态收敛。
            for (int attempt = 0; attempt < 25; ++attempt)
            {
                cursorInfo.cbSize = sizeof(cursorInfo);
                SetLastError(ERROR_SUCCESS);
                cursorRead = GetCursorInfo(&cursorInfo) != FALSE;
                cursorError = cursorRead ? ERROR_SUCCESS : GetLastError();
                if (cursorRead && ((cursorInfo.flags & CURSOR_SHOWING) != 0) == (to == 0)) break;
                glfwWaitEventsTimeout(0.01);
            }
            if (!cursorRead || ((cursorInfo.flags & CURSOR_SHOWING) != 0) != (to == 0))
            {
                POINT client{100, 100};
                ClientToScreen(glfwGetWin32Window(window), &client);
                std::cerr << "[CursorNative] from=" << modes[from] << " to=" << modes[to]
                    << " read=" << cursorRead << " error=" << cursorError << " flags=" << cursorInfo.flags
                    << " handle=" << cursorInfo.hCursor << " threadCursor=" << GetCursor()
                    << " pointer=" << cursorInfo.ptScreenPos.x << ',' << cursorInfo.ptScreenPos.y
                    << " target=" << client.x << ',' << client.y
                    << " hit=" << (WindowFromPoint(cursorInfo.ptScreenPos) == glfwGetWin32Window(window))
                    << " focused=" << glfwGetWindowAttrib(window, GLFW_FOCUSED) << '\n';
                return Check(false, "Windows system cursor visibility must match mode");
            }
#endif
            if (glfwRawMouseMotionSupported() && !Check(glfwGetInputMode(window, GLFW_RAW_MOUSE_MOTION) ==
                (to == 2 ? GLFW_TRUE : GLFW_FALSE), "Raw motion must follow capture only")) return false;
        }

    input.SetCursorMode(VansCursorMode::Visible);
    if (!moveCursor(window, 100, 100) || !moveCursor(window, 110, 105)) return false;
    double dx, dy, nextDx, nextDy;
    input.GetMouseDelta(dx, dy);
    if (!Check(std::abs(dx - 10) < .01 && std::abs(dy - 5) < .01, "Cursor movement must preserve the full client delta")) return false;
    input.SetCursorMode(VansCursorMode::Hidden);
    input.SetCursorMode(VansCursorMode::Hidden);
    input.GetMouseDelta(nextDx, nextDy);
    if (!Check(dx == nextDx && dy == nextDy, "Visibility and repeated setters must preserve mouse delta")) return false;
#ifdef _WIN32
    input.Update();
    SendMessageW(glfwGetWin32Window(window), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(110, 105));
    SendMessageW(glfwGetWin32Window(window), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    input.RefreshPolledState();
    double scrollX, scrollY;
    input.GetScrollDelta(scrollX, scrollY);
    if (!Check(input.Mouse(MouseButton::Left).Pressed() && scrollY == 1.0,
        "Hidden cursor must preserve button and scroll input")) return false;
    input.Update();
    SendMessageW(glfwGetWin32Window(window), WM_LBUTTONUP, 0, MAKELPARAM(110, 105));
    input.RefreshPolledState();
    if (!Check(input.Mouse(MouseButton::Left).Released(), "Hidden cursor must preserve button release")) return false;
#endif
    input.SetCursorMode(VansCursorMode::Captured);
    input.GetMouseDelta(nextDx, nextDy);
    if (!Check(nextDx == 0 && nextDy == 0, "Capture transition must clear virtual-position jump")) return false;

#ifdef _WIN32
    SendMessageW(glfwGetWin32Window(window), WM_KEYDOWN, 'K', 1 | (0x25 << 16));
    input.Update();
    if (!Check(input.Key(GLFW_KEY_K).Down(), "Focus test needs a held key")) return false;
    SendMessageW(glfwGetWin32Window(window), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
#endif
    // ImGui 安装的回调链必须保留输入管理器的焦点处理。
    glfwShowWindow(other);
    glfwFocusWindow(other);
    glfwPollEvents();
#ifdef _WIN32
    input.RefreshPolledState();
    input.GetScrollDelta(scrollX, scrollY);
    if (!Check(input.Key(GLFW_KEY_K).Released() && scrollY == 0, "Stale input after focus loss")) return false;
#endif
    if (!Check(input.GetCursorMode() == VansCursorMode::Captured &&
        input.GetEffectiveCursorMode() == VansCursorMode::Visible &&
        glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "Focus loss must release without losing request")) return false;
    glfwFocusWindow(window);
    glfwPollEvents();
    if (!Check(input.GetEffectiveCursorMode() == VansCursorMode::Captured, "Focus regain must restore requested mode")) return false;
    input.SetCursorContext(VansCursorContext::Viewport);
    if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "Editor must reject capture")) return false;
    input.SetCursorMode(VansCursorMode::Hidden);
    if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_HIDDEN, "Editor viewport must allow hidden mode")) return false;
    input.SetCursorContext(VansCursorContext::Inactive);
    if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "Leaving viewport must restore cursor")) return false;
    input.SetCursorContext(VansCursorContext::Standalone);
    input.SetCursorMode(VansCursorMode::Captured);
    scripts.ClearTrackedModules();
    if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "Scene teardown must restore native cursor")) return false;
    input.SetCursorMode(VansCursorMode::Hidden);
    scripts.ShutdownLua();
    if (!Check(glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "Lua shutdown must restore native cursor")) return false;
    std::cout << "Cursor window contracts passed: 9 transitions, Lua/GLFW, raw motion, delta, ImGui focus chain, viewport, teardown\n";
    return true;
}

// 在独立 Lua 环境执行已有项目测试，避免测试里的 mock 污染真实绑定。
bool RunCursorProjectContractTests()
{
    auto workspace = std::filesystem::current_path();
    while (!std::filesystem::is_directory(workspace / "DemoHallProject"))
    {
        if (workspace == workspace.root_path()) return Check(false, "Cannot find project workspace");
        workspace = workspace.parent_path();
    }
    const char* fixtures[] = {
        "DemoHallProject/Tests/camera_controller_contract.lua",
        "DemoHallProject/Tests/camera_follow_contract.lua",
        "DemoHallProject/Tests/camera_collision_stability.lua",
        "DemoHallProject/Tests/vehicle_interaction_contract.lua"
    };
    const auto projectRoot = workspace / "DemoHallProject";
    Vans::VansProjectConfig projectConfig;
    if (!projectConfig.LoadFromFile((projectRoot / "ForestProject.json").string()))
        return false;
    for (const auto* fixture : fixtures)
    {
        lua_State* state = luaL_newstate();
        luaL_openlibs(state);
        VansInstallLuaFileReaders(state);
        VansInstallLuaProjectSearchPath(state, projectRoot, projectConfig.scriptSearchPaths);
        int result = VansLoadLuaFile(state, workspace / fixture);
        if (result == LUA_OK)
            result = lua_pcall(state, 0, LUA_MULTRET, 0);
        if (result != LUA_OK) std::cerr << "[CursorProject] " << lua_tostring(state, -1) << '\n';
        lua_close(state);
        if (result != LUA_OK) return false;
    }
    unsigned checked = 0;
    for (const char* project : { "DemoHallProject", "DemoHall2Project", "DustV3Project", "AnimationV2Project", "SponzaProject", "TestV2Project" })
    {
        const auto root = workspace / project;
        const auto configPath = root / "ForestProject.json";
        if (!std::filesystem::is_regular_file(configPath))
            continue;

        Vans::VansProjectConfig config;
        if (!config.LoadFromFile(configPath.string()))
            return false;
        std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), lua_close);
        if (!state)
            return false;
        for (const auto& moduleRoot : config.scriptSearchPaths)
        {
            const auto directory = root / moduleRoot;
            if (!std::filesystem::is_directory(directory))
                continue;
            for (const auto& file : std::filesystem::recursive_directory_iterator(directory))
            {
                if (!file.is_regular_file() || file.path().extension() != ".lua")
                    continue;
                const int result = VansLoadLuaFile(state.get(), file.path());
                if (result != LUA_OK)
                {
                    std::cerr << "[CursorProject] " << lua_tostring(state.get(), -1) << '\n';
                    return false;
                }
                lua_pop(state.get(), 1);
                ++checked;
            }
        }
    }
    if (!Check(checked != 0, "Configured project roots supplied no Lua syntax inputs"))
        return false;
    std::cout << "Cursor project contracts passed; Lua syntax files=" << checked << '\n';
    return true;
}
