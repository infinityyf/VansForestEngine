#include "../EditorBackend/VansEditorInputRouter.h"
#include "../EngineCore/Util/VansInputManager.h"
#include "../EngineCore/Util/VansInputEvents.h"
#include "../EngineCore/EventCore/VansEventBus.h"
#include "../EngineCore/EditorCore/VansGizmos.h"
#include "../EngineCore/EditorCore/VansEditorWidgets.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    void Require(bool value, const char* message)
    {
        if (!value) throw std::runtime_error(message);
    }

    struct Fixture
    {
        GLFWwindow* window = nullptr;
        GLFWwindow* other = nullptr;
        VansGraphics::VansEditorInputRouter router;
        VansGraphics::VansGizmos gizmos;
        bool initialized = false, platform = false, play = true, openPopup = false, closePopup = false;
        bool accepted = false, textActive = false, commands = false;
        char text[64]{};
        Fixture()
        {
            Require(glfwInit() == GLFW_TRUE, "GLFW initialization failed");
            glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
            glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
            window = glfwCreateWindow(480, 300, "Forest Editor input routing", nullptr, nullptr);
            other = glfwCreateWindow(240, 180, "Forest Editor other input", nullptr, nullptr);
            Require(window && other, "Native routing windows unavailable");
            Vans::VansInputManager::Get().Initialize(window);
            initialized = true;
            ImGui::CreateContext();
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {480, 300};
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.ConfigWindowsMoveFromTitleBarOnly = true;
            unsigned char* pixels; int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            router.Initialize(window);
            platform = ImGui_ImplGlfw_InitForOther(window, true);
            Require(platform, "GLFW backend initialization failed");
            ImGui_ImplGlfw_SetCallbacksChainForAllWindows(true);
            glfwShowWindow(window); glfwFocusWindow(window);
            for (int i = 0; i < 50 && !glfwGetWindowAttrib(window, GLFW_FOCUSED); ++i)
                glfwWaitEventsTimeout(.01);
            glfwPollEvents();
            Require(glfwGetWindowAttrib(window, GLFW_FOCUSED), "Routing fixture must own native focus");
        }
        ~Fixture()
        {
            router.BeforeWindowDestroyed(other);
            if (platform) ImGui_ImplGlfw_Shutdown();
            router.Shutdown();
            if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
            if (initialized) Vans::VansInputManager::Get().Shutdown();
            if (other) glfwDestroyWindow(other);
            if (window) glfwDestroyWindow(window);
            glfwTerminate();
        }
        void Frame()
        {
            auto& input = Vans::VansInputManager::Get();
            input.Update();
            router.PrepareFrame();
            ImGui::GetIO().DeltaTime = 1.0f / 60;
            ImGui::NewFrame();
            const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
            ImGui::SetNextWindowPos({0, 0}); ImGui::SetNextWindowSize({240, 300});
            ImGui::Begin("Scene", nullptr, flags);
            const auto scene = VansGraphics::VansEditorWidgets::ViewportImage(
                reinterpret_cast<ImTextureID>(1), {220, 260});
            if (!play) gizmos.HandleHotkeys();
            if (openPopup) { ImGui::OpenPopup("RoutingPopup"); openPopup = false; }
            if (ImGui::BeginPopup("RoutingPopup"))
            {
                ImGui::TextUnformatted("Popup owns input");
                if (closePopup) { ImGui::CloseCurrentPopup(); closePopup = false; }
                ImGui::EndPopup();
            }
            ImGui::End();
            ImGui::SetNextWindowPos({240, 0}); ImGui::SetNextWindowSize({240, 300});
            ImGui::Begin("Inspector", nullptr, flags);
            ImGui::InputText("Name", text, sizeof(text));
            textActive = ImGui::IsItemActive();
            ImGui::Button("Choose object");
            ImGui::End();
            accepted = play && VansGraphics::VansEditorWidgets::CanReceiveViewportInput(scene);
            commands = VansGraphics::VansEditorWidgets::CanReceiveViewportCommands(scene);
            input.SetInputWindow(accepted ? window : nullptr);
            ImGui::Render();
            router.Dispatch();
        }
        void Move(float x, float y) { ImGui_ImplGlfw_CursorPosCallback(window, x, y); }
        void Button(int action) { ImGui_ImplGlfw_MouseButtonCallback(window, GLFW_MOUSE_BUTTON_LEFT, action, 0); }
        void Key(int key, int action, GLFWwindow* source = nullptr)
        { ImGui_ImplGlfw_KeyCallback(source ? source : window, key, 0, action, 0); }
        void Click(float x, float y)
        {
            Move(x, y); Button(GLFW_PRESS); Frame(); Button(GLFW_RELEASE); Frame();
        }
    };
}

bool RunEditorInputRoutingContractTests()
{
    VANS_INIT_MAIN_THREAD();
    try
    {
        Fixture f;
        auto& input = Vans::VansInputManager::Get();
        unsigned mousePressEvents = 0, keyPressEvents = 0;
        std::vector<unsigned int> characters;
        auto textEvents = Vans::VansEventBus::Get().Subscribe<Vans::VansTextInputEvent>(
            [&](const Vans::VansTextInputEvent& event) { characters.push_back(event.codepoint); },
            Vans::VansEventLane::Input, 0);
        auto mouseEvents = Vans::VansEventBus::Get().Subscribe<Vans::VansMouseButtonEvent>(
            [&](const Vans::VansMouseButtonEvent& event) { if (event.action == GLFW_PRESS) ++mousePressEvents; },
            Vans::VansEventLane::Input, 0);
        auto keyEvents = Vans::VansEventBus::Get().Subscribe<Vans::VansKeyEvent>(
            [&](const Vans::VansKeyEvent& event) { if (event.action == GLFW_PRESS) ++keyPressEvents; },
            Vans::VansEventLane::Input, 0);
        f.Frame(); f.Frame();
        f.Click(40, 80);
        Require(f.accepted, "Scene click did not acquire gameplay input");
        f.Key(GLFW_KEY_W, GLFW_PRESS);
        Require(!input.Key(GLFW_KEY_W).Down(), "Raw native key escaped before UI ownership resolution");
        f.Frame();
        Require(input.Key(GLFW_KEY_W).Pressed(), "Accepted Scene key was not published in the current frame");
        f.Frame(); Require(input.Key(GLFW_KEY_W).Down() && !input.Key(GLFW_KEY_W).Pressed(), "Held key lost its frame semantics");
        f.Key(GLFW_KEY_W, GLFW_RELEASE); f.Frame();
        Require(input.Key(GLFW_KEY_W).Released(), "Scene key release was lost");
        ImGui_ImplGlfw_CharCallback(f.window, 0x706f);
        Require(characters.empty(), "Unicode input escaped before editor routing");
        f.Frame();
        Require(characters == std::vector<unsigned int>{0x706f}, "Scene Unicode input lost or duplicated");

        const auto pressesBeforeText = mousePressEvents;
        f.Move(270, 15); f.Button(GLFW_PRESS); f.Frame();
        Require(f.textActive && !f.accepted && !input.Mouse(Vans::MouseButton::Left).Down(),
            "First text-field click leaked to gameplay");
        Require(mousePressEvents == pressesBeforeText, "Text-field click reached runtime event listeners");
        f.Button(GLFW_RELEASE); f.Frame();
        const auto keysBeforeText = keyPressEvents;
        f.Key(GLFW_KEY_W, GLFW_PRESS); ImGui_ImplGlfw_CharCallback(f.window, 'w'); f.Frame();
        Require(std::string(f.text) == "w" && !input.Key(GLFW_KEY_W).Down(), "Text typing reached gameplay or failed to edit text");
        Require(characters.size() == 1, "Inspector text reached gameplay");
        Require(keyPressEvents == keysBeforeText, "Text typing reached runtime event listeners");
        f.Key(GLFW_KEY_W, GLFW_RELEASE); f.Frame();

        f.Move(40, 80); f.Button(GLFW_PRESS); f.Frame();
        Require(f.accepted && input.Mouse(Vans::MouseButton::Left).Pressed(),
            "First Scene activation click after text edit was lost");
        f.Frame();
        Require(input.Mouse(Vans::MouseButton::Left).Down(), "Held Scene click was captured by window background interaction");
        f.Button(GLFW_RELEASE); f.Frame();
        f.Key(GLFW_KEY_W, GLFW_PRESS); f.Frame();
        Require(input.Key(GLFW_KEY_W).Down(), "Scene did not regain input after text edit");
        f.openPopup = true; f.Frame();
        Require(!f.accepted && input.Key(GLFW_KEY_W).Released(), "Popup did not release gameplay-held state");
        f.Key(GLFW_KEY_W, GLFW_RELEASE); f.closePopup = true; f.Frame(); f.Frame();
        f.Click(40, 80);

        f.Move(40, 80); f.Button(GLFW_PRESS); f.Button(GLFW_RELEASE); f.Frame();
        Require(input.Mouse(Vans::MouseButton::Left).Pressed(), "Trickled click press was lost or prematurely released");
        f.Frame(); Require(input.Mouse(Vans::MouseButton::Left).Released(), "Trickled click release was not delayed with ImGui");
        f.Key(GLFW_KEY_W, GLFW_PRESS, f.other); f.Frame();
        Require(!input.Key(GLFW_KEY_W).Down(), "Other native window key reached Scene");
        f.Key(GLFW_KEY_W, GLFW_RELEASE, f.other); f.Frame();
        f.Key(GLFW_KEY_E, GLFW_PRESS, f.other); f.router.BeforeWindowDestroyed(f.other); f.Frame();
        Require(!input.Key(GLFW_KEY_E).Down(), "Retired window retained queued input");
        f.Key(GLFW_KEY_E, GLFW_RELEASE, f.other); f.Frame();

        f.play = false; f.Key(GLFW_KEY_R, GLFW_PRESS); f.Frame();
        Require(!input.GetInputWindow() && f.gizmos.m_Mode == VansGraphics::GizmoMode::Scale,
            "Edit Gizmo must work without gameplay input");
        f.Key(GLFW_KEY_R, GLFW_RELEASE); f.Frame();
        f.Click(270, 15); f.Key(GLFW_KEY_E, GLFW_PRESS); f.Frame();
        Require(f.gizmos.m_Mode == VansGraphics::GizmoMode::Scale, "Text focus changed Edit Gizmo mode");
        f.Key(GLFW_KEY_E, GLFW_RELEASE); f.Frame();
        f.Click(270, 45); f.Move(40, 80); f.Frame();
        Require(f.commands && !f.accepted && !input.GetInputWindow(),
            "Hovering Scene after same-window object selection must allow editor commands without gameplay");
        f.Click(270, 15); f.Move(40, 80); f.Frame();
        Require(f.textActive && !f.commands,
            "Hovering Scene stole commands from an active text field");
        f.Click(40, 80); f.Move(270, 250); f.Frame();
        Require(f.commands && !f.accepted,
            "Focused Scene lost its editor commands when the mouse left its image");
        f.openPopup = true; f.Frame();
        Require(!f.commands, "Scene commands escaped a popup input owner");
        f.closePopup = true; f.Frame(); f.Frame();
        std::cout << "EDITOR_SCENE_COMMAND_ROUTING_PASS same_window_hover=1 text_owner=1 focused_without_hover=1 popup_owner=1 gameplay_in_edit=0\n";
        std::cout << "EDITOR_INPUT_ROUTING_PASS deferred_native=1 same_frame_scene=1 first_text_click=1 text_typing=1 popup_release=1 trickle=1 other_window=1 retirement=1 edit_gizmo=1\n";
        return true;
    }
    catch (const std::exception& error)
    {
        std::cerr << "EDITOR_INPUT_ROUTING_FAIL " << error.what() << '\n';
        return false;
    }
}
