#include "../../../EngineCore/RuntimeUI/Platform/VansUIInputRouter.h"
#include "../../../EngineCore/RuntimeUI/Public/VansUIScreenManager.h"
#include "../../../EngineCore/RuntimeUI/Public/VansUISystem.h"
#include "../../../EngineCore/Util/VansInputManager.h"
#include <GLFW/glfw3.h>

// 私有隐藏窗口只调用当前窗口注册的引擎回调，不移动系统光标或投递系统输入。
int RunStartButtonProbe(const char* path)
{
    using namespace VansRuntime;
    VANS_INIT_MAIN_THREAD();
    std::ifstream stream(std::filesystem::u8path(path),std::ios::binary);
    std::string xml{std::istreambuf_iterator<char>(stream),{}};
    VansUIBlueprint bp;
    std::string error;
    if (!VansUICompiler::Compile(xml,bp,error)) { std::cerr<<error; return 2; }
    if (!glfwInit()) return 7;
    glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
    auto window=glfwCreateWindow(1556,874,"Input contract",nullptr,nullptr);
    if (!window) { glfwTerminate(); return 8; }
    auto& input=Vans::VansInputManager::Get();
    input.Initialize(window);
    auto move=glfwSetCursorPosCallback(window,nullptr);
    auto click=glfwSetMouseButtonCallback(window,nullptr);
    auto key=glfwSetKeyCallback(window,nullptr);
    auto character=glfwSetCharCallback(window,nullptr);
    auto focus=glfwSetWindowFocusCallback(window,nullptr);
    auto result=[&]() -> int {
        VansUIScreenManager screens(VansUISystem::Get());
        VansUIInputRouter router(screens);
        router.viewport.SetOutputSize(1920,1080);
        router.viewport.SetSceneViewport(410,160,1556,874);
        VansUIEnvironment env;
        env.text=CreateVansUITextService();
        auto doc=VansUIRetainedDocument::Create(bp,path,env,error);
        if (!doc || !move || !click || !key) return 9;
        router.Add(doc);
        doc->SetSize(1920,1080);
        doc->Show();
        int clicks=0;
        auto button=doc->FindElement("BtnStartGame");
        button.BindClick([&]{++clicks;});
        doc->Update(0);
        auto mouse=[&](int x,int y) {
            move(window,410+x*1556./1920,160+y*874./1080);
            click(window,0,GLFW_PRESS,0);
            std::cout<<"hover="<<router.mouse<<" pressed="<<doc->Captured()<<" ";
            click(window,0,GLFW_RELEASE,0);
            std::cout<<"clicks="<<clicks<<std::endl;
        };
        std::cout<<"hidden "; mouse(309,908); if (clicks) return 3;
        doc->FindElement("Black").SetVisible(false);
        button.SetVisible(true);
        doc->Update(1);
        std::cout<<"outside "; mouse(600,908); if (clicks) return 4;
        std::cout<<"center "; mouse(309,908); if (clicks!=1) return 5;
        key(window,GLFW_KEY_SPACE,0,GLFW_PRESS,0);
        key(window,GLFW_KEY_SPACE,0,GLFW_RELEASE,0);
        std::cout<<"focused space clicks="<<clicks<<std::endl;
        if (clicks!=2) return 10;
        doc->Hide();
        std::cout<<"detached "; mouse(309,908); if (clicks!=2) return 11;
        input.Update();
        key(window,GLFW_KEY_ENTER,0,GLFW_PRESS,0);
        if (!input.Key(Vans::VansInputManager::ResolveKeyName("ENTER")).Pressed()) return 12;
        std::cout<<"ENTER edge=1"<<std::endl;
        key(window,GLFW_KEY_ENTER,0,GLFW_RELEASE,0);
        if (!character || !focus || !VansUICompiler::Compile(
            R"(<TextBox xmlns="urn:forest:ui:2" Name="Input"/>)",bp,error)) return 13;
        auto field=VansUIRetainedDocument::Create(bp,"field",env,error);
        if (!field) return 14;
        router.Add(field);
        field->SetSize(1920,1080);
        field->Show();
        field->Update(2);
        focus(window,GLFW_TRUE);
        mouse(360,400);
        router.Update();
        if (!router.WantsTextInput()) return 15;
        character(window,0x706f);
        character(window,0x1f332);
        focus(window,GLFW_FALSE);
        character(window,0x5217);
        if (router.WantsTextInput() || field->FindElement("Input").GetText()!="灯🌲") return 16;
        std::cout<<"UNICODE_INPUT_PASS focus_cancel=1"<<std::endl;
        field->Hide();
        doc->Show();
        VansUIScreenConfig policy;
        policy.layer=VansUIScreenLayer::Modal;
        policy.inputPolicy.mouse=VansUIInputMode::Exclusive;
        if (!VansUICompiler::Compile(R"(<Grid xmlns="urn:forest:ui:2"/>)",bp,error)) return 17;
        auto barrier=VansUIRetainedDocument::Create(bp,"modal",env,error);
        if (!barrier) return 18;
        barrier->Show();
        router.Add(barrier,&policy);
        policy.layer=VansUIScreenLayer::HUD;
        auto lower=VansUIRetainedDocument::Create(bp,"hud",env,error);
        router.Add(lower,&policy);
        if (router.documents.front().document!=lower || router.documents.back().document!=barrier) return 19;
        mouse(309,908);
        if (!router.mouse || clicks!=2) return 20;
        barrier->Hide();
        mouse(309,908);
        if (clicks!=3) return 21;
        std::cout<<"UI_LAYER_PASS blocked=1 released=1"<<std::endl;
        return 0;
    }();
    input.Shutdown();
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
