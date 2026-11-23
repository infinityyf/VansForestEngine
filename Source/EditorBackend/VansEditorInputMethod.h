#pragma once

struct GLFWwindow;

namespace VansGraphics
{
    // Editor 平台输入策略。Scene 接收非文本编辑/游戏操作时解除该原生窗口的 IME 关联，
    // 不更换键盘布局或修改共享输入上下文；离开后恢复借用的原关联。
    class VansEditorInputMethod final
    {
    public:
        VansEditorInputMethod() = default;
        ~VansEditorInputMethod();
        VansEditorInputMethod(const VansEditorInputMethod&) = delete;
        VansEditorInputMethod& operator=(const VansEditorInputMethod&) = delete;
        void SetNonTextWindow(GLFWwindow* window);
        // 必须在 GLFW 销毁该窗口之前调用。
        void BeforeWindowDestroyed(GLFWwindow* window);

    private:
        GLFWwindow* m_Window = nullptr;
        void* m_PreviousContext = nullptr;
    };
}
