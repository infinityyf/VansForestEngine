// Standalone Noesis SDK fixture. Feeds view-local events, never OS input.
#include <NsGui/IntegrationAPI.h>
#include <NsGui/IView.h>
#include <NsGui/Button.h>
#include <NsGui/InputEnums.h>
#include <RuntimeUI/Private/Noesis/VansNoesisDocument.h>
#include <RuntimeUI/Private/Noesis/VansNoesisInputAdapter.h>
#include <Util/VansInputManager.h>
#include <RuntimeCore/VansThreadContract.h>
#include <GLFW/glfw3.h>
#include <fstream>
#include <iostream>
#include <iterator>
using namespace Noesis;
int main(int argc,char** argv) {
 if(argc!=2)return 2;
 std::ifstream stream(argv[1]);std::string xml((std::istreambuf_iterator<char>(stream)),{});
 VANS_INIT_MAIN_THREAD();
 if(!glfwInit())return 7;
 glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
 auto window=glfwCreateWindow(1556,874,"Input contract",nullptr,nullptr);
 if(!window)return 8;
 auto& input=Vans::VansInputManager::Get();input.Initialize(window);
 // Call the registered engine functions on this private fixture only.
 // No OS events, cursor movement, visible window or focus changes.
 auto move=glfwSetCursorPosCallback(window,nullptr);
 auto click=glfwSetMouseButtonCallback(window,nullptr);
 auto key=glfwSetKeyCallback(window,nullptr);
 VansRuntime::VansNoesisInputAdapter adapter;adapter.Initialize();
 adapter.SetSceneViewport(410,160,1556,874,1920,1080);
 GUI::DisableInspector();GUI::Init();
 int clicks=0;
 {
 auto root=GUI::ParseXaml<FrameworkElement>(xml.c_str());
 auto view=GUI::CreateView(root);view->SetSize(1920,1080);view->Activate();
 auto button=root->FindName<Button>("BtnStartGame");
 VansRuntime::VansNoesisDocument doc(view,root,argv[1],&adapter);
 auto handle=doc.FindElement("BtnStartGame");
 handle.BindClick([&clicks](){++clicks;});
 view->Update(0);
 auto mouse=[&](int x,int y){
  move(window,410+x*1556./1920,160+y*874./1080);click(window,0,GLFW_PRESS,0);
  std::cout<<"hover="<<button->GetIsMouseOver()<<" pressed="<<button->GetIsPressed()<<" ";
  click(window,0,GLFW_RELEASE,0);std::cout<<"clicks="<<clicks<<std::endl;
 };
 std::cout<<"hidden ";mouse(309,908);if(clicks)return 3;
 root->FindName<FrameworkElement>("Black")->SetVisibility(Visibility_Collapsed);
 handle.SetVisible(true);view->Update(.1);
 std::cout<<"outside ";mouse(600,908);if(clicks)return 4;
 std::cout<<"inside ";mouse(309,908);if(clicks!=1)return 5;
 if(!button->GetIsKeyboardFocused())return 9;
 key(window,GLFW_KEY_SPACE,0,GLFW_PRESS,0);key(window,GLFW_KEY_SPACE,0,GLFW_RELEASE,0);
 std::cout<<"focused space clicks="<<clicks<<std::endl;
 if(clicks!=2)return 10;
 doc.Hide();std::cout<<"detached ";mouse(309,908);if(clicks!=2)return 11;
 input.Update();key(window,GLFW_KEY_ENTER,0,GLFW_PRESS,0);
 if(!input.IsKeyPressed(Vans::VansInputManager::ResolveKeyName("ENTER")))return 12;
 std::cout<<"ENTER edge=1"<<std::endl;
 key(window,GLFW_KEY_ENTER,0,GLFW_RELEASE,0);
 }
 adapter.Shutdown();input.Shutdown();glfwDestroyWindow(window);glfwTerminate();
 GUI::Shutdown();return clicks==2?0:6;
}
