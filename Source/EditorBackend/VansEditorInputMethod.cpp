#include "VansEditorInputMethod.h"
#include "../EngineCore/RuntimeCore/VansThreadContract.h"
#include "GLFW/glfw3.h"

#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include "GLFW/glfw3native.h"
#include <imm.h>
#pragma comment(lib, "imm32")
#endif

namespace VansGraphics
{
    VansEditorInputMethod::~VansEditorInputMethod()
    {
        if (m_Window) SetNonTextWindow(nullptr);
    }

    void VansEditorInputMethod::SetNonTextWindow(GLFWwindow* window)
    {
        VANS_ASSERT_MAIN_THREAD();
        if (m_Window == window) return;
#ifdef _WIN32
        if (m_Window)
            ImmAssociateContext(glfwGetWin32Window(m_Window), static_cast<HIMC>(m_PreviousContext));
#endif
        m_Window = window;
        m_PreviousContext = nullptr;
#ifdef _WIN32
        if (m_Window)
            m_PreviousContext = ImmAssociateContext(glfwGetWin32Window(m_Window), nullptr);
#endif
    }

    void VansEditorInputMethod::BeforeWindowDestroyed(GLFWwindow* window)
    {
        if (m_Window == window) SetNonTextWindow(nullptr);
    }
}
